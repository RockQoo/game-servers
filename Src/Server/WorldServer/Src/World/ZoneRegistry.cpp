#include "pch.h"
#include "World/ZoneRegistry.h"

#include "Server/Core/Src/Network/Session.h"

namespace
{
    // 가운데 = (최소 + 최대) x 이 값
    constexpr float kMidpointRatio = 0.5f;
}

std::expected<ZoneRegistry::EAddResult, std::string_view> ZoneRegistry::Add(
    const ZoneKey key, const Core::Session::SPtr& zoneSession,
    const float xMin, const float xMax, const float yMin, const float yMax)
{
    // NaN 은 비교가 모두 거짓이라 min < max 만으로도 걸리지만, 무한대까지 막으려고 유한한지 따로 본다.
    const bool isFinite = std::isfinite(xMin) && std::isfinite(xMax) && std::isfinite(yMin) && std::isfinite(yMax);
    if (!isFinite || !(xMin < xMax) || !(yMin < yMax))
    {
        return std::unexpected(std::string_view{"사각형이 유한하지 않거나 min < max 가 아니다"});
    }

    if (const auto found = _zones.find(key); found != _zones.end() && found->second.zoneSession != zoneSession)
    {
        if (const auto waiting = _waitingZones.find(key);
            waiting != _waitingZones.end() && waiting->second.zoneSession != zoneSession)
        {
            return std::unexpected(std::string_view{"같은 존·채널을 다른 연결이 이미 등록했고 대기 자리도 찼다"});
        }
        _waitingZones[key] = ZoneInfo{zoneSession, xMin, xMax, yMin, yMax, nullptr};
        return EAddResult::Waiting;
    }

    // 다시 등록하면(존 재시작) 인원을 0부터 센다: 이전 연결의 사람들은 남아 있어도 이전 카운터에서 빠진다.
    _zones[key] = ZoneInfo{zoneSession, xMin, xMax, yMin, yMax, std::make_shared<std::atomic<int32_t>>(0)};
    return EAddResult::Registered;
}

std::vector<ZoneKey> ZoneRegistry::RemoveBySession(const Core::SessionId sessionId)
{
    const auto ownedBySession = [sessionId](const auto& entry)
    {
        return entry.second.zoneSession && entry.second.zoneSession->Id() == sessionId;
    };

    const auto removedKeys = _zones | std::views::filter(ownedBySession) | std::views::keys
        | std::ranges::to<std::vector>();
    std::erase_if(_zones, ownedBySession);
    std::erase_if(_waitingZones, ownedBySession);

    std::vector<ZoneKey> promotedKeys;
    for (const auto key : removedKeys)
    {
        const auto waiting = _waitingZones.find(key);
        if (waiting == _waitingZones.end())
        {
            continue;
        }
        waiting->second.population = std::make_shared<std::atomic<int32_t>>(0);
        _zones.emplace(key, std::move(waiting->second));
        _waitingZones.erase(waiting);
        promotedKeys.push_back(key);
    }
    return promotedKeys;
}

std::optional<ZoneInfo> ZoneRegistry::Find(const ZoneKey key) const
{
    const auto it = _zones.find(key);
    if (it == _zones.end())
    {
        return std::nullopt;
    }
    return it->second;
}

std::optional<Common::ZoneId> ZoneRegistry::FindZoneContaining(const float x, const float y) const
{
    const auto it = std::ranges::find_if(_zones, [x, y](const auto& entry) { return entry.second.Contains(x, y); });
    if (it == _zones.end())
    {
        return std::nullopt;
    }
    return it->first.zoneId;
}

bool ZoneRegistry::ContainsAll(const std::span<const Common::Position> points) const
{
    return std::ranges::all_of(points, [this](const Common::Position& point)
    {
        return std::isfinite(point.x) && std::isfinite(point.y) && FindZoneContaining(point.x, point.y).has_value();
    });
}

std::optional<Common::ChannelId> ZoneRegistry::PickChannel(const Common::ZoneId zoneId,
                                                           const Common::ChannelId preferred,
                                                           const int32_t capacity) const
{
    if (const auto it = _zones.find(ZoneKey{zoneId, preferred});
        it != _zones.end() && it->second.Population() < capacity)
    {
        return preferred;
    }

    // 인원이 같으면 번호가 작은 채널: 매번 같은 답이 나와야 로그로 추적된다.
    auto channels = _zones | std::views::filter([zoneId](const auto& entry) { return entry.first.zoneId == zoneId; });
    const auto best = std::ranges::min_element(channels, {}, [](const auto& entry) {
        return std::pair{entry.second.Population(), entry.first.channel.Value()};
    });
    if (best == channels.end())
    {
        return std::nullopt;
    }
    return (*best).first.channel;
}

ZonePopulation ZoneRegistry::JoinPopulation(const ZoneKey key) const
{
    const auto it = _zones.find(key);
    if (it == _zones.end() || !it->second.population)
    {
        return nullptr;
    }
    it->second.population->fetch_add(1, std::memory_order_relaxed);
    return it->second.population;
}

std::optional<ZoneRegistry::EntryPoint> ZoneRegistry::FindEntryPoint() const
{
    // unordered_map 순서는 정해져 있지 않아 가장 작은 zoneId 를 직접 고른다(다시 띄워도 입장 존이 같게).
    const auto best = std::ranges::min_element(_zones, {}, [](const auto& entry) { return entry.first.zoneId; });
    if (best == _zones.end())
    {
        return std::nullopt;
    }

    // 중앙에 스폰한다: 경계면 첫 이동에서 바로 핸드오프가 일어나 로그가 읽기 어렵다.
    const auto& info = best->second;
    return EntryPoint{
        best->first.zoneId,
        (info.xMin + info.xMax) * kMidpointRatio,
        (info.yMin + info.yMax) * kMidpointRatio,
    };
}

std::vector<ZoneRegistry::GhostTarget> ZoneRegistry::FindGhostTargets(const ZoneKey source) const
{
    const auto found = _zones.find(source);
    if (found == _zones.end())
    {
        return {};
    }

    const auto sourceRect = found->second.Rect();
    return _zones
        | std::views::filter([&](const auto& entry)
          {
              return entry.first.channel == source.channel && entry.first.zoneId != source.zoneId
                  && entry.second.Rect().Inflated(Common::kGhostBand).IsOverlapping(sourceRect);
          })
        | std::views::transform([](const auto& entry)
          {
              return GhostTarget{entry.first, entry.second.Rect(), entry.second.zoneSession};
          })
        | std::ranges::to<std::vector>();
}

std::vector<ZoneRegistry::GhostTarget> ZoneRegistry::FindGhostTargetsFrom(const ZoneKey source,
                                                                          const Core::Session::SPtr& sender) const
{
    const auto found = _zones.find(source);
    if (found == _zones.end() || found->second.zoneSession != sender)
    {
        return {};
    }
    return FindGhostTargets(source);
}
