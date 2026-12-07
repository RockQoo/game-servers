#pragma once

#include "App/ZoneDef.h"
#include "Unit/UnitContainer.h"
#include "Zone/AoiGrid.h"
#include "Zone/CombatResolver.h"
#include "Zone/LootSpawner.h"
#include "Zone/MonsterSpawner.h"
#include "Zone/ZonePerf.h"

#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

class GhostUnit;
class Player;

// 존 하나의 **게임 세계**. 로스터와 공간 상태가 여기 있고, 그 위에서 도는 처리기
// (`ZoneProcessor` · `TickProcessor` · `BroadcastProcessor`)는 **데이터를 갖지 않는다.**
//
// **왜 처리기가 아니라 여기에 두는가**: 같은 존을 여러 레인이 본다.
//
//   ZoneProcessor(BASIC, owner = playerId)  판단하고 예약한다 -- 이동 검증, 콘텐츠, 입·퇴장
//   TickProcessor(TICK,  owner = 존 틱 주인) 예약된 것을 실행한다 -- 적분, 경계 판정, 만기
//
// 처리기마다 상태를 들면 같은 세계가 여러 벌이 된다. 그래서 세계는 이 객체 하나뿐이고,
// 처리기들이 `shared_ptr` 로 같은 것을 가리킨다.
//
// 존 경계를 넘은 유닛 하나.
struct ZoneCrossing final
{
    Common::UnitId unitId{};
    float x{};
    float y{};
};

// 처치자에게 바로 넣어 줄 룻 하나 묶음과 경험치(몬스터 한 마리). TICK 이 모아 처치자의 BASIC 레인으로 넘긴다(EZoneMsg::KillLoot).
// 룻은 설정(loot.kill_grant)을 따르고 비어 있을 수 있다. 경험치는 설정과 상관없이 늘 실린다(Docs/levels.html).
// killerObject 는 처치한 그 객체다 -- 모은 뒤 처치자가 나갔다가 같은 id 로 다시 들어오면 새 객체는 받지 않는다(리뷰 R3, 시전의 casterObject 와 같다).
struct KillLoot final
{
    Common::PlayerId killer{};
    std::weak_ptr<Player> killerObject;
    std::vector<Common::UnitId> loots;
    int32_t exp{};   // 그 몬스터의 경험치(monsters.csv exp)
};

// **World 링크를 존이 소유한다.** 연결이 zoneId 하나당 하나라, "이 유닛의 변경을 어디로
// 올리나"의 답이 곧 그 유닛이 속한 존이다.
class Zone final
{
public:
    using SPtr = std::shared_ptr<Zone>;

    Zone(const ZoneDef& def, Core::SessionHolder& worldLink);

    Zone(const Zone&) = delete;
    Zone& operator=(const Zone&) = delete;

    [[nodiscard]] Common::ZoneId GetZoneId() const noexcept { return _def.zoneId; }
    [[nodiscard]] const ZoneDef& GetDef() const noexcept { return _def; }

    // 이 존의 변경을 World 로 올리는 링크. Player 가 생성될 때 이걸 받아 든다.
    [[nodiscard]] Core::SessionHolder& GetWorldLink() const noexcept { return _worldLink; }

    [[nodiscard]] UnitContainer& Units() noexcept { return _unitContainer; }
    [[nodiscard]] const UnitContainer& Units() const noexcept { return _unitContainer; }

    // **TICK 레인 전용.** 유닛 전원을 (병렬로) 돌리고, 전투 2단계(적중 적용)를 한 뒤, 그 사이에 예약된
    // 입·퇴장을 확정한다. 순서를 바꾸면 순회 중에 목록이 바뀐다.
    void Tick(const UnitTickContext& context);

    // ── BASIC 레인 ────────────────────────────────────────────────────────────
    //
    // 패킷 하나를 그 사람에게 내려보낸다. **처리기는 여기까지만 안다** -- 누가 받는지는
    // 컨테이너가 찾고, 무엇을 하는지는 그 유닛이 정한다.
    // 그 사람이 이 존에 없으면 false (아직 입장 전이거나 이미 퇴장했다).
    [[nodiscard]] bool Handle(const Common::PlayerId playerId, const PacketId packetId,
                              const std::span<const byte> payload);

