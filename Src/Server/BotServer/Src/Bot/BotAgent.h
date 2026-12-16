#pragma once

#include "App/BotConfig.h"
#include "Bot/BotBrain.h"
#include "Data/BotGameData.h"
#include "Server/Common/Gen/ClientWorld.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Core/Src/Network/Connector.h"
#include "Server/Core/Src/Network/IPacketHandler.h"

// 봇 전부의 기술 집계(틱 스레드만). BotManager 가 주기마다 로그로 남기고 비운다. 키 = 기술 번호.
struct BotSkillStats
{
    std::flat_map<uint8_t, uint64_t> sentCounts;
    std::flat_map<uint8_t, uint64_t> hitCounts;
    std::flat_map<Common::EAttackReject, uint64_t> rejectCounts;

    [[nodiscard]] bool IsEmpty() const noexcept
    {
        return sentCounts.empty() && hitCounts.empty() && rejectCounts.empty();
    }
};

// 봇 하나 = Gateway 접속 하나. 사람 클라이언트와 같은 패킷만 보낸다(서버가 봇이라고 봐주는 것은 머리 위 상태 패킷 하나뿐이다).
// 스레드: 네트워크 콜백(I/O 스레드)은 받은 것을 상자에 넣기만 하고, 판단·보내기는 전부 틱 스레드(BotManager::Tick)의 Tick 에서 한다.
// 수명: 접속이 열린 뒤엔 OnClosed 를 받기 전까지 지우지 않는다(Core 가 이 객체를 참조로 들고 콜백을 부른다).
class BotAgent final : public Core::IPacketHandler
{
public:
    using UPtr = std::unique_ptr<BotAgent>;
    using Clock = std::chrono::steady_clock;

    enum class EKind : uint8_t
    {
        // 사람이 맡긴 캐릭터. 일회용 토큰으로 한 번 들어오고 끊기면 끝
        Offline,
        // 개발 봇. 증명 값 + 일반 로그인, 끊기면 BotManager 가 다시 붙인다
        Dev,
    };

    enum class EPhase : uint8_t
    {
        Connecting,
        LoggingIn,
        InGame,
        // 다시 쓰지 않는다. 접속이 남았으면 닫기를 요청해 둔 상태
        Finished,
    };

    struct Setup
    {
        EKind kind{EKind::Dev};
        std::string playerName;
        // 오프라인 봇 = World 가 준 일회용 토큰, 개발 봇 = 이름과 함께 World 에 알린 증명 값
        Common::BotToken token{};
        // 오프라인 봇
        Common::PlayerId playerId{};
        Common::SkillId attackSkill{};
        // 개발 봇
        std::string password;
        Common::ECharacterClass characterClass{Common::ECharacterClass::None};
        size_t randomPoints{0};

        std::vector<Common::Position> waypoints;
    };

    BotAgent(Setup setup, const BotGameData& data, const BotConfig& config, BotSkillStats& skillStats,
             Clock::time_point createdAt);

    // ── I/O 스레드 ──
    void OnSessionOpened(const Core::Session::SPtr& session) override;
    void OnPacket(const Core::Session::SPtr& session, const Core::PacketHeader& header,
                  std::span<const byte> payload) override;
    void OnClosed(const Core::Session::SPtr& session, const std::error_code& reason) override;

    // ── 틱 스레드 ──
    void Tick(Clock::time_point now);

    // 접속을 닫고 끝낸다(종료·로그인 시간 초과). 접속 전이면 재시도를 멈춘다.
    void Finish(std::string_view reason);

    void SetConnector(Core::Connector::SPtr connector) { _connector = std::move(connector); }

    [[nodiscard]] EKind GetKind() const noexcept { return _setup.kind; }
    [[nodiscard]] EPhase GetPhase() const noexcept { return _phase; }
    // 로그인을 거절당해 끝났으면 그 코드(아니면 Success).
    [[nodiscard]] Common::EErrorCode GetLoginRefusal() const noexcept { return _loginRefusal; }
    [[nodiscard]] const std::string& GetName() const noexcept { return _setup.playerName; }
    [[nodiscard]] Common::PlayerId GetPlayerId() const noexcept { return _setup.playerId; }
    [[nodiscard]] Common::EBotState GetState() const noexcept { return _sentState; }
    [[nodiscard]] Common::Position GetPosition() const noexcept { return _self; }
    [[nodiscard]] std::span<const Common::Position> GetWaypoints() const noexcept { return _setup.waypoints; }

    // 지워도 되는가: 접속이 열렸다면 OnClosed 까지 받았고, 열린 적 없으면 Connector 가 이 봇을 놓았다(Stop 뒤 열림 콜백이 다시 오지 않는다).
    [[nodiscard]] bool IsSafeToDelete() const;
    [[nodiscard]] bool HasOpened() const;

private:
    struct Frame
    {
        PacketId packetId{};
        std::vector<byte> payloadBytes;
    };

    // 상자에서 한 번에 꺼낸다(잠금 한 번).
    struct Inbox
    {
        Core::Session::SPtr session;
        std::vector<Frame> frames;
        bool isClosed{false};
    };
    [[nodiscard]] Inbox TakeInbox();

