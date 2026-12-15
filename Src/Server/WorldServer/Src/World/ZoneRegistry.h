#pragma once

#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Core/Src/Sync/RwLocked.h"

// 채널이 다르면 같은 zoneId 라도 다른 프로세스, 다른 사람들이다.
struct ZoneKey
{
    // 한 정수로 묶을 때 아래 16비트가 채널, 그 위가 존이다(PlayerInfo 원자값, 해시).
    static constexpr int32_t kChannelBits = 16;
    static constexpr int32_t kChannelMask = 0xFFFF;

    Common::ZoneId zoneId{};
    Common::ChannelId channel{};

    [[nodiscard]] constexpr bool operator==(const ZoneKey&) const noexcept = default;

    [[nodiscard]] constexpr bool IsNone() const noexcept { return zoneId.Value() == 0; }
};

template <>
struct std::hash<ZoneKey>
{
    [[nodiscard]] size_t operator()(const ZoneKey& key) const noexcept
    {
        return std::hash<uint64_t>{}((static_cast<uint64_t>(key.zoneId.Value()) << ZoneKey::kChannelBits)
                                     | key.channel.Value());
    }
};

// 사람은 더한 카운터를 들고 있다가 그 카운터에서 뺀다(PlayerInfo::zonePopulation).
using ZonePopulation = std::shared_ptr<std::atomic<int32_t>>;

struct ZoneInfo
{
    Core::Session::SPtr zoneSession;
    float xMin{};
    float xMax{};
    float yMin{};
    float yMax{};

    // 등록마다 새 카운터다: 존이 끊기거나 같은 키에 새 연결이 선 뒤의 감소는 옛 카운터로 가 새 인원에 섞이지 않는다.
    ZonePopulation population;

    [[nodiscard]] constexpr bool Contains(const float x, const float y) const noexcept
    {
        return Rect().Contains(x, y);
    }

    [[nodiscard]] constexpr Common::ZoneRect Rect() const noexcept { return Common::ZoneRect{xMin, xMax, yMin, yMax}; }

    [[nodiscard]] int32_t Population() const noexcept
    {
        return population ? population->load(std::memory_order_relaxed) : 0;
    }
};

// 잠금이 필요한 이유: 어느 레인에서든 그 사람이 있는 존의 연결을 찾아야 해 주인을 가로질러 읽는다.
// 인원(JoinPopulation)은 공유 카운터라 읽기 잠금으로 충분하다.
// World 는 존 배치 규칙을 모르고 각 존이 등록한 사각형만 본다(같은 zoneId 의 채널들은 같은 사각형).
class ZoneRegistry
{
public:
    using RwLocked = Core::RwLocked<ZoneRegistry>;

    enum class EAddResult : uint8_t
    {
        Registered,
        Waiting,
    };

    // 같은 키를 다른 세션이 쥐고 있으면 덮어쓰지 않는다(살아 있는 존의 인원이 0 으로 돌아가고 사람이 뒤 프로세스로 간다).
    // 대신 키마다 한 자리 대기에 두고 앞 세션이 빠질 때 올린다: 앞 링크의 끊김이 새 등록보다 늦게 처리될 수 있다. 대기도 남이 쥐면 거절.
    [[nodiscard]] std::expected<EAddResult, std::string_view> Add(const ZoneKey key,
                                                                  const Core::Session::SPtr& zoneSession,
                                                                  const float xMin, const float xMax, const float yMin,
                                                                  const float yMax);

    // 그 세션의 등록·대기를 남김없이 지운다(남으면 끊긴 세션으로 라우팅된다). 비게 된 키에 대기가 있으면 같은 잠금 안에서 올리고
    // 올린 키를 돌려준다.
    [[nodiscard]] std::vector<ZoneKey> RemoveBySession(const Core::SessionId sessionId);

    [[nodiscard]] std::optional<ZoneInfo> Find(const ZoneKey key) const;

    // 채널과 상관없다(채널들의 사각형이 같다).
    [[nodiscard]] std::optional<Common::ZoneId> FindZoneContaining(const float x, const float y) const;

    // 묶어 읽기: 지점마다 따로 잠그면 한 경로를 다른 시점의 등록부로 판정한다. 유한하지 않은 좌표는 거짓.
    [[nodiscard]] bool ContainsAll(std::span<const Common::Position> points) const;

    // preferred 가 정원 미만이면 그대로(같이 다니던 사람들이 흩어지지 않게), 아니면 가장 한산한 채널.
    // 정원은 넘을 수 있는 기준이라 거절하지 않고, 두 레인이 마지막 자리를 같이 골라도 맞추려고 잠그지 않는다.
    [[nodiscard]] std::optional<Common::ChannelId> PickChannel(const Common::ZoneId zoneId,
                                                               const Common::ChannelId preferred,
                                                               const int32_t capacity) const;

    // 지금 등록의 카운터에 한 명 더하고 그 카운터를 준다(등록되지 않은 키면 nullptr). 뺄 때는 키가 아니라 받은 카운터로 뺀다:
    // 키로 빼면 그 사이 같은 키에 선 새 연결의 인원을 깎아 음수가 된다.
    [[nodiscard]] ZonePopulation JoinPopulation(const ZoneKey key) const;

    // 스폰 좌표를 상수로 두지 않는 이유: 존 배치가 바뀌면 그 좌표가 어느 존에도 속하지 않아 아무도 입장하지 못한다.
    struct EntryPoint
    {
        Common::ZoneId zoneId{};
        float x{};
        float y{};
    };
    [[nodiscard]] std::optional<EntryPoint> FindEntryPoint() const;

    // 같은 채널만 본다(대각선 이웃 포함).
    struct GhostTarget
    {
        ZoneKey key;
        Common::ZoneRect rect;
        Core::Session::SPtr zoneSession;
    };
    [[nodiscard]] std::vector<GhostTarget> FindGhostTargets(const ZoneKey source) const;

    // 보낸 연결이 그 존·채널의 주인일 때만 준다: 남의 번호로 보낸 조각은 받는 쪽이 가를 수 없다. 확인과 고르기가 같은 잠금 안이다.
    [[nodiscard]] std::vector<GhostTarget> FindGhostTargetsFrom(const ZoneKey source,
                                                                const Core::Session::SPtr& sender) const;

private:
    std::unordered_map<ZoneKey, ZoneInfo> _zones;
    // 불변: 대기 키는 _zones 에도 있다(대기의 population 은 비어 있고 올릴 때 만든다).
    std::unordered_map<ZoneKey, ZoneInfo> _waitingZones;
};