    // 이 존 전원에게(채팅). **대상 목록을 여기서 만들어 BROADCAST 레인으로 넘긴다** -- 받는
    // 쪽이 컨테이너를 다시 보면 그 레인이 이 존의 락에 묶인다.
    // 본문은 가져간다(&&): 호출부가 막 만든 `ToBytes(...)` 를 복사 없이 레인 메시지로 옮긴다.
    void Fanout(const PacketId innerPacketId, std::vector<byte>&& payload,
                const Core::SessionId excludeClientSessionId = 0) const;

    // 정해진 사람들에게. 같은 BROADCAST 레인을 지나므로 존 안의 다른 통지와 보낸 순서가 지켜진다.
    void FanoutTo(std::vector<Core::SessionId>&& targets, const PacketId innerPacketId,
                  std::vector<byte>&& payload) const;

    // **테스트 전용.** 넣으면 팬아웃을 BROADCAST 레인 대신 여기로 넘긴다(레인 없이 존 하나만 띄운 테스트가
    // 누구에게 무엇이 나가는지 본다). 레인이 돌기 전에 한 번 넣는다.
    using FanoutObserver = std::function<void(const std::vector<Core::SessionId>& targets, PacketId innerPacketId,
                                              const std::vector<byte>& payload)>;
    void SetFanoutObserverForTest(FanoutObserver observer) { _fanoutObserver = std::move(observer); }

    // **테스트 전용.** 넣으면 틱 끝의 고스트 조각을 World 링크 대신 여기로 넘긴다(존 둘을 띄운 테스트가 World 대신 이어 준다).
    using GhostSyncObserver = std::function<void(std::vector<Common::Z2WGhostSync>&& chunks)>;
    void SetGhostSyncObserverForTest(GhostSyncObserver observer) { _ghostSyncObserver = std::move(observer); }

    // **테스트 전용.** 처치 즉시 지급(PlayerLoot::GrantKillLoot)이 룻 하나를 넣기 직전에 부른다. 여기서 던져 중간 예외를 흉내 낸다(리뷰 R2·C1-02).
    // 팬아웃 훅과 같은 규칙이다: 잠그지 않으므로 **레인이 돌기 전에만** 넣고 뺀다(레인 없이 한 스레드로 처리기를 부르는 테스트는 그 사이 언제든).
    // 제품은 넣지 않아 여러 BASIC 레인이 읽기만 한다(빈 std::function 검사 한 번, 2차 리뷰 C1-07).
    using KillLootGrantObserver = std::function<void(Common::UnitId loot)>;
    void SetKillLootGrantObserverForTest(KillLootGrantObserver observer) { _killLootGrantObserver = std::move(observer); }
    void NotifyKillLootGrantForTest(const Common::UnitId loot) const
    {
        if (_killLootGrantObserver)
        {
            _killLootGrantObserver(loot);
        }
    }

    // **테스트 전용.** 우편 만료(PlayerMail::Tick)가 만료된 우편을 지운 뒤(태스크가 쌓인 뒤) 부른다. 오류 코드를 돌려주면 그 작업을 SetError 로
    // 실패시키고, 던지면 예외로 빠진다 -- 서버가 연 작업(요청 번호 0)이 실패하는 두 길을 흉내 낸다(3차 리뷰 C1-02·C1-03). 위 훅과 같은 규칙이다
    // (TICK 레인이 읽기만 한다).
    using MailExpireObserver = std::function<EErrorCode(Common::UnitId player)>;
    void SetMailExpireObserverForTest(MailExpireObserver observer) { _mailExpireObserver = std::move(observer); }
    [[nodiscard]] EErrorCode NotifyMailExpireForTest(const Common::UnitId player) const
    {
        return _mailExpireObserver ? _mailExpireObserver(player) : EErrorCode::Success;
    }

    // ── 시야(AOI) ── 어느 레인에서나 부른다(격자 읽기 잠금)

    [[nodiscard]] const AoiGrid::RwLocked& Aoi() const noexcept { return _aoi; }

