#include <gtest/gtest.h>

#include "TestSupport.h"

#include "Server/Core/Src/Metrics/AllocCounters.h"
#include "Server/Core/Src/Network/SendStats.h"
#include "Server/Core/Src/Network/TrafficStats.h"
#include "Server/Core/Src/Network/Service.h"
#include "Server/Core/Src/Network/SessionManager.h"
#include "Server/Core/Src/Network/WinsockExtensions.h"
#include "Server/Core/Tests/SessionTestAccess.h"

// 실제 소켓으로 시험한다. 서버 반대편은 블로킹 Winsock 클라이언트(TestSupport::RawClient)다.
namespace
{
    using namespace std::chrono_literals;
    using Core::Service;
    using TestSupport::Bytes;
    using TestSupport::BytesOf;
    using TestSupport::NextPort;
    using TestSupport::RawClient;
    using TestSupport::RecordingHandler;
    using TestSupport::TryWaitUntil;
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
        Service::UPtr _service;
        uint16_t _port{};
    };

    TEST_F(ServiceTest, AcceptAndEchoRoundTrip)
    {
        _handler.SetEcho(true);
        StartServer();

        RawClient client;
        ASSERT_TRUE(client.TryConnect(_port));
        ASSERT_TRUE(TryWaitUntil([&] { return _handler.OpenedCount() == 1; }));
        EXPECT_FALSE(_handler.Session(0)->RemoteAddress().empty());

        ASSERT_TRUE(client.TrySendFrame(7, Bytes("hello")));
        const auto frame = client.ReceiveFrame();
        ASSERT_TRUE(frame.has_value());
        EXPECT_EQ(frame->id, 7);
        EXPECT_EQ(frame->payloadBytes, Bytes("hello"));
    }

    TEST_F(ServiceTest, CoalescedAndFragmentedFramesAreReassembled)
    {
        StartServer();
        RawClient client;
        ASSERT_TRUE(client.TryConnect(_port));

        std::vector<byte> burstBytes;
        for (uint16_t id = 1; id <= 100; ++id)
        {
            const auto frameBytes = Core::BuildFrame(id, BytesOf(uint32_t{id} * 10u), TestSupport::kTestBodyLimit);
            burstBytes.insert(burstBytes.end(), frameBytes.begin(), frameBytes.end());
        }
        ASSERT_TRUE(client.TrySendAll(burstBytes));

        const auto lastBytes = Core::BuildFrame(uint16_t{101}, Bytes("tail-bytes"), TestSupport::kTestBodyLimit);
        for (const auto b : lastBytes)
        {
            ASSERT_TRUE(client.TrySendAll(std::span(&b, 1)));
            std::this_thread::sleep_for(1ms);
        }

        ASSERT_TRUE(TryWaitUntil([&] { return _handler.PacketCount() == 101; }));
        const auto frames = _handler.Frames();
        for (uint16_t id = 1; id <= 100; ++id)
        {
            EXPECT_EQ(frames[id - 1u].id, id);
            EXPECT_EQ(frames[id - 1u].payloadBytes, BytesOf(uint32_t{id} * 10u));
        }
        EXPECT_EQ(frames[100].payloadBytes, Bytes("tail-bytes"));
    }

    // 클라이언트가 처음엔 읽지 않아(받기 버퍼 8KB) 약 16MB 송신이 소켓 버퍼에 막혀 부분 완료되게 한다.
    TEST_F(ServiceTest, LargeOutboundBurstArrivesCompleteAndInOrder)
    {
        constexpr uint32_t kFrames = 2'000;
        constexpr size_t kBody = 8'000;
        _handler.SetOnPacket([](const Core::Session::SPtr& session, const Core::PacketHeader&,
                                std::span<const byte>) {
            std::vector<byte> bodyBytes(kBody);
            for (uint32_t i = 0; i < kFrames; ++i)
            {
                std::memcpy(bodyBytes.data(), &i, sizeof(i));
                bodyBytes[kBody - 1] = static_cast<byte>(i & 0xFF);
                session->TrySendPacket(uint16_t{3}, bodyBytes);
            }
        });
        StartServer();

        RawClient client;
        ASSERT_TRUE(client.TryConnect(_port));
        client.SetReceiveBuffer(8 * 1024);
        ASSERT_TRUE(client.TrySendFrame(1, {}));
        // 서버 송신이 막히는 동안 큐가 쌓인다
        std::this_thread::sleep_for(300ms);

        for (uint32_t i = 0; i < kFrames; ++i)
        {
            const auto frame = client.ReceiveFrame();
            ASSERT_TRUE(frame.has_value()) << "i=" << i;
            ASSERT_EQ(frame->payloadBytes.size(), kBody);
            uint32_t sequence{};
            std::memcpy(&sequence, frame->payloadBytes.data(), sizeof(sequence));
            ASSERT_EQ(sequence, i);
            ASSERT_EQ(frame->payloadBytes[kBody - 1], static_cast<byte>(i & 0xFF));
        }
    }

    TEST_F(ServiceTest, ConcurrentSendsFromManyThreadsKeepFramesIntactAndPerThreadOrder)
    {
        StartServer();
        RawClient client;
        ASSERT_TRUE(client.TryConnect(_port));
        ASSERT_TRUE(TryWaitUntil([&] { return _handler.OpenedCount() == 1; }));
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
                        // 256바이트: 스레드·순번 + 채움
                        std::array<int32_t, 64> bodyValues{};
                        bodyValues.fill(t * 1'000'000 + i);
                        session->TrySendPacket(static_cast<uint16_t>(100 + t), std::as_bytes(std::span(bodyValues)));
                    }
                });
            }
        }

        std::array<int32_t, kThreads> nextSequences{};
        for (int32_t n = 0; n < kThreads * kPerThread; ++n)
        {
            const auto frame = client.ReceiveFrame();
            ASSERT_TRUE(frame.has_value()) << "n=" << n;
            const int32_t thread = frame->id - 100;
            ASSERT_GE(thread, 0);
            ASSERT_LT(thread, kThreads);
            ASSERT_EQ(frame->payloadBytes.size(), 256u);
            std::array<int32_t, 64> bodyValues{};
            std::memcpy(bodyValues.data(), frame->payloadBytes.data(), sizeof(bodyValues));
            const int32_t expected = thread * 1'000'000 + nextSequences[static_cast<size_t>(thread)];
            ASSERT_TRUE(std::ranges::all_of(bodyValues, [&](const int32_t v) { return v == expected; }))
                << "프레임이 섞였거나 순서가 바뀌었다 thread=" << thread;
            ++nextSequences[static_cast<size_t>(thread)];
        }
    }

    // 걸린 시간은 [SEND] 줄에 찍기만 한다(판정하지 않음).
    TEST_F(ServiceTest, ManySmallFramesFromManyThreadsAreBatchedAndStatsReturnToZero)
    {
        StartServer();
        RawClient client;
        ASSERT_TRUE(client.TryConnect(_port));
        ASSERT_TRUE(TryWaitUntil([&] { return _handler.OpenedCount() == 1; }));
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
                    session->TrySendPacket(static_cast<uint16_t>(100 + t), std::as_bytes(std::span(&value, 1)));
                }
            });
        }

        std::array<int32_t, kThreads> nextSequences{};
        for (int32_t n = 0; n < kThreads * kPerThread; ++n)
        {
            const auto frame = client.ReceiveFrame();
            ASSERT_TRUE(frame.has_value()) << "n=" << n;
            const int32_t thread = frame->id - 100;
            ASSERT_GE(thread, 0);
            ASSERT_LT(thread, kThreads);
            ASSERT_EQ(frame->payloadBytes.size(), sizeof(int32_t));
            int32_t value{};
            std::memcpy(&value, frame->payloadBytes.data(), sizeof(value));
            ASSERT_EQ(value, thread * 1'000'000 + nextSequences[static_cast<size_t>(thread)]) << "thread=" << thread;
            ++nextSequences[static_cast<size_t>(thread)];
        }
        const auto elapsed = std::chrono::steady_clock::now() - started;
        senders.clear();

        EXPECT_TRUE(TryWaitUntil([] { return Core::SendStats::Instance().PendingFrames() == 0; }))
            << "남은 적체 " << Core::SendStats::Instance().PendingFrames();
        std::cout << "[SEND] 프레임 " << kThreads * kPerThread << "개 "
                  << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << "ms\n";
    }

    // 헤더만 보내도 끊긴다 = 본문을 버퍼에 쌓기 전에 끊는다.
    TEST_F(ServiceTest, OversizedFrameClosesOnlyThatSession)
    {
        _handler.SetEcho(true);
        StartServer(2, Core::PacketLimits{.maxReceiveBody = 64 * 1024, .maxSendBody = TestSupport::kTestBodyLimit});

        RawClient bad;
        ASSERT_TRUE(bad.TryConnect(_port));
        Core::PacketHeader header{};
        header.bodySize = 64 * 1024 + 1;
        header.id = 1;
        ASSERT_TRUE(bad.TrySendAll(BytesOf(header)));
        EXPECT_TRUE(bad.TryWaitForPeerClose());
        ASSERT_TRUE(TryWaitUntil([&] { return _handler.ClosedCount() == 1; }));

        RawClient good;
        ASSERT_TRUE(good.TryConnect(_port));
        ASSERT_TRUE(good.TrySendFrame(2, Bytes("still alive")));
        const auto frame = good.ReceiveFrame();
        ASSERT_TRUE(frame.has_value());
        EXPECT_EQ(frame->payloadBytes, Bytes("still alive"));
    }

    TEST_F(ServiceTest, BodyAbove64KbRoundTripsOnLinkConfiguredFor1Mb)
    {
        _handler.SetEcho(true);
        StartServer();

        RawClient client;
        ASSERT_TRUE(client.TryConnect(_port));
        for (const size_t size : {size_t{64 * 1024 + 1}, size_t{300'000}, size_t{TestSupport::kTestBodyLimit}})
        {
            std::vector<byte> bodyBytes(size);
            for (size_t i = 0; i < size; ++i)
            {
                bodyBytes[i] = static_cast<byte>(i * 7);
            }
            ASSERT_TRUE(client.TrySendFrame(5, bodyBytes));
            const auto frame = client.ReceiveFrame();
            ASSERT_TRUE(frame.has_value()) << "size=" << size;
            EXPECT_EQ(frame->id, 5);
            EXPECT_EQ(frame->payloadBytes, bodyBytes) << "size=" << size;
        }
        EXPECT_EQ(_handler.ClosedCount(), 0);
    }

    // 받기(1MB)와 보내기(64KB)가 다른 연결 = Gateway 클라이언트 포트의 반대 방향 꼴.
    TEST_F(ServiceTest, SendOverTheLimitIsRefusedAndTheLinkStaysUp)
    {
        constexpr uint32_t kSendLimit = 64 * 1024;
        _handler.SetOnPacket([](const Core::Session::SPtr& session, const Core::PacketHeader&, std::span<const byte>) {
            session->TrySendPacket(uint16_t{1}, std::vector<byte>(kSendLimit + 1));
            const auto tooBigBytes = Core::BuildFrame(uint16_t{2}, std::vector<byte>(kSendLimit + 1), kSendLimit + 1);
            session->SendFrames(tooBigBytes);
            const auto cutBytes = Core::BuildFrame(uint16_t{3}, Bytes("cut"), kSendLimit);
            // 경계가 안 맞는 덩어리도 버린다
            session->SendFrames(std::span(cutBytes).first(cutBytes.size() - 1));
            session->TrySendPacket(uint16_t{4}, std::vector<byte>(kSendLimit));
            const auto okBytes = Core::BuildFrame(uint16_t{5}, Bytes("ok"), kSendLimit);
            session->SendFrames(okBytes);
        });
        StartServer(2, Core::PacketLimits{.maxReceiveBody = TestSupport::kTestBodyLimit, .maxSendBody = kSendLimit});

        RawClient client;
        ASSERT_TRUE(client.TryConnect(_port));
        ASSERT_TRUE(client.TrySendFrame(9, Bytes("go")));

        const auto first = client.ReceiveFrame();
        ASSERT_TRUE(first.has_value());
        EXPECT_EQ(first->id, 4) << "상한을 넘은 1·2번과 잘린 3번은 오지 않는다";
        EXPECT_EQ(first->payloadBytes.size(), kSendLimit);
        const auto second = client.ReceiveFrame();
        ASSERT_TRUE(second.has_value());
        EXPECT_EQ(second->id, 5);
        EXPECT_EQ(second->payloadBytes, Bytes("ok"));
        EXPECT_EQ(_handler.ClosedCount(), 0) << "보내기 거절은 연결을 끊지 않는다";
    }

    TEST_F(ServiceTest, PeerDisconnectNotifiesOnceAndLaterSendIsSafe)
    {
        StartServer();
        {
            RawClient client;
            ASSERT_TRUE(client.TryConnect(_port));
            ASSERT_TRUE(TryWaitUntil([&] { return _handler.OpenedCount() == 1; }));
        // 닫힘
        }
        ASSERT_TRUE(TryWaitUntil([&] { return _handler.ClosedCount() == 1; }));
        EXPECT_EQ(_handler.ClosedLocally(), std::vector<bool>{false}) << "상대가 끊은 것은 스스로 닫음이 아니다";

        const auto session = _handler.Session(0);
        for (int32_t i = 0; i < 100; ++i)
        {
            session->TrySendPacket(uint16_t{1}, Bytes("into the void"));
        }
        session->Close();
        std::this_thread::sleep_for(100ms);
        EXPECT_EQ(_handler.ClosedCount(), 1);
    }

    TEST_F(ServiceTest, ServerCloseDisconnectsPeerOnce)
    {
        StartServer();
        RawClient client;
        ASSERT_TRUE(client.TryConnect(_port));
        ASSERT_TRUE(TryWaitUntil([&] { return _handler.OpenedCount() == 1; }));

        const auto session = _handler.Session(0);
        session->Close();
        session->Close();
        EXPECT_TRUE(client.TryWaitForPeerClose());
        ASSERT_TRUE(TryWaitUntil([&] { return _handler.ClosedCount() == 1; }));
        std::this_thread::sleep_for(50ms);
        EXPECT_EQ(_handler.ClosedCount(), 1);
        // 서버가 종료 때 남기는 World 링크 로그 수준이 이 판정에 기댄다(W2ZHandler 등).
        EXPECT_EQ(_handler.ClosedLocally(), std::vector<bool>{true});
    }

    // Gateway 가 금지 패킷에서 끊을 때 그 뒤에 붙여 보낸 패킷이 World 로 새지 않게 하는 자리다.
    // 프레임 넷을 send 한 번으로 보낸다(루프백이라 보통 수신 한 번에 다 온다). 다음 조각으로 오는 경우는 아래 테스트.
    TEST_F(ServiceTest, CloseInsideHandlerStopsTheRestOfTheSameChunk)
    {
        _handler.SetOnPacket(
            [](const Core::Session::SPtr& session, const Core::PacketHeader& header, std::span<const byte>)
        {
            if (header.id == 2)
            {
                session->Close();
            }
        });
        StartServer();

        RawClient client;
        ASSERT_TRUE(client.TryConnect(_port));
        std::vector<byte> burstBytes;
        for (const uint16_t id : {uint16_t{1}, uint16_t{2}, uint16_t{3}, uint16_t{4}})
        {
            const auto frameBytes = Core::BuildFrame(id, Bytes("x"), TestSupport::kTestBodyLimit);
            burstBytes.insert(burstBytes.end(), frameBytes.begin(), frameBytes.end());
        }
        ASSERT_TRUE(client.TrySendAll(burstBytes));

        EXPECT_TRUE(client.TryWaitForPeerClose());
        ASSERT_TRUE(TryWaitUntil([&] { return _handler.ClosedCount() == 1; }));
        std::this_thread::sleep_for(50ms);

        const auto frames = _handler.Frames();
        ASSERT_EQ(frames.size(), 2u) << "닫은 프레임(2) 뒤의 3·4 는 처리기로 오면 안 된다";
        EXPECT_EQ(frames[0].id, 1);
        EXPECT_EQ(frames[1].id, 2);
    }

    // Session::OnRecv 끝의 닫힘 확인을 지킨다. "수신이 걸렸는가"를 직접 본다: 처리기가 Close 한 바로 뒤 워커에 확인 일을 넣으면
    // 워커는 넣은 순서대로 돌므로 그 일은 닫기 다음, (확인이 없다면) OnRecv 가 건 수신의 완료·취소보다 앞에 돈다.
    // 처리기에 3 이 없고 받기 버퍼가 빈 것만으로는 가르지 못한다: OnRecv 맨 앞 확인(SessionReceiveAfterCloseTest)이 지켜 줘 끝의 확인을 지워도 통과한다.
    // 처리기가 멈춘 동안 프레임 3 을 따로 보내, 걸었다면 그 수신이 데이터와 함께 바로 끝나는 순서도 만든다.
    TEST_F(ServiceTest, CloseInsideHandlerDoesNotPostTheNextReceive)
    {
        auto entered = std::make_shared<std::atomic<bool>>(false);
        std::promise<void> release;
        const auto released = release.get_future().share();
        auto pendingReceive = std::make_shared<std::promise<std::future<bool>>>();
        auto pendingReceiveProbe = pendingReceive->get_future();
        _handler.SetOnPacket(
            [entered, released, pendingReceive](const Core::Session::SPtr& session, const Core::PacketHeader& header,
                                                std::span<const byte>)
        {
            if (header.id == 2)
            {
                session->Close();
                pendingReceive->set_value(Core::SessionTestAccess::PostHasPendingReceive(session));
                entered->store(true);
                static_cast<void>(released.wait_for(5s));
            }
        });
        StartServer(1);

        RawClient client;
        ASSERT_TRUE(client.TryConnect(_port));
        std::vector<byte> firstBytes;
        for (const uint16_t id : {uint16_t{1}, uint16_t{2}})
        {
            const auto frameBytes = Core::BuildFrame(id, Bytes("x"), TestSupport::kTestBodyLimit);
            firstBytes.insert(firstBytes.end(), frameBytes.begin(), frameBytes.end());
        }
        ASSERT_TRUE(client.TrySendAll(firstBytes));
        ASSERT_TRUE(TryWaitUntil([&] { return entered->load(); }));

        // 처리기가 Close 한 뒤 멈춰 있는 사이에 다음 조각. 루프백이라 기다리는 동안 서버 소켓에 도착한다.
        ASSERT_TRUE(client.TrySendAll(Core::BuildFrame(uint16_t{3}, Bytes("x"), TestSupport::kTestBodyLimit)));
        std::this_thread::sleep_for(100ms);
        release.set_value();

        // 처리기가 위에서 채웠다(entered 확인 뒤)
        auto probe = pendingReceiveProbe.get();
        ASSERT_EQ(probe.wait_for(5s), std::future_status::ready);
        EXPECT_FALSE(probe.get()) << "처리기 안 Close 뒤 OnRecv 가 다음 수신을 걸었다";

        ASSERT_TRUE(TryWaitUntil([&] { return _handler.ClosedCount() == 1; }));
        const auto session = _handler.Session(0);
        ASSERT_NE(session, nullptr);
        const auto buffered = Core::SessionTestAccess::BufferedReceiveBytes(session);
        ASSERT_TRUE(buffered.has_value());
        EXPECT_EQ(*buffered, 0u) << "닫기로 한 연결의 뒤 조각을 받기 버퍼에 쌓았다";

        const auto frames = _handler.Frames();
        ASSERT_EQ(frames.size(), 2u) << "닫은 뒤 따로 온 조각(3)은 처리기로 오면 안 된다";
        EXPECT_EQ(frames[0].id, 1);
        EXPECT_EQ(frames[1].id, 2);
        EXPECT_EQ(_handler.ClosedCount(), 1);
    }

    TEST_F(ServiceTest, ManyClientsAreServedAndSpreadAcrossWorkers)
    {
        constexpr int32_t kClients = 40;
        _handler.SetEcho(true);
        StartServer(4);

        std::vector<RawClient::UPtr> clients;
        for (int32_t i = 0; i < kClients; ++i)
        {
            auto client = std::make_unique<RawClient>();
            ASSERT_TRUE(client->TryConnect(_port));
            clients.push_back(std::move(client));
        }
        for (int32_t i = 0; i < kClients; ++i)
        {
            ASSERT_TRUE(clients[static_cast<size_t>(i)]->TrySendFrame(9, BytesOf(i)));
        }
        for (int32_t i = 0; i < kClients; ++i)
        {
            const auto frame = clients[static_cast<size_t>(i)]->ReceiveFrame();
            ASSERT_TRUE(frame.has_value()) << "client " << i;
            EXPECT_EQ(frame->payloadBytes, BytesOf(i));
        }
        EXPECT_EQ(_handler.OpenedCount(), kClients);
    }

    TEST(ConnectorTest, RetriesUntilListenerAppearsThenExchangesPackets)
    {
        const uint16_t port = NextPort();
        RecordingHandler serverHandler;
        serverHandler.SetEcho(true);
        RecordingHandler clientHandler;

        // 연결하는 쪽을 먼저 띄운다. 리스너가 없으니 실패하고 2초 뒤 다시 시도해야 한다.
        Service client(1);
        client.AddConnector("127.0.0.1", port, clientHandler, kTestLimits);
        client.Start();
        std::this_thread::sleep_for(300ms);
        EXPECT_EQ(clientHandler.OpenedCount(), 0);

        Service server(1);
        server.AddListener("127.0.0.1", port, serverHandler, kTestLimits, Core::TcpKeepAlive{});
        server.Start();

        ASSERT_TRUE(TryWaitUntil([&] { return clientHandler.OpenedCount() == 1; }, 5s)) << "재시도로 붙어야 한다";
        ASSERT_TRUE(TryWaitUntil([&] { return serverHandler.OpenedCount() == 1; }));

        clientHandler.Session(0)->TrySendPacket(uint16_t{42}, Bytes("via connector"));
        ASSERT_TRUE(TryWaitUntil([&] { return clientHandler.PacketCount() == 1; }));
        const auto frames = clientHandler.Frames();
        EXPECT_EQ(frames[0].id, 42);
        EXPECT_EQ(frames[0].payloadBytes, Bytes("via connector"));

        clientHandler.Reset();
        serverHandler.Reset();
        client.Stop();
        client.Join();
        server.Stop();
        server.Join();
    }

    // 봇처럼 실행 중에 연결을 여는 길: 연결마다 handler 가 따로이고, 그만두면(Stop) 더 붙지 않는다.
    TEST(ConnectorTest, ConnectAfterStartOpensOneLinkPerHandlerAndStopEndsRetry)
    {
        const uint16_t port = NextPort();
        RecordingHandler serverHandler;
        serverHandler.SetEcho(true);
        Service server(1);
        server.AddListener("127.0.0.1", port, serverHandler, kTestLimits, Core::TcpKeepAlive{});
        server.Start();

        Service client(1);
        RecordingHandler beforeStart;
        EXPECT_THROW((void)client.Connect("127.0.0.1", port, beforeStart, kTestLimits), std::logic_error);
        client.Start();

        RecordingHandler first;
        RecordingHandler second;
        (void)client.Connect("127.0.0.1", port, first, kTestLimits);
        (void)client.Connect("127.0.0.1", port, second, kTestLimits);
        ASSERT_TRUE(TryWaitUntil([&] { return first.OpenedCount() == 1 && second.OpenedCount() == 1; }));
        ASSERT_TRUE(TryWaitUntil([&] { return serverHandler.OpenedCount() == 2; }));

        first.Session(0)->TrySendPacket(uint16_t{7}, Bytes("first"));
        second.Session(0)->TrySendPacket(uint16_t{8}, Bytes("second"));
        ASSERT_TRUE(TryWaitUntil([&] { return first.PacketCount() == 1 && second.PacketCount() == 1; }));
        EXPECT_EQ(first.Frames()[0].payloadBytes, Bytes("first"));
        EXPECT_EQ(second.Frames()[0].payloadBytes, Bytes("second"));

        // 아무도 듣지 않는 포트: 재시도 중에 Stop 하면 끝난다.
        RecordingHandler nobody;
        const auto pending = client.Connect("127.0.0.1", NextPort(), nobody, kTestLimits);
        EXPECT_FALSE(pending->IsFinished());
        pending->Stop();
        EXPECT_TRUE(pending->IsFinished());

        first.Reset();
        second.Reset();
        serverHandler.Reset();
        client.Stop();
        client.Join();
        server.Stop();
        server.Join();
    }

    // Stop 이 지나간 뒤 연 연결은 Stop 을 받지 못해 멈춘 완료 포트에 재시도를 건다.
    TEST(ConnectorTest, ConnectAfterStopThrows)
    {
        Service client(1);
        client.Start();
        client.Stop();
        RecordingHandler late;
        EXPECT_THROW((void)client.Connect("127.0.0.1", NextPort(), late, kTestLimits), std::logic_error);
        client.Join();
    }

    // 핸들러를 놓았다 = Stop 뒤로 그 핸들러를 다시 부르지 않는다. 열린 적 없는 연결의 핸들러를 지워도 되는 신호다.
    TEST(ConnectorTest, HandlerIsReleasedOnlyAfterStopAndNoCallbackIsRunning)
    {
        Service client(1);
        client.Start();
        RecordingHandler nobody;
        const auto pending = client.Connect("127.0.0.1", NextPort(), nobody, kTestLimits);
        EXPECT_FALSE(pending->IsHandlerReleased()) << "재시도 중에는 열릴 수 있다";
        pending->Stop();
        EXPECT_TRUE(pending->IsHandlerReleased());
        EXPECT_EQ(nobody.OpenedCount(), 0);
        client.Stop();
        client.Join();
    }

    // "맺었다"를 본 쪽(BotServer 의 World 다시 연결)이 아직 열림 통지 전이면 링크가 없다고 여겨 두 번째 연결을 연다.
    TEST(ConnectorTest, FinishedIsSetOnlyAfterTheOpenCallbackReturns)
    {
        struct ProbeHandler final : Core::IPacketHandler
        {
            std::atomic<Core::Connector*> connector{nullptr};
            std::atomic<int32_t> finishedSeenInOpen{-1};
            std::atomic<int32_t> opened{0};
            Core::Session::SPtr session;

            void OnSessionOpened(const Core::Session::SPtr& opening) override
            {
                for (int32_t i = 0; i < 2000 && connector.load() == nullptr; ++i)
                {
                    std::this_thread::sleep_for(1ms);
                }
                const auto* probed = connector.load();
                finishedSeenInOpen = probed != nullptr && probed->IsFinished() ? 1 : 0;
                session = opening;
                opened = 1;
            }
            void OnPacket(const Core::Session::SPtr&, const Core::PacketHeader&, std::span<const byte>) override {}
            void OnClosed(const Core::Session::SPtr&, const std::error_code&) override {}
        };

        const uint16_t port = NextPort();
        RecordingHandler serverHandler;
        Service server(1);
        server.AddListener("127.0.0.1", port, serverHandler, kTestLimits, Core::TcpKeepAlive{});
        server.Start();
        ProbeHandler probe;
        Service client(1);
        client.Start();
        const auto connector = client.Connect("127.0.0.1", port, probe, kTestLimits);
        probe.connector = connector.get();
        ASSERT_TRUE(TryWaitUntil([&] { return probe.opened.load() == 1; }));
        EXPECT_EQ(probe.finishedSeenInOpen.load(), 0) << "열림 통지가 끝나기 전에는 맺었다고 보이지 않는다";
        EXPECT_TRUE(connector->IsFinished());

        probe.session.reset();
        serverHandler.Reset();
        client.Stop();
        client.Join();
        server.Stop();
        server.Join();
    }

    // Stop 이 연결 시작(DoConnect)의 "멈췄나" 검사와 소켓 등록 사이에 끼면, 걸린 ConnectEx 가 멈춘 완료 포트에 남아
    // Connector 가 자기를 붙잡은 채(keepAlive) 풀리지 않는다.
    TEST(ConnectorTest, ConnectRacingStopLeavesNoConnectorHeldByAPendingConnect)
    {
        // 응답이 오지 않는 주소: 걸린 ConnectEx 는 Stop 이 소켓을 닫아야만 끝난다(루프백의 닫힌 포트는 바로 거절돼 남지 않는다).
        constexpr const char* kBlackHole = "10.255.255.1";
        size_t held = 0;
        for (int32_t round = 0; round < 40; ++round)
        {
            // 핸들러·연결 목록이 서비스보다 오래 산다: 서비스(워커)가 없어질 때 남은 완료를 버려(Discard) 붙잡은 것을 놓는다.
            std::vector<RecordingHandler::UPtr> handlers;
            std::vector<Core::Connector::SPtr> connectors;
            {
                Service client(1);
                client.Start();
                std::atomic<bool> shouldGo{false};
                const uint16_t nobody = NextPort();
                std::thread connecting([&]
                {
                    while (!shouldGo.load()) {}
                    for (;;)
                    {
                        handlers.push_back(std::make_unique<RecordingHandler>());
                        try
                        {
                            connectors.push_back(client.Connect(kBlackHole, nobody, *handlers.back(), kTestLimits));
                        }
                        catch (const std::logic_error&)
                        {
                            return;
                        }
                    }
                });
                shouldGo = true;
                std::this_thread::sleep_for(std::chrono::microseconds{200 + round * 37});
                client.Stop();
                connecting.join();
                client.Join();
            }
            held += static_cast<size_t>(std::ranges::count_if(connectors, [](const auto& connector)
            {
                return connector.use_count() > 1;
            }));
        }
        EXPECT_EQ(held, 0u);
    }

    TEST(ListenerTest, PortAlreadyInUseThrows)
    {
        const uint16_t port = NextPort();
        RecordingHandler handler;
        Service first(1);
        first.AddListener("127.0.0.1", port, handler, kTestLimits, Core::TcpKeepAlive{});
        Service second(1);
        EXPECT_THROW(second.AddListener("127.0.0.1", port, handler, kTestLimits, Core::TcpKeepAlive{}),
                     Core::CoreException);
        EXPECT_THROW(second.AddListener("not-an-ip", NextPort(), handler, kTestLimits, Core::TcpKeepAlive{}),
                     Core::CoreException);
    }

    TEST_F(ServiceTest, SessionManagerTracksSessions)
    {
        StartServer();
        RawClient a;
        RawClient b;
        ASSERT_TRUE(a.TryConnect(_port));
        ASSERT_TRUE(b.TryConnect(_port));
        ASSERT_TRUE(TryWaitUntil([&] { return _handler.OpenedCount() == 2; }));

        Core::SessionManager manager;
        const auto first = _handler.Session(0);
        const auto second = _handler.Session(1);
        manager.Add(first);
        manager.Add(second);
        EXPECT_NE(first->Id(), second->Id()) << "세션 id 는 연결마다 다르다";
        EXPECT_EQ(manager.Count(), 2u);
        EXPECT_EQ(manager.Find(second->Id()), second);

        size_t visited = 0;
        manager.ForEach([&](const Core::Session::SPtr&) { ++visited; });
        EXPECT_EQ(visited, 2u);

        manager.Remove(first->Id());
        EXPECT_EQ(manager.Count(), 1u);
        EXPECT_EQ(manager.Find(first->Id()), nullptr);
    }

    TEST_F(ServiceTest, StopWithLiveSessionsReturnsAndDisconnectsPeers)
    {
        StartServer();
        RawClient client;
        ASSERT_TRUE(client.TryConnect(_port));
        ASSERT_TRUE(TryWaitUntil([&] { return _handler.OpenedCount() == 1; }));

        _handler.Reset();
        const auto started = std::chrono::steady_clock::now();
        _service->Stop();
        _service->Join();
        _service.reset();
        EXPECT_LT(std::chrono::steady_clock::now() - started, 3s);
        EXPECT_TRUE(client.TryWaitForPeerClose());
        EXPECT_EQ(_handler.ClosedLocally(), std::vector<bool>{true}) << "Stop 이 닫은 연결은 스스로 닫음이다";
    }
}

namespace
{
    // Session 이 크게 밀렸던 송신 버퍼의 용량을 놓는 방법: "= {}" 는 initializer_list 대입이라 용량이 남아 빈 vector 를 이동 대입한다.
    TEST(SendBufferReleaseTest, BraceAssignKeepsCapacitySoTheSessionMoveAssignsAnEmptyVector)
    {
        std::vector<byte> bracedBytes(8 * 1024 * 1024);
        bracedBytes = {};
        EXPECT_GT(bracedBytes.capacity(), 0u) << "= {} 는 용량을 놓지 않는다";

        std::vector<byte> movedBytes(8 * 1024 * 1024);
        movedBytes = std::vector<byte>{};
        EXPECT_EQ(movedBytes.capacity(), 0u);
    }

    // 다른 스레드의 Close(예: Service::Stop 의 CloseAll)는 OnRecv 가 다음 수신을 건 뒤에 올 수 있어, 닫기(HandleClose)가 워커에서 돌기 전에
    // 걸린 수신이 데이터와 함께 완료될 수 있다. 워커를 일 하나로 막아 둔 채 Close 하면 닫기가 그 일 뒤에 줄 서 막은 일 안의 수신이 그 순서가 된다.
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

        // 테스트 스레드 = 다른 스레드. 닫기는 위 일 뒤에 워커로 들어간다.
        session->Close();
        testing::internal::CaptureStdout();
        release.set_value();
        const bool isReceivedInTime = receivedFuture.wait_for(5s) == std::future_status::ready;
        // 닫기까지 돈 뒤 읽는다
        const auto buffered = Core::SessionTestAccess::BufferedReceiveBytes(session);
        const auto output = testing::internal::GetCapturedStdout();
        worker.Stop();
        worker.Join();

        ASSERT_TRUE(isReceivedInTime);
        ASSERT_TRUE(buffered.has_value());
        EXPECT_TRUE(handler.Frames().empty()) << "닫기로 한 연결에서 받은 프레임이 처리기로 갔다";
        EXPECT_EQ(*buffered, 0u) << "닫기로 한 연결의 수신을 받기 버퍼에 쌓았다";
        EXPECT_EQ(output.find("패킷 프레이밍 오류"), std::string::npos) << "닫기로 한 연결에 프레이밍 오류 로그를 냈다";
        EXPECT_EQ(handler.ClosedCount(), 1);
    }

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
        // jthread 소멸 = join
        threads.clear();
        EXPECT_EQ(trues.load(), 1) << "여러 스레드가 불러도 처음 한 번만 true";
        EXPECT_FALSE(first->TryMarkFirstPacket());
        EXPECT_TRUE(second->TryMarkFirstPacket()) << "다른 연결은 따로 센다";
        EXPECT_FALSE(second->TryMarkFirstPacket());
        worker.Stop();
        worker.Join();
    }

    // OS 가 돌려주는 값으로 본다: TCP_KEEPIDLE·TCP_KEEPINTVL 은 초 단위로 읽힌다.
    TEST(TcpKeepAliveTest, SetKeepAliveAppliesIdleAndIntervalAndOffLeavesTheSocketAlone)
    {
        Core::InitWinsock();
        const auto readInt = [](const SOCKET socket, const int32_t level, const int32_t name)
        {
            DWORD value = 0;
            int32_t length = sizeof(value);
            EXPECT_EQ(::getsockopt(socket, level, name, reinterpret_cast<char*>(&value), &length), 0)
                << ::WSAGetLastError();
            return value;
        };

        const SOCKET on = Core::CreateOverlappedSocket();
        ASSERT_NE(on, INVALID_SOCKET);
        EXPECT_TRUE(Core::TrySetKeepAlive(on, Core::TcpKeepAlive{.idle = 60s, .interval = 5s}));
        EXPECT_EQ(readInt(on, SOL_SOCKET, SO_KEEPALIVE), 1u);
        EXPECT_EQ(readInt(on, IPPROTO_TCP, TCP_KEEPIDLE), 60u);
        EXPECT_EQ(readInt(on, IPPROTO_TCP, TCP_KEEPINTVL), 5u);
        ::closesocket(on);

        const SOCKET off = Core::CreateOverlappedSocket();
        ASSERT_NE(off, INVALID_SOCKET);
        EXPECT_TRUE(Core::TrySetKeepAlive(off, Core::TcpKeepAlive{}));
        EXPECT_EQ(readInt(off, SOL_SOCKET, SO_KEEPALIVE), 0u);
        ::closesocket(off);
    }

    // 배선(AddListener → Listener → OnAccept 의 TrySetKeepAlive)을 본다. 끈 포트도 같이 열어 중간에 인자가 빠지면(꺼짐) 켠 쪽이 실패하게 한다.
    TEST(TcpKeepAliveTest, ListenerAppliesKeepAliveToAcceptedSockets)
    {
        RecordingHandler onHandler;
        RecordingHandler offHandler;
        Service service(1);
        const auto onPort = NextPort();
        const auto offPort = NextPort();
        service.AddListener("127.0.0.1", onPort, onHandler, kTestLimits,
                            Core::TcpKeepAlive{.idle = 60s, .interval = 5s});
        service.AddListener("127.0.0.1", offPort, offHandler, kTestLimits, Core::TcpKeepAlive{});
        service.Start();

        RawClient onClient;
        RawClient offClient;
        ASSERT_TRUE(onClient.TryConnect(onPort));
        ASSERT_TRUE(offClient.TryConnect(offPort));
        ASSERT_TRUE(TryWaitUntil([&] { return onHandler.OpenedCount() == 1 && offHandler.OpenedCount() == 1; }));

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

    TEST(SessionRecvAllocCountTest, RecvPayloadCountsBufferGrowthNotFrames)
    {
        TestSupport::RecordingHandler handler;
        Core::IoWorker worker{1};
        worker.Start();
        const auto session = std::make_shared<Core::Session>(worker, INVALID_SOCKET, Core::SessionId{1}, handler,
                                                             std::string{"127.0.0.1:50000"}, TestSupport::kTestLimits);
        std::vector<byte> bytes;
        constexpr int32_t kFrames = 10;
        for (int32_t index = 0; index < kFrames; ++index)
        {
            const auto frameBytes = Core::BuildFrame(uint16_t{1}, std::vector<byte>(100, byte{7}),
                                                TestSupport::kTestBodyLimit);
            bytes.insert(bytes.end(), frameBytes.begin(), frameBytes.end());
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
        const bool isDoneInTime = doneFuture.wait_for(5s) == std::future_status::ready;
        const auto values = counters.Take();
        counters.SetEnabled(false);
        session->Close();
        worker.Stop();
        worker.Join();

        ASSERT_TRUE(isDoneInTime);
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
