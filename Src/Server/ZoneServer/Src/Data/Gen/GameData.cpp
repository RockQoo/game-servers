// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/game-data.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#include "pch.h"
#include "Data/Gen/GameData.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    [[noreturn]] void Fail(std::string message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));
    }

    // 선택 열: 열이 없거나 칸이 비었으면 빈 글자.
    [[nodiscard]] std::string_view OptionalText(const Core::CsvFile& file, const Core::CsvFile::Row& line, const std::string_view column)
    {
        return file.HasColumn(column) ? line.Text(column) : std::string_view{};
    }

    // monsters.csv drop_pick: item·random
    [[nodiscard]] Common::EDropPick ReadMonstersDropPick(const Core::CsvFile::Row& line)
    {
        const auto text = line.Text("drop_pick");
        if (text == "item") { return Common::EDropPick::Item; }
        if (text == "random") { return Common::EDropPick::Random; }
        Fail(std::format("{} 모르는 드롭 방식: '{}'(item·random)", line.Where("drop_pick"), text));
    }

    // monsters.csv ai: melee·ranged·coward·pack·patrol·boss·dummy
    [[nodiscard]] Common::EMonsterAi ReadMonstersAi(const Core::CsvFile::Row& line)
    {
        const auto text = line.Text("ai");
        if (text == "melee") { return Common::EMonsterAi::Melee; }
        if (text == "ranged") { return Common::EMonsterAi::Ranged; }
        if (text == "coward") { return Common::EMonsterAi::Coward; }
        if (text == "pack") { return Common::EMonsterAi::Pack; }
        if (text == "patrol") { return Common::EMonsterAi::Patrol; }
        if (text == "boss") { return Common::EMonsterAi::Boss; }
        if (text == "dummy") { return Common::EMonsterAi::Dummy; }
        Fail(std::format("{} 모르는 ai: '{}'(melee·ranged·coward·pack·patrol·boss·dummy)", line.Where("ai"), text));
    }

    // classes.csv id: 숫자(ECharacterClass 값)
    [[nodiscard]] Common::ECharacterClass ReadClassesId(const Core::CsvFile::Row& line)
    {
        const auto value = line.Int("id", 1, 255);
        switch (value)
        {
        case 1:
        case 2:
        case 3:
            return static_cast<Common::ECharacterClass>(value);
        default:
            Fail(std::format("{} 코드에 없는 직업 id {}(Common::ECharacterClass 에 먼저 더한다)", line.Where("id"), value));
        }
    }

    // classes.csv basic_skills: | 로 구분한 목록
    [[nodiscard]] std::vector<Common::SkillId> ReadClassesBasicSkills(const Core::CsvFile::Row& line)
    {
        std::vector<Common::SkillId> items;
        for (const auto part : line.Text("basic_skills") | std::views::split('|'))
        {
            const std::string_view text(part.begin(), part.end());
            int64_t value = 0;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc{} || end != text.data() + text.size() || value < 1 || value > 254)
            {
                Fail(std::format("{} 기본 공격 id 가 아니다: '{}'({}~{} 를 | 로 구분)", line.Where("basic_skills"), text, 1, 254));
            }
            const Common::SkillId item{static_cast<uint8_t>(value)};
            if (std::ranges::contains(items, item))
            {
                Fail(std::format("{} 기본 공격 {} 가 두 번 있다", line.Where("basic_skills"), value));
            }
            items.push_back(item);
        }
        if (std::cmp_less(items.size(), 1) || std::cmp_greater(items.size(), static_cast<int64_t>(Common::kMaxClassBasicSkills)))
        {
            Fail(std::format("{} 기본 공격은 {}~{}개다: {}개", line.Where("basic_skills"), 1, static_cast<int64_t>(Common::kMaxClassBasicSkills), items.size()));
        }
        return items;
    }

    // classes.csv skills: | 로 구분한 목록
    [[nodiscard]] std::vector<Common::SkillId> ReadClassesSkills(const Core::CsvFile::Row& line)
    {
        std::vector<Common::SkillId> items;
        for (const auto part : line.Text("skills") | std::views::split('|'))
        {
            const std::string_view text(part.begin(), part.end());
            int64_t value = 0;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc{} || end != text.data() + text.size() || value < 1 || value > 254)
            {
                Fail(std::format("{} 기술 id 가 아니다: '{}'({}~{} 를 | 로 구분)", line.Where("skills"), text, 1, 254));
            }
            const Common::SkillId item{static_cast<uint8_t>(value)};
            if (std::ranges::contains(items, item))
            {
                Fail(std::format("{} 기술 {} 가 두 번 있다", line.Where("skills"), value));
            }
            items.push_back(item);
        }
        if (std::cmp_less(items.size(), 0) || std::cmp_greater(items.size(), static_cast<int64_t>(Common::kMaxClassSkills)))
        {
            Fail(std::format("{} 기술은 {}~{}개다: {}개", line.Where("skills"), 0, static_cast<int64_t>(Common::kMaxClassSkills), items.size()));
        }
        return items;
    }

    // skills.csv shape: single·circle·fan·line·self·chain
    [[nodiscard]] Common::ESkillShape ReadSkillsShape(const Core::CsvFile::Row& line)
    {
        const auto text = line.Text("shape");
        if (text == "single") { return Common::ESkillShape::Single; }
        if (text == "circle") { return Common::ESkillShape::Circle; }
        if (text == "fan") { return Common::ESkillShape::Fan; }
        if (text == "line") { return Common::ESkillShape::Line; }
        if (text == "self") { return Common::ESkillShape::Self; }
        if (text == "chain") { return Common::ESkillShape::Chain; }
        Fail(std::format("{} 모르는 모양: '{}'(single·circle·fan·line·self·chain)", line.Where("shape"), text));
    }

    // skills.csv origin: self·target
    [[nodiscard]] Common::ESkillOrigin ReadSkillsOrigin(const Core::CsvFile::Row& line)
    {
        const auto text = line.Text("origin");
        if (text == "self") { return Common::ESkillOrigin::Self; }
        if (text == "target") { return Common::ESkillOrigin::Target; }
        Fail(std::format("{} 모르는 중심: '{}'(self·target)", line.Where("origin"), text));
    }

    // skills.csv effect: none·reflect_kill
    [[nodiscard]] Common::ESkillEffect ReadSkillsEffect(const Core::CsvFile::Row& line)
    {
        const auto text = line.Text("effect");
        if (text == "none") { return Common::ESkillEffect::None; }
        if (text == "reflect_kill") { return Common::ESkillEffect::ReflectKill; }
        Fail(std::format("{} 모르는 효과: '{}'(none·reflect_kill)", line.Where("effect"), text));
    }

    // skills.csv hit_times_ms: | 로 구분한 목록
    [[nodiscard]] std::vector<int32_t> ReadSkillsHitTimesMs(const Core::CsvFile::Row& line)
    {
        std::vector<int32_t> items;
        for (const auto part : line.Text("hit_times_ms") | std::views::split('|'))
        {
            const std::string_view text(part.begin(), part.end());
            int64_t value = 0;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc{} || end != text.data() + text.size() || value < 0 || value > 5000)
            {
                Fail(std::format("{} 타격 시각 값이 아니다: '{}'({}~{} 를 | 로 구분)", line.Where("hit_times_ms"), text, 0, 5000));
            }
            const int32_t item{static_cast<int32_t>(value)};
            items.push_back(item);
        }
        if (std::cmp_less(items.size(), 1) || std::cmp_greater(items.size(), static_cast<int64_t>(Common::kMaxSkillHits)))
        {
            Fail(std::format("{} 타격 시각은 {}~{}개다: {}개", line.Where("hit_times_ms"), 1, static_cast<int64_t>(Common::kMaxSkillHits), items.size()));
        }
        return items;
    }

    // skills.csv caster_move: none·lunge·charge·blink
    [[nodiscard]] Common::ESkillMove ReadSkillsCasterMove(const Core::CsvFile::Row& line)
    {
        const auto text = line.Text("caster_move");
        if (text == "none") { return Common::ESkillMove::None; }
        if (text == "lunge") { return Common::ESkillMove::Lunge; }
        if (text == "charge") { return Common::ESkillMove::Charge; }
        if (text == "blink") { return Common::ESkillMove::Blink; }
        Fail(std::format("{} 모르는 시전자 이동: '{}'(none·lunge·charge·blink)", line.Where("caster_move"), text));
    }

    // items.csv item_type: none·material·potion
    [[nodiscard]] Common::EItemType ReadItemsItemType(const Core::CsvFile::Row& line)
    {
        const auto text = line.Text("item_type");
        if (text == "none") { return Common::EItemType::None; }
        if (text == "material") { return Common::EItemType::Material; }
        if (text == "potion") { return Common::EItemType::Potion; }
        Fail(std::format("{} 모르는 아이템 분류: '{}'(none·material·potion)", line.Where("item_type"), text));
    }

    // npcs.csv role: none·shop·villager
    [[nodiscard]] Common::ENpcRole ReadNpcsRole(const Core::CsvFile::Row& line)
    {
        const auto text = line.Text("role");
        if (text == "none") { return Common::ENpcRole::None; }
        if (text == "shop") { return Common::ENpcRole::Shop; }
        if (text == "villager") { return Common::ENpcRole::Villager; }
        Fail(std::format("{} 모르는 역할: '{}'(none·shop·villager)", line.Where("role"), text));
    }

    std::unique_ptr<const GameData> s_instance;
}

