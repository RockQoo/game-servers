// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/game-data.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

// 데이터 테이블(Shared/Data/*.csv) 읽기. 행 구조체·표 클래스·GameData 는 생성물이고, 표 안 특수 검사·공개 타입(spec) 만들기(OnLoaded)와
// 표 사이 검사·파생 값(PostLoad)은 사람 코드다(Data/<표 클래스>.cpp, GameData::PostLoad 는 Data/PostLoad.cpp). 쓰는 곳은 Data/GameData.h.

#include "Server/Common/Gen/Aoi.h"
#include "Server/Common/Gen/Character.h"
#include "Server/Common/Gen/Combat.h"
#include "Server/Common/Gen/Ids.h"
#include "Server/Common/Gen/Item.h"
#include "Server/Common/Gen/Monster.h"
#include "Server/Common/Gen/Npc.h"

#include "App/ZoneDef.h"
#include "Data/ZoneSpawnList.h"
#include "Monster/MonsterAiComponent.h"
#include "Player/ClassSpec.h"
#include "Player/LevelSpec.h"

namespace Core
{
    class CsvFile;
}

class GameData;

// zones.csv 한 줄(csv 그대로, 읽기 전용). 쓰는 곳은 공개 타입 ZoneDef(사람 코드가 이 행으로 만든다).
struct ZoneRow
{
    using Key = Common::ZoneId;

    // id(1~10000): 1부터(0 = 존 없음 예약값)
    Common::ZoneId id{};
    // column(0~63): 격자의 열(0부터, 왼쪽이 0)
    int32_t column{};
    // row(0~63): 격자의 행(0부터, 위쪽이 0)
    int32_t row{};
    // size(AoiCellSize~10000): 한 변 길이(월드 단위). 모든 존이 같고 시야 칸의 배수
    float size{};
    // max_monsters(1~10000, 열이 없으면 64): 이 존에 세울 수 있는 몬스터 수(spawns.csv 합계, 서버만). 넘으면 입장 지점이 덮인다. zone.cfg spawn.scale 이 1 보다 크면 보지 않는다
    int32_t maxMonsters{};
};

// Shared/Data/zones.csv.
// 존 배치. 격자 칸(column·row, 행 0 이 위쪽 = y 가 큰 쪽)과 한 변 길이. 실행 인자의 담당 존 목록과 spawns.csv 의 zone 이 이 id 다.
// 표 안 검사(OnLoaded): 같은 칸에 두 존, 존마다 다른 한 변, 시야 칸의 배수가 아닌 한 변, 빈 표, 격자의 빈 칸.
class ZoneTable final
{
public:
    // 줄마다 형식·범위·열거형·목록·선택 열, 키 겹침을 보고 끝에 OnLoaded(사람 코드)를 부른다. 틀리면 파일:줄과 함께 던진다.
    void Load(const Core::CsvFile& file);

    // 공개 타입 ZoneDef(사람 코드가 OnLoaded·PostLoad 에서 _specs 에 채운다). 없으면 nullptr.
    [[nodiscard]] const ZoneDef* Find(const ZoneDef::Key key) const noexcept;
    [[nodiscard]] std::span<const ZoneDef> All() const noexcept { return _specs; }

    // csv 행 그대로(줄 순서).
    [[nodiscard]] const ZoneRow* FindRow(const ZoneRow::Key key) const noexcept;
    [[nodiscard]] std::span<const ZoneRow> Rows() const noexcept { return _rows; }

    // "zones.csv:3 열" -- Rows()[index] 줄의 위치(사람 코드의 오류 문구 앞에 붙인다).
    [[nodiscard]] std::string Where(const size_t index, const std::string_view column) const;
    [[nodiscard]] const std::string& FileName() const noexcept { return _fileName; }

private:
    // 사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).
    void OnLoaded(const Core::CsvFile& file);

    std::string _fileName;
    std::vector<ZoneRow> _rows;     // csv 줄 순서
    std::vector<size_t> _lines;   // _rows[i] 의 줄 번호
    std::vector<ZoneDef> _specs;   // 사람 코드가 채운다
};

// monsters.csv 한 줄(csv 그대로, 읽기 전용). 쓰는 곳은 공개 타입 MonsterSpec(사람 코드가 이 행으로 만든다).
struct MonsterRow
{
    using Key = uint8_t;

    // id(1~255): 출현 통지 variant(지우거나 다른 종류에 다시 쓰지 않는다)
    uint8_t id{};
    // hp(1~100000)
    int32_t hp{};
    // speed(0.1~100): 이동 속도(단위/초, 플레이어 30)
    float speed{};
    // aggro(0~100): 쫓기 시작하는 거리
    float aggro{};
    // leash(1~500): 집에서 이만큼 멀어지면 돌아간다
    float leash{};
    // range(0.5~100): 기본 공격 사거리
    float range{};
    // cooldown_ms(50~60000)
    int64_t cooldownMs{};
    // damage(0~100000)
    int32_t damage{};
    // gold(0~1000000): 죽으면 늘 떨어뜨리는 골드
    int32_t gold{};
    // drop_item(1~255, items.csv 의 id, 열이 없거나 비면 없음): 확률로 떨어뜨리는 아이템(items.csv id, 빈 칸 = 없음). drop_pick 이 random 이면 비워야 한다(OnLoaded)
    std::optional<uint16_t> dropItem{};
    // drop_pick(열이 없으면 Item, 빈 칸이면 Item): 아이템 고르는 법 item(drop_item 하나)·random(items.csv 의 재료 중 무작위). 열이 없거나 비면 item
    Common::EDropPick dropPick{};
    // drop_chance(0~100, 열이 없으면 30): 아이템 룻이 같이 떨어질 확률(%). 열이 없으면 30
    int32_t dropChance{};
    // ai(열이 없으면 Melee): 행동 트리(열이 없는 옛 표는 melee). 봇은 dummy 를 때리지 않는다
    Common::EMonsterAi ai{};
    // area_skill(0~254, 열이 없으면 0): 광역 기술(skills.csv id, 0 = 없음). ref 를 걸지 않는다 -- "있나"와 "자기 둘레 원인가"를 PostLoad 가 한 문구로 같이 본다(boss 는 있어야 한다, OnLoaded)
    Common::SkillId areaSkill{};
    // exp(0~1000000, 열이 없으면 0): 처치한 플레이어가 받는 경험치(열이 없으면 0)
    int32_t exp{};
};

