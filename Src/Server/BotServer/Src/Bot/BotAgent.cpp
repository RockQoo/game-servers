#include "pch.h"
#include "Bot/BotAgent.h"

#include "Server/Common/Gen/ClientZone.h"
#include "Server/Common/Gen/Error.h"
#include "Server/Common/Gen/Ping.h"
#include "Server/Common/Src/Packet/Wire.h"

namespace
{
    // 클라이언트와 같은 박자: 이동은 서버 틱(50ms)마다 한 걸음, 서 있어도 1초마다 좌표를 다시 알린다(무패킷 시간 초과·새 둘레).
    constexpr std::chrono::milliseconds kStandStillResend{1000};
    // 306(같은 계정의 앞선 접속이 나가는 중) 뒤 다시 보내기까지(클라이언트 LoginRetry 와 같다).
    constexpr std::chrono::milliseconds kLoginRetryDelay{500};
    // 무작위 경로를 뽑을 때 존 가장자리에서 띄우는 거리(경계에 서면 고스트·핸드오프가 잦다).
    constexpr float kRandomPathMargin = 15.0f;
    // 서버 쿨다운보다 조금 늦게: 같은 때 보내면 지연 차이로 Cooldown 거절이 난다.
    constexpr std::chrono::milliseconds kCooldownMargin{100};

    [[nodiscard]] std::string_view KindName(const BotAgent::EKind kind) noexcept
    {
        return kind == BotAgent::EKind::Offline ? "Offline" : "Dev";
    }
}

BotAgent::BotAgent(Setup setup, const BotGameData& data, const BotConfig& config, const Clock::time_point createdAt)
    : _setup(std::move(setup))
    , _data(data)
    , _config(config)
    , _createdAt(createdAt)
{
}

void BotAgent::OnSessionOpened(const Core::Session::SPtr& session)
{
    bool finished = false;
    {
        const std::lock_guard lock(_inboxMutex);
        _session = session;
        _opened = true;
        finished = _finished;
    }
    // 재현: BotAgentTest.AConnectionThatOpensAfterFinishIsClosedAtOnce
    if (finished)
    {
        session->Close();
    }
}

void BotAgent::OnPacket(const Core::Session::SPtr& /*session*/, const Core::PacketHeader& header, const std::span<const byte> payload)
{
    Frame frame{static_cast<PacketId>(header.id), std::vector<byte>(payload.begin(), payload.end())};
    const std::lock_guard lock(_inboxMutex);
    _frames.push_back(std::move(frame));
}

void BotAgent::OnClosed(const Core::Session::SPtr& /*session*/, const std::error_code& /*reason*/)
{
    const std::lock_guard lock(_inboxMutex);
    _closed = true;
}

BotAgent::Inbox BotAgent::TakeInbox()
{
    const std::lock_guard lock(_inboxMutex);
    return Inbox{_session, std::exchange(_frames, {}), _closed};
}

bool BotAgent::IsSafeToDelete() const
{
    // 열렸는지보다 먼저 본다: 놓았다면 열림 콜백도 이미 끝나 _opened 가 그 결과다.
    const bool released = !_connector || _connector->IsHandlerReleased();
    const std::lock_guard lock(_inboxMutex);
    return _opened ? _closed : released;
}

bool BotAgent::WasOpened() const
{
    const std::lock_guard lock(_inboxMutex);
    return _opened;
}

template <typename TPacket>
void BotAgent::Send(const TPacket& packet)
{
    if (_link)
    {
        Common::SendPacket(_link, packet);
    }
}

