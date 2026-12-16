#include "pch.h"
#include "Bot/BotAgent.h"

#include "Server/Common/Gen/ClientWorld.h"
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
    // 서버 쿨다운보다 조금 늦게: 같은 때 보내면 지연 차이로 Cooldown 거절이 난다. 시전 끝도 서버 틱(50ms) 단위라 같은 여유를 준다.
    constexpr std::chrono::milliseconds kCooldownMargin{100};
    // 막 걸은 뒤 이만큼은 시전 기술을 쓰지 않는다: 마지막 이동이 다음 서버 틱에 들어가 시전이 취소된다(서버 틱 50ms x 3, StressBot 과 같다).
    constexpr std::chrono::milliseconds kStandStillBeforeCast{150};
    // 돌진을 보낸 뒤 Move 통지를 이만큼까지 기다리며 서 있는다(그 사이 걸음은 서버가 버린다). 통지·거절이 오면 바로 푼다.
    // 상한 = Zone 보정 기다림(MoveComponent::kCorrectionWait): 그 뒤로는 서버도 이동을 받는다. 짧으면 지연이 클 때 걸음을 버린다.
    constexpr std::chrono::milliseconds kLungeMoveWait{1000};
    // 직업 표에 없는 직업으로 들어왔을 때 쓰는 이동 속도
    constexpr float kUnknownClassSpeed = 10.0f;
    // 이만큼 가까우면 닿았다고 본다(실수 오차)
    constexpr float kArriveSlack = 0.01f;

    // 대상 쪽 보는 방향(길이 1). 겹쳐 있으면 +x(서버는 길이 1 이 아니면 BadAim 으로 거절한다).
    [[nodiscard]] Common::Direction AimToward(const Common::Position self, const Common::Position target) noexcept
    {
        const auto dx = target.x - self.x;
        const auto dy = target.y - self.y;
        const auto length = std::hypot(dx, dy);
        return length > kArriveSlack ? Common::Direction{.x = dx / length, .y = dy / length}
                                     : Common::Direction{.x = 1.0f, .y = 0.0f};
    }

    // 범위 기술은 서버가 마지막 타격까지 시전 중으로 본다(그 사이 다음 기술은 Casting 거절).
    [[nodiscard]] std::chrono::milliseconds AreaLastHitDelay(const Common::SkillSpec& spec) noexcept
    {
        return spec.IsArea() ? std::chrono::milliseconds{spec.HitTimeMs(spec.HitCount() - 1)}
                             : std::chrono::milliseconds{};
    }

    [[nodiscard]] std::string_view KindName(const BotAgent::EKind kind) noexcept
    {
        return kind == BotAgent::EKind::Offline ? "Offline" : "Dev";
    }
}

BotAgent::BotAgent(Setup setup, const BotGameData& data, const BotConfig& config, BotSkillStats& skillStats,
                   const Clock::time_point createdAt)
    : _setup(std::move(setup))
    , _data(data)
    , _config(config)
    , _skillStats(skillStats)
    , _createdAt(createdAt)
{
}

void BotAgent::OnSessionOpened(const Core::Session::SPtr& session)
{
    bool isFinished = false;
    {
        const std::lock_guard lock(_inboxMutex);
        _session = session;
        _hasOpened = true;
        isFinished = _isFinished;
    }
    if (isFinished)
    {
        session->Close();
    }
}

void BotAgent::OnPacket(const Core::Session::SPtr& /*session*/, const Core::PacketHeader& header,
                        const std::span<const byte> payload)
{
    Frame frame{static_cast<PacketId>(header.id), std::vector<byte>(payload.begin(), payload.end())};
    const std::lock_guard lock(_inboxMutex);
    _frames.push_back(std::move(frame));
}

void BotAgent::OnClosed(const Core::Session::SPtr& /*session*/, const std::error_code& /*reason*/)
{
    const std::lock_guard lock(_inboxMutex);
    _isClosed = true;
}

