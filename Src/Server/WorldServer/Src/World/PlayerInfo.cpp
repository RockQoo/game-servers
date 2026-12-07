#include "pch.h"
#include "World/PlayerInfo.h"


bool PlayerInfo::LoadFrom(const Core::DbResult& dbResult)
{
    // **결과 집합 번호가 usp_players_load 의 SELECT 순서와 맺은 계약이다.** 콘텐츠가 늘면
    // 여기에 한 줄이 붙고, 번호는 이 함수 밖으로 나가지 않는다.
    return mailCache.LoadFrom(Core::SetAt(dbResult, 0))
        && currencyCache.LoadFrom(Core::SetAt(dbResult, 1))
        && itemCache.LoadFrom(Core::SetAt(dbResult, 2))
        && LoadClassFrom(Core::SetAt(dbResult, 3))
        && levelCache.LoadFrom(Core::SetAt(dbResult, 3));   // 같은 ④ 행의 level·exp 열
}

bool PlayerInfo::LoadClassFrom(const Core::DbResultSet& rows)
{
    // ④ 플레이어 행(class_id) 하나. 없거나 모르는 값이면 적재 실패로 끊는다 -- 직업 없이 들여보내면 존이 수치를 못 고른다.
    // DB 의 CHECK(ck_players_class)가 1·2 만 받으므로 여기 걸리면 SP·스키마가 이 빌드와 어긋난 것이다(setup-db.ps1 을 다시 돌린다).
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

        // 모르는 카테고리는 통과시키지 않는다 -- 무엇인지 모르는 변경을 캐시에 반영하면 그 뒤의 검사가 전부 의미를 잃는다.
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
            // **왜 버렸는지는 이 줄이 유일한 흔적이다.** 존은 이미 클라이언트에 결과를 보낸 뒤이고, World 가 "안 받았다"를
            // 되돌릴 경로가 없다(Z2W 는 단방향 보고). RequestId 가 존 로그의 같은 요청과 짝을 맞추는 끈이다.
            // 원인은 Reason 하나로 가른다(3차 리뷰 C1-02): Malformed·UnknownKind 는 존과 빌드가 다른 것, Mismatch 는 본문은 읽혔는데
            // New·Prev 가 캐시와 어긋난 것(상태 갈림)이다.
            // **거절은 일어나면 안 되는 일(버그 신호)이다**(리뷰 C1-02, 2026-12-07 결정). 나오면 원인을 쫓으므로 Mismatch 는 그 자리 값
            // (태스크 New·Prev, 캐시 값)을 같은 줄에 싣는다 -- 어느 쪽이 먼저 갈렸는지를 이 줄 하나로 본다.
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
    // VerifyUnitOfWork 와 같은 카테고리 분기로 그 캐시에 묻는다.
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
        // taskKind는 "상위 8비트 = 콘텐츠 카테고리 / 하위 8비트 = 세부 동작"이라
        // (Src/Server/Common/Src/TaskKind.h) 여기서는 카테고리로 캐시를 고르고, 세부 종류와 본문 읽기(Common::ReadTask)는
        // 그 캐시가 한다. 콘텐츠가 늘면 case가 하나씩 붙을 뿐, 태스크를 실어 나르는 Core::UnitOfWork(Core)는
        // 여전히 이 의미를 몰라도 된다.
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