void BotAgent::Finish(const std::string_view reason)
{
    if (_phase == EPhase::Finished)
    {
        return;
    }
    _phase = EPhase::Finished;
    if (_connector)
    {
        _connector->Stop();
    }
    Core::Session::SPtr session;
    {
        // 표시와 접속 꺼내기를 한 잠금에서: 늦게 온 OnSessionOpened 는 표시를 보고 스스로 닫는다.
        const std::lock_guard lock(_inboxMutex);
        _finished = true;
        session = _session;
    }
    if (session)
    {
        session->Close();
    }
    LOG.Info(ELogCategory::General, "봇 끝").KV("Kind", KindName(_setup.kind)).KV("Name", _setup.playerName).KV("Reason", reason);
}

void BotAgent::Tick(const Clock::time_point now)
{
    if (_phase == EPhase::Finished)
    {
        return;
    }

    auto inbox = TakeInbox();
    if (inbox.closed)
    {
        _phase = EPhase::Finished;
        LOG.Info(ELogCategory::General, "봇 접속 끊김").KV("Kind", KindName(_setup.kind)).KV("Name", _setup.playerName);
        return;
    }

    if (!_link && inbox.session)
    {
        _link = inbox.session;
        _phase = EPhase::LoggingIn;
        _nextPingAt = now + std::chrono::milliseconds{Common::kLobbyPingIntervalMs};
        SendLogin();
    }

    for (const auto& frame : inbox.frames)
    {
        OnFrame(frame, now);
        if (_phase == EPhase::Finished)
        {
            return;
        }
    }

    if (_phase != EPhase::InGame && now - _createdAt > _config.loginTimeout)
    {
        Finish(_link ? "로그인 시간 초과" : "접속 시간 초과");
        return;
    }
    if (!_link)
    {
        return;
    }

    if (_retryLoginAt != Clock::time_point{} && now >= _retryLoginAt)
    {
        _retryLoginAt = {};
        SendLogin();
    }

    if (now >= _nextPingAt)
    {
        Send(Common::C2WPing{});
        _nextPingAt = now + std::chrono::milliseconds{_phase == EPhase::InGame ? Common::kZonePingIntervalMs : Common::kLobbyPingIntervalMs};
    }

    if (_phase == EPhase::InGame && _positionKnown)
    {
        Act(now);
    }
    _lastTickAt = now;
}

void BotAgent::SendLogin()
{
    if (_setup.kind == EKind::Offline)
    {
        Send(Common::C2WOfflineLogin{.playerId = _setup.playerId.Value(), .token = _setup.token});
        return;
    }
    // 증명이 로그인보다 먼저다: World 는 로그인이 끝날 때 그 접속이 보인 값을 본다.
    Send(Common::C2WDevBotProof{.token = _setup.token});
    // 처음엔 직업 없이 보낸다: 이미 있는 계정이면 그 직업으로 들어가고, 없으면 307 이 와서 직업을 실어 다시 보낸다(사람 클라이언트와 같은 길).
    Send(Common::C2WLogin{.playerName = _setup.playerName, .password = _setup.password, .characterClass = Common::ECharacterClass::None});
}