BotAgent::Inbox BotAgent::TakeInbox()
{
    const std::lock_guard lock(_inboxMutex);
    return Inbox{_session, std::exchange(_frames, {}), _isClosed};
}

bool BotAgent::IsSafeToDelete() const
{
    // 열렸는지보다 먼저 본다: 놓았다면 열림 콜백도 이미 끝나 _hasOpened 가 그 결과다.
    const bool isReleased = !_connector || _connector->IsHandlerReleased();
    const std::lock_guard lock(_inboxMutex);
    return _hasOpened ? _isClosed : isReleased;
}

bool BotAgent::HasOpened() const
{
    const std::lock_guard lock(_inboxMutex);
    return _hasOpened;
}

template <typename TPacket>
void BotAgent::Send(const TPacket& packet)
{
    if (_link)
    {
        Common::TrySendPacket(_link, packet);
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
        _isFinished = true;
        session = _session;
    }
    if (session)
    {
        session->Close();
    }
    LOG.Info(ELogCategory::General, "봇 끝").KV("Kind", KindName(_setup.kind)).KV("Name", _setup.playerName)
        .KV("Reason", reason);
}

void BotAgent::Tick(const Clock::time_point now)
{
    if (_phase == EPhase::Finished)
    {
        return;
    }

    auto inbox = TakeInbox();
    if (inbox.isClosed)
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
        _nextPingAt = now
            + std::chrono::milliseconds{_phase == EPhase::InGame ? Common::kZonePingIntervalMs
                                                                 : Common::kLobbyPingIntervalMs};
    }

    if (_phase == EPhase::InGame && _isPositionKnown)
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
    Send(Common::C2WLogin{
        .playerName = _setup.playerName, .password = _setup.password, .characterClass = Common::ECharacterClass::None});
}

void BotAgent::OnFrame(const Frame& frame, const Clock::time_point now)
{
    // 해석 실패·모르는 패킷은 조용히 넘긴다(봇은 받는 것만 본다).
    auto visitor = Core::Overloaded{
        [&](const Common::W2CLogin& result) { OnLoginResult(result, now); },
        [&](const Common::Z2CEnterZoneNotify& notify)
        {
            _myId = Common::UnitId{notify.playerId.Value()};
            OnEnterZone(notify.zoneId);
        },
        [&](const Common::Z2CUnitAppear& appear) { OnUnitAppear(appear); },
        [&](const Common::Z2CUnitDisappear& gone) { OnUnitDisappear(gone); },
        [&](const Common::Z2CMoveNotify& moves) { OnMoveNotify(moves); },
        // 서버가 받아들인 마지막 좌표에서 다시 걷는다(클라이언트와 같다).
        [&](const Common::Z2CMoveCorrect& correct)
        {
            _self = correct.position;
            Send(Common::C2ZMove{.move = _self});
            _lastMoveSentAt = now;
        },
        [&](const Common::Z2CAttackNotify& attack) { OnAttackNotify(attack); },
        [&](const Common::Z2CAttackRejected& rejected) { OnAttackRejected(rejected); },
        [&](const Common::Z2CRespawnNotify& respawn) { OnRespawnNotify(respawn); },
        [&](const Common::Z2CTaskResult& result) { OnTaskResult(result); },
        [&](const Common::Z2CHpNotify& notify) { OnHpNotify(notify); },
        // 옛 존 통지는 새 존 입장보다 늦게 닿을 수 있어 존 번호로 먼저 버린다. 순번은 넘침을 견디게 차이로 비교한다.
        [&](const Common::Z2CMpNotify& notify)
        {
            if (notify.zoneId == _zoneId && (!_mpSeq || static_cast<int32_t>(notify.seq - *_mpSeq) >= 0))
            {
                _mpSeq = notify.seq;
                _mp = notify.mp;
            }
        },
        [&](const Common::Z2CLevelUpNotify& levelUp) { OnLevelUpNotify(levelUp); },
        [&](const Common::Z2CSkillNotify& notify)
        {
            if (notify.caster == _myId)
            {
                OnMySkillNotify(notify, now);
            }
        },
    };
    if (Common::VisitClientWorldPacket(frame.packetId, frame.payloadBytes, visitor) == Core::EPacketVisit::NotHandled)
    {
        std::ignore = Common::VisitClientZonePacket(frame.packetId, frame.payloadBytes, visitor);
    }
}