void ZoneTable::Load(const Core::CsvFile& file)
{
    _fileName = file.Name();
    _rows.reserve(file.Rows().size());
    _lines.reserve(file.Rows().size());
    for (const auto& line : file.Rows())
    {
        ZoneRow row{};
        row.id = Common::ZoneId{static_cast<uint32_t>(line.Int("id", 1, 10000))};
        row.column = static_cast<int32_t>(line.Int("column", 0, 63));
        row.row = static_cast<int32_t>(line.Int("row", 0, 63));
        row.size = line.Float("size", Common::kAoiCellSize, 10000.0f);
        row.maxMonsters = !file.HasColumn("max_monsters") ? 64 : static_cast<int32_t>(line.Int("max_monsters", 1, 10000));
        if (FindRow(row.id) != nullptr)
        {
            Fail(std::format("{} 존 {} 이 겹친다", line.Where("id"), row.id.Value()));
        }
        _rows.push_back(std::move(row));
        _lines.push_back(line.Line());
    }
    OnLoaded(file);
}

const ZoneRow* ZoneTable::FindRow(const ZoneRow::Key key) const noexcept
{
    const auto found = std::ranges::find(_rows, key, &ZoneRow::id);
    return found != _rows.end() ? &*found : nullptr;
}

const ZoneDef* ZoneTable::Find(const ZoneDef::Key key) const noexcept
{
    const auto found = std::ranges::find(_specs, key, &ZoneDef::zoneId);
    return found != _specs.end() ? &*found : nullptr;
}