// Shared/Data/monsters.csv.
// 몬스터 종류. id 는 출현 통지의 variant 로 가고 클라이언트가 같은 id 로 이름·모델·키를 고른다.
// 서버 공개 타입은 MonsterSpec(PostLoad 가 area_skill 을 skills.csv 수치로 채운다), 클라이언트는 행 MonsterLook 그대로.
class MonsterTable final
{
public:
    // 줄마다 형식·범위·열거형·목록·선택 열, 키 겹침을 보고 끝에 OnLoaded(사람 코드)를 부른다. 틀리면 파일:줄과 함께 던진다.
    void Load(const Core::CsvFile& file);

    // 사람 코드: 다 읽고 ref 검사가 끝난 뒤(GameData::PostLoad 가 부른다). 표 사이 검사·파생 값.
    void PostLoad(const GameData& data);

    // 공개 타입 MonsterSpec(사람 코드가 OnLoaded·PostLoad 에서 _specs 에 채운다). 없으면 nullptr.
    [[nodiscard]] const MonsterSpec* Find(const MonsterSpec::Key key) const noexcept;
    [[nodiscard]] std::span<const MonsterSpec> All() const noexcept { return _specs; }

    // csv 행 그대로(줄 순서).
    [[nodiscard]] const MonsterRow* FindRow(const MonsterRow::Key key) const noexcept;
    [[nodiscard]] std::span<const MonsterRow> Rows() const noexcept { return _rows; }

    // "monsters.csv:3 열" -- Rows()[index] 줄의 위치(사람 코드의 오류 문구 앞에 붙인다).
    [[nodiscard]] std::string Where(const size_t index, const std::string_view column) const;
    [[nodiscard]] const std::string& FileName() const noexcept { return _fileName; }

private:
    // 사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).
    void OnLoaded(const Core::CsvFile& file);

    std::string _fileName;
    std::vector<MonsterRow> _rows;     // csv 줄 순서
    std::vector<size_t> _lines;   // _rows[i] 의 줄 번호
    std::vector<MonsterSpec> _specs;   // 사람 코드가 채운다
};

// spawns.csv 한 줄(csv 그대로, 읽기 전용). 쓰는 곳은 공개 타입 ZoneSpawnList(사람 코드가 이 행으로 만든다).
struct SpawnRow
{
    // zone(1~10000, zones.csv 의 id)
    Common::ZoneId zone{};
    // monster(1~255, monsters.csv 의 id)
    uint8_t monster{};
    // count(1~10000): 세울 수(존 하나 합계는 zones.csv max_monsters 까지 -- PostLoad)
    int32_t count{};
    // x(0~100000, 열이 없거나 비면 없음): 정해진 자리(존 왼쪽 아래에서 잰 거리). 비우면 격자 배치
    std::optional<float> x{};
    // y(0~100000, 열이 없거나 비면 없음)
    std::optional<float> y{};
    // radius(0~100, 열이 없거나 비면 없음): x·y 줄에서 count 가 2 이상이면 그 둘레 원 위에 고르게(몰이 스폰)
    std::optional<float> radius{};
    // respawn_ms(0~600000, 열이 없거나 비면 없음): x·y 줄만. 그 자리가 다시 서기까지(시체가 사라진 뒤부터, 비우면 기본 5초)
    std::optional<int32_t> respawnMs{};
    // corpse_ms(0~600000, 열이 없거나 비면 없음): x·y 줄만. 죽은 뒤 시체로 남는 시간(비우면 기본 3초). 0 이면 다음 틱에 치운다
    std::optional<int32_t> corpseMs{};
};

// Shared/Data/spawns.csv.
// 존마다 세울 몬스터(서버만). 공개 타입은 존마다 모은 ZoneSpawnList(PostLoad 가 세울 순서·자리를 만든다).
// 표 안 검사(OnLoaded): radius·respawn_ms 는 x·y 줄만, x·y 줄의 count 가 2 이상이면 radius 필수, count 1 이면 radius 금지.
class SpawnTable final
{
public:
    // 줄마다 형식·범위·열거형·목록·선택 열, 키 겹침을 보고 끝에 OnLoaded(사람 코드)를 부른다. 틀리면 파일:줄과 함께 던진다.
    void Load(const Core::CsvFile& file);

    // 사람 코드: 다 읽고 ref 검사가 끝난 뒤(GameData::PostLoad 가 부른다). 표 사이 검사·파생 값.
    void PostLoad(const GameData& data);

