#include "pch.h"
#include "World/PlayerInfo.h"


bool PlayerInfo::LoadFrom(const Core::DbResult& dbResult)
{
    // 집합 번호는 usp_players_load 의 SELECT 순서와 맺은 계약이고 이 함수 밖으로 나가지 않는다.
    return mailCache.LoadFrom(Core::SetAt(dbResult, 0))
        && currencyCache.LoadFrom(Core::SetAt(dbResult, 1))
        && itemCache.LoadFrom(Core::SetAt(dbResult, 2))
        && LoadClassFrom(Core::SetAt(dbResult, 3))
        && levelCache.LoadFrom(Core::SetAt(dbResult, 3));   // 직업과 같은 ④ 행
}

bool PlayerInfo::LoadClassFrom(const Core::DbResultSet& rows)
{
    // 직업 없이 들여보내면 존이 수치를 못 고른다. DB CHECK 가 막으므로 걸리면 SP·스키마가 이 빌드와 어긋난 것이다(setup-db.ps1 다시).
    const auto value = rows.empty() ? std::nullopt : Core::GetInt64(rows.front(), 0);
    const auto loaded = static_cast<Common::ECharacterClass>(value.value_or(0));
    if (!value || *value < 0 || *value > 255 || !Common::IsPlayableClass(loaded))
    {
        LOG.Error(ELogCategory::Db, "직업 적재 실패 -- usp_players_load ④ 집합이 없거나 모르는 class_id")
            .KV("Rows", rows.size()).KV("ClassId", value.value_or(-1));
        return false;
    }

    characterClass = loaded;
    return true;
}

void PlayerInfo::OutEnterZone(Common::W2ZEnterZone& packet) const
{
    packet.characterClass = characterClass;
    packet.botKind = botKind;
    packet.moveRejects = moveRejects;
    levelCache.OutEnterZone(packet);
    mailCache.OutEnterZone(packet);
    currencyCache.OutEnterZone(packet);
    itemCache.OutEnterZone(packet);
}

bool PlayerInfo::VerifyUnitOfWork(const Common::Z2WUnitOfWorkStream& stream) const
{
    for (size_t taskIndex = 0; taskIndex < stream.tasks.size(); ++taskIndex)
    {
        const auto& task = stream.tasks[taskIndex];

        // 모르는 카테고리는 통과시키지 않는다: 모르는 변경을 반영하면 그 뒤 검사가 전부 의미를 잃는다.
        auto result = Common::ETaskVerifyResult::UnknownKind;
        switch (Common::CategoryOf(task.kind))
        {
        case Common::ETaskCategory::Mail:
            result = mailCache.Verify(task);
            break;

        case Common::ETaskCategory::Currency:
            result = currencyCache.Verify(task);
            break;

        case Common::ETaskCategory::Item:
            result = itemCache.Verify(task);
            break;

        case Common::ETaskCategory::Level:
            result = levelCache.Verify(task);
            break;

        default:
            break;
        }

        if (result != Common::ETaskVerifyResult::Ok)
        {
            // 이 줄이 유일한 흔적이다: 존은 이미 결과를 보냈고 Z2W 는 단방향이라 되돌릴 길이 없다(RequestId 로 존 로그와 짝짓는다).
            // Malformed·UnknownKind 는 존과 빌드가 다른 것, Mismatch 는 상태 갈림이라 그 자리 값을 같은 줄에 싣는다.
            const auto values = result == Common::ETaskVerifyResult::Mismatch ? DescribeForLog(task)
                                                                              : Common::TaskVerifyValues::NotApplicable();
            LOG.Error(ELogCategory::Db, "태스크가 World 캐시와 어긋나 스트림 전체를 버린다")
                .KV("PlayerId", GetPlayerId()).KV("RequestId", stream.requestId)
                .KV("TaskIndex", taskIndex).KV("TaskKind", task.kind).KV("Reason", Common::ToString(result))
                .KV("New", values.next).KV("Prev", values.prev).KV("Cached", values.cached);
            return false;
        }
    }

    return true;
}

Common::TaskVerifyValues PlayerInfo::DescribeForLog(const Common::TaskRecord& task) const
{
    switch (Common::CategoryOf(task.kind))
    {
    case Common::ETaskCategory::Mail:     return mailCache.DescribeForLog(task);
    case Common::ETaskCategory::Currency: return currencyCache.DescribeForLog(task);
    case Common::ETaskCategory::Item:     return itemCache.DescribeForLog(task);
    case Common::ETaskCategory::Level:    return levelCache.DescribeForLog(task);
    default:                              return Common::TaskVerifyValues::NotApplicable();
    }
}

void PlayerInfo::ApplyUnitOfWork(const Common::Z2WUnitOfWorkStream& stream, std::vector<Core::DbCommand>& commands)
{
    for (const auto& task : stream.tasks)
    {
        // 여기서는 카테고리로 캐시만 고르고 세부 종류·본문 읽기는 그 캐시가 한다.
        switch (Common::CategoryOf(task.kind))
        {
        case Common::ETaskCategory::Mail:
            mailCache.Apply(task, GetPlayerId(), commands);
            break;

        case Common::ETaskCategory::Currency:
            currencyCache.Apply(task, GetPlayerId(), commands);
            break;

        case Common::ETaskCategory::Item:
            itemCache.Apply(task, GetPlayerId(), commands);
            break;

        case Common::ETaskCategory::Level:
            levelCache.Apply(task, GetPlayerId(), commands);
            break;

        default:
            LOG.Warning(ELogCategory::Db, "알 수 없는 태스크 카테고리")
                .KV("ClientSessionId", clientSessionId).KV("PlayerId", GetPlayerId())
                .KV("Kind", task.kind);
            break;
        }
    }
}
