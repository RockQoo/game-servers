#pragma once

#include <gtest/gtest.h>

#include "TestClasses.h"
#include "TestPlayer.h"

#include "Monster/Monster.h"
#include "Player/Player.h"
#include "Unit/CombatComponent.h"
#include "Unit/MoveComponent.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Network/SessionHolder.h"

// 존 하나에 플레이어·몬스터를 세우고 둘레에 나간 Z2CSkillNotify 를 모으는 시전 판정 틀(SkillTest·SkillShapeTest).
namespace TestSupport
{
    // 과녁: 곁의 사람을 쫓아가 때리면 위치·통지가 섞인다.
    [[nodiscard]] inline MonsterSpec DummySpec()
    {
        MonsterSpec spec = kMonsterSpec;
        spec.ai = EMonsterAi::Dummy;
        return spec;
    }

    class SkillZoneTest : public ::testing::Test
    {
    protected:
        SkillZoneTest()
        {
            _zone.SetFanoutObserverForTest([this](const std::vector<Core::SessionId>& targets, const PacketId packetId,
                                                  const std::vector<byte>& payloadBytes)
            {
                if (packetId != PacketId::Z2CSkillNotify)
                {
                    return;
                }
                Common::Z2CSkillNotify notify{};
                ASSERT_TRUE(Common::TryFromBytes(notify, payloadBytes));
                _notifies.push_back(notify);
                _notifiedSessions.push_back(targets);
                if (_onSkillNotify)
                {
                    _onSkillNotify(notify);
                }
            });
        }

        [[nodiscard]] Player::SPtr AddPlayer(const int64_t id, const float x, const float y, const ClassSpec& classSpec)
        {
            auto player = MakePlayer(_worldLink, Core::SessionId{static_cast<uint64_t>(id)}, Common::PlayerId{id},
                                     Common::ZoneId{1}, x, y, classSpec);
            (void)_zone.Units().TryAddUnit(player);
            return player;
        }

        [[nodiscard]] Monster::SPtr AddMonster(const int64_t id, const float x, const float y,
                                               const MonsterSpec& spec = DummySpec())
        {
            auto monster =
                std::make_shared<Monster>(Common::UnitId{id}, Common::ZoneId{1}, Common::Position{x, y}, spec);
            (void)_zone.Units().TryAddUnit(monster);
            return monster;
        }

        // 범위 대상 찾기는 시전자 Near(격자)를 보므로 먼저 편입한다.
        void Settle() { _zone.Tick(UnitTickContext{0, 0.05f, _start, &_zone}); }

        [[nodiscard]] static int32_t HpOf(const Unit& unit) { return unit.Get<CombatComponent>()->GetHp(); }
        [[nodiscard]] static bool IsCasting(const Unit& unit)
        {
            return unit.Get<CombatComponent>()->GetStateView().isCasting;
        }

        Core::SessionHolder _worldLink;
        Zone _zone{ZoneDef{Common::ZoneId{1}, 0.0f, 100.0f, 0.0f, 100.0f}, _worldLink};
        std::chrono::steady_clock::time_point _start{std::chrono::steady_clock::now()};
        std::vector<Common::Z2CSkillNotify> _notifies;
        std::vector<std::vector<Core::SessionId>> _notifiedSessions;
        // 통지가 팬아웃되는 그 순간에 본다(큐 상태 확인)
        std::function<void(const Common::Z2CSkillNotify&)> _onSkillNotify;
    };

    [[nodiscard]] inline Common::SkillSpec WithHits(Common::SkillSpec spec,
                                                    const std::initializer_list<int32_t> hitTimesMs)
    {
        std::ranges::copy(hitTimesMs, spec.hitTimesMs.begin());
        spec.hitCount = static_cast<uint8_t>(hitTimesMs.size());
        return spec;
    }
}
