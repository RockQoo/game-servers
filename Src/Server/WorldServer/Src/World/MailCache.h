#pragma once

#include "Server/Core/Src/Db/DbCommand.h"

#include "Server/Common/Src/Ids.h"
#include "Server/Common/Gen/Info.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

// 판정하지 않는 거울이다: 상한 등은 존이 이미 정했고 여기는 반영해 다음 존에 넘길 뿐이다(그래서 존의 MailModel 과 이름이 다르다).
// 전제: PlayerInfo 의 ③(그 사람 레인 전용)이라 잠금이 없다.
class MailCache final
{
public:
    // 자기 결과 집합만 받는다(몇 번째 집합인지는 PlayerInfo 가 안다).
    [[nodiscard]] bool TryLoadFrom(const Core::DbResultSet& rows);

    // 반영하지 않는다: 스트림 전체를 버릴지 먼저 정해야 해서 검사와 반영이 두 패스다(PlayerInfo::IsUnitOfWorkValid).
    [[nodiscard]] Common::ETaskVerifyResult Verify(const Common::TaskRecord& task) const;

    // 로그용(Verify 가 Mismatch 로 거절했을 때).
    [[nodiscard]] Common::TaskVerifyValues DescribeForLog(const Common::TaskRecord& task) const;

    // 메모리가 먼저다(PlayerInfo::ApplyUnitOfWork 주석).
    void Apply(const Common::TaskRecord& task, const Common::PlayerId playerId, std::vector<Core::DbCommand>& commands);

    // 실어 보내지 않으면 전입한 존이 빈 우편함으로 시작한다.
    void OutEnterZone(Common::W2ZEnterZone& packet) const;

    [[nodiscard]] size_t Count() const noexcept { return _mails.size(); }

private:
    std::unordered_map<Common::MailId, Common::MailInfo> _mails;
};
