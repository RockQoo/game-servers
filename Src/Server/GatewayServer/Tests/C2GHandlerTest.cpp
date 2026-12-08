#include <gtest/gtest.h>

#include <future>

#include "Handler/C2GHandler.h"
#include "Handler/W2GHandler.h"

#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Network/SessionManager.h"
#include "Server/Core/Src/Packet/PacketFramer.h"

#include "Server/Tests/SessionTap.h"

// 테스트가 첫 패킷 대기 표의 잠금을 쥐고, 수신 처리가 막히는지로 그 패킷이 표를 건드렸는지 본다(C2GHandler.h 의 friend).
class C2GHandlerTestAccess
{
public:
    [[nodiscard]] static std::unique_lock<std::mutex> LockPendingTable(C2GHandler& handler)
    {
        return std::unique_lock(handler._pendingMutex);
    }
};

// 클라이언트·World 링크 모두 소켓 없는 진짜 Session 이다. 클라이언트는 시작한 워커 하나에 묶어 Close() 가 넣는 닫기
// (HandleClose → OnClosed)가 제품과 같은 길로 돈다. Receive 는 OnPacket 을 직접 부르고(판정만), ReceiveChunk 는 워커에서
// 제품 수신 경로(Session::OnRecv)에 바이트를 넣는다(한 조각에 여러 프레임). 첫 패킷 시간 초과의 시계는 가짜다(AdvanceClock).
namespace
{
    constexpr Core::SessionId kClientId = 100;   // SessionTap 이 1 부터 매기는 World 세션 id 와 겹치지 않게

