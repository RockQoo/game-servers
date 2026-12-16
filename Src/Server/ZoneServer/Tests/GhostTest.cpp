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
        std::vector<Common::UnitAppearInfo> appearedInfos;
        std::vector<UnitId> disappearedIds;
        std::vector<Common::UnitMove> moves;
        std::vector<Common::Z2CAttackNotify> attacks;
        std::vector<Common::Z2CRespawnNotify> respawns;
        std::vector<Common::Z2CLevelUpNotify> levelUps;
        std::vector<Common::Z2CBotStateNotify> botStates;
        // 받은 순서대로 (유닛, 출현이면 true)
        std::vector<std::pair<UnitId, bool>> visibilityChanges;
        // 받은 모든 통지의 번호(받은 순서대로)
        std::vector<PacketId> packets;

        [[nodiscard]] bool IsVisibleAtEnd(const int64_t id) const
        {
            bool isVisible = false;
            for (const auto& [unitId, appear] : visibilityChanges)
            {
                if (unitId == UnitId{id})
                {
                    isVisible = appear;
                }
            }
            return isVisible;
        }

        [[nodiscard]] bool HasSeen(const int64_t id) const
        {
            return std::ranges::any_of(appearedInfos, [id](const auto& info) { return info.unitId == UnitId{id}; });
        }
        [[nodiscard]] const Common::UnitAppearInfo* LastAppearOf(const int64_t id) const
        {
            const auto found = std::ranges::find_last_if(appearedInfos, [id](const auto& info)
            {
                return info.unitId == UnitId{id};
            });
            return found.empty() ? nullptr : &found.front();
        }
        [[nodiscard]] bool HasLost(const int64_t id) const { return std::ranges::contains(disappearedIds, UnitId{id}); }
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
                                                  const std::vector<byte>& payloadBytes)
            {
                for (const auto target : targets)
                {
                    Record(_receivers[target], packetId, payloadBytes);
                }
            });
        }

        static void Record(Received& to, const PacketId packetId, const std::vector<byte>& payloadBytes)
        {
            to.packets.push_back(packetId);
            switch (packetId)
            {
            case PacketId::Z2CUnitAppear:
            {
                Common::Z2CUnitAppear packet{};
                ASSERT_TRUE(Common::TryFromBytes(packet, payloadBytes));
                to.appearedInfos.append_range(packet.units);
                for (const auto& info : packet.units)
                {
                    to.visibilityChanges.emplace_back(info.unitId, true);
                }
                break;
            }
            case PacketId::Z2CUnitDisappear:
            {
                Common::Z2CUnitDisappear packet{};
                ASSERT_TRUE(Common::TryFromBytes(packet, payloadBytes));
                to.disappearedIds.append_range(packet.unitIds);
                for (const auto unitId : packet.unitIds)
                {
                    to.visibilityChanges.emplace_back(unitId, false);
                }
                break;
            }
            case PacketId::Z2CMoveNotify:
            {
                Common::Z2CMoveNotify packet{};
                ASSERT_TRUE(Common::TryFromBytes(packet, payloadBytes));
                to.moves.append_range(packet.moves);
                break;
            }
            case PacketId::Z2CAttackNotify:
            {
                Common::Z2CAttackNotify packet{};
                ASSERT_TRUE(Common::TryFromBytes(packet, payloadBytes));
                to.attacks.push_back(packet);
                break;
            }
            case PacketId::Z2CRespawnNotify:
            {
                Common::Z2CRespawnNotify packet{};
                ASSERT_TRUE(Common::TryFromBytes(packet, payloadBytes));
                to.respawns.push_back(packet);
                break;
            }
            case PacketId::Z2CLevelUpNotify:
            {
                Common::Z2CLevelUpNotify packet{};
                ASSERT_TRUE(Common::TryFromBytes(packet, payloadBytes));
                to.levelUps.push_back(packet);
                break;
            }
            case PacketId::Z2CBotStateNotify:
            {
                Common::Z2CBotStateNotify packet{};
                ASSERT_TRUE(Common::TryFromBytes(packet, payloadBytes));
                to.botStates.push_back(packet);
                break;
            }
            default:
                break;
            }
        }

        [[nodiscard]] Player::SPtr AddPlayer(const int64_t id, const float x, const float y,
                                                        const Common::LevelInfo level = Common::kStartLevel)
        {
            auto player = TestSupport::MakePlayer(_worldLink, Core::SessionId{static_cast<uint64_t>(id)},
                                                  Common::PlayerId{id}, _zone.GetZoneId(), x, y,
                                                  TestSupport::kTestClassSpec, {.level = level});
            (void)_zone.Units().TryAddUnit(player);
            return player;
        }

        [[nodiscard]] static Common::GhostState State(const int64_t id, const Common::EUnitKind kind, const float x,
                                                      const float y, const bool isHandingOff = false)
        {
            return Common::GhostState{Common::UnitAppearInfo{UnitId{id}, kind, 0, Common::Position{x, y}, 50, 100},
                                      isHandingOff};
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

        [[nodiscard]] Received& Of(const Player::SPtr& player)
        {
            return _receivers[player->GetClientSessionId()];
        }

        void Forget() { _receivers.clear(); }

        Core::SessionHolder _worldLink;
        Zone _zone;
        std::map<Core::SessionId, Received> _receivers;
        uint64_t _leftTick{};
    };

    TEST_F(GhostTest, NeighbourUnitAppearsMovesAndDisappearsForPlayersNearTheBoundary)
    {
        // 칸 2 -- 고스트(칸 1)와 Near
        const auto nearWatcher = AddPlayer(1, 110.0f, 50.0f);
        // 칸 5 -- 고스트와 칸 4 차이, 안 보인다
        const auto away = AddPlayer(2, 190.0f, 50.0f);
        Tick();
        Forget();

        Sync({State(kMonster, Common::EUnitKind::Monster, 90.0f, 50.0f)});
        Tick();
        ASSERT_TRUE(Of(nearWatcher).HasSeen(kMonster)) << "경계 너머 몬스터가 보인다";
        EXPECT_EQ(Of(nearWatcher).appearedInfos.front().kind, Common::EUnitKind::Monster) << "고스트도 원래 종류로 보인다";
        EXPECT_FALSE(Of(away).HasSeen(kMonster)) << "5x5 밖이면 고스트도 안 보인다";
        EXPECT_TRUE(_zone.IsGhost(UnitId{kMonster}));
        EXPECT_EQ(_zone.Units().FindUnit(UnitId{kMonster}), nullptr) << "고스트는 컨테이너에 없다(공격·줍기 대상이 아니다)";

        Sync({State(kMonster, Common::EUnitKind::Monster, 85.0f, 50.0f)});
        Tick();
        EXPECT_EQ(Of(nearWatcher).MovesOf(kMonster), (std::vector<float>{85.0f})) << "옆 존의 이동이 Near 로 틱마다 온다";

        Sync({});
        Tick();
        EXPECT_TRUE(Of(nearWatcher).HasLost(kMonster)) << "조각에서 빠지면(띠를 떠나면) 사라진다";
        EXPECT_FALSE(_zone.IsGhost(UnitId{kMonster}));
    }

    TEST_F(GhostTest, HandingOffGhostIsSwappedForTheRealPlayerWithoutFlicker)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        Sync({State(7, Common::EUnitKind::Player, 98.0f, 50.0f, true)});
        Tick();
        ASSERT_TRUE(Of(watcher).HasSeen(7));
        Forget();

        // 떠나는 존이 그 사람을 지웠다. 진짜 입장은 아직
        Sync({});
        Tick();
        EXPECT_FALSE(Of(watcher).HasLost(7)) << "존 이동 중이던 고스트는 남겨 둔다";

        const auto arrived = AddPlayer(7, 101.0f, 50.0f);
        Tick();
        EXPECT_FALSE(Of(watcher).HasLost(7)) << "고스트 자리에 진짜를 끼운다";
        // 클라이언트는 이미 있는 유닛의 출현을 상태 갱신으로 처리하므로 진짜의 지금 상태를 출현으로 다시 보낸다.
        ASSERT_TRUE(Of(watcher).HasSeen(7));
        const auto real = arrived->Describe();
        EXPECT_EQ(Of(watcher).appearedInfos.back().position.x, 101.0f);
        EXPECT_EQ(Of(watcher).appearedInfos.back().hp, real.hp);
        EXPECT_EQ(Of(watcher).appearedInfos.back().maxHp, real.maxHp);
        EXPECT_FALSE(_zone.IsGhost(UnitId{7}));
        EXPECT_TRUE(Of(arrived).HasSeen(1)) << "들어온 사람은 둘레 전원을 다시 받는다";
        EXPECT_EQ(Of(watcher).MovesOf(7), (std::vector<float>{})) << "끼운 틱엔 움직임이 없다";

        // 떠난 존 조각에 아직 실려 와도
        Sync({State(7, Common::EUnitKind::Player, 98.0f, 50.0f, true)});
        Tick();
        EXPECT_FALSE(_zone.IsGhost(UnitId{7})) << "이 존의 진짜 유닛이 이긴다";
    }

    // 칸: x 50 부터 25 씩(칸 1 = 75~100, 칸 2 = 100~125, 칸 3 = 125~150, 칸 4 = 150~175, 칸 5 = 175~200). 5x5 = 칸 거리 2 까지.
    // 고스트 자리에 끼운 진짜가 고스트의 옛 칸에 남으면 새 칸 기준으로 보여야 할 사람이 못 본다.
    TEST_F(GhostTest, SwappedInPlayerTakesItsOwnCellOnTheSameTick)
    {
        // 칸 4 -- 칸 1(고스트) 과 거리 3, 칸 2(진짜) 와 거리 2
        const auto farWatcher = AddPlayer(1, 160.0f, 50.0f);
        Sync({State(7, Common::EUnitKind::Player, 98.0f, 50.0f, true)});
        Tick();
        ASSERT_FALSE(Of(farWatcher).HasSeen(7)) << "전제: 칸 1 의 고스트는 안 보인다";
        Sync({});
        Tick();

        const auto arrived = AddPlayer(7, 101.0f, 50.0f);
        Tick();
        EXPECT_TRUE(Of(farWatcher).IsVisibleAtEnd(7)) << "끼운 틱에 진짜 자리(칸 2) 기준으로 보인다";
        EXPECT_TRUE(Of(arrived).IsVisibleAtEnd(1)) << "들어온 사람도 칸 2 기준으로 본다";
        Tick();
        EXPECT_TRUE(Of(farWatcher).IsVisibleAtEnd(7)) << "다음 틱에도 그대로";
    }

    // 같은 틱에 위치를 확정하고 존 이동으로 떠나면, 고스트는 마지막 위치의 칸에 있어야 한다.
    TEST_F(GhostTest, PlayerLeavingRightAfterAMoveBecomesAGhostAtTheMovedCell)
    {
        // 칸 5 -- 칸 3 과 거리 2, 칸 2 와 거리 3
        const auto farWatcher = AddPlayer(1, 180.0f, 50.0f);
        // 칸 3
        const auto leaver = AddPlayer(5, 126.0f, 50.0f);
        Tick();
        ASSERT_TRUE(Of(farWatcher).HasSeen(5)) << "전제: 칸 3 에선 보인다";
        Forget();

        // 칸 2 로, 이 틱 유닛 틱이 확정한다
        leaver->Get<MoveComponent>().WLock()->RequestMove(124.0f, 50.0f);
        leaver->PrepareLeave(Common::ELeaveReason::Handoff);
        // 순회 스냅샷엔 남아 이 틱에 확정되고 끝에서 빠진다
        _zone.Units().TryRemoveUnit(leaver->GetUnitId());
        Tick();
        ASSERT_EQ(leaver->GetPosition().x, 124.0f) << "전제: 떠나기 전 틱에 이동이 확정됐다";
        EXPECT_TRUE(_zone.IsGhost(UnitId{5}));
        EXPECT_TRUE(Of(farWatcher).HasLost(5)) << "고스트가 칸 2 로 옮겨 5x5 밖이 된다";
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
        EXPECT_FALSE(Of(watcher).HasLost(7));
        Tick();
        EXPECT_TRUE(Of(watcher).HasLost(7)) << "아무도 이어받지 않으면 1초 뒤 사라진다";
    }

    TEST_F(GhostTest, PlayerLeavingAcrossTheBoundaryBecomesAGhost)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        const auto leaver = AddPlayer(5, 101.0f, 50.0f);
        Tick();
        Forget();

        // 경계를 넘은 자리에서
        leaver->Get<MoveComponent>().WLock()->Teleport(96.0f, 50.0f);
        leaver->PrepareLeave(Common::ELeaveReason::Handoff);
        _zone.Units().TryRemoveUnit(leaver->GetUnitId());
        Tick();
        EXPECT_FALSE(Of(watcher).HasLost(5)) << "사라지지 않고 고스트로 남는다";
        EXPECT_TRUE(_zone.IsGhost(UnitId{5}));

        Sync({State(5, Common::EUnitKind::Player, 94.0f, 50.0f)});
        Tick();
        EXPECT_EQ(Of(watcher).MovesOf(5).back(), 94.0f) << "옆 존 조각이 이어받아 계속 움직인다";
        for (uint32_t tick = 0; tick < Zone::kGhostLingerTicks + 1; ++tick)
        {
            Sync({State(5, Common::EUnitKind::Player, 94.0f, 50.0f)});
            Tick();
        }
        EXPECT_FALSE(Of(watcher).HasLost(5)) << "이어받은 고스트는 남겨 둔 시간이 지나도 그대로다";
    }

    // 함정: 경계 너머로 가는 이동은 틱이 확정하지 않아(취소 + 신고) 위치가 존 안에 남는다. 위치가 아니라 퇴장 이유로 고스트를 남겨야 한다.
    TEST_F(GhostTest, PlayerLeavingThroughTheRealCrossingFlowBecomesAGhost)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        const auto leaver = AddPlayer(5, 101.0f, 50.0f);
        Tick();
        Forget();

        // 경계 너머로 걷는다
        leaver->Get<MoveComponent>().WLock()->RequestMove(96.0f, 50.0f);
        // 틱이 경계 넘음을 신고한다
        Tick();
        EXPECT_EQ(_zone.TakeCrossings().size(), 1u);
        leaver->PrepareLeave(Common::ELeaveReason::Handoff);
        _zone.Units().TryRemoveUnit(leaver->GetUnitId());
        Tick();
        EXPECT_FALSE(Of(watcher).HasLost(5)) << "존 이동으로 떠난 사람은 사라지지 않고 고스트로 남는다";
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
        _zone.Units().TryRemoveUnit(leaver->GetUnitId());
        Tick();
        EXPECT_TRUE(Of(watcher).HasLost(5));
        EXPECT_FALSE(_zone.IsGhost(UnitId{5}));
    }

    TEST_F(GhostTest, PlayerLeavingInsideTheZoneJustDisappears)
    {
        const auto watcher = AddPlayer(1, 110.0f, 50.0f);
        const auto leaver = AddPlayer(5, 120.0f, 50.0f);
        Tick();
        Forget();

        leaver->PrepareLeave(Common::ELeaveReason::Disconnect);
        _zone.Units().TryRemoveUnit(leaver->GetUnitId());
        Tick();
        EXPECT_TRUE(Of(watcher).HasLost(5));
        EXPECT_FALSE(_zone.IsGhost(UnitId{5}));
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
        EXPECT_FALSE(Of(watcher).HasLost(kMonster));

        Tick();
        EXPECT_FALSE(_zone.IsGhost(UnitId{kMonster})) << "조각이 끊긴 원본의 고스트는 지운다";
        EXPECT_TRUE(Of(watcher).HasLost(kMonster));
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
        EXPECT_FALSE(Of(watcher).HasLost(kMonster));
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
        ASSERT_TRUE(Common::TryFromBytes(carried, chunk.events.front().payload));
        EXPECT_EQ(carried.zoneId, Common::ZoneId{1}) << "고스트로 넘기는 공격 통지도 판정한 존 번호를 싣는다";
        EXPECT_TRUE(_zone.BuildGhostSync(0).front().events.empty()) << "보낸 통지는 비운다";
    }

    [[nodiscard]] std::set<UnitId> CarriedUnits(const std::vector<Common::Z2WGhostSync>& chunks)
    {
        return chunks
            | std::views::transform([](const auto& chunk) { return std::views::all(chunk.units); })
            | std::views::join
            | std::views::transform([](const auto& state) { return state.unit.unitId; })
            | std::ranges::to<std::set>();
    }

    // ZoneApp 이 부르는 ConfigureZone 이 월드(zones.csv 전체)를 띠까지 이어 주는가. 3x2 격자(한 변 200)의 아래 가운데 존이다.
    // 월드는 ZoneApp 과 같은 WorldOfAllZones::From(전역 GameData) 로만 만들 수 있어, 맡은 존 목록으로 만드는 배선은 컴파일되지 않는다.
    static_assert(!std::is_constructible_v<WorldOfAllZones, WorldBounds>);
    static_assert(!std::is_constructible_v<WorldOfAllZones, std::span<const ZoneDef>>);

    // 고를 것이 없어도 조각 머리는 그대로 간다.
    TEST(GhostFilterTest, WorldKeepsOnlyWhatTheTargetZoneCanSee)
    {
        Common::Z2WGhostSync sync{.zoneId = Common::ZoneId{1}, .channel = Common::kFirstChannel, .tickSeq = 7,
                                  .sentAtUs = 99, .last = true};
        const auto at = [](const int64_t id, const float x)
        {
            return Common::GhostState{
                Common::UnitAppearInfo{UnitId{id}, Common::EUnitKind::Player, 0, Common::Position{x, 50.0f}, 1, 1}};
        };
        sync.units = {at(1, 60.0f), at(2, 49.0f), at(3, 10.0f)};
        sync.events = {Common::GhostEvent{UnitId{1}, Common::Position{60.0f, 50.0f}},
                       Common::GhostEvent{UnitId{3}, Common::Position{10.0f, 50.0f}}};

        // 오른쪽 존(x 100~200)은 x 50 부터 본다.
        const auto right = Common::FilterGhostSyncFor(sync, Common::ZoneRect{100.0f, 200.0f, 0.0f, 100.0f},
                                                      Common::ZoneId{2});
        ASSERT_EQ(right.units.size(), 1u);
        EXPECT_EQ(right.units.front().unit.unitId, UnitId{1});
        ASSERT_EQ(right.events.size(), 1u);
        EXPECT_EQ(right.events.front().subject, UnitId{1});
        EXPECT_EQ(right.tickSeq, 7u);
        EXPECT_EQ(right.sentAtUs, 99);

        const auto farAway = Common::FilterGhostSyncFor(sync, Common::ZoneRect{300.0f, 400.0f, 0.0f, 100.0f},
                                                        Common::ZoneId{4});
        EXPECT_TRUE(farAway.units.empty());
        EXPECT_TRUE(farAway.last) << "빈 조각도 마지막 표시는 그대로";
    }
}
