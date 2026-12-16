#pragma once

#include "App/ZoneDef.h"
#include "Player/Player.h"
#include "Unit/GhostUnit.h"
#include "Unit/UnitContainer.h"
#include "Zone/AoiGrid.h"
#include "Zone/CombatResolver.h"
#include "Zone/LootSpawner.h"
#include "Zone/MonsterSpawner.h"
#include "Zone/ZonePerf.h"

#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Sync/LockedQueue.h"
#include "Server/Common/Gen/Error.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

// 존 하나의 게임 세계. 같은 존을 여러 레인(BASIC 판단·예약, TICK 실행)이 보므로 처리기는 데이터를 갖지 않고
// 이 객체 하나를 shared_ptr 로 같이 가리킨다(처리기마다 상태를 들면 세계가 여러 벌이 된다).
struct ZoneCrossing final
{
    Common::UnitId unitId{};
    float x{};
    float y{};
};

// 룻은 설정(loot.kill_grant)을 따라 비어 있을 수 있고, 경험치는 설정과 상관없이 실린다.
// killerObject: 모은 뒤 처치자가 나갔다가 같은 id 로 다시 들어오면 새 객체는 받지 않게(시전의 casterObject 와 같다).
struct KillLoot final
{
    Common::PlayerId killer{};
    Player::WPtr killerObject;
    std::vector<Common::UnitId> loots;
    int32_t exp{};
};

// World 링크를 존이 소유한다: 연결이 zoneId 하나당 하나라 유닛의 변경을 올릴 곳이 곧 그 유닛의 존이다.
class Zone final
{
public:
    using SPtr = std::shared_ptr<Zone>;

    Zone(const ZoneDef& def, Core::SessionHolder& worldLink);

    Zone(const Zone&) = delete;
    Zone& operator=(const Zone&) = delete;

    [[nodiscard]] Common::ZoneId GetZoneId() const noexcept { return _def.zoneId; }
    [[nodiscard]] const ZoneDef& GetDef() const noexcept { return _def; }

    [[nodiscard]] Core::SessionHolder& GetWorldLink() const noexcept { return _worldLink; }

    [[nodiscard]] UnitContainer& Units() noexcept { return _unitContainer; }
    [[nodiscard]] const UnitContainer& Units() const noexcept { return _unitContainer; }

    // TICK 레인 전용. 순서: 병렬 유닛 틱 → 경계 너머 타격 꺼내기 → Resolve → ApplyAssists → 스폰·룻 → 입·퇴장 확정(OnEndTick)
    // → UpdateAoi → 고스트 조각. 입·퇴장 확정이 순회보다 앞서면 순회 중에 목록이 바뀐다.
    void Tick(const UnitTickContext& context);

    // ── BASIC 레인 ────────────────────────────────────────────────────────────
    //
    // 그 사람이 이 존에 없으면 false(아직 입장 전이거나 이미 퇴장했다).
    [[nodiscard]] bool TryHandle(const Common::PlayerId playerId, const PacketId packetId,
                                 const std::span<const byte> payloadBytes,
                                 std::chrono::steady_clock::time_point receivedAt);

    // 대상 목록을 여기서 만들어 BROADCAST 레인으로 넘긴다: 그 레인이 컨테이너를 다시 보면 이 존의 잠금에 묶인다.
    void Fanout(const PacketId innerPacketId, std::vector<byte>&& payloadBytes,
                const Core::SessionId excludeClientSessionId = 0) const;

    // 같은 BROADCAST 레인을 지나므로 존 안의 다른 통지와 보낸 순서가 지켜진다.
    void FanoutTo(std::vector<ClientRoute>&& targets, const PacketId innerPacketId,
                  std::vector<byte>&& payloadBytes) const;

    // 패킷 구조체를 받는 쪽은 방향(Z2C) 검사와 직렬화를 여기서 한다(호출부가 검사를 빠뜨릴 수 없게).
    template <typename TPacket>
    void Fanout(const TPacket& packet, const Core::SessionId excludeClientSessionId = 0) const
    {
        Common::AssertDirection<TPacket, Common::EPacketDirection::Z2C>();
        Fanout(TPacket::kPacketId, Common::ToBytes(packet), excludeClientSessionId);
    }

    template <typename TPacket>
    void FanoutTo(std::vector<ClientRoute>&& targets, const TPacket& packet) const
    {
        Common::AssertDirection<TPacket, Common::EPacketDirection::Z2C>();
        FanoutTo(std::move(targets), TPacket::kPacketId, Common::ToBytes(packet));
    }