std::string ZoneTable::Where(const size_t index, const std::string_view column) const
{
    return std::format("{}:{} {}", _fileName, _lines[index], column);
}

void MonsterTable::Load(const Core::CsvFile& file)
{
    _fileName = file.Name();
    _rows.reserve(file.Rows().size());
    _lines.reserve(file.Rows().size());
    for (const auto& line : file.Rows())
    {
        MonsterRow row{};
        row.id = static_cast<uint8_t>(line.Int("id", 1, 255));
        row.hp = static_cast<int32_t>(line.Int("hp", 1, 100000));
        row.speed = line.Float("speed", 0.1f, 100.0f);
        row.aggro = line.Float("aggro", 0.0f, 100.0f);
        row.leash = line.Float("leash", 1.0f, 500.0f);
        row.range = line.Float("range", 0.5f, 100.0f);
        row.cooldownMs = static_cast<int64_t>(line.Int("cooldown_ms", 50, 60000));
        row.damage = static_cast<int32_t>(line.Int("damage", 0, 100000));
        row.gold = static_cast<int32_t>(line.Int("gold", 0, 1000000));
        row.dropItem = OptionalText(file, line, "drop_item").empty() ? std::optional<uint16_t>{} : std::optional<uint16_t>{static_cast<uint16_t>(line.Int("drop_item", 1, 255))};
        row.dropPick = !file.HasColumn("drop_pick") ? Common::EDropPick::Item : line.Text("drop_pick").empty() ? Common::EDropPick::Item : ReadMonstersDropPick(line);
        row.dropChance = !file.HasColumn("drop_chance") ? 30 : static_cast<int32_t>(line.Int("drop_chance", 0, 100));
        row.ai = !file.HasColumn("ai") ? Common::EMonsterAi::Melee : ReadMonstersAi(line);
        row.areaSkill = !file.HasColumn("area_skill") ? Common::SkillId{static_cast<uint8_t>(0)} : Common::SkillId{static_cast<uint8_t>(line.Int("area_skill", 0, 254))};
        row.exp = !file.HasColumn("exp") ? 0 : static_cast<int32_t>(line.Int("exp", 0, 1000000));
        if (FindRow(row.id) != nullptr)
        {
            Fail(std::format("{} id {} 가 겹친다", line.Where("id"), row.id));
        }
        _rows.push_back(std::move(row));
        _lines.push_back(line.Line());
    }
    OnLoaded(file);
}

