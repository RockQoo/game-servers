#include <gtest/gtest.h>

#include "TestSupport.h"

#include "Server/Core/Src/Metrics/AllocCounters.h"
#include "Server/Core/Src/Network/SendStats.h"
#include "Server/Core/Src/Network/TrafficStats.h"
#include "Server/Core/Src/Network/Service.h"
#include "Server/Core/Src/Network/SessionManager.h"
#include "Server/Core/Src/Network/WinsockExtensions.h"
#include "Server/Core/Tests/SessionTestAccess.h"

// IOCP 네트워크(Listener·Session·Connector·IoWorker)를 실제 소켓으로 시험한다. 서버 반대편은 블로킹 Winsock
// 클라이언트(TestSupport::RawClient)다.
namespace
{
    using namespace std::chrono_literals;
    using Core::Service;
    using TestSupport::Bytes;
    using TestSupport::BytesOf;
    using TestSupport::NextPort;
    using TestSupport::RawClient;
    using TestSupport::RecordingHandler;
    using TestSupport::WaitUntil;
    using TestSupport::kTestLimits;

    // 핸들러는 서비스보다 오래 살아야 한다(콜백이 핸들러를 가리킨다) -- 멤버 선언 순서가 그 순서다.
    class ServiceTest : public ::testing::Test
    {
    protected:
        void StartServer(const size_t ioThreads = 2, const Core::PacketLimits limits = kTestLimits)
        {
            _port = NextPort();
            _service = std::make_unique<Service>(ioThreads);
            _service->AddListener("127.0.0.1", _port, _handler, limits, Core::TcpKeepAlive{});
            _service->Start();
        }

        void TearDown() override
        {
            _handler.Reset();
            if (_service)
            {
                _service->Stop();
                _service->Join();
                _service.reset();
            }
        }

        RecordingHandler _handler;
        std::unique_ptr<Service> _service;
        uint16_t _port{};
    };

    TEST_F(ServiceTest, AcceptAndEchoRoundTrip)
    {
        _handler.echo = true;
        StartServer();

        RawClient client;
        ASSERT_TRUE(client.Connect(_port));
        ASSERT_TRUE(WaitUntil([&] { return _handler.opened.load() == 1; }));
        EXPECT_FALSE(_handler.Session(0)->RemoteAddress().empty());

        ASSERT_TRUE(client.SendFrame(7, Bytes("hello")));
        const auto frame = client.ReceiveFrame();
        ASSERT_TRUE(frame.has_value());
        EXPECT_EQ(frame->id, 7);
        EXPECT_EQ(frame->payload, Bytes("hello"));
    }

    // TCP 는 경계를 지키지 않는다: 한 번에 여러 프레임이 오든, 한 바이트씩 오든 서버는 같은 프레임을 같은 순서로 본다.
    TEST_F(ServiceTest, CoalescedAndFragmentedFramesAreReassembled)
    {
        StartServer();
        RawClient client;
        ASSERT_TRUE(client.Connect(_port));

        std::vector<byte> burst;
        for (uint16_t id = 1; id <= 100; ++id)
        {
            const auto frame = Core::BuildFrame(id, BytesOf(uint32_t{id} * 10u), TestSupport::kTestBodyLimit);
            burst.insert(burst.end(), frame.begin(), frame.end());
        }
        ASSERT_TRUE(client.SendAll(burst));

        const auto last = Core::BuildFrame(uint16_t{101}, Bytes("tail-bytes"), TestSupport::kTestBodyLimit);
        for (const auto b : last)
        {
            ASSERT_TRUE(client.SendAll(std::span(&b, 1)));
            std::this_thread::sleep_for(1ms);
        }

        ASSERT_TRUE(WaitUntil([&] { return _handler.packets.load() == 101; }));
        const auto frames = _handler.Frames();
        for (uint16_t id = 1; id <= 100; ++id)
        {
            EXPECT_EQ(frames[id - 1u].id, id);
            EXPECT_EQ(frames[id - 1u].payload, BytesOf(uint32_t{id} * 10u));
        }
        EXPECT_EQ(frames[100].payload, Bytes("tail-bytes"));
    }

    // 서버가 한꺼번에 많이 보낼 때(약 16MB) 소켓 버퍼가 차서 송신이 부분 완료돼도 빠짐·뒤섞임 없이 순서대로 간다.
    // 클라이언트가 처음엔 읽지 않아 송신 쪽이 막히게 만든다.
    TEST_F(ServiceTest, LargeOutboundBurstArrivesCompleteAndInOrder)
    {
        constexpr uint32_t kFrames = 2'000;
        constexpr size_t kBody = 8'000;
        _handler.onPacket = [](const RecordingHandler::SPtr& session, const Core::PacketHeader&,
                               std::span<const byte>) {
            std::vector<byte> body(kBody);
            for (uint32_t i = 0; i < kFrames; ++i)
            {
                std::memcpy(body.data(), &i, sizeof(i));
                body[kBody - 1] = static_cast<byte>(i & 0xFF);
                session->SendPacket(uint16_t{3}, body);
            }
        };
        StartServer();

        RawClient client;
        ASSERT_TRUE(client.Connect(_port));
        client.SetReceiveBuffer(8 * 1024);
        ASSERT_TRUE(client.SendFrame(1, {}));
        std::this_thread::sleep_for(300ms);  // 서버 송신이 막히는 동안 큐가 쌓인다

        for (uint32_t i = 0; i < kFrames; ++i)
        {
            const auto frame = client.ReceiveFrame();
            ASSERT_TRUE(frame.has_value()) << "i=" << i;
            ASSERT_EQ(frame->payload.size(), kBody);
            uint32_t sequence{};
            std::memcpy(&sequence, frame->payload.data(), sizeof(sequence));
            ASSERT_EQ(sequence, i);
            ASSERT_EQ(frame->payload[kBody - 1], static_cast<byte>(i & 0xFF));
        }
    }