    // 목록을 패킷 하나의 상한(TPacket::kMaxUnits)씩 나눠 보낸다. 받는 사람이 여럿이면 조각마다 한 번 만들어 같은 바이트를 보낸다.
    template <typename TPacket, std::ranges::input_range TItems>
    void FanoutChunked(const std::span<const ClientRoute> targets, const TItems& items) const
    {
        for (const auto chunk : items | std::views::chunk(TPacket::kMaxUnits))
        {
            const TPacket packet{std::ranges::to<std::vector>(chunk)};
            FanoutTo(std::ranges::to<std::vector>(targets), packet);
        }
    }

    template <typename TPacket, std::ranges::input_range TItems>
    void FanoutChunked(const ClientRoute& target, const TItems& items) const
    {
        FanoutChunked<TPacket>(std::span{&target, 1}, items);
    }

    // 테스트 전용: 팬아웃을 BROADCAST 레인 대신 여기로 넘긴다. 레인이 돌기 전에 한 번 넣는다.
    using FanoutObserver = std::function<void(const std::vector<Core::SessionId>& targets, PacketId innerPacketId,
                                              const std::vector<byte>& payloadBytes)>;
    void SetFanoutObserverForTest(FanoutObserver observer) { _fanoutObserver = std::move(observer); }
    // 테스트 전용: 받는 사람의 Gateway 링크까지 본다(위 훅은 세션 id 만 넘긴다). 위 훅보다 먼저 불린다.
    using FanoutRouteObserver = std::function<void(std::span<const ClientRoute> targets)>;
    void SetFanoutRouteObserverForTest(FanoutRouteObserver observer) { _fanoutRouteObserver = std::move(observer); }

    // 테스트 전용: 틱 끝의 고스트 조각을 World 링크 대신 여기로 넘긴다.
    using GhostSyncObserver = std::function<void(std::vector<Common::Z2WGhostSync>&& chunks)>;
    void SetGhostSyncObserverForTest(GhostSyncObserver observer) { _ghostSyncObserver = std::move(observer); }

    // 테스트 전용: 처치 즉시 지급이 룻 하나를 넣기 직전에 부른다(던져 중간 예외를 흉내 낸다).
    // 잠그지 않으므로 레인이 돌기 전에만 넣고 뺀다(레인 없이 한 스레드로 부르는 테스트는 언제든). 제품은 여러 BASIC 레인이 읽기만 한다.
    using KillLootGrantObserver = std::function<void(Common::UnitId loot)>;
    void SetKillLootGrantObserverForTest(KillLootGrantObserver observer)
    {
        _killLootGrantObserver = std::move(observer);
    }
    void NotifyKillLootGrantForTest(const Common::UnitId loot) const
    {
        if (_killLootGrantObserver)
        {
            _killLootGrantObserver(loot);
        }
    }

    // 테스트 전용: 우편 만료가 태스크를 쌓은 뒤 부른다. 오류 코드면 SetError, 던지면 예외 -- 서버가 연 작업(요청 번호 0)이
    // 실패하는 두 길을 흉내 낸다. 위 훅과 같은 규칙이다(TICK 레인이 읽기만 한다).
    using MailExpireObserver = std::function<EErrorCode(Common::UnitId player)>;
    void SetMailExpireObserverForTest(MailExpireObserver observer) { _mailExpireObserver = std::move(observer); }
    [[nodiscard]] EErrorCode NotifyMailExpireForTest(const Common::UnitId player) const
    {
        return _mailExpireObserver ? _mailExpireObserver(player) : EErrorCode::Success;
    }

    // ── 시야(AOI) ── 어느 레인에서나 부른다(격자 읽기 잠금)

    [[nodiscard]] const AoiGrid::RwLocked& Aoi() const noexcept { return _aoi; }

    // 자기 포함, 존 이동 중인 사람 제외.
    [[nodiscard]] std::vector<ClientRoute> SessionsNear(const Common::UnitId unitId) const;
    [[nodiscard]] std::vector<ClientRoute> SessionsVisible(const Common::UnitId unitId) const;

    // 경계 띠의 통지는 옆 존으로도 가는데 받는 존은 목록(Common::GhostNotifies)의 패킷만 넘긴다. 목록 밖 통지를 둘레에
    // 보내려면 목록에 더하거나(옆 존 관찰자도 받아야 하면) FanoutTo(SessionsNear/SessionsVisible(...)) 로 보낸다.
    template <typename TPacket>
    static constexpr void AssertGhostNotify()
    {
        static_assert(Common::GhostNotifies::kContains<TPacket>,
                      "고스트 목록(Common::GhostNotifies, ZoneLinkPackets.h)에 없는 통지다 -- 받는 존이 버린다");
    }