void BotAgent::OnUnitAppear(const Common::Z2CUnitAppear& appear)
{
    for (const auto& info : appear.units)
    {
        if (info.unitId != _myId)
        {
            _units[info.unitId.Value()] = Unit{info.kind, info.variant, info.position, info.hp};
        }
    }
}

void BotAgent::OnUnitDisappear(const Common::Z2CUnitDisappear& gone)
{
    for (const auto unitId : gone.unitIds)
    {
        _units.erase(unitId.Value());
        _memory.pickupSentTimes.erase(unitId.Value());
        _memory.refusedLoots.erase(unitId.Value());
    }
}

void BotAgent::OnMoveNotify(const Common::Z2CMoveNotify& moves)
{
    for (const auto& move : moves.moves)
    {
        if (const auto found = _units.find(move.unitId.Value()); found != _units.end())
        {
            found->second.at = move.position;
        }
    }
}

void BotAgent::OnAttackNotify(const Common::Z2CAttackNotify& attack)
{
    if (attack.attacker == _myId)
    {
        ++_skillStats.hitCounts[attack.skill.Value()];
    }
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

void BotAgent::OnRespawnNotify(const Common::Z2CRespawnNotify& respawn)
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

void BotAgent::OnTaskResult(const Common::Z2CTaskResult& result)
{
    if (result.requestPacketId == std::to_underlying(PacketId::C2ZPickup)
        && result.errorCode != static_cast<int32_t>(Common::EErrorCode::Success) && _lastPickup)
    {
        _memory.refusedLoots.insert(_lastPickup->Value());
    }
}

void BotAgent::OnHpNotify(const Common::Z2CHpNotify& notify)
{
    // 옛 존의 내 HP(둘레 묶음)는 새 존 입장 HP 보다 늦게 닿을 수 있어 존 번호로 버린다.
    if (notify.unitId == _myId)
    {
        if (notify.zoneId != _zoneId)
        {
            return;
        }
        _hp = notify.hp;
        _maxHp = notify.maxHp;
        _isHpKnown = true;
    }
    else if (const auto found = _units.find(notify.unitId.Value()); found != _units.end())
    {
        found->second.hp = notify.hp;
    }
}

void BotAgent::OnLevelUpNotify(const Common::Z2CLevelUpNotify& levelUp)
{
    if (levelUp.unitId == _myId)
    {
        _hp = levelUp.hp;
        _maxHp = levelUp.maxHp;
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
            Send(Common::C2WLogin{
                .playerName = _setup.playerName, .password = _setup.password, .characterClass = _setup.characterClass});
            return;
        }
        [[fallthrough]];
    default:
        LOG.Warning(ELogCategory::General, "봇 로그인 거절")
            .KV("Kind", KindName(_setup.kind)).KV("Name", _setup.playerName)
            .KV("ErrorCode", static_cast<int32_t>(result.errorCode));
        _loginRefusal = result.errorCode;
        Finish("로그인 거절");
        return;
    }

    const auto* info = _data.FindClass(result.characterClass);
    _speed = info != nullptr ? info->moveSpeed * _config.brain.speedRatio : kUnknownClassSpeed;
    _maxHp = info != nullptr ? _data.MaxHpAt(info->maxHp, result.level.level) : 1;
    _hp = _maxHp;
    _isHpKnown = true;
    SetUpSkills(info);
    _phase = EPhase::InGame;
    _nextPingAt = now + std::chrono::milliseconds{Common::kZonePingIntervalMs};
    LOG.Info(ELogCategory::General, "봇 로그인").KV("Kind", KindName(_setup.kind)).KV("Name", _setup.playerName)
        .KV("PlayerId", result.playerId).KV("Class", static_cast<int32_t>(result.characterClass));
}

