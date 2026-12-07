#include "pch.h"
#include "World/MailCache.h"


namespace
{
    // 현재 시각(유닉스 초). 우편 삭제 시각처럼 DB 에 남기는 값에 쓴다.
    [[nodiscard]] int64_t NowUt()
    {
        return std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    }
}

bool MailCache::LoadFrom(const Core::DbResultSet& rows)
{
    _mails.clear();
    for (const auto& row : rows)
    {
        const auto mailIdValue = Core::GetInt64(row, 0);
        auto title = Core::GetString(row, 1);
        auto body = Core::GetString(row, 2);
        const auto sendUt = Core::GetInt64(row, 3);
        const auto endUt = Core::GetInt64(row, 4);
        if (!mailIdValue || !title || !body || !sendUt || !endUt)
        {
            LOG.Error(ELogCategory::Db, "우편 적재 컬럼 형태가 예상과 다르다");
            return false;
        }

        // DB 에서 읽은 정수를 타입 있는 id 로 바꾸는 자리다 -- StrongId 생성자가 explicit 인
        // 덕분에 이 경계가 코드에 드러난다(그냥 흘러들어오지 않는다).
        const Common::MailId mailId{*mailIdValue};
        _mails.emplace(mailId, Common::MailInfo{mailId, std::move(*title), std::move(*body), *sendUt, *endUt});
    }

    return true;
}

Common::ETaskVerifyResult MailCache::Verify(const Common::TaskRecord& task) const
{
    switch (static_cast<Common::ETaskType>(task.kind))
    {
    case Common::ETaskType::MailAdd:
        {
            // 추가의 Prev 는 빈 값("그 우편이 없었다")이다 -- 새 우편(New)의 mailId 가 캐시에 이미 있으면 어긋난 것이다.
            const auto mail = Common::ReadTask<Common::MailAddTask>(task);
            if (!mail)
            {
                return Common::ToVerifyResult(mail.error());
            }

            return mail->New().IsValid() && !mail->Prev().IsValid() && !_mails.contains(mail->New().mailId)
                ? Common::ETaskVerifyResult::Ok : Common::ETaskVerifyResult::Mismatch;
        }

    case Common::ETaskType::MailDel:
        {
            // 삭제의 New 는 빈 값("그 우편이 없어졌다"), Prev 는 지워진 원본 전체다 -- 캐시의 그 우편과 통째로 같아야 한다
            // (없으면 없는 것을 지운 것, 제목·본문·시각이 다르면 존과 World 가 어긋난 것이다. 존은 이 Prev 로 되돌린다).
            const auto mail = Common::ReadTask<Common::MailDelTask>(task);
            if (!mail)
            {
                return Common::ToVerifyResult(mail.error());
            }

            if (mail->New().IsValid())
            {
                return Common::ETaskVerifyResult::Mismatch;
            }

            const auto it = _mails.find(mail->Prev().mailId);
            return it != _mails.end() && it->second == mail->Prev() ? Common::ETaskVerifyResult::Ok : Common::ETaskVerifyResult::Mismatch;
        }

    default:
        return Common::ETaskVerifyResult::UnknownKind;
    }
}

Common::TaskVerifyValues MailCache::DescribeForLog(const Common::TaskRecord& task) const
{
    // 제목·본문은 글 대신 바이트 수만 적는다(로그 한 줄이 길어지지 않게, Common::TaskVerifyValues 주석).
    const auto describe = [](const Common::MailInfo& info) {
        return info.IsValid() ? std::format("mailId={} titleBytes={} bodyBytes={} sendUt={} endUt={}", info.mailId.Value(),
                                            info.title.size(), info.body.size(), info.sendUt, info.endUt)
                              : std::string("없음");
    };
    const auto describeCached = [&](const Common::MailId mailId) {
        const auto it = _mails.find(mailId);
        return it != _mails.end() ? describe(it->second) : std::format("mailId={} 없음", mailId.Value());
    };

    // Verify 와 같은 자리를 본다: 추가는 New 의 mailId(캐시에 없어야 한다), 삭제는 Prev 의 mailId(캐시와 같아야 한다).
    switch (static_cast<Common::ETaskType>(task.kind))
    {
    case Common::ETaskType::MailAdd:
        if (const auto mail = Common::ReadTask<Common::MailAddTask>(task))
        {
            return {describe(mail->New()), describe(mail->Prev()), describeCached(mail->New().mailId)};
        }
        break;

    case Common::ETaskType::MailDel:
        if (const auto mail = Common::ReadTask<Common::MailDelTask>(task))
        {
            return {describe(mail->New()), describe(mail->Prev()), describeCached(mail->Prev().mailId)};
        }
        break;

    default:
        break;
    }

    return {"읽기 실패", "읽기 실패", "읽기 실패"};
}

void MailCache::Apply(const Common::TaskRecord& task, const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands)
{
    switch (static_cast<Common::ETaskType>(task.kind))
    {
    case Common::ETaskType::MailAdd:
        if (auto mail = Common::ReadTask<Common::MailAddTask>(task))
        {
            // mailId 는 존이 이미 확정한 RUID 다 -- DB 의 IDENTITY 를 기다리지 않으므로
            // 클라이언트는 벌써 이 id 로 우편을 들고 있다. 읽은 우편은 DB 명령에 값을 복사한 뒤 캐시로 옮긴다(본문 복사 한 번 줄임).
            auto info = std::move(*mail).TakeNew();
            commands.push_back(Core::DbCommand{"dbo.usp_mails_upsert",
                {info.mailId.Value(), playerId.Value(), info.title, info.body, info.sendUt, info.endUt}});
            const auto mailId = info.mailId;
            _mails.insert_or_assign(mailId, std::move(info));
        }
        break;

    case Common::ETaskType::MailDel:
        if (const auto mail = Common::ReadTask<Common::MailDelTask>(task))
        {
            const auto mailId = mail->Prev().mailId;
            _mails.erase(mailId);

            // 행을 지우지 않고 삭제 시각만 남긴다(Src/Server/Sql/mails.sql 의 규칙 5).
            commands.push_back(Core::DbCommand{"dbo.usp_mails_delete", {mailId.Value(), NowUt()}});
        }
        break;

    default:
        LOG.Warning(ELogCategory::Db, "알 수 없는 Mail 태스크")
            .KV("PlayerId", playerId).KV("TaskKind", task.kind);
        break;
    }
}

void MailCache::OutEnterZone(Common::W2ZEnterZone& packet) const
{
    // 맵을 벡터로 옮긴다. 어느 순서로 얼마나 실을지는 보내는 쪽이 정한다(BasicProcessor 의 바이트 예산).
    packet.mails.clear();
    packet.mails.reserve(_mails.size());
    for (const auto& [mailId, info] : _mails)
    {
        packet.mails.push_back(info);
    }
}
