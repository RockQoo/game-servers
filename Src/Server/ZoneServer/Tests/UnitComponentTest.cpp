#include <gtest/gtest.h>

#include "TestClasses.h"

#include <map>

#include "Monster/Monster.h"
#include "Player/Player.h"
#include "Player/PlayerContext.h"
#include "Unit/MoveComponent.h"
#include "Unit/UnitComponent.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Network/SessionHolder.h"

// 유닛 컴포넌트 틀(칸, 틱 방식)과 이동 컴포넌트. 이동은 플레이어가 보내는 패킷 바이트를 같은 디스패처로 넣어 본다.
namespace
{
    using namespace std::chrono_literals;

    // 틱 방식마다 틀이 어느 함수를 부르는지만 센다. 칸 번호는 아무거나(이 테스트는 칸 하나만 직접 돌린다).
    template <ETickMode TMode>
    struct CountingComponent
    {
        static constexpr EUnitComponent kSlot = EUnitComponent::Move;
        static constexpr ETickMode kTickMode = TMode;

        void OnTick(Unit& /*owner*/, const UnitTickContext& /*context*/) { ++writeTicks; }
        void OnTick(Unit& /*owner*/, const UnitTickContext& /*context*/) const { ++readTicks; }

        static void Tick(Core::RwLocked<CountingComponent>& self, Unit& /*owner*/, const UnitTickContext& /*context*/)
        {
            ++self.WLock()->selfTicks;
        }

        mutable int32_t readTicks{};
        int32_t writeTicks{};
        int32_t selfTicks{};
    };

    class UnitComponentTest : public ::testing::Test
    {
    protected:
        [[nodiscard]] std::shared_ptr<Player> AddPlayer(const int64_t id, const float x, const float y)
        {
            auto player = std::make_shared<Player>(_worldLink, Core::SessionId{static_cast<uint64_t>(id)},
                                                   Common::PlayerId{id}, Common::ZoneId{1}, x, y,
                                                   std::make_shared<MailModel::RwLocked>(std::vector<Common::MailInfo>{}),
                                                   std::vector<Common::CurrencyInfo>{}, std::vector<Common::ItemInfo>{},
                                                   TestSupport::kTestClassSpec, TestSupport::TestLevel());
            _zone.Units().AddUnit(player);
            return player;
        }

        void SendMove(Player& player, const float x, const float y)
        {
            const auto payload = Common::ToBytes(Common::C2ZMove{Common::Position{x, y}});
            _dispatcher.Dispatch(PacketId::C2ZMove, PlayerContext{player, _zone, PacketId::C2ZMove, payload}, payload);
        }

        void Tick() { _zone.Tick(UnitTickContext{0, 0.1f, std::chrono::steady_clock::now(), &_zone}); }

        void SetUp() override { MoveComponent::RegisterHandlers(_dispatcher); }

        Core::SessionHolder _worldLink;
        Zone _zone{ZoneDef{Common::ZoneId{1}, 0.0f, 100.0f, 0.0f, 100.0f}, _worldLink};
        PlayerPacketDispatcher _dispatcher;
    };

    template <ETickMode TMode>
    [[nodiscard]] CountingComponent<TMode> TickOnce(Unit& owner)
    {
        UnitComponentSlot<CountingComponent<TMode>> slot;
        slot.Tick(owner, UnitTickContext{});
        return *slot.Get().RLock();
    }