    // 다른 스레드(레인)들이 동시에 SendPacket 해도 프레임이 서로 섞이지 않고, 스레드마다 보낸 순서가 지켜진다.
    TEST_F(ServiceTest, ConcurrentSendsFromManyThreadsKeepFramesIntactAndPerThreadOrder)
    {
        StartServer();
        RawClient client;
        ASSERT_TRUE(client.Connect(_port));
        ASSERT_TRUE(WaitUntil([&] { return _handler.opened.load() == 1; }));
        const auto session = _handler.Session(0);

        constexpr int32_t kThreads = 4;
        constexpr int32_t kPerThread = 2'000;
        {
            std::vector<std::jthread> senders;
            for (int32_t t = 0; t < kThreads; ++t)
            {
                senders.emplace_back([&, t] {
                    for (int32_t i = 0; i < kPerThread; ++i)
                    {
                        std::array<int32_t, 64> body{};  // 256바이트: 스레드·순번 + 채움
                        body.fill(t * 1'000'000 + i);
                        session->SendPacket(static_cast<uint16_t>(100 + t), std::as_bytes(std::span(body)));
                    }
                });
            }
        }

        std::array<int32_t, kThreads> nextPerThread{};
        for (int32_t n = 0; n < kThreads * kPerThread; ++n)
        {
            const auto frame = client.ReceiveFrame();
            ASSERT_TRUE(frame.has_value()) << "n=" << n;
            const int32_t thread = frame->id - 100;
            ASSERT_GE(thread, 0);
            ASSERT_LT(thread, kThreads);
            ASSERT_EQ(frame->payload.size(), 256u);
            std::array<int32_t, 64> body{};
            std::memcpy(body.data(), frame->payload.data(), sizeof(body));
            const int32_t expected = thread * 1'000'000 + nextPerThread[static_cast<size_t>(thread)];
            ASSERT_TRUE(std::ranges::all_of(body, [&](const int32_t v) { return v == expected; }))
                << "프레임이 섞였거나 순서가 바뀌었다 thread=" << thread;
            ++nextPerThread[static_cast<size_t>(thread)];
        }
    }

    // 작은 프레임을 여러 스레드가 아주 많이 보낸다(서버 사이 중계처럼). 송신은 묶음으로 나가므로 전부 순서대로 도착하고,
    // 다 나가면 송신 적체 계측(SendStats)이 0으로 돌아온다. 걸린 시간은 [SEND] 줄에 찍는다(판정은 하지 않음).
    TEST_F(ServiceTest, ManySmallFramesFromManyThreadsAreBatchedAndStatsReturnToZero)
    {
        StartServer();
        RawClient client;
        ASSERT_TRUE(client.Connect(_port));
        ASSERT_TRUE(WaitUntil([&] { return _handler.opened.load() == 1; }));
        const auto session = _handler.Session(0);

        constexpr int32_t kThreads = 4;
        constexpr int32_t kPerThread = 50'000;
        const auto started = std::chrono::steady_clock::now();
        std::vector<std::jthread> senders;
        for (int32_t t = 0; t < kThreads; ++t)
        {
            senders.emplace_back([&, t] {
                for (int32_t i = 0; i < kPerThread; ++i)
                {
                    const int32_t value = t * 1'000'000 + i;
                    session->SendPacket(static_cast<uint16_t>(100 + t), std::as_bytes(std::span(&value, 1)));
                }
            });
        }

        std::array<int32_t, kThreads> nextPerThread{};
        for (int32_t n = 0; n < kThreads * kPerThread; ++n)
        {
            const auto frame = client.ReceiveFrame();
            ASSERT_TRUE(frame.has_value()) << "n=" << n;
            const int32_t thread = frame->id - 100;
            ASSERT_GE(thread, 0);
            ASSERT_LT(thread, kThreads);
            ASSERT_EQ(frame->payload.size(), sizeof(int32_t));
            int32_t value{};
            std::memcpy(&value, frame->payload.data(), sizeof(value));
            ASSERT_EQ(value, thread * 1'000'000 + nextPerThread[static_cast<size_t>(thread)]) << "thread=" << thread;
            ++nextPerThread[static_cast<size_t>(thread)];
        }
        const auto elapsed = std::chrono::steady_clock::now() - started;
        senders.clear();

        EXPECT_TRUE(WaitUntil([] { return Core::SendStats::Instance().PendingFrames() == 0; }))
            << "남은 적체 " << Core::SendStats::Instance().PendingFrames();
        std::cout << "[SEND] 프레임 " << kThreads * kPerThread << "개 "
                  << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << "ms\n";
    }