    // 공격 통지는 이 둘로 보내면 zoneId 가 0 으로 나가 받는 쪽이 내 HP 를 늘 버린다. 재현: GhostSendTest.SyncCarriesOnlyTheBandAndItsNotifies
    template <typename TPacket>
    static constexpr void AssertNotAttackNotify()
    {
        static_assert(!std::is_same_v<TPacket, Common::Z2CAttackNotify>, "공격 통지는 NotifyAttack 으로 보낸다(zoneId 를 채운다)");
    }

    // 경계 띠에 있으면 옆 존의 고스트 둘레에도 같은 범위로 간다.
    template <typename TPacket>
    void NotifyNear(const Common::UnitId unitId, const TPacket& packet) const
    {
        Common::AssertDirection<TPacket, Common::EPacketDirection::Z2C>();
        AssertNotAttackNotify<TPacket>();
        auto bytes = Common::ToBytes(packet);
        QueueGhostEvent<TPacket>(unitId, false, bytes);
        FanoutTo(SessionsNear(unitId), TPacket::kPacketId, std::move(bytes));
    }

    // 죽음·부활은 Far 까지: 멀리서도 쓰러지고 일어나는 것은 보인다.
    template <typename TPacket>
    void NotifyVisible(const Common::UnitId unitId, const TPacket& packet) const
    {
        Common::AssertDirection<TPacket, Common::EPacketDirection::Z2C>();
        AssertNotAttackNotify<TPacket>();
        auto bytes = Common::ToBytes(packet);
        QueueGhostEvent<TPacket>(unitId, true, bytes);
        FanoutTo(SessionsVisible(unitId), TPacket::kPacketId, std::move(bytes));
    }

    // 때린 사람이 이 존 플레이어면 맞은 쪽 둘레 밖이어도 본인에게 한 번 보낸다: 받는 사람은 통지 순간 위치로 고르므로 판정 뒤
    // 물러난 공격자도 자기 한 방을 받게. 경계 너머 공격자는 고스트 이벤트로 돌아온 통지를 공격자 존이 같은 규칙으로 보낸다(UpdateAoi).
    // 예외: 통지 순간 공격자가 존 이동 중(IsCrossingZone)이거나 통지를 보내는 존(대상 존·고스트로 받는 옆 존)의 컨테이너 어디에도
    // 없으면 본인 통지는 없다(타격은 들어간다).
    // zoneId 는 여기서 이 존으로 채운다(부르는 쪽은 비워 둔다).
    void NotifyAttack(Common::Z2CAttackNotify notify, const bool isKilled) const;

    // 존이 뜰 때 한 번(레인 시작 전). 1 이면 Near 와 같이 틱마다.
    void SetFarMoveTicks(const uint32_t ticks) noexcept { _farMoveTicks = std::max(ticks, 1u); }

    // ── 고스트(경계 너머 보이기) ── Common::GhostSyncPacket 주석이 전체 흐름이다
    //
    // 격자는 존보다 띠(Common::kGhostBand)만큼 넓고 고스트는 격자와 _ghosts 에만 있다(컨테이너 밖).
    // 존 이동 깜빡임 방지로 고스트와 진짜를 격자 자리에서 바꿔 끼운다(UpdateAoi): 들어온 사람은 고스트 자리에 진짜를,
    // 존 이동으로 떠난 사람은 고스트로 끼워 옆 존 조각이 이어받을 때까지 남긴다 -- 보던 사람에게 사라짐·출현이 없다.

    // 존이 뜰 때 한 번(레인 시작 전).
    void SetGhostEnabled(const bool isEnabled) noexcept { _isGhostEnabled = isEnabled; }

    // TICK 레인. 모인 통지는 비운다. 틱 끝(시야 갱신 뒤)에 Tick 이 부르고, 테스트가 직접 본다.
    [[nodiscard]] std::vector<Common::Z2WGhostSync> BuildGhostSync(const int64_t sentAtUs);

    // TICK 레인. 쌓아 두었다가 다음 틱 UpdateAoi 에서 반영한다(타격만 그 틱 Resolve 앞에서 꺼낸다).
    void ReceiveGhostSync(const Common::W2ZGhostSync& sync) { _pendingGhostSyncs.push_back(sync); }

