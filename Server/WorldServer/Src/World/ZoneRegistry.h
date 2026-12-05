#pragma once

#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Core/Src/Sync/RwLocked.h"

// 존 한 벌을 가리키는 키. 채널이 다르면 같은 zoneId 라도 다른 프로세스, 다른 사람들이다.
struct ZoneKey
{
    Common::ZoneId zoneId{};
    Common::ChannelId channel{};

    [[nodiscard]] constexpr bool operator==(const ZoneKey&) const noexcept = default;

    // 어디에도 배정되지 않은 상태(로그인 전, 존 배정 전).
    [[nodiscard]] constexpr bool IsNone() const noexcept { return zoneId.Value() == 0; }
};

template <>
struct std::hash<ZoneKey>
{
    [[nodiscard]] size_t operator()(const ZoneKey& key) const noexcept
    {
        return std::hash<uint64_t>{}((static_cast<uint64_t>(key.zoneId.Value()) << 16) | key.channel.Value());
    }
};

struct ZoneInfo
{
    Core::Session::SPtr zoneSession;
    float xMin{};
    float xMax{};
    float yMin{};
    float yMax{};

    // 지금 이 존·채널에 배정된 사람 수. **표를 쓰기 잠금 없이 고치려고 공유 카운터로 든다** -- Find 가 돌려주는
    // 복사본도 같은 카운터를 가리킨다. 존이 끊겨 항목이 지워지면 카운터도 같이 사라지고, 그 뒤의 감소는 버려진다.
    std::shared_ptr<std::atomic<int32_t>> population;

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

// 접속해 있는 Zone 프로세스들의 "(zoneId, 채널) -> 연결/담당 사각형/인원" 테이블.
// FindZoneContaining 이 "이 좌표는 어느 존 담당인가"를, PickChannel 이 "그 존의 몇 번 채널로 보낼까"를
// 결정하는 유일한 지점이다.
//
// **여기만 락이 필요하다** -- 어느 레인에서 처리하든 그 클라이언트가 있는 존의 연결을
// 찾아야 해서, 주인을 가로질러 읽는 자리이기 때문이다. 어피니티로는 못 막는다.
//
//   조회 -> `registry->Find(...)`         (const = shared_lock)
//   등록 -> `registry.WLock()->Add(...)`  (비const = unique_lock)
//   인원 -> `registry->AddPopulation(...)` (공유 카운터라 읽기 잠금으로 충분)
//
// World는 존 배치 규칙을 모른다 -- 각 존이 등록할 때 알려준 사각형만 본다. 같은 zoneId 의 채널들은
// 같은 사각형을 등록한다(같은 존 배치를 한 벌 더 띄운 것이라서).
class ZoneRegistry
{
public:
    using RwLocked = Core::RwLocked<ZoneRegistry>;

    void Add(const ZoneKey key, const Core::Session::SPtr& zoneSession,
             const float xMin, const float xMax, const float yMin, const float yMax);

    // 연결 하나가 여러 zoneId를 등록했을 수 있으므로(한 Zone 서버 프로세스가 존 여러 개를
    // 호스팅), 그 연결이 끊기면 이 세션이 걸려 있는 항목을 전부 지운다.
    void RemoveBySession(const Core::SessionId sessionId);

    [[nodiscard]] std::optional<ZoneInfo> Find(const ZoneKey key) const;

    // 좌표를 맡은 존. 채널과 상관없다(채널들의 사각형이 같다).
    [[nodiscard]] std::optional<Common::ZoneId> FindZoneContaining(const float x, const float y) const;

    // 이 존의 어느 채널로 보낼지 고른다. 그 존이 등록돼 있지 않으면 nullopt.
    //
    //   1. preferred 채널이 있고 정원(capacity) 미만이면 그대로 -- 같이 다니던 사람들이 흩어지지 않게
    //   2. 아니면 그 존에서 가장 한산한 채널(같으면 번호가 작은 쪽)
    //
    // **정원은 넘을 수 있는 기준이다.** 모든 채널이 차도 거절하지 않고 가장 한산한 곳에 넣는다. 레인 두 개가
    // 동시에 마지막 한 자리를 고르면 한 명이 더 들어갈 수 있는데, 기준이 넘을 수 있는 값이라 맞추려고 잠그지 않는다.
    [[nodiscard]] std::optional<Common::ChannelId> PickChannel(const Common::ZoneId zoneId,
                                                               const Common::ChannelId preferred,
                                                               const int32_t capacity) const;

    // 배정이 바뀔 때 부른다. 등록되지 않은 키(존이 끊겼거나 IsNone)는 무시한다.
    void AddPopulation(const ZoneKey key, const int32_t delta) const;

    // 한 사람이 from 에서 to 로 옮겼다(from -1, to +1). 읽기 잠금 한 번에 두 카운터를 고친다.
    void MovePopulation(const ZoneKey from, const ZoneKey to) const;

    // 신규 접속을 어디에 넣을지 정할 때 쓴다. zoneId가 가장 작은 존을 "첫 존"으로 보고 그
    // 중앙 좌표를 함께 준다 -- 스폰 좌표를 상수로 박아두면 배치가 바뀔 때(존 격자화처럼)
    // 그 좌표가 어느 존에도 속하지 않게 되어 아무도 입장하지 못한다. 실제로 그렇게 깨졌다.
    // 채널은 여기서 고르지 않는다(PickChannel).
    struct EntryPoint
    {
        Common::ZoneId zoneId{};
        float x{};
        float y{};
    };
    [[nodiscard]] std::optional<EntryPoint> FindEntryPoint() const;

    // 고스트(경계 너머 보이기)를 넘겨줄 옆 존들. **같은 채널**의 다른 존 중, 그 존 사각형을 띠(kGhostBand)만큼 넓힌 것이
    // source 사각형과 겹치는 것이다(대각선 이웃 포함). source 가 등록돼 있지 않으면 빈 목록.
    struct GhostTarget
    {
        ZoneKey key;
        Common::ZoneRect rect;
        Core::Session::SPtr zoneSession;
    };
    [[nodiscard]] std::vector<GhostTarget> FindGhostTargets(const ZoneKey source) const;

    // FindGhostTargets 와 같되 **보낸 연결(sender)이 그 존·채널의 주인일 때만** 돌려준다. 아니면 빈 목록 --
    // 다른 존이 남의 번호로 보낸 조각은 받는 쪽에서 가를 수 없다. 주인 확인과 대상 고르기가 같은 잠금 안이다.
    [[nodiscard]] std::vector<GhostTarget> FindGhostTargetsFrom(const ZoneKey source,
                                                                const Core::Session::SPtr& sender) const;

private:
    std::unordered_map<ZoneKey, ZoneInfo> _zones;
};
