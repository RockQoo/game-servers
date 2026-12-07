#pragma once

#include "Server/Core/Src/Db/DbCommand.h"

#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/MailInfo.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/WorldPackets.h"

// World 가 들고 있는 그 사람의 우편함 **거울**.
//
// **판정하지 않는다.** 줄 수 있는 우편인지 상한에 걸리는지는 존이 이미 정했고, 여기는 그
// 결과를 반영해 다음 존에 그대로 넘겨줄 뿐이다 -- 존의 `MailModel` 과 이름을 다르게 둔 이유가
// 이것이다(저쪽은 게임 로직, 이쪽은 캐시).
//
// **스레드 규약**: PlayerInfo 의 ③(그 사람 레인 전용)이라 락이 없다. owner 가 playerId 라
// 그 사람의 스트림이 한 레인에서 순서대로 돈다.
class MailCache final
{
public:
    // 로그인 적재. **자기 결과 집합만 받는다** -- 몇 번째 집합인지는 PlayerInfo 가 안다.
    [[nodiscard]] bool LoadFrom(const Core::DbResultSet& rows);

    // 태스크(MailAdd·MailDel, 본문 = MailInfo New + Prev)의 Prev 가 이 캐시와 맞는지 본다. **반영하지 않는다** -- 스트림 전체를
    // 버릴지 먼저 정해야 하므로 검사와 반영이 두 패스로 갈린다(PlayerInfo::VerifyUnitOfWork). 거절이면 이유를 돌려준다:
    // 본문을 못 읽음 Malformed, 모르는 세부 종류 UnknownKind, 캐시와 어긋남 Mismatch(Common::ETaskVerifyResult).
    [[nodiscard]] Common::ETaskVerifyResult Verify(const Common::TaskRecord& task) const;

    // Verify 가 Mismatch 로 거절한 태스크의 New·Prev 와 이 캐시의 같은 자리 값(로그용, PlayerInfo::VerifyUnitOfWork 의 Error 한 줄).
    // 본문을 못 읽으면 Common::TaskVerifyValues::Unreadable().
    [[nodiscard]] Common::TaskVerifyValues DescribeForLog(const Common::TaskRecord& task) const;

    // 존이 올린 태스크 하나를 메모리와 DB 양쪽에 반영한다. **메모리가 먼저**다
    // (PlayerInfo::ApplyUnitOfWork 주석).
    void Apply(const Common::TaskRecord& task, const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands);

    // 존 입장 패킷에 싣는다. 캐시를 실어 보내지 않으면 전입한 존이 빈 우편함으로 시작한다.
    void OutEnterZone(Common::W2ZEnterZone& packet) const;

    [[nodiscard]] size_t Count() const noexcept { return _mails.size(); }

private:
    std::unordered_map<Common::MailId, Common::MailInfo> _mails;
};