    // TICK 레인.
    [[nodiscard]] bool IsGhost(const Common::UnitId unitId) const { return _ghosts.contains(unitId); }

    // 존 이동 중이던 고스트·이 존을 떠나 고스트가 된 사람을 남겨 두는 틱 수(1초).
    static constexpr uint32_t kGhostLingerTicks = 20;

    // 원본 존 조각이 이만큼(2초) 안 오면(링크 끊김, 그 존이 고스트를 끔) 그 고스트를 지운다.
    // 부하로 조각이 잠깐 밀리는 것과 남겨 두는 시간(kGhostLingerTicks)보다 길게 잡는다.
    static constexpr uint32_t kGhostStaleTicks = 40;

    // ── 경계 너머 전투 ── Docs/zone-boundary-combat.html
    //
    // 어느 레인에서나. 없거나 이 존의 진짜 유닛이면 nullptr.
    [[nodiscard]] std::shared_ptr<const GhostUnit> FindGhost(const Common::UnitId unitId) const;

    // TICK 레인(Resolve). Outgoing 타격을 이번 틱 조각에 싣는다. 보낼 존은 실을 때(BuildGhostSync) 고르고, 그때 고스트가 없거나
    // 아무 존도 이어받지 않은 남겨 둔 고스트면 버리고 센다. ghost.route = off 면 실을 조각이 없어 바로 버리고 센다.
    void ForwardHit(const PendingHit& hit)
    {
        if (!_isGhostEnabled)
        {
            ++_outgoingStats.dropped;
            return;
        }
        _outgoingHits.push_back(hit);
    }

    // 이 존이 고스트에게 한 타격(Sent·DroppedAtSource). 받은 쪽은 CombatResolver::GetIncomingStats.
    struct OutgoingHitStats
    {
        uint64_t sent{};
        uint64_t dropped{};
    };
    [[nodiscard]] OutgoingHitStats GetOutgoingHitStats() const noexcept { return _outgoingStats; }

    // 옆 존 고스트 통지 중 읽을 수 없어 버린 수(다음 경계 타격 로그까지). 버린 통지는 클라이언트에 보내지 않는다.
    [[nodiscard]] uint64_t GetUnreadableGhostNotifies() const noexcept { return _unreadableGhostNotifies; }

    // 10초. 0 이 아닌 값이 있을 때만 남긴다.
    static constexpr uint64_t kBoundaryHitLogTicks = 200;

    // 존 이동이 되돌아와 클라이언트가 시야를 비웠을 때.
    void SendFullView(const Unit& viewer) const;

    // ── 전투 ── 두 단계(CombatResolver.h). 판정은 공격한 쪽의 주인 레인, 적용은 이 존의 틱

    [[nodiscard]] CombatResolver& Combat() noexcept { return _combat; }
    [[nodiscard]] const CombatResolver& Combat() const noexcept { return _combat; }

    [[nodiscard]] MonsterSpawner& Spawner() noexcept { return _spawner; }
    [[nodiscard]] const MonsterSpawner& Spawner() const noexcept { return _spawner; }

    [[nodiscard]] LootSpawner& Loots() noexcept { return _loots; }
    [[nodiscard]] const LootSpawner& Loots() const noexcept { return _loots; }

    // 존이 뜰 때 한 번(레인 시작 전). 다음 틱에 편입된다.
    void SpawnMonsters(std::span<const MonsterSpec* const> monsters);

    // 존이 뜰 때 한 번(레인 시작 전). spawns.csv 의 x·y 줄 한 자리. respawn 이 있으면 기본 대신 이만큼 뒤에 다시 선다.
    void SpawnMonsterAt(const MonsterSpec& spec, const Common::Position home,
                        const std::optional<std::chrono::milliseconds> respawn = std::nullopt,
                        const std::optional<std::chrono::milliseconds> corpse = std::nullopt);

    // Zone 은 클라이언트와 직접 연결되지 않아 World 를 거치는 봉투에 담긴다.
    void SendToClient(const Core::SessionId clientSessionId, const PacketId innerPacketId,
                      const std::span<const byte> payloadBytes) const;

    template <typename TPacket>
    void SendToClient(const Core::SessionId clientSessionId, const TPacket& packet) const
    {
        Common::AssertDirection<TPacket, Common::EPacketDirection::Z2C>();
        SendToClient(clientSessionId, TPacket::kPacketId, Common::ToBytes(packet));
    }

    // ── TICK 레인 ─────────────────────────────────────────────────────────────

