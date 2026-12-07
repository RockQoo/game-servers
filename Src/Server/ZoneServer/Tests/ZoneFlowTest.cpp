#include <gtest/gtest.h>

#include "Data/GameData.h"
#include "Loot/Loot.h"
#include "Monster/Monster.h"
#include "Loot/LootComponent.h"
#include "Player/BagModel.h"
#include "Player/CurrencyModel.h"
#include "Player/LevelModel.h"
#include "Player/MailModel.h"
#include "Player/Player.h"
#include "Player/PlayerLevel.h"
#include "Player/PlayerLoot.h"
#include "Player/PlayerStreamHandler.h"
#include "Processor/ZoneMsg.h"
#include "Processor/TickProcessor.h"
#include "Processor/ZoneProcessor.h"
#include "Task/ZoneUnitOfWork.h"
#include "Unit/CombatComponent.h"
#include "Unit/MoveComponent.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/Packet/ClientPackets.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/WorldPackets.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Pipeline/Message.h"

#include "Server/Tests/SessionTap.h"
#include "AllocFailure.h"
#include "TestClasses.h"
#include "TestPlayer.h"
#include "TestUnitOfWork.h"

// 존 쪽 흐름(리뷰 R11 의 반대 방향, C2-01·C3-02, 12-05 C1-03). World 가 보내는 사람 단위 패킷을 제품의 BASIC 처리기
// (ZoneProcessor)에 메시지로 넣고, 존이 World 링크로 보낸 것은 소켓 없는 세션(SessionTap)에서 꺼낸다. 시야 통지(팬아웃)는
// 존의 관찰 훅으로 받는다. 링크로 나간 것과 팬아웃을 한 줄(타임라인)에 받은 순서대로 적어 순서를 본다.
//
// 타임라인의 팬아웃 자리는 "존이 팬아웃을 내놓은 시점"이지 실제 링크 바이트 순서가 아니다. 훅이 걸리면 Zone::FanoutTo 가
// Broadcast 레인(EZoneMsg::Fanout -> outbox -> FanoutFlush 때 전송)을 건너뛰고 바로 훅을 부른다. 제품에서 팬아웃은 그
// 레인을 거쳐 그 시점보다 늦게만 나가고, 입장 통지·스냅샷(SendToClient)은 바로 링크로 나간다.
// 그래서 여기 순서 단언은 "링크로 먼저 나간 것 -> 그 뒤에 내놓은 팬아웃" 꼴만 본다(팬아웃이 늦어져도 그대로 맞다).
// 반대로 앞 틱이 내놓아 아직 Broadcast 레인·outbox 에 있는 팬아웃이 뒤의 입장 통지보다 늦게 도착하는 경우는 보지 않는다.
namespace
{
    using Common::UnitId;
    using TestSupport::RecordingUnitOfWork;
    using FaultPoint = ZoneUnitOfWork::EFaultPointForTest;

    // ZoneUnitOfWork 의 테스트 주입점은 프로세스 전역이라 테스트가 끝나면 반드시 되돌린다(레인 없이 이 스레드에서만 쓴다).
    struct FaultHookGuard
    {
        explicit FaultHookGuard(void (*const hook)(FaultPoint)) noexcept { ZoneUnitOfWork::s_faultHookForTest.store(hook); }
        ~FaultHookGuard() { ZoneUnitOfWork::s_faultHookForTest.store(nullptr); }

        FaultHookGuard(const FaultHookGuard&) = delete;
        FaultHookGuard& operator=(const FaultHookGuard&) = delete;
        FaultHookGuard(FaultHookGuard&&) = delete;
        FaultHookGuard& operator=(FaultHookGuard&&) = delete;
    };

    // 받은 것 하나. 링크(Z2WRelay 로 클라이언트에 가는 것, Z2WPlayerStream 으로 World 에 가는 것)이거나 팬아웃이다.
    struct Event
    {
        enum class ESource : uint8_t { ClientRelay, WorldStream, Fanout };

        ESource source{};
        uint64_t clientSessionId{};      // 받는 접속(팬아웃은 받는 사람 하나마다 한 줄)
        PacketId packetId{};             // 안쪽 패킷 id
        std::vector<byte> payload;

        template <typename TPacket>
        [[nodiscard]] TPacket As() const
        {
            TPacket packet{};
            EXPECT_TRUE(Common::FromBytes(packet, payload));
            return packet;
        }
    };