void BotAgent::OnFrame(const Frame& frame, const Clock::time_point now)
{
    switch (frame.packetId)
    {
    case PacketId::W2CLogin:
        if (Common::W2CLogin result{}; Common::FromBytes(result, frame.payload))
        {
            OnLoginResult(result, now);
        }
        break;

    case PacketId::Z2CEnterZoneNotify:
        if (Common::Z2CEnterZoneNotify notify{}; Common::FromBytes(notify, frame.payload))
        {
            _myId = Common::UnitId{notify.playerId.Value()};
            OnEnterZone(notify.zoneId);
        }
        break;

    case PacketId::Z2CUnitAppear:
        if (Common::Z2CUnitAppear appear{}; Common::FromBytes(appear, frame.payload))
        {
            for (const auto& info : appear.units)
            {
                if (info.unitId != _myId)
                {
                    _units[info.unitId.Value()] = Unit{info.kind, info.variant, info.position, info.hp};
                }
            }
        }
        break;

    case PacketId::Z2CUnitDisappear:
        if (Common::Z2CUnitDisappear gone{}; Common::FromBytes(gone, frame.payload))
        {
            for (const auto unitId : gone.unitIds)
            {
                _units.erase(unitId.Value());
                _memory.pickupSentAt.erase(unitId.Value());
                _memory.refusedLoots.erase(unitId.Value());
            }
        }
        break;

    case PacketId::Z2CMoveNotify:
        if (Common::Z2CMoveNotify moves{}; Common::FromBytes(moves, frame.payload))
        {
            for (const auto& move : moves.moves)
            {
                if (const auto found = _units.find(move.unitId.Value()); found != _units.end())
                {
                    found->second.at = move.position;
                }
            }
        }
        break;

    case PacketId::Z2CMoveCorrect:
        // 서버가 받아들인 마지막 좌표에서 다시 걷는다(클라이언트와 같다).
        if (Common::Z2CMoveCorrect correct{}; Common::FromBytes(correct, frame.payload))
        {
            _self = correct.position;
            Send(Common::C2ZMove{.move = _self});
            _lastMoveSentAt = now;
        }
        break;

    case PacketId::Z2CAttackNotify:
        if (Common::Z2CAttackNotify attack{}; Common::FromBytes(attack, frame.payload))
        {
            // 내 HP 는 Z2CHpNotify 와 같은 이유로 옛 존 통지를 버린다(남의 HP 는 그대로).
            if (attack.target == _myId)
            {
                if (attack.zoneId == _zoneId)
                {
                    _hp = attack.targetHp;
                }
            }
            else if (const auto found = _units.find(attack.target.Value()); found != _units.end())
            {
                found->second.hp = attack.targetHp;
            }
        }
        break;

    case PacketId::Z2CAttackRejected:
        if (Common::Z2CAttackRejected rejected{}; Common::FromBytes(rejected, frame.payload))
        {
            OnAttackRejected(rejected);
        }
        break;

    case PacketId::Z2CRespawnNotify:
        if (Common::Z2CRespawnNotify respawn{}; Common::FromBytes(respawn, frame.payload))
        {
            if (respawn.unitId == _myId)
            {
                // 쓰러진 자리가 아니라 부활 지점에서 다시 걷는다.
                _self = respawn.position;
                _hp = respawn.hp;
                _maxHp = std::max(_maxHp, respawn.hp);
            }
            else if (const auto found = _units.find(respawn.unitId.Value()); found != _units.end())
            {
                found->second.at = respawn.position;
                found->second.hp = respawn.hp;
            }
        }
        break;

    case PacketId::Z2CTaskResult:
        if (Common::Z2CTaskResult result{}; Common::FromBytes(result, frame.payload)
            && result.requestPacketId == std::to_underlying(PacketId::C2ZPickup)
            && result.errorCode != static_cast<int32_t>(Common::EErrorCode::Success) && _lastPickup)
        {
            _memory.refusedLoots.insert(_lastPickup->Value());
        }
        break;

    case PacketId::Z2CHpNotify:
        if (Common::Z2CHpNotify notify{}; Common::FromBytes(notify, frame.payload))
        {
            // 옛 존의 내 HP(둘레 묶음)는 새 존 입장 HP 보다 늦게 닿을 수 있어 존 번호로 버린다.
            if (notify.unitId == _myId)
            {
                if (notify.zoneId != _zoneId)
                {
                    break;
                }
                _hp = notify.hp;
                _maxHp = notify.maxHp;
                _hpKnown = true;
            }
            else if (const auto found = _units.find(notify.unitId.Value()); found != _units.end())
            {
                found->second.hp = notify.hp;
            }
        }
        break;

    case PacketId::Z2CMpNotify:
        // 옛 존 통지는 새 존 입장보다 늦게 닿을 수 있어 존 번호로 먼저 버린다. 순번은 넘침을 견디게 차이로 비교한다.
        if (Common::Z2CMpNotify notify{}; Common::FromBytes(notify, frame.payload) && notify.zoneId == _zoneId
            && (!_mpSeq || static_cast<int32_t>(notify.seq - *_mpSeq) >= 0))
        {
            _mpSeq = notify.seq;
            _mp = notify.mp;
        }
        break;

    case PacketId::Z2CLevelUpNotify:
        if (Common::Z2CLevelUpNotify levelUp{}; Common::FromBytes(levelUp, frame.payload) && levelUp.unitId == _myId)
        {
            _hp = levelUp.hp;
            _maxHp = levelUp.maxHp;
        }
        break;

    default:
        break;
    }
}

