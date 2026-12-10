#include <gtest/gtest.h>

#include "TestClasses.h"
#include "TestPlayer.h"

#include <map>
#include <set>

#include "App/ZoneApp.h"
#include "Data/GameData.h"
#include "Player/Player.h"
#include "Unit/MoveComponent.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Core/Src/Network/SessionHolder.h"

// 옆 존이 보낸 조각을 넣고 틱을 돌려 이 존 사람에게 무엇이 나가는지 본다.
// 존 2 는 x 100~200, y 0~100 이고 왼쪽(x < 100)이 존 1 이다. 격자는 띠(50)만큼 넓어 x 50 부터 칸이 시작한다.
namespace
{
    using Common::UnitId;

    constexpr Common::ZoneId kLeftZone{1};
    constexpr int64_t kMonster = 9001;

    struct Received
    {
        std::vector<Common::UnitAppearInfo> appeared;
        std::vector<UnitId> disappeared;
        std::vector<Common::UnitMove> moves;
        std::vector<Common::Z2CAttackNotify> attacks;
        std::vector<Common::Z2CRespawnNotify> respawns;
        std::vector<Common::Z2CLevelUpNotify> levelUps;
        std::vector<Common::Z2CBotStateNotify> botStates;
        std::vector<std::pair<UnitId, bool>> visibility;   // 받은 순서대로 (유닛, 출현이면 true)
        std::vector<PacketId> packets;                       // 받은 모든 통지의 번호(받은 순서대로)

        [[nodiscard]] bool VisibleAtEnd(const int64_t id) const
        {
            bool visible = false;
            for (const auto& [unitId, appear] : visibility)
            {
                if (unitId == UnitId{id})
                {
                    visible = appear;
                }
            }
            return visible;
        }

        [[nodiscard]] bool Saw(const int64_t id) const
        {
            return std::ranges::any_of(appeared, [id](const auto& info) { return info.unitId == UnitId{id}; });
        }
        [[nodiscard]] const Common::UnitAppearInfo* LastAppearOf(const int64_t id) const
        {
            const auto found = std::ranges::find_last_if(appeared, [id](const auto& info) { return info.unitId == UnitId{id}; });
            return found.empty() ? nullptr : &found.front();
        }
        [[nodiscard]] bool Lost(const int64_t id) const { return std::ranges::contains(disappeared, UnitId{id}); }
        [[nodiscard]] std::vector<float> MovesOf(const int64_t id) const
        {
            return moves | std::views::filter([id](const auto& move) { return move.unitId == UnitId{id}; })
                | std::views::transform([](const auto& move) { return move.position.x; })
                | std::ranges::to<std::vector>();
        }
    };

    class GhostTest : public ::testing::Test
    {
    protected:
        explicit GhostTest(const ZoneDef def = ZoneDef{Common::ZoneId{2}, 100.0f, 200.0f, 0.0f, 100.0f})
            : _zone(def, _worldLink)
        {
            _zone.SetGhostEnabled(true);
            _zone.SetFanoutObserverForTest([this](const std::vector<Core::SessionId>& targets, const PacketId packetId,
                                                  const std::vector<byte>& payload)
            {
                for (const auto target : targets)
                {
                    Record(_received[target], packetId, payload);
                }
            });
        }

        static void Record(Received& to, const PacketId packetId, const std::vector<byte>& payload)
        {
            to.packets.push_back(packetId);
            switch (packetId)
            {
            case PacketId::Z2CUnitAppear:
            {
                Common::Z2CUnitAppear packet{};
                ASSERT_TRUE(Common::FromBytes(packet, payload));
                to.appeared.append_range(packet.units);
                for (const auto& info : packet.units)
                {
                    to.visibility.emplace_back(info.unitId, true);
                }
                break;
            }
            case PacketId::Z2CUnitDisappear:
            {
                Common::Z2CUnitDisappear packet{};
                ASSERT_TRUE(Common::FromBytes(packet, payload));
                to.disappeared.append_range(packet.unitIds);
                for (const auto unitId : packet.unitIds)
                {
                    to.visibility.emplace_back(unitId, false);
                }
                break;
            }
            case PacketId::Z2CMoveNotify:
            {
                Common::Z2CMoveNotify packet{};
                ASSERT_TRUE(Common::FromBytes(packet, payload));
                to.moves.append_range(packet.moves);
                break;
            }
            case PacketId::Z2CAttackNotify:
            {
                Common::Z2CAttackNotify packet{};
                ASSERT_TRUE(Common::FromBytes(packet, payload));
                to.attacks.push_back(packet);
                break;
            }
            case PacketId::Z2CRespawnNotify:
            {
                Common::Z2CRespawnNotify packet{};
                ASSERT_TRUE(Common::FromBytes(packet, payload));
                to.respawns.push_back(packet);
                break;
            }
            case PacketId::Z2CLevelUpNotify:
            {
                Common::Z2CLevelUpNotify packet{};
                ASSERT_TRUE(Common::FromBytes(packet, payload));
                to.levelUps.push_back(packet);
                break;
            }
            case PacketId::Z2CBotStateNotify:
            {
                Common::Z2CBotStateNotify packet{};
                ASSERT_TRUE(Common::FromBytes(packet, payload));
                to.botStates.push_back(packet);
                break;
            }
            default:
                break;
            }
        }

        [[nodiscard]] std::shared_ptr<Player> AddPlayer(const int64_t id, const float x, const float y,
                                                        const Common::LevelInfo level = Common::kStartLevel)
        {
            auto player = TestSupport::MakePlayer(_worldLink, Core::SessionId{static_cast<uint64_t>(id)},
                                                  Common::PlayerId{id}, _zone.GetZoneId(), x, y, TestSupport::kTestClassSpec, {.level = level});
            _zone.Units().AddUnit(player);
            return player;
        }

        [[nodiscard]] static Common::GhostState State(const int64_t id, const Common::EUnitKind kind, const float x,
                                                      const float y, const bool handingOff = false)
        {
            return Common::GhostState{Common::UnitAppearInfo{UnitId{id}, kind, 0, Common::Position{x, y}, 50, 100},
                                      handingOff};
        }