    // 병렬 틱 중에 여러 스레드가 부른다. 경계를 넘는 일은 드물어 작은 뮤텍스로 충분하다(잠금 없이 하려고 유닛마다 칸을 두면
    // 접속자 수만큼 빈 칸이 생긴다).
    void ReportCrossing(const Common::UnitId unitId, const float x, const float y);

    [[nodiscard]] std::vector<ZoneCrossing> TakeCrossings();

    // ── 요청·모델 상한 ── zone.cfg move.max_step·mail.*·bag.max_stack(App/ZoneDef.h ZoneLimits)
    //
    // 존이 뜰 때 한 번(레인 시작 전). 뒤로는 읽기만 하므로 여러 레인이 잠금 없이 읽는다.
    void SetLimits(const ZoneLimits& limits) noexcept;
    [[nodiscard]] const ZoneLimits& GetLimits() const noexcept { return _limits; }

    // ── 훈련장 ── Shared/Data/training_areas.csv 를 월드 좌표로 옮긴 사각형. 안에서 맞은 플레이어는 쓰러지지 않는다(CombatResolver).
    //
    // 존이 뜰 때 한 번(레인 시작 전). 뒤로는 읽기만 하므로 여러 레인이 잠금 없이 읽는다.
    void SetTrainingAreas(std::vector<Common::ZoneRect> areas) noexcept { _trainingAreas = std::move(areas); }
    [[nodiscard]] bool IsInTrainingArea(const Common::Position at) const noexcept
    {
        return std::ranges::any_of(_trainingAreas,
                                   [at](const Common::ZoneRect& area) { return area.Contains(at.x, at.y); });
    }

    // 존이 뜰 때 한 번(레인 시작 전). 없으면 유닛 틱을 TICK 레인 혼자 돈다. 전제: 풀이 이 존의 TICK 레인보다 오래 산다.
    void SetUnitTickPool(Core::WorkerPool* const pool) noexcept { _unitTickPool = pool; }

    // ── 처치 즉시 지급 ── Docs/farming.html
    //
    // 존이 뜰 때 한 번(레인 시작 전).
    void SetKillLootGrant(const EKillLootGrant mode) noexcept { _killLootGrant = mode; }
    [[nodiscard]] EKillLootGrant GetKillLootGrant() const noexcept { return _killLootGrant; }

    // TICK 레인(Resolve). 모으기만 하고 넣는 것은 처치자 BASIC 레인(PlayerLoot::GrantKillLoot·PlayerLevel::GrantKillExp)이다.
    // 처치자가 이 존 플레이어이고 Local 일 때만 묶음을 만든다(Incoming 처치자의 지갑·가방은 다른 존에 있다, 같은 프로세스 안 옆 존이어도).
    // 룻은 설정을 따르고 경험치는 설정과 상관없다(룻이 빠져도 경험치가 있으면 보낸다).
    void OfferKillLoot(const Common::UnitId killer, const PendingHit::ERoute route, const bool isReflectKill,
                       std::vector<Common::UnitId>&& loots, const int32_t exp = 0);

    // TICK 레인. 틱 끝에 TickProcessor 가 걷어 처치자마다 BASIC 레인으로 넘긴다.
    [[nodiscard]] std::vector<KillLoot> TakeKillLoots() { return std::exchange(_killLoots, {}); }

    // 병렬 틱 중에 여러 스레드가 부른다. 받는 몬스터의 AI 칸을 여기서 잠그면 서로 부르는 두 마리가 교착하므로 모아만 두고,
    // Resolve 뒤 TICK 레인 한 스레드가 넣는다(ApplyAssists).
    void RequestAssist(const Common::UnitId helper, const Common::UnitId target);

    // 부하 지표(zone.cfg intervals.perf_ms). TICK·BROADCAST 레인이 더하고 지표 스레드가 읽는다(ZonePerf 주석).
    [[nodiscard]] ZonePerf& Perf() noexcept { return _perf; }

private:
    // 격자를 쓰는 곳은 여기 하나다(TICK, 병렬 틱이 끝난 뒤).
    void UpdateAoi(const UnitContainer::TickChanges& changes);
    struct AoiUpdate;

    // 병렬 틱(부활)에서도 불려 잠근다. 고스트 조각에 싣는 길은 모두 여기를 지나므로 목록(Common::GhostNotifies) 밖 패킷은
    // 여기서 빌드가 막힌다.
    template <typename TPacket>
    void QueueGhostEvent(const Common::UnitId unitId, const bool isVisibleRange,
                         const std::vector<byte>& payloadBytes) const
    {
        AssertGhostNotify<TPacket>();
        QueueGhostEventBytes(unitId, isVisibleRange, TPacket::kPacketId, payloadBytes);
    }