    // 이 유닛을 Near(3x3)로 / 보이는 범위(5x5)로 보는 플레이어들의 연결(자기 포함, 존 이동 중인 사람 제외).
    [[nodiscard]] std::vector<Core::SessionId> SessionsNear(const Common::UnitId unitId) const;
    [[nodiscard]] std::vector<Core::SessionId> SessionsVisible(const Common::UnitId unitId) const;

    // 경계 띠에 있으면 옆 존으로도 가므로 받는 쪽이 넘기는 목록(Common::GhostNotifies)의 패킷만 보낸다(리뷰 C1-01). QueueGhostEvent 가
    // 부른다. 목록에 없는 통지를 둘레에 보내려면 목록에 더하거나(옆 존 관찰자도 받아야 하면) FanoutTo(SessionsNear/SessionsVisible(...)) 로 보낸다.
    template <typename TPacket>
    static constexpr void AssertGhostNotify()
    {
        static_assert(Common::GhostNotifies::kContains<TPacket>,
                      "고스트 목록(Common::GhostNotifies, ZoneLinkPackets.h)에 없는 통지다 -- 받는 존이 버린다");
    }

    // 자세한 일(공격·피격)은 Near 에만 알린다. 그 유닛이 경계 띠에 있으면 옆 존의 고스트 둘레에도 같은 범위로 간다.
    template <typename TPacket>
    void NotifyNear(const Common::UnitId unitId, const TPacket& packet) const
    {
        Common::AssertDirection<TPacket, Common::EPacketDirection::Z2C>();
        auto bytes = Common::ToBytes(packet);
        QueueGhostEvent<TPacket>(unitId, false, bytes);
        FanoutTo(SessionsNear(unitId), TPacket::kPacketId, std::move(bytes));
    }

    // 상태가 바뀌는 일(죽음·부활)은 Far 까지 알린다 -- 멀리서도 쓰러지고 일어나는 것은 보인다.
    template <typename TPacket>
    void NotifyVisible(const Common::UnitId unitId, const TPacket& packet) const
    {
        Common::AssertDirection<TPacket, Common::EPacketDirection::Z2C>();
        auto bytes = Common::ToBytes(packet);
        QueueGhostEvent<TPacket>(unitId, true, bytes);
        FanoutTo(SessionsVisible(unitId), TPacket::kPacketId, std::move(bytes));
    }

    // 적중 결과. 맞은 쪽 둘레로(죽인 한 방이면 Far 까지, 아니면 Near) 알리고, 때린 사람이 이 존의 플레이어면 그 둘레 밖이어도
    // 본인에게 한 번 보낸다 -- 받는 사람은 통지 순간 위치로 고르므로 판정 뒤 물러난 공격자가 자기 한 방을 놓치지 않게(리뷰 2차 C1-01).
    // 경계 너머 공격자는 고스트 이벤트로 돌아온 같은 통지를 공격자 존이 같은 규칙으로 보낸다(UpdateAoi).
    // 본인을 찾는 곳은 통지를 보내는 존의 컨테이너다. 판정 뒤 공격자가 대상 존으로 옮겨 왔으면 대상 존이, 대상이 고스트로 보이는
    // 다른 옆 존으로 옮겨 갔으면 그 존이 보낸다. 예외: 통지 순간 공격자가 존 이동 중(IsCrossingZone)이거나 그런 존 어디에도 없으면
    // 본인 통지는 없다(타격은 들어간다).
    void NotifyAttack(const Common::Z2CAttackNotify& notify, const bool killed) const;

    // Far 관찰자에게 이동을 몇 틱에 한 번 보낼지(1 이면 Near 와 같이 틱마다). 존이 뜰 때 한 번(레인 시작 전).
    void SetFarMoveTicks(const uint32_t ticks) noexcept { _farMoveTicks = std::max(ticks, 1u); }