    class C2GHandlerTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            _world = _tap.Make();
            _worldLink.Set(_world);
            _worker.Start();
            _client = OpenClient(kClientId);
        }

        void TearDown() override
        {
            _worker.Stop();
            _worker.Join();
        }

        // World 로 간 접속 통지는 여기서 꺼내 버린다.
        [[nodiscard]] Core::Session::SPtr OpenClient(const Core::SessionId id)
        {
            auto client = std::make_shared<Core::Session>(
                _worker, INVALID_SOCKET, id, _handler, std::string{"127.0.0.1:50000"},
                Core::PacketLimits{.maxReceiveBody = static_cast<uint32_t>(Common::kMaxClientSendBodyBytes),
                                   .maxSendBody = static_cast<uint32_t>(Common::kMaxFrameBodyBytes)});
            _handler.OnSessionOpened(client);
            const auto opened = _tap.Take(_world);
            EXPECT_EQ(opened.size(), 1u);
            if (opened.size() == 1)
            {
                EXPECT_EQ(InnerIdOf(opened[0], id), std::to_underlying(PacketId::G2WClientConnected));
            }
            return client;
        }

        void Receive(const Core::Session::SPtr& client, const uint16_t id, const std::vector<byte>& payload)
        {
            const Core::PacketHeader header{.bodySize = static_cast<uint32_t>(payload.size()), .id = id};
            _handler.OnPacket(client, header, payload);
        }

        void Receive(const PacketId id, const std::vector<byte>& payload)
        {
            Receive(_client, std::to_underlying(id), payload);
        }

        using Frames = std::vector<std::pair<PacketId, std::vector<byte>>>;

        void ReceiveChunk(const Frames& frames)
        {
            ReceiveChunks({frames});
        }

        // 조각들을 워커의 일 하나 안에서 연달아 넣어, 조각 사이에 Close 가 넣은 닫기가 끼지 않게 한다
        // ("닫기로 했지만 닫기가 아직 돌지 않은 사이에 다음 조각이 왔다" -- 제품에서는 다른 스레드의 Close 뒤에만 생긴다).
        void ReceiveChunks(const std::vector<Frames>& chunks)
        {
            std::vector<std::vector<byte>> bytes;
            for (const auto& frames : chunks)
            {
                auto& chunk = bytes.emplace_back();
                for (const auto& [id, payload] : frames)
                {
                    const auto frame = Core::BuildFrame(id, payload, static_cast<uint32_t>(Common::kMaxClientSendBodyBytes));
                    chunk.insert(chunk.end(), frame.begin(), frame.end());
                }
            }
            auto done = std::make_shared<std::promise<void>>();
            auto future = done->get_future();
            _worker.Post([client = _client, bytes = std::move(bytes), done] {
                for (const auto& chunk : bytes)
                {
                    Core::SessionTestAccess::Receive(*client, chunk);
                }
                done->set_value();
            });
            ASSERT_EQ(future.wait_for(std::chrono::seconds(5)), std::future_status::ready);
        }

        // 워커는 스레드 하나라 넣은 순서대로 돈다: 이미 들어간 닫기가 다 돈 뒤에 돌아온다.
        void DrainWorker()
        {
            auto done = std::make_shared<std::promise<void>>();
            auto future = done->get_future();
            _worker.Post([done] { done->set_value(); });
            ASSERT_EQ(future.wait_for(std::chrono::seconds(5)), std::future_status::ready);
        }

        // World 로 간 패킷은 헤더 id 가 그대로고 앞 8바이트가 세션ID 다.
        [[nodiscard]] static uint16_t InnerIdOf(const TestSupport::SentFrame& frame, const Core::SessionId clientId = kClientId)
        {
            const auto view = Common::SplitClientSession(frame.payload);
            EXPECT_TRUE(view.has_value());
            if (view)
            {
                EXPECT_EQ(view->clientSessionId, clientId);
            }
            return std::to_underlying(frame.packetId);
        }

        void AdvanceClock(const std::chrono::milliseconds by) { _nowMs.fetch_add(by.count()); }

        template <typename TPacket>
        void WorldSends(const TPacket& packet)
        {
            const auto payload = Common::ToBytes(packet);
            const Core::PacketHeader header{.bodySize = static_cast<uint32_t>(payload.size()),
                                            .id = std::to_underlying(TPacket::kPacketId)};
            _worldHandler.OnPacket(_world, header, payload);
        }

        static constexpr std::chrono::milliseconds kLoginTimeout{5000};

        // TearDown 이 워커를 먼저 Stop·Join 한다. 함정: 열린 채 끝난 클라이언트 세션은 _sessions 가 쥐어 _worker·_handler 보다 늦게 해제된다. 지금은 Session 소멸자가
        // 워커·처리기를 안 건드려 안전하다 -- 건드리게 되면 이 선언 순서를 다시 본다.
        TestSupport::SessionTap _tap;
        Core::SessionManager _sessions;
        Core::SessionHolder _worldLink;
        std::atomic<int64_t> _nowMs{1'000'000};   // 테스트 스레드·워커가 같이 읽는다
        C2GHandler _handler{_sessions, _worldLink, kLoginTimeout, [this] {
            return std::chrono::steady_clock::time_point{std::chrono::milliseconds{_nowMs.load()}};
        }};
        W2GHandler _worldHandler{_sessions, _worldLink};
        Core::IoWorker _worker{1};
        Core::Session::SPtr _world;
        Core::Session::SPtr _client;
    };

    // 닫힘은 평소 끊김 길(Session::Close → OnClosed)이라 World 에는 접속 종료 통지 하나만 간다.
    TEST_F(C2GHandlerTest, ForbiddenPacketClosesTheSessionAndIsNotRelayed)
    {
        Receive(PacketId::W2ZEnterZone, {byte{1}, byte{2}, byte{3}});

        EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*_client)) << "금지 패킷을 받은 그 자리에서 닫기를 시작해야 한다";

        DrainWorker();
        const auto frames = _tap.Take(_world);
        ASSERT_EQ(frames.size(), 1u) << "금지 패킷은 릴레이되지 않고 접속 종료 통지만 가야 한다";
        EXPECT_EQ(InnerIdOf(frames[0]), std::to_underlying(PacketId::G2WClientDisconnected));
        EXPECT_EQ(_sessions.Find(kClientId), nullptr) << "닫힌 세션은 세션 표에서 빠진다";
    }

    // 막는 것: 1~3999 를 전부 허용하던 판정이 Z2C·W2C 를 World 로 릴레이함.
    // 다음 연결을 열기 전에 DrainWorker: 안 기다리면 OpenClient 가 앞 연결의 종료 통지까지 같이 꺼내 때에 따라 깨진다.
    TEST_F(C2GHandlerTest, ServerToClientIdsFromTheClientCloseAndAreNotRelayed)
    {
        Receive(PacketId::Z2CMoveNotify, {byte{1}});
        EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*_client)) << "Z2C 대역";
        DrainWorker();
        const auto first = _tap.Take(_world);
        ASSERT_EQ(first.size(), 1u) << "Z2C 대역: 접속 종료 통지만 가야 한다";
        EXPECT_EQ(InnerIdOf(first[0], kClientId), std::to_underlying(PacketId::G2WClientDisconnected));

        const auto other = OpenClient(kClientId + 1);
        Receive(other, std::to_underlying(PacketId::W2CLogin), {});
        EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*other)) << "W2C 대역";
        DrainWorker();
        const auto second = _tap.Take(_world);
        ASSERT_EQ(second.size(), 1u) << "W2C 대역: 접속 종료 통지만 가야 한다";
        EXPECT_EQ(InnerIdOf(second[0], kClientId + 1), std::to_underlying(PacketId::G2WClientDisconnected));
    }

    // 허용 = C2Z [1, 999]·C2W [2000, 2999]의 양 끝, 금지 = 0, 그 밖 대역의 양 끝, 정의된 대역 너머, 65535.
    TEST_F(C2GHandlerTest, BoundaryIdsAreJudgedByTheClientSendBands)
    {
        constexpr std::array<uint16_t, 4> kAllowed{1, 999, 2000, 2999};
        for (const auto id : kAllowed)
        {
            Receive(_client, id, {byte{5}});
        }
        EXPECT_FALSE(Core::SessionTestAccess::IsClosed(*_client)) << "허용 대역의 양 끝에서는 끊지 않는다";
        DrainWorker();
        const auto relayed = _tap.Take(_world);
        ASSERT_EQ(relayed.size(), kAllowed.size());
        for (const auto [index, id] : std::views::enumerate(kAllowed))
        {
            EXPECT_EQ(InnerIdOf(relayed[static_cast<size_t>(index)]), id) << "허용 id 는 같은 id 로 릴레이된다";
        }

        constexpr std::array<uint16_t, 11> kForbidden{0, 1000, 1999, 3000, 3999, 4000, 4999, 7000, 7999, 8000, 65535};
        Core::SessionId nextId = kClientId + 1;
        for (const auto id : kForbidden)
        {
            EXPECT_FALSE(Common::IsClientPacket(id)) << id;
            const auto client = OpenClient(nextId);
            Receive(client, id, {byte{5}});
            EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*client)) << "금지 id " << id << " 에서 끊어야 한다";
            DrainWorker();
            const auto frames = _tap.Take(_world);
            ASSERT_EQ(frames.size(), 1u) << "금지 id " << id << " 는 릴레이되지 않고 접속 종료 통지만 간다";
            EXPECT_EQ(InnerIdOf(frames[0], nextId), std::to_underlying(PacketId::G2WClientDisconnected)) << id;
            ++nextId;
        }
    }

    // 막는 것: 금지 패킷에서 Close 한 뒤 같은 조각의 남은 프레임을 수신 루프가 더 꺼내 릴레이함.
    TEST_F(C2GHandlerTest, AllowedPacketAfterAForbiddenOneInTheSameChunkIsNotRelayed)
    {
        ReceiveChunk({
            {PacketId::C2ZMove, {byte{1}}},
            {PacketId::W2ZEnterZone, {byte{2}}},
            {PacketId::C2ZMove, {byte{3}}},
            {PacketId::C2WLogin, {}},
        });

        EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*_client));
        DrainWorker();
        const auto frames = _tap.Take(_world);
        ASSERT_EQ(frames.size(), 2u) << "앞의 허용 패킷 하나와 접속 종료 통지만 가야 한다";
        EXPECT_EQ(InnerIdOf(frames[0]), std::to_underlying(PacketId::C2ZMove));
        const auto view = Common::SplitClientSession(frames[0].payload);
        ASSERT_TRUE(view.has_value());
        EXPECT_TRUE(std::ranges::equal(view->data, std::vector<byte>{byte{1}}));
        EXPECT_EQ(InnerIdOf(frames[1]), std::to_underlying(PacketId::G2WClientDisconnected));
    }

    // 처리기 안 Close 뒤에는 다음 수신을 걸지 않아 제품에서 이 순서는 다른 스레드의 Close 뒤에만 생긴다. 여기서는 Gateway 쪽 결과만 본다:
    // OnRecv 의 두 닫힘 확인 중 하나만 있어도 통과한다(맨 앞 확인은 NetworkTests SessionReceiveAfterCloseTest, 루프 조건은 NetworkTests CloseInsideHandlerStopsTheRestOfTheSameChunk 와 이 파일 AllowedPacketAfterAForbiddenOneInTheSameChunkIsNotRelayed).
    TEST_F(C2GHandlerTest, AllowedPacketInTheNextChunkAfterAForbiddenOneIsNotRelayed)
    {
        ReceiveChunks({
            Frames{{PacketId::C2ZMove, {byte{1}}}, {PacketId::W2ZEnterZone, {byte{2}}}},
            Frames{{PacketId::C2ZMove, {byte{3}}}},
        });

        EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*_client));
        DrainWorker();
        const auto frames = _tap.Take(_world);
        ASSERT_EQ(frames.size(), 2u) << "앞 조각의 허용 패킷 하나와 접속 종료 통지만 가야 한다";
        EXPECT_EQ(InnerIdOf(frames[0]), std::to_underlying(PacketId::C2ZMove));
        const auto view = Common::SplitClientSession(frames[0].payload);
        ASSERT_TRUE(view.has_value());
        EXPECT_TRUE(std::ranges::equal(view->data, std::vector<byte>{byte{1}}));
        EXPECT_EQ(InnerIdOf(frames[1]), std::to_underlying(PacketId::G2WClientDisconnected));
    }

    TEST_F(C2GHandlerTest, AllowedPacketIsRelayedUnchanged)
    {
        const std::vector<byte> body{byte{7}, byte{8}, byte{9}};
        Receive(PacketId::C2ZMove, body);
        Receive(PacketId::C2WLogin, {});
        ReceiveChunk({{PacketId::C2ZChat, {byte{4}}}, {PacketId::C2ZAttack, {}}});

        EXPECT_FALSE(Core::SessionTestAccess::IsClosed(*_client));

        DrainWorker();
        const auto frames = _tap.Take(_world);
        ASSERT_EQ(frames.size(), 4u);
        EXPECT_EQ(InnerIdOf(frames[0]), std::to_underlying(PacketId::C2ZMove));
        const auto view = Common::SplitClientSession(frames[0].payload);
        ASSERT_TRUE(view.has_value());
        EXPECT_TRUE(std::ranges::equal(view->data, body));
        EXPECT_EQ(InnerIdOf(frames[1]), std::to_underlying(PacketId::C2WLogin));
        EXPECT_EQ(InnerIdOf(frames[2]), std::to_underlying(PacketId::C2ZChat));
        EXPECT_EQ(InnerIdOf(frames[3]), std::to_underlying(PacketId::C2ZAttack));
        EXPECT_NE(_sessions.Find(kClientId), nullptr);
    }

    // 모양 고정: [헤더: 크기·클라이언트가 보낸 패킷ID][세션ID u64 LE][패킷 데이터]. 감싸는 바깥 패킷ID·안쪽 패킷ID 칸이 없다.
    TEST_F(C2GHandlerTest, RelayToWorldIsHeaderIdThenSessionIdThenData)
    {
        Receive(PacketId::C2ZMove, {byte{7}, byte{8}, byte{9}});

        DrainWorker();
        const auto frames = _tap.Take(_world);
        ASSERT_EQ(frames.size(), 1u);
        EXPECT_EQ(frames[0].packetId, PacketId::C2ZMove);

        std::vector<byte> expected(sizeof(uint64_t));
        const uint64_t id = kClientId;
        std::memcpy(expected.data(), &id, sizeof(id));
        expected.insert(expected.end(), {byte{7}, byte{8}, byte{9}});
        EXPECT_EQ(frames[0].payload, expected);
    }

    // Gateway 는 소켓만 닫고 정리 경로를 따로 만들지 않는다: 평소 끊김 길로 World 에 접속 종료 통지가 간다.
    TEST_F(C2GHandlerTest, DisconnectOrderFromWorldClosesTheSessionAndNotifiesWorld)
    {
        WorldSends(Common::W2GDisconnectClient{.clientSessionId = kClientId});

        EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*_client)) << "지시를 받은 그 자리에서 닫기를 시작해야 한다";
        DrainWorker();
        const auto frames = _tap.Take(_world);
        ASSERT_EQ(frames.size(), 1u) << "접속 종료 통지 하나만 가야 한다";
        EXPECT_EQ(InnerIdOf(frames[0]), std::to_underlying(PacketId::G2WClientDisconnected));
        EXPECT_EQ(_sessions.Find(kClientId), nullptr);
    }

    TEST_F(C2GHandlerTest, DisconnectOrderForAnUnknownSessionDoesNothing)
    {
        WorldSends(Common::W2GDisconnectClient{.clientSessionId = kClientId + 999});

        EXPECT_FALSE(Core::SessionTestAccess::IsClosed(*_client));
        DrainWorker();
        EXPECT_TRUE(_tap.Take(_world).empty());
    }

    TEST_F(C2GHandlerTest, ConnectionWithoutAFirstPacketIsClosedAfterTheLoginTimeout)
    {
        AdvanceClock(kLoginTimeout - std::chrono::milliseconds{1});
        EXPECT_EQ(_handler.CloseLoginTimeouts(), 0u);
        EXPECT_FALSE(Core::SessionTestAccess::IsClosed(*_client)) << "시간 전에는 닫지 않는다";

        AdvanceClock(std::chrono::milliseconds{1});
        EXPECT_EQ(_handler.CloseLoginTimeouts(), 1u);
        EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*_client));
        DrainWorker();
        const auto frames = _tap.Take(_world);
        ASSERT_EQ(frames.size(), 1u);
        EXPECT_EQ(InnerIdOf(frames[0]), std::to_underlying(PacketId::G2WClientDisconnected));

        AdvanceClock(kLoginTimeout);
        EXPECT_EQ(_handler.CloseLoginTimeouts(), 0u) << "한 번 닫은 연결은 다시 고르지 않는다";
    }

    // 첫 패킷 뒤의 무패킷은 로그인 전·뒤 모두 World 가 판단하므로 Gateway 는 시간으로 끊지 않는다.
    TEST_F(C2GHandlerTest, FirstPacketStopsTheLoginTimeoutAndEachConnectionCountsFromItsOwnOpen)
    {
        Receive(PacketId::C2WPing, {});
        const auto relayed = _tap.Take(_world);
        ASSERT_EQ(relayed.size(), 1u);
        EXPECT_EQ(InnerIdOf(relayed[0]), std::to_underlying(PacketId::C2WPing));
        AdvanceClock(kLoginTimeout - std::chrono::milliseconds{1000});
        const auto late = OpenClient(kClientId + 1);

        AdvanceClock(std::chrono::milliseconds{1000});
        EXPECT_EQ(_handler.CloseLoginTimeouts(), 0u) << "첫 패킷을 보낸 연결은 대상이 아니고, 늦게 붙은 연결은 아직 시간 전이다";
        EXPECT_FALSE(Core::SessionTestAccess::IsClosed(*_client));
        EXPECT_FALSE(Core::SessionTestAccess::IsClosed(*late));

        AdvanceClock(kLoginTimeout);
        EXPECT_EQ(_handler.CloseLoginTimeouts(), 1u);
        EXPECT_FALSE(Core::SessionTestAccess::IsClosed(*_client))
            << "첫 패킷을 보낸 연결은 Gateway 가 시간으로 끊지 않는다(그 뒤 로그인 전·뒤 무패킷은 World 가 판단한다)";
        EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*late));
    }

    // 막는 것: 대기 표가 비지 않은 동안(접속이 계속 들어올 때) 로그인한 사람들의 모든 패킷이 I/O 워커끼리 표의 전역 잠금을 잡음.
    // 표 잠금을 쥔 채 다음 패킷을 넣어 막히지 않는지 본다.
    TEST_F(C2GHandlerTest, PacketsAfterTheFirstDoNotTouchThePendingTable)
    {
        Receive(PacketId::C2WPing, {});
        (void)_tap.Take(_world);
        const auto waiting = OpenClient(kClientId + 1);   // 표가 비지 않게
        ASSERT_EQ(_handler.PendingLoginCount(), 1u);

        auto tableLock = C2GHandlerTestAccess::LockPendingTable(_handler);
        auto next = std::async(std::launch::async, [this] { Receive(PacketId::C2WPing, {}); });
        const auto status = next.wait_for(std::chrono::seconds{1});
        tableLock.unlock();
        next.wait();
        EXPECT_EQ(status, std::future_status::ready) << "첫 패킷 뒤의 패킷이 기다리는 표의 잠금을 기다렸다";
        const auto relayed = _tap.Take(_world);
        ASSERT_EQ(relayed.size(), 1u);
        EXPECT_EQ(InnerIdOf(relayed[0]), std::to_underlying(PacketId::C2WPing));

        Receive(waiting, std::to_underlying(PacketId::C2WPing), {});
        EXPECT_EQ(_handler.PendingLoginCount(), 0u) << "기다리던 연결의 첫 패킷은 표에서 뺀다";
        AdvanceClock(kLoginTimeout);
        EXPECT_EQ(_handler.CloseLoginTimeouts(), 0u);
    }

    // 검사는 만료된 약한 참조를 세지 않고 지우기만 해, OnClosed 의 표 빼기가 빠져도 닫기 수로는 안 드러난다 -- 표 크기를 직접 본다.
    TEST_F(C2GHandlerTest, ConnectionClosedBeforeItsFirstPacketLeavesThePendingTable)
    {
        ASSERT_EQ(_handler.PendingLoginCount(), 1u) << "접속하면 첫 패킷을 기다린다";
        _client->Close();
        DrainWorker();
        EXPECT_EQ(_handler.PendingLoginCount(), 0u) << "닫힌 연결은 시한을 기다리지 않고 바로 표에서 빠진다";
        const auto frames = _tap.Take(_world);
        ASSERT_EQ(frames.size(), 1u);
        EXPECT_EQ(InnerIdOf(frames[0]), std::to_underlying(PacketId::G2WClientDisconnected));

        AdvanceClock(kLoginTimeout);
        EXPECT_EQ(_handler.CloseLoginTimeouts(), 0u);
    }

    TEST_F(C2GHandlerTest, ForbiddenFirstPacketClosesAndLeavesThePendingTable)
    {
        Receive(PacketId::W2ZEnterZone, {byte{1}});
        EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*_client));
        EXPECT_EQ(_handler.PendingLoginCount(), 0u);
        DrainWorker();
        const auto frames = _tap.Take(_world);
        ASSERT_EQ(frames.size(), 1u) << "금지 패킷은 릴레이되지 않고 접속 종료 통지만 간다";
        EXPECT_EQ(InnerIdOf(frames[0]), std::to_underlying(PacketId::G2WClientDisconnected));

        AdvanceClock(kLoginTimeout);
        EXPECT_EQ(_handler.CloseLoginTimeouts(), 0u) << "이미 닫은 연결을 시한 검사가 다시 고르지 않는다";
    }

    TEST_F(C2GHandlerTest, ZeroLoginTimeoutNeverClosesAndStartsNoTimer)
    {
        C2GHandler off{_sessions, _worldLink, std::chrono::milliseconds::zero(), [this] {
            return std::chrono::steady_clock::time_point{std::chrono::milliseconds{_nowMs.load()}};
        }};
        auto client = std::make_shared<Core::Session>(
            _worker, INVALID_SOCKET, kClientId + 1, off, std::string{"127.0.0.1:50001"},
            Core::PacketLimits{.maxReceiveBody = static_cast<uint32_t>(Common::kMaxClientSendBodyBytes),
                               .maxSendBody = static_cast<uint32_t>(Common::kMaxFrameBodyBytes)});
        off.OnSessionOpened(client);
        (void)_tap.Take(_world);

        EXPECT_EQ(off.PendingLoginCount(), 0u) << "끈 설정이면 기다리는 표에 넣지 않는다";
        AdvanceClock(std::chrono::hours{1});
        EXPECT_EQ(off.CloseLoginTimeouts(), 0u);
        EXPECT_FALSE(Core::SessionTestAccess::IsClosed(*client));
        EXPECT_EQ(off.StartLoginTimeoutTimer(std::chrono::milliseconds{100}), nullptr) << "끈 설정이면 검사 타이머를 걸지 않는다";
        _sessions.Remove(client->Id());   // 이 처리기는 테스트가 끝나면 사라지므로 세션 표에 남기지 않는다
    }

    // 배선 확인이라 타이머만 진짜 스레드풀 타이머다(수백 ms 기다림). 시계는 가짜라 시한은 바로 넘긴다.
    TEST_F(C2GHandlerTest, LoginTimeoutTimerActuallyClosesExpiredConnections)
    {
        AdvanceClock(kLoginTimeout);
        auto timer = _handler.StartLoginTimeoutTimer(std::chrono::milliseconds{100});
        ASSERT_NE(timer, nullptr) << "시한이 켜져 있으면 타이머를 건다";

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
        while (!Core::SessionTestAccess::IsClosed(*_client) && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds{20});
        }
        timer->Stop();
        EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*_client)) << "타이머가 검사를 불러 시한이 지난 연결을 닫아야 한다";
        EXPECT_EQ(_handler.PendingLoginCount(), 0u);
        DrainWorker();
    }
    // 묶음의 기록을 클라이언트마다 알맹이 그대로(예전 W2GRelay 와 같은 바이트) 앞에서부터 보낸다. 없는 세션 몫은 건너뛴다.
    TEST_F(C2GHandlerTest, ClientBundleSendsEachRecordToItsClientInOrder)
    {
        const auto first = _tap.Make();
        const auto second = _tap.Make();
        _sessions.Add(first);
        _sessions.Add(second);

        Common::ClientBundleFrame bundle{1};
        const std::array a{byte{1}};
        const std::array b{byte{2}, byte{3}};
        bundle.Add(first->Id(), 1001, a);
        bundle.Add(second->Id(), 1002, b);
        bundle.Add(kClientId + 999, 1003, a);
        bundle.Add(first->Id(), 1004, {});
        std::vector<byte> frame;
        bundle.MoveTo(frame);
        const std::vector<byte> w2g(frame.begin() + Core::PacketHeader::HeaderSize() + Common::kClientBundleLinkBytes, frame.end());
        _worldHandler.OnPacket(_world, Core::PacketHeader{.bodySize = static_cast<uint32_t>(w2g.size()),
                                                          .id = std::to_underlying(PacketId::W2GClientBundle)}, w2g);

        const auto toFirst = _tap.Take(first);
        ASSERT_EQ(toFirst.size(), 2u);
        EXPECT_EQ(std::to_underlying(toFirst[0].packetId), 1001);
        EXPECT_EQ(toFirst[0].payload, (std::vector<byte>{byte{1}}));
        EXPECT_EQ(std::to_underlying(toFirst[1].packetId), 1004);
        EXPECT_TRUE(toFirst[1].payload.empty());
        const auto toSecond = _tap.Take(second);
        ASSERT_EQ(toSecond.size(), 1u);
        EXPECT_EQ(std::to_underlying(toSecond[0].packetId), 1002);
        EXPECT_EQ(toSecond[0].payload, (std::vector<byte>{byte{2}, byte{3}}));
        EXPECT_TRUE(_tap.Take(_world).empty());

        // 깨진 묶음(마지막 바이트 빠짐)은 앞 기록까지만 보낸다.
        const std::vector<byte> broken(w2g.begin(), w2g.end() - 1);
        _worldHandler.OnPacket(_world, Core::PacketHeader{.bodySize = static_cast<uint32_t>(broken.size()),
                                                          .id = std::to_underlying(PacketId::W2GClientBundle)}, broken);
        EXPECT_EQ(_tap.Take(first).size(), 1u) << "넷째 기록 머리가 잘려 첫째만 간다";
        EXPECT_EQ(_tap.Take(second).size(), 1u);
        _sessions.Remove(first->Id());
        _sessions.Remove(second->Id());
    }
}