const MonsterRow* MonsterTable::FindRow(const MonsterRow::Key key) const noexcept
{
    const auto found = std::ranges::find(_rows, key, &MonsterRow::id);
    return found != _rows.end() ? &*found : nullptr;
}

const MonsterSpec* MonsterTable::Find(const MonsterSpec::Key key) const noexcept
{
    const auto found = std::ranges::find(_specs, key, &MonsterSpec::templateId);
    return found != _specs.end() ? &*found : nullptr;
}

std::string MonsterTable::Where(const size_t index, const std::string_view column) const
{
    return std::format("{}:{} {}", _fileName, _lines[index], column);
}

void SpawnTable::Load(const Core::CsvFile& file)
{
    _fileName = file.Name();
    if (file.HasColumn("x") != file.HasColumn("y"))
    {
        Fail(std::format("{} 자리 열은 x·y 를 같이 둔다(하나만 있다)", file.Name()));
    }
    _rows.reserve(file.Rows().size());
    _lines.reserve(file.Rows().size());
    for (const auto& line : file.Rows())
    {
        SpawnRow row{};
        row.zone = Common::ZoneId{static_cast<uint32_t>(line.Int("zone", 1, 10000))};
        row.monster = static_cast<uint8_t>(line.Int("monster", 1, 255));
        row.count = static_cast<int32_t>(line.Int("count", 1, 10000));
        row.x = OptionalText(file, line, "x").empty() && OptionalText(file, line, "y").empty() ? std::optional<float>{} : std::optional<float>{line.Float("x", 0.0f, 100000.0f)};
        row.y = OptionalText(file, line, "y").empty() && OptionalText(file, line, "x").empty() ? std::optional<float>{} : std::optional<float>{line.Float("y", 0.0f, 100000.0f)};
        row.radius = OptionalText(file, line, "radius").empty() ? std::optional<float>{} : std::optional<float>{line.Float("radius", 0.0f, 100.0f)};
        row.respawnMs = OptionalText(file, line, "respawn_ms").empty() ? std::optional<int32_t>{} : std::optional<int32_t>{static_cast<int32_t>(line.Int("respawn_ms", 0, 600000))};
        row.corpseMs = OptionalText(file, line, "corpse_ms").empty() ? std::optional<int32_t>{} : std::optional<int32_t>{static_cast<int32_t>(line.Int("corpse_ms", 0, 600000))};
        _rows.push_back(std::move(row));
        _lines.push_back(line.Line());
    }
    OnLoaded(file);
}

const ZoneSpawnList* SpawnTable::Find(const ZoneSpawnList::Key key) const noexcept
{
    const auto found = std::ranges::find(_specs, key, &ZoneSpawnList::zoneId);
    return found != _specs.end() ? &*found : nullptr;
}

std::string SpawnTable::Where(const size_t index, const std::string_view column) const
{
    return std::format("{}:{} {}", _fileName, _lines[index], column);
}

void ClassTable::Load(const Core::CsvFile& file)
{
    _fileName = file.Name();
    _rows.reserve(file.Rows().size());
    _lines.reserve(file.Rows().size());
    for (const auto& line : file.Rows())
    {
        ClassRow row{};
        row.id = ReadClassesId(line);
        row.key = std::string(line.Text("key"));
        row.hp = static_cast<int32_t>(line.Int("hp", 1, 100000));
        row.moveSpeed = line.Float("move_speed", 1.0f, Common::kMaxPlayerMoveSpeed);
        row.maxMp = !file.HasColumn("max_mp") ? 0 : static_cast<int32_t>(line.Int("max_mp", 0, 100000));
        row.hpRegen = !file.HasColumn("hp_regen") ? 0 : static_cast<int32_t>(line.Int("hp_regen", 0, 100000));
        row.mpRegen = !file.HasColumn("mp_regen") ? 0 : static_cast<int32_t>(line.Int("mp_regen", 0, 100000));
        row.basicSkills = ReadClassesBasicSkills(line);
        row.skills = ReadClassesSkills(line);
        if (FindRow(row.id) != nullptr)
        {
            Fail(std::format("{} id {} 가 겹친다", line.Where("id"), std::to_underlying(row.id)));
        }
        _rows.push_back(std::move(row));
        _lines.push_back(line.Line());
    }
    OnLoaded(file);
}

