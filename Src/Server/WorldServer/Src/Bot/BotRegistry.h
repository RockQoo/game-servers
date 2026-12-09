#pragma once

#include "Server/Core/Src/Network/Session.h"
#include "Server/Common/Gen/BotWorld.h"
#include "Server/Common/Gen/Ids.h"

// BotServer 링크 하나와 그 링크가 알려 준 것(오프라인 토큰, 개발 봇 계정 이름). 여러 레인(봇 링크·사람 BASIC·DB 콜백)이 같이 보므로 잠근다.
// 링크가 끊기면 다 잊는다: 토큰을 쓸 봇이 없고, 개발 봇 이름을 남겨 두면 다음 BotServer 가 알리지 않은 이름도 봇으로 표시된다.
// 자세히: Docs/offline-mode.html
class BotRegistry final
{
public:
    using Clock = std::chrono::steady_clock;

    struct Ticket
    {
        Common::OfflineToken token;
        Clock::time_point expiresAt;
        std::string playerName;
    };

    explicit BotRegistry(const std::chrono::milliseconds ticketTtl) : _ticketTtl(ticketTtl) {}

    // 새 링크가 앞 링크를 밀어낸다(BotServer 는 하나). 밀린 링크 몫도 잊는다.
    void SetLink(const Core::Session::SPtr& link);

    // 지금 링크일 때만 잊는다(늦게 온 옛 링크의 끊김이 새 링크 몫을 지우지 않게). 버린 토큰 수를 돌려준다.
    size_t ClearLink(Core::SessionId linkId);

    [[nodiscard]] Core::Session::SPtr GetLink() const;

    // 같은 사람이 다시 시작하면 앞 토큰은 버린다.
    [[nodiscard]] Common::OfflineToken IssueTicket(Common::PlayerId playerId, const std::string& playerName, Clock::time_point now);

    // 맞고 아직 유효하면 그 계정 이름. 지우지 않는다(같은 계정의 앞 접속이 남아 306 으로 다시 올 수 있다).
    [[nodiscard]] std::optional<std::string> PeekTicket(Common::PlayerId playerId, const Common::OfflineToken& token,
                                                        Clock::time_point now) const;

    // 맞고 유효하면 지우고 true(1회용). 인증 확정 직전에 부른다.
    [[nodiscard]] bool TryConsumeTicket(Common::PlayerId playerId, const Common::OfflineToken& token, Clock::time_point now);

    // 지금 링크가 보낸 것만 받는다.
    void AddDevBotName(Core::SessionId linkId, const std::string& playerName);
    [[nodiscard]] bool IsDevBotName(const std::string& playerName) const;

    [[nodiscard]] size_t TicketCount() const;

private:
    [[nodiscard]] bool Matches(const Ticket& ticket, const Common::OfflineToken& token, Clock::time_point now) const noexcept;

    const std::chrono::milliseconds _ticketTtl;

    mutable std::mutex _mutex;
    Core::Session::SPtr _link;
    std::unordered_map<int64_t, Ticket> _tickets;
    std::unordered_set<std::string> _devBotNames;

    // 토큰은 추측할 수 없어야 한다: random_device 로 씨앗을 받고, 128비트라 맞혀 들어오는 일은 셈에 넣지 않는다.
    std::mt19937_64 _random{std::random_device{}()};
};