    // 본문 크기가 상한을 넘는 헤더는 그 연결만 끊는다(서버는 계속 다른 연결을 받는다).
    // 받기 상한은 리스너에 준 값이다(여기선 클라이언트 포트처럼 64KB). 헤더만 보내도 끊긴다 = 본문을 버퍼에 쌓기 전에 끊는다.
    TEST_F(ServiceTest, OversizedFrameClosesOnlyThatSession)
    {
        _handler.echo = true;
        StartServer(2, Core::PacketLimits{.maxReceiveBody = 64 * 1024, .maxSendBody = TestSupport::kTestBodyLimit});

        RawClient bad;
        ASSERT_TRUE(bad.Connect(_port));
        Core::PacketHeader header{};
        header.bodySize = 64 * 1024 + 1;
        header.id = 1;
        ASSERT_TRUE(bad.SendAll(BytesOf(header)));
        EXPECT_TRUE(bad.WaitForPeerClose());
        ASSERT_TRUE(WaitUntil([&] { return _handler.closed.load() == 1; }));

        RawClient good;
        ASSERT_TRUE(good.Connect(_port));
        ASSERT_TRUE(good.SendFrame(2, Bytes("still alive")));
        const auto frame = good.ReceiveFrame();
        ASSERT_TRUE(frame.has_value());
        EXPECT_EQ(frame->payload, Bytes("still alive"));
    }