const ClassRow* ClassTable::FindRow(const ClassRow::Key key) const noexcept
{
    const auto found = std::ranges::find(_rows, key, &ClassRow::id);
    return found != _rows.end() ? &*found : nullptr;
}

const ClassSpec* ClassTable::Find(const ClassSpec::Key key) const noexcept
{
    const auto found = std::ranges::find(_specs, key, &ClassSpec::classId);
    return found != _specs.end() ? &*found : nullptr;
}

std::string ClassTable::Where(const size_t index, const std::string_view column) const
{
    return std::format("{}:{} {}", _fileName, _lines[index], column);
}

void SkillTable::Load(const Core::CsvFile& file)
{
    _fileName = file.Name();
    _rows.reserve(file.Rows().size());
    _lines.reserve(file.Rows().size());
    for (const auto& line : file.Rows())
    {
        SkillRow row{};
        row.id = Common::SkillId{static_cast<uint8_t>(line.Int("id", 1, 254))};
        row.shape = ReadSkillsShape(line);
        row.origin = ReadSkillsOrigin(line);
        row.range = line.Float("range", 0.0f, 100.0f);
        row.size = line.Float("size", 0.0f, 100.0f);
        row.angleDeg = line.Float("angle", 0.0f, 360.0f);
        row.width = line.Float("width", 0.0f, 100.0f);
        row.castMs = static_cast<int64_t>(line.Int("cast_ms", 0, 10000));
        row.cooldownMs = static_cast<int64_t>(line.Int("cooldown_ms", 50, 60000));
        row.damage = static_cast<int32_t>(line.Int("damage", 0, 100000));
        row.projectileSpeed = line.Float("projectile_speed", 0.0f, 1000.0f);
        row.maxTargets = static_cast<uint8_t>(line.Int("max_targets", 1, 16));
        row.effect = !file.HasColumn("effect") ? Common::ESkillEffect::None : line.Text("effect").empty() ? Common::ESkillEffect::None : ReadSkillsEffect(line);
        row.durationMs = !file.HasColumn("duration_ms") ? 0 : static_cast<int64_t>(line.Int("duration_ms", 0, 600000));
        row.mpCost = !file.HasColumn("mp_cost") ? 0 : static_cast<int32_t>(line.Int("mp_cost", 0, 10000));
        row.knockback = !file.HasColumn("knockback") ? 0.0f : line.Float("knockback", -30.0f, 30.0f);
        row.hitTimesMs = ReadSkillsHitTimesMs(line);
        row.count = !file.HasColumn("count") ? 1 : static_cast<uint8_t>(line.Int("count", 1, 8));
        row.spreadDeg = !file.HasColumn("spread_deg") ? 0.0f : line.Float("spread_deg", 0.0f, 180.0f);
        row.chainRange = !file.HasColumn("chain_range") ? 0.0f : line.Float("chain_range", 0.0f, 30.0f);
        row.casterMove = !file.HasColumn("caster_move") ? Common::ESkillMove::None : line.Text("caster_move").empty() ? Common::ESkillMove::None : ReadSkillsCasterMove(line);
        row.moveDistance = !file.HasColumn("move_distance") ? 0.0f : line.Float("move_distance", 0.0f, 40.0f);
        row.moveFromMs = !file.HasColumn("move_from_ms") ? 0 : static_cast<int32_t>(line.Int("move_from_ms", 0, 5000));
        row.moveToMs = !file.HasColumn("move_to_ms") ? 0 : static_cast<int32_t>(line.Int("move_to_ms", 0, 5000));
        if (FindRow(row.id) != nullptr)
        {
            Fail(std::format("{} id {} 가 겹친다", line.Where("id"), row.id.Value()));
        }
        _rows.push_back(std::move(row));
        _lines.push_back(line.Line());
    }
    OnLoaded(file);
}

const SkillRow* SkillTable::FindRow(const SkillRow::Key key) const noexcept
{
    const auto found = std::ranges::find(_rows, key, &SkillRow::id);
    return found != _rows.end() ? &*found : nullptr;
}

const Common::SkillSpec* SkillTable::Find(const Common::SkillSpec::Key key) const noexcept
{
    const auto found = std::ranges::find(_specs, key, &Common::SkillSpec::id);
    return found != _specs.end() ? &*found : nullptr;
}

std::string SkillTable::Where(const size_t index, const std::string_view column) const
{
    return std::format("{}:{} {}", _fileName, _lines[index], column);
}