    // 공개 타입 ZoneSpawnList(사람 코드가 OnLoaded·PostLoad 에서 _specs 에 채운다). 없으면 nullptr.
    [[nodiscard]] const ZoneSpawnList* Find(const ZoneSpawnList::Key key) const noexcept;
    [[nodiscard]] std::span<const ZoneSpawnList> All() const noexcept { return _specs; }

    // csv 행 그대로(줄 순서).
    [[nodiscard]] std::span<const SpawnRow> Rows() const noexcept { return _rows; }

    // "spawns.csv:3 열" -- Rows()[index] 줄의 위치(사람 코드의 오류 문구 앞에 붙인다).
    [[nodiscard]] std::string Where(const size_t index, const std::string_view column) const;
    [[nodiscard]] const std::string& FileName() const noexcept { return _fileName; }

private:
    // 사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).
    void OnLoaded(const Core::CsvFile& file);

    std::string _fileName;
    std::vector<SpawnRow> _rows;     // csv 줄 순서
    std::vector<size_t> _lines;   // _rows[i] 의 줄 번호
    std::vector<ZoneSpawnList> _specs;   // 사람 코드가 채운다
};

// classes.csv 한 줄(csv 그대로, 읽기 전용). 쓰는 곳은 공개 타입 ClassSpec(사람 코드가 이 행으로 만든다).
struct ClassRow
{
    using Key = Common::ECharacterClass;

    // id(1~255)
    Common::ECharacterClass id{};
    // key: 코드의 직업 이름(knight·mage·archer). id 와 어긋나면 뜨지 않는다
    std::string key{};
    // hp(1~100000): 최대 HP
    int32_t hp{};
    // move_speed(1~MaxPlayerMoveSpeed): 이동 속도(단위/초). 상한은 경계 너머 사거리 여유의 전제
    float moveSpeed{};
    // max_mp(0~100000, 열이 없으면 0): 최대 MP(레벨 1, levels.csv mp_pct 를 곱한다). 열이 없거나 0 이면 MP 를 쓰지 않는다(기술 mp_cost 를 보지 않는다)
    int32_t maxMp{};
    // hp_regen(0~100000, 열이 없으면 0): 자연 회복 한 번에 차는 HP(주기는 zone.cfg regen.interval_ms). 열이 없으면 0
    int32_t hpRegen{};
    // mp_regen(0~100000, 열이 없으면 0): 자연 회복 한 번에 차는 MP. 열이 없으면 0
    int32_t mpRegen{};
    // basic_skills(항목 1~254, 1~MaxClassBasicSkills개, | 로 구분, skills.csv 의 id): 기본 공격(좌클릭) 연타 단계(skills.csv id, | 로 1~MaxClassBasicSkills개, 단계 순서). 하나면 연타 없이 그 기술만
    std::vector<Common::SkillId> basicSkills{};
    // skills(항목 1~254, 0~MaxClassSkills개, | 로 구분, skills.csv 의 id): 퀵슬롯에 올릴 수 있는 기술(skills.csv id, | 로 0~MaxClassSkills개, 기술 창 순서). 비면 기술 없는 직업(궁수)
    std::vector<Common::SkillId> skills{};
};

// Shared/Data/classes.csv.
// 직업. id 는 Common::ECharacterClass 값(DB players.class_id·로그인 패킷·플레이어 출현 variant).
// 표 안 검사(OnLoaded): key 가 코드의 직업 이름과 맞나, 코드의 직업이 전부 있나. 표 사이(PostLoad): 기본 공격(basic_skills)은 self 금지,
// 기본 공격과 퀵슬롯 기술이 겹치지 않나, 기술 수치 채우기.
class ClassTable final
{
public:
    // 줄마다 형식·범위·열거형·목록·선택 열, 키 겹침을 보고 끝에 OnLoaded(사람 코드)를 부른다. 틀리면 파일:줄과 함께 던진다.
    void Load(const Core::CsvFile& file);

    // 사람 코드: 다 읽고 ref 검사가 끝난 뒤(GameData::PostLoad 가 부른다). 표 사이 검사·파생 값.
    void PostLoad(const GameData& data);

    // 공개 타입 ClassSpec(사람 코드가 OnLoaded·PostLoad 에서 _specs 에 채운다). 없으면 nullptr.
    [[nodiscard]] const ClassSpec* Find(const ClassSpec::Key key) const noexcept;
    [[nodiscard]] std::span<const ClassSpec> All() const noexcept { return _specs; }

    // csv 행 그대로(줄 순서).
    [[nodiscard]] const ClassRow* FindRow(const ClassRow::Key key) const noexcept;
    [[nodiscard]] std::span<const ClassRow> Rows() const noexcept { return _rows; }

    // "classes.csv:3 열" -- Rows()[index] 줄의 위치(사람 코드의 오류 문구 앞에 붙인다).
    [[nodiscard]] std::string Where(const size_t index, const std::string_view column) const;
    [[nodiscard]] const std::string& FileName() const noexcept { return _fileName; }

private:
    // 사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).
    void OnLoaded(const Core::CsvFile& file);

    std::string _fileName;
    std::vector<ClassRow> _rows;     // csv 줄 순서
    std::vector<size_t> _lines;   // _rows[i] 의 줄 번호
    std::vector<ClassSpec> _specs;   // 사람 코드가 채운다
};

// skills.csv 한 줄(csv 그대로, 읽기 전용). 쓰는 곳은 공개 타입 Common::SkillSpec(사람 코드가 이 행으로 만든다).
struct SkillRow
{
    using Key = Common::SkillId;

