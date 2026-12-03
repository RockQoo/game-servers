#include "pch.h"
#include "World/MailCache.h"

#include "Server/Core/Src/Packet/BinaryReader.h"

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

bool MailCache::Verify(const Common::EMailTask subTask, const std::span<const byte> taskPayload) const
{
    // **앞의 mailId 만 읽으면 된다.** 뒤 필드는 내용이지 유/무 판정에 쓰이지 않는다.
    Core::BinaryReader binaryReader(taskPayload);
    Common::MailId mailId{};
    if (!binaryReader.Read(mailId))
    {
        return false;
    }

    switch (subTask)
    {
    // 추가의 Prev 는 "그 우편이 없었다" 다 -- 캐시에 이미 있으면 어긋난 것이다.
    case Common::EMailTask::Added:   return !_mails.contains(mailId);

    // 삭제의 Prev 는 지워진 원본이다 -- 캐시에 없으면 없는 것을 지운 것이다.
    case Common::EMailTask::Removed: return _mails.contains(mailId);

    default: return false;
    }
}

void MailCache::Apply(const Common::EMailTask subTask, const std::span<const byte> taskPayload,
                      const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands)
{
    Core::BinaryReader binaryReader(taskPayload);
    Common::MailId mailId{};
    std::string title;
    std::string body;
    int64_t sendUt{};
    int64_t endUt{};
    if (!binaryReader.Read(mailId) || !binaryReader.ReadString(title) || !binaryReader.ReadString(body)
        || !binaryReader.Read(sendUt) || !binaryReader.Read(endUt))
    {
        return;
    }

    switch (subTask)
    {
    case Common::EMailTask::Added:
        {
            _mails.insert_or_assign(mailId, Common::MailInfo{mailId, title, body, sendUt, endUt});

            // mailId 는 존이 이미 확정한 RUID 다 -- DB 의 IDENTITY 를 기다리지 않으므로
            // 클라이언트는 벌써 이 id 로 우편을 들고 있다.
            commands.push_back(Core::DbCommand{"dbo.usp_mails_upsert",
                {mailId.Value(), playerId.Value(), std::move(title), std::move(body), sendUt, endUt}});
        }
        break;

    case Common::EMailTask::Removed:
        {
            _mails.erase(mailId);

            // 행을 지우지 않고 삭제 시각만 남긴다(Sql/mails.sql 의 규칙 5).
            commands.push_back(Core::DbCommand{"dbo.usp_mails_delete", {mailId.Value(), NowUt()}});
        }
        break;

    default:
        LOG.Warning(ELogCategory::Db, "알 수 없는 Mail 세부 태스크")
            .KV("PlayerId", playerId).KV("SubTask", static_cast<uint32_t>(subTask));
        break;
    }
}

void MailCache::OutEnterZone(Common::W2ZEnterZone& packet) const
{
    // 맵을 벡터로 옮긴다. 와이어에는 순서가 있어야 하고, 어느 순서로 자를지는 패킷이
    // 정한다(W2ZEnterZone::Serialize 의 바이트 예산).
    packet.mails.clear();
    packet.mails.reserve(_mails.size());
    for (const auto& [mailId, info] : _mails)
    {
        packet.mails.push_back(info);
    }
}