void LevelTable::Load(const Core::CsvFile& file)
{
    _fileName = file.Name();
    _rows.reserve(file.Rows().size());
    _lines.reserve(file.Rows().size());
    for (const auto& line : file.Rows())
    {
        LevelRow row{};
        row.level = static_cast<uint8_t>(line.Int("level", 1, 255));
        row.expToNext = static_cast<int32_t>(line.Int("exp_to_next", 0, 100000000));
        row.hpPct = static_cast<int32_t>(line.Int("hp_pct", 1, 10000));
        row.attackPct = static_cast<int32_t>(line.Int("attack_pct", 1, 10000));
        row.mpPct = !file.HasColumn("mp_pct") ? 100 : static_cast<int32_t>(line.Int("mp_pct", 1, 10000));
        if (FindRow(row.level) != nullptr)
        {
            Fail(std::format("{} 레벨 {} 이 겹친다", line.Where("level"), row.level));
        }
        _rows.push_back(std::move(row));
        _lines.push_back(line.Line());
    }
    OnLoaded(file);
}

const LevelRow* LevelTable::FindRow(const LevelRow::Key key) const noexcept
{
    const auto found = std::ranges::find(_rows, key, &LevelRow::level);
    return found != _rows.end() ? &*found : nullptr;
}

const LevelSpec* LevelTable::Find(const LevelSpec::Key key) const noexcept
{
    const auto found = std::ranges::find(_specs, key, &LevelSpec::level);
    return found != _specs.end() ? &*found : nullptr;
}

std::string LevelTable::Where(const size_t index, const std::string_view column) const
{
    return std::format("{}:{} {}", _fileName, _lines[index], column);
}

void ItemTable::Load(const Core::CsvFile& file)
{
    _fileName = file.Name();
    _rows.reserve(file.Rows().size());
    _lines.reserve(file.Rows().size());
    for (const auto& line : file.Rows())
    {
        ItemRow row{};
        row.id = static_cast<uint16_t>(line.Int("id", 1, 255));
        row.itemType = ReadItemsItemType(line);
        row.stackable = static_cast<uint8_t>(line.Int("stackable", 0, 1));
        row.atk = !file.HasColumn("atk") ? 0 : static_cast<int32_t>(line.Int("atk", 0, 100000));
        row.def = !file.HasColumn("def") ? 0 : static_cast<int32_t>(line.Int("def", 0, 100000));
        row.hp = static_cast<int32_t>(line.Int("hp", 0, 100000));
        row.mp = static_cast<int32_t>(line.Int("mp", 0, 100000));
        row.buyPrice = static_cast<int64_t>(line.Int("buy_price", 0, 1000000000));
        row.sellPrice = static_cast<int64_t>(line.Int("sell_price", 0, 1000000000));
        if (FindRow(row.id) != nullptr)
        {
            Fail(std::format("{} id {} 가 겹친다", line.Where("id"), row.id));
        }
        _rows.push_back(std::move(row));
        _lines.push_back(line.Line());
    }
    OnLoaded(file);
}

const ItemRow* ItemTable::FindRow(const ItemRow::Key key) const noexcept
{
    const auto found = std::ranges::find(_rows, key, &ItemRow::id);
    return found != _rows.end() ? &*found : nullptr;
}

std::string ItemTable::Where(const size_t index, const std::string_view column) const
{
    return std::format("{}:{} {}", _fileName, _lines[index], column);
}

void NpcTable::Load(const Core::CsvFile& file)
{
    _fileName = file.Name();
    _rows.reserve(file.Rows().size());
    _lines.reserve(file.Rows().size());
    for (const auto& line : file.Rows())
    {
        NpcRow row{};
        row.id = static_cast<uint16_t>(line.Int("id", 1, 10000));
        row.zone = Common::ZoneId{static_cast<uint32_t>(line.Int("zone", 1, 10000))};
        row.x = line.Float("x", 0.0f, 100000.0f);
        row.y = line.Float("y", 0.0f, 100000.0f);
        row.role = ReadNpcsRole(line);
        if (FindRow(row.id) != nullptr)
        {
            Fail(std::format("{} id {} 가 겹친다", line.Where("id"), row.id));
        }
        _rows.push_back(std::move(row));
        _lines.push_back(line.Line());
    }
}

const NpcRow* NpcTable::FindRow(const NpcRow::Key key) const noexcept
{
    const auto found = std::ranges::find(_rows, key, &NpcRow::id);
    return found != _rows.end() ? &*found : nullptr;
}