// 오프라인 봇도 시작 때 고른 기술(attackSkill)만이 아니라 직업 기술을 섞어 쓴다. 직업 표가 없을 때만 그 기술 하나로 때린다.
// 자기 효과 기술은 넣지 않는다: 반사 처치(7)는 피해 없는 몰이용 방어(15초 켜짐/30초)라 봇은 HP 가 낮으면 쉬기로 버티고,
// 점멸(25)은 피해 없이 보는 방향으로 순간 이동만 해 경로 걷기와 겹친다(대상 쪽으로 쓰면 대상을 지나친다).
void BotAgent::SetUpSkills(const BotGameData::ClassInfo* info)
{
    _skillSlots.clear();
    const auto add = [this](const Common::SkillId skillId, const bool isBasic)
    {
        if (const auto* spec = _data.FindSkill(skillId); spec != nullptr && !spec->IsSelf())
        {
            _skillSlots.push_back(BotBrain::SkillSlot{.spec = spec, .isBasic = isBasic});
        }
    };
    if (info != nullptr)
    {
        for (const auto& [index, skillId] : std::views::enumerate(info->skills))
        {
            add(skillId, info->IsBasicSkill(static_cast<size_t>(index)));
        }
    }
    else
    {
        add(_setup.attackSkill, true);
    }
    _basicsSinceQuick = 0;
    const auto basic = std::ranges::find_if(_skillSlots, &BotBrain::SkillSlot::isBasic);
    _approachRange = basic != _skillSlots.end() ? basic->spec->Reach() : 1.0f;
    _skillRange = 0.0f;
    for (const auto& slot : _skillSlots)
    {
        _skillRange = std::max(_skillRange, slot.spec->Reach());
    }
}