        void Sync(std::vector<Common::GhostState> units, std::vector<Common::GhostEvent> events = {})
        {
            _zone.ReceiveGhostSync(Common::W2ZGhostSync{
                .zoneId = kLeftZone,
                .channel = Common::kFirstChannel,
                .tickSeq = ++_leftTick,
                .sentAtUs = 0,
                .last = true,
                .units = std::move(units),
                .events = std::move(events),
            });
        }

        void Tick() { _zone.Tick(UnitTickContext{0, 0.05f, std::chrono::steady_clock::now(), &_zone}); }

        [[nodiscard]] Received& Of(const std::shared_ptr<Player>& player)
        {
            return _received[player->GetClientSessionId()];
        }

        void Forget() { _received.clear(); }

        Core::SessionHolder _worldLink;
        Zone _zone;
        std::map<Core::SessionId, Received> _received;
        uint64_t _leftTick{};
    };

    TEST_F(GhostTest, NeighbourUnitAppearsMovesAndDisappearsForPlayersNearTheBoundary)
    {
        const auto nearWatcher = AddPlayer(1, 110.0f, 50.0f);   // 칸 2 -- 고스트(칸 1)와 Near
        const auto away = AddPlayer(2, 190.0f, 50.0f);   // 칸 5 -- 고스트와 칸 4 차이, 안 보인다
        Tick();
        Forget();

        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        ASSERT_TRUE(Of(nearWatcher).Saw(kMonster)) << "경계 너머 몬스터가 보인다";
        EXPECT_EQ(Of(nearWatcher).appeared.front().kind, Common::EUnitKind::Monster) << "고스트도 원래 종류로 보인다";
        EXPECT_FALSE(Of(away).Saw(kMonster)) << "5x5 밖이면 고스트도 안 보인다";
        EXPECT_TRUE(_zone.IsGhost(UnitId{kMonster}));
        EXPECT_EQ(_zone.Units().FindUnit(UnitId{kMonster}), nullptr) << "고스트는 컨테이너에 없다(공격·줍기 대상이 아니다)";

        Sync({State(kMonster, Common::EUnitKind::Monster, 85.0f, 50.0f)});
        Tick();
        EXPECT_EQ(Of(nearWatcher).MovesOf(kMonster), (std::vector<float>{85.0f})) << "옆 존의 이동이 Near 로 틱마다 온다";

        Sync({});
        Tick();
        EXPECT_TRUE(Of(nearWatcher).Lost(kMonster)) << "조각에서 빠지면(띠를 떠나면) 사라진다";
        EXPECT_FALSE(_zone.IsGhost(UnitId{kMonster}));
    }

    // 앞 조각에 없다고 지우면 다음 조각의 고스트가 깜빡인다.
    TEST_F(GhostTest, OnlyTheLastChunkOfATickRemovesGhosts)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        Forget();