std::string NpcTable::Where(const size_t index, const std::string_view column) const
{
    return std::format("{}:{} {}", _fileName, _lines[index], column);
}

void NpcShopTable::Load(const Core::CsvFile& file)
{
    _fileName = file.Name();
    _rows.reserve(file.Rows().size());
    _lines.reserve(file.Rows().size());
    for (const auto& line : file.Rows())
    {
        NpcShopItemRow row{};
        row.id = static_cast<uint16_t>(line.Int("id", 1, 10000));
        row.npcId = static_cast<uint16_t>(line.Int("npc_id", 1, 10000));
        row.itemId = static_cast<uint16_t>(line.Int("item_id", 1, 255));
        if (FindRow(row.id) != nullptr)
        {
            Fail(std::format("{} 상점 품목 {} 이 겹친다", line.Where("id"), row.id));
        }
        _rows.push_back(std::move(row));
        _lines.push_back(line.Line());
    }
    OnLoaded(file);
}

const NpcShopItemRow* NpcShopTable::FindRow(const NpcShopItemRow::Key key) const noexcept
{
    const auto found = std::ranges::find(_rows, key, &NpcShopItemRow::id);
    return found != _rows.end() ? &*found : nullptr;
}

std::string NpcShopTable::Where(const size_t index, const std::string_view column) const
{
    return std::format("{}:{} {}", _fileName, _lines[index], column);
}

void TrainingAreaTable::Load(const Core::CsvFile& file)
{
    _fileName = file.Name();
    _rows.reserve(file.Rows().size());
    _lines.reserve(file.Rows().size());
    for (const auto& line : file.Rows())
    {
        TrainingAreaRow row{};
        row.id = static_cast<uint16_t>(line.Int("id", 1, 10000));
        row.zone = Common::ZoneId{static_cast<uint32_t>(line.Int("zone", 1, 10000))};
        row.x = line.Float("x", 0.0f, 100000.0f);
        row.y = line.Float("y", 0.0f, 100000.0f);
        row.halfWidth = line.Float("half_width", 1.0f, 100000.0f);
        row.halfHeight = line.Float("half_height", 1.0f, 100000.0f);
        if (FindRow(row.id) != nullptr)
        {
            Fail(std::format("{} 훈련장 {} 이 겹친다", line.Where("id"), row.id));
        }
        _rows.push_back(std::move(row));
        _lines.push_back(line.Line());
    }
}

const TrainingAreaRow* TrainingAreaTable::FindRow(const TrainingAreaRow::Key key) const noexcept
{
    const auto found = std::ranges::find(_rows, key, &TrainingAreaRow::id);
    return found != _rows.end() ? &*found : nullptr;
}

std::string TrainingAreaTable::Where(const size_t index, const std::string_view column) const
{
    return std::format("{}:{} {}", _fileName, _lines[index], column);
}

void GameData::Load(const std::string& dataDir)
{
    const auto path = [&dataDir](const std::string_view file) { return (std::filesystem::path(dataDir) / file).string(); };
    Install(Core::CsvFile::Load(path("zones.csv")), Core::CsvFile::Load(path("monsters.csv")), Core::CsvFile::Load(path("spawns.csv")), Core::CsvFile::Load(path("classes.csv")), Core::CsvFile::Load(path("skills.csv")), Core::CsvFile::Load(path("levels.csv")), Core::CsvFile::Load(path("items.csv")), Core::CsvFile::Load(path("npcs.csv")), Core::CsvFile::Load(path("npc_shop_items.csv")), Core::CsvFile::Load(path("training_areas.csv")));
}

void GameData::LoadFromText(const std::string_view zonesCsv, const std::string_view monstersCsv, const std::string_view spawnsCsv, const std::string_view classesCsv, const std::string_view skillsCsv, const std::string_view levelsCsv, const std::string_view itemsCsv, const std::string_view npcsCsv, const std::string_view npcShopItemsCsv, const std::string_view trainingAreasCsv)
{
    Install(Core::CsvFile::Parse(zonesCsv, "zones.csv"), Core::CsvFile::Parse(monstersCsv, "monsters.csv"), Core::CsvFile::Parse(spawnsCsv, "spawns.csv"), Core::CsvFile::Parse(classesCsv, "classes.csv"), Core::CsvFile::Parse(skillsCsv, "skills.csv"), Core::CsvFile::Parse(levelsCsv, "levels.csv"), Core::CsvFile::Parse(itemsCsv, "items.csv"), Core::CsvFile::Parse(npcsCsv, "npcs.csv"), Core::CsvFile::Parse(npcShopItemsCsv, "npc_shop_items.csv"), Core::CsvFile::Parse(trainingAreasCsv, "training_areas.csv"));
}

