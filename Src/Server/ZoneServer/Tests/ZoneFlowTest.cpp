#include <gtest/gtest.h>

#include <map>
#include <set>
#include <thread>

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
#include "Processor/BroadcastProcessor.h"
#include "Processor/ProcessorIds.h"
#include "Processor/ZoneMsg.h"
#include "Processor/TickProcessor.h"
#include "Processor/ZoneNetworkProcessor.h"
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
#include "Server/Core/Src/Pipeline/ProducerHolder.h"

#include "Server/Tests/SessionTap.h"
#include "AllocFailure.h"
#include "TestClasses.h"
#include "TestPlayer.h"
#include "TestUnitOfWork.h"

// World 가 보낸 사람 단위 패킷을 BASIC 처리기(ZoneProcessor)에 넣고, World 링크로 나간 것(SessionTap)과 팬아웃(관찰 훅)을
// 한 타임라인에 받은 순서대로 적는다.
// 함정: 훅이 걸리면 팬아웃은 Broadcast 레인을 건너뛰어 "내놓은 시점"에 적힌다(제품은 그 레인을 거쳐 더 늦게 나간다).
// 그래서 순서 단언은 "링크로 먼저 나간 것 -> 뒤에 내놓은 팬아웃" 꼴만 본다. 팬아웃이 뒤에 보낸 것보다 늦게 나가는 순서는
// ZoneFlowWireTest 가 본다(훅을 끄고 진짜 BROADCAST 레인을 띄워, FlushBroadcast 로 비우는 시점을 고른다).
namespace
{
    using Common::UnitId;
    using TestSupport::RecordingUnitOfWork;
    using FaultPoint = ZoneUnitOfWork::EFaultPointForTest;

    // ASSERT 로 일찍 돌아가도 캡처를 푼다: 켜진 채 남으면 다음 CaptureStdout 이 FATAL 로 테스트 실행 전체를 끝내 원래 실패가 묻힌다.
    class StdoutCapture
    {
    public:
        StdoutCapture() { ::testing::internal::CaptureStdout(); }
        ~StdoutCapture()
        {
            if (!_taken)
            {
                static_cast<void>(Release());
            }
        }

        StdoutCapture(const StdoutCapture&) = delete;
        StdoutCapture& operator=(const StdoutCapture&) = delete;
        StdoutCapture(StdoutCapture&&) = delete;
        StdoutCapture& operator=(StdoutCapture&&) = delete;

        [[nodiscard]] std::string Take()
        {
            _taken = true;
            return Release();
        }

    private:
        // gtest 는 단언 실패(파일:줄, 기대·실제 값)를 그 순간 stdout 에 쓴다: 잡는 동안 실패했으면 잡은 것을 다시 내보내 이유가 묻히지 않게 한다.
        static std::string Release()
        {
            auto captured = ::testing::internal::GetCapturedStdout();
            if (::testing::Test::HasFailure())
            {
                std::cout << captured << std::flush;
            }
            return captured;
        }