        auto first = Common::W2ZGhostSync{.zoneId = kLeftZone, .channel = Common::kFirstChannel, .tickSeq = 100, .last = false};
        auto second = first;
        second.last = true;
        second.units = {State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)};
        _zone.ReceiveGhostSync(first);
        _zone.ReceiveGhostSync(second);
        Tick();
        EXPECT_FALSE(Of(watcher).Lost(kMonster));
        EXPECT_TRUE(_zone.IsGhost(UnitId{kMonster}));
    }

    TEST_F(GhostTest, HandingOffGhostIsSwappedForTheRealPlayerWithoutFlicker)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        Sync({State(7, Common::EUnitKind::Player, 98.0f, 50.0f, true)});
        Tick();
        ASSERT_TRUE(Of(watcher).Saw(7));
        Forget();

        Sync({});   // 떠나는 존이 그 사람을 지웠다. 진짜 입장은 아직
        Tick();
        EXPECT_FALSE(Of(watcher).Lost(7)) << "존 이동 중이던 고스트는 남겨 둔다";

        const auto arrived = AddPlayer(7, 101.0f, 50.0f);
        Tick();
        EXPECT_FALSE(Of(watcher).Lost(7)) << "고스트 자리에 진짜를 끼운다";
        // 클라이언트는 이미 있는 유닛의 출현을 상태 갱신으로 처리하므로 진짜의 지금 상태를 출현으로 다시 보낸다.
        ASSERT_TRUE(Of(watcher).Saw(7));
        const auto real = arrived->Describe();
        EXPECT_EQ(Of(watcher).appeared.back().position.x, 101.0f);
        EXPECT_EQ(Of(watcher).appeared.back().hp, real.hp);
        EXPECT_EQ(Of(watcher).appeared.back().maxHp, real.maxHp);
        EXPECT_FALSE(_zone.IsGhost(UnitId{7}));
        EXPECT_TRUE(Of(arrived).Saw(1)) << "들어온 사람은 둘레 전원을 다시 받는다";
        EXPECT_EQ(Of(watcher).MovesOf(7), (std::vector<float>{})) << "끼운 틱엔 움직임이 없다";

        Sync({State(7, Common::EUnitKind::Player, 98.0f, 50.0f, true)});   // 떠난 존 조각에 아직 실려 와도
        Tick();
        EXPECT_FALSE(_zone.IsGhost(UnitId{7})) << "이 존의 진짜 유닛이 이긴다";
    }

    TEST_F(GhostTest, LingeringGhostExpires)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        Sync({State(7, Common::EUnitKind::Player, 98.0f, 50.0f, true)});
        Tick();
        Sync({});
        Tick();
        Forget();

        for (uint32_t tick = 1; tick < Zone::kGhostLingerTicks; ++tick)
        {
            Tick();
        }
        EXPECT_FALSE(Of(watcher).Lost(7));
        Tick();
        EXPECT_TRUE(Of(watcher).Lost(7)) << "아무도 이어받지 않으면 1초 뒤 사라진다";
    }

    TEST_F(GhostTest, PlayerLeavingAcrossTheBoundaryBecomesAGhost)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        const auto leaver = AddPlayer(5, 101.0f, 50.0f);
        Tick();
        Forget();

        leaver->Get<MoveComponent>().WLock()->Teleport(96.0f, 50.0f);   // 경계를 넘은 자리에서
        leaver->PrepareLeave(Common::ELeaveReason::Handoff);
        _zone.Units().RemoveUnit(leaver->GetUnitId());
        Tick();
        EXPECT_FALSE(Of(watcher).Lost(5)) << "사라지지 않고 고스트로 남는다";
        EXPECT_TRUE(_zone.IsGhost(UnitId{5}));

        Sync({State(5, Common::EUnitKind::Player, 94.0f, 50.0f)});
        Tick();
        EXPECT_EQ(Of(watcher).MovesOf(5).back(), 94.0f) << "옆 존 조각이 이어받아 계속 움직인다";
        for (uint32_t tick = 0; tick < Zone::kGhostLingerTicks + 1; ++tick)
        {
            Sync({State(5, Common::EUnitKind::Player, 94.0f, 50.0f)});
            Tick();
        }
        EXPECT_FALSE(Of(watcher).Lost(5)) << "이어받은 고스트는 남겨 둔 시간이 지나도 그대로다";
    }

    // 함정: 경계 너머로 가는 이동은 틱이 확정하지 않아(취소 + 신고) 위치가 존 안에 남는다. 위치가 아니라 퇴장 이유로 고스트를 남겨야 한다.
    TEST_F(GhostTest, PlayerLeavingThroughTheRealCrossingFlowBecomesAGhost)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        const auto leaver = AddPlayer(5, 101.0f, 50.0f);
        Tick();
        Forget();

        leaver->Get<MoveComponent>().WLock()->RequestMove(96.0f, 50.0f);   // 경계 너머로 걷는다
        Tick();                                                             // 틱이 경계 넘음을 신고한다
        EXPECT_EQ(_zone.TakeCrossings().size(), 1u);
        leaver->PrepareLeave(Common::ELeaveReason::Handoff);
        _zone.Units().RemoveUnit(leaver->GetUnitId());
        Tick();
        EXPECT_FALSE(Of(watcher).Lost(5)) << "존 이동으로 떠난 사람은 사라지지 않고 고스트로 남는다";
        EXPECT_TRUE(_zone.IsGhost(UnitId{5}));
    }

    TEST_F(GhostTest, PlayerDisconnectingOutsideTheZoneJustDisappears)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        const auto leaver = AddPlayer(5, 101.0f, 50.0f);
        Tick();
        Forget();

        leaver->Get<MoveComponent>().WLock()->Teleport(96.0f, 50.0f);
        leaver->PrepareLeave(Common::ELeaveReason::Disconnect);
        _zone.Units().RemoveUnit(leaver->GetUnitId());
        Tick();
        EXPECT_TRUE(Of(watcher).Lost(5));
        EXPECT_FALSE(_zone.IsGhost(UnitId{5}));
    }

    TEST_F(GhostTest, PlayerLeavingInsideTheZoneJustDisappears)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        const auto leaver = AddPlayer(5, 120.0f, 50.0f);
        Tick();
        Forget();

        leaver->PrepareLeave(Common::ELeaveReason::Disconnect);
        _zone.Units().RemoveUnit(leaver->GetUnitId());
        Tick();
        EXPECT_TRUE(Of(watcher).Lost(5));
        EXPECT_FALSE(_zone.IsGhost(UnitId{5}));
    }

    TEST_F(GhostTest, AppearThenDisappearInOneTickEndsInvisible)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        Tick();
        Forget();

        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Sync({});
        Tick();
        EXPECT_FALSE(Of(watcher).VisibleAtEnd(kMonster)) << "출현 뒤 사라짐이 순서대로 적용되어야 한다";
        EXPECT_FALSE(_zone.IsGhost(UnitId{kMonster}));
    }

    // 한쪽 이동으로는 보이게 되고 다른 쪽 이동으로는 다시 안 보이게 되는 같은 틱.
    TEST_F(GhostTest, TwoUnitsChangingCellsInOneTickEndInTheirFinalVisibility)
    {
        const auto first = AddPlayer(1, 110.0f, 10.0f);    // 칸 (2, 2)
        const auto second = AddPlayer(2, 185.0f, 10.0f);   // 칸 (5, 2) -- 칸 거리 3, 안 보인다
        Tick();
        ASSERT_FALSE(Of(first).VisibleAtEnd(2));
        Forget();

        first->Get<MoveComponent>().WLock()->RequestMove(135.0f, 10.0f);    // 칸 (3, 2) -- 이것만이면 칸 거리 2(Far)
        second->Get<MoveComponent>().WLock()->RequestMove(185.0f, 90.0f);   // 칸 (5, 5) -- 칸 거리 3
        Tick();
        EXPECT_FALSE(Of(first).VisibleAtEnd(2));
        EXPECT_FALSE(Of(second).VisibleAtEnd(1));
    }

    TEST_F(GhostTest, DisappearThenAppearInOneTickEndsVisible)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        Forget();

        Sync({});
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        EXPECT_TRUE(Of(watcher).VisibleAtEnd(kMonster));
        EXPECT_TRUE(_zone.IsGhost(UnitId{kMonster}));
    }

    // 조각이 끊기는 경우: 링크 끊김, 그 존이 고스트를 끔.
    TEST_F(GhostTest, GhostsOfASilentSourceExpire)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        Forget();

        for (uint32_t tick = 1; tick < Zone::kGhostStaleTicks; ++tick)
        {
            Tick();
        }
        EXPECT_TRUE(_zone.IsGhost(UnitId{kMonster})) << "조각이 잠깐 늦는 동안은 남는다";
        EXPECT_FALSE(Of(watcher).Lost(kMonster));

        Tick();
        EXPECT_FALSE(_zone.IsGhost(UnitId{kMonster})) << "조각이 끊긴 원본의 고스트는 지운다";
        EXPECT_TRUE(Of(watcher).Lost(kMonster));
    }

    TEST_F(GhostTest, GhostsOfALiveSourceStay)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        for (uint32_t tick = 0; tick < Zone::kGhostStaleTicks * 2; ++tick)
        {
            Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
            Tick();
        }
        EXPECT_TRUE(_zone.IsGhost(UnitId{kMonster}));
        EXPECT_FALSE(Of(watcher).Lost(kMonster));
    }

    // 조각은 서 있는 고스트도 틱마다 같은 위치를 실어 온다(그래서 TeleportIfChanged).
    TEST_F(GhostTest, StandingGhostSendsNoMovesUntilItsPositionChanges)
    {
        constexpr uint32_t kFarMoveTicks = 4;
        _zone.SetFarMoveTicks(kFarMoveTicks);
        const auto nearWatcher = AddPlayer(1, 110.0f, 50.0f);   // 칸 2, 고스트(칸 1)와 Near
        const auto farWatcher = AddPlayer(2, 140.0f, 50.0f);    // 칸 3, 고스트와 Far
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        ASSERT_TRUE(Of(nearWatcher).Saw(kMonster));
        ASSERT_TRUE(Of(farWatcher).Saw(kMonster));
        Forget();

        for (uint32_t tick = 0; tick < kFarMoveTicks * 2; ++tick)
        {
            Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
            Tick();
        }
        EXPECT_TRUE(Of(nearWatcher).MovesOf(kMonster).empty()) << "같은 위치면 이동 표시를 세우지 않는다";
        EXPECT_TRUE(Of(farWatcher).MovesOf(kMonster).empty());

        for (uint32_t tick = 0; tick < kFarMoveTicks * 2; ++tick)
        {
            Sync({State(kMonster, Common::EUnitKind::Monster, 85.0f, 50.0f)});
            Tick();
        }
        EXPECT_EQ(Of(nearWatcher).MovesOf(kMonster), (std::vector<float>{85.0f})) << "바뀐 틱에 한 번만";
        EXPECT_EQ(Of(farWatcher).MovesOf(kMonster), (std::vector<float>{85.0f})) << "Far 도 한 번만";
    }

    TEST_F(GhostTest, NeighbourCombatNotifiesReachThoseWhoSeeTheGhost)
    {
        const auto nearWatcher = AddPlayer(1, 110.0f, 50.0f);   // 칸 2, 고스트(칸 1)와 Near
        const auto farWatcher = AddPlayer(2, 140.0f, 50.0f);    // 칸 3, 고스트와 Far
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        Forget();

        const Common::Z2CAttackNotify attack{UnitId{3}, UnitId{kMonster}, Common::SkillId{}, 10, 40};
        const Common::Z2CRespawnNotify respawn{UnitId{kMonster}, Common::Position{90.0f, 50.0f}, 100};
        const auto event = [](const auto& packet, const bool visibleRange)
        {
            return Common::GhostEvent{UnitId{kMonster}, Common::Position{90.0f, 50.0f}, visibleRange,
                                      static_cast<uint16_t>(std::remove_cvref_t<decltype(packet)>::kPacketId),
                                      Common::ToBytes(packet)};
        };
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)}, {event(attack, false), event(respawn, true)});
        Tick();

        ASSERT_EQ(Of(nearWatcher).attacks.size(), 1u);
        EXPECT_EQ(Of(nearWatcher).attacks.front().targetHp, 40);
        EXPECT_TRUE(Of(farWatcher).attacks.empty()) << "Far 는 공격·피격을 받지 않는다";
        EXPECT_EQ(Of(nearWatcher).respawns.size(), 1u);
        EXPECT_EQ(Of(farWatcher).respawns.size(), 1u) << "부활은 Far 까지";
    }

    // 받는 존이 통지를 버리면 경계 너머 관찰자의 머리 위 Lv·최대 HP 는 다시 출현할 때까지 옛 값이다.
    TEST_F(GhostTest, NeighbourLevelUpReachesThoseWhoSeeTheGhost)
    {
        constexpr int64_t kNeighbour = 77;
        const auto nearWatcher = AddPlayer(1, 110.0f, 50.0f);   // 칸 2, 고스트(칸 1)와 Near
        const auto farWatcher = AddPlayer(2, 140.0f, 50.0f);    // 칸 3, 고스트와 Far
        const auto state = [](const uint8_t level, const int32_t hp, const int32_t maxHp)
        {
            return Common::GhostState{Common::UnitAppearInfo{UnitId{kNeighbour}, Common::EUnitKind::Player, 0,
                                                             Common::Position{90.0f, 50.0f}, hp, maxHp, level}};
        };
        Sync({state(3, 90, 180)});
        Tick();
        for (const auto& watcher : {nearWatcher, farWatcher})
        {
            const auto* info = Of(watcher).LastAppearOf(kNeighbour);
            ASSERT_NE(info, nullptr) << "경계 너머 플레이어가 보인다";
            EXPECT_EQ(info->level, 3) << "고스트 출현 정보에 원래 존의 레벨이 실린다";
            EXPECT_EQ(info->maxHp, 180);
        }
        Forget();

        const Common::Z2CLevelUpNotify levelUp{.unitId = UnitId{kNeighbour}, .level = 4, .hp = 195, .maxHp = 195};
        Sync({state(4, 195, 195)},
             {Common::GhostEvent{UnitId{kNeighbour}, Common::Position{90.0f, 50.0f}, true,
                                 static_cast<uint16_t>(Common::Z2CLevelUpNotify::kPacketId), Common::ToBytes(levelUp)}});
        Tick();

        ASSERT_EQ(Of(nearWatcher).levelUps.size(), 1u) << "Near 관찰자에게 경계 너머 레벨 업이 온다";
        EXPECT_EQ(Of(nearWatcher).levelUps.front().level, 4);
        EXPECT_EQ(Of(nearWatcher).levelUps.front().maxHp, 195);
        ASSERT_EQ(Of(farWatcher).levelUps.size(), 1u) << "레벨 업은 Far 관찰자까지";
        EXPECT_EQ(Of(farWatcher).levelUps.front().level, 4);
    }

    // 경계 너머 봇: 출현 정보에 봇 종류·상태가 실리고, 상태가 바뀌면 그 고스트를 보는 사람에게 알림이 간다.
    TEST_F(GhostTest, NeighbourBotStateReachesThoseWhoSeeTheGhost)
    {
        constexpr int64_t kBot = 79;
        const auto nearWatcher = AddPlayer(1, 110.0f, 50.0f);   // 칸 2, 고스트(칸 1)와 Near
        const auto farWatcher = AddPlayer(2, 140.0f, 50.0f);    // 칸 3, 고스트와 Far
        const auto state = [](const Common::EBotState botState)
        {
            return Common::GhostState{Common::UnitAppearInfo{UnitId{kBot}, Common::EUnitKind::Player, 0, Common::Position{90.0f, 50.0f},
                                                             100, 100, 1, Common::EBotKind::Offline, botState}};
        };
        Sync({state(Common::EBotState::Hunting)});
        Tick();
        const auto* info = Of(nearWatcher).LastAppearOf(kBot);
        ASSERT_NE(info, nullptr);
        EXPECT_EQ(info->botKind, Common::EBotKind::Offline);
        EXPECT_EQ(info->botState, Common::EBotState::Hunting);
        Forget();

        const Common::Z2CBotStateNotify notify{.unitId = UnitId{kBot}, .botKind = Common::EBotKind::Offline, .botState = Common::EBotState::Resting};
        Sync({state(Common::EBotState::Resting)},
             {Common::GhostEvent{UnitId{kBot}, Common::Position{90.0f, 50.0f}, true,
                                 static_cast<uint16_t>(Common::Z2CBotStateNotify::kPacketId), Common::ToBytes(notify)}});
        Tick();
        for (const auto& watcher : {nearWatcher, farWatcher})
        {
            ASSERT_EQ(Of(watcher).botStates.size(), 1u) << "Near·Far 관찰자 모두";
            EXPECT_EQ(Of(watcher).botStates.front().botState, Common::EBotState::Resting);
        }

        // 나중에 들어온 사람은 고스트의 지금 상태(마지막 조각 값)를 출현 정보로 받는다.
        const auto late = AddPlayer(3, 112.0f, 52.0f);
        Tick();
        const auto* lateInfo = Of(late).LastAppearOf(kBot);
        ASSERT_NE(lateInfo, nullptr);
        EXPECT_EQ(lateInfo->botState, Common::EBotState::Resting);
    }

    // 정의 안의 마지막 값(Dev·Moving)은 넘기고, 사람(None)·정의 밖 값은 버리고 센다.
    TEST_F(GhostTest, BotStateNoticeOutsideTheDefinedValuesIsDroppedAndCounted)
    {
        const auto nearWatcher = AddPlayer(1, 110.0f, 50.0f);
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        Forget();

        const auto event = [](const Common::EBotKind kind, const Common::EBotState botState)
        {
            const Common::Z2CBotStateNotify notify{.unitId = UnitId{kMonster}, .botKind = kind, .botState = botState};
            return Common::GhostEvent{UnitId{kMonster}, Common::Position{90.0f, 50.0f}, true,
                                      static_cast<uint16_t>(Common::Z2CBotStateNotify::kPacketId), Common::ToBytes(notify)};
        };
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)},
             {event(Common::EBotKind::Dev, Common::EBotState::Moving),
              event(Common::EBotKind::None, Common::EBotState::Moving),
              event(static_cast<Common::EBotKind>(3), Common::EBotState::Moving),
              event(Common::EBotKind::Offline, static_cast<Common::EBotState>(6))});
        Tick();

        EXPECT_EQ(Of(nearWatcher).botStates.size(), 1u);
        EXPECT_EQ(_zone.GetUnreadableGhostNotifies(), 3u);
    }

    // 받는 존은 고스트가 아닌 유닛(옆 존이 상태를 보내지 않음)을 보는 사람을 모른다.
    TEST_F(GhostTest, LevelUpOfAUnitThatIsNotAGhostReachesNoOne)
    {
        constexpr int64_t kStranger = 78;
        const auto nearWatcher = AddPlayer(1, 110.0f, 50.0f);
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        Forget();

        const Common::Z2CLevelUpNotify levelUp{.unitId = UnitId{kStranger}, .level = 4, .hp = 195, .maxHp = 195};
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)},
             {Common::GhostEvent{UnitId{kStranger}, Common::Position{92.0f, 50.0f}, true,
                                 static_cast<uint16_t>(Common::Z2CLevelUpNotify::kPacketId), Common::ToBytes(levelUp)}});
        Tick();

        EXPECT_FALSE(_zone.IsGhost(UnitId{kStranger}));
        EXPECT_TRUE(Of(nearWatcher).levelUps.empty()) << "고스트가 아닌 유닛의 통지는 버린다";
        EXPECT_EQ(_zone.GetUnreadableGhostNotifies(), 0u) << "읽을 수 있는 통지라 깨진 바이트로 세지 않는다";
    }

    // 넘기면 클라이언트가 그 유닛의 이름표 Lv·HP 를 깨진 값으로 덮는다.
    TEST_F(GhostTest, TruncatedGhostNoticesAreDroppedAndCounted)
    {
        const auto nearWatcher = AddPlayer(1, 110.0f, 50.0f);   // 칸 2, 고스트(칸 1)와 Near
        const auto farWatcher = AddPlayer(2, 140.0f, 50.0f);    // 칸 3, 고스트와 Far
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        Forget();

        const auto cut = [](const auto& packet)
        {
            auto bytes = Common::ToBytes(packet);
            bytes.pop_back();   // 링크가 깨졌거나 버전이 다른 척
            return Common::GhostEvent{UnitId{kMonster}, Common::Position{90.0f, 50.0f}, true,
                                      static_cast<uint16_t>(std::remove_cvref_t<decltype(packet)>::kPacketId), std::move(bytes)};
        };
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)},
             {cut(Common::Z2CLevelUpNotify{.unitId = UnitId{kMonster}, .level = 4, .hp = 195, .maxHp = 195}),
              cut(Common::Z2CRespawnNotify{UnitId{kMonster}, Common::Position{90.0f, 50.0f}, 100}),
              cut(Common::Z2CSkillNotify{.caster = UnitId{kMonster}, .skill = Common::SkillId{1}})});
        Tick();

        EXPECT_TRUE(Of(nearWatcher).packets.empty()) << "모자란 바이트는 Near 관찰자에게 넘기지 않는다";
        EXPECT_TRUE(Of(farWatcher).packets.empty()) << "Far 관찰자에게도";
        EXPECT_EQ(_zone.GetUnreadableGhostNotifies(), 3u) << "버린 통지는 10초마다 경계 타격 줄(UnreadableNotify)에 남긴다";
    }

    // 보내는 쪽은 빌드가 막으므로 목록(Common::GhostNotifies) 밖 번호가 오면 링크 양쪽 버전이 다르다.
    TEST_F(GhostTest, NoticeOutsideTheGhostListIsDroppedAndCounted)
    {
        const auto nearWatcher = AddPlayer(1, 110.0f, 50.0f);
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        Forget();

        const Common::Z2CUnitDisappear disappear{{UnitId{kMonster}}};
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)},
             {Common::GhostEvent{UnitId{kMonster}, Common::Position{90.0f, 50.0f}, true,
                                 static_cast<uint16_t>(Common::Z2CUnitDisappear::kPacketId), Common::ToBytes(disappear)}});
        Tick();

        EXPECT_TRUE(Of(nearWatcher).packets.empty()) << "목록 밖 통지는 넘기지 않는다";
        EXPECT_EQ(_zone.GetUnreadableGhostNotifies(), 1u);
    }

    // 넘기면 클라이언트는 본문 id 를 보고 고치므로 이 존의 실제 플레이어(nearWatcher)의 머리 위 Lv·HP 가 덮인다.
    TEST_F(GhostTest, NoticeWhoseBodyNamesAnotherUnitIsDroppedAndCounted)
    {
        const auto nearWatcher = AddPlayer(1, 110.0f, 50.0f);   // 칸 2, 고스트(칸 1)와 Near
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        Forget();

        const auto other = nearWatcher->GetUnitId();
        const auto event = [](const auto& packet)
        {
            return Common::GhostEvent{UnitId{kMonster}, Common::Position{90.0f, 50.0f}, true,
                                      static_cast<uint16_t>(std::remove_cvref_t<decltype(packet)>::kPacketId), Common::ToBytes(packet)};
        };
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)},
             {event(Common::Z2CLevelUpNotify{.unitId = other, .level = 9, .hp = 999, .maxHp = 999}),
              event(Common::Z2CRespawnNotify{other, Common::Position{90.0f, 50.0f}, 999}),
              event(Common::Z2CSkillNotify{.caster = other, .skill = Common::SkillId{1}}),
              event(Common::Z2CAttackNotify{UnitId{kMonster}, other, Common::SkillId{1}, 10, 1})});
        Tick();

        EXPECT_TRUE(Of(nearWatcher).packets.empty()) << "고스트가 아닌 유닛을 말하는 통지는 넘기지 않는다";
        EXPECT_EQ(_zone.GetUnreadableGhostNotifies(), 4u);
    }

    // 정의 안의 마지막 값(EffectStart)은 넘겨 경계값을 같이 본다.
    TEST_F(GhostTest, SkillNoticeWithAnUnknownPhaseIsDroppedAndCounted)
    {
        const auto nearWatcher = AddPlayer(1, 110.0f, 50.0f);
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        Forget();

        const auto event = [](const Common::ESkillPhase phase)
        {
            const Common::Z2CSkillNotify skill{.caster = UnitId{kMonster}, .skill = Common::SkillId{1}, .phase = phase};
            return Common::GhostEvent{UnitId{kMonster}, Common::Position{90.0f, 50.0f}, false,
                                      static_cast<uint16_t>(Common::Z2CSkillNotify::kPacketId), Common::ToBytes(skill)};
        };
        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)},
             {event(Common::ESkillPhase::EffectStart), event(static_cast<Common::ESkillPhase>(4))});
        Tick();

        EXPECT_EQ(Of(nearWatcher).packets, (std::vector<PacketId>{PacketId::Z2CSkillNotify})) << "정의 안의 phase 만 넘긴다";
        EXPECT_EQ(_zone.GetUnreadableGhostNotifies(), 1u);
    }

    // 보내는 쪽.
    class GhostSendTest : public GhostTest
    {
    protected:
        GhostSendTest()
            : GhostTest(ZoneDef{Common::ZoneId{1}, 0.0f, 200.0f, 0.0f, 200.0f})
        {
        }
    };

    TEST_F(GhostSendTest, SyncCarriesOnlyTheBandAndItsNotifies)
    {
        const auto edge = AddPlayer(1, 10.0f, 100.0f);
        const auto middle = AddPlayer(2, 100.0f, 100.0f);
        Tick();

        _zone.NotifyAttack(Common::Z2CAttackNotify{UnitId{9}, edge->GetUnitId(), Common::SkillId{}, 5, 95}, false);
        _zone.NotifyAttack(Common::Z2CAttackNotify{UnitId{9}, middle->GetUnitId(), Common::SkillId{}, 5, 95}, false);

        const auto chunks = _zone.BuildGhostSync(1234);
        ASSERT_EQ(chunks.size(), 1u);
        const auto& chunk = chunks.front();
        EXPECT_TRUE(chunk.last);
        EXPECT_EQ(chunk.sentAtUs, 1234);
        ASSERT_EQ(chunk.units.size(), 1u);
        EXPECT_EQ(chunk.units.front().unit.unitId, edge->GetUnitId());
        ASSERT_EQ(chunk.events.size(), 1u);
        EXPECT_EQ(chunk.events.front().subject, edge->GetUnitId());
        Common::Z2CAttackNotify carried{};
        ASSERT_TRUE(Common::FromBytes(carried, chunk.events.front().payload));
        EXPECT_EQ(carried.zoneId, Common::ZoneId{1}) << "고스트로 넘기는 공격 통지도 판정한 존 번호를 싣는다";
        EXPECT_TRUE(_zone.BuildGhostSync(0).front().events.empty()) << "보낸 통지는 비운다";
    }

    TEST_F(GhostSendTest, BandPlayerLevelAndLevelUpAreCarried)
    {
        const auto edge = AddPlayer(1, 10.0f, 100.0f, Common::LevelInfo{.level = 3, .exp = 0});
        Tick();

        _zone.NotifyVisible(edge->GetUnitId(),
                            Common::Z2CLevelUpNotify{.unitId = edge->GetUnitId(), .level = 3, .hp = 180, .maxHp = 180});

        const auto chunks = _zone.BuildGhostSync(0);
        ASSERT_EQ(chunks.size(), 1u);
        const auto& chunk = chunks.front();
        ASSERT_EQ(chunk.units.size(), 1u);
        EXPECT_EQ(chunk.units.front().unit.level, 3) << "고스트 상태에 레벨이 실린다";
        ASSERT_EQ(chunk.events.size(), 1u);
        EXPECT_EQ(chunk.events.front().innerPacketId, static_cast<uint16_t>(Common::Z2CLevelUpNotify::kPacketId));
        EXPECT_TRUE(chunk.events.front().visibleRange) << "레벨 업은 Far 까지";
    }

    TEST_F(GhostSendTest, BandBotKindStateAndStateNoticeAreCarried)
    {
        auto bot = TestSupport::MakePlayer(_worldLink, Core::SessionId{1}, Common::PlayerId{1}, _zone.GetZoneId(), 10.0f, 100.0f,
                                           TestSupport::kTestClassSpec, {});
        bot->SetBotKind(Common::EBotKind::Dev);
        bot->SetBotState(Common::EBotState::Looting);
        _zone.Units().AddUnit(bot);
        Tick();

        _zone.NotifyVisible(bot->GetUnitId(), Common::Z2CBotStateNotify{.unitId = bot->GetUnitId(), .botKind = Common::EBotKind::Dev,
                                                                        .botState = Common::EBotState::Looting});
        const auto chunks = _zone.BuildGhostSync(0);
        ASSERT_EQ(chunks.size(), 1u);
        ASSERT_EQ(chunks.front().units.size(), 1u);
        EXPECT_EQ(chunks.front().units.front().unit.botKind, Common::EBotKind::Dev);
        EXPECT_EQ(chunks.front().units.front().unit.botState, Common::EBotState::Looting);
        ASSERT_EQ(chunks.front().events.size(), 1u);
        EXPECT_EQ(chunks.front().events.front().innerPacketId, static_cast<uint16_t>(Common::Z2CBotStateNotify::kPacketId));
        EXPECT_TRUE(chunks.front().events.front().visibleRange) << "봇 상태는 Far 까지";
    }

    TEST_F(GhostSendTest, ManyUnitsSplitIntoChunksAndOnlyTheLastIsMarked)
    {
        const auto count = static_cast<int64_t>(Common::Z2WGhostSync::kMaxUnits + 10);
        for (int64_t id = 1; id <= count; ++id)
        {
            static_cast<void>(AddPlayer(id, 10.0f, static_cast<float>(id % 200)));
        }
        Tick();

        const auto chunks = _zone.BuildGhostSync(0);
        ASSERT_EQ(chunks.size(), 2u);
        EXPECT_FALSE(chunks[0].last);
        EXPECT_TRUE(chunks[1].last);
        EXPECT_EQ(chunks[0].tickSeq, chunks[1].tickSeq);
        EXPECT_EQ(chunks[0].units.size() + chunks[1].units.size(), static_cast<size_t>(count));
        EXPECT_FALSE(Common::ToBytes(chunks[0]).empty()) << "한 조각이 프레임 상한 안에 직렬화된다";
    }

    // 월드 바깥 변 쪽에는 받을 존이 없다. 그 띠의 유닛·통지를 실으면 받을 곳 없는 직렬화·업로드다.
    TEST_F(GhostSendTest, SidesOnTheWorldEdgeAreNotPartOfTheBand)
    {
        ZoneLimits limits;
        limits.world = WorldBounds{0.0f, 400.0f, 0.0f, 200.0f};   // 존 1(x 0~200)의 오른쪽에만 옆 존이 있다
        _zone.SetLimits(limits);
        const auto left = AddPlayer(1, 10.0f, 100.0f);
        const auto bottom = AddPlayer(2, 100.0f, 10.0f);
        const auto right = AddPlayer(3, 190.0f, 100.0f);
        const auto corner = AddPlayer(4, 190.0f, 190.0f);   // 위는 월드 끝이지만 오른쪽 띠 안
        Tick();

        _zone.NotifyAttack(Common::Z2CAttackNotify{UnitId{9}, left->GetUnitId(), Common::SkillId{}, 5, 95}, false);
        _zone.NotifyAttack(Common::Z2CAttackNotify{UnitId{9}, right->GetUnitId(), Common::SkillId{}, 5, 95}, false);

        const auto chunks = _zone.BuildGhostSync(0);
        ASSERT_EQ(chunks.size(), 1u);
        const auto carried = chunks.front().units
            | std::views::transform([](const auto& state) { return state.unit.unitId; })
            | std::ranges::to<std::set>();
        EXPECT_EQ(carried, (std::set{right->GetUnitId(), corner->GetUnitId()})) << "왼쪽·아래(월드 끝) 띠는 싣지 않는다";
        EXPECT_FALSE(carried.contains(bottom->GetUnitId()));
        ASSERT_EQ(chunks.front().events.size(), 1u);
        EXPECT_EQ(chunks.front().events.front().subject, right->GetUnitId());
    }

    [[nodiscard]] std::set<UnitId> CarriedUnits(const std::vector<Common::Z2WGhostSync>& chunks)
    {
        return chunks
            | std::views::transform([](const auto& chunk) { return std::views::all(chunk.units); })
            | std::views::join
            | std::views::transform([](const auto& state) { return state.unit.unitId; })
            | std::ranges::to<std::set>();
    }

    // 월드를 모르면(SetLimits 전, 기본 = 끝 없음) 네 변이 모두 띠다.
    TEST_F(GhostSendTest, WithoutWorldBoundsAllFourSidesArePartOfTheBand)
    {
        const auto left = AddPlayer(1, 10.0f, 100.0f);
        const auto right = AddPlayer(2, 190.0f, 100.0f);
        const auto bottom = AddPlayer(3, 100.0f, 10.0f);
        const auto top = AddPlayer(4, 100.0f, 190.0f);
        static_cast<void>(AddPlayer(5, 100.0f, 100.0f));
        Tick();

        EXPECT_EQ(CarriedUnits(_zone.BuildGhostSync(0)),
                  (std::set{left->GetUnitId(), right->GetUnitId(), bottom->GetUnitId(), top->GetUnitId()}));
    }

    // 가운데 존(x 200~400, y 200~400): 네 변 모두 옆 존이 있다.
    class GhostSendCenterTest : public GhostTest
    {
    protected:
        GhostSendCenterTest()
            : GhostTest(ZoneDef{Common::ZoneId{5}, 200.0f, 400.0f, 200.0f, 400.0f})
        {
        }
    };

    TEST_F(GhostSendCenterTest, ZoneWithNeighboursOnAllSidesCarriesAllFourBands)
    {
        ZoneLimits limits;
        limits.world = WorldBounds{0.0f, 600.0f, 0.0f, 600.0f};
        _zone.SetLimits(limits);
        const auto left = AddPlayer(1, 210.0f, 300.0f);
        const auto right = AddPlayer(2, 390.0f, 300.0f);
        const auto bottom = AddPlayer(3, 300.0f, 210.0f);
        const auto top = AddPlayer(4, 300.0f, 390.0f);
        static_cast<void>(AddPlayer(5, 300.0f, 300.0f));
        Tick();

        EXPECT_EQ(CarriedUnits(_zone.BuildGhostSync(0)),
                  (std::set{left->GetUnitId(), right->GetUnitId(), bottom->GetUnitId(), top->GetUnitId()}));
    }

    // ZoneApp 이 부르는 ConfigureZone 이 월드(zones.csv 전체)를 띠까지 이어 주는가. 3x2 격자(한 변 200)의 아래 가운데 존이다.
    // 월드는 ZoneApp 과 같은 WorldOfAllZones::From(전역 GameData) 로만 만들 수 있어, 맡은 존 목록으로 만드는 배선은 컴파일되지 않는다.
    static_assert(!std::is_constructible_v<WorldOfAllZones, WorldBounds>);
    static_assert(!std::is_constructible_v<WorldOfAllZones, std::span<const ZoneDef>>);

    class ConfigureZoneTest : public GhostTest
    {
    protected:
        ConfigureZoneTest()
            : GhostTest(ZoneDef{Common::ZoneId{1}, 200.0f, 400.0f, 0.0f, 200.0f})
        {
            GameData::LoadFromText("id,column,row,size\n"
                                   "4,0,0,200\n5,1,0,200\n6,2,0,200\n"
                                   "2,0,1,200\n1,1,1,200\n3,2,1,200\n",
                                   "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n1,40,20,8,25,4,1200,4,3,\n",
                                   "zone,monster,count\n", TestSupport::kTestClassesCsv, TestSupport::kTestSkillsCsv);
        }

        void TearDown() override { GameData::Unload(); }
    };

    TEST_F(ConfigureZoneTest, WorldOfAllZonesReachesTheGhostBand)
    {
        ZoneConfig config;
        config.limits.maxMoveStep = 77.0f;
        config.zones = {*GetGameData().Get<ZoneDef>(Common::ZoneId{1})};   // 이 프로세스는 존 1 만 맡아도 월드는 격자 전체다
        ConfigureZone(_zone, config, WorldOfAllZones::From(GetGameData()));

        const auto& world = _zone.GetLimits().world;
        EXPECT_FLOAT_EQ(world.xMin, 0.0f);
        EXPECT_FLOAT_EQ(world.xMax, 600.0f);
        EXPECT_FLOAT_EQ(world.yMin, 0.0f);
        EXPECT_FLOAT_EQ(world.yMax, 400.0f);
        EXPECT_FLOAT_EQ(_zone.GetLimits().maxMoveStep, 77.0f) << "설정 값은 그대로 들어간다";

        const auto left = AddPlayer(1, 210.0f, 100.0f);
        const auto right = AddPlayer(2, 390.0f, 100.0f);
        static_cast<void>(AddPlayer(3, 300.0f, 10.0f));   // y 0 쪽 변은 월드 끝
        const auto inward = AddPlayer(4, 300.0f, 190.0f);
        Tick();

        EXPECT_EQ(CarriedUnits(_zone.BuildGhostSync(0)), (std::set{left->GetUnitId(), right->GetUnitId(), inward->GetUnitId()}));
    }

    TEST_F(GhostSendTest, EmptyBandStillSendsOneChunk)
    {
        static_cast<void>(AddPlayer(1, 100.0f, 100.0f));
        Tick();
        const auto chunks = _zone.BuildGhostSync(0);
        ASSERT_EQ(chunks.size(), 1u) << "받는 존은 빈 조각을 보고 고스트를 지운다";
        EXPECT_TRUE(chunks.front().units.empty());
        EXPECT_TRUE(chunks.front().last);
    }

    // 고를 것이 없어도 조각 머리는 그대로 간다.
    TEST(GhostFilterTest, WorldKeepsOnlyWhatTheTargetZoneCanSee)
    {
        Common::Z2WGhostSync sync{.zoneId = Common::ZoneId{1}, .channel = Common::kFirstChannel, .tickSeq = 7,
                                  .sentAtUs = 99, .last = true};
        const auto at = [](const int64_t id, const float x)
        {
            return Common::GhostState{Common::UnitAppearInfo{UnitId{id}, Common::EUnitKind::Player, 0, Common::Position{x, 50.0f}, 1, 1}};
        };
        sync.units = {at(1, 60.0f), at(2, 49.0f), at(3, 10.0f)};
        sync.events = {Common::GhostEvent{UnitId{1}, Common::Position{60.0f, 50.0f}}, Common::GhostEvent{UnitId{3}, Common::Position{10.0f, 50.0f}}};

        // 오른쪽 존(x 100~200)은 x 50 부터 본다.
        const auto right = Common::FilterGhostSyncFor(sync, Common::ZoneRect{100.0f, 200.0f, 0.0f, 100.0f}, Common::ZoneId{2});
        ASSERT_EQ(right.units.size(), 1u);
        EXPECT_EQ(right.units.front().unit.unitId, UnitId{1});
        ASSERT_EQ(right.events.size(), 1u);
        EXPECT_EQ(right.events.front().subject, UnitId{1});
        EXPECT_EQ(right.tickSeq, 7u);
        EXPECT_EQ(right.sentAtUs, 99);

        const auto farAway = Common::FilterGhostSyncFor(sync, Common::ZoneRect{300.0f, 400.0f, 0.0f, 100.0f}, Common::ZoneId{4});
        EXPECT_TRUE(farAway.units.empty());
        EXPECT_TRUE(farAway.last) << "빈 조각도 마지막 표시는 그대로";
    }
}