void GameData::Install(const Core::CsvFile& zones, const Core::CsvFile& monsters, const Core::CsvFile& spawns, const Core::CsvFile& classes, const Core::CsvFile& skills, const Core::CsvFile& levels, const Core::CsvFile& items, const Core::CsvFile& npcs, const Core::CsvFile& npcShopItems, const Core::CsvFile& trainingAreas)
{
    // 다 만든 뒤에만 전역에 둔다 -- 중간에 던지면 전역은 그대로다.
    std::unique_ptr<GameData> data(new GameData());
    data->_zones.Load(zones);
    data->_monsters.Load(monsters);
    data->_spawns.Load(spawns);
    data->_classes.Load(classes);
    data->_skills.Load(skills);
    data->_levels.Load(levels);
    data->_items.Load(items);
    data->_npcs.Load(npcs);
    data->_npcShopItems.Load(npcShopItems);
    data->_trainingAreas.Load(trainingAreas);
    data->CheckRefs();
    data->PostLoad();
    s_instance = std::move(data);
}

void GameData::CheckRefs() const
{
    for (size_t index = 0; index < _monsters.Rows().size(); ++index)
    {
        const auto& row = _monsters.Rows()[index];
        if (row.dropItem.has_value() && _items.FindRow(*row.dropItem) == nullptr)
        {
            Fail(std::format("{} items.csv 에 없는 아이템 {}", _monsters.Where(index, "drop_item"), *row.dropItem));
        }
    }

    for (size_t index = 0; index < _spawns.Rows().size(); ++index)
    {
        const auto& row = _spawns.Rows()[index];
        if (_zones.FindRow(row.zone) == nullptr)
        {
            Fail(std::format("{} zones.csv 에 없는 존 {}", _spawns.Where(index, "zone"), row.zone.Value()));
        }
        if (_monsters.FindRow(row.monster) == nullptr)
        {
            Fail(std::format("{} monsters.csv 에 없는 id {}", _spawns.Where(index, "monster"), row.monster));
        }
    }

    for (size_t index = 0; index < _classes.Rows().size(); ++index)
    {
        const auto& row = _classes.Rows()[index];
        for (const auto item : row.basicSkills)
        {
            if (_skills.FindRow(item) == nullptr)
            {
                Fail(std::format("{} skills.csv 에 없는 기술 {}", _classes.Where(index, "basic_skills"), item.Value()));
            }
        }
        for (const auto item : row.skills)
        {
            if (_skills.FindRow(item) == nullptr)
            {
                Fail(std::format("{} skills.csv 에 없는 기술 {}", _classes.Where(index, "skills"), item.Value()));
            }
        }
    }

    for (size_t index = 0; index < _npcs.Rows().size(); ++index)
    {
        const auto& row = _npcs.Rows()[index];
        if (_zones.FindRow(row.zone) == nullptr)
        {
            Fail(std::format("{} zones.csv 에 없는 존 {}", _npcs.Where(index, "zone"), row.zone.Value()));
        }
    }

    for (size_t index = 0; index < _npcShopItems.Rows().size(); ++index)
    {
        const auto& row = _npcShopItems.Rows()[index];
        if (_npcs.FindRow(row.npcId) == nullptr)
        {
            Fail(std::format("{} npcs.csv 에 없는 NPC {}", _npcShopItems.Where(index, "npc_id"), row.npcId));
        }
        if (_items.FindRow(row.itemId) == nullptr)
        {
            Fail(std::format("{} items.csv 에 없는 아이템 {}", _npcShopItems.Where(index, "item_id"), row.itemId));
        }
    }

    for (size_t index = 0; index < _trainingAreas.Rows().size(); ++index)
    {
        const auto& row = _trainingAreas.Rows()[index];
        if (_zones.FindRow(row.zone) == nullptr)
        {
            Fail(std::format("{} zones.csv 에 없는 존 {}", _trainingAreas.Where(index, "zone"), row.zone.Value()));
        }
    }
}

void GameData::Unload() noexcept
{
    s_instance.reset();
}

bool GameData::IsLoaded() noexcept
{
    return s_instance != nullptr;
}

const GameData& GetGameData()
{
    if (!s_instance)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, "GameData::Load 전에 GetGameData 를 불렀다");
    }
    return *s_instance;
}
