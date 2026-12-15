#include "pch.h"
#include "Bot/BotRegistry.h"

bool BotRegistry::TryTakeLink(const Core::Session::SPtr& link)
{
    const std::lock_guard lock(_mutex);
    if (_link)
    {
        return false;
    }
    _link = link;
    _tickets.clear();
    _devBots.clear();
    return true;
}

size_t BotRegistry::ClearLink(const Core::SessionId linkId)
{
    const std::lock_guard lock(_mutex);
    if (!_link || _link->Id() != linkId)
    {
        return 0;
    }
    const auto dropped = _tickets.size();
    _link.reset();
    _tickets.clear();
    _devBots.clear();
    return dropped;
}

Core::Session::SPtr BotRegistry::GetLink() const
{
    const std::lock_guard lock(_mutex);
    return _link;
}

std::optional<BotRegistry::IssuedTicket> BotRegistry::IssueTicketOnLink(const Common::PlayerId playerId,
                                                                        const std::string& playerName,
                                                                        const Clock::time_point now)
{
    const std::lock_guard lock(_mutex);
    if (!_link)
    {
        return std::nullopt;
    }
    // 쓰지 않고 지난 것은 여기서 걸러 표가 끝없이 자라지 않게 한다.
    std::erase_if(_tickets, [now](const auto& entry) { return entry.second.expiresAt <= now; });
    // 추측할 수 없어야 한다: OS 난수 128비트라 맞혀 들어오는 일은 셈에 넣지 않는다.
    const Common::BotToken token{.high = Core::SecureRandom64(), .low = Core::SecureRandom64()};
    _tickets[playerId.Value()] = Ticket{.token = token, .expiresAt = now + _ticketTtl, .playerName = playerName};
    return IssuedTicket{.token = token, .link = _link};
}

bool BotRegistry::HasTicket(const Common::PlayerId playerId, const Clock::time_point now) const
{
    const std::lock_guard lock(_mutex);
    const auto found = _tickets.find(playerId.Value());
    return found != _tickets.end() && now < found->second.expiresAt;
}

bool BotRegistry::IsSameToken(const Common::BotToken& left, const Common::BotToken& right) noexcept
{
    // 128비트를 한 번에 비교한다(앞 절반만 맞아도 일찍 빠지는 비교로 자리를 하나씩 맞혀 가지 못하게).
    return ((left.high ^ right.high) | (left.low ^ right.low)) == 0;
}

bool BotRegistry::IsMatching(const Ticket& ticket, const Common::BotToken& token,
                             const Clock::time_point now) const noexcept
{
    return IsSameToken(ticket.token, token) && now < ticket.expiresAt;
}

std::optional<std::string> BotRegistry::PeekTicket(const Common::PlayerId playerId, const Common::BotToken& token,
                                                   const Clock::time_point now) const
{
    const std::lock_guard lock(_mutex);
    const auto found = _tickets.find(playerId.Value());
    if (found == _tickets.end() || !IsMatching(found->second, token, now))
    {
        return std::nullopt;
    }
    return found->second.playerName;
}

void BotRegistry::CancelTicket(const Common::PlayerId playerId)
{
    const std::lock_guard lock(_mutex);
    _tickets.erase(playerId.Value());
}

bool BotRegistry::TryConsumeTicket(const Common::PlayerId playerId, const Common::BotToken& token,
                                   const Clock::time_point now)
{
    const std::lock_guard lock(_mutex);
    const auto found = _tickets.find(playerId.Value());
    if (found == _tickets.end() || !IsMatching(found->second, token, now))
    {
        return false;
    }
    _tickets.erase(found);
    return true;
}

void BotRegistry::AddDevBot(const Core::SessionId linkId, const std::string& playerName, const Common::BotToken& token)
{
    const std::lock_guard lock(_mutex);
    if (_link && _link->Id() == linkId)
    {
        _devBots[playerName] = token;
    }
}

bool BotRegistry::IsDevBot(const std::string& playerName, const std::optional<Common::BotToken>& proof) const
{
    if (!proof)
    {
        return false;
    }
    const std::lock_guard lock(_mutex);
    const auto found = _devBots.find(playerName);
    return found != _devBots.end() && IsSameToken(found->second, *proof);
}

size_t BotRegistry::TicketCount() const
{
    const std::lock_guard lock(_mutex);
    return _tickets.size();
}