        bool _taken = false;
    };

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
            // 실행 파일에서는 ZoneApp 이 기동 때 한 번 채우는 전역 표다.
            static const bool s_handlersReady = [] { PlayerStreamHandler::Init(); return true; }();
            (void)s_handlersReady;
        }

        explicit ZoneFlowTest(const ZoneDef def = ZoneDef{Common::ZoneId{2}, 100.0f, 200.0f, 0.0f, 100.0f})
            : _zone(std::make_shared<Zone>(def, _worldLink))
            , _processor(_zone)
        {
            // 입장 처리가 입장 패킷의 직업으로 classes.csv 줄을 고른다(ZoneProcessor::HandleEnterZone). 존 배치·몬스터는 쓰지 않는다.
            GameData::LoadFromText("id,column,row,size\n1,0,0,200\n",
                                   "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n1,40,20,8,25,4,1200,4,3,\n",
                                   "zone,monster,count\n", TestSupport::kTestClassesCsv, TestSupport::kTestSkillsCsv);
            _worldLink.Set(_worldSession);
            _processor.RegistHandler();
            _zone->SetGhostEnabled(true);
            _zone->SetFanoutObserverForTest([this](const std::vector<Core::SessionId>& targets, const PacketId packetId,
                                                   const std::vector<byte>& payload)
            {
                // 훅은 제품 코드 안에서 불려 실패를 위로 못 넘긴다: 훅을 부르는 문장(OnMessage·Zone::Tick)을 감싼 ASSERT_NO_FATAL_FAILURE 가
                // 잡는다. 한 문장 안에서 여러 번 불리므로 이미 실패했으면 타임라인을 더 쌓지 않는다.
                if (HasFatalFailure())
                {
                    return;
                }
                Drain();   // 그 앞에 링크로 나간 것을 먼저 적는다
                if (HasFatalFailure())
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

        // LB 를 거치지 않고 LB 가 봉투(W2ZPlayerStream)를 깐 모양 그대로 BASIC 처리기에 넣는다.
        void FromWorld(const int64_t playerId, const PacketId packetId, const std::vector<byte>& payload)
        {
            ASSERT_NO_FATAL_FAILURE(FromWorldAs(playerId, ClientOf(playerId), packetId, payload));
        }

        // 봉투의 접속 id 를 직접 고른다(같은 계정의 다른 접속을 흉내 낼 때).
        void FromWorldAs(const int64_t playerId, const uint64_t clientSessionId, const PacketId packetId,
                         const std::vector<byte>& payload,
                         const std::chrono::steady_clock::time_point receivedAt = std::chrono::steady_clock::now())
        {
            Core::Message message{};
            message.msgType = static_cast<uint32_t>(EZoneMsg::FromWorldStream);
            message.msgOwnerId = Core::OwnerId{playerId};
            message.body = std::make_shared<FromWorldStreamBody>(FromWorldStreamBody{
                .packetId = packetId,
                .clientSessionId = clientSessionId,
                .playerId = Common::PlayerId{playerId},
                .payload = payload,
                .receivedAt = receivedAt,
            });
            // 입장 처리 중에도 팬아웃 훅이 Drain 을 부르므로(되돌아온 입장의 전체 시야) 처리 자체도 감싼다.
            ASSERT_NO_FATAL_FAILURE(_processor.OnMessage(message));
            ASSERT_NO_FATAL_FAILURE(Drain());
        }

        // LB 가 받은 시각을 직접 고른다(레인이 밀려 늦게 처리된 패킷을 흉내 낼 때).
        template <typename TPacket>
        void FromWorldReceivedAt(const int64_t playerId, const TPacket& packet, const std::chrono::steady_clock::time_point receivedAt)
        {
            ASSERT_NO_FATAL_FAILURE(FromWorldAs(playerId, ClientOf(playerId), TPacket::kPacketId, Common::ToBytes(packet), receivedAt));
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
        void Tick() { ASSERT_NO_FATAL_FAILURE(TickAt(std::chrono::steady_clock::now())); }

        void TickAt(const std::chrono::steady_clock::time_point now)
        {
            ASSERT_NO_FATAL_FAILURE(_zone->Tick(UnitTickContext{0, 0.05f, now, _zone.get()}));
            ASSERT_NO_FATAL_FAILURE(Drain());
        }

        // 프레임을 못 풀면 치명적 실패다: 부르는 받침 함수와 TC 가 모두 ASSERT_NO_FATAL_FAILURE 로 감싸
        // 깨진 타임라인으로 다음 단언을 돌리지 않는다.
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
                else if (frame.packetId == PacketId::Z2WClientBundle)
                {
                    // 관찰 훅을 끄고 진짜 BROADCAST 레인을 띄운 받침(ZoneFlowWireTest)만 이 프레임을 본다: 링크에 실제로 나간 자리에 적힌다.
                    ASSERT_GE(frame.payload.size(), Common::kClientBundleLinkBytes);
                    const auto records = std::span<const byte>(frame.payload).subspan(Common::kClientBundleLinkBytes);
                    ASSERT_TRUE(Common::ForEachClientBundleRecord(records, [this](const Common::ClientBundleRecord& record) {
                        _timeline.push_back(Event{Event::ESource::Fanout, record.clientSessionId, static_cast<PacketId>(record.innerPacketId),
                                                  std::vector<byte>(record.innerPayload.begin(), record.innerPayload.end())});
                    }));
                }
            }
        }

        // 그 사람 것으로 World 에 간 것도 센다.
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
    // 입장 패킷의 gatewayLinkId 가 Player -> 받는 사람 목록까지 그대로 가야 World 가 묶음을 그 Gateway 로 넘긴다
    // (0 이나 다른 값이면 World 가 모르는 링크로 보고 그 사람의 통지를 다 버린다).
    TEST_F(ZoneFlowTest, EnterGatewayLinkReachesTheFanoutTargets)
    {
        std::map<uint64_t, std::set<uint64_t>> linksOf;
        _zone->SetFanoutRouteObserverForTest([&linksOf](const std::span<const ClientRoute> targets)
        {
            for (const auto& target : targets)
            {
                linksOf[target.clientSessionId].insert(target.gatewayLinkId);
            }
        });

        const auto enter = [this](const int64_t playerId, const uint64_t gatewayLinkId, const float x)
        {
            ASSERT_NO_FATAL_FAILURE(FromWorld(playerId, Common::W2ZEnterZone{
                .head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = x, .y = 50.0f},
                .gatewayLinkId = gatewayLinkId,
                .characterClass = Common::ECharacterClass::Knight}));
        };
        ASSERT_NO_FATAL_FAILURE(enter(1, 77, 150.0f));
        ASSERT_NO_FATAL_FAILURE(enter(2, 88, 152.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());

        ASSERT_NE(Find(1), nullptr);
        EXPECT_EQ(Find(1)->GetClientRoute(), (ClientRoute{77, ClientOf(1)}));
        EXPECT_EQ(linksOf[ClientOf(1)], (std::set<uint64_t>{77})) << "서로 출현 통지를 받는다";
        EXPECT_EQ(linksOf[ClientOf(2)], (std::set<uint64_t>{88}));
    }

    TEST_F(ZoneFlowTest, LastPickupGoesToWorldBeforeTheLeaveDone)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f));
        const UnitId loot{Core::Ruid::Create()};
        _zone->Units().AddUnit(std::make_shared<Loot>(loot, _zone->GetZoneId(), Common::Position{121.0f, 50.0f},
                                                      Common::ItemTemplateId{2}, 1));

        ASSERT_NO_FATAL_FAILURE(FromWorld(1, PacketId::C2ZPickup, Common::ToBytes(Common::C2ZPickup{.loot = loot})));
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

    // 우편 제목 70000 바이트 = uint16 길이 상한을 넘겨 태스크 바이트 만들기를 일부러 실패시킨다.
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

    // 막는 버그: 예외가 소멸자 바깥 catch 로 빠져 골드 차감이 존 메모리에만 남고 클라이언트는 결과를 못 받았다.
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

    // 막는 버그: catch 안에서 로그를 SetError 보다 먼저 써서, 로그 할당이 다시 던지면 롤백을 건너뛰었다.
    // 훅이 던지기 직전에 "다음 할당 하나 실패"를 걸어 catch 의 첫 할당(로그 줄)이 실패하게 한다.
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

    // 막는 버그: ~LogEntry 는 암묵적 noexcept 라 쓰기(Logger::Write)의 할당 실패가 std::terminate 였다.
    // 짧은 글(SSO, 할당 없음)이라 만들기는 지나가고 쓰기의 첫 할당이 실패한다.
    TEST(LogEntryAllocFailureTest, WriteFailureDropsTheLineInsteadOfTerminating)
    {
        const TestSupport::AllocFailureReset resetAllocations;
        TestSupport::FailAllocations(0, 1);
        LOG.Error(ELogCategory::Zone, "x");
        EXPECT_EQ(TestSupport::PendingAllocationFailures(), 0) << "주입한 할당 실패가 쓰기에서 쓰였다";
    }

    // 막는 버그: 보내는 함수 안에서 직렬화하다 던져 바깥 catch 로 빠졌다(골드 차감이 존 메모리에만 남음).
    // 아직 아무것도 안 보냈으므로 되돌려도 World 와 어긋나지 않는다.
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

    // World 스트림을 먼저 보내도록 순서를 바꾸면 깨진다(World 만 받고 클라이언트는 오류).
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

    // 롤백 뒤 오류 결과를 보내다 던진 예외는 바깥 catch 로 간다: 로그의 Stage 로 어느 단계인지 가린다.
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
            StdoutCapture capture;
            {
                ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
                EXPECT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
            }
            log = capture.Take();
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 250) << "되돌리기는 끝났다";
        EXPECT_TRUE(_timeline.empty()) << "오류 결과를 보내기 전에 던졌다";
        EXPECT_NE(log.find("ZoneUnitOfWork 결말 중 예외"), std::string::npos) << log;
        EXPECT_NE(log.find("Stage : 롤백 중"), std::string::npos) << log;
    }

    // 막는 버그: 상한 검사가 성공 판정 뒤라 World 스트림만 조용히 버려지고 클라이언트에는 성공이 갔다(World 와 갈림).
    // World 스트림 본문이 클라이언트 결과 본문보다 2바이트 커서, 상한을 World 스트림 본문 - 1 로 두면 World 스트림만 넘는다.
    TEST_F(ZoneFlowTest, WorldStreamOverTheSendLimitRollsBackInsteadOfSendingOnlyTheClientResult)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 350));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);

        // 같은 크기의 작업 단위를 한 번 성공시켜 두 본문 크기를 잰다.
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

        _worldSession = _tap.Make(static_cast<uint32_t>(worldStreamBody - 1));
        _worldLink.Set(_worldSession);
        _timeline.clear();
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // 막는 버그: 콜백을 보내기 앞에서 보호 없이 불러, 던지면 SendFrames 를 건너뛰었다(커밋이 존 메모리에만 남음).
    TEST_F(ZoneFlowTest, ThrowingOnCommittedStillSendsTheCommit)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        std::string log;
        StdoutCapture capture;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            EXPECT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
            unitOfWork.OnCommitted([] { throw std::bad_alloc(); });
        }
        log = capture.Take();
        ASSERT_NO_FATAL_FAILURE(Drain());

        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyCommittedAndSent(*player));
        EXPECT_NE(log.find("OnCommitted 콜백 예외"), std::string::npos) << log;
        EXPECT_EQ(log.find("ZoneUnitOfWork 결말 중 예외"), std::string::npos) << "바깥 catch 로 빠지지 않는다: " << log;
    }

    TEST_F(ZoneFlowTest, ThrowingOnCommittedDoesNotSkipTheLaterOnes)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timeline.clear();

        std::vector<int> calls;
        StdoutCapture capture;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            EXPECT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork), EErrorCode::Success);
            unitOfWork.OnCommitted([&calls] { calls.push_back(1); });
            unitOfWork.OnCommitted([] { throw std::bad_alloc(); });
            unitOfWork.OnCommitted([&calls] { calls.push_back(3); });
        }
        (void)capture.Take();
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(calls, (std::vector<int>{1, 3}));
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyCommittedAndSent(*player));
    }

    // 막는 버그: 콜백이 한 칸이라 두 번째가 첫 번째를 지웠다(같은 틱 작업 단위의 우편 미루기 풀기가 소리 없이 빠짐).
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

    // 막는 버그: 콜백 vector 를 범위 for 로 돌던 중 콜백 안 push_back 이 재할당해 반복자가 무효화됐다(UB).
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

    // 보낼 것이 없어 일찍 끝나는 길(IsEmpty)이 콜백보다 앞에 오면 깨진다.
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
    // 파이프라인 없이 TickProcessor 가 하는 일(TakeKillLoots → EZoneMsg::KillLoot)을 받침이 대신해 BASIC 처리기에 넣는다.

    class ZoneFlowKillLootTest : public ZoneFlowTest
    {
    protected:
        // 지금 이 존의 그 사람(없으면 빈 객체)이 죽인 것으로 넣는다.
        void KillLoot(const int64_t playerId, std::vector<UnitId> loots)
        {
            ASSERT_NO_FATAL_FAILURE(GrantKillLoot(::KillLoot{.killer = Common::PlayerId{playerId}, .killerObject = Find(playerId), .loots = std::move(loots)}));
        }

        // TickProcessor 와 같은 변환·같은 owner 로 넣는다(레인 고르기 PushMsg 는 파이프라인이 있어야 해 보지 않는다).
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

        [[nodiscard]] UnitId AddLoot(const float x, const float y, const Common::ItemTemplateId itemType, const int32_t amount)
        {
            const UnitId loot{Core::Ruid::Create()};
            _zone->Units().AddUnit(std::make_shared<Loot>(loot, _zone->GetZoneId(), Common::Position{x, y}, itemType, amount));
            return loot;
        }
    };

    TEST_F(ZoneFlowKillLootTest, KillersLootGoesStraightToTheWalletInOneUnitOfWork)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        static constexpr MonsterSpec kGoldOnly{.dropGold = 6, .dropItem = Common::kNoItem};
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

        ASSERT_NO_FATAL_FAILURE(GrantKillLoot(std::move(killLoots[0])));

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

    TEST_F(ZoneFlowKillLootTest, FullBagLeavesTheItemOnTheGroundButTheGoldGoesIn)
    {
        Common::W2ZEnterZone enter{.head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = 150.0f, .y = 50.0f},
                                   .characterClass = Common::ECharacterClass::Knight};
        for (size_t index = 0; index < Common::kMaxBagSlots; ++index)
        {
            enter.items.push_back(Common::ItemInfo{Common::ItemId{static_cast<int64_t>(7000 + index)}, Common::ItemTemplateId{1}, ZoneLimits{}.maxItemStack});
        }
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, enter));
        // 일부러 멀리 둔다: 즉시 지급은 거리를 보지 않는다.
        const auto gold = AddLoot(190.0f, 90.0f, Common::kNoItem, 5);
        const auto claw = AddLoot(190.8f, 90.0f, Common::ItemTemplateId{3}, 1);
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

    TEST_F(ZoneFlowKillLootTest, DeadOrGoneKillerGetsNothingAndTheLootStays)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 160.0f, 50.0f));
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100'000, std::chrono::steady_clock::now());
        ASSERT_TRUE(Find(1)->IsDead());
        const auto first = AddLoot(151.0f, 50.0f, Common::kNoItem, 3);
        const auto second = AddLoot(161.0f, 50.0f, Common::kNoItem, 3);
        ASSERT_NO_FATAL_FAILURE(Leave(2, Common::ELeaveReason::Disconnect));
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillLoot(1, {first}));
        ASSERT_NO_FATAL_FAILURE(KillLoot(2, {second}));

        EXPECT_TRUE(_timeline.empty()) << "UoW 도 결과도 없다";
        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 0);
        EXPECT_TRUE(_zone->Units().FindUnit(first));
        EXPECT_TRUE(_zone->Units().FindUnit(second));
    }

    // 룻 하나 = 작업 단위 하나라 뒤 룻의 예외가 앞 룻의 골드를 되돌리지 않아야 한다.
    // 예외는 두 번째 룻을 줍기 직전 훅에서 던진다(아무것도 바꾸기 전).
    TEST_F(ZoneFlowKillLootTest, ExceptionOnALaterLootKeepsTheEarlierLootsGold)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        const auto first = AddLoot(151.0f, 50.0f, Common::kNoItem, 5);
        const auto second = AddLoot(151.8f, 50.0f, Common::kNoItem, 7);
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

    // 서버가 연 작업(요청 번호 0)은 오류 결과(RequestAborted)를 보내지 않는다: 클라이언트에 짝지을 요청이 없다.
    TEST_F(ZoneFlowKillLootTest, ExceptionInAServerStartedGrantSendsNoErrorResult)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        const auto only = AddLoot(151.0f, 50.0f, Common::kNoItem, 5);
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

    // ── 우편 만료(서버가 연 작업 = 요청 번호 0) ──────────────────────────────────
    // 실패는 만료 우편을 지운 뒤(태스크가 쌓인 뒤) 존의 테스트 훅에서 흉내 낸다. 틱은 Player::Tick 을 바로 부른다:
    // nowUt 를 정하려고, 그리고 Zone::Tick 은 UnitContainer 가 예외를 잡아 로그만 남긴다.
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

    // 요청 번호 0 은 요청 번호가 있는 쪽과 다른 가지다(오류 결과를 보내지 않음).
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

    // 막는 버그: 바이트 단계 실패는 Tick 이 끝난 뒤(소멸자)에 정해지는데 Tick 이 HasError 만 보고 미루기를 풀어,
    // 되돌린 우편을 같은 초의 다음 틱에 바로 다시 지웠다(실패가 이어지면 틱마다 되풀이).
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

    // 성공으로 정한 뒤 보내기 전 예외: OnCommitted(미루기 풀기)는 보내기 앞에서 이미 불렸어야 한다.
    // 콜백을 보내기 뒤로 옮기면(보내기가 던지면 안 불림) 깨진다.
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
            StdoutCapture capture;
            EXPECT_NO_THROW(TickAt(*player, kNowUt)) << "소멸자가 잡아 로그만 남긴다";
            log = capture.Take();
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(MailCount(*player), 1u) << "성공으로 정한 뒤라 되돌리지 않는다";
        EXPECT_TRUE(_timeline.empty()) << "보내기 전에 던졌다";
        EXPECT_NE(log.find("ZoneUnitOfWork 결말 중 예외"), std::string::npos) << log;
        EXPECT_NE(log.find("Stage : 판정 뒤"), std::string::npos) << log;

        // 미루기가 풀렸는지 보려고 같은 초에 만료된 우편을 하나 더 넣는다.
        {
            ZoneUnitOfWork unitOfWork(player.get());
            ASSERT_EQ(player->Get<MailModel>().WLock()->AddMail(Mail(0, kExpiredUt), ZoneLimits{}.maxMailCount, unitOfWork), EErrorCode::Success);
        }
        ASSERT_EQ(MailCount(*player), 2u);
        TickAt(*player, kNowUt);
        EXPECT_EQ(MailCount(*player), 1u) << "미루기가 풀려 같은 초의 다음 틱이 바로 지운다";
    }

    // 보낼 곳이 없어도 성공이다: 콜백(미루기 풀기)을 "보낼 곳 있음" 확인 뒤로 옮기면 미루기가 남아 깨진다.
    TEST_F(ZoneFlowMailExpireTest, ExpiryWithoutAWorldLinkStillClearsTheRetry)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWithMails(1));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _worldLink.Set(nullptr);
        _timeline.clear();

        TickAt(*player, kNowUt);
        EXPECT_EQ(MailCount(*player), 1u) << "만료 둘을 지웠다(보낼 곳이 없어도 성공)";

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

    // 되돌린 우편은 다음 틱에도 만료라 미루지 않으면 50ms 틱마다 같은 실패를 되풀이한다.
    TEST_F(ZoneFlowMailExpireTest, FailedExpiryIsNotRetriedEveryTick)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWithMails(1));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        int calls = 0;
        _zone->SetMailExpireObserverForTest([&calls](const UnitId) { ++calls; return EErrorCode::MailNotFound; });

        for (int tick = 0; tick < 3; ++tick)
        {
            TickAt(*player, kNowUt);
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

    // 메시지는 처치한 그 객체를 들고 가고 BASIC 이 지금 객체와 같은지 본다(playerId 로만 찾으면 새 접속이 받는다).
    TEST_F(ZoneFlowKillLootTest, KillerWhoLeftAndCameBackDoesNotGetTheOldLoot)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        static constexpr MonsterSpec kGoldOnly{.dropGold = 6, .dropItem = Common::kNoItem};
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
        auto killLoots = _zone->TakeKillLoots();   // BASIC 에 넘기기 전에 나갔다 들어오게 여기서 멈춘다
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

    // 존 이동 퇴장을 지시받았지만 아직 컨테이너에 있는 처치자.
    TEST_F(ZoneFlowKillLootTest, KillerCrossingZonesGetsNothingAndTheLootStays)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        const auto loot = AddLoot(151.0f, 50.0f, Common::kNoItem, 4);
        Find(1)->PrepareLeave(Common::ELeaveReason::Handoff);
        ASSERT_TRUE(Find(1)->IsCrossingZone());
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillLoot(1, {loot}));

        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 0);
        EXPECT_TRUE(_zone->Units().FindUnit(loot));
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty());
    }

    TEST_F(ZoneFlowKillLootTest, LootPickedUpByAnotherPlayerFirstIsNotGrantedAgain)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 160.0f, 50.0f));
        const auto gold = AddLoot(160.5f, 50.0f, Common::kNoItem, 5);
        const auto claw = AddLoot(170.0f, 50.0f, Common::ItemTemplateId{3}, 1);
        ASSERT_NO_FATAL_FAILURE(FromWorld(2, PacketId::C2ZPickup, Common::ToBytes(Common::C2ZPickup{.loot = gold})));
        ASSERT_EQ(Find(2)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5) << "2 가 먼저 주웠다";
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillLoot(1, {gold, claw}));

        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 0) << "먼저 주운 골드는 다시 주지 않는다";
        EXPECT_EQ(Find(2)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5);
        EXPECT_EQ(Find(1)->Get<BagModel>().CountOf(Common::ItemTemplateId{3}), 1) << "남은 아이템은 받는다";
        EXPECT_FALSE(_zone->Units().FindUnit(claw));
        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 1u);
        EXPECT_EQ(streams[0].As<Common::Z2WUnitOfWorkStream>().tasks.size(), 1u) << "아이템 하나만";
    }

    // ── 4. 퇴장 이유 -> 표시 ─────────────────────────────────────────────────────
    // 존 2(x 100~200) 경계 너머(x 96)로 걸어 존 이동을 신고한 사람이 빠진다.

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

    // 본문 첫 바이트가 이유다(WorldFlowTest 가 같은 바이트를 World 쪽에서 본다).
    TEST_F(ZoneFlowLeaveReasonTest, HandoffReasonFromRawWorldBytesKeepsTheGhost)
    {
        ASSERT_NO_FATAL_FAILURE(CrossTheBoundary());
        ASSERT_NO_FATAL_FAILURE(FromWorld(5, PacketId::W2ZLeaveZone, std::vector<byte>{static_cast<byte>(Common::ELeaveReason::Handoff)}));
        ASSERT_NO_FATAL_FAILURE(Tick());

        EXPECT_FALSE(SawDisappear(1, 5));
        EXPECT_TRUE(_zone->IsGhost(UnitId{5}));
    }

    // ── 4-1. 같은 계정의 두 접속 ─────────────────────────────────────────────────
    // DISABLED_: 존은 이 전제(playerId 하나에 접속 하나)를 스스로 지키지 않아 아직 실패한다. 같은 playerId 의 두 번째 입장을
    // "되돌아온 같은 사람"으로 보고 옛 Player·접속 id 를 쓰며, 퇴장은 접속 id 를 보지 않고 playerId 로 지운다.
    // 지금은 World 가 막는다(LoginProcessor::RefusePreviousConnection). 존이 스스로 지키게 바꿀 때 켠다.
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

    // ── 6. 입장 순서와 되돌아온 경우의 스냅샷 ──────────────────────────────────

    // 클라이언트는 입장 통지에서 시야를 비우므로 출현이 먼저 오면 안 된다.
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

    // Init 한 줄을 빠뜨리면 그 모델을 처음 쓰는 요청에서야 프로세스가 멈추므로 입장 직후에 본다.
    TEST_F(ZoneFlowTest, EnterZoneFillsEveryModelSlot)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        EXPECT_EQ(TestSupport::CountEmptyModels(*player), 0);
    }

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

    // ── 이동 검증: 거절이면 서버 위치는 그대로, 보정은 그 사람에게만 ────────────────────────────

    TEST_F(ZoneFlowTest, RejectedMoveSendsTheCorrectionOnlyToTheMover)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 122.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timeline.clear();

        constexpr float nan = std::numeric_limits<float>::quiet_NaN();
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{nan, 50.0f}}));
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{nan, 50.0f}}));   // 보정이 닿기 전: 조용히 버린다

        auto corrections = EventsFor(1, PacketId::Z2CMoveCorrect);
        ASSERT_EQ(corrections.size(), 1u);
        EXPECT_EQ(corrections[0].source, Event::ESource::ClientRelay) << "팬아웃이 아니라 그 사람 접속으로";
        const auto first = corrections[0].As<Common::Z2CMoveCorrect>();
        EXPECT_EQ(first.reason, Common::EMoveReject::NotFinite);
        EXPECT_FLOAT_EQ(first.position.x, 120.0f) << "받아들인 마지막 요청 좌표(여기서는 입장 좌표)";
        EXPECT_FLOAT_EQ(first.position.y, 50.0f);
        EXPECT_TRUE(EventsFor(2, PacketId::Z2CMoveCorrect).empty()) << "다른 사람은 받지 않는다";
        EXPECT_EQ(Find(1)->Get<MoveComponent>()->GetRejects(), 1u);

        ASSERT_NO_FATAL_FAILURE(Tick());
        EXPECT_FLOAT_EQ(Find(1)->GetPosition().x, 120.0f) << "거절된 좌표로 가지 않는다";

        // 보정 좌표를 되보내고 거기서 다시 걷는 클라이언트는 바로 받는다(연속 거절 없음).
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{120.0f, 50.0f}}));
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{121.5f, 50.0f}}));
        ASSERT_NO_FATAL_FAILURE(Tick());
        EXPECT_EQ(EventsFor(1, PacketId::Z2CMoveCorrect).size(), 1u);
        EXPECT_FLOAT_EQ(Find(1)->GetPosition().x, 121.5f);

        // 다시 걸어 기다림이 끝났으니 다음 거절은 새 사건이다.
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{196.5f, 50.0f}}));   // 75: 상한(100) 안, 예산(36) 밖
        corrections = EventsFor(1, PacketId::Z2CMoveCorrect);
        ASSERT_EQ(corrections.size(), 2u);
        EXPECT_EQ(corrections[1].As<Common::Z2CMoveCorrect>().reason, Common::EMoveReject::TooFast);
        EXPECT_FLOAT_EQ(corrections[1].As<Common::Z2CMoveCorrect>().position.x, 121.5f);
        EXPECT_EQ(Find(1)->Get<MoveComponent>()->GetRejects(), 2u);
    }

    // 쓰러져 있을 때 온 이동은 예전처럼 조용히 버린다(쓰러지는 순간 날아오던 이동이라 세지도 보정하지도 않는다).
    TEST_F(ZoneFlowTest, MoveWhileDeadIsDroppedWithoutCorrection)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        (void)player->Get<CombatComponent>().WLock()->TakeDamage(100'000, std::chrono::steady_clock::now());
        ASSERT_TRUE(player->IsDead());
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{121.0f, 50.0f}}));
        ASSERT_NO_FATAL_FAILURE(Tick());
        EXPECT_TRUE(EventsFor(1, PacketId::Z2CMoveCorrect).empty());
        EXPECT_EQ(player->Get<MoveComponent>()->GetRejects(), 0u);
        EXPECT_FLOAT_EQ(player->GetPosition().x, 120.0f);
    }

    // 누적은 접속 후 값이다: 입장 패킷의 값에서 이어 세고, 존 이동 요청에 실어 올린다.
    TEST_F(ZoneFlowTest, MoveRejectsComeInWithTheEnterAndGoOutWithTheZoneTransfer)
    {
        Common::W2ZEnterZone enter{.head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = 120.0f, .y = 50.0f},
                                   .characterClass = Common::ECharacterClass::Knight, .moveRejects = 5};
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, enter));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        EXPECT_EQ(player->Get<MoveComponent>()->GetRejects(), 5u);

        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{1'000.0f, 50.0f}}));
        EXPECT_EQ(EventsFor(1, PacketId::Z2CMoveCorrect).back().As<Common::Z2CMoveCorrect>().reason, Common::EMoveReject::TooFar);

        const auto transfer = TickProcessor::ToZoneTransfer(_zone->GetZoneId(), *player, 201.0f, 50.0f);
        EXPECT_EQ(transfer.moveRejects, 6u);
        EXPECT_EQ(transfer.zoneId, _zone->GetZoneId());
    }

    // 0.05초마다 보낸 정상 걸음 60개(3초치)가 BASIC 레인이 밀려 한꺼번에 처리됐다. 예산은 처리 시각이 아니라 받은 시각으로 잰다.
    TEST_F(ZoneFlowTest, MovesBunchedByALaneStallAreMeasuredByTheirReceiveTime)
    {
        using namespace std::chrono_literals;
        ASSERT_NO_FATAL_FAILURE(Enter(1, 105.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timeline.clear();

        const auto receivedFrom = std::chrono::steady_clock::now() - 3s;
        float x = 105.0f;
        for (int32_t i = 1; i <= 60; ++i)
        {
            x += 1.5f;   // 기사 30 x 0.05초
            ASSERT_NO_FATAL_FAILURE(FromWorldReceivedAt(1, Common::C2ZMove{.move = Common::Position{x, 50.0f}}, receivedFrom + i * 50ms));
        }
        EXPECT_TRUE(EventsFor(1, PacketId::Z2CMoveCorrect).empty());
        EXPECT_EQ(Find(1)->Get<MoveComponent>()->GetRejects(), 0u);
        ASSERT_NO_FATAL_FAILURE(Tick());
        EXPECT_FLOAT_EQ(Find(1)->GetPosition().x, x);
    }

    // 위 TC 는 받은 시각을 직접 넣는다. 실제로 그 시각을 찍는 곳은 LB 가 BASIC 으로 넘길 때다(빠지면 HandleMove 가 처리 시각으로
    // 대신해 레인 대기가 다시 TooFast 가 된다). 실제 레인(LB → BASIC)에 봉투를 넣어 BASIC 이 받은 본문을 본다.
    class ZoneLbToBasicTest : public ::testing::Test
    {
    protected:
        // BASIC 에서 FromWorldStream 본문을 받아 둔다.
        class RecordingBasic final : public Core::MessageProcessor
        {
        public:
            [[nodiscard]] std::string_view Name() const override { return "RecordingBasic"; }
            void RegistHandler() override { Regist(EZoneMsg::FromWorldStream, &RecordingBasic::OnFromWorld); }

            [[nodiscard]] std::optional<FromWorldStreamBody> Received() const
            {
                const std::lock_guard lock(_mutex);
                return _received;
            }

        private:
            void OnFromWorld(const Core::OwnerId& /*owner*/, const FromWorldStreamBody& body)
            {
                const std::lock_guard lock(_mutex);
                _received = body;
            }

            mutable std::mutex _mutex;
            std::optional<FromWorldStreamBody> _received;
        };

        void SetUp() override
        {
            auto& holder = Core::ProducerHolder::Instance();
            holder.InitProducer(Core::EProducerType::Lb, 1);
            holder.InitProducer(Core::EProducerType::Basic, 1);
            ZoneLaneTarget target;
            target.lb = holder.GetProducer(Core::EProducerType::Lb)->AddProcessor(
                std::make_unique<ZoneNetworkProcessor>(kZone, _worldLink));
            auto basic = std::make_unique<RecordingBasic>();
            _basic = basic.get();
            target.basic = holder.GetProducer(Core::EProducerType::Basic)->AddProcessor(std::move(basic));
            Ids().zones[kZone] = target;
            holder.Start();
        }

        void TearDown() override
        {
            auto& holder = Core::ProducerHolder::Instance();
            holder.Stop();
            holder.Shutdown();
            Ids() = ZoneProcessorIds{};
        }

        static constexpr Common::ZoneId kZone{1};
        Core::SessionHolder _worldLink;
        RecordingBasic* _basic{};
    };

    TEST_F(ZoneLbToBasicTest, BasicBodyFromTheLbIsStampedWithTheReceiveTime)
    {
        using namespace std::chrono_literals;
        const std::vector<byte> inner = Common::ToBytes(Common::C2ZMove{.move = Common::Position{1.0f, 2.0f}});
        const auto before = std::chrono::steady_clock::now();
        Core::PushMsg<Core::EProducerType::Lb>(
            EZoneMsg::OnRecvStream, Ids().ZoneTarget(kZone).lb, Core::OwnerId{1},
            RecvStreamBody{nullptr, PacketId::W2ZPlayerStream,
                           Common::WrapPlayerStream(7, 70, static_cast<uint16_t>(PacketId::C2ZMove), inner)});

        std::optional<FromWorldStreamBody> body;
        for (int32_t i = 0; i < 500 && !body; ++i)
        {
            std::this_thread::sleep_for(2ms);
            body = _basic->Received();
        }
        const auto after = std::chrono::steady_clock::now();
        ASSERT_TRUE(body) << "LB 가 BASIC 으로 넘겼다";

        EXPECT_NE(body->receivedAt, std::chrono::steady_clock::time_point{}) << "받은 시각을 찍는다";
        EXPECT_GE(body->receivedAt, before);
        EXPECT_LE(body->receivedAt, after);
        EXPECT_EQ(body->packetId, PacketId::C2ZMove);
        EXPECT_EQ(body->playerId, Common::PlayerId{7});
        EXPECT_EQ(body->clientSessionId, Core::SessionId{70});
        EXPECT_EQ(body->payload, inner);
    }

    // 받아들인 이동이 틱에 확정되기 전에 쓰러지면 틱이 요청을 지워 서버 위치가 남는다. 부활 통지 좌표에서 다시 걷는 클라이언트는 거절되지 않는다.
    TEST_F(ZoneFlowTest, MoveAfterRespawnIsMeasuredFromTheRespawnPosition)
    {
        using namespace std::chrono_literals;
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);

        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{150.0f, 50.0f}}));   // 30: 예산 36 안
        const auto diedAt = std::chrono::steady_clock::now();
        (void)player->Get<CombatComponent>().WLock()->TakeDamage(100'000, diedAt);
        ASSERT_NO_FATAL_FAILURE(TickAt(diedAt));
        ASSERT_FLOAT_EQ(player->GetPosition().x, 120.0f) << "확정 전에 쓰러져 요청이 지워졌다(전제)";

        _timeline.clear();
        const auto revivedAt = diedAt + std::chrono::milliseconds{Common::kPlayerRespawnMs} + 50ms;
        ASSERT_NO_FATAL_FAILURE(TickAt(revivedAt));
        ASSERT_FALSE(player->IsDead());
        const auto respawn = EventsFor(1, PacketId::Z2CRespawnNotify);
        ASSERT_EQ(respawn.size(), 1u);
        EXPECT_FLOAT_EQ(respawn[0].As<Common::Z2CRespawnNotify>().position.x, 120.0f);

        ASSERT_NO_FATAL_FAILURE(FromWorldReceivedAt(1, Common::C2ZMove{.move = Common::Position{110.0f, 50.0f}}, revivedAt + 50ms));   // 부활 좌표에서 10
        EXPECT_TRUE(EventsFor(1, PacketId::Z2CMoveCorrect).empty()) << "받아들인 요청(150)에서 재면 40 이라 TooFast 다";
        EXPECT_EQ(player->Get<MoveComponent>()->GetRejects(), 0u);
    }

    // World 링크가 없으면 존 이동 요청을 보내지 못하고 표시만 푼다(경계에 갇히지 않게). 그때는 본인 HP·MP 도 같은 링크라 보낼 수 없다.
    // 링크가 돌아온 뒤 다음 경계 넘기가 존 이동 요청을 보내고, 새 존 입장이 지금 HP·MP 를 보낸다(EnteringSendsMyHpAfterTheSnapshot).
    TEST_F(ZoneFlowTest, CrossingWithoutAWorldLinkReleasesTheMarkAndTheNextCrossingAfterTheLinkReturnsIsSent)
    {
        TickProcessor tick(_zone);
        tick.RegistHandler();
        const auto runTick = [&] {
            Core::Message message{};
            message.msgType = static_cast<uint32_t>(EZoneMsg::ZoneTick);
            message.body = std::make_shared<ZoneTickBody>(ZoneTickBody{.deltaSeconds = 0.05f});
            ASSERT_NO_FATAL_FAILURE(tick.OnMessage(message));
            ASSERT_NO_FATAL_FAILURE(Drain());
        };
        ASSERT_NO_FATAL_FAILURE(Enter(1, 100.5f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timeline.clear();

        _worldLink.Clear();
        StdoutCapture capture;   // BROADCAST 레인이 없는 받침이라 비우기 요청이 경고를 남긴다
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{99.5f, 50.0f}}));
        ASSERT_NO_FATAL_FAILURE(runTick());
        EXPECT_FALSE(Find(1)->IsCrossingZone()) << "표시를 풀어 다시 시도할 수 있게";
        EXPECT_TRUE(_timeline.empty()) << "링크가 없으면 존 이동 요청도 본인 HP·MP 도 나가지 않는다";

        _worldLink.Set(_worldSession);
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{99.5f, 50.0f}}));
        ASSERT_NO_FATAL_FAILURE(runTick());
        (void)capture.Take();
        EXPECT_TRUE(Find(1)->IsCrossingZone());
        EXPECT_EQ(EventsFor(1, PacketId::Z2WZoneTransfer).size(), 1u) << "링크가 돌아온 뒤 다음 경계 넘기는 존 이동 요청을 보낸다";
    }

    // 존 2(x 100~200, y 0~100)의 오른쪽 변(x 200)은 월드 끝이다. 그 너머로의 작은 걸음은 존 이동(되돌림 왕복)이 되지 않는다.
    TEST_F(ZoneFlowTest, MoveOutsideTheWorldIsRejectedWithoutAZoneTransfer)
    {
        auto limits = _zone->GetLimits();
        limits.world = WorldBoundsOf(GetGameData().GetAll<ZoneDef>());   // 받침의 존 표: 존 1 하나(0~200)
        ASSERT_FLOAT_EQ(limits.world.xMax, 200.0f);
        _zone->SetLimits(limits);

        ASSERT_NO_FATAL_FAILURE(Enter(1, 199.5f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 100.5f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timeline.clear();

        for (int32_t i = 0; i < 3; ++i)
        {
            ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{200.5f, 50.0f}}));   // 거리 1
            ASSERT_NO_FATAL_FAILURE(Tick());
            EXPECT_TRUE(_zone->TakeCrossings().empty()) << "월드 밖은 존 이동이 아니다(받으면 World 가 되돌리는 왕복이 걸음마다 난다)";
        }
        EXPECT_FLOAT_EQ(Find(1)->GetPosition().x, 199.5f);
        const auto corrections = EventsFor(1, PacketId::Z2CMoveCorrect);
        ASSERT_EQ(corrections.size(), 1u) << "같은 사건(기다림 안)은 보정 한 번";
        EXPECT_EQ(corrections[0].As<Common::Z2CMoveCorrect>().reason, Common::EMoveReject::OutOfWorld);
        EXPECT_FLOAT_EQ(corrections[0].As<Common::Z2CMoveCorrect>().position.x, 199.5f);

        // 존 경계(x 100)를 넘는 것은 월드 안이라 그대로 존 이동이다.
        ASSERT_NO_FATAL_FAILURE(FromWorld(2, Common::C2ZMove{.move = Common::Position{99.5f, 50.0f}}));
        ASSERT_NO_FATAL_FAILURE(Tick());
        EXPECT_EQ(_zone->TakeCrossings().size(), 1u);
        EXPECT_TRUE(EventsFor(2, PacketId::Z2CMoveCorrect).empty());
    }

    // 새 존 입장의 기준 좌표는 head(경계 밖 첫 요청)이고 예산은 첫 이동에서 가득 찬다. 클라이언트는 존 이동 동안 계속 걸었으므로
    // 존 이동이 상한(기사 36 = 1.2초, 마법사 32.4 = 1.2초)보다 오래 걸리면 첫 이동이 TooFast 로 한 번 보정된다.
    TEST_F(ZoneFlowTest, FirstMoveAfterAHandoffIsMeasuredFromTheHead)
    {
        struct Case
        {
            Common::ECharacterClass characterClass;
            float cap;
        };
        for (const auto [index, c] : std::views::enumerate(std::array{Case{Common::ECharacterClass::Knight, 36.0f},
                                                                      Case{Common::ECharacterClass::Mage, 32.4f}}))
        {
            const int64_t below = 10 + index * 2;
            const int64_t above = below + 1;
            ASSERT_NO_FATAL_FAILURE(Enter(below, 110.0f, 20.0f, 0, c.characterClass));
            ASSERT_NO_FATAL_FAILURE(Enter(above, 110.0f, 60.0f, 0, c.characterClass));

            ASSERT_NO_FATAL_FAILURE(FromWorld(below, Common::C2ZMove{.move = Common::Position{110.0f + c.cap - 0.1f, 20.0f}}));
            EXPECT_TRUE(EventsFor(below, PacketId::Z2CMoveCorrect).empty()) << "상한 바로 아래";
            EXPECT_EQ(Find(below)->Get<MoveComponent>()->GetRejects(), 0u);

            ASSERT_NO_FATAL_FAILURE(FromWorld(above, Common::C2ZMove{.move = Common::Position{110.0f + c.cap + 0.1f, 60.0f}}));
            const auto corrections = EventsFor(above, PacketId::Z2CMoveCorrect);
            ASSERT_EQ(corrections.size(), 1u) << "상한 바로 위";
            EXPECT_EQ(corrections[0].As<Common::Z2CMoveCorrect>().reason, Common::EMoveReject::TooFast);
            EXPECT_FLOAT_EQ(corrections[0].As<Common::Z2CMoveCorrect>().position.x, 110.0f) << "head 로";
        }
    }

    // 실제 존 이동: 떠난 존이 되돌려 보낸 이동과 클라이언트가 계속 보낸 이동이 새 존 LB 에 거의 같은 시각으로 몰려 들어온다.
    // 상한(1.2초치)을 넘은 만큼은 보정 한 번으로 끝나야 한다(README "새 존의 첫 이동이 한 번 보정"). 한 걸음만 넘는 경우(25)는
    // 보정이 닿기 전(RTT 300ms) 예측 이동이 예산을 따라잡는다.
    TEST_F(ZoneFlowTest, MovesBunchedByAHandoffAreCorrectedOnce)
    {
        using namespace std::chrono_literals;
        constexpr int32_t kRttSteps = 6;
        for (const auto [index, bunch] : std::views::enumerate(std::array{25, 30}))
        {
            const int64_t playerId = 20 + index;
            const float y = 20.0f + static_cast<float>(index) * 40.0f;
            constexpr float head = 105.0f;
            ASSERT_NO_FATAL_FAILURE(Enter(playerId, head, y));
            ASSERT_NO_FATAL_FAILURE(Tick());

            const auto arrivedAt = std::chrono::steady_clock::now();
            float x = head;
            for (int32_t k = 0; k < bunch; ++k)
            {
                x += 1.5f;
                ASSERT_NO_FATAL_FAILURE(FromWorldReceivedAt(playerId, Common::C2ZMove{.move = Common::Position{x, y}}, arrivedAt));
            }
            auto corrections = EventsFor(playerId, PacketId::Z2CMoveCorrect);
            ASSERT_EQ(corrections.size(), 1u) << bunch;
            const float correctTo = corrections[0].As<Common::Z2CMoveCorrect>().position.x;
            EXPECT_FLOAT_EQ(correctTo, head + 36.0f) << "상한까지 받았다";

            int32_t step = 1;
            for (int32_t k = 0; k < kRttSteps; ++k, ++step)
            {
                x += 1.5f;
                ASSERT_NO_FATAL_FAILURE(FromWorldReceivedAt(playerId, Common::C2ZMove{.move = Common::Position{x, y}}, arrivedAt + step * 50ms));
            }

            x = correctTo;   // 보정이 닿아 그 좌표를 되보낸다
            ASSERT_NO_FATAL_FAILURE(FromWorldReceivedAt(playerId, Common::C2ZMove{.move = Common::Position{x, y}}, arrivedAt + step * 50ms));
            for (int32_t k = 0; k < 20; ++k, ++step)
            {
                x += 1.5f;
                ASSERT_NO_FATAL_FAILURE(FromWorldReceivedAt(playerId, Common::C2ZMove{.move = Common::Position{x, y}}, arrivedAt + step * 50ms));
            }
            ASSERT_NO_FATAL_FAILURE(Tick());
            EXPECT_EQ(EventsFor(playerId, PacketId::Z2CMoveCorrect).size(), 1u) << bunch << ": 보정 한 번";
            EXPECT_EQ(Find(playerId)->Get<MoveComponent>()->GetRejects(), 1u) << bunch;
            EXPECT_FLOAT_EQ(Find(playerId)->GetPosition().x, correctTo + 30.0f) << bunch << ": 보정 좌표에서 이어 걸었다";
        }
    }

    // 존 이동이 막혀 되돌아온 사람의 스냅샷은 패킷(World 캐시 사본)이 아니라 살아 있는 Player 의 값이다(World 에 아직 안 닿은 변경 포함).
    TEST_F(ZoneFlowTest, ReturnedPlayerSnapshotCarriesTheLivePlayerValues)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 130.0f, 50.0f, 3));
        ASSERT_NO_FATAL_FAILURE(Tick());

        const auto returning = Find(2);
        ASSERT_TRUE(returning);
        RecordingUnitOfWork pickup;
        ASSERT_EQ(returning->Get<CurrencyModel>().AddCurrency(ECurrencyType::Gold, 4, pickup), EErrorCode::Success);
        ASSERT_TRUE(returning->TryBeginZoneCrossing()) << "경계를 넘어 존 이동을 요청한 상태";
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(Enter(2, 130.0f, 50.0f, 3));   // World 가 되돌려 보냈다(패킷의 골드 3 은 World 캐시 사본)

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

    class ZoneFlowLevelTest : public ZoneFlowKillLootTest
    {
    protected:
        static constexpr std::string_view kLevelsCsv =
            "level,exp_to_next,hp_pct,attack_pct\n"
            "1,100,100,100\n2,200,110,105\n3,350,120,110\n4,550,130,115\n5,800,140,120\n"
            "6,1100,150,125\n7,1500,160,130\n8,2000,170,135\n9,2600,180,140\n10,0,200,150\n";

        ZoneFlowLevelTest()
        {
            // 입장 처리가 전역 GameData 의 레벨 표로 LevelModel 을 세우므로 입장 전에 levels.csv 와 같은 수치로 다시 읽는다.
            GameData::LoadFromText("id,column,row,size\n1,0,0,200\n",
                                   "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n1,40,20,8,25,4,1200,4,3,\n",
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

    // 따로 여는 이유: 룻 예외가 경험치를 되돌리지 않게.
    TEST_F(ZoneFlowLevelTest, ExpAndLootAreSeparateUnitsOfWorkExpFirst)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        const auto gold = AddLoot(151.0f, 50.0f, Common::kNoItem, 5);
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillExp(1, 10, {gold}));

        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 2u);
        EXPECT_EQ(streams[0].As<Common::Z2WUnitOfWorkStream>().tasks.at(0).kind, static_cast<uint16_t>(Common::ETaskType::LevelUpdate));
        EXPECT_EQ(streams[1].As<Common::Z2WUnitOfWorkStream>().tasks.at(0).kind, static_cast<uint16_t>(Common::ETaskType::CurrencyUpdate));
        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5);
    }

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

    TEST_F(ZoneFlowLevelTest, MaxLevelKillerSendsNothing)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::LevelInfo{.level = 10, .exp = 0}));
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHpView().maxHp, 300) << "레벨 10 = 기사 150 x 200%";
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(KillExp(1, 500));

        EXPECT_EQ(Find(1)->Get<LevelModel>().Get(), (Common::LevelInfo{.level = 10, .exp = 0}));
        EXPECT_TRUE(_timeline.empty());
    }

    TEST_F(ZoneFlowLevelTest, DeadKillerStillGetsExpButStaysDown)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::LevelInfo{.level = 1, .exp = 90}));
        ASSERT_NO_FATAL_FAILURE(Tick());   // 통지는 시야 격자로 받는 사람을 고르므로 격자에 먼저 넣는다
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

    // 전투 칸(최대 HP·보이는 레벨)은 레벨의 사본이라 되돌리기를 빠뜨리기 쉽다.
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

    TEST_F(ZoneFlowLevelTest, RealKillOffersTheMonsterExpEvenWithLootGrantOff)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        _zone->SetKillLootGrant(EKillLootGrant::Off);
        static constexpr MonsterSpec kExpMonster{.dropGold = 6, .dropItem = Common::kNoItem, .exp = 40};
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

    // 레벨 5 attack_pct 120%: 베기 20 -> 24.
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

