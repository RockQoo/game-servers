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
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Pipeline/Message.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"

#include "Server/Tests/SessionTap.h"
#include "TestClasses.h"
#include "TestPlayer.h"
#include "TestUnitOfWork.h"

// World 가 보낸 사람 단위 패킷을 BASIC 처리기(ZoneProcessor)에 넣고, World 링크로 나간 것(SessionTap)과 팬아웃(관찰 훅)을
// 한 타임라인에 받은 순서대로 적는다.
// 함정: 훅이 걸리면 팬아웃은 Broadcast 레인을 건너뛰어 "내놓은 시점"에 적힌다(제품은 그 레인을 거쳐 더 늦게 나간다).
// 그래서 순서 단언은 "링크로 먼저 나간 것 -> 뒤에 내놓은 팬아웃" 꼴만 본다.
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
            if (!_isTaken)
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
            _isTaken = true;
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

        bool _isTaken = false;
    };

    // ZoneUnitOfWork 의 테스트 주입점은 프로세스 전역이라 테스트가 끝나면 반드시 되돌린다(레인 없이 이 스레드에서만 쓴다).
    struct FaultHookGuard
    {
        explicit FaultHookGuard(void (*const hook)(FaultPoint)) noexcept
        {
            ZoneUnitOfWork::s_faultHookForTest.store(hook);
        }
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
        // 받는 접속(팬아웃은 받는 사람 하나마다 한 줄)
        uint64_t clientSessionId{};
        // 안쪽 패킷 id
        PacketId packetId{};
        std::vector<byte> payloadBytes;

        template <typename TPacket>
        [[nodiscard]] TPacket As() const
        {
            TPacket packet{};
            EXPECT_TRUE(Common::FromBytes(packet, payloadBytes));
            return packet;
        }
    };

    class ZoneFlowTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            if (!Core::Ruid::IsInitialized())
            {
                Core::Ruid::Init(150);
            }
            // 실행 파일에서는 ZoneApp 이 기동 때 한 번 채우는 전역 표다.
            static const bool s_hasRegisteredHandlers = [] { PlayerStreamHandler::Init(); return true; }();
            (void)s_hasRegisteredHandlers;
        }

        explicit ZoneFlowTest(const ZoneDef def = ZoneDef{Common::ZoneId{2}, 100.0f, 200.0f, 0.0f, 100.0f})
            : _zone(std::make_shared<Zone>(def, _worldLink))
            , _processor(_zone)
        {
            // 입장 처리가 입장 패킷의 직업으로 classes.csv 줄을 고른다(ZoneProcessor::HandleEnterZone). 존 배치·몬스터는 쓰지 않는다.
            GameData::LoadFromText(
                "id,column,row,size\n1,0,0,200\n",
                "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n1,40,20,8,25,4,1200,4,3,\n",
                "zone,monster,count\n", TestSupport::kTestClassesCsv, TestSupport::kTestSkillsCsv);
            _worldLink.Set(_worldSession);
            _processor.RegistHandler();
            _zone->SetGhostEnabled(true);
            _zone->SetFanoutObserverForTest([this](const std::vector<Core::SessionId>& targets, const PacketId packetId,
                                                   const std::vector<byte>& payloadBytes)
            {
                // 훅은 제품 코드 안에서 불려 실패를 위로 못 넘긴다: 훅을 부르는 문장(OnMessage·Zone::Tick)을 감싼 ASSERT_NO_FATAL_FAILURE 가
                // 잡는다. 한 문장 안에서 여러 번 불리므로 이미 실패했으면 타임라인을 더 쌓지 않는다.
                if (HasFatalFailure())
                {
                    return;
                }
                // 그 앞에 링크로 나간 것을 먼저 적는다
                Drain();
                if (HasFatalFailure())
                {
                    return;
                }
                for (const auto target : targets)
                {
                    _timelineEvents.push_back(Event{Event::ESource::Fanout, target, packetId, payloadBytes});
                }
            });
        }

        ~ZoneFlowTest() override { GameData::Unload(); }

        ZoneFlowTest(const ZoneFlowTest&) = delete;
        ZoneFlowTest& operator=(const ZoneFlowTest&) = delete;
        ZoneFlowTest(ZoneFlowTest&&) = delete;
        ZoneFlowTest& operator=(ZoneFlowTest&&) = delete;

        // LB 를 거치지 않고 LB 가 봉투(W2ZPlayerStream)를 깐 모양 그대로 BASIC 처리기에 넣는다.
        void FromWorld(const int64_t playerId, const PacketId packetId, const std::vector<byte>& payloadBytes)
        {
            ASSERT_NO_FATAL_FAILURE(FromWorldAs(playerId, ClientOf(playerId), packetId, payloadBytes));
        }

        // 봉투의 접속 id 를 직접 고른다(같은 계정의 다른 접속을 흉내 낼 때).
        void FromWorldAs(const int64_t playerId, const uint64_t clientSessionId, const PacketId packetId,
                         const std::vector<byte>& payloadBytes,
                         const std::chrono::steady_clock::time_point receivedAt = std::chrono::steady_clock::now())
        {
            Core::Message message{};
            message.msgType = static_cast<uint32_t>(EZoneMsg::FromWorldStream);
            message.msgOwnerId = Core::OwnerId{playerId};
            message.body = std::make_shared<FromWorldStreamBody>(FromWorldStreamBody{
                .packetId = packetId,
                .clientSessionId = clientSessionId,
                .playerId = Common::PlayerId{playerId},
                .payloadBytes = payloadBytes,
                .receivedAt = receivedAt,
            });
            // 입장 처리 중에도 팬아웃 훅이 Drain 을 부르므로(되돌아온 입장의 전체 시야) 처리 자체도 감싼다.
            ASSERT_NO_FATAL_FAILURE(_processor.OnMessage(message));
            ASSERT_NO_FATAL_FAILURE(Drain());
        }

        // LB 가 받은 시각을 직접 고른다(레인이 밀려 늦게 처리된 패킷을 흉내 낼 때).
        template <typename TPacket>
        void FromWorldReceivedAt(const int64_t playerId, const TPacket& packet,
                                 const std::chrono::steady_clock::time_point receivedAt)
        {
            ASSERT_NO_FATAL_FAILURE(
                FromWorldAs(playerId, ClientOf(playerId), TPacket::kPacketId, Common::ToBytes(packet), receivedAt));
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

        [[nodiscard]] Player::SPtr Find(const int64_t playerId) const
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
                    const auto view = Common::UnwrapRelay(frame.payloadBytes);
                    ASSERT_TRUE(view);
                    _timelineEvents.push_back(Event{Event::ESource::ClientRelay, view->envelope.clientSessionId,
                                              static_cast<PacketId>(view->envelope.innerPacketId),
                                              std::vector<byte>(view->innerPayloadBytes.begin(),
                                                                view->innerPayloadBytes.end())});
                }
                else if (frame.packetId == PacketId::Z2WPlayerStream)
                {
                    Common::Z2WPlayerStream stream{};
                    ASSERT_TRUE(Common::FromBytes(stream, frame.payloadBytes));
                    _timelineEvents.push_back(
                        Event{Event::ESource::WorldStream, stream.envelope.clientSessionId,
                              static_cast<PacketId>(stream.envelope.innerPacketId),
                              std::vector<byte>(stream.innerPayloadBytes.begin(), stream.innerPayloadBytes.end())});
                }
                else if (frame.packetId == PacketId::Z2WClientBundle)
                {
                    // 관찰 훅을 끄고 진짜 BROADCAST 레인을 띄운 받침만 이 프레임을 본다: 링크에 실제로 나간 자리에 적힌다.
                    ASSERT_GE(frame.payloadBytes.size(), Common::kClientBundleLinkBytes);
                    const auto records =
                        std::span<const byte>(frame.payloadBytes).subspan(Common::kClientBundleLinkBytes);
                    ASSERT_TRUE(Common::ForEachClientBundleRecord(
                        records, [this](const Common::ClientBundleRecord& record) {
                            _timelineEvents.push_back(Event{Event::ESource::Fanout, record.clientSessionId,
                                                      static_cast<PacketId>(record.innerPacketId),
                                                      std::vector<byte>(record.innerPayloadBytes.begin(),
                                                                        record.innerPayloadBytes.end())});
                        }));
                }
            }
        }

        // 그 사람 것으로 World 에 간 것도 센다.
        [[nodiscard]] std::vector<PacketId> IdsFor(const int64_t playerId) const
        {
            return _timelineEvents
                | std::views::filter(
                    [playerId](const auto& event) { return event.clientSessionId == ClientOf(playerId); })
                | std::views::transform([](const auto& event) { return event.packetId; })
                | std::ranges::to<std::vector>();
        }

        [[nodiscard]] std::vector<Event> EventsFor(const int64_t playerId, const PacketId packetId) const
        {
            return _timelineEvents | std::views::filter([playerId, packetId](const auto& event) {
                       return event.clientSessionId == ClientOf(playerId) && event.packetId == packetId;
                   })
                | std::ranges::to<std::vector>();
        }

        [[nodiscard]] bool HasSeenAppear(const int64_t viewer, const int64_t unit) const
        {
            return std::ranges::any_of(EventsFor(viewer, PacketId::Z2CUnitAppear), [unit](const auto& event) {
                return std::ranges::any_of(event.template As<Common::Z2CUnitAppear>().units,
                                           [unit](const auto& info) { return info.unitId == UnitId{unit}; });
            });
        }

        [[nodiscard]] bool HasSeenDisappear(const int64_t viewer, const int64_t unit) const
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
        [[nodiscard]] static uint64_t ClientOf(const int64_t playerId)
        {
            return static_cast<uint64_t>(playerId) + 1000;
        }

        // 세션·워커가 링크·존보다 오래 살아야 해서 맨 위에 둔다.
        TestSupport::SessionTap _tap;
        Core::Session::SPtr _worldSession = _tap.Make();
        Core::SessionHolder _worldLink;
        Zone::SPtr _zone;
        ZoneProcessor _processor;
        std::vector<Event> _timelineEvents;
    };

    // ── 1. 마지막 줍기 직후 퇴장(존 쪽) ──────────────────────────────────────────

    TEST_F(ZoneFlowTest, LastPickupGoesToWorldBeforeTheLeaveDone)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 120.0f, 50.0f));
        const UnitId loot{Core::Ruid::Create()};
        (void)_zone->Units().AddUnit(std::make_shared<Loot>(loot, _zone->GetZoneId(), Common::Position{121.0f, 50.0f},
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
        EXPECT_EQ(EventsFor(1, PacketId::Z2WLeaveZoneDone).front().As<Common::Z2WLeaveZoneDone>().zoneId,
                  _zone->GetZoneId());

        // 퇴장 뒤에 늦게 온 같은 사람의 요청은 아무것도 만들지 않는다.
        const auto before = _timelineEvents.size();
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, PacketId::C2ZPickup, Common::ToBytes(Common::C2ZPickup{.loot = loot})));
        EXPECT_EQ(_timelineEvents.size(), before);
    }

    // 우편 제목 70000 바이트 = uint16 길이 상한을 넘겨 태스크 바이트 만들기를 일부러 실패시킨다.
    TEST_F(ZoneFlowTest, TaskWriteFailureRollsBackTheWholeUnitOfWork)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
            ASSERT_EQ(player->Get<MailModel>().WLock()->AddMail(
                          Common::MailInfo{Common::MailId{}, std::string(70000, 'T'), "b", 1, 2},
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
        _timelineEvents.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeMakeTaskRecords)
                {
                    throw std::bad_alloc();
                }
            });
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // 막는 버그: 보내는 함수 안에서 직렬화하다 던져 바깥 catch 로 빠졌다(골드 차감이 존 메모리에만 남음).
    // 아직 아무것도 안 보냈으므로 되돌려도 World 와 어긋나지 않는다.
    TEST_F(ZoneFlowTest, WorldStreamBytesExceptionRollsBackBeforeAnythingIsSent)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeWorldStreamBytes)
                {
                    throw std::bad_alloc();
                }
            });
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // World 스트림을 먼저 보내도록 순서를 바꾸면 깨진다(World 만 받고 클라이언트는 오류).
    TEST_F(ZoneFlowTest, TaskResultBytesExceptionRollsBackBeforeAnythingIsSent)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeTaskResultBytes)
                {
                    throw std::bad_alloc();
                }
            });
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // 막는 버그: 상한 검사가 성공 판정 뒤라 World 스트림만 조용히 버려지고 클라이언트에는 성공이 갔다(World 와 갈림).
    // World 스트림 본문이 클라이언트 결과 본문보다 2바이트 커서, 상한을 World 스트림 본문 - 1 로 두면 World 스트림만 넘는다.
    TEST_F(ZoneFlowTest, WorldStreamOverTheSendLimitRollsBackInsteadOfSendingOnlyTheClientResult)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 350));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);

        // 같은 크기의 작업 단위를 한 번 성공시켜 두 본문 크기를 잰다.
        _timelineEvents.clear();
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
        }
        const auto frames = _tap.Take(_worldSession);
        ASSERT_EQ(frames.size(), 2u);
        ASSERT_EQ(frames[0].packetId, PacketId::Z2WPlayerStream);
        ASSERT_EQ(frames[1].packetId, PacketId::Z2WRelay);
        const auto worldStreamBody = frames[0].payloadBytes.size();
        ASSERT_EQ(worldStreamBody, frames[1].payloadBytes.size() + 2) << "World 스트림 본문이 2바이트 크다";
        ASSERT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), 250);

        _worldSession = _tap.Make(static_cast<uint32_t>(worldStreamBody - 1));
        _worldLink.Set(_worldSession);
        _timelineEvents.clear();
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
        }
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyRolledBackWithTaskWriteFailed(*player));
    }

    // 막는 버그: 콜백을 보내기 앞에서 보호 없이 불러, 던지면 SendFrames 를 건너뛰었다(커밋이 존 메모리에만 남음).
    TEST_F(ZoneFlowTest, ThrowingOnCommittedStillSendsTheCommit)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        std::string log;
        StdoutCapture capture;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            EXPECT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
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
        _timelineEvents.clear();

        std::vector<int32_t> calls;
        StdoutCapture capture;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            EXPECT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
            unitOfWork.OnCommitted([&calls] { calls.push_back(1); });
            unitOfWork.OnCommitted([] { throw std::bad_alloc(); });
            unitOfWork.OnCommitted([&calls] { calls.push_back(3); });
        }
        (void)capture.Take();
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(calls, (std::vector<int32_t>{1, 3}));
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyCommittedAndSent(*player));
    }

    // 막는 버그: 콜백이 한 칸이라 두 번째가 첫 번째를 지웠다(같은 틱 작업 단위의 우편 미루기 풀기가 소리 없이 빠짐).
    TEST_F(ZoneFlowTest, EveryOnCommittedRunsInRegistrationOrder)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        std::vector<int32_t> calls;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
            unitOfWork.OnCommitted([&calls] { calls.push_back(1); });
            unitOfWork.OnCommitted([&calls] { calls.push_back(2); });
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(calls, (std::vector<int32_t>{1, 2}));
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyCommittedAndSent(*player));
    }

    TEST_F(ZoneFlowTest, RolledBackUnitOfWorkRunsNoOnCommitted)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);

        int32_t calls = 0;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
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
        _timelineEvents.clear();

        std::vector<int32_t> calls;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            ASSERT_EQ(player->Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, 100, unitOfWork),
                      EErrorCode::Success);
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

        EXPECT_EQ(calls, (std::vector<int32_t>{1, 2, 3, 4}));
        ASSERT_NO_FATAL_FAILURE(ExpectGoldBuyCommittedAndSent(*player));
    }

    // 보낼 것이 없어 일찍 끝나는 길(IsEmpty)이 콜백보다 앞에 오면 깨진다.
    TEST_F(ZoneFlowTest, OnCommittedRunsForASuccessfulUnitOfWorkWithoutTasks)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, 250));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        _timelineEvents.clear();

        int32_t calls = 0;
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZMailBuy{}, player.get());
            unitOfWork.OnCommitted([&calls] { ++calls; });
        }
        ASSERT_NO_FATAL_FAILURE(Drain());

        EXPECT_EQ(calls, 1);
        EXPECT_TRUE(_timelineEvents.empty()) << "바꾼 것이 없어 보낼 것도 없다";
    }

    // ── 2. 처치 즉시 지급(Docs/farming.html)──────────────────────────────────────
    // 파이프라인 없이 TickProcessor 가 하는 일(TakeKillLoots → EZoneMsg::KillLoot)을 받침이 대신해 BASIC 처리기에 넣는다.

    class ZoneFlowKillLootTest : public ZoneFlowTest
    {
    protected:
        // 지금 이 존의 그 사람(없으면 빈 객체)이 죽인 것으로 넣는다.
        void KillLoot(const int64_t playerId, std::vector<UnitId> loots)
        {
            ASSERT_NO_FATAL_FAILURE(GrantKillLoot(::KillLoot{
                .killer = Common::PlayerId{playerId}, .killerObject = Find(playerId), .loots = std::move(loots)}));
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

        [[nodiscard]] UnitId AddLoot(const float x, const float y, const Common::ItemTemplateId itemType,
                                     const int32_t amount)
        {
            const UnitId loot{Core::Ruid::Create()};
            (void)_zone->Units().AddUnit(
                std::make_shared<Loot>(loot, _zone->GetZoneId(), Common::Position{x, y}, itemType, amount));
            return loot;
        }
    };

    TEST_F(ZoneFlowKillLootTest, KillersLootGoesStraightToTheWalletInOneUnitOfWork)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        static constexpr MonsterSpec kGoldOnly{.dropGold = 6, .dropItem = Common::kNoItem};
        const UnitId monsterId{Core::Ruid::Create()};
        const auto monster = std::make_shared<Monster>(monsterId, _zone->GetZoneId(), Common::Position{152.0f, 50.0f},
                                                       kGoldOnly);
        (void)_zone->Units().AddUnit(monster);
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
        _timelineEvents.clear();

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
        Common::W2ZEnterZone enter{
            .head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = 150.0f, .y = 50.0f},
            .characterClass = Common::ECharacterClass::Knight};
        for (size_t index = 0; index < Common::kMaxBagSlots; ++index)
        {
            enter.items.push_back(Common::ItemInfo{Common::ItemId{static_cast<int64_t>(7000 + index)},
                                                   Common::ItemTemplateId{1}, ZoneLimits{}.maxItemStack});
        }
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, enter));
        // 일부러 멀리 둔다: 즉시 지급은 거리를 보지 않는다.
        const auto gold = AddLoot(190.0f, 90.0f, Common::kNoItem, 5);
        const auto claw = AddLoot(190.8f, 90.0f, Common::ItemTemplateId{3}, 1);
        _timelineEvents.clear();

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
        _timelineEvents.clear();

        ASSERT_NO_FATAL_FAILURE(KillLoot(1, {first}));
        ASSERT_NO_FATAL_FAILURE(KillLoot(2, {second}));

        EXPECT_TRUE(_timelineEvents.empty()) << "UoW 도 결과도 없다";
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
        _timelineEvents.clear();

        const auto player = Find(1);
        ASSERT_NE(player, nullptr);
        EXPECT_THROW(PlayerLoot::GrantKillLoot(*player, *_zone, std::vector<UnitId>{first, second}), std::bad_alloc);
        _zone->SetKillLootGrantObserverForTest({});
        ASSERT_NO_FATAL_FAILURE(Drain());

        const bool isFirstOnFloor = static_cast<bool>(_zone->Units().FindUnit(first));
        const auto gold = player->Get<CurrencyModel>().Get(ECurrencyType::Gold);
        EXPECT_EQ(gold + (isFirstOnFloor ? 5 : 0) + (_zone->Units().FindUnit(second) ? 7 : 0), 12)
            << "골드는 지갑이나 바닥 어딘가에 다 있다";
        EXPECT_FALSE(isFirstOnFloor) << "앞 룻은 넣었다";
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

    TEST_F(ZoneFlowKillLootTest, LootPickedUpByAnotherPlayerFirstIsNotGrantedAgain)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 160.0f, 50.0f));
        const auto gold = AddLoot(160.5f, 50.0f, Common::kNoItem, 5);
        const auto claw = AddLoot(170.0f, 50.0f, Common::ItemTemplateId{3}, 1);
        ASSERT_NO_FATAL_FAILURE(FromWorld(2, PacketId::C2ZPickup, Common::ToBytes(Common::C2ZPickup{.loot = gold})));
        ASSERT_EQ(Find(2)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5) << "2 가 먼저 주웠다";
        _timelineEvents.clear();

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
            // 보는 사람
            ASSERT_NO_FATAL_FAILURE(Enter(1, 110.0f, 50.0f));
            // 떠나는 사람
            ASSERT_NO_FATAL_FAILURE(Enter(5, 101.0f, 50.0f));
            ASSERT_NO_FATAL_FAILURE(Tick());
            ASSERT_TRUE(HasSeenAppear(1, 5));
            const auto leaver = Find(5);
            ASSERT_NE(leaver, nullptr) << "떠날 사람이 입장했다";
            leaver->Get<MoveComponent>().WLock()->RequestMove(96.0f, 50.0f);
            ASSERT_NO_FATAL_FAILURE(Tick());
            ASSERT_EQ(_zone->TakeCrossings().size(), 1u) << "틱이 존 이동을 신고했다";
            _timelineEvents.clear();
        }
    };

    TEST_F(ZoneFlowLeaveReasonTest, HandoffReasonKeepsTheLeaverAsAGhostForWatchers)
    {
        ASSERT_NO_FATAL_FAILURE(CrossTheBoundary());
        ASSERT_NO_FATAL_FAILURE(Leave(5, Common::ELeaveReason::Handoff));
        ASSERT_NO_FATAL_FAILURE(Tick());

        EXPECT_FALSE(HasSeenDisappear(1, 5)) << "존 이동으로 떠난 사람은 사라지지 않는다";
        EXPECT_TRUE(_zone->IsGhost(UnitId{5})) << "고스트로 바꿔 끼운다";
        EXPECT_EQ(IdsFor(5), (std::vector{PacketId::Z2WLeaveZoneDone}));
    }

    TEST_F(ZoneFlowLeaveReasonTest, DisconnectReasonMakesTheLeaverDisappear)
    {
        ASSERT_NO_FATAL_FAILURE(CrossTheBoundary());
        ASSERT_NO_FATAL_FAILURE(Leave(5, Common::ELeaveReason::Disconnect));
        ASSERT_NO_FATAL_FAILURE(Tick());

        EXPECT_TRUE(HasSeenDisappear(1, 5)) << "접속 종료면 경계 너머 좌표여도 사라진다";
        EXPECT_FALSE(_zone->IsGhost(UnitId{5}));
    }

    // ── 6. 입장 순서와 되돌아온 경우의 스냅샷 ──────────────────────────────────

    // ── 이동 검증: 거절이면 서버 위치는 그대로, 보정은 그 사람에게만 ────────────────────────────

    // World 링크가 없으면 존 이동 요청을 보내지 못하고 표시만 푼다(경계에 갇히지 않게). 그때는 본인 HP·MP 도 같은 링크라 보낼 수 없다.
    // 링크가 돌아온 뒤 다음 경계 넘기가 존 이동 요청을 보내고, 새 존 입장이 지금 HP·MP 를 보낸다.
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
        _timelineEvents.clear();

        _worldLink.Clear();
        // BROADCAST 레인이 없는 받침이라 비우기 요청이 경고를 남긴다
        StdoutCapture capture;
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{99.5f, 50.0f}}));
        ASSERT_NO_FATAL_FAILURE(runTick());
        EXPECT_FALSE(Find(1)->IsCrossingZone()) << "표시를 풀어 다시 시도할 수 있게";
        EXPECT_TRUE(_timelineEvents.empty()) << "링크가 없으면 존 이동 요청도 본인 HP·MP 도 나가지 않는다";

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
        // 받침의 존 표: 존 1 하나(0~200)
        limits.world = WorldBoundsOf(GetGameData().GetAll<ZoneDef>());
        ASSERT_FLOAT_EQ(limits.world.xMax, 200.0f);
        _zone->SetLimits(limits);

        ASSERT_NO_FATAL_FAILURE(Enter(1, 199.5f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 100.5f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timelineEvents.clear();

        for (int32_t i = 0; i < 3; ++i)
        {
            // 거리 1
            ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZMove{.move = Common::Position{200.5f, 50.0f}}));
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
        _timelineEvents.clear();

        // World 가 되돌려 보냈다(패킷의 골드 3 은 World 캐시 사본)
        ASSERT_NO_FATAL_FAILURE(Enter(2, 130.0f, 50.0f, 3));

        EXPECT_EQ(Find(2), returning) << "같은 Player 를 그대로 쓴다";
        EXPECT_FALSE(returning->IsCrossingZone()) << "이동 잠금이 풀린다";
        const auto ids = IdsFor(2);
        ASSERT_GE(ids.size(), 3u);
        EXPECT_EQ(ids[0], PacketId::Z2CEnterZoneNotify);
        EXPECT_EQ(ids[1], PacketId::Z2CPlayerSnapshot);
        EXPECT_EQ(ids[2], PacketId::Z2CUnitAppear) << "전체 시야가 스냅샷 뒤에 바로 내놓인다(제품에서는 Broadcast 레인을 거쳐 더 늦게 나간다)";
        EXPECT_TRUE(HasSeenAppear(2, 1));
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
            GameData::LoadFromText(
                "id,column,row,size\n1,0,0,200\n",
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
            ASSERT_NO_FATAL_FAILURE(GrantKillLoot(::KillLoot{.killer = Common::PlayerId{playerId},
                                                             .killerObject = Find(playerId), .loots = std::move(loots),
                                                             .exp = exp}));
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
        _timelineEvents.clear();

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
        _timelineEvents.clear();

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
        bool hasSeenLevel = false;
        for (const auto& event : EventsFor(3, PacketId::Z2CUnitAppear))
        {
            for (const auto& info : event.As<Common::Z2CUnitAppear>().units)
            {
                if (info.unitId == UnitId{1})
                {
                    hasSeenLevel = true;
                    EXPECT_EQ(info.level, 2) << "출현 통지에 지금 레벨";
                    EXPECT_EQ(info.maxHp, 165);
                }
            }
        }
        EXPECT_TRUE(hasSeenLevel);
    }

    // 따로 여는 이유: 룻 예외가 경험치를 되돌리지 않게.
    TEST_F(ZoneFlowLevelTest, ExpAndLootAreSeparateUnitsOfWorkExpFirst)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        const auto gold = AddLoot(151.0f, 50.0f, Common::kNoItem, 5);
        _timelineEvents.clear();

        ASSERT_NO_FATAL_FAILURE(KillExp(1, 10, {gold}));

        const auto streams = EventsFor(1, PacketId::Z2WUnitOfWorkStream);
        ASSERT_EQ(streams.size(), 2u);
        EXPECT_EQ(streams[0].As<Common::Z2WUnitOfWorkStream>().tasks.at(0).kind,
                  static_cast<uint16_t>(Common::ETaskType::LevelUpdate));
        EXPECT_EQ(streams[1].As<Common::Z2WUnitOfWorkStream>().tasks.at(0).kind,
                  static_cast<uint16_t>(Common::ETaskType::CurrencyUpdate));
        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5);
    }

    TEST_F(ZoneFlowLevelTest, MaxLevelKillerSendsNothing)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::LevelInfo{.level = 10, .exp = 0}));
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHpView().maxHp, 300) << "레벨 10 = 기사 150 x 200%";
        _timelineEvents.clear();

        ASSERT_NO_FATAL_FAILURE(KillExp(1, 500));

        EXPECT_EQ(Find(1)->Get<LevelModel>().Get(), (Common::LevelInfo{.level = 10, .exp = 0}));
        EXPECT_TRUE(_timelineEvents.empty());
    }

    // 전투 칸(최대 HP·보이는 레벨)은 레벨의 사본이라 되돌리기를 빠뜨리기 쉽다.
    TEST_F(ZoneFlowLevelTest, RollbackRestoresTheLevelAndTheCombatSlot)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::LevelInfo{.level = 1, .exp = 90}));
        const auto player = Find(1);
        (void)player->Get<CombatComponent>().WLock()->TakeDamage(30, std::chrono::steady_clock::now());
        _timelineEvents.clear();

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

    // 레벨 5 attack_pct 120%: 베기 20 -> 24.
    TEST_F(ZoneFlowLevelTest, AttackDamageScalesWithTheLevelAndSnapshotCarriesIt)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::LevelInfo{.level = 5, .exp = 77}));
        const auto snapshots = EventsFor(1, PacketId::Z2CPlayerSnapshot);
        ASSERT_EQ(snapshots.size(), 1u);
        EXPECT_EQ(snapshots[0].As<Common::Z2CPlayerSnapshot>().level, (Common::LevelInfo{.level = 5, .exp = 77}));
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHpView().maxHp, 210) << "기사 150 x 140%";

        const UnitId monsterId{Core::Ruid::Create()};
        (void)_zone->Units().AddUnit(
            std::make_shared<Monster>(monsterId, _zone->GetZoneId(), Common::Position{152.0f, 50.0f}, kMonsterSpec));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timelineEvents.clear();

        ASSERT_NO_FATAL_FAILURE(
            FromWorld(1, PacketId::C2ZAttack,
                      Common::ToBytes(Common::C2ZAttack{.target = monsterId, .skill = TestSupport::kMeleeSkill})));
        ASSERT_NO_FATAL_FAILURE(Tick());

        bool hasSeenHit = false;
        for (const auto& event : EventsFor(1, PacketId::Z2CAttackNotify))
        {
            const auto notify = event.As<Common::Z2CAttackNotify>();
            if (notify.attacker == UnitId{1})
            {
                hasSeenHit = true;
                EXPECT_EQ(notify.damage, 24);
            }
        }
        EXPECT_TRUE(hasSeenHit);
    }
}