// 거절을 무시하면 봇은 같은 대상에게 같은 기술을 쿨다운마다 보내며 그 자리에 서 있다(Zone 의 몬스터 표와 봇이 본 표가 갈렸을 때).
void BotAgent::OnAttackRejected(const Common::Z2CAttackRejected& rejected)
{
    ++_skillStats.rejectCounts[rejected.reason];
    // 거절된 요청은 시전을 시작하지 않았다: 그 기술이 세운 기다림을 푼다.
    if (rejected.skill == _busySkill)
    {
        _busyUntil = {};
        if (!_lungeSkill)
        {
            _rootedUntil = {};
        }
    }
    if (rejected.skill == _lungeSkill)
    {
        ClearRootedWait();
    }
    switch (rejected.reason)
    {
    case Common::EAttackReject::UnknownSkill:
        for (auto& slot : _skillSlots)
        {
            if (slot.spec->id == rejected.skill)
            {
                slot.isRefused = true;
            }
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
        // 봇이 본 MP 가 서버보다 많았다. 다음 MP 통지(자연 회복)가 올 때까지 MP 0 기술(기본 공격)로 때린다.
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

void BotAgent::OnMySkillNotify(const Common::Z2CSkillNotify& notify, const Clock::time_point now)
{
    const auto* spec = _data.FindSkill(notify.skill);
    const auto lastHit = spec != nullptr ? AreaLastHitDelay(*spec) : std::chrono::milliseconds{};
    switch (notify.phase)
    {
    case Common::ESkillPhase::Move:
        // 돌진·점멸: 넉백처럼 서버가 옮긴 자리를 되보낼 때까지 서버는 내 이동을 버린다.
        _self = notify.aimAt;
        Send(Common::C2ZMove{.move = _self});
        _lastMoveSentAt = now;
        ReleaseRootFor(notify.skill);
        break;
    case Common::ESkillPhase::CastCancel:
        _busyUntil = {};
        ReleaseRootFor(notify.skill);
        break;
    // 서버가 받은 시각부터 다시 잰다(보낸 시각으로 잰 값보다 늦게 끝나도 넉넉한 쪽이다).
    case Common::ESkillPhase::CastStart:
        _rootedUntil = std::max(_rootedUntil, now + std::chrono::milliseconds{notify.durationMs} + kCooldownMargin);
        _busyUntil = std::max(_busyUntil,
                              now + std::chrono::milliseconds{notify.durationMs} + lastHit + kCooldownMargin);
        break;
    case Common::ESkillPhase::Swing:
        _busyUntil = std::max(_busyUntil, now + lastHit + kCooldownMargin);
        break;
    default:
        break;
    }
}

void BotAgent::ClearRootedWait() noexcept
{
    _lungeSkill.reset();
    _rootedUntil = {};
}

// 기다리는 돌진이 있으면 그 기술의 통지만 푼다: 앞 돌진의 늦은 Move 가 뒤 돌진의 기다림을 풀면 Move 전에 걷는다.
void BotAgent::ReleaseRootFor(const Common::SkillId skill) noexcept
{
    if (!_lungeSkill || skill == *_lungeSkill)
    {
        ClearRootedWait();
    }
}

void BotAgent::OnEnterZone(const Common::ZoneId zoneId)
{
    // 존 이동은 시전을 멈춘다(서버 CastCancel 은 옛 존 통지라 오지 않을 수 있다).
    _busyUntil = {};
    ClearRootedWait();
    // 새 존은 MP 순번을 0 부터 센다
    _mpSeq.reset();
    const auto* zone = _data.FindZone(zoneId);
    if (!_isPositionKnown && zone != nullptr)
    {
        // 서버는 로그인한 캐릭터를 입장 존 한가운데에 세운다(World ZoneRegistry::FindEntryPoint, 클라이언트와 같은 전제).
        _self = zone->Center();
        _isPositionKnown = true;
    }
    // 첫 입장 존의 HP 는 로그인 결과로 셈한 값(가득)과 같다. 존을 옮긴 뒤로는 새 존의 내 HP 를 받을 때까지 모른다.
    if (_zoneId.IsValid())
    {
        _isHpKnown = false;
    }
    _zoneId = zoneId;
    // 새 존이 둘레를 출현으로 다시 보낸다.
    _units.clear();
    _memory.pickupSentTimes.clear();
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
    _seenUnits.clear();
    for (const auto& [unitId, unit] : _units)
    {
        const auto isHuntable = unit.kind == Common::EUnitKind::Monster && unit.hp > 0
            && !_data.IsDummyMonster(unit.variant);
        if (isHuntable || unit.kind == Common::EUnitKind::Loot)
        {
            _seenUnits.push_back(BotBrain::SeenUnit{Common::UnitId{unitId}, unit.kind, unit.at});
        }
    }

    BotBrain::Context context{
        .now = now,
        .self = _self,
        .hp = _hp,
        .maxHp = _maxHp,
        .isHpKnown = _isHpKnown,
        .units = _seenUnits,
        .waypoints = _setup.waypoints,
        .attackRange = _approachRange,
        .skillRange = _skillRange,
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

    const auto canWalk = context.goal && context.state != Common::EBotState::Dead
        && context.state != Common::EBotState::Resting && now >= _rootedUntil;
    if (canWalk && TryStepToward(*context.goal, context.stopAt, now))
    {
        _lastStepAt = now;
    }
    else if (context.state != Common::EBotState::Dead && now - _lastMoveSentAt >= kStandStillResend)
    {
        Send(Common::C2ZMove{.move = _self});
        _lastMoveSentAt = now;
    }

    if (context.attack && now >= _busyUntil)
    {
        TryAttack(*context.attack, now);
    }
    if (context.pickup)
    {
        _lastPickup = context.pickup;
        Send(Common::C2ZPickup{.loot = *context.pickup});
    }
}

void BotAgent::TryAttack(const Common::UnitId target, const Clock::time_point now)
{
    const auto found = std::ranges::find(_seenUnits, target, &BotBrain::SeenUnit::unitId);
    if (found == _seenUnits.end())
    {
        return;
    }
    const auto isStanding = now - _lastStepAt >= kStandStillBeforeCast;
    const auto picked = BotBrain::PickSkill(_skillSlots, BotBrain::Distance(_self, found->at), _mp, isStanding,
                                            _basicsSinceQuick, now);
    if (!picked)
    {
        return;
    }
    auto& slot = _skillSlots[*picked];
    const auto& spec = *slot.spec;
    // 한 대상 기술만 대상을 싣는다. 범위 기술은 대상 0 + 대상 쪽 방향이다(클라이언트와 같다): 대상을 실으면 서버가 사거리를 다시 재
    // 봇이 본 위치가 늦은 만큼 OutOfRange 로 거절한다.
    const auto sentTarget = spec.shape == Common::ESkillShape::Single ? target : Common::UnitId{};
    Send(Common::C2ZAttack{.target = sentTarget, .skill = spec.id, .aimDir = AimToward(_self, found->at)});
    OnSkillSent(slot, now);
}

void BotAgent::OnSkillSent(BotBrain::SkillSlot& slot, const Clock::time_point now)
{
    const auto& spec = *slot.spec;
    ++_skillStats.sentCounts[spec.id.Value()];
    _basicsSinceQuick = slot.isBasic ? _basicsSinceQuick + 1 : 0;

    slot.readyAt = now + std::chrono::milliseconds{spec.cooldownMs} + kCooldownMargin;
    // 서버 통지가 오기 전 다음 판단이 같은 MP 를 두 번 쓰지 않게
    _mp -= spec.mpCost;
    _busyUntil = now + std::chrono::milliseconds{spec.castMs} + AreaLastHitDelay(spec) + kCooldownMargin;
    _busySkill = spec.id;
    // 1초 상한으로 끝난 돌진 기다림: 늦게 온 거절이 새 기다림을 건드리지 않게 잊는다.
    if (_lungeSkill && now >= _rootedUntil)
    {
        _lungeSkill.reset();
    }
    if (spec.castMs > 0)
    {
        _rootedUntil = now + std::chrono::milliseconds{spec.castMs} + kCooldownMargin;
    }
    if (spec.IsLunge())
    {
        _lungeSkill = spec.id;
        _rootedUntil = std::max(_rootedUntil, now + kLungeMoveWait);
    }
}

bool BotAgent::TryStepToward(const Common::Position& goal, const float stopAt, const Clock::time_point now)
{
    const auto distance = BotBrain::Distance(_self, goal);
    if (distance <= stopAt + kArriveSlack)
    {
        if (now - _lastMoveSentAt >= kStandStillResend)
        {
            Send(Common::C2ZMove{.move = _self});
            _lastMoveSentAt = now;
        }
        return false;
    }
    // 틱이 늦게 와도 한 걸음은 서버 틱 두 번 몫까지만(밀린 시간을 한 번에 걸으면 속도 검사에 걸린다).
    const auto elapsed = _lastTickAt == Clock::time_point{} ? 0.05f
        : std::min(std::chrono::duration<float>(now - _lastTickAt).count(), 0.1f);
    const auto step = std::min(_speed * elapsed, distance - stopAt);
    _self.x += (goal.x - _self.x) / distance * step;
    _self.y += (goal.y - _self.y) / distance * step;
    Send(Common::C2ZMove{.move = _self});
    _lastMoveSentAt = now;
    return true;
}