    // id(1~254)
    Common::SkillId id{};
    // shape: single·circle·fan·line·chain·self
    Common::ESkillShape shape{};
    // origin: 원의 중심 self·target(single 은 target, fan·line·chain 은 self)
    Common::ESkillOrigin origin{};
    // range(0~100)
    float range{};
    // size(0~100)
    float size{};
    // angle(0~360): fan 전체 각(도)
    float angleDeg{};
    // width(0~100): line 전체 폭
    float width{};
    // cast_ms(0~10000)
    int64_t castMs{};
    // cooldown_ms(50~60000)
    int64_t cooldownMs{};
    // damage(0~100000)
    int32_t damage{};
    // projectile_speed(0~1000)
    float projectileSpeed{};
    // max_targets(1~16)
    uint8_t maxTargets{};
    // effect(열이 없으면 None, 빈 칸이면 None): self 기술의 효과(열이 없거나 비면 none)
    Common::ESkillEffect effect{};
    // duration_ms(0~600000, 열이 없으면 0): self 효과의 지속 시간(열이 없으면 0)
    int64_t durationMs{};
    // mp_cost(0~10000, 열이 없으면 0): 쓸 때 깎이는 MP(모자라면 NotEnoughMp 로 거절). 몬스터는 MP 가 없어 보지 않는다. 열이 없으면 0
    int32_t mpCost{};
    // knockback(-30~30, 열이 없으면 0): 맞은 몬스터를 옮기는 거리(+ 밀기, - 끌어당기기. 원은 원 중심, 그 밖은 공격자 기준). 여러 번 때리는 기술은 마지막 타격에만. 열이 없으면 0
    float knockback{};
    // hit_times_ms(항목 0~5000, 1~MaxSkillHits개, | 로 구분): 동작을 시작하고(시전이 끝난 때, 시전이 없으면 요청 순간) 타격마다 닿는 시각(ms, | 로 1~MaxSkillHits개, 커지는 순서). 서버는 그 시각마다
    // 그때 모양 안의 대상을 다시 찾아 판정하고(한 대상은 그 대상), 클라이언트는 첫 값을 동작의 닿는 순간으로 쓴다(0 이면 클립 길이로 어림).
    // self 기술은 타격이 없어 0 하나(점멸은 사라지는 때 하나)
    std::vector<int32_t> hitTimesMs{};
    // count(1~8, 열이 없으면 1): 직선 투사체(line + projectile_speed)는 한 타격에 쏘는 개수(spread_deg 로 부채꼴), 연쇄(chain)는 맞는 대상 수(첫 대상 포함). 그 밖은 1. 열이 없으면 1
    uint8_t count{};
    // spread_deg(0~180, 열이 없으면 0): 직선 투사체 여러 개(count > 1)가 퍼지는 전체 각(도). 보는 방향 가운데로 고르게. 열이 없으면 0
    float spreadDeg{};
    // chain_range(0~30, 열이 없으면 0): 연쇄(chain)가 앞 대상에서 다음 대상으로 튀는 거리. chain 만. 열이 없으면 0
    float chainRange{};
    // caster_move(열이 없으면 None, 빈 칸이면 None): 기술이 시전자를 옮기는 방식(none·lunge·charge·blink). 열이 없거나 비면 none
    Common::ESkillMove casterMove{};
    // move_distance(0~40, 열이 없으면 0): 시전자를 옮기는 거리(caster_move 가 none 이 아니면 0 보다 크다). 열이 없으면 0
    float moveDistance{};
    // move_from_ms(0~5000, 열이 없으면 0): 동작 시작부터 이동을 그리기 시작하는 때(ms). 서버는 요청 순간 옮기고 이 값은 그리기·접촉 타격 시각 셈에만 쓴다. 열이 없으면 0
    int32_t moveFromMs{};
    // move_to_ms(0~5000, 열이 없으면 0): 동작 시작부터 이동이 끝나는 때(ms, move_from_ms 이상). 열이 없으면 0
    int32_t moveToMs{};
};

// Shared/Data/skills.csv.
// 기술. id 는 공격 요청·결과 통지에 실린다(255 는 몬스터 기본 공격 예약 -- 1~254).
// 표 안 검사(OnLoaded): 모양마다 맞는 열 조합·닿는 곳 상한(ValidateSkill / SkillTable.Validate) 뒤 공개 타입 SkillSpec 을 만든다.
class SkillTable final
{
public:
    // 줄마다 형식·범위·열거형·목록·선택 열, 키 겹침을 보고 끝에 OnLoaded(사람 코드)를 부른다. 틀리면 파일:줄과 함께 던진다.
    void Load(const Core::CsvFile& file);

    // 공개 타입 Common::SkillSpec(사람 코드가 OnLoaded·PostLoad 에서 _specs 에 채운다). 없으면 nullptr.
    [[nodiscard]] const Common::SkillSpec* Find(const Common::SkillSpec::Key key) const noexcept;
    [[nodiscard]] std::span<const Common::SkillSpec> All() const noexcept { return _specs; }

    // csv 행 그대로(줄 순서).
    [[nodiscard]] const SkillRow* FindRow(const SkillRow::Key key) const noexcept;
    [[nodiscard]] std::span<const SkillRow> Rows() const noexcept { return _rows; }

    // "skills.csv:3 열" -- Rows()[index] 줄의 위치(사람 코드의 오류 문구 앞에 붙인다).
    [[nodiscard]] std::string Where(const size_t index, const std::string_view column) const;
    [[nodiscard]] const std::string& FileName() const noexcept { return _fileName; }

private:
    // 사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).
    void OnLoaded(const Core::CsvFile& file);