    // 64KB 를 넘는 본문도 1MB 로 연 연결에서는 그대로 오가고(받기·보내기), 상한과 꼭 같은 본문도 된다.
    TEST_F(ServiceTest, BodyAbove64KbRoundTripsOnLinkConfiguredFor1Mb)
    {
        _handler.echo = true;
        StartServer();

        RawClient client;
        ASSERT_TRUE(client.Connect(_port));
        for (const size_t size : {size_t{64 * 1024 + 1}, size_t{300'000}, size_t{TestSupport::kTestBodyLimit}})
        {
            std::vector<byte> body(size);
            for (size_t i = 0; i < size; ++i)
            {
                body[i] = static_cast<byte>(i * 7);
            }
            ASSERT_TRUE(client.SendFrame(5, body));
            const auto frame = client.ReceiveFrame();
            ASSERT_TRUE(frame.has_value()) << "size=" << size;
            EXPECT_EQ(frame->id, 5);
            EXPECT_EQ(frame->payload, body) << "size=" << size;
        }
        EXPECT_EQ(_handler.closed.load(), 0);
    }

    // 보내기 상한을 넘는 패킷은 소켓에 쓰지 않는다(SendPacket·SendFrames 둘 다). 연결은 살아 있고 뒤의 작은 패킷은 그대로 간다.
    // 받기(1MB)와 보내기(64KB)가 다른 연결 = Gateway 클라이언트 포트의 반대 방향 꼴로 시험한다.
    TEST_F(ServiceTest, SendOverTheLimitIsRefusedAndTheLinkStaysUp)
    {
        constexpr uint32_t kSendLimit = 64 * 1024;
        _handler.onPacket = [](const RecordingHandler::SPtr& session, const Core::PacketHeader&, std::span<const byte>) {
            session->SendPacket(uint16_t{1}, std::vector<byte>(kSendLimit + 1));   // 버린다
            const auto tooBig = Core::BuildFrame(uint16_t{2}, std::vector<byte>(kSendLimit + 1), kSendLimit + 1);
            session->SendFrames(tooBig);                                             // 버린다(미리 만든 프레임도 본다)
            const auto cut = Core::BuildFrame(uint16_t{3}, Bytes("cut"), kSendLimit);
            session->SendFrames(std::span(cut).first(cut.size() - 1));               // 경계가 안 맞는 덩어리도 버린다
            session->SendPacket(uint16_t{4}, std::vector<byte>(kSendLimit));        // 상한과 같으면 간다
            const auto ok = Core::BuildFrame(uint16_t{5}, Bytes("ok"), kSendLimit);
            session->SendFrames(ok);
        };
        StartServer(2, Core::PacketLimits{.maxReceiveBody = TestSupport::kTestBodyLimit, .maxSendBody = kSendLimit});

        RawClient client;
        ASSERT_TRUE(client.Connect(_port));
        ASSERT_TRUE(client.SendFrame(9, Bytes("go")));

        const auto first = client.ReceiveFrame();
        ASSERT_TRUE(first.has_value());
        EXPECT_EQ(first->id, 4) << "상한을 넘은 1·2번과 잘린 3번은 오지 않는다";
        EXPECT_EQ(first->payload.size(), kSendLimit);
        const auto second = client.ReceiveFrame();
        ASSERT_TRUE(second.has_value());
        EXPECT_EQ(second->id, 5);
        EXPECT_EQ(second->payload, Bytes("ok"));
        EXPECT_EQ(_handler.closed.load(), 0) << "보내기 거절은 연결을 끊지 않는다";
    }

    // 클라이언트가 끊으면 OnClosed 가 정확히 한 번. 그 뒤 다른 스레드가 보내도 안전하다(조용히 버린다).
    TEST_F(ServiceTest, PeerDisconnectNotifiesOnceAndLaterSendIsSafe)
    {
        StartServer();
        {
            RawClient client;
            ASSERT_TRUE(client.Connect(_port));
            ASSERT_TRUE(WaitUntil([&] { return _handler.opened.load() == 1; }));
        }  // 닫힘
        ASSERT_TRUE(WaitUntil([&] { return _handler.closed.load() == 1; }));

        const auto session = _handler.Session(0);
        for (int32_t i = 0; i < 100; ++i)
        {
            session->SendPacket(uint16_t{1}, Bytes("into the void"));
        }
        session->Close();
        std::this_thread::sleep_for(100ms);
        EXPECT_EQ(_handler.closed.load(), 1);
    }

    // 서버가 Close 하면 클라이언트가 끊김을 보고, OnClosed 는 한 번이다(Close 를 여러 번 불러도).
    TEST_F(ServiceTest, ServerCloseDisconnectsPeerOnce)
    {
        StartServer();
        RawClient client;
        ASSERT_TRUE(client.Connect(_port));
        ASSERT_TRUE(WaitUntil([&] { return _handler.opened.load() == 1; }));

        const auto session = _handler.Session(0);
        session->Close();
        session->Close();
        EXPECT_TRUE(client.WaitForPeerClose());
        ASSERT_TRUE(WaitUntil([&] { return _handler.closed.load() == 1; }));
        std::this_thread::sleep_for(50ms);
        EXPECT_EQ(_handler.closed.load(), 1);
    }

    // 처리기가 패킷을 받은 자리에서 Close 하면, 같은 수신 조각에 붙어 온 뒤 프레임은 처리기로 가지 않는다(리뷰 C1-01).
    // Gateway 가 금지 패킷에서 끊을 때 그 뒤에 붙여 보낸 패킷이 World 로 새지 않게 하는 자리다.
    // 프레임 넷을 send 한 번으로 보낸다(루프백이라 보통 수신 한 번에 다 온다). 닫기 뒤 다음 수신 조각으로 오는 경우는 바로 아래
    // CloseInsideHandlerDoesNotPostTheNextReceive 가 일부러 만들어 본다.
    TEST_F(ServiceTest, CloseInsideHandlerStopsTheRestOfTheSameChunk)
    {
        _handler.onPacket = [](const RecordingHandler::SPtr& session, const Core::PacketHeader& header, std::span<const byte>) {
            if (header.id == 2)
            {
                session->Close();
            }
        };
        StartServer();

        RawClient client;
        ASSERT_TRUE(client.Connect(_port));
        std::vector<byte> burst;
        for (const uint16_t id : {uint16_t{1}, uint16_t{2}, uint16_t{3}, uint16_t{4}})
        {
            const auto frame = Core::BuildFrame(id, Bytes("x"), TestSupport::kTestBodyLimit);
            burst.insert(burst.end(), frame.begin(), frame.end());
        }
        ASSERT_TRUE(client.SendAll(burst));

        EXPECT_TRUE(client.WaitForPeerClose());
        ASSERT_TRUE(WaitUntil([&] { return _handler.closed.load() == 1; }));
        std::this_thread::sleep_for(50ms);

        const auto frames = _handler.Frames();
        ASSERT_EQ(frames.size(), 2u) << "닫은 프레임(2) 뒤의 3·4 는 처리기로 오면 안 된다";
        EXPECT_EQ(frames[0].id, 1);
        EXPECT_EQ(frames[1].id, 2);
    }

    // 처리기가 Close 하면 OnRecv 는 다음 수신을 걸지 않는다(리뷰 2차 C1-01·C1-02, 4차 C1-01 -- Session::OnRecv 끝의 닫힘 확인).
    // 판정은 "수신이 걸렸는가"를 직접 본다: 처리기가 Close 한 바로 뒤 워커에 확인 일을 넣는다. 워커는 스레드 하나가 넣은 순서대로 돌리므로
    // 그 일은 Close 가 넣은 닫기 다음, 그리고 OnRecv 가 처리기에서 돌아와 (닫힘 확인이 없다면) 건 수신의 완료·취소보다 앞에 돈다.
    // 그때 수신 작업이 세션을 붙잡고 있으면(keepAlive) 다음 수신을 건 것이다.
    // 처리기에 3 이 없고 받기 버퍼가 빈 것은 OnRecv 맨 앞 닫힘 확인(SessionReceiveAfterCloseTest)만으로도 지켜져 이 줄을 가르지 못한다 --
    // 처음엔 그 둘로 판정했지만 맨 앞 확인이 들어온 뒤로 끝의 확인을 지워도 통과했다(4차 리뷰 C1-01). 남겨 두는 것은 끝 결과 확인이다.
    // 처리기가 Close 한 채 멈춰 있는 동안 클라이언트가 프레임 3 을 따로 보내, 걸었다면 그 수신이 데이터와 함께 바로 끝나는 순서도 만든다.
    TEST_F(ServiceTest, CloseInsideHandlerDoesNotPostTheNextReceive)
    {
        auto entered = std::make_shared<std::atomic<bool>>(false);
        std::promise<void> release;
        const auto released = release.get_future().share();
        auto pendingReceive = std::make_shared<std::promise<std::future<bool>>>();
        auto pendingReceiveProbe = pendingReceive->get_future();
        _handler.onPacket = [entered, released, pendingReceive](const RecordingHandler::SPtr& session, const Core::PacketHeader& header, std::span<const byte>) {
            if (header.id == 2)
            {
                session->Close();
                pendingReceive->set_value(Core::SessionTestAccess::PostHasPendingReceive(session));
                entered->store(true);
                static_cast<void>(released.wait_for(5s));
            }
        };
        StartServer(1);

        RawClient client;
        ASSERT_TRUE(client.Connect(_port));
        std::vector<byte> first;
        for (const uint16_t id : {uint16_t{1}, uint16_t{2}})
        {
            const auto frame = Core::BuildFrame(id, Bytes("x"), TestSupport::kTestBodyLimit);
            first.insert(first.end(), frame.begin(), frame.end());
        }
        ASSERT_TRUE(client.SendAll(first));
        ASSERT_TRUE(WaitUntil([&] { return entered->load(); }));

        // 처리기가 Close 한 뒤 멈춰 있는 사이에 다음 조각. 루프백이라 기다리는 동안 서버 소켓에 도착한다.
        ASSERT_TRUE(client.SendAll(Core::BuildFrame(uint16_t{3}, Bytes("x"), TestSupport::kTestBodyLimit)));
        std::this_thread::sleep_for(100ms);
        release.set_value();

        auto probe = pendingReceiveProbe.get();   // 처리기가 위에서 채웠다(entered 확인 뒤)
        ASSERT_EQ(probe.wait_for(5s), std::future_status::ready);
        EXPECT_FALSE(probe.get()) << "처리기 안 Close 뒤 OnRecv 가 다음 수신을 걸었다";

        ASSERT_TRUE(WaitUntil([&] { return _handler.closed.load() == 1; }));
        const auto session = _handler.Session(0);
        ASSERT_NE(session, nullptr);
        const auto buffered = Core::SessionTestAccess::BufferedReceiveBytes(session);
        ASSERT_TRUE(buffered.has_value());
        EXPECT_EQ(*buffered, 0u) << "닫기로 한 연결의 뒤 조각을 받기 버퍼에 쌓았다";

        const auto frames = _handler.Frames();
        ASSERT_EQ(frames.size(), 2u) << "닫은 뒤 따로 온 조각(3)은 처리기로 오면 안 된다";
        EXPECT_EQ(frames[0].id, 1);
        EXPECT_EQ(frames[1].id, 2);
        EXPECT_EQ(_handler.closed.load(), 1);
    }

    // 세션은 워커에 고정되고(어피니티) 그 세션의 콜백은 한 스레드에서만 온다. 여러 세션은 워커들에 나뉜다.
    TEST_F(ServiceTest, ManyClientsAreServedAndSpreadAcrossWorkers)
    {
        constexpr int32_t kClients = 40;
        _handler.echo = true;
        StartServer(4);

        std::vector<std::unique_ptr<RawClient>> clients;
        for (int32_t i = 0; i < kClients; ++i)
        {
            auto client = std::make_unique<RawClient>();
            ASSERT_TRUE(client->Connect(_port));
            clients.push_back(std::move(client));
        }
        for (int32_t i = 0; i < kClients; ++i)
        {
            ASSERT_TRUE(clients[static_cast<size_t>(i)]->SendFrame(9, BytesOf(i)));
        }
        for (int32_t i = 0; i < kClients; ++i)
        {
            const auto frame = clients[static_cast<size_t>(i)]->ReceiveFrame();
            ASSERT_TRUE(frame.has_value()) << "client " << i;
            EXPECT_EQ(frame->payload, BytesOf(i));
        }
        EXPECT_EQ(_handler.opened.load(), kClients);
    }

    TEST(ConnectorTest, RetriesUntilListenerAppearsThenExchangesPackets)
    {
        const uint16_t port = NextPort();
        RecordingHandler serverHandler;
        serverHandler.echo = true;
        RecordingHandler clientHandler;

        // 연결하는 쪽을 먼저 띄운다. 리스너가 없으니 실패하고 2초 뒤 다시 시도해야 한다.
        Service client(1);
        client.AddConnector("127.0.0.1", port, clientHandler, kTestLimits);
        client.Start();
        std::this_thread::sleep_for(300ms);
        EXPECT_EQ(clientHandler.opened.load(), 0);

        Service server(1);
        server.AddListener("127.0.0.1", port, serverHandler, kTestLimits, Core::TcpKeepAlive{});
        server.Start();

        ASSERT_TRUE(WaitUntil([&] { return clientHandler.opened.load() == 1; }, 5s)) << "재시도로 붙어야 한다";
        ASSERT_TRUE(WaitUntil([&] { return serverHandler.opened.load() == 1; }));

        clientHandler.Session(0)->SendPacket(uint16_t{42}, Bytes("via connector"));
        ASSERT_TRUE(WaitUntil([&] { return clientHandler.packets.load() == 1; }));
        const auto frames = clientHandler.Frames();
        EXPECT_EQ(frames[0].id, 42);
        EXPECT_EQ(frames[0].payload, Bytes("via connector"));

        clientHandler.Reset();
        serverHandler.Reset();
        client.Stop();
        client.Join();
        server.Stop();
        server.Join();
    }

    TEST(ListenerTest, PortAlreadyInUseThrows)
    {
        const uint16_t port = NextPort();
        RecordingHandler handler;
        Service first(1);
        first.AddListener("127.0.0.1", port, handler, kTestLimits, Core::TcpKeepAlive{});
        Service second(1);
        EXPECT_THROW(second.AddListener("127.0.0.1", port, handler, kTestLimits, Core::TcpKeepAlive{}), Core::CoreException);
        EXPECT_THROW(second.AddListener("not-an-ip", NextPort(), handler, kTestLimits, Core::TcpKeepAlive{}), Core::CoreException);
    }

    TEST_F(ServiceTest, SessionManagerTracksSessions)
    {
        StartServer();
        RawClient a;
        RawClient b;
        ASSERT_TRUE(a.Connect(_port));
        ASSERT_TRUE(b.Connect(_port));
        ASSERT_TRUE(WaitUntil([&] { return _handler.opened.load() == 2; }));

        Core::SessionManager manager;
        const auto first = _handler.Session(0);
        const auto second = _handler.Session(1);
        manager.Add(first);
        manager.Add(second);
        EXPECT_NE(first->Id(), second->Id()) << "세션 id 는 연결마다 다르다";
        EXPECT_EQ(manager.Count(), 2u);
        EXPECT_EQ(manager.Find(second->Id()), second);

        size_t visited = 0;
        manager.ForEach([&](const RecordingHandler::SPtr&) { ++visited; });
        EXPECT_EQ(visited, 2u);

        manager.Remove(first->Id());
        EXPECT_EQ(manager.Count(), 1u);
        EXPECT_EQ(manager.Find(first->Id()), nullptr);
    }

    // 연결이 살아 있는 채로 서비스를 멈춰도 제때 끝나고, 클라이언트는 끊김을 본다.
    TEST_F(ServiceTest, StopWithLiveSessionsReturnsAndDisconnectsPeers)
    {
        StartServer();
        RawClient client;
        ASSERT_TRUE(client.Connect(_port));
        ASSERT_TRUE(WaitUntil([&] { return _handler.opened.load() == 1; }));

        _handler.Reset();
        const auto started = std::chrono::steady_clock::now();
        _service->Stop();
        _service->Join();
        _service.reset();
        EXPECT_LT(std::chrono::steady_clock::now() - started, 3s);
        EXPECT_TRUE(client.WaitForPeerClose());
    }
}

namespace
{
    // Session 이 크게 밀렸던 송신 버퍼의 용량을 놓는 방법(리뷰 R13). "= {}" 는 initializer_list 대입이라 원소만 지우고
    // 용량은 그대로다 -- 그래서 빈 vector 를 이동 대입한다.
    TEST(SendBufferReleaseTest, BraceAssignKeepsCapacitySoTheSessionMoveAssignsAnEmptyVector)
    {
        std::vector<byte> braced(8 * 1024 * 1024);
        braced = {};
        EXPECT_GT(braced.capacity(), 0u) << "= {} 는 용량을 놓지 않는다";

        std::vector<byte> moved(8 * 1024 * 1024);
        moved = std::vector<byte>{};
        EXPECT_EQ(moved.capacity(), 0u);
    }

    // 다른 스레드가 Close 했지만 그 닫기(HandleClose)가 워커에서 돌기 전에, 이미 걸려 있던 수신이 데이터와 함께 완료되는 순서(3차 리뷰 C1-02).
    // 처리기 안 Close 는 다음 수신을 걸지 않아 이 순서가 없지만(CloseInsideHandlerDoesNotPostTheNextReceive), 다른 스레드의 Close
    // (예: Service::Stop 의 CloseAll)는 OnRecv 가 다음 수신을 건 뒤에 올 수 있다. 소켓 없는 세션의 워커를 일 하나로 막아 둔 채
    // Close 하면 닫기는 그 일 뒤에 줄 서므로, 막은 일 안에서 넣는 수신이 "닫기 전에 도착한 완료"가 된다.
    // 받은 것은 처리기로 가지 않고 받기 버퍼에도 쌓이지 않으며(꺼내지 않을 바이트), 받기 상한을 넘는 헤더가 와도 프레이밍 오류 로그가 없다.
    TEST(SessionReceiveAfterCloseTest, ReceiveCompletingAfterACloseFromAnotherThreadIsDropped)
    {
        RecordingHandler handler;
        Core::IoWorker worker{1};
        worker.Start();
        const auto session = std::make_shared<Core::Session>(worker, INVALID_SOCKET, Core::SessionId{1}, handler,
                                                             std::string{"127.0.0.1:50000"}, kTestLimits);

        // 온전한 프레임 하나 + 받기 상한을 넘는 본문 크기를 말하는 헤더.
        auto bytes = Core::BuildFrame(uint16_t{1}, Bytes("x"), TestSupport::kTestBodyLimit);
        const Core::PacketHeader tooLarge{.bodySize = TestSupport::kTestBodyLimit + 1, .id = 2};
        const auto* const headerBytes = reinterpret_cast<const byte*>(&tooLarge);
        bytes.insert(bytes.end(), headerBytes, headerBytes + Core::PacketHeader::HeaderSize());

        std::promise<void> release;
        const auto released = release.get_future().share();
        auto received = std::make_shared<std::promise<void>>();
        auto receivedFuture = received->get_future();
        worker.Post([session, released, bytes, received] {
            static_cast<void>(released.wait_for(5s));
            Core::SessionTestAccess::Receive(*session, bytes);
            received->set_value();
        });

        session->Close();   // 테스트 스레드 = 다른 스레드. 닫기는 위 일 뒤에 워커로 들어간다.
        testing::internal::CaptureStdout();
        release.set_value();
        const bool receivedInTime = receivedFuture.wait_for(5s) == std::future_status::ready;
        const auto buffered = Core::SessionTestAccess::BufferedReceiveBytes(session);   // 닫기까지 돈 뒤 읽는다
        const auto output = testing::internal::GetCapturedStdout();
        worker.Stop();
        worker.Join();

        ASSERT_TRUE(receivedInTime);
        ASSERT_TRUE(buffered.has_value());
        EXPECT_TRUE(handler.Frames().empty()) << "닫기로 한 연결에서 받은 프레임이 처리기로 갔다";
        EXPECT_EQ(*buffered, 0u) << "닫기로 한 연결의 수신을 받기 버퍼에 쌓았다";
        EXPECT_EQ(output.find("패킷 프레이밍 오류"), std::string::npos) << "닫기로 한 연결에 프레이밍 오류 로그를 냈다";
        EXPECT_EQ(handler.closed.load(), 1);
    }

    // 첫 패킷 표시(Session::TryMarkFirstPacket): 연결마다 처음 한 번만 true, 그 뒤로는 false(2차 리뷰 C1-06). 여러 스레드가 동시에 불러도
    // true 는 하나뿐이다. 다른 연결의 표시와 섞이지 않는다.
    TEST(SessionFirstPacketMarkTest, OnlyTheFirstCallPerSessionReturnsTrue)
    {
        RecordingHandler handler;
        Core::IoWorker worker{1};
        worker.Start();
        const auto first = std::make_shared<Core::Session>(worker, INVALID_SOCKET, Core::SessionId{1}, handler,
                                                           std::string{"127.0.0.1:50000"}, kTestLimits);
        const auto second = std::make_shared<Core::Session>(worker, INVALID_SOCKET, Core::SessionId{2}, handler,
                                                            std::string{"127.0.0.1:50001"}, kTestLimits);

        std::atomic<int32_t> trues{0};
        std::vector<std::jthread> threads;
        for (int32_t index = 0; index < 8; ++index)
        {
            threads.emplace_back([&first, &trues] {
                for (int32_t call = 0; call < 1000; ++call)
                {
                    if (first->TryMarkFirstPacket())
                    {
                        ++trues;
                    }
                }
            });
        }
        threads.clear();   // jthread 소멸 = join
        EXPECT_EQ(trues.load(), 1) << "여러 스레드가 불러도 처음 한 번만 true";
        EXPECT_FALSE(first->TryMarkFirstPacket());
        EXPECT_TRUE(second->TryMarkFirstPacket()) << "다른 연결은 따로 센다";
        EXPECT_FALSE(second->TryMarkFirstPacket());
        worker.Stop();
        worker.Join();
    }

    // TCP keepalive(Gateway 클라이언트 포트가 켠다): SetKeepAlive 가 켜기·idle·간격을 소켓에 건다. OS 가 돌려주는 값으로 본다
    // (TCP_KEEPIDLE·TCP_KEEPINTVL 은 초 단위로 읽힌다). 꺼진 설정은 소켓을 건드리지 않는다.
    TEST(TcpKeepAliveTest, SetKeepAliveAppliesIdleAndIntervalAndOffLeavesTheSocketAlone)
    {
        Core::InitWinsock();
        const auto readInt = [](const SOCKET socket, const int level, const int name)
        {
            DWORD value = 0;
            int length = sizeof(value);
            EXPECT_EQ(::getsockopt(socket, level, name, reinterpret_cast<char*>(&value), &length), 0) << ::WSAGetLastError();
            return value;
        };

        const SOCKET on = Core::CreateOverlappedSocket();
        ASSERT_NE(on, INVALID_SOCKET);
        EXPECT_TRUE(Core::SetKeepAlive(on, Core::TcpKeepAlive{.idle = 60s, .interval = 5s}));
        EXPECT_EQ(readInt(on, SOL_SOCKET, SO_KEEPALIVE), 1u);
        EXPECT_EQ(readInt(on, IPPROTO_TCP, TCP_KEEPIDLE), 60u);
        EXPECT_EQ(readInt(on, IPPROTO_TCP, TCP_KEEPINTVL), 5u);
        ::closesocket(on);

        const SOCKET off = Core::CreateOverlappedSocket();
        ASSERT_NE(off, INVALID_SOCKET);
        EXPECT_TRUE(Core::SetKeepAlive(off, Core::TcpKeepAlive{}));
        EXPECT_EQ(readInt(off, SOL_SOCKET, SO_KEEPALIVE), 0u);
        ::closesocket(off);
    }

    // 배선(Service::AddListener → Listener 생성자 → OnAccept 의 SetKeepAlive): AddListener 에 준 keepalive 가 실제로 받은 소켓까지
    // 걸리는지 본다. 받은 쪽 소켓은 세션의 워커에서 getsockopt 로 읽는다(SessionTestAccess::SocketOption). 끈 설정으로 연 포트의
    // 소켓은 꺼진 채다 -- 중간에 인자가 빠지면(꺼짐) 켠 쪽 검사가 실패한다(리뷰 C1-02).
    TEST(TcpKeepAliveTest, ListenerAppliesKeepAliveToAcceptedSockets)
    {
        RecordingHandler onHandler;
        RecordingHandler offHandler;
        Service service(1);
        const auto onPort = NextPort();
        const auto offPort = NextPort();
        service.AddListener("127.0.0.1", onPort, onHandler, kTestLimits, Core::TcpKeepAlive{.idle = 60s, .interval = 5s});
        service.AddListener("127.0.0.1", offPort, offHandler, kTestLimits, Core::TcpKeepAlive{});
        service.Start();

        RawClient onClient;
        RawClient offClient;
        ASSERT_TRUE(onClient.Connect(onPort));
        ASSERT_TRUE(offClient.Connect(offPort));
        ASSERT_TRUE(WaitUntil([&] { return onHandler.opened.load() == 1 && offHandler.opened.load() == 1; }));

        const auto on = onHandler.Session(0);
        EXPECT_EQ(Core::SessionTestAccess::SocketOption(on, SOL_SOCKET, SO_KEEPALIVE), std::optional<DWORD>{1u});
        EXPECT_EQ(Core::SessionTestAccess::SocketOption(on, IPPROTO_TCP, TCP_KEEPIDLE), std::optional<DWORD>{60u});
        EXPECT_EQ(Core::SessionTestAccess::SocketOption(on, IPPROTO_TCP, TCP_KEEPINTVL), std::optional<DWORD>{5u});

        const auto off = offHandler.Session(0);
        EXPECT_EQ(Core::SessionTestAccess::SocketOption(off, SOL_SOCKET, SO_KEEPALIVE), std::optional<DWORD>{0u});

        onHandler.Reset();
        offHandler.Reset();
        service.Stop();
        service.Join();
    }
}

namespace
{
    using namespace std::chrono_literals;

    // 12-07 리뷰 C1-07 재현(수정 전 RecvPayload = 10): 수신 한 번에 같은 크기 프레임 10개가 와도 본문 버퍼는 한 번만 커진다(재사용). 할당 계수기 RecvPayload 는
    // 실제로 버퍼를 새로 잡은 횟수만 세야 한다(프레임 수가 아니라).
    TEST(SessionRecvAllocCountTest, RecvPayloadCountsBufferGrowthNotFrames)
    {
        TestSupport::RecordingHandler handler;
        Core::IoWorker worker{1};
        worker.Start();
        const auto session = std::make_shared<Core::Session>(worker, INVALID_SOCKET, Core::SessionId{1}, handler,
                                                             std::string{"127.0.0.1:50000"}, TestSupport::kTestLimits);
        std::vector<byte> bytes;
        constexpr int kFrames = 10;
        for (int index = 0; index < kFrames; ++index)
        {
            const auto frame = Core::BuildFrame(uint16_t{1}, std::vector<byte>(100, byte{7}), TestSupport::kTestBodyLimit);
            bytes.insert(bytes.end(), frame.begin(), frame.end());
        }

        auto& counters = Core::AllocCounters::Instance();
        counters.SetEnabled(true);
        static_cast<void>(counters.Take());
        auto done = std::make_shared<std::promise<void>>();
        auto doneFuture = done->get_future();
        worker.Post([session, bytes, done] {
            Core::SessionTestAccess::Receive(*session, bytes);
            done->set_value();
        });
        const bool doneInTime = doneFuture.wait_for(5s) == std::future_status::ready;
        const auto values = counters.Take();
        counters.SetEnabled(false);
        session->Close();
        worker.Stop();
        worker.Join();

        ASSERT_TRUE(doneInTime);
        EXPECT_EQ(handler.Frames().size(), static_cast<size_t>(kFrames));
        EXPECT_EQ(values[static_cast<size_t>(Core::EAllocSite::RecvPayload)], 1u) << "같은 크기 본문 10개는 버퍼를 한 번만 잡는다";
    }
}

namespace
{
    // [Perf] 줄은 Info 다. 테스트 main 은 경고 이상만 남기므로(TestMain.cpp) 줄을 읽는 동안만 Info 를 켠다.
    struct InfoLogGuard
    {
        InfoLogGuard() { Core::Logger::Instance().Initialize({}, Core::ELogLevel::Info); }
        ~InfoLogGuard() { Core::Logger::Instance().Initialize({}, Core::ELogLevel::Warning); }

        InfoLogGuard(const InfoLogGuard&) = delete;
        InfoLogGuard& operator=(const InfoLogGuard&) = delete;
        InfoLogGuard(InfoLogGuard&&) = delete;
        InfoLogGuard& operator=(InfoLogGuard&&) = delete;
    };

    // "Key : 값" 의 값. 없으면 빈 문자열.
    [[nodiscard]] std::string PerfField(const std::string& line, const std::string& key)
    {
        const auto marker = key + " : ";
        const auto at = line.find(marker);
        if (at == std::string::npos)
        {
            return {};
        }
        const auto begin = at + marker.size();
        const auto end = line.find_first_of(",\r\n", begin);
        return line.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
    }

    // [Perf] 네트워크 줄(Service::LogPerf, 12-07 리뷰 C1-13): 앞 호출 뒤로 흘러간 양(TrafficStats 차이)만 찍고, 다음 호출은 그 뒤 몫만.
    TEST(ServiceLogPerfTest, LogsTheTrafficSinceTheLastCall)
    {
        const InfoLogGuard info;
        auto& traffic = Core::TrafficStats::Instance();
        traffic.SetEnabled(true);
        Core::Service service{1};
        traffic.OnEnqueued(10);
        traffic.OnEnqueued(30);
        traffic.OnSent(40);
        traffic.OnReceived(64, 2);

        testing::internal::CaptureStdout();
        service.LogPerf();
        const auto first = testing::internal::GetCapturedStdout();
        traffic.OnReceived(16, 1);
        testing::internal::CaptureStdout();
        service.LogPerf();
        const auto second = testing::internal::GetCapturedStdout();
        traffic.SetEnabled(false);

        EXPECT_EQ(PerfField(first, "Enq"), "2") << first;
        EXPECT_EQ(PerfField(first, "EnqBytes"), "40");
        EXPECT_EQ(PerfField(first, "Sends"), "1");
        EXPECT_EQ(PerfField(first, "SentBytes"), "40");
        EXPECT_EQ(PerfField(first, "RecvFrames"), "2");
        EXPECT_EQ(PerfField(first, "RecvBytes"), "64");
        EXPECT_EQ(PerfField(second, "Enq"), "0") << second;
        EXPECT_EQ(PerfField(second, "RecvFrames"), "1");
        EXPECT_EQ(PerfField(second, "RecvBytes"), "16");
    }
}
