#include <gtest/gtest.h>

#include <future>

#include "Handler/C2GHandler.h"
#include "Handler/W2GHandler.h"

#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Network/SessionManager.h"
#include "Server/Core/Src/Packet/PacketFramer.h"

#include "Server/Tests/SessionTap.h"

// 테스트 전용 관찰: 첫 패킷 대기 표의 잠금을 테스트가 쥔다(C2GHandler.h 의 friend). 그 잠금을 쥔 동안 수신 처리가 막히는지로
// "그 패킷이 표를 건드렸는가"를 본다. 제품 코드는 쓰지 않는다.
class C2GHandlerTestAccess
{
public:
    [[nodiscard]] static std::unique_lock<std::mutex> LockPendingTable(C2GHandler& handler)
    {
        return std::unique_lock(handler._pendingMutex);
    }
};

// 클라이언트 핸들러(C2GHandler)가 받은 패킷을 어떻게 다루는지 본다.
//
//   World 링크   소켓 없는 진짜 Session(SessionTap). Gateway 가 World 로 보낸 것은 그 세션의 송신 적재에 남아 꺼내 본다.
//   클라이언트   소켓 없는 진짜 Session 을 C2GHandler 를 처리기로 만들고, 시작한 워커 하나에 묶는다. 그래서 Close() 가
//               워커에 넣는 닫기(HandleClose → OnClosed)가 제품과 같은 길로 실제로 돈다. 수신은 둘 중 하나다:
//               Receive = OnPacket 을 직접 부른다(판정만 볼 때), ReceiveChunk = 받은 바이트를 워커에서 제품 수신 경로
//               (Session::OnRecv → PacketBuffer → TryExtract 루프 → OnPacket)에 넣는다(한 조각에 여러 프레임이 붙어 올 때).
//   시계        접속 직후 첫 패킷 시간 초과(loginTimeout)의 시계는 가짜다(AdvanceClock). 검사는 테스트가 CloseLoginTimeouts 를 직접 부른다.
//   World 지시  World 가 보내는 끊기 지시(W2GDisconnectClient)는 제품의 World 링크 처리기(W2GHandler::OnPacket)에 바이트로 넣는다.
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

        // 클라이언트 세션 하나를 만들고 접속 처리(OnSessionOpened)까지 한다. World 로 간 접속 통지는 여기서 꺼내 버린다.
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

        // 클라이언트가 패킷 하나를 보낸 것처럼 핸들러에 넣는다.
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

        // 프레임 여러 개를 이어 붙인 바이트를 소켓에서 한 번에 받은 것처럼 제품 수신 경로에 넣는다(워커 스레드에서).
        void ReceiveChunk(const Frames& frames)
        {
            ReceiveChunks({frames});
        }

        // 수신 조각 여러 개를 워커의 일 하나 안에서 연달아 넣는다. 조각 사이에 워커의 다른 일(Close 가 넣은 닫기)이 끼지 않으므로
        // "닫기로 했지만 닫기가 아직 돌지 않은 사이에 다음 조각이 왔다"를 만든다(제품에서는 다른 스레드의 Close 뒤에만 생기는 순서다).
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

        // 워커에 이미 들어간 일(Close 가 넣은 닫기)이 다 돌 때까지 기다린다. 워커는 스레드 하나라 넣은 순서대로 돈다.
        void DrainWorker()
        {
            auto done = std::make_shared<std::promise<void>>();
            auto future = done->get_future();
            _worker.Post([done] { done->set_value(); });
            ASSERT_EQ(future.wait_for(std::chrono::seconds(5)), std::future_status::ready);
        }

        // World 로 간 G2WRelay 의 안쪽 패킷 id. 봉투의 세션이 clientId 인지도 본다.
        [[nodiscard]] static uint16_t InnerIdOf(const TestSupport::SentFrame& frame, const Core::SessionId clientId = kClientId)
        {
            EXPECT_EQ(frame.packetId, PacketId::G2WRelay);
            const auto view = Common::UnwrapRelay(frame.payload);
            EXPECT_TRUE(view.has_value());
            if (!view)
            {
                return 0;
            }
            EXPECT_EQ(view->envelope.clientSessionId, clientId);
            return view->envelope.innerPacketId;
        }

        void AdvanceClock(const std::chrono::milliseconds by) { _nowMs.fetch_add(by.count()); }

        // World 가 World 링크로 패킷 하나를 보낸 것처럼 Gateway 의 World 링크 처리기에 넣는다.
        template <typename TPacket>
        void WorldSends(const TPacket& packet)
        {
            const auto payload = Common::ToBytes(packet);
            const Core::PacketHeader header{.bodySize = static_cast<uint32_t>(payload.size()),
                                            .id = std::to_underlying(TPacket::kPacketId)};
            _worldHandler.OnPacket(_world, header, payload);
        }

        static constexpr std::chrono::milliseconds kLoginTimeout{5000};

        // 선언 순서 = 파괴의 역순(_client → _world → _worker → _worldHandler → _handler → _worldLink → _sessions → _tap).
        // 워커는 TearDown 에서 먼저 멈추고(Stop·Join), ~IoWorker 는 남은 일(세션 shared_ptr 를 쥔 Post)을 버리기만 한다.
        // 열린 채 끝난 클라이언트 세션은 _sessions 에도 잡혀 있어 _worker·_handler 보다 늦게 해제된다 -- Session 소멸자는
        // 워커·처리기를 건드리지 않으므로(소켓 없음, 송신 계측만) 지금은 안전하다. 소멸자에서 워커·처리기를 쓰게 되면 이 순서를 다시 본다.
        TestSupport::SessionTap _tap;
        Core::SessionManager _sessions;
        Core::SessionHolder _worldLink;
        std::atomic<int64_t> _nowMs{1'000'000};   // 가짜 시계(ms). 검사·접속 처리가 테스트 스레드·워커에서 읽는다
        C2GHandler _handler{_sessions, _worldLink, kLoginTimeout, [this] {
            return std::chrono::steady_clock::time_point{std::chrono::milliseconds{_nowMs.load()}};
        }};
        W2GHandler _worldHandler{_sessions, _worldLink};
        Core::IoWorker _worker{1};
        Core::Session::SPtr _world;
        Core::Session::SPtr _client;
    };

    // 클라이언트가 보낼 수 없는 패킷(서버 내부 링크 id)을 받으면 그 패킷은 World 로 가지 않고 연결이 바로 닫힌다.
    // 닫힘은 평소 끊김과 같은 길(Session::Close → OnClosed)이라 World 에는 접속 종료 통지 하나만 간다.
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

    // 서버가 클라이언트에게 보내는 대역(Z2C·W2C)도 클라이언트가 보낼 수 있는 id 가 아니다(리뷰 C1-02).
    // 예전 판정(1~3999 전부 허용)은 이것을 World 로 릴레이했다.
    // 연결마다 닫기(워커의 HandleClose → 접속 종료 통지)를 다 돌린 뒤 확인하고 다음 연결을 연다(3차 리뷰 C1-01) --
    // 안 기다리면 OpenClient 의 접속 통지 확인이 앞 연결의 종료 통지까지 같이 꺼내 워커가 도는 때에 따라 깨진다.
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

    // 경계값을 핸들러에 실제로 넣는다(리뷰 C1-03). 허용 = 클라이언트가 보내는 대역 C2Z [1, 999]·C2W [2000, 2999]의 양 끝,
    // 금지 = 0, 그 사이·바깥 대역(Z2C·W2C·G2W ... Z2W)의 양 끝, 정의된 대역 너머, 65535.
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

    // 금지 패킷 뒤에 허용 패킷을 붙여 한 번에 보내도 뒤 패킷은 World 로 가지 않는다(리뷰 C1-01).
    // 실제 수신 루프(Session::OnRecv)를 지난다: 금지 패킷에서 Close 한 뒤 같은 조각의 남은 프레임을 더 꺼내면 안 된다.
    // 금지 패킷 앞의 허용 패킷은 정상대로 먼저 간다.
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
        const auto view = Common::UnwrapRelay(frames[0].payload);
        ASSERT_TRUE(view.has_value());
        EXPECT_TRUE(std::ranges::equal(view->innerPayload, std::vector<byte>{byte{1}}));
        EXPECT_EQ(InnerIdOf(frames[1]), std::to_underlying(PacketId::G2WClientDisconnected));
    }

    // 금지 패킷이 앞 조각 끝에 있고 허용 패킷이 다음 수신 조각으로 와도 World 로 가지 않는다(리뷰 2차 C1-02).
    // 제품에서 처리기 안 Close 뒤에는 다음 수신 자체를 걸지 않으므로(NetworkTests CloseInsideHandlerDoesNotPostTheNextReceive)
    // 이 순서는 생기지 않는다. 다음 조각이 실제로 오는 길은 다른 스레드의 Close 뒤 이미 걸린 수신이 닫기(HandleClose)보다 먼저
    // 끝날 때다(NetworkTests SessionReceiveAfterCloseTest). 여기서는 OnRecv 를 직접 두 번 불러, 닫기로 한 연결의 다음 조각이
    // World 로 가지 않는다는 Gateway 쪽 결과만 본다(3차 리뷰 C1-03). Session::OnRecv 의 두 닫힘 확인(맨 앞에서 Append 전에 버리기,
    // 꺼내기 루프 조건) 중 하나만 있어도 통과하므로 어느 한 줄을 가르지는 않는다(4차 리뷰 C1-01) -- 맨 앞 확인은
    // NetworkTests SessionReceiveAfterCloseTest, 루프 조건은 CloseInsideHandlerStopsTheRestOfTheSameChunk 와 바로 위 테스트가 지킨다.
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
        const auto view = Common::UnwrapRelay(frames[0].payload);
        ASSERT_TRUE(view.has_value());
        EXPECT_TRUE(std::ranges::equal(view->innerPayload, std::vector<byte>{byte{1}}));
        EXPECT_EQ(InnerIdOf(frames[1]), std::to_underlying(PacketId::G2WClientDisconnected));
    }

    // 허용 패킷은 그대로(같은 id, 같은 본문) World 로 가고 연결은 산다. 한 조각에 여러 개가 붙어 와도 전부 순서대로 간다.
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
        const auto view = Common::UnwrapRelay(frames[0].payload);
        ASSERT_TRUE(view.has_value());
        EXPECT_TRUE(std::ranges::equal(view->innerPayload, body));
        EXPECT_EQ(InnerIdOf(frames[1]), std::to_underlying(PacketId::C2WLogin));
        EXPECT_EQ(InnerIdOf(frames[2]), std::to_underlying(PacketId::C2ZChat));
        EXPECT_EQ(InnerIdOf(frames[3]), std::to_underlying(PacketId::C2ZAttack));
        EXPECT_NE(_sessions.Find(kClientId), nullptr);
    }

    // World 의 끊기 지시(무패킷 시간 초과, 같은 계정 새 로그인)를 받으면 그 클라이언트 세션을 닫는다. 닫힘은 평소 끊김 길이라 World 에는
    // 접속 종료 통지(G2WClientDisconnected)가 간다 -- Gateway 는 소켓만 닫고 정리 경로를 따로 만들지 않는다.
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

    // 없는(이미 닫힌) 세션을 끊으라는 지시는 아무것도 하지 않는다 -- 다른 연결은 그대로다.
    TEST_F(C2GHandlerTest, DisconnectOrderForAnUnknownSessionDoesNothing)
    {
        WorldSends(Common::W2GDisconnectClient{.clientSessionId = kClientId + 999});

        EXPECT_FALSE(Core::SessionTestAccess::IsClosed(*_client));
        DrainWorker();
        EXPECT_TRUE(_tap.Take(_world).empty());
    }

    // 접속 뒤 loginTimeout(5초) 안에 첫 패킷이 없으면 닫는다. 1ms 모자랄 때는 닫지 않는다. 닫힘은 평소 끊김 길이다.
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

    // 첫 패킷(무엇이든, 로그인이든 ping 이든)이 오면 접속 직후 시간 초과 대상에서 빠진다. 그 뒤 Gateway 는 시간으로 끊지 않는다
    // (첫 패킷 뒤의 무패킷은 로그인 전·뒤 모두 World 가 판단한다). 늦게 붙은 연결은 자기 접속 시각부터 센다.
    TEST_F(C2GHandlerTest, FirstPacketStopsTheLoginTimeoutAndEachConnectionCountsFromItsOwnOpen)
    {
        Receive(PacketId::C2WPing, {});
        const auto relayed = _tap.Take(_world);   // 첫 패킷은 평소처럼 World 로 릴레이된다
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

    // 첫 패킷을 기다리는 연결이 따로 있어도, 이미 첫 패킷을 보낸 연결의 다음 패킷은 기다리는 표(전역 잠금)를 건드리지 않는다(2차 리뷰 C1-06).
    // 표 빼기는 연결마다 첫 패킷 한 번이면 된다 -- 예전에는 표가 비지 않은 동안(봇 램프업, 접속이 계속 들어오는 공개 서버) 로그인한
    // 사람들의 이동·ping 패킷까지 전부 I/O 워커끼리 같은 잠금을 잡았다. 테스트가 표 잠금을 쥔 채 다음 패킷을 넣어, 막히지 않고 World 로
    // 릴레이되는지 본다. 첫 패킷과 닫힘은 여전히 표를 고친다(기다리던 연결의 첫 패킷은 잠금을 놓은 뒤에 처리된다).
    TEST_F(C2GHandlerTest, PacketsAfterTheFirstDoNotTouchThePendingTable)
    {
        Receive(PacketId::C2WPing, {});   // 첫 패킷 -- 표에서 빠진다
        (void)_tap.Take(_world);
        const auto waiting = OpenClient(kClientId + 1);   // 첫 패킷을 기다리는 연결이 하나 있다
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

    // 첫 패킷 전에 닫힌 연결은 기다리는 표에서 빠진다(리뷰 C1-05). OnClosed 의 표 빼기가 없으면 닫힌 연결이 시한까지 표에 남는다 --
    // 검사는 만료된 약한 참조를 세지 않고 지우기만 하므로 닫기 수로는 드러나지 않아 표 크기를 직접 본다.
    TEST_F(C2GHandlerTest, ConnectionClosedBeforeItsFirstPacketLeavesThePendingTable)
    {
        ASSERT_EQ(_handler.PendingLoginCount(), 1u) << "접속하면 첫 패킷을 기다린다";
        _client->Close();   // 클라이언트 쪽에서 끊김(또는 다른 이유의 닫기)
        DrainWorker();
        EXPECT_EQ(_handler.PendingLoginCount(), 0u) << "닫힌 연결은 시한을 기다리지 않고 바로 표에서 빠진다";
        const auto frames = _tap.Take(_world);
        ASSERT_EQ(frames.size(), 1u);
        EXPECT_EQ(InnerIdOf(frames[0]), std::to_underlying(PacketId::G2WClientDisconnected));

        AdvanceClock(kLoginTimeout);
        EXPECT_EQ(_handler.CloseLoginTimeouts(), 0u);
    }

    // 첫 패킷이 금지 패킷이면: 표에서 빠지고(첫 패킷이 왔다) 금지 패킷이라 바로 닫힌다. 시한 검사가 같은 연결을 다시 닫지 않는다(리뷰 C1-05).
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

    // loginTimeout 0 = 끈다(리뷰 C1-05): 접속해도 표에 넣지 않고, 아무리 지나도 검사가 닫지 않으며, 타이머도 만들지 않는다.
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

    // 배선(리뷰 C1-05): GatewayApp 이 거는 검사 타이머(StartLoginTimeoutTimer)가 실제로 CloseLoginTimeouts 를 불러 시한이 지난 연결을 닫는다.
    // 타이머는 진짜 스레드풀 타이머라 실제로 기다린다(최소 주기 100ms, 길어야 몇 백 ms). 시계는 가짜라 시한은 바로 넘긴다.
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
}