    void SendLogin();
    void OnFrame(const Frame& frame, Clock::time_point now);
    void OnLoginResult(const Common::W2CLogin& result, Clock::time_point now);
    void OnEnterZone(Common::ZoneId zoneId);
    void SetUpSkills(const BotGameData::ClassInfo* info);
    void OnAttackRejected(const Common::Z2CAttackRejected& rejected);
    void OnMySkillNotify(const Common::Z2CSkillNotify& notify, Clock::time_point now);
    void ClearRootedWait() noexcept;
    void ReleaseRootFor(Common::SkillId skill) noexcept;
    void OnUnitAppear(const Common::Z2CUnitAppear& appear);
    void OnUnitDisappear(const Common::Z2CUnitDisappear& gone);
    void OnMoveNotify(const Common::Z2CMoveNotify& moves);
    void OnAttackNotify(const Common::Z2CAttackNotify& attack);
    void OnRespawnNotify(const Common::Z2CRespawnNotify& respawn);
    void OnTaskResult(const Common::Z2CTaskResult& result);
    void OnHpNotify(const Common::Z2CHpNotify& notify);
    void OnLevelUpNotify(const Common::Z2CLevelUpNotify& levelUp);
    void Act(Clock::time_point now);
    void TryAttack(Common::UnitId target, Clock::time_point now);
    void OnSkillSent(BotBrain::SkillSlot& slot, Clock::time_point now);
    // 걸었으면 true.
    [[nodiscard]] bool TryStepToward(const Common::Position& goal, float stopAt, Clock::time_point now);
    void PickRandomWaypoints();

    template <typename TPacket>
    void Send(const TPacket& packet);

    Setup _setup;
    const BotGameData& _data;
    const BotConfig& _config;
    BotSkillStats& _skillStats;
    const Clock::time_point _createdAt;

    Core::Connector::SPtr _connector;

    // I/O 스레드가 쓰고 틱 스레드가 꺼낸다.
    mutable std::mutex _inboxMutex;
    Core::Session::SPtr _session;
    std::vector<Frame> _frames;
    bool _hasOpened{false};
    bool _isClosed{false};
    // Finish 가 세운다. 그 뒤에 열린 접속은 열자마자 닫는다(Connector 가 Stop 앞에서 이미 성공을 봤을 수 있다).
    bool _isFinished{false};

    // ── 아래는 틱 스레드만 ──
    Core::Session::SPtr _link;
    EPhase _phase{EPhase::Connecting};
    Clock::time_point _retryLoginAt{};
    Common::EErrorCode _loginRefusal{Common::EErrorCode::Success};
    Clock::time_point _nextPingAt{};
    Clock::time_point _lastMoveSentAt{};
    // 마지막으로 실제로 걸은(좌표가 바뀐) 때. 시전 기술은 이만큼 서 있은 뒤에만 쓴다.
    Clock::time_point _lastStepAt{};
    Clock::time_point _lastTickAt{};

    Common::UnitId _myId{};
    Common::ZoneId _zoneId{};
    bool _isPositionKnown{false};
    Common::Position _self{};
    int32_t _hp{0};
    int32_t _maxHp{0};
    // _hp 가 지금 존(_zoneId)의 값인가. 로그인 결과·지금 존의 내 Z2CHpNotify 에서 세우고, 존을 옮기면 내린다.
    bool _isHpKnown{false};
    float _speed{0.0f};
    // 사냥 대상에게 다가가는 거리(기본 공격 첫 단계가 닿는 곳, BotBrain::Context::attackRange)
    float _approachRange{1.0f};
    // 직업 기술 중 가장 먼 닿는 곳(BotBrain::Context::skillRange)
    float _skillRange{0.0f};
    // 직업 기술(자기 효과 기술 뺌). 로그인 결과에서 채우고 BotBrain::PickSkill 이 고른다.
    std::vector<BotBrain::SkillSlot> _skillSlots;
    // 마지막 퀵슬롯 기술 뒤에 친 기본 공격 수. 연타 다음 단계와 퀵슬롯 기술 차례를 정한다(BotBrain::PickSkill).
    size_t _basicsSinceQuick{0};
    // 이 전엔 기술을 보내지 않는다: 서버는 범위 기술의 시전 + 마지막 타격까지 다른 기술을 Casting 으로 거절한다.
    Clock::time_point _busyUntil{};
    // _busyUntil 을 세운 기술. 그 기술이 거절되면 서버는 시전을 시작하지 않았으므로 푼다.
    Common::SkillId _busySkill{};
    // 이 전엔 걷지 않는다: 시전 중 움직이면 서버가 취소하고, 돌진은 Move 통지(서버가 옮긴 자리)를 받을 때까지 서버가 이동을 버린다.
    Clock::time_point _rootedUntil{};
    // Move 통지를 기다리는 돌진. 다른 기술을 보낸 뒤 늦게 온 이 기술의 거절도 기다림을 풀게 따로 든다.
    std::optional<Common::SkillId> _lungeSkill;
    // 서버가 Z2CMpNotify 로 알려 준 값. 받기 전엔 0 이라 MP 0 기술(기본 공격)만 쓴다.
    int32_t _mp{0};
    // 이번 존에서 받은 가장 큰 MP 순번(Z2CMpNotify::seq). 기술과 회복의 통지가 따로 나가 늦게 닿은 옛 값을 버린다. 입장 통지에서 비운다.
    // _zoneId(마지막 입장 존)와 다른 존의 통지는 순번을 보지 않고 버린다.
    std::optional<uint32_t> _mpSeq;

    struct Unit
    {
        Common::EUnitKind kind{};
        uint8_t variant{};
        Common::Position at{};
        int32_t hp{};
    };
    std::unordered_map<int64_t, Unit> _units;
    std::vector<BotBrain::SeenUnit> _seenUnits;
    BotBrain::Memory _memory;
    // 줍기 결과(Z2CTaskResult)에는 룻 id 가 없다: 마지막으로 줍기를 보낸 룻의 결과로 본다(봇은 한 번에 룻 하나만 줍는다).
    std::optional<Common::UnitId> _lastPickup;

    Common::EBotState _sentState{Common::EBotState::None};
};
