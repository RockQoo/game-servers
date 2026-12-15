#pragma once

#include "Server/Core/Src/Base/SecureRandom.h"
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
        Common::BotToken token;
        Clock::time_point expiresAt;
        std::string playerName;
    };

    explicit BotRegistry(const std::chrono::milliseconds ticketTtl) : _ticketTtl(ticketTtl) {}

    // 링크가 없을 때만 받는다(먼저 온 쪽을 지킨다). 밀어내면 9300 에 붙었다 끊는 연결 하나가 살아 있는 BotServer 링크를 잊게 하고,
    // BotServer 는 자기 링크가 살아 있어 다시 붙지 않는다. 앞 링크가 정말 끊겼으면 ClearLink 뒤 다음 연결을 받는다.
    [[nodiscard]] bool TryTakeLink(const Core::Session::SPtr& link);

    // 지금 링크일 때만 잊는다(늦게 온 옛 링크의 끊김이 새 링크 몫을 지우지 않게). 버린 토큰 수를 돌려준다.
    size_t ClearLink(Core::SessionId linkId);

    [[nodiscard]] Core::Session::SPtr GetLink() const;

    // 쓰지 않았고 아직 유효한 토큰이 있다.
    [[nodiscard]] bool HasTicket(Common::PlayerId playerId, Clock::time_point now) const;

    struct IssuedTicket
    {
        Common::BotToken token;
        // 토큰이 속한 링크. 이 링크로만 보낸다: 그 사이 링크가 바뀌었으면 토큰은 지워졌고 이 링크는 닫혀 보내기가 실패한다.
        Core::Session::SPtr link;
    };

    // 링크가 있을 때만 토큰을 만들고 그 링크를 같이 돌려준다(잠금 한 번). 앞 토큰이 남았으면(시간이 지나 HasTicket 이 거짓) 덮어쓴다.
    // 발급과 링크 읽기를 나누면 그 사이 링크가 바뀌어 지워진 토큰을 새 링크로 보내고 성공이라 답한다.
    [[nodiscard]] std::optional<IssuedTicket> IssueTicketOnLink(Common::PlayerId playerId,
                                                                const std::string& playerName, Clock::time_point now);

    // 맞고 아직 유효하면 그 계정 이름. 지우지 않는다(같은 계정의 앞 접속이 남아 306 으로 다시 올 수 있다).
    [[nodiscard]] std::optional<std::string> PeekTicket(Common::PlayerId playerId, const Common::BotToken& token,
                                                        Clock::time_point now) const;

    // 쓰지 않은 토큰을 버린다: 보내지 못한 시작, 봇보다 먼저 들어온 유저(늦게 온 봇이 유저를 밀어내지 않게).
    void CancelTicket(Common::PlayerId playerId);

    // 맞고 유효하면 지우고 true(1회용). 인증 확정 직전에 부른다.
    [[nodiscard]] bool TryConsumeTicket(Common::PlayerId playerId, const Common::BotToken& token,
                                        Clock::time_point now);

    // 지금 링크가 보낸 것만 받는다.
    void AddDevBot(Core::SessionId linkId, const std::string& playerName, const Common::BotToken& token);
    // 이름만으로는 아니다: 사람이 그 이름의 계정을 먼저 만들 수 있다. 그 접속이 BotServer 가 알린 값을 보였어야 한다.
    [[nodiscard]] bool IsDevBot(const std::string& playerName, const std::optional<Common::BotToken>& proof) const;

    [[nodiscard]] size_t TicketCount() const;

private:
    [[nodiscard]] bool IsMatching(const Ticket& ticket, const Common::BotToken& token,
                                  Clock::time_point now) const noexcept;
    [[nodiscard]] static bool IsSameToken(const Common::BotToken& left, const Common::BotToken& right) noexcept;

    const std::chrono::milliseconds _ticketTtl;

    mutable std::mutex _mutex;
    Core::Session::SPtr _link;
    std::unordered_map<int64_t, Ticket> _tickets;
    std::unordered_map<std::string, Common::BotToken> _devBots;
};