    // ── 고스트(경계 너머 보이기) ── Common::GhostSyncPacket 주석이 전체 흐름이다
    //
    // 시야 격자는 존 사각형보다 띠(Common::kGhostBand)만큼 넓다. 옆 존이 보낸 복제(GhostUnit)가 그 띠에 들어가
    // 이 존 사람들의 Near/Far 에 평소대로 보인다. 고스트는 격자와 아래 표에만 있고 컨테이너에는 없다.
    //
    // 존 이동 때 깜빡이지 않게 둘을 바꿔 끼운다(Zone.cpp UpdateAoi):
    //   고스트 -> 진짜  그 사람이 이 존에 들어오면 격자의 고스트 자리에 진짜를 끼운다(보던 사람에게 사라짐·출현이 없다)
    //   진짜 -> 고스트  이 존을 떠난 사람(존 밖 좌표에서 빠짐)은 고스트로 바꿔 끼우고, 옆 존 조각이 이어받을 때까지 잠깐 남긴다

    // 켜면 틱마다 경계 띠의 조각을 World 로 올리고 전투 통지를 모은다. 존이 뜰 때 한 번(레인 시작 전).
    void SetGhostEnabled(const bool enabled) noexcept { _ghostEnabled = enabled; }

    // **TICK 레인.** 이번 틱에 올릴 조각들: 경계 띠 안의 플레이어·몬스터 상태 전부와 그동안 모인 전투 통지. 모인 통지는 비운다.
    // 틱 끝(시야 갱신 뒤)에 Tick 이 부르고, 테스트가 직접 본다.
    [[nodiscard]] std::vector<Common::Z2WGhostSync> BuildGhostSync(const int64_t sentAtUs);

    // **TICK 레인.** 옆 존이 보낸 조각. 쌓아 두었다가 다음 틱 시야 갱신 때 반영한다.
    void ReceiveGhostSync(const Common::W2ZGhostSync& sync) { _pendingGhostSyncs.push_back(sync); }

    // **TICK 레인.** 지금 이 존 격자에 있는 고스트.
    [[nodiscard]] bool IsGhost(const Common::UnitId unitId) const { return _ghosts.contains(unitId); }

    // 옆 존 조각에서 빠졌지만 존 이동 중이던 고스트, 이 존을 떠나 고스트가 된 사람을 남겨 두는 틱 수(1초).
    static constexpr uint32_t kGhostLingerTicks = 20;

    // 원본 존의 조각이 이만큼(2초) 오지 않으면 그 존이 보내던 고스트를 지운다(링크 끊김, 그 존이 고스트를 끔).
    // 부하로 조각이 잠깐 밀리는 것과 가리려고 남겨 두는 시간보다 길게 잡는다.
    static constexpr uint32_t kGhostStaleTicks = 40;

    // ── 경계 너머 전투 ── Docs/zone-boundary-combat.html
    //
    // 어느 레인에서나. 시야 격자의 고스트(경계 너머 유닛). 없거나 이 존의 진짜 유닛이면 nullptr.
    [[nodiscard]] std::shared_ptr<const GhostUnit> FindGhost(const Common::UnitId unitId) const;

    // **TICK 레인(Resolve).** 고스트에게 한 타격을 이번 틱 고스트 조각에 싣는다. 실을 때(BuildGhostSync) 그 고스트를 보내 준
    // 존을 고른다 -- 그때 고스트가 없거나 아무 존도 이어받지 않은(남겨 둔) 고스트면 버리고 센다(결정 ③).
    // 이 존이 고스트 조각을 보내지 않으면(ghost.route = off) 실을 조각이 없으므로 쌓지 않고 바로 버리고 센다.
    void ForwardHit(const PendingHit& hit)
    {
        if (!_ghostEnabled)
        {
            ++_outgoingStats.dropped;
            return;
        }
        _outgoingHits.push_back(hit);
    }

    // 경계 타격 수. 보낸 쪽(Sent·DroppedAtSource)은 이 존이 고스트에게 한 것, 받은 쪽은 CombatResolver::GetIncomingStats.
    struct OutgoingHitStats
    {
        uint64_t sent{};
        uint64_t dropped{};
    };
    [[nodiscard]] OutgoingHitStats GetOutgoingHitStats() const noexcept { return _outgoingStats; }

    // 옆 존이 보낸 고스트 공격 통지 중 읽을 수 없어 버린 수(다음 경계 타격 로그까지). 버린 통지는 클라이언트에 보내지 않는다.
    [[nodiscard]] uint64_t GetUnreadableGhostNotifies() const noexcept { return _unreadableGhostNotifies; }

