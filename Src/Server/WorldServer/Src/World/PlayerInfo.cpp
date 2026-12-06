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

        bool verified = false;
        switch (Common::CategoryOf(task.kind))
        {
        case Common::ETaskCategory::Mail:
            verified = mailCache.Verify(static_cast<Common::EMailTask>(Common::SubTaskOf(task.kind)),
                                        task.payload);
            break;

        case Common::ETaskCategory::Currency:
            verified = currencyCache.Verify(task.payload);
            break;

        case Common::ETaskCategory::Item:
            verified = itemCache.Verify(static_cast<Common::EItemTask>(Common::SubTaskOf(task.kind)), task.payload);
            break;

        case Common::ETaskCategory::Level:
            verified = levelCache.Verify(task.payload);
            break;

        default:
            // 모르는 카테고리는 통과시키지 않는다 -- 무엇인지 모르는 변경을 캐시에 반영하면
            // 그 뒤의 검사가 전부 의미를 잃는다.
            break;
        }

        if (!verified)
        {
            // **왜 버렸는지는 이 줄이 유일한 흔적이다.** 존은 이미 클라이언트에 결과를 보낸
            // 뒤이고, World 가 "안 받았다"를 되돌릴 경로가 없다(Z2W 는 단방향 보고).
            // RequestId 가 존 로그의 같은 요청과 짝을 맞추는 끈이다.
            LOG.Error(ELogCategory::Db, "태스크가 World 캐시와 어긋나 스트림 전체를 버린다")
                .KV("PlayerId", GetPlayerId()).KV("RequestId", stream.requestId)
                .KV("TaskIndex", taskIndex).KV("TaskKind", task.kind);
            return false;
        }
    }

    return true;
}

void PlayerInfo::ApplyUnitOfWork(const Common::Z2WUnitOfWorkStream& stream, std::vector<Core::DbCommand>& commands)
{
    for (const auto& task : stream.tasks)
    {
        // taskKind는 "상위 8비트 = 콘텐츠 카테고리 / 하위 8비트 = 세부 동작"이라
        // (Src/Server/Common/Src/TaskKind.h) 여기서 2단으로 분기한다. 콘텐츠가 늘면
        // case가 하나씩 붙을 뿐, 태스크를 실어 나르는 Core::UnitOfWork(Core)는
        // 여전히 이 의미를 몰라도 된다.
        switch (Common::CategoryOf(task.kind))
        {
        case Common::ETaskCategory::Mail:
            mailCache.Apply(static_cast<Common::EMailTask>(Common::SubTaskOf(task.kind)),
                            task.payload, GetPlayerId(), commands);
            break;

        case Common::ETaskCategory::Currency:
            currencyCache.Apply(task.payload, GetPlayerId(), commands);
            break;

        case Common::ETaskCategory::Item:
            itemCache.Apply(static_cast<Common::EItemTask>(Common::SubTaskOf(task.kind)), task.payload, GetPlayerId(), commands);
            break;

        case Common::ETaskCategory::Level:
            levelCache.Apply(task.payload, GetPlayerId(), commands);
            break;

        default:
            LOG.Warning(ELogCategory::Db, "알 수 없는 태스크 카테고리")
                .KV("ClientSessionId", clientSessionId).KV("PlayerId", GetPlayerId())
                .KV("Kind", task.kind);
            break;
        }
    }
}