void BotAgent::OnLoginResult(const Common::W2CLogin& result, const Clock::time_point now)
{
    switch (result.errorCode)
    {
    case Common::EErrorCode::Success:
        break;
    case Common::EErrorCode::LoginPreviousSessionClosing:
        // 같은 계정의 앞선 접속(사람이 막 끊은 접속, 또는 앞선 봇)이 나가는 중이다. 토큰은 서버에 남아 있어 같은 것으로 다시 보낸다.
        _retryLoginAt = now + kLoginRetryDelay;
        return;
    case Common::EErrorCode::LoginClassRequired:
        if (_setup.kind == EKind::Dev)
        {
            Send(Common::C2WLogin{.playerName = _setup.playerName, .password = _setup.password, .characterClass = _setup.characterClass});
            return;
        }
        [[fallthrough]];
    default:
        LOG.Warning(ELogCategory::General, "봇 로그인 거절")
            .KV("Kind", KindName(_setup.kind)).KV("Name", _setup.playerName).KV("ErrorCode", static_cast<int32_t>(result.errorCode));
        _loginRefusal = result.errorCode;
        Finish("로그인 거절");
        return;
    }

    const auto* info = _data.FindClass(result.characterClass);
    _speed = info != nullptr ? info->moveSpeed * _config.brain.speedRatio : 10.0f;
    _maxHp = info != nullptr ? _data.MaxHpAt(info->maxHp, result.level.level) : 1;
    _hp = _maxHp;
    _hpKnown = true;
    // 직업 밖 기술은 Zone 이 공격마다 거절한다(World 도 시작 때 거르지만 데이터가 갈린 채 떠 있을 수 있다).
    // 재현: BotManagerTest.OfflineBotWithASkillOutsideItsClassUsesTheBasicSkill
    if (info != nullptr)
    {
        _basicSkill = info->basicSkill;
        if (_setup.kind == EKind::Dev || !info->HasSkill(_setup.attackSkill))
        {
            UseSkill(info->basicSkill);
        }
        else
        {
            UseSkill(_setup.attackSkill);
        }
    }
    else
    {
        UseSkill(_setup.attackSkill);
    }
    _phase = EPhase::InGame;
    _nextPingAt = now + std::chrono::milliseconds{Common::kZonePingIntervalMs};
    LOG.Info(ELogCategory::General, "봇 로그인").KV("Kind", KindName(_setup.kind)).KV("Name", _setup.playerName)
        .KV("PlayerId", result.playerId).KV("Class", static_cast<int32_t>(result.characterClass));
}

void BotAgent::UseSkill(const Common::SkillId skillId)
{
    _setup.attackSkill = skillId;
    if (const auto* skill = _data.FindSkill(skillId))
    {
        _attackRange = skill->range;
        _attackCooldown = skill->cooldown + kCooldownMargin;
    }
}