// ── 봇 상태(오프라인 모드·개발 봇, Docs/offline-mode.html) ──────────────────────
namespace
{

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
        static constexpr std::string_view kNpcsCsv =
            "id,zone,x,y,role\n1,2,50,50,shop\n2,2,60,50,villager\n3,1,50,50,shop\n";
        static constexpr std::string_view kShopCsv = "id,npc_id,item_id\n1,1,4\n2,1,5\n3,3,4\n";
        // 기사 max_mp 20(반사 25 를 못 쓴다), 마법사 30.
        static constexpr std::string_view kClassesCsv =
            "id,key,hp,move_speed,skills,max_mp,hp_regen,mp_regen\n"
            "1,knight,150,30,1|2|3|7,20,4,1\n"
            "2,mage,90,27,4|5|6|7,30,2,2\n";
        static constexpr std::string_view kSkillsCsv =
            "id,key,name,shape,origin,range,size,angle,width,cast_ms,cooldown_ms,damage,projectile_speed,max_targets,"
            "effect,duration_ms,mp_cost\n"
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
            GameData::LoadFromText(kZonesCsv, TestSupport::kTestMonstersCsv, TestSupport::kTestSpawnsCsv, kClassesCsv,
                                   kSkillsCsv, GameData::kFlatLevelsCsv, kItemsCsv, kNpcsCsv, kShopCsv);
        }

        void EnterWith(const int64_t playerId, const float x, const int64_t gold, std::vector<Common::ItemInfo> items,
                       const Common::ECharacterClass characterClass = Common::ECharacterClass::Knight)
        {
            Common::W2ZEnterZone enter{
                .head = Common::W2ZEnterZoneHead{.zoneId = _zone->GetZoneId(), .x = x, .y = kNpcY},
                .characterClass = characterClass};
            enter.currencies.push_back(Common::CurrencyInfo{ECurrencyType::Gold, gold});
            enter.items = std::move(items);
            ASSERT_NO_FATAL_FAILURE(FromWorld(playerId, enter));
            _timelineEvents.clear();
        }

        [[nodiscard]] int64_t Gold(const int64_t playerId) const
        {
            return Find(playerId)->Get<CurrencyModel>().Get(ECurrencyType::Gold);
        }

        template <typename TResult>
        [[nodiscard]] TResult OnlyResult(const int64_t playerId) const
        {
            const auto results = EventsFor(playerId, TResult::kPacketId);
            EXPECT_EQ(results.size(), 1u);
            return results.empty() ? TResult{} : results.back().template As<TResult>();
        }

        [[nodiscard]] int32_t Buy(const uint16_t npcId, const uint16_t templateId, const int32_t count)
        {
            _timelineEvents.clear();
            FromWorld(1, Common::C2ZNpcShopBuy{.npcId = npcId, .templateId = templateId, .count = count});
            return OnlyResult<Common::Z2CNpcShopBuyResult>(1).errorCode;
        }

        [[nodiscard]] Common::Z2CNpcShopSellResult Sell(const Common::ItemId itemId, const int32_t count)
        {
            _timelineEvents.clear();
            FromWorld(1, Common::C2ZNpcShopSell{.itemId = itemId, .count = count});
            return OnlyResult<Common::Z2CNpcShopSellResult>(1);
        }

        [[nodiscard]] Common::Z2CItemUseResult Use(const Common::ItemId itemId)
        {
            _timelineEvents.clear();
            FromWorld(1, Common::C2ZItemUse{.itemId = itemId});
            return OnlyResult<Common::Z2CItemUseResult>(1);
        }

        [[nodiscard]] static int32_t Code(const EErrorCode code) { return static_cast<int32_t>(code); }
    };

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
        _timelineEvents.clear();
        ASSERT_NO_FATAL_FAILURE(FromWorld(2, Common::C2ZNpcShopBuy{.npcId = 1, .templateId = 4, .count = 1}));
        EXPECT_EQ(OnlyResult<Common::Z2CNpcShopBuyResult>(2).errorCode, Code(EErrorCode::NpcTooFar));
        EXPECT_EQ(Gold(2), 100);
    }

    TEST_F(ZoneFlowShopTest, BuyIntoAFullBagKeepsTheGold)
    {
        std::vector<Common::ItemInfo> fullBagItems;
        for (int64_t index = 0; index < static_cast<int64_t>(Common::kMaxBagSlots); ++index)
        {
            fullBagItems.push_back(
                Common::ItemInfo{Common::ItemId{9000 + index}, Common::ItemTemplateId{1}, ZoneLimits{}.maxItemStack});
        }
        ASSERT_NO_FATAL_FAILURE(EnterWith(1, kNpcX, 100, std::move(fullBagItems)));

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
        // 90 -> 10
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(80, std::chrono::steady_clock::now());

        const auto used = Use(hpPotion);
        EXPECT_EQ(used.errorCode, 0);
        EXPECT_EQ(used.templateId, 4);
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHp(), 60) << "50 찬다";
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(hpPotion), nullptr) << "마지막 하나면 묶음이 지워진다";
        const auto hpEvents = EventsFor(1, PacketId::Z2CHpNotify);
        ASSERT_EQ(hpEvents.size(), 1u) << "둘레(자기 포함)에 HP 통지";
        EXPECT_EQ(hpEvents[0].As<Common::Z2CHpNotify>().hp, 60);
        EXPECT_EQ(hpEvents[0].As<Common::Z2CHpNotify>().maxHp, 90);

        // 기술로 MP 를 쓴 뒤 MP 물약.
        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZAttack{.target = UnitId{}, .skill = Common::SkillId{7}}));
        ASSERT_EQ(Find(1)->Get<CombatComponent>()->GetMpView().mp, 5);
        const auto mp = Use(mpPotion);
        EXPECT_EQ(mp.errorCode, 0);
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetMpView().mp, 30) << "30 을 넘게 차지 않는다";
        EXPECT_EQ(Find(1)->Get<BagModel>().Find(mpPotion)->count, 1);
        const auto mpEvents = EventsFor(1, PacketId::Z2CMpNotify);
        ASSERT_EQ(mpEvents.size(), 1u);
        EXPECT_EQ(mpEvents[0].As<Common::Z2CMpNotify>().mp, 30);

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
        // 150 -> 50
        (void)Find(1)->Get<CombatComponent>().WLock()->TakeDamage(100, std::chrono::steady_clock::now());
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
        const auto hpEvents = EventsFor(1, PacketId::Z2CHpNotify);
        ASSERT_EQ(hpEvents.size(), 1u) << "실패여도 찬 HP 는 알린다";
        EXPECT_EQ(hpEvents[0].As<Common::Z2CHpNotify>().hp, 100);
    }

    // 롤백된 레벨 업은 알리지 않는다: 블록이 끝났다는 것은 커밋이 성공했다는 뜻이 아니다.
    TEST_F(ZoneFlowLevelTest, LevelUpNotifyIsNotSentWhenTheCommitRollsBack)
    {
        ASSERT_NO_FATAL_FAILURE(EnterAt(1, 150.0f, 50.0f, Common::kStartLevel));
        ASSERT_NO_FATAL_FAILURE(Enter(2, 155.0f, 50.0f));
        ASSERT_NO_FATAL_FAILURE(Tick());
        _timelineEvents.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeMakeTaskRecords)
                {
                    throw std::bad_alloc();
                }
            });
            ASSERT_NO_FATAL_FAILURE(KillExp(1, 120));
        }

        EXPECT_EQ(Find(1)->Get<LevelModel>().Get(), Common::kStartLevel) << "롤백으로 레벨은 그대로다";
        EXPECT_EQ(Find(1)->Get<CombatComponent>()->GetHpView().maxHp, 150) << "전투 칸도 되돌렸다";
        EXPECT_TRUE(EventsFor(1, PacketId::Z2CLevelUpNotify).empty()) << "되돌린 레벨 업을 알리면 안 된다";
        EXPECT_TRUE(EventsFor(2, PacketId::Z2CLevelUpNotify).empty()) << "둘레 사람도 받으면 안 된다";
    }

    // 커밋이 롤백되면 룻은 바닥에 남는다(지갑 + 바닥 = 처음 값). 커밋된 뒤에야 컨테이너에서 뺀다.
    TEST_F(ZoneFlowKillLootTest, PickupRolledBackByTheCommitLeavesTheLootOnTheGround)
    {
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f));
        const auto gold = AddLoot(151.0f, 50.0f, Common::kNoItem, 5);
        _timelineEvents.clear();

        {
            const FaultHookGuard hook([](const FaultPoint point) {
                if (point == FaultPoint::BeforeMakeTaskRecords)
                {
                    throw std::bad_alloc();
                }
            });
            ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZPickup{.loot = gold}));
        }

        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 0) << "지갑은 롤백됐다";
        const auto loot = _zone->Units().FindUnit(gold);
        ASSERT_NE(loot, nullptr) << "그러면 룻은 바닥에 남아야 한다";
        EXPECT_FALSE(loot->Get<LootComponent>()->IsTaken()) << "다시 주울 수 있다";

        ASSERT_NO_FATAL_FAILURE(FromWorld(1, Common::C2ZPickup{.loot = gold}));
        EXPECT_EQ(Find(1)->Get<CurrencyModel>().Get(ECurrencyType::Gold), 5);
        EXPECT_EQ(_zone->Units().FindUnit(gold), nullptr) << "커밋된 줍기는 룻을 뺀다";
    }

    // 재화 덧셈이 int64 를 넘으면 더하기 전에 거절한다(넘친 합에 기대지 않는다).
    TEST_F(ZoneFlowTest, AddCurrencyOverflowIsRefusedBeforeAdding)
    {
        constexpr int64_t kNearMax = std::numeric_limits<int64_t>::max() - 5;
        ASSERT_NO_FATAL_FAILURE(Enter(1, 150.0f, 50.0f, kNearMax));
        const auto player = Find(1);
        ASSERT_NE(player, nullptr);

        EErrorCode result{};
        {
            ZoneUnitOfWork unitOfWork(Common::C2ZPickup{}, player.get());
            result = player->Get<CurrencyModel>().AddCurrency(ECurrencyType::Gold, 10, unitOfWork);
            if (result != EErrorCode::Success)
            {
                unitOfWork.SetError(result);
            }
        }

        EXPECT_EQ(result, EErrorCode::CurrencyOverflow);
        EXPECT_EQ(player->Get<CurrencyModel>().Get(ECurrencyType::Gold), kNearMax);
    }

}