// ── 봇 상태(오프라인 모드·개발 봇, Docs/offline-mode.html) ──────────────────────
namespace
{
    class ZoneFlowBotStateTest : public ZoneFlowTest
    {
    protected:
        void EnterAs(const int64_t playerId, const float x, const float y, const Common::EBotKind kind)
        {
            const Common::W2ZEnterZone enter{.head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = x, .y = y},
                                             .characterClass = Common::ECharacterClass::Knight,
                                             .botKind = kind};
            ASSERT_NO_FATAL_FAILURE(FromWorld(playerId, enter));
        }

        [[nodiscard]] std::vector<Common::Z2CBotStateNotify> StateNotifiesFor(const int64_t viewer) const
        {
            return EventsFor(viewer, PacketId::Z2CBotStateNotify)
                | std::views::transform([](const auto& event) { return event.template As<Common::Z2CBotStateNotify>(); })
                | std::ranges::to<std::vector>();
        }

        [[nodiscard]] std::optional<Common::UnitAppearInfo> AppearOf(const int64_t viewer, const int64_t unit) const
        {
            for (const auto& event : EventsFor(viewer, PacketId::Z2CUnitAppear))
            {
                for (const auto& info : event.template As<Common::Z2CUnitAppear>().units)
                {
                    if (info.unitId == UnitId{unit})
                    {
                        return info;
                    }
                }
            }
            return std::nullopt;
        }
    };

    TEST_F(ZoneFlowBotStateTest, StateFromAPlayerWhoIsNotABotIsDropped)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAs(1, 120.0f, 50.0f, Common::EBotKind::None));
        ASSERT_NO_FATAL_FAILURE(EnterAs(2, 122.0f, 50.0f, Common::EBotKind::None));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZBotState{.state = Common::EBotState::Hunting}));
        EXPECT_TRUE(StateNotifiesFor(2).empty()) << "사람이 스스로 봇이라 주장해 머리 위 표시를 바꾸지 못한다";
        EXPECT_EQ(Find(1)->GetBotState(), Common::EBotState::None);

        // Warning 은 접속마다 처음 한 번만 남기고 그 뒤는 센다(NoteRejectedBotState 가 처음만 참).
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZBotState{.state = Common::EBotState::Looting}));
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZBotState{.state = Common::EBotState::Moving}));
        EXPECT_EQ(Find(1)->GetRejectedBotStates(), 3u);
        EXPECT_FALSE(Find(1)->NoteRejectedBotState()) << "처음이 아니면 Warning 을 남기지 않는다";
    }

    TEST_F(ZoneFlowBotStateTest, BotStateGoesToEveryoneWhoSeesTheBotOnlyWhenItChanges)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAs(1, 120.0f, 50.0f, Common::EBotKind::Offline));
        ASSERT_NO_FATAL_FAILURE(EnterAs(2, 122.0f, 50.0f, Common::EBotKind::None));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZBotState{.state = Common::EBotState::Hunting}));
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZBotState{.state = Common::EBotState::Hunting}));
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZBotState{.state = static_cast<Common::EBotState>(200)}));
        const auto seen = StateNotifiesFor(2);
        ASSERT_EQ(seen.size(), 1u) << "같은 상태 다시·모르는 값은 알리지 않는다";
        EXPECT_EQ(seen[0].unitId, UnitId{1});
        EXPECT_EQ(seen[0].botKind, Common::EBotKind::Offline);
        EXPECT_EQ(seen[0].botState, Common::EBotState::Hunting);
        EXPECT_EQ(StateNotifiesFor(1).size(), 1u) << "봇 자신도 받는다(둘레에 자기 포함)";
    }

    TEST_F(ZoneFlowBotStateTest, SomeoneWhoArrivesLaterSeesTheStateInTheAppearInfo)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAs(1, 120.0f, 50.0f, Common::EBotKind::Dev));
        ASSERT_NO_FATAL_FAILURE(Tick());
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZBotState{.state = Common::EBotState::Resting}));
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(EnterAs(2, 122.0f, 50.0f, Common::EBotKind::None));
        ASSERT_NO_FATAL_FAILURE(Tick());
        const auto info = AppearOf(2, 1);
        ASSERT_TRUE(info.has_value());
        EXPECT_EQ(info->botKind, Common::EBotKind::Dev);
        EXPECT_EQ(info->botState, Common::EBotState::Resting);
        const auto human = AppearOf(1, 2);
        ASSERT_TRUE(human.has_value());
        EXPECT_EQ(human->botKind, Common::EBotKind::None);
    }

    // ── 상점·물약·MP(Docs/npc-shop.html) ─────────────────────────────────────

    // 존 2(세계 x 100~200, y 0~100)의 상점 NPC 1 은 존 안 (50, 50) = 세계 (150, 50). NPC 2 는 마을 사람, NPC 3 은 존 1 의 상점.
    // 아이템 6 은 상점이 사지 않는다(sell_price 0). 기술 7(반사 처치)은 MP 25 를 쓰게 바꿔 둔다.
    class ZoneFlowShopTest : public ZoneFlowTest
    {
    protected:
        static constexpr std::string_view kZonesCsv = "id,column,row,size\n1,0,0,100\n2,1,0,100\n";
        static constexpr std::string_view kItemsCsv =
            "id,item_type,stackable,hp,mp,buy_price,sell_price\n"
            "1,material,1,0,0,0,2\n2,material,1,0,0,0,3\n3,material,1,0,0,0,4\n"
            "4,potion,1,50,0,20,5\n5,potion,1,0,30,25,6\n6,material,1,0,0,0,0\n";
        static constexpr std::string_view kNpcsCsv = "id,zone,x,y,role\n1,2,50,50,shop\n2,2,60,50,villager\n3,1,50,50,shop\n";
        static constexpr std::string_view kShopCsv = "id,npc_id,item_id\n1,1,4\n2,1,5\n3,3,4\n";
        // 기사 max_mp 20(반사 25 를 못 쓴다), 마법사 30.
        static constexpr std::string_view kClassesCsv =
            "id,key,hp,move_speed,skills,max_mp,hp_regen,mp_regen\n"
            "1,knight,150,30,1|2|3|7,20,4,1\n"
            "2,mage,90,27,4|5|6|7,30,2,2\n";
        static constexpr std::string_view kSkillsCsv =
            "id,key,name,shape,origin,range,size,angle,width,cast_ms,cooldown_ms,damage,projectile_speed,max_targets,effect,duration_ms,mp_cost\n"
            "1,knight_slash,베기,single,target,5,0,0,0,0,600,20,0,1,none,0,0\n"
            "2,knight_cleave,휩쓸기,fan,self,6,7,120,0,300,4000,24,0,5,none,0,2\n"
            "3,knight_thrust,관통 찌르기,line,self,10,10,0,3,500,6000,30,0,4,none,0,3\n"
            "4,mage_bolt,마력탄,single,target,20,0,0,0,0,1000,15,40,1,none,0,0\n"
            "5,mage_flame,화염 폭발,circle,target,14,6,0,0,1000,6000,22,0,8,none,0,3\n"
            "6,mage_lance,번개 창,line,self,18,18,0,2.5,600,5000,18,0,6,none,0,2\n"
            "7,reflect_kill,반사 처치,self,self,0,0,0,0,0,30000,0,0,1,reflect_kill,15000,25\n";

        static constexpr float kNpcX = 150.0f;
        static constexpr float kNpcY = 50.0f;

        ZoneFlowShopTest()
        {
            GameData::LoadFromText(kZonesCsv, TestSupport::kTestMonstersCsv, TestSupport::kTestSpawnsCsv, kClassesCsv, kSkillsCsv,
                                   GameData::kFlatLevelsCsv, kItemsCsv, kNpcsCsv, kShopCsv);
        }

        void EnterWith(const int64_t playerId, const float x, const int64_t gold, std::vector<Common::ItemInfo> items,
                       const Common::ECharacterClass characterClass = Common::ECharacterClass::Knight)
        {
            Common::W2ZEnterZone enter{.head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = x, .y = kNpcY},
                                       .characterClass = characterClass};
            enter.currencies.push_back(Common::CurrencyInfo{ECurrencyType::Gold, gold});
            enter.items = std::move(items);
            ASSERT_NO_FATAL_FAILURE(FromWorld(playerId, enter));
            _timeline.clear();
        }

        [[nodiscard]] int64_t Gold(const int64_t playerId) const { return Find(playerId)->Get<CurrencyModel>().Get(ECurrencyType::Gold); }

        template <typename TResult>
        [[nodiscard]] TResult OnlyResult(const int64_t playerId) const
        {
            const auto results = EventsFor(playerId, TResult::kPacketId);
            EXPECT_EQ(results.size(), 1u);
            return results.empty() ? TResult{} : results.back().template As<TResult>();
        }

        [[nodiscard]] int32_t Buy(const uint16_t npcId, const uint16_t templateId, const int32_t count)
        {
            _timeline.clear();
            FromWorld(1, Common::C2ZNpcShopBuy{.npcId = npcId, .templateId = templateId, .count = count});
            return OnlyResult<Common::Z2CNpcShopBuyResult>(1).errorCode;
        }

        [[nodiscard]] Common::Z2CNpcShopSellResult Sell(const Common::ItemId itemId, const int32_t count)
        {
            _timeline.clear();
            FromWorld(1, Common::C2ZNpcShopSell{.itemId = itemId, .count = count});
            return OnlyResult<Common::Z2CNpcShopSellResult>(1);
        }

        [[nodiscard]] Common::Z2CItemUseResult Use(const Common::ItemId itemId)
        {
            _timeline.clear();
            FromWorld(1, Common::C2ZItemUse{.itemId = itemId});
            return OnlyResult<Common::Z2CItemUseResult>(1);
        }

        [[nodiscard]] static int32_t Code(const EErrorCode code) { return static_cast<int32_t>(code); }
    };

    // 팬아웃 관찰 훅을 끄고 진짜 BROADCAST 레인(BroadcastProcessor)을 띄운다: 타임라인이 World 링크에 실제로 나간 순서다.
    // 팬아웃은 FlushBroadcast 를 부를 때까지 레인의 묶음에 남는다(제품은 틱 끝·10ms 타이머가 비운다) -- 그 사이에 직접 보낸 것이 앞선다.
    class ZoneFlowWireTest : public ZoneFlowShopTest
    {
    protected:
        void SetUp() override
        {
            auto& holder = Core::ProducerHolder::Instance();
            holder.InitProducer(Core::EProducerType::Broadcast, 1);
            ZoneLaneTarget target;
            target.broadcast = holder.GetProducer(Core::EProducerType::Broadcast)->AddProcessor(std::make_unique<BroadcastProcessor>(
                _zone->GetZoneId(), _worldLink, static_cast<uint32_t>(Common::kMaxFrameBodyBytes), _zone->Perf()));
            target.broadcastOwner = Core::OwnerId{static_cast<int64_t>(_zone->GetZoneId().Value())};
            Ids().zones[_zone->GetZoneId()] = target;
            _zone->SetFanoutObserverForTest(nullptr);
            holder.Start();
        }

        void TearDown() override
        {
            auto& holder = Core::ProducerHolder::Instance();
            holder.Stop();
            holder.Shutdown();
            Ids() = ZoneProcessorIds{};
        }

        // 레인이 묶음을 링크에 넣을 때까지 기다린다(묶음이 하나는 있어야 한다).
        void FlushBroadcast()
        {
            const auto target = Ids().ZoneTarget(_zone->GetZoneId());
            Core::PushMsg<Core::EProducerType::Broadcast>(EZoneMsg::FanoutFlush, target.broadcast, target.broadcastOwner);
            const auto before = _timeline.size();
            for (int32_t i = 0; i < 500; ++i)
            {
                ASSERT_NO_FATAL_FAILURE(Drain());
                if (std::ranges::any_of(_timeline | std::views::drop(before),
                                        [](const Event& event) { return event.source == Event::ESource::Fanout; }))
                {
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
            }
            FAIL() << "BROADCAST 레인이 묶음을 내보내지 않았다";
        }

        // 물약 하나를 든 1 과 그 둘레의 2(HP 통지가 팬아웃으로도 나가게). 시야가 맞은 뒤 타임라인을 비운다.
        void EnterWithNeighbour(const Common::ItemId potion)
        {
            ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0, {Common::ItemInfo{potion, Common::ItemTemplateId{4}, 1}}));
            ASSERT_NO_FATAL_FAILURE(EnterWith(2, kNpcX + 2.0f, 0, {}));
            ASSERT_NO_FATAL_FAILURE(Tick());
            ASSERT_NO_FATAL_FAILURE(FlushBroadcast());
            _timeline.clear();
        }

        // TickProcessor::RequestZoneTransfer 가 하는 송신(링크로 바로)을 그대로 한다.
        void SendZoneTransfer(const int64_t playerId)
        {
            const auto player = Find(playerId);
            ASSERT_NE(player, nullptr);
            ASSERT_TRUE(player->TryBeginZoneCrossing());
            const auto packet = TickProcessor::ToZoneTransfer(_zone->GetZoneId(), *player, 99.0f, kNpcY);
            Common::SendPlayerStream(_worldSession, PacketId::Z2WPlayerStream, player->GetPlayerId(), player->GetClientSessionId(), packet);
            ASSERT_NO_FATAL_FAILURE(Drain());
        }

        [[nodiscard]] std::vector<Event> OwnHpLike(const int64_t playerId) const
        {
            return _timeline | std::views::filter([playerId](const Event& event) {
                       return event.clientSessionId == ClientOf(playerId)
                           && (event.packetId == PacketId::Z2CHpNotify || event.packetId == PacketId::Z2CAttackNotify);
                   })
                | std::ranges::to<std::vector>();
        }

        // 받는 쪽(클라이언트 OnHpNotify·공격 통지의 targetHp)이 마지막으로 쥐는 내 HP.
        [[nodiscard]] int32_t LastOwnHpSeen(const int64_t playerId) const
        {
            int32_t hp = -1;
            for (const auto& event : OwnHpLike(playerId))
            {
                if (event.packetId == PacketId::Z2CHpNotify)
                {
                    if (const auto notify = event.As<Common::Z2CHpNotify>(); notify.unitId == UnitId{playerId})
                    {
                        hp = notify.hp;
                    }
                }
                else if (const auto notify = event.As<Common::Z2CAttackNotify>(); notify.target == UnitId{playerId})
                {
                    hp = notify.targetHp;
                }
            }
            return hp;
        }
    };

    // 물약 HP 통지는 둘레 묶음이라 링크에는 결과 패킷 뒤에 나간다(MP 는 직접 보내 결과 앞). 그래서 "HP 는 결과 바로 앞"을 약속하지 않는다.
    // 관찰 훅 받침(ZoneFlowTest)은 팬아웃을 내놓은 시점에 적어 이 차이를 못 잡는다.
    TEST_F(ZoneFlowWireTest, PotionHpNotifyReachesTheLinkAfterTheResult)
    {
        const Common::ItemId potion{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWithNeighbour(potion));
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100, std::chrono::steady_clock::now());   // 150 -> 50

        EXPECT_EQ(Use(potion).errorCode, 0);
        ASSERT_NO_FATAL_FAILURE(FlushBroadcast());

        const auto ids = IdsFor(1);
        const auto hp = std::ranges::find(ids, PacketId::Z2CHpNotify);
        const auto result = std::ranges::find(ids, PacketId::Z2CItemUseResult);
        ASSERT_NE(hp, ids.end());
        ASSERT_NE(result, ids.end());
        EXPECT_LT(result, hp) << "묶음은 레인이 비울 때 나간다";
        EXPECT_EQ(LastOwnHpSeen(1), 100) << "받는 쪽은 결국 찬 HP 를 쥔다";
    }

    // 물약을 먹은 요청 처리와 같은 틱에 경계를 넘으면, 묶음에 남은 옛 존 HP 가 링크에 존 이동 요청보다 늦게 나간다.
    // World 는 그 묶음을 바로 넘기고 존 이동은 새 존을 돌아오므로 새 존 입장 HP 보다 늦게 닿을 수 있다: 보낸 존을 실어 받는 쪽이 버린다.
    // 받는 쪽 거르기: BotManagerTest.OwnHpNotifyFromThePreviousZoneIsIgnored
    TEST_F(ZoneFlowWireTest, PotionHpQueuedBeforeACrossingTrailsTheZoneTransferAndCarriesTheOldZone)
    {
        const Common::ItemId potion{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWithNeighbour(potion));
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100, std::chrono::steady_clock::now());   // 150 -> 50

        EXPECT_EQ(Use(potion).errorCode, 0);
        ASSERT_NO_FATAL_FAILURE(SendZoneTransfer(1));
        ASSERT_NO_FATAL_FAILURE(FlushBroadcast());

        const auto ids = IdsFor(1);
        const auto hp = std::ranges::find(ids, PacketId::Z2CHpNotify);
        const auto transfer = std::ranges::find(ids, PacketId::Z2WZoneTransfer);
        ASSERT_NE(hp, ids.end());
        ASSERT_NE(transfer, ids.end());
        EXPECT_LT(transfer, hp) << "묶음은 레인이 비울 때 나간다";
        const auto notify = EventsFor(1, PacketId::Z2CHpNotify).front().As<Common::Z2CHpNotify>();
        EXPECT_EQ(notify.zoneId, _zone->GetZoneId()) << "옛 존 번호를 보고 받는 쪽이 버린다";
    }

    // 본인 HP 를 묶음 없이 직접 보내면 안 되는 이유: 틱이 내놓은 피격 통지(묶음)가 아직 레인에 있을 때 물약을 먹으면,
    // 직접 보낸 HP 통지가 피격 통지를 앞질러 받는 쪽이 물약 전 피격 값을 마지막으로 쥔다.
    TEST_F(ZoneFlowWireTest, PotionAfterAHitInTheSameFlushLeavesTheHealedHpLast)
    {
        const Common::ItemId potion{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0, {Common::ItemInfo{potion, Common::ItemTemplateId{4}, 1}}));
        const UnitId monsterId{Core::Ruid::Create()};
        const auto monster = std::make_shared<Monster>(monsterId, _zone->GetZoneId(), Common::Position{kNpcX + 2.0f, kNpcY}, kMonsterSpec);
        _zone->Units().AddUnit(monster);
        ASSERT_NO_FATAL_FAILURE(Tick());
        ASSERT_NO_FATAL_FAILURE(FlushBroadcast());   // 편입·출현 통지
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(80, std::chrono::steady_clock::now());   // 150 -> 70
        _timeline.clear();

        auto bite = Find(1)->GetClassSpec().BasicAttack();
        bite.damage = 30;
        ASSERT_TRUE(_zone->Combat().Request(*monster, UnitId{1}, Common::kMonsterAttackSkill, bite, std::chrono::steady_clock::now()));
        ASSERT_NO_FATAL_FAILURE(Tick());   // 피격 통지는 레인에 남는다
        const auto hit = Find(1)->Get<CombatComponent>()->GetHp();
        ASSERT_LT(hit, 70) << "맞았다(전제)";

        EXPECT_EQ(Use(potion).errorCode, 0);
        ASSERT_NO_FATAL_FAILURE(FlushBroadcast());

        const auto healed = Find(1)->Get<CombatComponent>()->GetHp();
        ASSERT_EQ(healed, hit + 50);
        EXPECT_EQ(LastOwnHpSeen(1), healed) << "받는 쪽이 마지막으로 쥔 HP 가 서버 값과 같다(피격 값 " << hit << ")";
    }

    // 피격 통지도 둘레 묶음이라, 맞은 틱의 묶음이 레인에 남은 채 경계를 넘으면 링크에 존 이동 요청보다 늦게 나간다.
    // 받는 쪽 거르기: BotManagerTest.OwnAttackNotifyFromThePreviousZoneIsIgnored
    TEST_F(ZoneFlowWireTest, HitQueuedBeforeACrossingTrailsTheZoneTransferAndCarriesTheOldZone)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0, {}));
        const UnitId monsterId{Core::Ruid::Create()};
        const auto monster = std::make_shared<Monster>(monsterId, _zone->GetZoneId(), Common::Position{kNpcX + 2.0f, kNpcY}, kMonsterSpec);
        _zone->Units().AddUnit(monster);
        ASSERT_NO_FATAL_FAILURE(Tick());
        ASSERT_NO_FATAL_FAILURE(FlushBroadcast());   // 편입·출현 통지
        _timeline.clear();

        auto bite = Find(1)->GetClassSpec().BasicAttack();
        bite.damage = 30;
        ASSERT_TRUE(_zone->Combat().Request(*monster, UnitId{1}, Common::kMonsterAttackSkill, bite, std::chrono::steady_clock::now()));
        ASSERT_NO_FATAL_FAILURE(Tick());   // 피격 통지는 레인에 남는다
        ASSERT_NO_FATAL_FAILURE(SendZoneTransfer(1));
        ASSERT_NO_FATAL_FAILURE(FlushBroadcast());

        const auto ids = IdsFor(1);
        const auto attack = std::ranges::find(ids, PacketId::Z2CAttackNotify);
        const auto transfer = std::ranges::find(ids, PacketId::Z2WZoneTransfer);
        ASSERT_NE(attack, ids.end());
        ASSERT_NE(transfer, ids.end());
        EXPECT_LT(transfer, attack) << "묶음은 레인이 비울 때 나간다";
        const auto notify = EventsFor(1, PacketId::Z2CAttackNotify).front().As<Common::Z2CAttackNotify>();
        EXPECT_EQ(notify.target, UnitId{1});
        EXPECT_EQ(notify.zoneId, _zone->GetZoneId()) << "옛 존 번호를 보고 받는 쪽이 버린다";
    }

    // 같은 존으로 되돌아온 입장은 존 번호가 같아, 존 이동 전 묶음에 남은 물약 HP 를 받는 쪽이 거르지 못한다.
    TEST_F(ZoneFlowWireTest, ReturnedEntryAfterAPotionLeavesTheCurrentHpLast)
    {
        const Common::ItemId potion{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWithNeighbour(potion));
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100, std::chrono::steady_clock::now());   // 150 -> 50

        EXPECT_EQ(Use(potion).errorCode, 0);   // 100, HP 통지는 묶음에 남는다
        ASSERT_NO_FATAL_FAILURE(SendZoneTransfer(1));
        // 존 이동 중 피격: 피격 통지는 본인에게 가지 않는다(ReceiversOf).
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(30, std::chrono::steady_clock::now());   // 100 -> 70
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::W2ZEnterZone{
            .head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = kNpcX, .y = kNpcY}}));
        ASSERT_NO_FATAL_FAILURE(FlushBroadcast());

        const auto server = Find(1)->Get<CombatComponent>()->GetHp();
        ASSERT_EQ(server, 70);
        EXPECT_EQ(LastOwnHpSeen(1), server) << "되돌아온 입장 뒤 받는 쪽이 마지막으로 쥔 HP 가 서버 값과 같다";
    }

    // 입장 통지는 링크로 바로 나가고 입장 HP 는 둘레 묶음이라 BROADCAST 레인이 비울 때 나간다: 받는 쪽엔 다른 틱에 닿을 수 있다.
    // 받는 쪽: BotManagerTest.LowHpBotCrossingIntoAZoneDoesNotRestBeforeItsNewHpArrives
    TEST_F(ZoneFlowWireTest, EnteringHpLeavesAfterTheEnterNotifyOnlyWhenTheBroadcastLaneFlushes)
    {
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::W2ZEnterZone{
            .head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = kNpcX, .y = kNpcY},
            .characterClass = Common::ECharacterClass::Knight}));
        const auto beforeFlush = IdsFor(1);
        ASSERT_NE(std::ranges::find(beforeFlush, PacketId::Z2CEnterZoneNotify), beforeFlush.end());
        EXPECT_EQ(std::ranges::find(beforeFlush, PacketId::Z2CHpNotify), beforeFlush.end()) << "레인이 비우기 전엔 입장 HP 가 링크에 없다";

        ASSERT_NO_FATAL_FAILURE(FlushBroadcast());
        const auto ids = IdsFor(1);
        const auto enter = std::ranges::find(ids, PacketId::Z2CEnterZoneNotify);
        const auto hp = std::ranges::find(ids, PacketId::Z2CHpNotify);
        ASSERT_NE(hp, ids.end());
        EXPECT_LT(enter, hp);
        const auto notify = EventsFor(1, PacketId::Z2CHpNotify).front().As<Common::Z2CHpNotify>();
        EXPECT_EQ(notify.unitId, UnitId{1});
        EXPECT_EQ(notify.zoneId, _zone->GetZoneId()) << "봇은 이 존 번호로 새 존 HP 를 받아들인다(BotAgent Z2CHpNotify)";
    }

    TEST_F(ZoneFlowShopTest, BuyTakesGoldAddsPotionsAndTheResultComesAfterTheTaskResult)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX + 2.0f, 100, {}));

        EXPECT_EQ(Buy(1, 4, 3), 0);
        EXPECT_EQ(Gold(1), 40) << "HP 물약 20 x 3";
        EXPECT_EQ(Find(1)->Get<BagModel>().CountOf(Common::ItemTemplateId{4}), 3);

        const auto ids = IdsFor(1);
        const auto task = std::ranges::find(ids, PacketId::Z2CTaskResult);
        const auto result = std::ranges::find(ids, PacketId::Z2CNpcShopBuyResult);
        ASSERT_NE(task, ids.end());
        ASSERT_NE(result, ids.end());
        EXPECT_LT(task, result) << "결과를 받은 클라이언트가 바뀐 가방을 이미 갖고 있게";
        const auto taskResult = EventsFor(1, PacketId::Z2CTaskResult).front().As<Common::Z2CTaskResult>();
        EXPECT_EQ(taskResult.tasks.size(), 2u) << "묶음 추가 + 골드 감소가 한 작업 단위";

        const auto buy = OnlyResult<Common::Z2CNpcShopBuyResult>(1);
        EXPECT_EQ(buy.npcId, 1);
        EXPECT_EQ(buy.templateId, 4);
        EXPECT_EQ(buy.count, 3);
    }

    TEST_F(ZoneFlowShopTest, BuyIsRefusedForTheWrongNpcFarAwayUnsoldItemsBadCountsAndShortGold)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX + 2.0f, 30, {}));

        EXPECT_EQ(Buy(2, 4, 1), Code(EErrorCode::NpcNotFound)) << "마을 사람은 상점이 아니다";
        EXPECT_EQ(Buy(3, 4, 1), Code(EErrorCode::NpcNotFound)) << "다른 존의 상점";
        EXPECT_EQ(Buy(99, 4, 1), Code(EErrorCode::NpcNotFound)) << "없는 NPC";
        EXPECT_EQ(Buy(1, 1, 1), Code(EErrorCode::ShopItemNotSold)) << "이 NPC 가 팔지 않는 아이템";
        EXPECT_EQ(Buy(1, 4, 0), Code(EErrorCode::InvalidItemCount));
        EXPECT_EQ(Buy(1, 4, Common::kMaxShopBuyCount + 1), Code(EErrorCode::InvalidItemCount));
        EXPECT_EQ(Buy(1, 4, 2), Code(EErrorCode::NotEnoughCurrency)) << "40 > 30";
        EXPECT_EQ(Find(1)->Get<BagModel>().GetStackCount(), 0u) << "골드가 모자라면 먼저 넣은 묶음을 되돌린다";
        EXPECT_EQ(Gold(1), 30);

        ASSERT_NO_FATAL_FAILURE(EnterWith(2, kNpcX + Common::kNpcShopRange + 1.0f, 100, {}));
        _timeline.clear();
        ASSERT_NO_FATAL_FAILURE(FromWorld(2, Common::C2ZNpcShopBuy{.npcId = 1, .templateId = 4, .count = 1}));
        EXPECT_EQ(OnlyResult<Common::Z2CNpcShopBuyResult>(2).errorCode, Code(EErrorCode::NpcTooFar));
        EXPECT_EQ(Gold(2), 100);
    }

    TEST_F(ZoneFlowShopTest, BuyIntoAFullBagKeepsTheGold)
    {
        std::vector<Common::ItemInfo> full;
        for (int64_t index = 0; index < static_cast<int64_t>(Common::kMaxBagSlots); ++index)
        {
            full.push_back(Common::ItemInfo{Common::ItemId{9000 + index}, Common::ItemTemplateId{1}, ZoneLimits{}.maxItemStack});
        }
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 100, std::move(full)));

        EXPECT_EQ(Buy(1, 5, 1), Code(EErrorCode::BagFull));
        EXPECT_EQ(Gold(1), 100);
    }

    TEST_F(ZoneFlowShopTest, SellingPartOfAStackChangesTheCountAndSellingTheRestDeletesIt)
    {
        const Common::ItemId fur{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX + 40.0f, 0,
                                          {Common::ItemInfo{fur, Common::ItemTemplateId{2}, 5},
                                           Common::ItemInfo{Common::ItemId{9002}, Common::ItemTemplateId{6}, 1}}));

        const auto part = Sell(fur, 2);
        EXPECT_EQ(part.errorCode, 0) << "파는 곳은 NPC 거리를 보지 않는다";
        EXPECT_EQ(part.gold, 6) << "털가죽 3 x 2";
        EXPECT_EQ(Gold(1), 6);
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(fur)->count, 3);

        EXPECT_EQ(Sell(fur, 4).errorCode, Code(EErrorCode::InvalidItemCount)) << "가진 수보다 많이";
        EXPECT_EQ(Sell(fur, 0).errorCode, Code(EErrorCode::InvalidItemCount));

        const auto rest = Sell(fur, 3);
        EXPECT_EQ(rest.errorCode, 0);
        EXPECT_EQ(Gold(1), 15);
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(fur), nullptr);
        const auto taskResult = EventsFor(1, PacketId::Z2CTaskResult).front().As<Common::Z2CTaskResult>();
        EXPECT_TRUE(std::ranges::any_of(taskResult.tasks, [](const Common::TaskRecord& record) {
            return record.kind == static_cast<uint16_t>(Common::ETaskType::ItemDel);
        })) << "다 팔면 묶음 삭제(ItemDel)";

        const auto gone = Sell(fur, 1);
        EXPECT_EQ(gone.errorCode, Code(EErrorCode::ItemNotFound));
        EXPECT_EQ(gone.gold, 0);
        EXPECT_EQ(Sell(Common::ItemId{9002}, 1).errorCode, Code(EErrorCode::ItemNotSellable));
        EXPECT_EQ(Gold(1), 15);
    }

    TEST_F(ZoneFlowShopTest, PotionHealsTellsTheNeighboursAndTheLastOneDeletesTheStack)
    {
        const Common::ItemId hpPotion{9001};
        const Common::ItemId mpPotion{9002};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0,
                                          {Common::ItemInfo{hpPotion, Common::ItemTemplateId{4}, 1},
                                           Common::ItemInfo{mpPotion, Common::ItemTemplateId{5}, 2},
                                           Common::ItemInfo{Common::ItemId{9003}, Common::ItemTemplateId{1}, 1}},
                                          Common::ECharacterClass::Mage));
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(80, std::chrono::steady_clock::now());   // 90 -> 10

        const auto used = Use(hpPotion);
        EXPECT_EQ(used.errorCode, 0);
        EXPECT_EQ(used.templateId, 4);
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 60) << "50 찬다";
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(hpPotion), nullptr) << "마지막 하나면 묶음이 지워진다";
        const auto hp = EventsFor(1, PacketId::Z2CHpNotify);
        ASSERT_EQ(hp.size(), 1u) << "둘레(자기 포함)에 HP 통지";
        EXPECT_EQ(hp[0].As<Common::Z2CHpNotify>().hp, 60);
        EXPECT_EQ(hp[0].As<Common::Z2CHpNotify>().maxHp, 90);

        // 기술로 MP 를 쓴 뒤 MP 물약.
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZAttack{.target = UnitId{}, .skill = Common::SkillId{7}}));
        ASSERT_EQ(Find(1)->Get<CombatComponent>()->GetMpView().mp, 5);
        const auto mp = Use(mpPotion);
        EXPECT_EQ(mp.errorCode, 0);
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetMpView().mp, 30) << "30 을 넘게 차지 않는다";
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(mpPotion)->count, 1);
        const auto mpNotify = EventsFor(1, PacketId::Z2CMpNotify);
        ASSERT_EQ(mpNotify.size(), 1u);
        EXPECT_EQ(mpNotify[0].As<Common::Z2CMpNotify>().mp, 30);

        EXPECT_EQ(Use(Common::ItemId{9003}).errorCode, Code(EErrorCode::ItemNotUsable)) << "재료는 먹지 못한다";
        EXPECT_EQ(Use(Common::ItemId{12345}).errorCode, Code(EErrorCode::ItemNotFound));
    }

    TEST_F(ZoneFlowShopTest, DeadPlayerCannotDrinkAndTheDeletedStackComesBack)
    {
        const Common::ItemId potion{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0, {Common::ItemInfo{potion, Common::ItemTemplateId{4}, 1}}));
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100'000, std::chrono::steady_clock::now());

        const auto used = Use(potion);
        EXPECT_EQ(used.errorCode, Code(EErrorCode::ItemUserDead));
        EXPECT_EQ(used.templateId, 0);
        const auto* const back = Find(1)->Get<BagModel>().Find(potion);
        ASSERT_NE(back, nullptr) << "묶음 삭제(ItemDel)를 되돌려 같은 itemId 로 살아난다";
        EXPECT_EQ(back->count, 1);
        EXPECT_EQ(back->templateId, Common::ItemTemplateId{4});
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 0);
    }

    TEST_F(ZoneFlowShopTest, EnteringSendsMpAndASkillWithoutEnoughMpIsRefusedWithoutBurningTheCooldown)
    {
        Common::W2ZEnterZone enter{.head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = kNpcX, .y = kNpcY},
                                   .characterClass = Common::ECharacterClass::Knight};
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, enter));
        const auto ids = IdsFor(1);
        const auto snapshot = std::ranges::find(ids, PacketId::Z2CPlayerSnapshot);
        const auto mp = std::ranges::find(ids, PacketId::Z2CMpNotify);
        ASSERT_NE(mp, ids.end()) << "입장하면 내 MP 를 받는다";
        EXPECT_LT(snapshot, mp);
        EXPECT_EQ(EventsFor(1, PacketId::Z2CMpNotify).front().As<Common::Z2CMpNotify>().maxMp, 20);
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZAttack{.target = UnitId{}, .skill = Common::SkillId{7}}));
        const auto rejected = EventsFor(1, PacketId::Z2CAttackRejected);
        ASSERT_EQ(rejected.size(), 1u);
        EXPECT_EQ(rejected[0].As<Common::Z2CAttackRejected>().reason, Common::EAttackReject::NotEnoughMp);
        EXPECT_TRUE(Find(1)->Get<CombatComponent>()->IsSkillReady(Common::SkillId{7}, std::chrono::steady_clock::now()))
            << "MP 가 모자라 거절된 기술은 쿨다운을 쓰지 않는다";
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetMpView().mp, 20);
    }

    TEST_F(ZoneFlowShopTest, RegenFillsHpAndMpOnEachBeatAndTellsTheRightPeople)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0, {}, Common::ECharacterClass::Mage));
        ASSERT_NO_FATAL_FAILURE(EnterWith(2, kNpcX + 2.0f, 0, {}));
        using namespace std::chrono_literals;
        // 첫 틱은 편입과 시야, 둘째 틱에서 첫 박자가 지나간다(가득 차 있어 통지 없음).
        const auto warm = std::chrono::steady_clock::now();
        const std::chrono::milliseconds interval{ZoneLimits{}.regenIntervalMs};
        ASSERT_NO_FATAL_FAILURE(TickAt(warm));
        ASSERT_NO_FATAL_FAILURE(TickAt(warm + 1ms));
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZAttack{.target = UnitId{}, .skill = Common::SkillId{7}}));   // MP 30 -> 5
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(40, std::chrono::steady_clock::now());   // 90 -> 50
        _timeline.clear();

        const auto start = warm + 1ms;
        ASSERT_NO_FATAL_FAILURE(TickAt(start + interval - 1ms));
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 50) << "박자 전";
        ASSERT_NO_FATAL_FAILURE(TickAt(start + interval));
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 52) << "한 박자에 hp_regen 2 한 번";
        ASSERT_NO_FATAL_FAILURE(TickAt(start + interval * 2));
        const auto resource = Find(1)->Get<CombatComponent>()->GetResourceView();
        EXPECT_EQ(resource.hp.hp, 54);
        EXPECT_EQ(resource.mp.mp, 9);

        const auto seenByNeighbour = EventsFor(2, PacketId::Z2CHpNotify);
        ASSERT_EQ(seenByNeighbour.size(), 2u) << "둘레 사람도 HP 가 차는 것을 본다";
        EXPECT_EQ(seenByNeighbour.back().As<Common::Z2CHpNotify>().hp, 54);
        EXPECT_EQ(EventsFor(1, PacketId::Z2CMpNotify).size(), 2u);
        EXPECT_TRUE(EventsFor(2, PacketId::Z2CMpNotify).empty()) << "MP 는 본인만";
    }

    // 옛 존의 회복 통지가 새 존의 입장 MP 보다 늦게 닿으면 가득 찬 새 존 값을 덮는다: 존 이동 중에는 NotifyHp 처럼 보내지 않는다.
    TEST_F(ZoneFlowShopTest, RegenSendsNoMpWhileCrossingZones)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0, {}, Common::ECharacterClass::Mage));
        using namespace std::chrono_literals;
        const auto warm = std::chrono::steady_clock::now();
        const std::chrono::milliseconds interval{ZoneLimits{}.regenIntervalMs};
        ASSERT_NO_FATAL_FAILURE(TickAt(warm));
        ASSERT_NO_FATAL_FAILURE(TickAt(warm + 1ms));
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZAttack{.target = UnitId{}, .skill = Common::SkillId{7}}));   // MP 30 -> 5
        ASSERT_TRUE(Find(1)->TryBeginZoneCrossing());
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(TickAt(warm + 1ms + interval));
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetMpView().mp, 7) << "옛 존의 틱은 회복을 계속 돈다";
        EXPECT_TRUE(EventsFor(1, PacketId::Z2CMpNotify).empty()) << "존 이동 중에는 MP 를 보내지 않는다";
    }

    // 하나도 차지 않을 물약은 거절하고 물약을 돌려준다(가득 찬 HP 에 HP 물약, 가득 찬 MP 에 MP 물약).
    TEST_F(ZoneFlowShopTest, PotionThatWouldFillNothingIsRefusedAndKept)
    {
        const Common::ItemId hpPotion{9001};
        const Common::ItemId mpPotion{9002};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0,
                                          {Common::ItemInfo{hpPotion, Common::ItemTemplateId{4}, 1},
                                           Common::ItemInfo{mpPotion, Common::ItemTemplateId{5}, 2}},
                                          Common::ECharacterClass::Mage));

        const auto fullHp = Use(hpPotion);
        EXPECT_EQ(fullHp.errorCode, Code(EErrorCode::ItemNoEffect));
        EXPECT_EQ(fullHp.templateId, 0);
        ASSERT_NE(Find(1)->Get<BagModel>().Find(hpPotion), nullptr) << "마지막 하나도 지우지 않는다";
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(hpPotion)->count, 1);
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty()) << "World·DB 로 아무것도 가지 않는다";
        EXPECT_TRUE(EventsFor(1, PacketId::Z2CHpNotify).empty());

        EXPECT_EQ(Use(mpPotion).errorCode, Code(EErrorCode::ItemNoEffect));
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(mpPotion)->count, 2);

        // HP 가 조금이라도 비면 먹는다(MP 가 가득이어도 HP 물약은 HP 만 본다).
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(1, std::chrono::steady_clock::now());
        EXPECT_EQ(Use(hpPotion).errorCode, 0);
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 90);
    }

    // 성공으로 정한 뒤 보내기 전에 던지면 Z2CTaskResult·World 스트림이 안 나갔다: 결과 패킷도 성공이라 하지 않는다.
    TEST_F(ZoneFlowShopTest, ExceptionAfterTheCommitDecisionDoesNotReportSuccess)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 100, {}));
        int32_t errorCode = -1;
        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeSendFrames)
                {
                    throw std::bad_alloc();
                }
            });
            StdoutCapture capture;
            errorCode = Buy(1, 4, 1);
            (void)capture.Take();
        }
        EXPECT_TRUE(EventsFor(1, PacketId::Z2CTaskResult).empty()) << "태스크 결과는 못 나갔다";
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty());
        EXPECT_EQ(errorCode, Code(EErrorCode::TaskSendFailed)) << "클라이언트 가방은 바뀌지 않았으니 성공이라 하지 않는다";
    }

    // 판정 앞 바이트 단계 실패(TaskWriteFailed)는 사기·팔기·먹기 모두 되돌린다.
    TEST_F(ZoneFlowShopTest, TaskWriteFailureRollsBackBuy)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 100, {}));
        const FaultHookGuard hook([](const FaultPoint point) {
            if (point == FaultPoint::BeforeWorldStreamBytes)
            {
                throw std::bad_alloc();
            }
        });
        StdoutCapture capture;
        const auto errorCode = Buy(1, 4, 2);
        (void)capture.Take();
        EXPECT_EQ(errorCode, Code(EErrorCode::TaskWriteFailed));
        EXPECT_EQ(Gold(1), 100);
        EXPECT_EQ(Find(1)->Get<BagModel>().GetStackCount(), 0u);
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty());
    }

    TEST_F(ZoneFlowShopTest, TaskWriteFailureRollsBackSellingAndTheDeletedStackComesBackWithTheSameId)
    {
        const Common::ItemId fur{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 7, {Common::ItemInfo{fur, Common::ItemTemplateId{2}, 5}}));
        const FaultHookGuard hook([](const FaultPoint point) {
            if (point == FaultPoint::BeforeTaskResultBytes)
            {
                throw std::bad_alloc();
            }
        });
        StdoutCapture capture;
        const auto all = Sell(fur, 5);
        const auto part = Sell(fur, 2);
        (void)capture.Take();

        EXPECT_EQ(all.errorCode, Code(EErrorCode::TaskWriteFailed));
        EXPECT_EQ(all.gold, 0) << "되돌렸으면 받은 골드는 0";
        EXPECT_EQ(part.errorCode, Code(EErrorCode::TaskWriteFailed));
        EXPECT_EQ(part.gold, 0);
        const auto* const back = Find(1)->Get<BagModel>().Find(fur);
        ASSERT_NE(back, nullptr) << "다 판 묶음(ItemDel)이 같은 itemId 로 살아난다";
        EXPECT_EQ(back->count, 5);
        EXPECT_EQ(back->templateId, Common::ItemTemplateId{2});
        EXPECT_EQ(Gold(1), 7);
        EXPECT_TRUE(EventsFor(1, PacketId::Z2WUnitOfWorkStream).empty());
    }

    // HP 는 저장하지 않는 값이라 판정 앞 실패에도 되돌리지 않는다(문서의 의도). 물약은 돌아온다.
    // 실패여도 찬 HP 를 알린다: 가득 찼다면 회복 통지가 더 없어 화면이 물약 전 값에 남는다.
    TEST_F(ZoneFlowShopTest, TaskWriteFailureReturnsThePotionButKeepsTheHeal)
    {
        const Common::ItemId potion{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0, {Common::ItemInfo{potion, Common::ItemTemplateId{4}, 1}}));
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100, std::chrono::steady_clock::now());   // 150 -> 50
        const FaultHookGuard hook([](const FaultPoint point) {
            if (point == FaultPoint::BeforeWorldStreamBytes)
            {
                throw std::bad_alloc();
            }
        });
        StdoutCapture capture;
        const auto used = Use(potion);
        (void)capture.Take();

        EXPECT_EQ(used.errorCode, Code(EErrorCode::TaskWriteFailed));
        EXPECT_EQ(used.templateId, 0);
        ASSERT_NE(Find(1)->Get<BagModel>().Find(potion), nullptr);
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(potion)->count, 1);
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 100) << "찬 HP 는 그대로";
        const auto hp = EventsFor(1, PacketId::Z2CHpNotify);
        ASSERT_EQ(hp.size(), 1u) << "실패여도 찬 HP 는 알린다";
        EXPECT_EQ(hp[0].As<Common::Z2CHpNotify>().hp, 100);
    }

    // 결과 앞의 HP 통지(할당이 있다)가 던져도 그 요청의 결과 패킷은 나간다: 보조 통지 실패가 결과 누락이 되지 않게.
    TEST_F(ZoneFlowShopTest, ThrowingHealNotifyStillSendsTheResult)
    {
        const Common::ItemId potion{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0, {Common::ItemInfo{potion, Common::ItemTemplateId{4}, 1}}));
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100, std::chrono::steady_clock::now());   // 150 -> 50
        int32_t throws = 0;
        _zone->SetFanoutObserverForTest([&throws](const std::vector<Core::SessionId>&, const PacketId packetId, const std::vector<byte>&) {
            if (packetId == PacketId::Z2CHpNotify)
            {
                ++throws;
                throw std::bad_alloc();
            }
        });

        StdoutCapture capture;
        const auto used = Use(potion);
        (void)capture.Take();

        ASSERT_EQ(throws, 1) << "HP 통지가 실제로 던졌다(전제)";
        EXPECT_EQ(used.errorCode, 0) << "결과 패킷이 나갔다";
        EXPECT_EQ(used.templateId, 4);
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 100);
    }

    // 판정 뒤 보내기 실패(TaskSendFailed)도 찬 HP 를 알린다. 링크에 나가는 순서는 ZoneFlowWireTest 가 본다(이 받침은 팬아웃을 내놓은 시점에 적는다).
    TEST_F(ZoneFlowShopTest, SendFailureAfterDrinkingStillTellsTheHeal)
    {
        const Common::ItemId potion{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0, {Common::ItemInfo{potion, Common::ItemTemplateId{4}, 1}}));
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100, std::chrono::steady_clock::now());   // 150 -> 50
        const FaultHookGuard hook([](const FaultPoint point) {
            if (point == FaultPoint::BeforeSendFrames)
            {
                throw std::bad_alloc();
            }
        });
        StdoutCapture capture;
        const auto used = Use(potion);
        (void)capture.Take();

        EXPECT_EQ(used.errorCode, Code(EErrorCode::TaskSendFailed));
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 100);
        const auto hp = EventsFor(1, PacketId::Z2CHpNotify);
        ASSERT_EQ(hp.size(), 1u);
        EXPECT_EQ(hp[0].As<Common::Z2CHpNotify>().hp, 100);
    }

    // 기술(BASIC)과 회복(TICK)의 MP 통지는 따로 나가 늦게 닿을 수 있다. MP 가 가득 차면 회복 통지가 더 없어 늦은 옛 값을
    // "다음 통지"가 맞춰 주지 않는다: 그래서 통지마다 순번을 싣고 받는 쪽이 옛 순번을 버린다.
    TEST_F(ZoneFlowShopTest, MpNotifiesCarryAnOrderAndNothingFollowsOnceMpIsFull)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0, {}, Common::ECharacterClass::Mage));
        using namespace std::chrono_literals;
        const auto warm = std::chrono::steady_clock::now();
        const std::chrono::milliseconds interval{ZoneLimits{}.regenIntervalMs};
        ASSERT_NO_FATAL_FAILURE(TickAt(warm));
        ASSERT_NO_FATAL_FAILURE(TickAt(warm + 1ms));
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZAttack{.target = UnitId{}, .skill = Common::SkillId{7}}));   // MP 30 -> 5
        // mp_regen 2: 5 -> 7 -> ... -> 29 -> 30 은 13 박자. 두 박자 더 돌린다.
        for (int beat = 1; beat <= 15; ++beat)
        {
            ASSERT_NO_FATAL_FAILURE(TickAt(warm + 1ms + interval * beat));
        }

        const auto notifies = EventsFor(1, PacketId::Z2CMpNotify);
        ASSERT_EQ(notifies.size(), 14u) << "기술 뒤 하나, 회복 박자마다 하나(13). 가득 찬 뒤로는 없다";
        const auto skill = notifies.front().As<Common::Z2CMpNotify>();
        const auto full = notifies.back().As<Common::Z2CMpNotify>();
        EXPECT_EQ(skill.mp, 5);
        EXPECT_EQ(full.mp, 30);
        EXPECT_LT(skill.seq, full.seq) << "기술 통지가 가득 찬 회복 통지보다 늦게 닿아도 받는 쪽이 옛 값으로 알아본다";
        EXPECT_EQ(full.zoneId, _zone->GetZoneId()) << "옛 존 통지를 받는 쪽이 존 번호로 버리게";
    }

    // 존 이동 표시가 서 있는 동안 본인 HP·MP 통지는 막힌다. World 가 되돌려 보내면 표시를 푼 뒤 지금 값으로 한 번 맞춘다:
    // 그 사이 가득 찼으면 회복 통지가 더 없어 화면이 이동 전 값에 남는다.
    TEST_F(ZoneFlowShopTest, ReturnedEntryResendsTheHpAndMpBlockedWhileCrossing)
    {
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 0, {}, Common::ECharacterClass::Mage));
        using namespace std::chrono_literals;
        const auto warm = std::chrono::steady_clock::now();
        const std::chrono::milliseconds interval{ZoneLimits{}.regenIntervalMs};
        ASSERT_NO_FATAL_FAILURE(TickAt(warm));
        ASSERT_NO_FATAL_FAILURE(TickAt(warm + 1ms));
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZAttack{.target = UnitId{}, .skill = Common::SkillId{7}}));   // MP 30 -> 5
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(40, std::chrono::steady_clock::now());   // 90 -> 50
        ASSERT_TRUE(Find(1)->TryBeginZoneCrossing());
        _timeline.clear();
        for (int beat = 1; beat <= 15; ++beat)
        {
            ASSERT_NO_FATAL_FAILURE(TickAt(warm + 1ms + interval * beat));   // MP 5 -> 30(가득), HP 50 -> 80
        }
        ASSERT_TRUE(EventsFor(1, PacketId::Z2CMpNotify).empty()) << "존 이동 중에는 막혔다";
        ASSERT_TRUE(EventsFor(1, PacketId::Z2CHpNotify).empty()) << "존 이동 중에는 막혔다";
        _timeline.clear();

        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::W2ZEnterZone{
            .head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = kNpcX, .y = kNpcY},
            .characterClass = Common::ECharacterClass::Mage}));   // World 가 갈 곳을 못 찾아 되돌려 보냈다

        ASSERT_FALSE(Find(1)->IsCrossingZone());
        const auto mp = EventsFor(1, PacketId::Z2CMpNotify);
        ASSERT_EQ(mp.size(), 1u) << "되돌아온 입장도 지금 MP 를 받는다";
        EXPECT_EQ(mp[0].As<Common::Z2CMpNotify>().mp, 30);
        const auto hp = EventsFor(1, PacketId::Z2CHpNotify);
        ASSERT_EQ(hp.size(), 1u) << "되돌아온 입장도 지금 HP 를 받는다";
        EXPECT_EQ(hp[0].As<Common::Z2CHpNotify>().unitId, UnitId{1});
        EXPECT_EQ(hp[0].As<Common::Z2CHpNotify>().hp, 80);
    }

    // 새 존은 Player 를 새로 만들어 HP 가 다시 찬다: 클라이언트가 옛 존의 깎인 HP 를 들고 있지 않게 입장 때 내 HP 도 보낸다.
    TEST_F(ZoneFlowShopTest, EnteringSendsMyHpAfterTheSnapshot)
    {
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::W2ZEnterZone{
            .head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = kNpcX, .y = kNpcY},
            .characterClass = Common::ECharacterClass::Knight}));
        const auto ids = IdsFor(1);
        const auto snapshot = std::ranges::find(ids, PacketId::Z2CPlayerSnapshot);
        const auto hp = std::ranges::find(ids, PacketId::Z2CHpNotify);
        ASSERT_NE(hp, ids.end()) << "입장하면 내 HP 를 받는다";
        EXPECT_LT(snapshot, hp);
        const auto notify = EventsFor(1, PacketId::Z2CHpNotify).front().As<Common::Z2CHpNotify>();
        EXPECT_EQ(notify.unitId, UnitId{1});
        EXPECT_EQ(notify.hp, 150);
        EXPECT_EQ(notify.maxHp, 150);
    }

    TEST_F(ZoneFlowShopTest, BuySellAndDrinkAreRefusedWhileCrossingZones)
    {
        const Common::ItemId potion{9001};
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 100, {Common::ItemInfo{potion, Common::ItemTemplateId{4}, 2}}));
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100, std::chrono::steady_clock::now());
        ASSERT_TRUE(Find(1)->TryBeginZoneCrossing());

        EXPECT_EQ(Buy(1, 4, 1), Code(EErrorCode::ZoneTransferInProgress));
        EXPECT_EQ(Sell(potion, 1).errorCode, Code(EErrorCode::ZoneTransferInProgress));
        EXPECT_EQ(Use(potion).errorCode, Code(EErrorCode::ZoneTransferInProgress));
        EXPECT_EQ(Gold(1), 100);
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(potion)->count, 2);
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 50);
    }
}