    std::string _fileName;
    std::vector<SkillRow> _rows;     // csv 줄 순서
    std::vector<size_t> _lines;   // _rows[i] 의 줄 번호
    std::vector<Common::SkillSpec> _specs;   // 사람 코드가 채운다
};

// levels.csv 한 줄(csv 그대로, 읽기 전용). 쓰는 곳은 공개 타입 LevelSpec(사람 코드가 이 행으로 만든다).
struct LevelRow
{
    using Key = uint8_t;

    // level(1~255)
    uint8_t level{};
    // exp_to_next(0~100000000): 다음 레벨까지 모을 경험치(0 = 최대 레벨, 마지막 줄만)
    int32_t expToNext{};
    // hp_pct(1~10000)
    int32_t hpPct{};
    // attack_pct(1~10000)
    int32_t attackPct{};
    // mp_pct(1~10000, 열이 없으면 100): 직업 최대 MP(classes.csv max_mp) 에 곱하는 백분율. 레벨 1 은 100. 열이 없으면 100
    int32_t mpPct{};
};

// Shared/Data/levels.csv.
// 레벨(직업 공통 백분율). 표 안 검사(OnLoaded): 1 부터 빈 칸 없이, 레벨 1 은 hp_pct·attack_pct 100, exp_to_next 는 마지막 줄만 0.
class LevelTable final
{
public:
    // 줄마다 형식·범위·열거형·목록·선택 열, 키 겹침을 보고 끝에 OnLoaded(사람 코드)를 부른다. 틀리면 파일:줄과 함께 던진다.
    void Load(const Core::CsvFile& file);

    // 공개 타입 LevelSpec(사람 코드가 OnLoaded·PostLoad 에서 _specs 에 채운다). 없으면 nullptr.
    [[nodiscard]] const LevelSpec* Find(const LevelSpec::Key key) const noexcept;
    [[nodiscard]] std::span<const LevelSpec> All() const noexcept { return _specs; }

    // csv 행 그대로(줄 순서).
    [[nodiscard]] const LevelRow* FindRow(const LevelRow::Key key) const noexcept;
    [[nodiscard]] std::span<const LevelRow> Rows() const noexcept { return _rows; }

    // "levels.csv:3 열" -- Rows()[index] 줄의 위치(사람 코드의 오류 문구 앞에 붙인다).
    [[nodiscard]] std::string Where(const size_t index, const std::string_view column) const;
    [[nodiscard]] const std::string& FileName() const noexcept { return _fileName; }

private:
    // 사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).
    void OnLoaded(const Core::CsvFile& file);

    std::string _fileName;
    std::vector<LevelRow> _rows;     // csv 줄 순서
    std::vector<size_t> _lines;   // _rows[i] 의 줄 번호
    std::vector<LevelSpec> _specs;   // 사람 코드가 채운다
};

// items.csv 한 줄(csv 그대로, 읽기 전용).
struct ItemRow
{
    using Key = uint16_t;

    // id(1~255)
    uint16_t id{};
    // item_type: material·potion
    Common::EItemType itemType{};
    // stackable(0~1): 1 = 묶음으로 쌓인다(zone.cfg bag.max_stack 까지), 0 = 한 칸에 하나
    uint8_t stackable{};
    // atk(0~100000, 열이 없으면 0): 공격력(장비 자리, 아직 쓰지 않는다)
    int32_t atk{};
    // def(0~100000, 열이 없으면 0): 방어력(장비 자리, 아직 쓰지 않는다)
    int32_t def{};
    // hp(0~100000): 먹으면 차는 HP(물약)
    int32_t hp{};
    // mp(0~100000): 먹으면 차는 MP(물약)
    int32_t mp{};
    // buy_price(0~1000000000): 상점에서 사는 값(골드). 0 = 상점이 팔지 않는다
    int64_t buyPrice{};
    // sell_price(0~1000000000): 상점에 파는 값(골드)
    int64_t sellPrice{};
};

// Shared/Data/items.csv.
// 아이템(Docs/npc-shop.html). id 는 가방 묶음(ItemInfo::templateId)·DB items.item_type·룻 출현 variant(uint8 이라 255 까지)로 간다.
// 깃털 1·털가죽 2·발톱 3 은 예전 EItemType 값 그대로다(지우거나 다른 아이템에 다시 쓰지 않는다).
// 표 안 검사(OnLoaded): 사는 값이 있으면 파는 값보다 커야 한다(사서 바로 팔아 남지 않게), 물약은 hp·mp 중 하나가 있어야 한다.
class ItemTable final
{
public:
    // 줄마다 형식·범위·열거형·목록·선택 열, 키 겹침을 보고 끝에 OnLoaded(사람 코드)를 부른다. 틀리면 파일:줄과 함께 던진다.
    void Load(const Core::CsvFile& file);

    // 행(줄 순서). 없으면 nullptr.
    [[nodiscard]] const ItemRow* Find(const ItemRow::Key key) const noexcept { return FindRow(key); }
    [[nodiscard]] std::span<const ItemRow> All() const noexcept { return _rows; }
    [[nodiscard]] const ItemRow* FindRow(const ItemRow::Key key) const noexcept;
    [[nodiscard]] std::span<const ItemRow> Rows() const noexcept { return _rows; }

    // "items.csv:3 열" -- Rows()[index] 줄의 위치(사람 코드의 오류 문구 앞에 붙인다).
    [[nodiscard]] std::string Where(const size_t index, const std::string_view column) const;
    [[nodiscard]] const std::string& FileName() const noexcept { return _fileName; }

private:
    // 사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).
    void OnLoaded(const Core::CsvFile& file);

