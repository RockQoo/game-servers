#pragma once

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
namespace ZoneFlow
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
            EXPECT_TRUE(Common::TryFromBytes(packet, payloadBytes));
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
                    ASSERT_TRUE(Common::TryFromBytes(stream, frame.payloadBytes));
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
                    ASSERT_TRUE(Common::TryForEachClientBundleRecord(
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
}