    // 경계 타격 집계를 로그로 남기는 주기(10초). 0 이 아닌 값이 있을 때만 남긴다.
    static constexpr uint64_t kBoundaryHitLogTicks = 200;

    // 부하 지표가 켜졌을 때 유닛 수를 세는 주기(20틱 = 1초).
    static constexpr uint64_t kPerfCountTicks = 20;

    // 지금 보이는 유닛 전부를 그 사람에게 다시 보낸다. 존 이동이 되돌아와 클라이언트가 시야를 비웠을 때.
    void SendFullView(const Unit& viewer) const;

    // ── 전투 ── 두 단계(CombatResolver.h). 판정은 공격한 쪽의 주인 레인, 적용은 이 존의 틱

    [[nodiscard]] CombatResolver& Combat() noexcept { return _combat; }
    [[nodiscard]] const CombatResolver& Combat() const noexcept { return _combat; }

    // 몬스터 자리들. 죽은 몬스터를 치우고 새 unitId 로 다시 세운다(TICK).
    [[nodiscard]] const MonsterSpawner& Spawner() const noexcept { return _spawner; }

    // 바닥 룻. 몬스터가 죽으면 떨어지고 30초 뒤 치운다(TICK). 줍기는 PlayerLoot(BASIC)가 한다.
    [[nodiscard]] LootSpawner& Loots() noexcept { return _loots; }
    [[nodiscard]] const LootSpawner& Loots() const noexcept { return _loots; }

    // 존이 뜰 때 한 번(레인 시작 전). 존 전체에 격자로 흩어 세운다(n x n 칸, n = ceil(sqrt(count))). 자리는 그 칸 가운데가 든
    // 시야 칸의 가운데라 시야 칸 경계 위에 서지 않는다. 다음 틱에 편입된다.
    void SpawnMonsters(std::span<const MonsterSpec* const> monsters);

    // 존이 뜰 때 한 번(레인 시작 전). 정해진 자리에 한 마리(spawns.csv 의 x·y 줄 -- 경계 옆 테스트 몹, 몰이 스폰 한 자리).
    // respawn 이 있으면 그 자리는 기본 대신 이만큼 뒤에 다시 선다(몰이 스폰의 짧은 리스폰).
    void SpawnMonsterAt(const MonsterSpec& spec, const Common::Position home,
                        const std::optional<std::chrono::milliseconds> respawn = std::nullopt);

    // 이 존의 한 명에게. Zone 은 클라이언트와 직접 연결되지 않으므로 World 를 거치는
    // 봉투에 담긴다 -- 부르는 쪽은 그걸 몰라도 된다.
    void SendToClient(const Core::SessionId clientSessionId, const PacketId innerPacketId,
                      const std::span<const byte> payload) const;

    // ── TICK 레인 ─────────────────────────────────────────────────────────────

        // **병렬 틱 중에 여러 스레드가 부른다.** 경계를 넘는 일은 드물어서(대부분의 틱에
    // 한 건도 없다) 작은 뮤텍스로 충분하다 -- 여기를 락 없이 만들려고 유닛마다 칸을
    // 잡아두면 접속자 수만큼 빈 칸이 생긴다.
    void ReportCrossing(const Common::UnitId unitId, const float x, const float y);

    // 틱이 끝난 뒤 TICK 레인이 한 번에 걷어간다. 걷어가면 통이 빈다.
    [[nodiscard]] std::vector<ZoneCrossing> TakeCrossings();

    // ── 요청·모델 상한 ── zone.cfg move.max_step·mail.*·bag.max_stack(App/ZoneDef.h ZoneLimits)
    //
    // 존이 뜰 때 한 번(레인 시작 전). 뒤로는 읽기만 하므로 여러 레인이 잠금 없이 읽는다.
    void SetLimits(const ZoneLimits& limits) noexcept { _limits = limits; }
    [[nodiscard]] const ZoneLimits& GetLimits() const noexcept { return _limits; }

    // ── 처치 즉시 지급 ── Docs/farming.html
    //
    // 존이 뜰 때 한 번(레인 시작 전).
    void SetKillLootGrant(const EKillLootGrant mode) noexcept { _killLootGrant = mode; }
    [[nodiscard]] EKillLootGrant GetKillLootGrant() const noexcept { return _killLootGrant; }