    std::string _fileName;
    std::vector<ItemRow> _rows;     // csv 줄 순서
    std::vector<size_t> _lines;   // _rows[i] 의 줄 번호
};

// npcs.csv 한 줄(csv 그대로, 읽기 전용).
struct NpcRow
{
    using Key = uint16_t;

    // id(1~10000): C2ZNpcShopBuy 의 npcId
    uint16_t id{};
    // zone(1~10000, zones.csv 의 id)
    Common::ZoneId zone{};
    // x(0~100000): 존 왼쪽 아래에서 잰 거리(spawns.csv·props.csv 와 같은 기준)
    float x{};
    // y(0~100000)
    float y{};
    // role: shop(상점)·villager(마을 사람)
    Common::ENpcRole role{};
};

// Shared/Data/npcs.csv.
// NPC(Docs/npc-shop.html). 원본은 Tools/ZoneLayout/build-layout.mjs(마을 가판대 옆 상점 주인과 마을 사람)다.
// 서버는 상점(role shop)의 자리로 거리를 본다. 마을 사람(villager)은 클라이언트만 그린다(서버 유닛이 아니다).
class NpcTable final
{
public:
    // 줄마다 형식·범위·열거형·목록·선택 열, 키 겹침을 본다. 틀리면 파일:줄과 함께 던진다.
    void Load(const Core::CsvFile& file);

    // 행(줄 순서). 없으면 nullptr.
    [[nodiscard]] const NpcRow* Find(const NpcRow::Key key) const noexcept { return FindRow(key); }
    [[nodiscard]] std::span<const NpcRow> All() const noexcept { return _rows; }
    [[nodiscard]] const NpcRow* FindRow(const NpcRow::Key key) const noexcept;
    [[nodiscard]] std::span<const NpcRow> Rows() const noexcept { return _rows; }

    // "npcs.csv:3 열" -- Rows()[index] 줄의 위치(사람 코드의 오류 문구 앞에 붙인다).
    [[nodiscard]] std::string Where(const size_t index, const std::string_view column) const;
    [[nodiscard]] const std::string& FileName() const noexcept { return _fileName; }

private:
    std::string _fileName;
    std::vector<NpcRow> _rows;     // csv 줄 순서
    std::vector<size_t> _lines;   // _rows[i] 의 줄 번호
};

// npc_shop_items.csv 한 줄(csv 그대로, 읽기 전용).
struct NpcShopItemRow
{
    using Key = uint16_t;

    // id(1~10000): 줄 번호(1부터)
    uint16_t id{};
    // npc_id(1~10000, npcs.csv 의 id)
    uint16_t npcId{};
    // item_id(1~255, items.csv 의 id)
    uint16_t itemId{};
};

// Shared/Data/npc_shop_items.csv.
// 상점 품목(NPC 마다 파는 아이템, 한 줄 = 품목 하나). id 는 줄 번호다(C# 표가 키로 찾는다). 품목이 몇 개뿐이라 쓰는 쪽은 GetAll 로 훑는다.
// 표 안 검사(OnLoaded): 같은 NPC 에 같은 아이템 두 번. 표 사이(PostLoad): NPC 가 상점(role shop)인가, 아이템의 사는 값(buy_price)이 있는가.
class NpcShopTable final
{
public:
    // 줄마다 형식·범위·열거형·목록·선택 열, 키 겹침을 보고 끝에 OnLoaded(사람 코드)를 부른다. 틀리면 파일:줄과 함께 던진다.
    void Load(const Core::CsvFile& file);

    // 사람 코드: 다 읽고 ref 검사가 끝난 뒤(GameData::PostLoad 가 부른다). 표 사이 검사·파생 값.
    void PostLoad(const GameData& data);

    // 행(줄 순서). 없으면 nullptr.
    [[nodiscard]] const NpcShopItemRow* Find(const NpcShopItemRow::Key key) const noexcept { return FindRow(key); }
    [[nodiscard]] std::span<const NpcShopItemRow> All() const noexcept { return _rows; }
    [[nodiscard]] const NpcShopItemRow* FindRow(const NpcShopItemRow::Key key) const noexcept;
    [[nodiscard]] std::span<const NpcShopItemRow> Rows() const noexcept { return _rows; }

    // "npc_shop_items.csv:3 열" -- Rows()[index] 줄의 위치(사람 코드의 오류 문구 앞에 붙인다).
    [[nodiscard]] std::string Where(const size_t index, const std::string_view column) const;
    [[nodiscard]] const std::string& FileName() const noexcept { return _fileName; }

private:
    // 사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).
    void OnLoaded(const Core::CsvFile& file);

    std::string _fileName;
    std::vector<NpcShopItemRow> _rows;     // csv 줄 순서
    std::vector<size_t> _lines;   // _rows[i] 의 줄 번호
};

// training_areas.csv 한 줄(csv 그대로, 읽기 전용).
struct TrainingAreaRow
{
    using Key = uint16_t;

    // id(1~10000): 줄 번호(1부터)
    uint16_t id{};
    // zone(1~10000, zones.csv 의 id)
    Common::ZoneId zone{};
    // x(0~100000): 가운데. 존 왼쪽 아래에서 잰 거리(spawns.csv 와 같은 기준)
    float x{};
    // y(0~100000)
    float y{};
    // half_width(1~100000): 가운데에서 왼쪽·오른쪽 끝까지
    float halfWidth{};
    // half_height(1~100000): 가운데에서 위·아래 끝까지
    float halfHeight{};
};

