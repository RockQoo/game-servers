#pragma once

#include "App/ZoneDef.h"
#include "Unit/UnitContainer.h"
#include "Zone/AoiGrid.h"
#include "Zone/CombatResolver.h"
#include "Zone/LootSpawner.h"
#include "Zone/MonsterSpawner.h"

#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/Wire.h"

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

    // ── 시야(AOI) ── 어느 레인에서나 부른다(격자 읽기 잠금)

    [[nodiscard]] const AoiGrid::RwLocked& Aoi() const noexcept { return _aoi; }

    // 이 유닛을 보는 플레이어들의 연결(자기 포함, 존 이동 중인 사람 제외).
    [[nodiscard]] std::vector<Core::SessionId> SessionsNear(const Common::UnitId unitId) const;

    // 유닛 하나의 일(이동·공격·부활)을 그 유닛 둘레에 알린다.
    template <typename TPacket>
    void NotifyNear(const Common::UnitId unitId, const TPacket& packet) const
    {
        Common::AssertDirection<TPacket, Common::EPacketDirection::Z2C>();
        FanoutTo(SessionsNear(unitId), TPacket::kPacketId, Common::ToBytes(packet));
    }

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

    // 존이 뜰 때 한 번(레인 시작 전). 존 가운데 둘레에 고르게 세운다. 다음 틱에 편입된다.
    void SpawnMonsters(const int32_t count);

    // 이 존의 한 명에게. Zone 은 클라이언트와 직접 연결되지 않으므로 World 를 거치는
    // 봉투에 담긴다 -- 부르는 쪽은 그걸 몰라도 된다.
    void SendToClient(const Core::SessionId clientSessionId, const PacketId innerPacketId,
                      const std::span<const byte> payload) const;

    // ── TICK 레인 ─────────────────────────────────────────────────────────────

        // **병렬 틱 중에 여러 스레드가 부른다.** 경계를 넘는 일은 드물어서(대부분의 틱에
    // 한 건도 없다) 작은 뮤텍스로 충분하다 -- 여기를 락 없이 만들려고 유닛마다 칸을
    // 잡아두면 접속자 수만큼 빈 칸이 생긴다.
    void ReportCrossing(const Common::UnitId unitId, const float x, const float y);

    // 몬스터 배치 반지름. 입장 지점(존 가운데)에서 어그로 반경보다 멀고, 존 가운데끼리 잇는 길에서 비스듬히 비켜 선다.
    static constexpr float kMonsterRingRadius = 25.0f;

    // 틱이 끝난 뒤 TICK 레인이 한 번에 걷어간다. 걷어가면 통이 빈다.
    [[nodiscard]] std::vector<ZoneCrossing> TakeCrossings();

private:
    // 틱이 끝난 뒤(TICK 레인 하나) 격자를 고치고, 보이기 시작한/그친 짝을 사람마다 한 통씩 모아 보낸다.
    void UpdateAoi(const UnitContainer::TickChanges& changes);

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

    FanoutObserver _fanoutObserver;
};