// 거절을 무시하면 봇은 같은 대상에게 같은 기술을 쿨다운마다 보내며 그 자리에 서 있다(Zone 의 몬스터 표와 봇이 본 표가 갈렸을 때).
// 재현: BotManagerTest.MonsterWhoseAttackIsRefusedAsGoneIsNotTargetedAgain
void BotAgent::OnAttackRejected(const Common::Z2CAttackRejected& rejected)
{
    switch (rejected.reason)
    {
    case Common::EAttackReject::UnknownSkill:
        if (_basicSkill.IsValid() && _setup.attackSkill != _basicSkill)
        {
            UseSkill(_basicSkill);
        }
        break;
    case Common::EAttackReject::NoTarget:
        // 서버에 없는 대상이다. 사라짐 통지를 놓쳤으므로 봇이 본 표에서도 지운다.
        _units.erase(rejected.target.Value());
        break;
    case Common::EAttackReject::TargetDead:
        // 되살아나면 부활 통지가 HP 를 다시 채운다.
        if (const auto found = _units.find(rejected.target.Value()); found != _units.end())
        {
            found->second.hp = 0;
        }
        break;
    case Common::EAttackReject::NotEnoughMp:
        // 봇이 본 MP 가 서버보다 많았다. 다음 MP 통지(자연 회복)가 올 때까지 기본 기술로 때린다.
        _mp = 0;
        break;
    case Common::EAttackReject::AttackerDead:
        // 서버 쪽에서는 이미 쓰러졌다. 부활 통지가 HP 를 돌려줄 때까지 죽음 상태로 기다린다.
        _hp = 0;
        break;
    default:
        // 사거리·쿨다운·시전 중은 걷기와 다음 쿨다운이 풀어 준다.
        break;
    }
}

void BotAgent::OnEnterZone(const Common::ZoneId zoneId)
{
    _mpSeq.reset();   // 새 존은 MP 순번을 0 부터 센다
    const auto* zone = _data.FindZone(zoneId);
    if (!_positionKnown && zone != nullptr)
    {
        // 서버는 로그인한 캐릭터를 입장 존 한가운데에 세운다(World ZoneRegistry::FindEntryPoint, 클라이언트와 같은 전제).
        _self = zone->Center();
        _positionKnown = true;
    }
    // 첫 입장 존의 HP 는 로그인 결과로 셈한 값(가득)과 같다. 존을 옮긴 뒤로는 새 존의 내 HP 를 받을 때까지 모른다.
    if (_zoneId.IsValid())
    {
        _hpKnown = false;
    }
    _zoneId = zoneId;
    // 새 존이 둘레를 출현으로 다시 보낸다.
    _units.clear();
    _memory.pickupSentAt.clear();
    _memory.refusedLoots.clear();
    _lastPickup.reset();
    if (_setup.waypoints.empty() && _setup.randomPoints > 0)
    {
        PickRandomWaypoints();
    }
    // 새 존은 내 좌표와 봇 상태를 모른다(상태는 없음으로 시작한다): 바로 다시 알린다.
    Send(Common::C2ZMove{.move = _self});
    if (_sentState != Common::EBotState::None)
    {
        Send(Common::C2ZBotState{.state = _sentState});
    }
}

// 들어간 존(입장 존 = 마을)에는 몬스터가 없어 그 안만 돌면 사냥하지 않는다: 월드 전체에서 고른다(존 이동·경계 전투도 지난다).
void BotAgent::PickRandomWaypoints()
{
    const auto world = _data.WorldBox();
    if (world.maxX - world.minX <= kRandomPathMargin * 2 || world.maxY - world.minY <= kRandomPathMargin * 2)
    {
        return;
    }
    std::mt19937 random{static_cast<uint32_t>(std::hash<std::string>{}(_setup.playerName))};
    std::uniform_real_distribution<float> xs(world.minX + kRandomPathMargin, world.maxX - kRandomPathMargin);
    std::uniform_real_distribution<float> ys(world.minY + kRandomPathMargin, world.maxY - kRandomPathMargin);
    for (size_t i = 0; i < _setup.randomPoints; ++i)
    {
        _setup.waypoints.push_back(Common::Position{xs(random), ys(random)});
    }
}