// Shared/Data/training_areas.csv.
// 훈련장(마을의 허수아비 자리). 이 사각형 안에서 맞은 플레이어는 HP 가 바닥나도 쓰러지지 않고 다시 찬다(서버 CombatResolver).
// 가운데 + 반폭·반높이라 뒤집힌 사각형이 없다. 원본은 Tools/ZoneLayout/build-layout.mjs 다. 몇 줄뿐이라 쓰는 쪽은 GetAll 로 훑는다.
class TrainingAreaTable final
{
public:
    // 줄마다 형식·범위·열거형·목록·선택 열, 키 겹침을 본다. 틀리면 파일:줄과 함께 던진다.
    void Load(const Core::CsvFile& file);

    // 행(줄 순서). 없으면 nullptr.
    [[nodiscard]] const TrainingAreaRow* Find(const TrainingAreaRow::Key key) const noexcept { return FindRow(key); }
    [[nodiscard]] std::span<const TrainingAreaRow> All() const noexcept { return _rows; }
    [[nodiscard]] const TrainingAreaRow* FindRow(const TrainingAreaRow::Key key) const noexcept;
    [[nodiscard]] std::span<const TrainingAreaRow> Rows() const noexcept { return _rows; }

    // "training_areas.csv:3 열" -- Rows()[index] 줄의 위치(사람 코드의 오류 문구 앞에 붙인다).
    [[nodiscard]] std::string Where(const size_t index, const std::string_view column) const;
    [[nodiscard]] const std::string& FileName() const noexcept { return _fileName; }

private:
    std::string _fileName;
    std::vector<TrainingAreaRow> _rows;     // csv 줄 순서
    std::vector<size_t> _lines;   // _rows[i] 의 줄 번호
};

// 데이터 테이블 모음(전역 하나, Shared/Schema/game-data.yml 의 표마다 멤버 하나). 쓰는 곳은 GetGameData().Get<행 타입>(id) / GetAll<행 타입>() --
// 읽기 전용 const 행, 없으면 nullptr. 행 타입 하나 = 표 하나(공개 타입 spec 과 csv 행 둘 다 찾을 수 있다), 없는 표는 컴파일 오류.
// Load: 표마다 Load(형식·범위·키 겹침 + OnLoaded) → ref 검사(열의 ref) → PostLoad(사람 코드, Data/PostLoad.cpp) → 전역에 둔다.
// 틀리면 파일:줄과 함께 던지고 전역은 그대로다. 서버 스레드가 뜨기 전에 다 읽으므로 잠금 없이 여러 스레드가 읽는다.
class GameData final
{
public:
    // dataDir 의 zones.csv·monsters.csv·spawns.csv·classes.csv·skills.csv·levels.csv·items.csv·npcs.csv·npc_shop_items.csv·training_areas.csv 를 읽어 전역에 둔다. 이미 있으면 바꾼다(테스트).
    // **존이 살아 있는 동안 다시 부르지 않는다** -- 이전 표가 사라져 존이 든 행 주소가 무효가 된다(Unload 와 같다).
    static void Load(const std::string& dataDir);

    // 레벨이 하나뿐인 levels.csv(레벨 1 이 곧 최대 -- 경험치를 모으지 않는다). 레벨을 보지 않는 테스트의 기본값
    static constexpr std::string_view kFlatLevelsCsv = "level,exp_to_next,hp_pct,attack_pct\n1,0,100,100\n";

    // Shared/Data/items.csv 와 같은 번호·값의 아이템 표(이름 없음). 아이템을 따로 정하지 않는 테스트의 기본값
    static constexpr std::string_view kDefaultItemsCsv = "id,item_type,stackable,hp,mp,buy_price,sell_price\n1,material,1,0,0,0,2\n2,material,1,0,0,0,3\n3,material,1,0,0,0,4\n4,potion,1,50,0,20,5\n5,potion,1,0,30,25,6\n";

    // NPC 가 하나도 없는 표. NPC 를 보지 않는 테스트의 기본값
    static constexpr std::string_view kNoNpcsCsv = "id,zone,x,y,role\n";

    // 상점 품목이 없는 표
    static constexpr std::string_view kNoShopItemsCsv = "id,npc_id,item_id\n";

    // 훈련장이 없는 표
    static constexpr std::string_view kNoTrainingAreasCsv = "id,zone,x,y,half_width,half_height\n";

    // 파일 없이 문자열 표로(테스트). 이름은 오류 문구용 csv 파일 이름.
    static void LoadFromText(const std::string_view zonesCsv, const std::string_view monstersCsv, const std::string_view spawnsCsv, const std::string_view classesCsv, const std::string_view skillsCsv, const std::string_view levelsCsv = kFlatLevelsCsv, const std::string_view itemsCsv = kDefaultItemsCsv, const std::string_view npcsCsv = kNoNpcsCsv, const std::string_view npcShopItemsCsv = kNoShopItemsCsv, const std::string_view trainingAreasCsv = kNoTrainingAreasCsv);

    // 전역을 비운다(테스트). 행 주소를 든 존이 남아 있으면 부르지 않는다.
    static void Unload() noexcept;

    [[nodiscard]] static bool IsLoaded() noexcept;

