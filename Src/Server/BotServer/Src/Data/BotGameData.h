#pragma once

#include "Server/Common/Gen/Character.h"
#include "Server/Common/Gen/ClientZone.h"
#include "Server/Common/Gen/Ids.h"
#include "Server/Common/Src/Combat.h"

namespace Core
{
    class CsvFile;
}

// 봇이 판단에 쓰는 데이터. ZoneServer 의 GameData 를 include 하면 서버끼리 include 가 되므로(GameData 가 Zone 헤더를 문다)
// 클라이언트·StressBot 처럼 같은 csv(Shared/Data)를 직접 읽고, 필요한 열만 꺼낸다. 표 안 검사는 ZoneServer 가 이미 한다.
class BotGameData final
{
public:
    struct ZoneBox
    {
        // 가운데 = (최소 + 최대) x 이 값
        static constexpr float kMidpointRatio = 0.5f;

        Common::ZoneId zoneId{};
        float minX{};
        float minY{};
        float maxX{};
        float maxY{};

        [[nodiscard]] Common::Position Center() const noexcept
        {
            return {(minX + maxX) * kMidpointRatio, (minY + maxY) * kMidpointRatio};
        }
        [[nodiscard]] bool Contains(const Common::Position& at) const noexcept
        {
            return at.x >= minX && at.x < maxX && at.y >= minY && at.y < maxY;
        }
    };

    struct ClassInfo
    {
        int32_t maxHp{};
        float moveSpeed{};
        // basic_skills(기본 공격 연타 단계) 다음 skills(퀵슬롯 기술). Zone 은 이 밖의 기술을 UnknownSkill 로 거절한다.
        std::vector<Common::SkillId> skills;
        // skills 앞 이만큼이 basic_skills 다(1 이상).
        size_t basicSkillCount{};

        [[nodiscard]] bool IsBasicSkill(const size_t index) const noexcept { return index < basicSkillCount; }
    };

    // dataDir 의 zones·classes·skills·monsters·levels.csv. 틀리면 파일:줄과 함께 던진다.
    [[nodiscard]] static BotGameData Load(const std::string& dataDir);

    // 테스트: 문자열 표에서 읽는다.
    [[nodiscard]] static BotGameData Parse(std::string_view zones, std::string_view classes, std::string_view skills,
                                           std::string_view monsters, std::string_view levels);

    [[nodiscard]] const ZoneBox* FindZone(Common::ZoneId zoneId) const;
    // 모든 존을 감싼 네모(zoneId 0). 존이 없으면 빈 네모.
    [[nodiscard]] ZoneBox WorldBox() const;
    [[nodiscard]] const ClassInfo* FindClass(Common::ECharacterClass characterClass) const;
    // 봇이 기술을 고르는 데 쓰는 열만 채운다(판정 전용 열 knockback·chain_range·move_from_ms 등은 비어 있다).
    [[nodiscard]] const Common::SkillSpec* FindSkill(Common::SkillId skillId) const;

    // 서버와 같은 셈(ZoneServer LevelSpec::MaxHp): 직업 HP x 그 레벨의 hp_pct / 100, 최소 1. 표에 없는 레벨은 100%.
    [[nodiscard]] int32_t MaxHpAt(int32_t classHp, uint8_t level) const;

    // 맞아도 죽지 않는 표적(ai = dummy)은 사냥하지 않는다.
    [[nodiscard]] bool IsDummyMonster(uint8_t templateId) const { return _dummyMonsters.contains(templateId); }

private:
    [[nodiscard]] static BotGameData Build(const Core::CsvFile& zones, const Core::CsvFile& classes,
                                           const Core::CsvFile& skills, const Core::CsvFile& monsters,
                                           const Core::CsvFile& levels);

    std::vector<ZoneBox> _zones;
    std::unordered_map<uint8_t, ClassInfo> _classes;
    std::unordered_map<uint8_t, Common::SkillSpec> _skills;
    std::unordered_set<uint8_t> _dummyMonsters;
    std::unordered_map<uint8_t, int32_t> _levelHpPcts;
};