void BotAgent::Act(const Clock::time_point now)
{
    _seen.clear();
    for (const auto& [unitId, unit] : _units)
    {
        const auto huntable = unit.kind == Common::EUnitKind::Monster && unit.hp > 0 && !_data.IsDummyMonster(unit.variant);
        if (huntable || unit.kind == Common::EUnitKind::Loot)
        {
            _seen.push_back(BotBrain::SeenUnit{Common::UnitId{unitId}, unit.kind, unit.at});
        }
    }

    // 고른 기술의 MP 가 모자라면 기본 기술로 때린다(사거리·쿨다운도 그 기술 값). 서지 않고 사냥을 이어 가게.
    // 재현: BotManagerTest.SkillWithoutEnoughMpFallsBackToTheBasicSkill
    auto attackSkill = _setup.attackSkill;
    auto attackRange = _attackRange;
    auto attackCooldown = _attackCooldown;
    const auto* chosen = _data.FindSkill(_setup.attackSkill);
    if (chosen != nullptr && chosen->mpCost > _mp && _basicSkill.IsValid())
    {
        if (const auto* basic = _data.FindSkill(_basicSkill))
        {
            attackSkill = _basicSkill;
            attackRange = basic->range;
            attackCooldown = basic->cooldown + kCooldownMargin;
        }
    }

    BotBrain::Context context{
        .now = now,
        .self = _self,
        .hp = _hp,
        .maxHp = _maxHp,
        .hpKnown = _hpKnown,
        .units = _seen,
        .waypoints = _setup.waypoints,
        .attackRange = attackRange,
        .attackCooldown = attackCooldown,
        .config = &_config.brain,
        .memory = &_memory,
    };
    BotBrain::Think(context);

    // 머리 위 표시는 바뀔 때만 보낸다(Zone 이 같은 값을 다시 알리지 않지만 보내는 쪽도 아낀다).
    if (context.state != _sentState)
    {
        _sentState = context.state;
        Send(Common::C2ZBotState{.state = _sentState});
    }

    if (context.goal && context.state != Common::EBotState::Dead && context.state != Common::EBotState::Resting)
    {
        StepToward(*context.goal, context.stopAt, now);
    }
    else if (context.state != Common::EBotState::Dead && now - _lastMoveSentAt >= kStandStillResend)
    {
        Send(Common::C2ZMove{.move = _self});
        _lastMoveSentAt = now;
    }

    if (context.attack)
    {
        Send(Common::C2ZAttack{.target = *context.attack, .skill = attackSkill});
        if (attackSkill == _setup.attackSkill && chosen != nullptr)
        {
            _mp -= chosen->mpCost;   // 서버 통지가 오기 전 다음 판단이 같은 MP 를 두 번 쓰지 않게
        }
    }
    if (context.pickup)
    {
        _lastPickup = context.pickup;
        Send(Common::C2ZPickup{.loot = *context.pickup});
    }
}

void BotAgent::StepToward(const Common::Position& goal, const float stopAt, const Clock::time_point now)
{
    const auto distance = BotBrain::Distance(_self, goal);
    if (distance <= stopAt + 0.01f)
    {
        if (now - _lastMoveSentAt >= kStandStillResend)
        {
            Send(Common::C2ZMove{.move = _self});
            _lastMoveSentAt = now;
        }
        return;
    }
    // 틱이 늦게 와도 한 걸음은 서버 틱 두 번 몫까지만(밀린 시간을 한 번에 걸으면 속도 검사에 걸린다).
    const auto elapsed = _lastTickAt == Clock::time_point{} ? 0.05f
        : std::min(std::chrono::duration<float>(now - _lastTickAt).count(), 0.1f);
    const auto step = std::min(_speed * elapsed, distance - stopAt);
    _self.x += (goal.x - _self.x) / distance * step;
    _self.y += (goal.y - _self.y) / distance * step;
    Send(Common::C2ZMove{.move = _self});
    _lastMoveSentAt = now;
}