    template <typename TRow>
    [[nodiscard]] const TRow* Get(const typename TRow::Key id) const noexcept
    {
        if constexpr (std::is_same_v<TRow, ZoneDef>)
        {
            return _zones.Find(id);
        }
        else if constexpr (std::is_same_v<TRow, ZoneRow>)
        {
            return _zones.FindRow(id);
        }
        else if constexpr (std::is_same_v<TRow, MonsterSpec>)
        {
            return _monsters.Find(id);
        }
        else if constexpr (std::is_same_v<TRow, MonsterRow>)
        {
            return _monsters.FindRow(id);
        }
        else if constexpr (std::is_same_v<TRow, ZoneSpawnList>)
        {
            return _spawns.Find(id);
        }
        else if constexpr (std::is_same_v<TRow, ClassSpec>)
        {
            return _classes.Find(id);
        }
        else if constexpr (std::is_same_v<TRow, ClassRow>)
        {
            return _classes.FindRow(id);
        }
        else if constexpr (std::is_same_v<TRow, Common::SkillSpec>)
        {
            return _skills.Find(id);
        }
        else if constexpr (std::is_same_v<TRow, SkillRow>)
        {
            return _skills.FindRow(id);
        }
        else if constexpr (std::is_same_v<TRow, LevelSpec>)
        {
            return _levels.Find(id);
        }
        else if constexpr (std::is_same_v<TRow, LevelRow>)
        {
            return _levels.FindRow(id);
        }
        else if constexpr (std::is_same_v<TRow, ItemRow>)
        {
            return _items.Find(id);
        }
        else if constexpr (std::is_same_v<TRow, NpcRow>)
        {
            return _npcs.Find(id);
        }
        else if constexpr (std::is_same_v<TRow, NpcShopItemRow>)
        {
            return _npcShopItems.Find(id);
        }
        else if constexpr (std::is_same_v<TRow, TrainingAreaRow>)
        {
            return _trainingAreas.Find(id);
        }
        else
        {
            static_assert(sizeof(TRow) == 0, "GameData 에 없는 표다(Shared/Schema/game-data.yml 에 표를 더한다)");
        }
    }

    template <typename TRow>
    [[nodiscard]] std::span<const TRow> GetAll() const noexcept
    {
        if constexpr (std::is_same_v<TRow, ZoneDef>)
        {
            return _zones.All();
        }
        else if constexpr (std::is_same_v<TRow, ZoneRow>)
        {
            return _zones.Rows();
        }
        else if constexpr (std::is_same_v<TRow, MonsterSpec>)
        {
            return _monsters.All();
        }
        else if constexpr (std::is_same_v<TRow, MonsterRow>)
        {
            return _monsters.Rows();
        }
        else if constexpr (std::is_same_v<TRow, ZoneSpawnList>)
        {
            return _spawns.All();
        }
        else if constexpr (std::is_same_v<TRow, SpawnRow>)
        {
            return _spawns.Rows();
        }
        else if constexpr (std::is_same_v<TRow, ClassSpec>)
        {
            return _classes.All();
        }
        else if constexpr (std::is_same_v<TRow, ClassRow>)
        {
            return _classes.Rows();
        }
        else if constexpr (std::is_same_v<TRow, Common::SkillSpec>)
        {
            return _skills.All();
        }
        else if constexpr (std::is_same_v<TRow, SkillRow>)
        {
            return _skills.Rows();
        }
        else if constexpr (std::is_same_v<TRow, LevelSpec>)
        {
            return _levels.All();
        }
        else if constexpr (std::is_same_v<TRow, LevelRow>)
        {
            return _levels.Rows();
        }
        else if constexpr (std::is_same_v<TRow, ItemRow>)
        {
            return _items.All();
        }
        else if constexpr (std::is_same_v<TRow, NpcRow>)
        {
            return _npcs.All();
        }
        else if constexpr (std::is_same_v<TRow, NpcShopItemRow>)
        {
            return _npcShopItems.All();
        }
        else if constexpr (std::is_same_v<TRow, TrainingAreaRow>)
        {
            return _trainingAreas.All();
        }
        else
        {
            static_assert(sizeof(TRow) == 0, "GameData 에 없는 표다(Shared/Schema/game-data.yml 에 표를 더한다)");
        }
    }

    // 표끼리 주소를 들고 있어(스폰 -> 몬스터 행) 옮기거나 복사하지 않는다.
    GameData(const GameData&) = delete;
    GameData& operator=(const GameData&) = delete;
    GameData(GameData&&) = delete;
    GameData& operator=(GameData&&) = delete;
    ~GameData() = default;

private:
    GameData() = default;

    static void Install(const Core::CsvFile& zones, const Core::CsvFile& monsters, const Core::CsvFile& spawns, const Core::CsvFile& classes, const Core::CsvFile& skills, const Core::CsvFile& levels, const Core::CsvFile& items, const Core::CsvFile& npcs, const Core::CsvFile& npcShopItems, const Core::CsvFile& trainingAreas);

    // 열의 ref(다른 표의 키에 있어야 한다). PostLoad 전에 본다.
    void CheckRefs() const;

    // 사람 코드(Data/PostLoad.cpp): 표의 PostLoad 를 다른 표가 기대는 순서대로 부른다.
    void PostLoad();

    ZoneTable _zones;
    MonsterTable _monsters;
    SpawnTable _spawns;
    ClassTable _classes;
    SkillTable _skills;
    LevelTable _levels;
    ItemTable _items;
    NpcTable _npcs;
    NpcShopTable _npcShopItems;
    TrainingAreaTable _trainingAreas;
};

// 전역 GameData. GameData::Load 전에 부르면 던진다(그래서 참조).
[[nodiscard]] const GameData& GetGameData();