    // 직접 부르지 않는다(목록 검사를 건너뛴다).
    void QueueGhostEventBytes(const Common::UnitId unitId, const bool isVisibleRange, const PacketId packetId,
                              const std::vector<byte>& payloadBytes) const;

    void AddAttackerSession(std::vector<ClientRoute>& sessions, const Common::UnitId attackerId) const;

    void SendGhostSync();

    struct GhostEntry
    {
        GhostUnit::SPtr unit;
        // 무효면 이 존을 떠난 사람이라 아직 아무 존도 이어받지 않았다
        Common::ZoneId source;
        // 0 이 아니면 남겨 둔 고스트다. 0 이 되는 틱에 지운다
        uint32_t lingerTicks{};
        bool isHandingOff{};
    };

    // 한 원본 존의 지금 틱 조각에서 본 고스트들. 마지막 조각에서 이것에 없는 고스트를 지운다.
    struct GhostSeen
    {
        uint64_t tickSeq{};
        // 이 원본의 조각을 마지막으로 반영한 이 존의 _tickCount
        uint64_t lastTick{};
        std::unordered_set<Common::UnitId> unitIds;
    };

    static constexpr uint32_t kDefaultFarMoveTicks = 4;

    // 경계 검사(ZoneDef::Contains)를 한 곳에만 두려고 정의 그대로 든다(x/y 중 한쪽만 빠뜨리지 않게).
    const ZoneDef _def;

    Core::SessionHolder& _worldLink;

    UnitContainer _unitContainer;
    Core::WorkerPool* _unitTickPool{nullptr};
#ifndef NDEBUG
    // AoiGrid 맨 위 전제 검사(디버그 빌드만)
    std::atomic<bool> _unitsTicking{false};
#endif
    AoiGrid::RwLocked _aoi;
    CombatResolver _combat{*this};
    MonsterSpawner _spawner{*this};
    LootSpawner _loots{*this};

    Core::LockedQueue<ZoneCrossing> _crossings;

    void ApplyAssists();
    // (도울 몬스터, 대상)
    Core::LockedQueue<std::pair<Common::UnitId, Common::UnitId>> _assists;

    // TICK 레인만 쓴다.
    uint32_t _farMoveTicks{kDefaultFarMoveTicks};
    uint64_t _tickCount{};

    // 테스트 훅. 레인이 돌기 전에만 쓰고 그 뒤로는 어느 레인이든 읽기만 한다(잠그지 않는다 -- Set*ForTest 주석).
    FanoutObserver _fanoutObserver;
    FanoutRouteObserver _fanoutRouteObserver;
    GhostSyncObserver _ghostSyncObserver;
    KillLootGrantObserver _killLootGrantObserver;
    MailExpireObserver _mailExpireObserver;

    // 고스트. 표와 받은 조각은 TICK 레인만 쓴다. 전투 통지는 병렬 틱에서도 쌓여 잠근다.
    bool _isGhostEnabled{false};
    // 이 밖이 경계 띠다(SetLimits)
    Common::ZoneRect _ghostInner{
        Common::ZoneRect{_def.xMin, _def.xMax, _def.yMin, _def.yMax}.Inflated(-Common::kGhostBand)};
    std::unordered_map<Common::UnitId, GhostEntry> _ghosts;
    std::unordered_map<Common::ZoneId, GhostSeen> _ghostSeens;
    std::vector<Common::W2ZGhostSync> _pendingGhostSyncs;
    mutable Core::LockedQueue<Common::GhostEvent> _ghostEvents;

    // TICK 레인만 쓴다(Resolve 가 넣고 같은 틱의 BuildGhostSync 가 꺼낸다).
    std::vector<PendingHit> _outgoingHits;
    OutgoingHitStats _outgoingStats;
    uint64_t _unreadableGhostNotifies{};
    void LogBoundaryHits();
    void LogCasts();

    // 존이 뜰 때만 쓰고 뒤로는 읽기만 한다.
    ZoneLimits _limits{};
    std::vector<Common::ZoneRect> _trainingAreas;

    // TICK 레인만 쓴다.
    EKillLootGrant _killLootGrant{EKillLootGrant::All};
    std::vector<KillLoot> _killLoots;
    uint64_t _killLootOffered{};
    uint64_t _killExpOffered{};

    ZonePerf _perf;
    void StorePerfCounts();
};