    TEST_F(UnitComponentTest, EachTickModeCallsItsOwnEntryPoint)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);

        const auto none = TickOnce<ETickMode::None>(*player);
        EXPECT_EQ(none.readTicks + none.writeTicks + none.selfTicks, 0) << "틱 없는 칸은 아무것도 부르지 않는다";

        const auto read = TickOnce<ETickMode::Read>(*player);
        EXPECT_EQ(read.readTicks, 1);
        EXPECT_EQ(read.writeTicks, 0);

        const auto write = TickOnce<ETickMode::Write>(*player);
        EXPECT_EQ(write.writeTicks, 1);
        EXPECT_EQ(write.readTicks, 0);

        const auto self = TickOnce<ETickMode::Self>(*player);
        EXPECT_EQ(self.selfTicks, 1);
        EXPECT_EQ(self.readTicks + self.writeTicks, 0);
    }

    TEST_F(UnitComponentTest, EveryUnitHasAMoveSlotAtItsStartPosition)
    {
        const auto player = AddPlayer(1, 12.0f, 34.0f);

        ASSERT_NE(player->Find<MoveComponent>(), nullptr);
        EXPECT_FLOAT_EQ(player->GetPosition().x, 12.0f);
        EXPECT_FLOAT_EQ(player->GetPosition().y, 34.0f);
    }

    TEST_F(UnitComponentTest, EachUnitKindFillsItsOwnSlots)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const Monster monster(Common::UnitId{100}, Common::ZoneId{1}, Common::Position{50.0f, 50.0f});

        EXPECT_NE(player->Find<CombatComponent>(), nullptr);
        EXPECT_EQ(player->Find<MonsterAiComponent>(), nullptr) << "플레이어는 AI 칸이 비어 있다";

        EXPECT_NE(monster.Find<MoveComponent>(), nullptr);
        EXPECT_NE(monster.Find<CombatComponent>(), nullptr);
        EXPECT_NE(monster.Find<MonsterAiComponent>(), nullptr);
        EXPECT_EQ(monster.Get<CombatComponent>()->GetHp(), kMonsterSpec.maxHp);
    }

    TEST_F(UnitComponentTest, MoveIsRecordedByThePacketAndAppliedOnTheNextTick)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        Tick();   // 편입

        SendMove(*player, 20.0f, 10.0f);
        EXPECT_FLOAT_EQ(player->GetPosition().x, 10.0f) << "패킷은 요청만 기록한다";
        EXPECT_TRUE(player->Get<MoveComponent>()->HasRequest());

        Tick();
        EXPECT_FLOAT_EQ(player->GetPosition().x, 20.0f);
        EXPECT_FALSE(player->Get<MoveComponent>()->HasRequest());
    }

    // 한 틱에 이동 입력이 여러 번 와도 통지는 틱 끝에 받는 사람마다 한 통이고, 그 틱의 마지막 위치 하나만 싣는다.
    // 움직인 사람도 자기 이동 확인을 같은 통지로 받는다. 입력을 받을 때는 아무것도 나가지 않는다.
    TEST_F(UnitComponentTest, MovesAreNotifiedOncePerTickPerReceiverWithTheLastPosition)
    {
        const auto mover = AddPlayer(1, 10.0f, 10.0f);
        const auto watcher = AddPlayer(2, 15.0f, 10.0f);
        Tick();   // 편입(출현 통지)

        std::vector<std::pair<Core::SessionId, Common::Z2CMoveNotify>> moveNotifies;
        _zone.SetFanoutObserverForTest([&](const std::vector<Core::SessionId>& targets, const PacketId packetId,
                                          const std::vector<byte>& payload)
        {
            if (packetId != PacketId::Z2CMoveNotify)
            {
                return;
            }
            for (const auto target : targets)
            {
                Common::Z2CMoveNotify notify{};
                ASSERT_TRUE(Common::FromBytes(notify, payload));
                moveNotifies.emplace_back(target, std::move(notify));
            }
        });

        SendMove(*mover, 11.0f, 10.0f);
        SendMove(*mover, 12.0f, 10.0f);
        SendMove(*mover, 13.0f, 10.0f);
        EXPECT_TRUE(moveNotifies.empty()) << "입력마다 보내지 않는다";

        Tick();
        ASSERT_EQ(moveNotifies.size(), 2u) << "받는 사람(움직인 사람, 보는 사람)마다 한 통";
        for (const auto& [session, notify] : moveNotifies)
        {
            ASSERT_EQ(notify.moves.size(), 1u) << "session " << session;
            EXPECT_EQ(notify.moves[0].unitId, mover->GetUnitId());
            EXPECT_FLOAT_EQ(notify.moves[0].position.x, 13.0f) << "그 틱의 마지막 요청";
        }
        EXPECT_TRUE(std::ranges::any_of(moveNotifies, [&](const auto& sent) { return sent.first == watcher->GetClientSessionId(); }));

        moveNotifies.clear();
        Tick();
        EXPECT_TRUE(moveNotifies.empty()) << "움직이지 않은 틱엔 이동 통지가 없다";
    }

    // Near(3x3)는 틱마다, Far(5x5 테두리)는 Far 틱(4틱마다)에 그 사이 마지막 위치 하나만 받는다. 멈춘 뒤에도 마지막 위치는 간다.
    TEST_F(UnitComponentTest, FarObserversGetTheLastPositionOnlyOnFarTicks)
    {
        const auto mover = AddPlayer(1, 10.0f, 10.0f);   // 칸 (0,0)
        const auto nearWatcher = AddPlayer(2, 15.0f, 10.0f);   // 같은 칸 -> Near
        const auto farWatcher = AddPlayer(3, 60.0f, 10.0f);   // 칸 (2,0) -> Far
        Tick();   // 편입. 첫 틱(0번)이 Far 틱이고 다음 Far 틱은 4번

        std::map<Core::SessionId, std::vector<float>> movesOfMover;
        _zone.SetFanoutObserverForTest([&](const std::vector<Core::SessionId>& targets, const PacketId packetId,
                                          const std::vector<byte>& payload)
        {
            if (packetId != PacketId::Z2CMoveNotify)
            {
                return;
            }
            Common::Z2CMoveNotify notify{};
            ASSERT_TRUE(Common::FromBytes(notify, payload));
            for (const auto target : targets)
            {
                for (const auto& move : notify.moves | std::views::filter([&](const auto& m) { return m.unitId == mover->GetUnitId(); }))
                {
                    movesOfMover[target].push_back(move.position.x);
                }
            }
        });

        for (const auto x : {11.0f, 12.0f, 13.0f})   // 틱 1, 2, 3
        {
            SendMove(*mover, x, 10.0f);
            Tick();
        }
        EXPECT_EQ(movesOfMover[nearWatcher->GetClientSessionId()], (std::vector<float>{11.0f, 12.0f, 13.0f})) << "Near 는 틱마다";
        EXPECT_TRUE(movesOfMover[farWatcher->GetClientSessionId()].empty()) << "Far 틱 전";

        Tick();   // 틱 4: 움직이지 않았지만 Far 틱
        EXPECT_EQ(movesOfMover[farWatcher->GetClientSessionId()], (std::vector<float>{13.0f})) << "그 사이 마지막 위치 하나";
        EXPECT_EQ(movesOfMover[nearWatcher->GetClientSessionId()].size(), 3u) << "Near 에는 움직인 틱에만";

        for (const auto tick : std::views::iota(5, 9))
        {
            Tick();
            EXPECT_EQ(movesOfMover[farWatcher->GetClientSessionId()].size(), 1u) << "틱 " << tick << ": 안 움직였으면 Far 틱에도 없다";
        }
    }

    TEST_F(UnitComponentTest, MoveOutsideTheZoneIsReportedOnceAndNotApplied)
    {
        const auto player = AddPlayer(1, 95.0f, 10.0f);
        Tick();

        SendMove(*player, 105.0f, 10.0f);
        Tick();

        EXPECT_FLOAT_EQ(player->GetPosition().x, 95.0f) << "위치 확정은 새 존이 한다";
        EXPECT_TRUE(player->IsCrossingZone());
        const auto crossings = _zone.TakeCrossings();
        ASSERT_EQ(crossings.size(), 1u);
        EXPECT_EQ(crossings.front().unitId, player->GetUnitId());
        EXPECT_FLOAT_EQ(crossings.front().x, 105.0f);
    }

    TEST_F(UnitComponentTest, NonFiniteOrTooFarMoveIsDropped)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);

        SendMove(*player, std::numeric_limits<float>::quiet_NaN(), 10.0f);
        SendMove(*player, 10.0f + 100.1f, 10.0f);
        EXPECT_FALSE(player->Get<MoveComponent>()->HasRequest());
    }
}