    // **TICK 레인(Resolve).** 몬스터가 죽어 떨어진 룻을 처치자에게 바로 넣어 줄지 정해 모은다. 넣지 않는 경우(룻은 바닥에 그대로):
    // 설정이 끔(또는 반사만인데 평소 처치), 처치자가 이 존 플레이어가 아님(몬스터·떠난 사람), 옆 존이 판정한 타격(Incoming --
    // 처치자의 지갑·가방이 다른 존 프로세스에 있다). 실제로 넣는 것은 처치자의 BASIC 레인(PlayerLoot::GrantKillLoot)이다.
    // exp(그 몬스터의 경험치)는 같은 묶음에 실어 같은 길로 보낸다 -- 설정과 상관없이, 처치자가 이 존 플레이어이고 길이 Local 일 때만
    // (지급은 PlayerLevel::GrantKillExp). 룻이 설정으로 빠져도 경험치가 있으면 묶음을 보낸다.
    void OfferKillLoot(const Common::UnitId killer, const PendingHit::ERoute route, const bool byReflect,
                       std::vector<Common::UnitId>&& loots, const int32_t exp = 0);

    // **TICK 레인.** 틱 끝에 TickProcessor 가 걷어 가 처치자마다 BASIC 레인으로 넘긴다(테스트는 직접 걷는다). 걷으면 통이 빈다.
    [[nodiscard]] std::vector<KillLoot> TakeKillLoots() { return std::exchange(_killLoots, {}); }

    // pack 몬스터의 부름. **병렬 틱 중에 여러 스레드가 부른다** -- 받는 몬스터의 AI 칸을 여기서 잠그면 서로 부르는 두 마리가
    // 교착하므로 모아만 두고, 틱이 끝난 뒤 TICK 레인 한 스레드가 넣는다(ApplyAssists, Tick 안).
    void RequestAssist(const Common::UnitId helper, const Common::UnitId target);

    // 부하 지표(zone.cfg intervals.perf_ms). TICK·BROADCAST 레인이 더하고 지표 스레드가 읽는다(ZonePerf 주석).
    [[nodiscard]] ZonePerf& Perf() noexcept { return _perf; }

private:
    // 틱이 끝난 뒤(TICK 레인 하나) 격자를 고치고, 보이기 시작한/그친 짝을 사람마다 한 통씩 모아 보낸다.
    void UpdateAoi(const UnitContainer::TickChanges& changes);

    // 그 유닛이 경계 띠에 있으면 통지를 이번 틱 조각에 싣는다. 병렬 틱(부활)에서도 불려 잠근다. 고스트 조각에 싣는 길은 모두 여기를
    // 지나므로 목록(Common::GhostNotifies) 밖 패킷이면 여기서 빌드가 막힌다(NotifyNear/NotifyVisible/NotifyAttack, 리뷰 3차 C1-01).
    template <typename TPacket>
    void QueueGhostEvent(const Common::UnitId unitId, const bool visibleRange, const std::vector<byte>& payload) const
    {
        AssertGhostNotify<TPacket>();
        QueueGhostEventBytes(unitId, visibleRange, TPacket::kPacketId, payload);
    }

    // QueueGhostEvent<TPacket> 의 본체. 직접 부르지 않는다(목록 검사를 건너뛴다).
    void QueueGhostEventBytes(const Common::UnitId unitId, const bool visibleRange, const PacketId packetId,
                              const std::vector<byte>& payload) const;

    // 받는 사람 목록에 그 공격자 본인을 더한다(이 존의 플레이어이고, 존 이동 중이 아니고, 이미 없을 때만).
    void AddAttackerSession(std::vector<Core::SessionId>& sessions, const Common::UnitId attackerId) const;

    // 이번 틱 조각을 만들어 World 로 올린다.
    void SendGhostSync();

    struct GhostEntry
    {
        std::shared_ptr<GhostUnit> unit;
        Common::ZoneId source;      // 지금 이 고스트를 보내 주는 존. 무효면 이 존을 떠난 사람이라 아직 아무도 이어받지 않았다
        uint32_t lingerTicks{};     // 0 이 아니면 남겨 둔 고스트다. 0 이 되는 틱에 지운다
        bool handingOff{};          // 마지막 상태가 존 이동 중이었다
    };