    class ZoneFlowTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            if (!Core::Ruid::Initialized())
            {
                Core::Ruid::Init(150);
            }
            // 클라이언트 패킷 표(줍기 등). 실행 파일에서는 ZoneApp 이 기동 때 한 번 채운다.
            static const bool s_handlersReady = [] { PlayerStreamHandler::Init(); return true; }();
            (void)s_handlersReady;
        }

        explicit ZoneFlowTest(const ZoneDef def = ZoneDef{Common::ZoneId{2}, 100.0f, 200.0f, 0.0f, 100.0f})
            : _zone(std::make_shared<Zone>(def, _worldLink))
            , _processor(_zone)
        {
            // 입장 처리가 입장 패킷의 직업으로 classes.csv 줄을 고른다(ZoneProcessor::HandleEnterZone). 존 배치·몬스터는 쓰지 않는다.
            GameData::LoadFromText("id,column,row,size\n1,0,0,200\n",
                                   "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n1,40,20,8,25,4,1200,4,3,None\n",
                                   "zone,monster,count\n", TestSupport::kTestClassesCsv, TestSupport::kTestSkillsCsv);
            _worldLink.Set(_worldSession);
            _processor.RegistHandler();
            _zone->SetGhostEnabled(true);
            // 팬아웃을 내놓은 시점에 타임라인에 적는다(Broadcast 레인 지연은 없다 -- 파일 머리 주석).
            _zone->SetFanoutObserverForTest([this](const std::vector<Core::SessionId>& targets, const PacketId packetId,
                                                   const std::vector<byte>& payload)
            {
                // 훅은 제품 코드(Zone::FanoutTo) 안에서 불려 실패를 위로 넘기지 못한다. 실패는 훅을 부르는 문장(FromWorld 의
                // OnMessage, Tick 의 Zone::Tick)을 감싼 ASSERT_NO_FATAL_FAILURE 가 잡는다. 한 문장 안에서 훅이 여러 번 불리므로
                // 앞 훅에서 이미 실패했으면 Drain 도 돌리지 않는다(실패 뒤 타임라인을 더 쌓거나 같은 실패를 또 보고하지 않는다).
                if (HasFatalFailure())
                {
                    return;
                }
                Drain();   // 그 앞에 링크로 나간 것을 먼저 적는다
                if (HasFatalFailure())   // 이번 Drain 이 실패했다
                {
                    return;
                }
                for (const auto target : targets)
                {
                    _timeline.push_back(Event{Event::ESource::Fanout, target, packetId, payload});
                }
            });
        }

        ~ZoneFlowTest() override { GameData::Unload(); }

        ZoneFlowTest(const ZoneFlowTest&) = delete;
        ZoneFlowTest& operator=(const ZoneFlowTest&) = delete;
        ZoneFlowTest(ZoneFlowTest&&) = delete;
        ZoneFlowTest& operator=(ZoneFlowTest&&) = delete;

        // World 가 그 사람 봉투(W2ZPlayerStream)에 실어 보낸 것을 LB 가 깐 모양 그대로 BASIC 처리기에 넣는다.
        void FromWorld(const int64_t playerId, const PacketId packetId, const std::vector<byte>& payload)
        {
            ASSERT_NO_FATAL_FAILURE(FromWorldAs(playerId, ClientOf(playerId), packetId, payload));
        }

        // 봉투의 접속 id 를 직접 고른다(같은 계정의 다른 접속을 흉내 낼 때).
        void FromWorldAs(const int64_t playerId, const uint64_t clientSessionId, const PacketId packetId,
                         const std::vector<byte>& payload)
        {
            Core::Message message{};
            message.msgType = static_cast<uint32_t>(EZoneMsg::FromWorldStream);
            message.msgOwnerId = Core::OwnerId{playerId};
            message.body = std::make_shared<FromWorldStreamBody>(FromWorldStreamBody{
                .packetId = packetId,
                .clientSessionId = clientSessionId,
                .playerId = Common::PlayerId{playerId},
                .payload = payload,
            });
            // 입장 처리 중에도 팬아웃 훅이 Drain 을 부르므로(되돌아온 입장의 전체 시야) 처리 자체도 감싼다.
            ASSERT_NO_FATAL_FAILURE(_processor.OnMessage(message));
            ASSERT_NO_FATAL_FAILURE(Drain());
        }

        template <typename TPacket>
        void FromWorld(const int64_t playerId, const TPacket& packet)
        {
            ASSERT_NO_FATAL_FAILURE(FromWorld(playerId, TPacket::kPacketId, Common::ToBytes(packet)));
        }

        void Enter(const int64_t playerId, const float x, const float y, const int64_t gold = 0,
                   const Common::ECharacterClass characterClass = Common::ECharacterClass::Knight)
        {
            Common::W2ZEnterZone enter{.head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = x, .y = y},
                                       .characterClass = characterClass};
            if (gold != 0)
            {
                enter.currencies.push_back(Common::CurrencyInfo{ECurrencyType::Gold, gold});
            }
            ASSERT_NO_FATAL_FAILURE(FromWorld(playerId, enter));
        }

        void Leave(const int64_t playerId, const Common::ELeaveReason reason)
        {
            ASSERT_NO_FATAL_FAILURE(FromWorld(playerId, Common::W2ZLeaveZone{.reason = reason}));
        }

        [[nodiscard]] std::shared_ptr<Player> Find(const int64_t playerId) const
        {
            return _zone->Units().FindPlayer(UnitId{playerId});
        }

        // 틱 안의 팬아웃 훅도 Drain 을 부르므로 틱 자체도 감싼다.
        void Tick()
        {
            ASSERT_NO_FATAL_FAILURE(
                _zone->Tick(UnitTickContext{0, 0.05f, std::chrono::steady_clock::now(), _zone.get()}));
            ASSERT_NO_FATAL_FAILURE(Drain());
        }

        // 링크로 나간 것을 타임라인에 옮긴다. 프레임을 풀지 못하면 치명적 실패다(남은 프레임은 타임라인에 오르지 않는다):
        // 이것을 부르는 받침 함수(FromWorld·Enter·Leave·Tick)는 모두 ASSERT_NO_FATAL_FAILURE 로 받아 위로 넘기고,
        // TC 도 그것들을 감싸 깨진 타임라인으로 다음 단언을 돌리지 않는다. 생성자의 팬아웃 훅도 Drain 을 부르지만 제품 코드
        // 안에서 불려 넘기지 못한다 -- 훅은 실패 뒤 더 쌓지 않고, 훅을 부르는 문장(OnMessage·Zone::Tick)을 감싸 잡는다.
        void Drain()
        {
            for (const auto& frame : _tap.Take(_worldSession))
            {
                if (frame.packetId == PacketId::Z2WRelay)
                {
                    const auto view = Common::UnwrapRelay(frame.payload);
                    ASSERT_TRUE(view);
                    _timeline.push_back(Event{Event::ESource::ClientRelay, view->envelope.clientSessionId,
                                              static_cast<PacketId>(view->envelope.innerPacketId),
                                              std::vector<byte>(view->innerPayload.begin(), view->innerPayload.end())});
                }
                else if (frame.packetId == PacketId::Z2WPlayerStream)
                {
                    Common::Z2WPlayerStream stream{};
                    ASSERT_TRUE(Common::FromBytes(stream, frame.payload));
                    _timeline.push_back(Event{Event::ESource::WorldStream, stream.envelope.clientSessionId,
                                              static_cast<PacketId>(stream.envelope.innerPacketId),
                                              std::vector<byte>(stream.innerPayload.begin(), stream.innerPayload.end())});
                }
            }
        }

        // 그 사람이 받은(또는 그 사람 것으로 World 에 간) 것만, 받은 순서대로의 안쪽 id.
        [[nodiscard]] std::vector<PacketId> IdsFor(const int64_t playerId) const
        {
            return _timeline | std::views::filter([playerId](const auto& event) { return event.clientSessionId == ClientOf(playerId); })
                | std::views::transform([](const auto& event) { return event.packetId; }) | std::ranges::to<std::vector>();
        }

        [[nodiscard]] std::vector<Event> EventsFor(const int64_t playerId, const PacketId packetId) const
        {
            return _timeline | std::views::filter([playerId, packetId](const auto& event) {
                       return event.clientSessionId == ClientOf(playerId) && event.packetId == packetId;
                   })
                | std::ranges::to<std::vector>();
        }

        // 팬아웃으로 받은 출현·사라짐에 그 유닛이 들어 있었나.
        [[nodiscard]] bool SawAppear(const int64_t viewer, const int64_t unit) const
        {
            return std::ranges::any_of(EventsFor(viewer, PacketId::Z2CUnitAppear), [unit](const auto& event) {
                return std::ranges::any_of(event.template As<Common::Z2CUnitAppear>().units,
                                           [unit](const auto& info) { return info.unitId == UnitId{unit}; });
            });
        }

        [[nodiscard]] bool SawDisappear(const int64_t viewer, const int64_t unit) const
        {
            return std::ranges::any_of(EventsFor(viewer, PacketId::Z2CUnitDisappear), [unit](const auto& event) {
                return std::ranges::contains(event.template As<Common::Z2CUnitDisappear>().unitIds, UnitId{unit});
            });
        }

        [[nodiscard]] static int64_t GoldOf(const Common::Z2CPlayerSnapshot& snapshot)
        {
            for (const auto& currency : snapshot.currencies)
            {
                if (currency.type == ECurrencyType::Gold)
                {
                    return currency.amount;
                }
            }
            return 0;
        }

        // 250 골드에서 100 을 뺀 요청(C2ZMailBuy)이 바이트 단계에서 실패한 뒤: 골드는 되돌아오고, World 로는 아무것도 안 가고,
        // 클라이언트는 TaskWriteFailed 결과 하나만 받는다.
        void ExpectGoldBuyRolledBackWithTaskWriteFailed(const Player& player)
        {
            ASSERT_NO_FATAL_FAILURE(Drain());
            EXPECT_EQ(player.Get<CurrencyModel>().Get(ECurrencyType::Gold), 250) << "골드 차감을 되돌린다";
            EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty()) << "World 로는 아무것도 가지 않는다";
            const auto results = EventsFor(1, PacketId::Z2CTaskResult);
            ASSERT_EQ(results.size(), 1u) << "클라이언트는 오류 결과를 받는다";
            const auto result = results[0].As<Common::Z2CTaskResult>();
            EXPECT_EQ(result.errorCode, static_cast<int32_t>(EErrorCode::TaskWriteFailed));
            EXPECT_TRUE(result.tasks.empty());
        }

        // 성공한 골드 100 차감(250 -> 150) 작업 단위가 World 스트림 하나와 성공 결과 하나로 나갔다.
        void ExpectGoldBuyCommittedAndSent(const Player& player)
        {
            EXPECT_EQ(player.Get<CurrencyModel>().Get(ECurrencyType::Gold), 150) << "성공으로 커밋했다";
            EXPECT_EQ(EventsFor(1, PacketId::Z2WUnitOfWorkStream).size(), 1u) << "World 로 간다";
            const auto results = EventsFor(1, PacketId::Z2CTaskResult);
            ASSERT_EQ(results.size(), 1u) << "클라이언트도 받는다";
            const auto result = results[0].As<Common::Z2CTaskResult>();
            EXPECT_EQ(result.errorCode, static_cast<int32_t>(EErrorCode::Success));
            EXPECT_EQ(result.tasks.size(), 1u);
        }

        // 접속 id 는 playerId + 1000 으로 둔다(봉투의 두 값이 다르다는 것을 보이려고).
        [[nodiscard]] static uint64_t ClientOf(const int64_t playerId) { return static_cast<uint64_t>(playerId) + 1000; }

        // 세션·워커가 링크·존보다 오래 살아야 해서 맨 위에 둔다.
        TestSupport::SessionTap _tap;
        Core::Session::SPtr _worldSession = _tap.Make();
        Core::SessionHolder _worldLink;
        Zone::SPtr _zone;
        ZoneProcessor _processor;
        std::vector<Event> _timeline;
    };

    // ── 1. 마지막 줍기 직후 퇴장(존 쪽) ──────────────────────────────────────────

    // 줍기 UoW 는 World 로 퇴장 완료보다 먼저 나간다(같은 링크). World 는 퇴장 완료를 받아야 캐시를 지우므로 줍기가 빠지지 않는다.
    TEST_F(ZoneFlowTest, LastPickupGoesToWorldBeforeTheLeaveDone)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f));
        const UnitId loot{Core::Ruid::Create()};
        _zone->Units().AddUnit(std::make_shared<Loot>(loot, _zone->GetZoneId(), Common::Position{121.0f, 50.0f},
                                                      EItemType::Fur, 1));

        ASSERT_NO_FATAL_FAILURE(FromWorld(1, PacketId::C2ZPickup, Common::ToBytes(Common::C2ZPickup{.loot = loot})));   // World 가 넘긴 클라이언트 원본
        ASSERT_NO_FATAL_FAILURE(Leave(1, Common::ELeaveReason::Disconnect));

        EXPECT_FALSE(Find(1)) << "퇴장 지시로 존에서 빠진다";
        const auto ids = IdsFor(1);
        const auto unitOfWork = std::ranges::find(ids, PacketId::Z2WUnitOfWorkStream);
        const auto leaveDone = std::ranges::find(ids, PacketId::Z2WLeaveZoneDone);
        ASSERT_NE(unitOfWork, ids.end()) << "줍기 결과가 World 로 나간다";
        ASSERT_NE(leaveDone, ids.end());
        EXPECT_LT(unitOfWork, leaveDone) << "줍기 UoW 가 퇴장 완료보다 먼저";
        EXPECT_EQ(std::ranges::count(ids, PacketId::Z2WLeaveZoneDone), 1);
        EXPECT_EQ(EventsFor(1, PacketId::Z2WLeaveZoneDone).front().As<Common::Z2WLeaveZoneDone>().zoneId, _zone->GetZoneId());

        // 퇴장 뒤에 늦게 온 같은 사람의 요청은 아무것도 만들지 않는다.
        const auto before = _timeline.size();
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, PacketId::C2ZPickup, Common::ToBytes(Common::C2ZPickup{.loot = loot})));
        EXPECT_EQ(_timeline.size(), before);
    }

    // 존에 없는 사람의 퇴장 지시에도 퇴장 완료로 답한다(World 는 이것이 와야 캐시를 지운다).
    TEST_F(ZoneFlowTest, LeaveForSomeoneNotInTheZoneIsStillAnswered)
    {
        ASSERT_NO_FATAL_FAILURE(Leave(9, Common::ELeaveReason::Disconnect));
        EXPECT_EQ(IdsFor(9), (std::vector{PacketId::Z2WLeaveZoneDone}));
    }

    // 3차 리뷰 C1-01: 작업 단위의 태스크 하나가 바이트로 안 만들어지면(제목이 uint16 상한을 넘는 우편) 성공으로 보내지 않고 롤백한다.
    // 같은 작업 단위의 맞는 태스크(골드 차감)도 되돌리고, World 로는 아무것도 가지 않으며, 클라이언트에는 오류 결과만 간다.
    TEST_F(ZoneFlowTest, TaskWriteFailureRollsBackTheWholeUnitOfWork)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
            ASSERT_EQ(player->Get<MailModel>().WLock()->AddMail(Common::MailInfo{Common::MailId{}, std::string(70000, 'T'), "b", 1, 2},
                                                                ZoneLimits{}.maxMailCount, unitOfWork),
                      EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 250) << "골드 차감도 되돌린다";
        EXPECT_EQ(player->Get<MailModel>()->Count(), 0u) << "넣은 우편도 되돌린다";
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty()) << "World 로는 아무것도 가지 않는다";
        const auto results = EventsFor(1, PacketId::Z2CTaskResult);
        ASSERT_EQ(results.size(), 1u);
        const auto result = results[0].As<Common::Z2CTaskResult>();
        EXPECT_EQ(result.errorCode, static_cast<int32_t>(EErrorCode::TaskWriteFailed));
        EXPECT_TRUE(result.tasks.empty());
    }

    // 리뷰 C1-01(2026-12-07):태스크 바이트를 만드는 중 예외(bad_alloc 등)가 나도 위와 같은 롤백 경로를 탄다 -- 전에는 소멸자 바깥 catch 가
    // 로그만 남기고 끝나 골드 차감이 메모리에 남고(World·클라이언트는 모름) 클라이언트는 결과를 받지 못했다.
    TEST_F(ZoneFlowTest, TaskWriteExceptionRollsBackTheWholeUnitOfWork)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeMakeTaskRecords)
                {
                    throw std::bad_alloc();
                }
            });
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // 리뷰 C1-01(2026-12-07 2번 작업): 메모리가 정말 모자라면 예외를 잡은 뒤 로그 줄을 만드는 할당도 실패한다. 전에는 catch 안에서 로그를
    // SetError 보다 먼저 써서, 로그가 다시 던지면 바깥 catch 로 빠져 롤백을 건너뛰었다(골드 150 으로 남음). 훅이 던지기 직전에
    // "다음 할당 하나 실패"를 걸어 catch 의 첫 할당(로그 줄)이 실패하게 한다.
    TEST_F(ZoneFlowTest, TaskWriteExceptionRollsBackEvenWhenTheLogLineAlsoFailsToAllocate)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        {
            const TestSupport::AllocFailureReset resetAllocations;
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeMakeTaskRecords)
                {
                    TestSupport::FailAllocations(0, 1);
                    throw std::bad_alloc();
                }
            });
            {
                ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
                ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
            }
            EXPECT_EQ(TestSupport::PendingAllocationFailures(), 0) << "주입한 할당 실패가 실제로 쓰였다(로그 줄)";
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // 리뷰 C1-01(같은 지적의 뒷부분): 로그 줄을 다 만든 뒤 쓰기(Logger::Write, 시각 문자열 할당)에서 던지면 ~LogEntry 는 암묵적으로
    // noexcept 라 바로 std::terminate 였다. 짧은 글(작은 문자열 최적화 안, 할당 없음)로 만들기는 할당 없이 지나가게 하고 쓰기의 첫 할당을
    // 실패시킨다 -- 고치기 전에는 이 테스트에서 프로세스가 죽었다.
    TEST(LogEntryAllocFailureTest, WriteFailureDropsTheLineInsteadOfTerminating)
    {
        const TestSupport::AllocFailureReset resetAllocations;
        TestSupport::FailAllocations(0, 1);
        LOG.Error(ELogCategory::Zone, "x");
        EXPECT_EQ(TestSupport::PendingAllocationFailures(), 0) << "주입한 할당 실패가 쓰기에서 쓰였다";
    }

    // 리뷰 C1-03(2026-12-07 2번 작업): 태스크 기록을 다 만든 뒤 World 로 갈 봉투 바이트를 만드는 중 예외. 아직 아무것도 보내지 않았으므로
    // 되돌려도 World 와 어긋나지 않는다 -- 같은 롤백 경로(TaskWriteFailed)를 탄다. 전에는 보내는 함수 안에서 직렬화하다 던져 바깥 catch 로
    // 빠졌고, 골드 차감이 존 메모리에만 남고 World·클라이언트는 아무것도 받지 못했다.
    TEST_F(ZoneFlowTest, WorldStreamBytesExceptionRollsBackBeforeAnythingIsSent)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeWorldStreamBytes)
                {
                    throw std::bad_alloc();
                }
            });
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // 재리뷰 C1-04(2026-12-07, c8d5861): World 프레임은 다 만들었지만 클라이언트 결과 바이트를 만드는 중 예외. 아직 아무것도 보내지 않았으므로
    // 같은 롤백 경로를 탄다 -- 누가 World 스트림을 먼저 보내도록 순서를 바꾸면 이 TC 가 깨진다(World 만 받고 클라이언트는 오류).
    TEST_F(ZoneFlowTest, TaskResultBytesExceptionRollsBackBeforeAnythingIsSent)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeTaskResultBytes)
                {
                    throw std::bad_alloc();
                }
            });
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // 재리뷰 C1-03(2026-12-07, c8d5861): 롤백 뒤 오류 결과를 보내다 던진 예외도 소멸자 바깥 catch 로 간다. 전에는 그 로그가 "성공 판정 뒤라면..."
    // 하나라 어느 단계인지 몰랐다. 지금은 Stage 값(판정 전 / 롤백 중 / 판정 뒤)을 싣는다. 되돌리기는 이미 끝났다(골드 250).
    TEST_F(ZoneFlowTest, ExceptionWhileSendingTheErrorResultLogsTheRollbackStage)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        std::string log;
        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeMakeTaskRecords || point == FaultPoint::BeforeErrorResult)
                {
                    throw std::bad_alloc();
                }
            });
            ::testing::internal::CaptureStdout();
            {
                ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
                EXPECT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
            }
            log = ::testing::internal::GetCapturedStdout();
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 250) << "되돌리기는 끝났다";
        EXPECT_TRUE(_timeline.empty()) << "오류 결과를 보내기 전에 던졌다";
        EXPECT_NE(log.find("ZoneUnitOfWork 결말 중 예외"), std::string::npos) << log;
        EXPECT_NE(log.find("Stage : 롤백 중"), std::string::npos) << log;
    }

    // 재리뷰 C1-01(2026-12-07, c8d5861): 프레임 만들기·보내기 상한 검사도 성공 판정 앞이어야 한다. World 스트림 본문은 클라이언트 결과 본문보다
    // 2바이트 크다(봉투 18 + requestId 8 대 봉투 10 + errorCode 4 + requestPacketId 2 + requestId 8). 링크 보내기 상한을 World 스트림 본문 - 1
    // (= 클라이언트 결과 본문 + 1)로 두면, 전에는 판정 뒤 SendPacket 이 World 스트림만 조용히 버리고 클라이언트에는 성공 결과가 갔다(골드 150,
    // 존·클라이언트와 World 가 갈림). 지금은 판정 앞에서 두 프레임을 만들다 상한 초과로 실패해 롤백한다.
    TEST_F(ZoneFlowTest, WorldStreamOverTheSendLimitRollsBackInsteadOfSendingOnlyTheClientResult)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 350));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);

        // 같은 크기의 작업 단위(골드 100 차감)를 한 번 성공시켜 두 본문 크기를 잰다.
        _timeline.clear();
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
        }
        const auto frames = _tap.Take(_worldSession);
        ASSERT_EQ(frames.size(), 2u);
        ASSERT_EQ(frames[0].packetId, PacketId::Z2WPlayerStream);
        ASSERT_EQ(frames[1].packetId, PacketId::Z2WRelay);
        const auto worldStreamBody = frames[0].payload.size();
        ASSERT_EQ(worldStreamBody, frames[1].payload.size() + 2) << "World 스트림 본문이 2바이트 크다";
        ASSERT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 250);

        // World 스트림만 상한을 넘는 링크로 바꾼다.
        _worldSession = _tap.Make(static_cast<uint32_t>(worldStreamBody - 1));
        _worldLink.Set(_worldSession);
        _timeline.clear();
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // 재리뷰 2회 C1-01(2026-12-07, 82d7518): OnCommitted 콜백이 던져도 성공한 커밋은 반드시 World·클라이언트로 나간다. 전에는 콜백을 보내기 앞에서
    // 보호 없이 불러, 던지면 바깥 catch 로 빠져 SendFrames 를 건너뛰었다(골드 150 은 존 메모리에만, World·클라이언트는 모름).
    TEST_F(ZoneFlowTest, ThrowingOnCommittedStillSendsTheCommit)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        std::string log;
        ::testing::internal::CaptureStdout();
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            EXPECT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
            unitOfWork.OnCommitted([] { throw std::bad_alloc(); });
        }
        log = ::testing::internal::GetCapturedStdout();
        ASSERT_NO_FATAL_FAILURE(Drain());

        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyCommittedAndSent(*player));
        EXPECT_NE(log.find("OnCommitted 콜백 예외"), std::string::npos) << log;
        EXPECT_EQ(log.find("ZoneUnitOfWork 결말 중 예외"), std::string::npos) << "바깥 catch 로 빠지지 않는다: " << log;
    }

    // 같은 지적: 앞 콜백이 던져도 뒤에 건 콜백은 불린다(콜백마다 따로 보호한다).
    TEST_F(ZoneFlowTest, ThrowingOnCommittedDoesNotSkipTheLaterOnes)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        std::vector<int> calls;
        ::testing::internal::CaptureStdout();
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            EXPECT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
            unitOfWork.OnCommitted([&calls] { calls.push_back(1); });
            unitOfWork.OnCommitted([] { throw std::bad_alloc(); });
            unitOfWork.OnCommitted([&calls] { calls.push_back(3); });
        }
        static_cast<void>(::testing::internal::GetCapturedStdout());
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(calls, (std::vector<int>{1, 3}));
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyCommittedAndSent(*player));
    }

    // 재리뷰 2회 C1-02(2026-12-07, 82d7518): OnCommitted 를 두 번 걸면 둘 다 건 순서대로 불린다. 전에는 한 칸이라 두 번째가 첫 번째를 지웠다
    // (같은 틱 작업 단위에 콘텐츠가 늘면 우편의 미루기 풀기가 소리 없이 빠진다).
    TEST_F(ZoneFlowTest, EveryOnCommittedRunsInRegistrationOrder)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        std::vector<int> calls;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
            unitOfWork.OnCommitted([&calls] { calls.push_back(1); });
            unitOfWork.OnCommitted([&calls] { calls.push_back(2); });
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(calls, (std::vector<int>{1, 2}));
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyCommittedAndSent(*player));
    }

    // 실패로 되돌린 작업 단위는 OnCommitted 를 하나도 부르지 않는다.
    TEST_F(ZoneFlowTest, RolledBackUnitOfWorkRunsNoOnCommitted)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);

        int calls = 0;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
            unitOfWork.OnCommitted([&calls] { ++calls; });
            unitOfWork.OnCommitted([&calls] { ++calls; });
            unitOfWork.SetError(EErrorCode::MailNotFound);
        }
        EXPECT_EQ(calls, 0);
        EXPECT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 250);
    }

    // 재리뷰 3회 C1-04(2026-12-07, 5df0c25): 콜백 안에서 같은 작업 단위에 OnCommitted 를 또 걸어도 된다 -- 지금 걸린 것을 다 부른 뒤
    // 이어서 부른다(건 순서). 전에는 멤버 vector 를 범위 for 로 돌던 중 push_back 이 재할당해 반복자가 무효화됐다(정의되지 않은 동작).
    TEST_F(ZoneFlowTest, OnCommittedRegisteredInsideACallbackRunsAfterTheCurrentOnes)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        std::vector<int> calls;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
            unitOfWork.OnCommitted([&calls, &unitOfWork] {
                calls.push_back(1);
                unitOfWork.OnCommitted([&calls, &unitOfWork] {
                    calls.push_back(3);
                    unitOfWork.OnCommitted([&calls] { calls.push_back(4); });
                });
            });
            unitOfWork.OnCommitted([&calls] { calls.push_back(2); });
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(calls, (std::vector<int>{1, 2, 3, 4}));
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyCommittedAndSent(*player));
    }

    // 재리뷰 3회 C1-06(2026-12-07, 5df0c25): 태스크가 하나도 없는 성공 작업 단위(조회만 한 요청 등)도 OnCommitted 를 부른다 --
    // 보낼 것이 없어 일찍 끝나는 길(IsEmpty)이 콜백보다 뒤에 있어야 한다. 보낼 것도 없다.
    TEST_F(ZoneFlowTest, OnCommittedRunsForASuccessfulUnitOfWorkWithoutTasks)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        int calls = 0;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            unitOfWork.OnCommitted([&calls] { ++calls; });
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(calls, 1);
        EXPECT_TRUE(_timeline.empty()) << "바꾼 것이 없어 보낼 것도 없다";
    }

    // ── 2. 처치 즉시 지급(Docs/farming.html)──────────────────────────────────────
    // TICK 이 모은 처치 룻(Zone::TakeKillLoots)을 제품의 BASIC 처리기에 EZoneMsg::KillLoot 로 넣는다(TickProcessor 가 하는 일).
    // 처치자 BASIC 이 줍기와 같은 길(PlayerLoot::TakeLoot)로 넣고, 룻 하나 = UoW 하나 = World 스트림 하나다(리뷰 R2·C1-02).

    class ZoneFlowKillLootTest : public ZoneFlowTest
    {
    protected:
        // 지금 이 존의 그 사람(없으면 빈 객체)이 죽인 것으로 넣는다.
        void KillLoot(const int64_t playerId, std::vector<UnitId> loots)
        {
            ASSERT_NO_FATAL_FAILURE(GrantKillLoot(::KillLoot{.killer = Common::PlayerId{playerId}, .killerObject = Find(playerId), .loots = std::move(loots)}));
        }

        // TICK 이 모은 묶음(Zone::TakeKillLoots) 하나를 TickProcessor 와 같은 변환(ToKillLootBody)·같은 owner 로 BASIC 처리기에 넣는다.
        // (레인 고르기 PushMsg 는 파이프라인이 있어야 해 보지 않는다.)
        void GrantKillLoot(::KillLoot&& killLoot)
        {
            auto body = TickProcessor::ToKillLootBody(std::move(killLoot));
            Core::Message message{};
            message.msgType = static_cast<uint32_t>(EZoneMsg::KillLoot);
            message.msgOwnerId = Core::OwnerId{body.playerId.Value()};
            message.body = std::make_shared<KillLootBody>(std::move(body));
            ASSERT_NO_FATAL_FAILURE(_processor.OnMessage(message));
            ASSERT_NO_FATAL_FAILURE(Drain());
        }

        [[nodiscard]] UnitId AddLoot(const float x, const float y, const EItemType itemType, const int32_t amount)
        {
            const UnitId loot{Core::Ruid::Create()};
            _zone->Units().AddUnit(std::make_shared<Loot>(loot, _zone->GetZoneId(), Common::Position{x, y}, itemType, amount));
            return loot;
        }
    };

    // 플레이어가 죽인 몬스터: 룻이 처치자에게 바로 들어가고 바닥에서 빠진다. World 로 UoW 하나, 클라이언트로 결과 하나(requestPacketId 0).
    TEST_F(ZoneFlowKillLootTest, KillersLootGoesStraightToTheWalletInOneUnitOfWork)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        static constexpr MonsterSpec kGoldOnly{.dropGold = 6, .dropItem = EItemType::None};
        const UnitId monsterId{Core::Ruid::Create()};
        const auto monster = std::make_shared<Monster>(monsterId, _zone->GetZoneId(), Common::Position{152.0f, 50.0f}, kGoldOnly);
        _zone->Units().AddUnit(monster);
        ASSERT_NO_FATAL_FAILURE(Tick());

        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        const auto now = std::chrono::steady_clock::now();
        (void)monster->Get<CombatComponent>().WLock()->TakeDamage(kGoldOnly.maxHp - 1, now);
        const auto& slash = player->GetClassSpec().BasicAttack();
        ASSERT_TRUE(_zone->Combat().Request(*player, monsterId, slash.id, slash, now));
        ASSERT_NO_FATAL_FAILURE(Tick());
        ASSERT_TRUE(monster->IsDead());

        auto killLoots = _zone->TakeKillLoots();
        ASSERT_EQ(killLoots.size(), 1u);
        ASSERT_EQ(killLoots[0].killer, Common::PlayerId{1});
        const auto loots = killLoots[0].loots;
        ASSERT_EQ(loots.size(), 1u) << "골드만 떨어뜨리는 몬스터";
        ASSERT_TRUE(_zone->Units().FindUnit(loots[0])) << "넣기 전엔 바닥에 있다";
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(GrantKillLoot(std::move(killLoots[0])));   // TICK 이 모은 묶음 그대로(TickProcessor 와 같은 변환)

        EXPECT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 6);
        EXPECT_FALSE(_zone->Units().FindUnit(loots[0])) << "넣은 룻은 바닥에서 빠진다";
        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 1u) << "골드 룻 하나 = UoW 하나";
        EXPECT_EQ(streams[0].As<Common::Z2WUnitOfWorkStream>().tasks.size(), 1u);
        const auto results = EventsFor(1, PacketId::Z2CTaskResult);
        ASSERT_EQ(results.size(), 1u);
        const auto result = results[0].As<Common::Z2CTaskResult>();
        EXPECT_EQ(result.errorCode, 0);
        EXPECT_EQ(result.requestPacketId, 0) << "요청 없이 서버가 넣어 준 것";
        ASSERT_EQ(result.tasks.size(), 1u);
        EXPECT_EQ(result.tasks[0].kind, static_cast<uint16_t>(Common::ETaskType::CurrencyUpdate));
    }

    // 가방이 가득 차면: 골드는 들어가고(같은 UoW), 아이템은 줍기처럼 바닥에 남는다(아무도 표시하지 않아 누구든 주울 수 있다).
    TEST_F(ZoneFlowKillLootTest, FullBagLeavesTheItemOnTheGroundButTheGoldGoesIn)
    {
        Common::W2ZEnterZone enter{.head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = 150.0f, .y = 50.0f},
                                   .characterClass = Common::ECharacterClass::Knight};
        for (size_t index = 0; index < Common::kMaxBagSlots; ++index)
        {
            enter.items.push_back(Common::ItemInfo{Common::ItemId{static_cast<int64_t>(7000 + index)}, EItemType::Feather, ZoneLimits{}.maxItemStack});
        }
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, enter));
        // 처치자에게서 멀리 떨어진 룻(즉시 지급은 거리를 보지 않는다).
        const auto gold = AddLoot(190.0f, 90.0f, EItemType::None, 5);
        const auto claw = AddLoot(190.8f, 90.0f, EItemType::Claw, 1);
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillLoot(1, {gold, claw}));

        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5);
        EXPECT_FALSE(_zone->Units().FindUnit(gold));
        const auto left = _zone->Units().FindUnit(claw);
        ASSERT_TRUE(left) << "가방이 차서 못 넣은 아이템은 바닥에 남는다";
        EXPECT_FALSE(left->Get<LootComponent>()->IsTaken());
        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 1u);
        EXPECT_EQ(streams[0].As<Common::Z2WUnitOfWorkStream>().tasks.size(), 1u) << "골드 하나만";
    }

    // 넣지 않는 경우(룻은 바닥에): 처치자가 쓰러져 있음, 처치자가 이미 존을 떠남. 아무것도 World 로 가지 않는다.
    TEST_F(ZoneFlowKillLootTest, DeadOrGoneKillerGetsNothingAndTheLootStays)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 160.0f, 50.0f));
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100'000, std::chrono::steady_clock::now());
        ASSERT_TRUE(Find(1)->IsDead());
        const auto first = AddLoot(151.0f, 50.0f, EItemType::None, 3);
        const auto second = AddLoot(161.0f, 50.0f, EItemType::None, 3);
        ASSERT_NO_FATAL_FAILURE(Leave(2, Common::ELeaveReason::Disconnect));
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillLoot(1, {first}));
        ASSERT_NO_FATAL_FAILURE(KillLoot(2, {second}));

        EXPECT_TRUE(_timeline.empty()) << "UoW 도 결과도 없다";
        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 0);
        EXPECT_TRUE(_zone->Units().FindUnit(first));
        EXPECT_TRUE(_zone->Units().FindUnit(second));
    }

    // 리뷰 R2·C1-02: 한 마리의 룻 여러 개를 넣다가 뒤 룻에서 예외가 나도 앞 룻의 골드가 사라지지 않는다. 넣은 룻은 지갑에 남고(그 룻의 UoW 는
    // 커밋), 예외가 난 룻은 바닥에 그대로다. 예외는 두 번째 룻을 넣기 직전 테스트 훅에서 던진다(줍기 전, 아무것도 바꾸지 않은 때).
    TEST_F(ZoneFlowKillLootTest, ExceptionOnALaterLootKeepsTheEarlierLootsGold)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        const auto first = AddLoot(151.0f, 50.0f, EItemType::None, 5);
        const auto second = AddLoot(151.8f, 50.0f, EItemType::None, 7);
        _zone->SetKillLootGrantObserverForTest([second](const UnitId loot)
        {
            if (loot == second)
            {
                throw std::bad_alloc{};
            }
        });
        _timeline.clear();

        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        EXPECT_THROW(PlayerLoot::GrantKillLoot(*player, *_zone, std::vector<UnitId>{first, second}), std::bad_alloc);
        _zone->SetKillLootGrantObserverForTest({});
        ASSERT_NO_FATAL_FAILURE(Drain());

        const bool firstOnFloor = static_cast<bool>(_zone->Units().FindUnit(first));
        const auto gold = player->Get<CurrencyModel>().Get(ECurrencyType::Gold);
        EXPECT_EQ(gold + (firstOnFloor ? 5 : 0) + (_zone->Units().FindUnit(second) ? 7 : 0), 12) << "골드는 지갑이나 바닥 어딘가에 다 있다";
        EXPECT_FALSE(firstOnFloor) << "앞 룻은 넣었다";
        EXPECT_EQ(gold, 5) << "앞 룻의 골드는 되돌리지 않는다";
        const auto left = _zone->Units().FindUnit(second);
        ASSERT_TRUE(left) << "예외가 난 룻은 바닥에 남는다";
        EXPECT_FALSE(left->Get<LootComponent>()->IsTaken());
        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 1u) << "넣은 룻 하나의 UoW 만 World 로";
        EXPECT_EQ(streams[0].As<Common::Z2WUnitOfWorkStream>().tasks.size(), 1u);
        const auto results = EventsFor(1, PacketId::Z2CTaskResult);
        ASSERT_EQ(results.size(), 1u) << "넣은 룻의 성공 결과 하나만(예외 난 룻의 오류 결과는 없다)";
        EXPECT_EQ(results[0].As<Common::Z2CTaskResult>().errorCode, 0);
    }

    // 2차 리뷰 C1-02: 서버가 스스로 연 작업(요청 번호 0)이 예외로 빠지면 되돌리기만 하고 클라이언트에 오류 결과(RequestAborted)를 보내지 않는다
    // -- 클라이언트는 요청한 적이 없어 짝지을 요청이 없다(클라이언트·봇은 요청 번호 0 의 오류를 버린다). World 로도 아무것도 가지 않는다.
    TEST_F(ZoneFlowKillLootTest, ExceptionInAServerStartedGrantSendsNoErrorResult)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        const auto only = AddLoot(151.0f, 50.0f, EItemType::None, 5);
        _zone->SetKillLootGrantObserverForTest([](const UnitId) { throw std::bad_alloc{}; });
        _timeline.clear();

        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        EXPECT_THROW(PlayerLoot::GrantKillLoot(*player, *_zone, std::vector<UnitId>{only}), std::bad_alloc);
        _zone->SetKillLootGrantObserverForTest({});
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_TRUE(_timeline.empty()) << "오류 결과도 World 스트림도 없다";
        EXPECT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 0);
        EXPECT_TRUE(_zone->Units().FindUnit(only)) << "룻은 바닥에 남는다";
    }

    // ── 우편 만료(Player::Tick -> PlayerContents::Tick -> PlayerMail::Tick, 서버가 연 작업 = 요청 번호 0) ──
    // 만료된 우편을 지운 뒤(삭제 태스크가 쌓인 뒤) 존의 테스트 훅에서 오류 코드를 돌려주거나 던져 실패를 흉내 낸다(3차 리뷰 C1-02·C1-03).
    // 틱은 Player::Tick 을 바로 부른다(nowUt 를 정하려고. Zone::Tick 은 UnitContainer 가 예외를 잡아 로그만 남긴다).
    class ZoneFlowMailExpireTest : public ZoneFlowTest
    {
    protected:
        static constexpr int64_t kExpiredUt = 100;
        static constexpr int64_t kNowUt = 200;

        // 만료된 우편 둘(1·2)과 아직인 우편 하나(3)를 들고 들어온다.
        void EnterWithMails(const int64_t playerId)
        {
            Common::W2ZEnterZone enter{.head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = 150.0f, .y = 50.0f},
                                       .characterClass = Common::ECharacterClass::Knight};
            enter.mails = {Mail(1, kExpiredUt), Mail(2, kExpiredUt), Mail(3, kNowUt + 1000)};
            ASSERT_NO_FATAL_FAILURE(FromWorld(playerId, enter));
        }

        [[nodiscard]] static Common::MailInfo Mail(const int64_t id, const int64_t endUt)
        {
            return Common::MailInfo{Common::MailId{id}, "t", "b", 1, endUt};
        }

        void TickAt(Player& player, const int64_t nowUt)
        {
            player.Tick(UnitTickContext{nowUt, 0.05f, std::chrono::steady_clock::now(), _zone.get()});
        }

        [[nodiscard]] static size_t MailCount(const Player& player) { return player.Get<MailModel>()->Count(); }
    };

    // 3차 리뷰 C1-03: SetError 로 실패한 서버 작업(태스크가 쌓인 뒤) -- 지운 우편 둘을 되돌리고, 오류 결과도 World 스트림도 보내지 않는다.
    TEST_F(ZoneFlowMailExpireTest, SetErrorAfterTasksRollsBackAndSendsNothing)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWithMails(1));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        int calls = 0;
        _zone->SetMailExpireObserverForTest([&calls](const UnitId) { ++calls; return EErrorCode::MailNotFound; });
        _timeline.clear();

        TickAt(*player, kNowUt);
        _zone->SetMailExpireObserverForTest({});
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(calls, 1) << "만료된 우편을 지운 뒤 훅까지 왔다";
        EXPECT_EQ(MailCount(*player), 3u) << "지운 둘을 되돌렸다";
        EXPECT_TRUE(_timeline.empty()) << "오류 결과도 World 스트림도 없다";
    }

    // 3차 리뷰 C1-03: 태스크가 쌓인 뒤 예외로 빠진 서버 작업 -- 같은 id 로 되돌리고 아무것도 보내지 않는다.
    TEST_F(ZoneFlowMailExpireTest, ExceptionAfterTasksRollsBackAndSendsNothing)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWithMails(1));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _zone->SetMailExpireObserverForTest([](const UnitId) -> EErrorCode { throw std::bad_alloc{}; });
        _timeline.clear();

        EXPECT_THROW(TickAt(*player, kNowUt), std::bad_alloc);
        _zone->SetMailExpireObserverForTest({});
        ASSERT_NO_FATAL_FAILURE(Drain());

        const auto mails = player->Get<MailModel>()->Snapshot();
        ASSERT_EQ(mails.size(), 3u);
        EXPECT_EQ(mails[1].mailId, Common::MailId{2}) << "같은 id 로 되돌린다";
        EXPECT_EQ(mails[2].mailId, Common::MailId{1});
        EXPECT_TRUE(_timeline.empty()) << "오류 결과도 World 스트림도 없다";
    }

    // 리뷰 C1-04(2026-12-07 2번 작업): 서버가 연 작업(요청 번호 0)의 태스크 바이트 예외 -- 지운 우편 둘을 되돌리고 오류 결과도 World 스트림도
    // 보내지 않는다(요청 번호가 있는 쪽과 다른 가지).
    TEST_F(ZoneFlowMailExpireTest, TaskWriteExceptionRollsBackAndSendsNothing)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWithMails(1));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeMakeTaskRecords)
                {
                    throw std::bad_alloc();
                }
            });
            EXPECT_NO_THROW(TickAt(*player, kNowUt)) << "소멸자가 잡아 롤백한다";
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        const auto mails = player->Get<MailModel>()->Snapshot();
        ASSERT_EQ(mails.size(), 3u) << "지운 둘을 되돌렸다";
        EXPECT_EQ(mails[1].mailId, Common::MailId{2}) << "같은 id 로 되돌린다";
        EXPECT_EQ(mails[2].mailId, Common::MailId{1});
        EXPECT_TRUE(_timeline.empty()) << "오류 결과도 World 스트림도 없다";
    }

    // 재리뷰 C1-04(2026-12-07, c8d5861): 서버가 연 작업(요청 번호 0)도 태스크 기록을 다 만든 뒤 World 봉투를 만드는 중 예외면 같은 롤백 경로를
    // 탄다 -- 지운 우편 둘을 되돌리고 아무것도 보내지 않으며, 다시 시도는 미룬 채 남는다.
    TEST_F(ZoneFlowMailExpireTest, WorldStreamBytesExceptionRollsBackAndSendsNothing)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWithMails(1));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeWorldStreamBytes)
                {
                    throw std::bad_alloc();
                }
            });
            EXPECT_NO_THROW(TickAt(*player, kNowUt)) << "소멸자가 잡아 롤백한다";
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        const auto mails = player->Get<MailModel>()->Snapshot();
        ASSERT_EQ(mails.size(), 3u) << "지운 둘을 되돌렸다";
        EXPECT_EQ(mails[1].mailId, Common::MailId{2}) << "같은 id 로 되돌린다";
        EXPECT_EQ(mails[2].mailId, Common::MailId{1});
        EXPECT_TRUE(_timeline.empty()) << "오류 결과도 World 스트림도 없다";

        TickAt(*player, kNowUt);
        EXPECT_EQ(MailCount(*player), 3u) << "같은 초의 다음 틱은 다시 시도하지 않는다(미뤘다)";
    }

    // 리뷰 C1-04 TC 에서 나온 빈틈(2026-12-07 재리뷰 버그): 바이트 단계 실패는 PlayerMail::Tick 이 끝난 뒤(소멸자) 정해지는데, 전에는
    // Tick 이 HasError 만 보고 ClearExpiryRetry 로 미루기를 풀었다 -- 되돌린 우편을 같은 초의 다음 틱(50ms 뒤)에 바로 다시 지웠다(3통 -> 1통).
    // 실패가 이어지면(바이트 상한 초과처럼 같은 우편에서 매번) 틱마다 되풀이한다. 지금은 소멸자의 성공 판정 뒤(OnCommitted)에만 푼다.
    TEST_F(ZoneFlowMailExpireTest, TaskWriteExceptionPostponesTheRetry)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWithMails(1));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeMakeTaskRecords)
                {
                    throw std::bad_alloc();
                }
            });
            TickAt(*player, kNowUt);
        }
        ASSERT_EQ(MailCount(*player), 3u) << "되돌렸다";

        TickAt(*player, kNowUt);
        EXPECT_EQ(MailCount(*player), 3u) << "같은 초의 다음 틱은 다시 시도하지 않는다(미뤘다)";
    }

    // 재리뷰 2회 C1-04(2026-12-07, 82d7518): '판정 뒤' 단계(성공으로 정한 뒤 보내기 전) 예외. 되돌리지 않고(우편 둘은 지운 채) 아무것도 보내지
    // 못하며, 로그에 Stage : 판정 뒤 가 남는다. 성공에 묶인 정리(OnCommitted = 미루기 풀기)는 보내기 앞에서 이미 불렸다 -- 같은 초에 새로
    // 만료된 우편을 다음 틱이 바로 지운다. 누가 콜백을 보내기 뒤로 옮기면(보내기가 던지면 안 불림) 이 TC 가 깨진다.
    TEST_F(ZoneFlowMailExpireTest, ExceptionAfterTheCommitDecisionLogsTheStageAndStillClearsTheRetry)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWithMails(1));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        std::string log;
        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeSendFrames)
                {
                    throw std::bad_alloc();
                }
            });
            ::testing::internal::CaptureStdout();
            EXPECT_NO_THROW(TickAt(*player, kNowUt)) << "소멸자가 잡아 로그만 남긴다";
            log = ::testing::internal::GetCapturedStdout();
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(MailCount(*player), 1u) << "성공으로 정한 뒤라 되돌리지 않는다";
        EXPECT_TRUE(_timeline.empty()) << "보내기 전에 던졌다";
        EXPECT_NE(log.find("ZoneUnitOfWork 결말 중 예외"), std::string::npos) << log;
        EXPECT_NE(log.find("Stage : 판정 뒤"), std::string::npos) << log;

        // 같은 초에 만료된 우편을 하나 더 넣는다(그 작업 단위는 그대로 성공해 보낸다).
        {
            ZoneUnitOfWork unitOfWork(player.get());
            ASSERT_EQ(player->Get<MailModel>().WLock()->AddMail(Mail(0, kExpiredUt), ZoneLimits{}.maxMailCount, unitOfWork), EErrorCode::Success);
        }
        ASSERT_EQ(MailCount(*player), 2u);
        TickAt(*player, kNowUt);
        EXPECT_EQ(MailCount(*player), 1u) << "미루기가 풀려 같은 초의 다음 틱이 바로 지운다";
    }

    // 재리뷰 3회 C1-06(2026-12-07, 5df0c25): World 링크가 끊긴 플레이어의 우편 만료 -- 보낼 곳이 없어도 성공이고(존 메모리에서 지움),
    // 성공에 묶인 정리(OnCommitted = 미루기 풀기)도 한다. 누가 콜백을 "보낼 곳 있음" 확인 뒤로 옮기면 미루기가 남아 이 TC 가 깨진다.
    TEST_F(ZoneFlowMailExpireTest, ExpiryWithoutAWorldLinkStillClearsTheRetry)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWithMails(1));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _worldLink.Set(nullptr);   // 링크가 끊겼다
        _timeline.clear();

        TickAt(*player, kNowUt);
        EXPECT_EQ(MailCount(*player), 1u) << "만료 둘을 지웠다(보낼 곳이 없어도 성공)";

        // 같은 초에 만료된 우편을 하나 더 넣는다.
        {
            ZoneUnitOfWork unitOfWork(player.get());
            ASSERT_EQ(player->Get<MailModel>().WLock()->AddMail(Mail(0, kExpiredUt), ZoneLimits{}.maxMailCount, unitOfWork), EErrorCode::Success);
        }
        ASSERT_EQ(MailCount(*player), 2u);
        TickAt(*player, kNowUt);
        EXPECT_EQ(MailCount(*player), 1u) << "미루기가 풀려 같은 초의 다음 틱이 바로 지운다";

        _worldLink.Set(_worldSession);
        ASSERT_NO_FATAL_FAILURE(Drain());
        EXPECT_TRUE(_timeline.empty()) << "링크가 없어 아무것도 나가지 않았다";
    }

    // 3차 리뷰 C1-02: 실패해 되돌린 우편은 다음 틱에도 만료라, 그대로면 50ms 틱마다 같은 실패를 되풀이한다. 실패하면 다시 시도를 1·2·4초... 뒤로 미루고,
    // 성공하면 바로 지워 보낸다(요청 번호 0 의 성공 결과 하나 + World 스트림 하나).
    TEST_F(ZoneFlowMailExpireTest, FailedExpiryIsNotRetriedEveryTick)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWithMails(1));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        int calls = 0;
        _zone->SetMailExpireObserverForTest([&calls](const UnitId) { ++calls; return EErrorCode::MailNotFound; });

        for (int tick = 0; tick < 3; ++tick)
        {
            TickAt(*player, kNowUt);   // 같은 초 안의 틱 셋(50ms 마다)
        }
        EXPECT_EQ(calls, 1) << "실패 뒤 같은 초의 다음 틱은 다시 시도하지 않는다";
        TickAt(*player, kNowUt + 1);
        EXPECT_EQ(calls, 2) << "1초 뒤 다시";
        TickAt(*player, kNowUt + 2);
        EXPECT_EQ(calls, 2) << "두 번째 실패 뒤엔 2초";
        TickAt(*player, kNowUt + 3);
        EXPECT_EQ(calls, 3);
        EXPECT_EQ(MailCount(*player), 3u);

        _zone->SetMailExpireObserverForTest({});
        _timeline.clear();
        TickAt(*player, kNowUt + 6);
        EXPECT_EQ(MailCount(*player), 3u) << "세 번째 실패 뒤엔 4초(7 전에는 안 한다)";
        TickAt(*player, kNowUt + 7);
        ASSERT_NO_FATAL_FAILURE(Drain());
        EXPECT_EQ(MailCount(*player), 1u) << "성공하면 지운다";
        const auto results = EventsFor(1, PacketId::Z2CTaskResult);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].As<Common::Z2CTaskResult>().errorCode, 0);
        EXPECT_EQ(results[0].As<Common::Z2CTaskResult>().requestPacketId, 0);
        EXPECT_EQ(EventsFor(1, PacketId::Z2WUnitOfWorkStream).size(), 1u);
    }

    // 3차 리뷰 C1-02: 예외로 빠진 실패도 같다(되돌린 우편을 틱마다 다시 지우다 던지지 않는다).
    TEST_F(ZoneFlowMailExpireTest, ThrowingExpiryIsNotRetriedEveryTick)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWithMails(1));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        int calls = 0;
        _zone->SetMailExpireObserverForTest([&calls](const UnitId) -> EErrorCode { ++calls; throw std::bad_alloc{}; });

        EXPECT_THROW(TickAt(*player, kNowUt), std::bad_alloc);
        EXPECT_NO_THROW(TickAt(*player, kNowUt));
        EXPECT_NO_THROW(TickAt(*player, kNowUt));
        _zone->SetMailExpireObserverForTest({});
        EXPECT_EQ(calls, 1) << "같은 초의 다음 틱은 다시 시도하지 않는다";
        EXPECT_EQ(MailCount(*player), 3u);
    }

    // 리뷰 R3: TICK 이 처치 룻을 모은 뒤 처치자가 나갔다가 같은 id 로 다시 들어오면, 새 접속(새 Player)은 이전 접속의 룻을 받지 않는다
    // -- "떠난 처치자의 룻은 바닥에 남긴다". 메시지는 처치한 그 객체를 들고 가고 BASIC 이 지금 객체와 같은지 본다.
    TEST_F(ZoneFlowKillLootTest, KillerWhoLeftAndCameBackDoesNotGetTheOldLoot)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        static constexpr MonsterSpec kGoldOnly{.dropGold = 6, .dropItem = EItemType::None};
        const UnitId monsterId{Core::Ruid::Create()};
        const auto monster = std::make_shared<Monster>(monsterId, _zone->GetZoneId(), Common::Position{152.0f, 50.0f}, kGoldOnly);
        _zone->Units().AddUnit(monster);
        ASSERT_NO_FATAL_FAILURE(Tick());
        const auto killer = Find(1);
        const auto now = std::chrono::steady_clock::now();
        (void)monster->Get<CombatComponent>().WLock()->TakeDamage(kGoldOnly.maxHp - 1, now);
        const auto& slash = killer->GetClassSpec().BasicAttack();
        ASSERT_TRUE(_zone->Combat().Request(*killer, monsterId, slash.id, slash, now));
        ASSERT_NO_FATAL_FAILURE(Tick());
        auto killLoots = _zone->TakeKillLoots();   // TICK 이 모았다(아직 BASIC 에 넘기기 전)
        ASSERT_EQ(killLoots.size(), 1u);
        const auto loot = killLoots[0].loots.at(0);

        ASSERT_NO_FATAL_FAILURE(Leave(1, Common::ELeaveReason::Disconnect));
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        const auto again = Find(1);
        ASSERT_NE(again, nullptr);
        ASSERT_NE(again, killer) << "같은 id 의 새 객체";
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(GrantKillLoot(std::move(killLoots[0])));

        EXPECT_EQ(again->Get<CurrencyModel>().Get(ECurrencyType::Gold), 0) << "새 접속은 이전 접속의 룻을 받지 않는다";
        EXPECT_TRUE(_zone->Units().FindUnit(loot)) << "룻은 바닥에 남는다";
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty());
    }

    // 리뷰 C1-08: 존을 옮기는 중(World 가 존 이동 퇴장을 지시, 아직 컨테이너에 있음)인 처치자는 받지 않고 룻은 바닥에 남는다.
    TEST_F(ZoneFlowKillLootTest, KillerCrossingZonesGetsNothingAndTheLootStays)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        const auto loot = AddLoot(151.0f, 50.0f, EItemType::None, 4);
        Find(1)->PrepareLeave(Common::ELeaveReason::Handoff);
        ASSERT_TRUE(Find(1)->IsCrossingZone());
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillLoot(1, {loot}));

        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 0);
        EXPECT_TRUE(_zone->Units().FindUnit(loot));
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty());
    }

    // 리뷰 C1-08: 처치자에게 넘어가기 전에 다른 사람이 먼저 주웠으면 처치자는 그 룻을 못 받고(두 번 지급 없음) 남은 룻만 받는다.
    TEST_F(ZoneFlowKillLootTest, LootPickedUpByAnotherPlayerFirstIsNotGrantedAgain)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 160.0f, 50.0f));
        const auto gold = AddLoot(160.5f, 50.0f, EItemType::None, 5);
        const auto claw = AddLoot(170.0f, 50.0f, EItemType::Claw, 1);
        ASSERT_NO_FATAL_FAILURE(FromWorld(2, PacketId::C2ZPickup, Common::ToBytes(Common::C2ZPickup{.loot = gold})));
        ASSERT_EQ(Find(2)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5) << "2 가 먼저 주웠다";
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillLoot(1, {gold, claw}));

        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 0) << "먼저 주운 골드는 다시 주지 않는다";
        EXPECT_EQ(Find(2)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5);
        EXPECT_EQ(Find(1)->Get<BagModel>().CountOf(EItemType::Claw), 1) << "남은 아이템은 받는다";
        EXPECT_FALSE(_zone->Units().FindUnit(claw));
        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 1u);
        EXPECT_EQ(streams[0].As<Common::Z2WUnitOfWorkStream>().tasks.size(), 1u) << "아이템 하나만";
    }

    // ── 4. 퇴장 이유 -> 표시 ─────────────────────────────────────────────────────
    // World 가 보낸 퇴장 이유가 ZoneProcessor::HandleLeaveZone -> Unit::PrepareLeave(reason) 을 지나 옆 사람에게 보이는 것까지.
    // 존 2(x 100~200)의 경계 근처에서 경계 너머(x 96)로 걷다 존 이동을 신고한 사람이 빠진다.

    class ZoneFlowLeaveReasonTest : public ZoneFlowTest
    {
    protected:
        void CrossTheBoundary()
        {
            ASSERT_NO_FATAL_FAILURE(Enter(1, 110.0f, 50.0f));   // 보는 사람
            ASSERT_NO_FATAL_FAILURE(Enter(5, 101.0f, 50.0f));   // 떠나는 사람
            ASSERT_NO_FATAL_FAILURE(Tick());
            ASSERT_TRUE(SawAppear(1, 5));
            const auto leaver = Find(5);
            ASSERT_NE(leaver, nullptr) << "떠날 사람이 입장했다";
            leaver->Get<MoveComponent>().WLock()->RequestMove(96.0f, 50.0f);
            ASSERT_NO_FATAL_FAILURE(Tick());
            ASSERT_EQ(_zone->TakeCrossings().size(), 1u) << "틱이 존 이동을 신고했다";
            _timeline.clear();
        }
    };

    TEST_F(ZoneFlowLeaveReasonTest, HandoffReasonKeepsTheLeaverAsAGhostForWatchers)
    {
        ASSERT_NO_FATAL_FAILURE(CrossTheBoundary());
        ASSERT_NO_FATAL_FAILURE(Leave(5, Common::ELeaveReason::Handoff));
        ASSERT_NO_FATAL_FAILURE(Tick());

        EXPECT_FALSE(SawDisappear(1, 5)) << "존 이동으로 떠난 사람은 사라지지 않는다";
        EXPECT_TRUE(_zone->IsGhost(UnitId{5})) << "고스트로 바꿔 끼운다";
        EXPECT_EQ(IdsFor(5), (std::vector{PacketId::Z2WLeaveZoneDone}));
    }

    TEST_F(ZoneFlowLeaveReasonTest, DisconnectReasonMakesTheLeaverDisappear)
    {
        ASSERT_NO_FATAL_FAILURE(CrossTheBoundary());
        ASSERT_NO_FATAL_FAILURE(Leave(5, Common::ELeaveReason::Disconnect));
        ASSERT_NO_FATAL_FAILURE(Tick());

        EXPECT_TRUE(SawDisappear(1, 5)) << "접속 종료면 경계 너머 좌표여도 사라진다";
        EXPECT_FALSE(_zone->IsGhost(UnitId{5}));
    }

    // World 가 실어 보내는 바이트 그대로: 본문 첫 바이트가 이유다(WorldFlowTest 가 같은 바이트를 World 쪽에서 본다).
    TEST_F(ZoneFlowLeaveReasonTest, HandoffReasonFromRawWorldBytesKeepsTheGhost)
    {
        ASSERT_NO_FATAL_FAILURE(CrossTheBoundary());
        ASSERT_NO_FATAL_FAILURE(FromWorld(5, PacketId::W2ZLeaveZone, std::vector<byte>{static_cast<byte>(Common::ELeaveReason::Handoff)}));
        ASSERT_NO_FATAL_FAILURE(Tick());

        EXPECT_FALSE(SawDisappear(1, 5));
        EXPECT_TRUE(_zone->IsGhost(UnitId{5}));
    }

    // ── 4-1. 같은 계정의 두 접속(4차 리뷰 C1-01) ──────────────────────────────────
    // 존은 playerId 하나에 접속 하나를 전제한다: 같은 playerId 의 입장이 또 오면 "경계에서 되돌아온 같은 사람"으로 보고 살아 있는 Player 를
    // 그대로 쓰고(접속 id 는 처음 것 그대로), 퇴장은 봉투의 접속 id 를 보지 않고 playerId 로 지운다. 그래서 옛 접속 A 가 존에 있는 채
    // 같은 계정의 새 접속 B 가 같은 존에 들어오고 A 의 퇴장이 오면 B 가 쓰던 유닛이 사라지고, 그 전에도 B 에게 가야 할 통지가 A 로 간다.
    // World 가 이 상황을 만들지 않는다(같은 계정의 새 로그인은 살아 있는 옛 접속을 끊고 퇴장이 끝날 때까지 306 으로 거절,
    // LoginProcessor::RefusePreviousConnection, WorldKeepAliveTest SameAccountLoginCutsTheOldConnectionAndEntersAfterItLeaves).
    // 존 쪽은 고치지 않았으므로 이 TC 는 여전히 실패한다 -- 존이 이 전제를 스스로 지키게 바꿀 때 켠다.
    TEST_F(ZoneFlowTest, DISABLED_SecondConnectionOfTheSameAccountSurvivesTheOldConnectionsLeave)
    {
        constexpr int64_t kPlayer = 7;
        constexpr uint64_t kOld = 7001;
        constexpr uint64_t kNew = 7002;
        const Common::W2ZEnterZone enter{.head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = 150.0f, .y = 50.0f},
                                         .characterClass = Common::ECharacterClass::Knight};
        ASSERT_NO_FATAL_FAILURE(FromWorldAs(kPlayer, kOld, PacketId::W2ZEnterZone, Common::ToBytes(enter)));
        ASSERT_NO_FATAL_FAILURE(FromWorldAs(kPlayer, kNew, PacketId::W2ZEnterZone, Common::ToBytes(enter)));
        ASSERT_NE(Find(kPlayer), nullptr);
        EXPECT_EQ(Find(kPlayer)->GetClientSessionId(), kNew) << "새 접속의 유닛은 새 접속으로 통지를 받아야 한다";

        ASSERT_NO_FATAL_FAILURE(FromWorldAs(kPlayer, kOld, PacketId::W2ZLeaveZone,
                                            Common::ToBytes(Common::W2ZLeaveZone{.reason = Common::ELeaveReason::Disconnect})));
        EXPECT_NE(Find(kPlayer), nullptr) << "옛 접속의 퇴장이 새 접속의 유닛을 지우면 안 된다";
    }

    // ── 6. 입장 순서와 되돌아온 경우의 스냅샷(12-05 C1-03) ─────────────────────

    // 새로 들어온 사람: 입장 통지 -> 스냅샷 -> (다음 틱) 출현. 클라이언트는 입장 통지에서 시야를 비우므로 출현이 먼저 오면 안 된다.
    TEST_F(ZoneFlowTest, NewPlayerGetsEnterNotifyThenSnapshotBeforeAnyAppear)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(Enter(2, 122.0f, 50.0f, 3));
        ASSERT_NO_FATAL_FAILURE(Tick());

        const auto ids = IdsFor(2);
        ASSERT_GE(ids.size(), 3u);
        EXPECT_EQ(ids[0], PacketId::Z2CEnterZoneNotify);
        EXPECT_EQ(ids[1], PacketId::Z2CPlayerSnapshot);
        const auto firstAppear = std::ranges::find(ids, PacketId::Z2CUnitAppear);
        ASSERT_NE(firstAppear, ids.end());
        EXPECT_GT(firstAppear - ids.begin(), 1) << "출현은 입장 통지·스냅샷 뒤";
        EXPECT_TRUE(SawAppear(2, 1)) << "먼저 있던 사람이 보인다";
        EXPECT_EQ(GoldOf(EventsFor(2, PacketId::Z2CPlayerSnapshot).front().As<Common::Z2CPlayerSnapshot>()), 3)
            << "새 입장은 World 가 실어 준 값";
    }

    // 제품 입장 처리(ZoneProcessor -> PlayerContents::Init)가 모델 칸을 전부 채운다(리뷰 C1-06). 한 줄을 빠뜨리면 그 모델을 처음 쓰는
    // 요청에서야 프로세스가 멈추므로 입장 직후에 본다.
    TEST_F(ZoneFlowTest, EnterZoneFillsEveryModelSlot)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        EXPECT_EQ(TestSupport::CountEmptyModels(*player), 0);
    }

    // 입장 패킷의 직업으로 classes.csv 줄을 골라 수치를 정하고, 둘레의 출현 통지 variant 에 직업을 싣는다(다른 클라이언트가
    // 머리 위에 직업을 적는다). 표에 없는 값(None)은 기본 직업(기사)으로 들이고 로그를 남긴다.
    TEST_F(ZoneFlowTest, EnterZoneClassPicksTheClassRowAndAppearCarriesIt)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f, 0, Common::ECharacterClass::Knight));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 122.0f, 50.0f, 0, Common::ECharacterClass::Mage));
        ASSERT_NO_FATAL_FAILURE(Enter(3, 124.0f, 50.0f, 0, Common::ECharacterClass::None));
        ASSERT_NO_FATAL_FAILURE(Tick());

        const auto mage = Find(2);
        ASSERT_NE(mage, nullptr);
        EXPECT_EQ(mage->GetClassSpec().classId, Common::ECharacterClass::Mage);
        EXPECT_EQ(mage->GetClassSpec().BasicAttack().id, TestSupport::kRangedSkill);
        EXPECT_EQ(mage->Get<CombatComponent>()->GetHpView().maxHp, 90) << "TestClasses.h 의 마법사 HP";
        ASSERT_NE(Find(1), nullptr);
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHpView().maxHp, 150);
        ASSERT_NE(Find(3), nullptr);
        EXPECT_EQ(Find(3)->GetClassSpec().classId, Common::ECharacterClass::Knight) << "모르는 직업은 기본 직업으로";

        bool sawMage = false;
        for (const auto& event : EventsFor(1, PacketId::Z2CUnitAppear))
        {
            for (const auto& info : event.As<Common::Z2CUnitAppear>().units)
            {
                if (info.unitId == UnitId{2})
                {
                    sawMage = true;
                    EXPECT_EQ(info.kind, Common::EUnitKind::Player);
                    EXPECT_EQ(info.variant, std::to_underlying(Common::ECharacterClass::Mage)) << "출현 variant = 직업";
                    EXPECT_EQ(info.maxHp, 90);
                }
            }
        }
        EXPECT_TRUE(sawMage) << "기사가 마법사의 출현을 받았다";
    }

    // 존 이동이 막혀 같은 존으로 되돌아왔다: 스냅샷은 패킷(World 캐시 사본)이 아니라 살아 있는 Player 의 값이고,
    // 순서는 입장 통지 -> 스냅샷 -> 전체 시야(출현), 이동 잠금이 풀린다.
    TEST_F(ZoneFlowTest, ReturnedPlayerSnapshotCarriesTheLivePlayerValues)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 130.0f, 50.0f, 3));
        ASSERT_NO_FATAL_FAILURE(Tick());

        const auto returning = Find(2);
        ASSERT_TRUE(returning);
        RecordingUnitOfWork pickup;
        ASSERT_EQ(returning->Get<CurrencyModel>().AddCurrency(ECurrencyType::Gold, 4, pickup), EErrorCode::Success);   // 아직 World 에 닿지 않은 변경
        ASSERT_TRUE(returning->TryBeginZoneCrossing()) << "경계를 넘어 존 이동을 요청한 상태";
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(Enter(2, 130.0f, 50.0f, 3));   // World 가 갈 곳을 못 찾아 되돌려 보냈다(패킷의 골드는 World 캐시 사본 3)

        EXPECT_EQ(Find(2), returning) << "같은 Player 를 그대로 쓴다";
        EXPECT_FALSE(returning->IsCrossingZone()) << "이동 잠금이 풀린다";
        const auto ids = IdsFor(2);
        ASSERT_GE(ids.size(), 3u);
        EXPECT_EQ(ids[0], PacketId::Z2CEnterZoneNotify);
        EXPECT_EQ(ids[1], PacketId::Z2CPlayerSnapshot);
        EXPECT_EQ(ids[2], PacketId::Z2CUnitAppear) << "전체 시야가 스냅샷 뒤에 바로 내놓인다(제품에서는 Broadcast 레인을 거쳐 더 늦게 나간다)";
        EXPECT_TRUE(SawAppear(2, 1));
        EXPECT_EQ(GoldOf(EventsFor(2, PacketId::Z2CPlayerSnapshot).front().As<Common::Z2CPlayerSnapshot>()), 7)
            << "되돌아온 사람의 스냅샷은 살아 있는 값(3 + 4)이다";
    }

    // ── 5. 처치 경험치와 레벨(Docs/levels.html) ──────────────────────────────────
    // 처치 즉시 지급과 같은 메시지(EZoneMsg::KillLoot)에 경험치가 실려 처치자 BASIC 이 PlayerLevel::GrantKillExp 로 넣는다.
    // 표는 Shared/Data/levels.csv 와 같은 수치(TestClasses.h 의 kTestLevels): 1 -> 2 에 100, 2 -> 3 에 200 ... 10 이 최대.

    class ZoneFlowLevelTest : public ZoneFlowKillLootTest
    {
    protected:
        static constexpr std::string_view kLevelsCsv =
            "level,exp_to_next,hp_pct,attack_pct\n"
            "1,100,100,100\n2,200,110,105\n3,350,120,110\n4,550,130,115\n5,800,140,120\n"
            "6,1100,150,125\n7,1500,160,130\n8,2000,170,135\n9,2600,180,140\n10,0,200,150\n";

        ZoneFlowLevelTest()
        {
            // 입장 처리가 이 표로 LevelModel 을 세운다(ZoneProcessor::HandleEnterZone). 아직 아무도 입장하지 않았다.
            GameData::LoadFromText("id,column,row,size\n1,0,0,200\n",
                                   "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n1,40,20,8,25,4,1200,4,3,None\n",
                                   "zone,monster,count\n", TestSupport::kTestClassesCsv, TestSupport::kTestSkillsCsv, kLevelsCsv);
        }

        void EnterAt(const int64_t playerId, const float x, const float y, const Common::LevelInfo level)
        {
            ASSERT_NO_FATAL_FAILURE(FromWorld(playerId, Common::W2ZEnterZone{
                .head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = x, .y = y},
                .characterClass = Common::ECharacterClass::Knight,
                .level = level,
            }));
        }

        void KillExp(const int64_t playerId, const int32_t exp, std::vector<UnitId> loots = {})
        {
            ASSERT_NO_FATAL_FAILURE(GrantKillLoot(::KillLoot{.killer = Common::PlayerId{playerId}, .killerObject = Find(playerId),
                                                             .loots = std::move(loots), .exp = exp}));
        }

        [[nodiscard]] static Common::LevelInfo LevelOf(const Common::TaskRecord& task)
        {
            Common::LevelInfo next{};
            Common::LevelInfo prev{};
            Core::ByteReader reader(task.payload);
            reader >> next >> prev;
            EXPECT_TRUE(reader.IsValid());
            return next;
        }
    };

    // 경험치만 늘었다: World 로 UoW 하나(LevelUpdate 태스크 하나), 클라이언트로 결과 하나(요청 번호 0). 레벨 업 통지는 없다.
    TEST_F(ZoneFlowLevelTest, KillExpGoesToTheKillerInOneUnitOfWork)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillExp(1, 30));

        EXPECT_EQ(Find(1)->Get<LevelModel>().Get(), (Common::LevelInfo{.level = 1, .exp = 30}));
        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 1u);
        const auto stream = streams[0].As<Common::Z2WUnitOfWorkStream>();
        ASSERT_EQ(stream.tasks.size(), 1u);
        EXPECT_EQ(stream.tasks[0].kind, static_cast<uint16_t>(Common::ETaskType::LevelUpdate));
        EXPECT_EQ(LevelOf(stream.tasks[0]), (Common::LevelInfo{.level = 1, .exp = 30}));
        const auto results = EventsFor(1, PacketId::Z2CTaskResult);
        ASSERT_EQ(results.size(), 1u);
        EXPECT_EQ(results[0].As<Common::Z2CTaskResult>().requestPacketId, 0);
        EXPECT_TRUE(EventsFor(1, PacketId::Z2CLevelUpNotify).empty());
    }

    // 레벨 업: 최대 HP 가 표의 백분율대로 늘고(기사 150 -> 165) 살아 있으면 가득 찬다. 둘레(나 포함)에 Z2CLevelUpNotify,
    // 뒤에 시야에 들어온 사람은 출현 통지의 level 로 본다.
    TEST_F(ZoneFlowLevelTest, LevelUpRaisesMaxHpHealsAndTellsTheWatchers)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 155.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(50, std::chrono::steady_clock::now());
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillExp(1, 120));

        EXPECT_EQ(Find(1)->Get<LevelModel>().Get(), (Common::LevelInfo{.level = 2, .exp = 20}));
        const auto hp = Find(1)->Get<CombatComponent>()->GetHpView();
        EXPECT_EQ(hp.maxHp, 165);
        EXPECT_EQ(hp.hp, 165) << "레벨 업은 가득 채운다";
        for (const int64_t watcher : {1, 2})
        {
            const auto notifies = EventsFor(watcher, PacketId::Z2CLevelUpNotify);
            ASSERT_EQ(notifies.size(), 1u) << watcher;
            const auto notify = notifies[0].As<Common::Z2CLevelUpNotify>();
            EXPECT_EQ(notify.unitId, UnitId{1});
            EXPECT_EQ(notify.level, 2);
            EXPECT_EQ(notify.hp, 165);
            EXPECT_EQ(notify.maxHp, 165);
        }
        const auto ids = IdsFor(1);
        const auto result = std::ranges::find(ids, PacketId::Z2CTaskResult);
        const auto notify = std::ranges::find(ids, PacketId::Z2CLevelUpNotify);
        EXPECT_LT(result - ids.begin(), notify - ids.begin()) << "커밋(결과)이 먼저, 통지는 그 뒤";

        ASSERT_NO_FATAL_FAILURE(Enter(3, 158.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        bool sawLevel = false;
        for (const auto& event : EventsFor(3, PacketId::Z2CUnitAppear))
        {
            for (const auto& info : event.As<Common::Z2CUnitAppear>().units)
            {
                if (info.unitId == UnitId{1})
                {
                    sawLevel = true;
                    EXPECT_EQ(info.level, 2) << "출현 통지에 지금 레벨";
                    EXPECT_EQ(info.maxHp, 165);
                }
            }
        }
        EXPECT_TRUE(sawLevel);
    }

    // 경험치와 룻은 따로 작업 단위 하나씩이고 경험치가 먼저다(룻 예외가 경험치를 되돌리지 않는다).
    TEST_F(ZoneFlowLevelTest, ExpAndLootAreSeparateUnitsOfWorkExpFirst)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        const auto gold = AddLoot(151.0f, 50.0f, EItemType::None, 5);
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillExp(1, 10, {gold}));

        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 2u);
        EXPECT_EQ(streams[0].As<Common::Z2WUnitOfWorkStream>().tasks.at(0).kind, static_cast<uint16_t>(Common::ETaskType::LevelUpdate));
        EXPECT_EQ(streams[1].As<Common::Z2WUnitOfWorkStream>().tasks.at(0).kind, static_cast<uint16_t>(Common::ETaskType::CurrencyUpdate));
        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5);
    }

    // 처치한 그 객체가 아니면(나갔다 같은 id 로 다시 들어옴) 경험치도 주지 않는다. 존 이동 중(얼림)도 주지 않는다.
    TEST_F(ZoneFlowLevelTest, ReenteredOrCrossingKillerGetsNoExp)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        const auto oldObject = Find(1);
        ASSERT_NO_FATAL_FAILURE(Leave(1, Common::ELeaveReason::Disconnect));
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        ASSERT_NE(Find(1), oldObject);
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(GrantKillLoot(::KillLoot{.killer = Common::PlayerId{1}, .killerObject = oldObject, .exp = 50}));
        EXPECT_EQ(Find(1)->Get<LevelModel>().Get(), Common::kStartLevel) << "새 접속은 옛 처치의 경험치를 받지 않는다";
        EXPECT_TRUE(_timeline.empty());

        Find(1)->PrepareLeave(Common::ELeaveReason::Handoff);
        ASSERT_TRUE(Find(1)->IsCrossingZone());
        ASSERT_NO_FATAL_FAILURE(KillExp(1, 50));
        EXPECT_EQ(Find(1)->Get<LevelModel>().Get(), Common::kStartLevel) << "존 이동 중엔 주지 않는다";
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty());
    }

    // 최대 레벨이면 작업 단위를 열지 않는다(아무것도 나가지 않는다).
    TEST_F(ZoneFlowLevelTest, MaxLevelKillerSendsNothing)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::LevelInfo{.level = 10, .exp = 0}));
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHpView().maxHp, 300) << "레벨 10 = 기사 150 x 200%";
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillExp(1, 500));

        EXPECT_EQ(Find(1)->Get<LevelModel>().Get(), (Common::LevelInfo{.level = 10, .exp = 0}));
        EXPECT_TRUE(_timeline.empty());
    }

    // 쓰러져 있어도 경험치는 받는다. 레벨이 올라도 HP 는 0 그대로(최대 HP 만 늘고), 통지의 hp 도 0.
    TEST_F(ZoneFlowLevelTest, DeadKillerStillGetsExpButStaysDown)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::LevelInfo{.level = 1, .exp = 90}));
        ASSERT_NO_FATAL_FAILURE(Tick());   // 시야 격자에 들어간다(통지는 격자로 받는 사람을 고른다)
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100'000, std::chrono::steady_clock::now());
        ASSERT_TRUE(Find(1)->IsDead());
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillExp(1, 10));

        EXPECT_EQ(Find(1)->Get<LevelModel>().Get(), (Common::LevelInfo{.level = 2, .exp = 0}));
        const auto hp = Find(1)->Get<CombatComponent>()->GetHpView();
        EXPECT_EQ(hp.hp, 0);
        EXPECT_EQ(hp.maxHp, 165);
        const auto notifies = EventsFor(1, PacketId::Z2CLevelUpNotify);
        ASSERT_EQ(notifies.size(), 1u);
        EXPECT_EQ(notifies[0].As<Common::Z2CLevelUpNotify>().hp, 0);
    }

    // 작업 단위가 예외로 되돌려지면 레벨·경험치와 전투 칸(최대 HP·보이는 레벨)이 같이 돌아오고 World 로 아무것도 가지 않는다.
    TEST_F(ZoneFlowLevelTest, RollbackRestoresTheLevelAndTheCombatSlot)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::LevelInfo{.level = 1, .exp = 90}));
        const auto player = Find(1);
        (void)player->Get<CombatComponent>().WLock()->TakeDamage(30, std::chrono::steady_clock::now());
        _timeline.clear();

        EXPECT_THROW(
            {
                ZoneUnitOfWork unitOfWork(player.get());
                ASSERT_EQ(player->Get<LevelModel>().AddExp(20, unitOfWork), 1);
                (void)PlayerLevel::ApplyLevelStats(*player, true);
                throw std::runtime_error("커밋 전 예외");
            },
            std::runtime_error);
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(player->Get<LevelModel>().Get(), (Common::LevelInfo{.level = 1, .exp = 90}));
        const auto hp = player->Get<CombatComponent>()->GetHpView();
        EXPECT_EQ(hp.maxHp, 150);
        EXPECT_EQ(hp.hp, 150) << "되돌리기는 최대 HP 를 줄이며 넘친 HP 만 깎는다(채운 HP 는 남는다)";
        EXPECT_EQ(player->Get<CombatComponent>()->GetAppearView().level, 1);
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty());
    }

    // 실제 처치(Resolve): 몬스터의 exp 가 처치 묶음에 실린다. 룻 즉시 지급을 꺼도(off) 경험치는 넘어간다.
    TEST_F(ZoneFlowLevelTest, RealKillOffersTheMonsterExpEvenWithLootGrantOff)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        _zone->SetKillLootGrant(EKillLootGrant::Off);
        static constexpr MonsterSpec kExpMonster{.dropGold = 6, .dropItem = EItemType::None, .exp = 40};
        const UnitId monsterId{Core::Ruid::Create()};
        const auto monster = std::make_shared<Monster>(monsterId, _zone->GetZoneId(), Common::Position{152.0f, 50.0f}, kExpMonster);
        _zone->Units().AddUnit(monster);
        ASSERT_NO_FATAL_FAILURE(Tick());
        const auto player = Find(1);
        const auto now = std::chrono::steady_clock::now();
        (void)monster->Get<CombatComponent>().WLock()->TakeDamage(kExpMonster.maxHp - 1, now);
        const auto& slash = player->GetClassSpec().BasicAttack();
        ASSERT_TRUE(_zone->Combat().Request(*player, monsterId, slash.id, slash, now));
        ASSERT_NO_FATAL_FAILURE(Tick());
        ASSERT_TRUE(monster->IsDead());

        auto killLoots = _zone->TakeKillLoots();
        ASSERT_EQ(killLoots.size(), 1u);
        EXPECT_TRUE(killLoots[0].loots.empty()) << "룻은 끔 -> 바닥";
        EXPECT_EQ(killLoots[0].exp, 40);
        ASSERT_NO_FATAL_FAILURE(GrantKillLoot(std::move(killLoots[0])));
        EXPECT_EQ(player->Get<LevelModel>().Get(), (Common::LevelInfo{.level = 1, .exp = 40}));
    }

    // 기술 피해는 레벨의 attack_pct 를 곱한다(레벨 5 = 120%: 베기 20 -> 24). 입장 스냅샷은 레벨·경험치를 싣는다.
    TEST_F(ZoneFlowLevelTest, AttackDamageScalesWithTheLevelAndSnapshotCarriesIt)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::LevelInfo{.level = 5, .exp = 77}));
        const auto snapshots = EventsFor(1, PacketId::Z2CPlayerSnapshot);
        ASSERT_EQ(snapshots.size(), 1u);
        EXPECT_EQ(snapshots[0].As<Common::Z2CPlayerSnapshot>().level, (Common::LevelInfo{.level = 5, .exp = 77}));
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHpView().maxHp, 210) << "기사 150 x 140%";

        const UnitId monsterId{Core::Ruid::Create()};
        _zone->Units().AddUnit(std::make_shared<Monster>(monsterId, _zone->GetZoneId(), Common::Position{152.0f, 50.0f}, kMonsterSpec));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(FromWorld(1, PacketId::C2ZAttack,
                                          Common::ToBytes(Common::C2ZAttack{.target = monsterId, .skill = TestSupport::kMeleeSkill})));
        ASSERT_NO_FATAL_FAILURE(Tick());

        bool sawHit = false;
        for (const auto& event : EventsFor(1, PacketId::Z2CAttackNotify))
        {
            const auto notify = event.As<Common::Z2CAttackNotify>();
            if (notify.attacker == UnitId{1})
            {
                sawHit = true;
                EXPECT_EQ(notify.damage, 24);
            }
        }
        EXPECT_TRUE(sawHit);
    }
}