    // 한 원본 존의 지금 틱 조각에서 본 고스트들. 마지막 조각에서 이것에 없는 고스트를 지운다.
    struct GhostSeen
    {
        uint64_t tickSeq{};
        uint64_t lastTick{};   // 이 원본의 조각을 마지막으로 반영한 이 존의 틱(_tickCount)
        std::unordered_set<Common::UnitId> unitIds;
    };

    static constexpr uint32_t kDefaultFarMoveTicks = 4;

    // 담당 구간을 필드로 흩지 않고 정의 그대로 들고 있는다 -- 경계 검사(ZoneDef::Contains)를
    // 한 곳에만 두면 x/y 중 한쪽만 빠뜨리는 실수가 안 생긴다.
    const ZoneDef _def;

    Core::SessionHolder& _worldLink;

    UnitContainer _unitContainer;
    AoiGrid::RwLocked _aoi;
    CombatResolver _combat{*this};
    MonsterSpawner _spawner{*this};
    LootSpawner _loots{*this};

    std::mutex _crossingsMutex;
    std::vector<ZoneCrossing> _crossings;

    void ApplyAssists();
    std::mutex _assistsMutex;
    std::vector<std::pair<Common::UnitId, Common::UnitId>> _assists;   // (도울 몬스터, 대상)

    // TICK 레인만 쓴다. Far 이동은 _tickCount 가 _farMoveTicks 의 배수인 틱에만 나간다.
    uint32_t _farMoveTicks{kDefaultFarMoveTicks};
    uint64_t _tickCount{};

    // 테스트 훅. 레인이 돌기 전에만 쓰고 그 뒤로는 어느 레인이든 읽기만 한다(잠그지 않는다 -- Set*ForTest 주석).
    FanoutObserver _fanoutObserver;
    GhostSyncObserver _ghostSyncObserver;
    KillLootGrantObserver _killLootGrantObserver;
    MailExpireObserver _mailExpireObserver;

    // 고스트. 표와 받은 조각은 TICK 레인만 쓴다. 전투 통지는 병렬 틱에서도 쌓여 잠근다.
    bool _ghostEnabled{false};
    const Common::ZoneRect _ghostInner{Common::ZoneRect{_def.xMin, _def.xMax, _def.yMin, _def.yMax}.Inflated(-Common::kGhostBand)};   // 이 밖이 경계 띠다
    std::unordered_map<Common::UnitId, GhostEntry> _ghosts;
    std::unordered_map<Common::ZoneId, GhostSeen> _ghostSeen;
    std::vector<Common::W2ZGhostSync> _pendingGhostSyncs;
    mutable std::mutex _ghostEventsMutex;
    mutable std::vector<Common::GhostEvent> _ghostEvents;

    // 경계 너머 타격. TICK 레인만 쓴다(Resolve 가 넣고 같은 틱의 BuildGhostSync 가 꺼낸다).
    std::vector<PendingHit> _outgoingHits;
    OutgoingHitStats _outgoingStats;
    uint64_t _unreadableGhostNotifies{};   // UpdateAoi(TICK)가 센다
    void LogBoundaryHits();
    void LogCasts();   // 10초마다 시전 시작·쏨·취소 수, 반사 처치·즉시 지급 제안 수(0 이 아닐 때만)

    // 요청·모델 상한. 존이 뜰 때만 쓰고 뒤로는 읽기만 한다.
    ZoneLimits _limits{};

    // 처치 즉시 지급. TICK 레인만 쓴다.
    EKillLootGrant _killLootGrant{EKillLootGrant::All};
    std::vector<KillLoot> _killLoots;
    uint64_t _killLootOffered{};
    uint64_t _killExpOffered{};   // 경험치를 실어 넘긴 처치 수(10초 로그 KillExpOffered). TICK 만

    ZonePerf _perf;
    void StorePerfCounts();   // 지표가 켜졌을 때 kPerfCountTicks 마다 유닛 수를 센다(TICK)
};
