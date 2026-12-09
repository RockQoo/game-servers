#include "pch.h"
#include "Bot/BotManager.h"

#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Base/SecureRandom.h"

BotManager::BotManager(const BotConfig& config, const BotGameData& data, W2BHandler& worldLink, ConnectFn connect)
    : _config(config)
    , _data(data)
    , _worldLink(worldLink)
    , _connect(std::move(connect))
{
    const auto& dev = _config.devBots;
    for (size_t i = 0; i < dev.count; ++i)
    {
        _devSlots.push_back(DevSlot{.playerName = DevBotName(dev.prefix, i),
                                    .characterClass = DevBotClass(dev.classMode, i),
                                    .token = Common::BotToken{.high = Core::SecureRandom64(), .low = Core::SecureRandom64()}});
    }
}

BotManager::~BotManager() = default;

void BotManager::Shutdown()
{
    _shutdown = true;
    for (const auto& agent : _offline)
    {
        agent->Finish("종료");
    }
    for (const auto& slot : _devSlots)
    {
        if (slot.agent)
        {
            slot.agent->Finish("종료");
        }
    }
}

size_t BotManager::LoggingInDevCount() const
{
    return static_cast<size_t>(std::ranges::count_if(_devSlots, [](const DevSlot& slot)
    {
        return slot.agent && (slot.agent->GetPhase() == BotAgent::EPhase::Connecting || slot.agent->GetPhase() == BotAgent::EPhase::LoggingIn);
    }));
}

BotAgent* BotManager::FindAgent(const std::string_view playerName) const
{
    for (const auto& agent : _offline)
    {
        if (agent->GetName() == playerName)
        {
            return agent.get();
        }
    }
    for (const auto& slot : _devSlots)
    {
        if (slot.agent && slot.agent->GetName() == playerName)
        {
            return slot.agent.get();
        }
    }
    return nullptr;
}

void BotManager::Tick(const Clock::time_point now)
{
    if (_shutdown)
    {
        return;
    }

    const auto taken = _worldLink.Take();
    OnWorldLink(taken);
    for (const auto& start : taken.starts)
    {
        StartOffline(start, now);
    }

    for (const auto& agent : _offline)
    {
        agent->Tick(now);
    }
    // 끝난 오프라인 봇은 다시 붙지 않는다: 사람이 돌아와 밀어냈거나, 토큰이 틀렸거나, 연결이 끊겼다.
    for (auto it = _offline.begin(); it != _offline.end();)
    {
        if ((*it)->GetPhase() == BotAgent::EPhase::Finished)
        {
            Retire(std::move(*it));
            it = _offline.erase(it);
        }
        else
        {
            ++it;
        }
    }

    TickDevBots(now);

    std::erase_if(_retired, [](const std::unique_ptr<BotAgent>& agent) { return agent->IsSafeToDelete(); });
}

void BotManager::OnWorldLink(const W2BHandler::Taken& taken)
{
    _link = taken.link;
    _confirmedGeneration = taken.confirmedGeneration;
    if (!_link || taken.generation == _registeredGeneration)
    {
        return;
    }
    // 새 링크: World 는 앞 링크 몫의 이름을 잊었다(BotRegistry::ClearLink). 개발 봇이 로그인하기 전에 이름부터 알린다.
    // 로그인은 Gateway 를 거치는 다른 길이라 시간을 기다려서는 순서가 보장되지 않는다. 이름 뒤에 끝 표시를 보내고
    // World 의 답(W2BDevBotRegistered)을 받은 뒤에 붙는다(TickDevBots). 재현: BotManagerTest.DevBotsConnectOnlyAfterTheWorldConfirmsTheirNames
    _registeredGeneration = taken.generation;
    if (_devSlots.empty())
    {
        return;
    }
    for (const auto& slot : _devSlots)
    {
        Common::SendPacket(_link, Common::B2WDevBotRegister{.playerName = slot.playerName, .token = slot.token});
    }
    Common::SendPacket(_link, Common::B2WDevBotRegisterDone{.count = static_cast<uint32_t>(_devSlots.size())});
    LOG.Info(ELogCategory::General, "개발 봇 이름 알림").KV("Count", _devSlots.size());
}

void BotManager::StartOffline(const Common::W2BOfflineStart& start, const Clock::time_point now)
{
    // 한 사람에 자리 하나: 앞 봇은 어차피 새 봇의 로그인(같은 계정)에 밀려나므로 먼저 정리해 자리를 돌려받는다.
    // 재현: BotManagerTest.SameUserStartingAgainReplacesItsOldBotInsteadOfTakingASecondSeat
    const auto old = std::ranges::find_if(_offline, [&](const std::unique_ptr<BotAgent>& agent)
    {
        return agent->GetPlayerId() == Common::PlayerId{start.playerId};
    });
    if (old != _offline.end())
    {
        Retire(std::move(*old));
        _offline.erase(old);
    }
    if (_offline.size() >= _config.maxOfflineBots)
    {
        LOG.Warning(ELogCategory::General, "오프라인 봇이 꽉 차 시작을 버린다")
            .KV("PlayerId", start.playerId).KV("Max", _config.maxOfflineBots);
        return;
    }
    _offline.push_back(Open(BotAgent::Setup{
        .kind = BotAgent::EKind::Offline,
        .playerName = start.playerName,
        .token = start.token,
        .playerId = Common::PlayerId{start.playerId},
        .attackSkill = start.attackSkill,
        .waypoints = start.waypoints,
    }, now));
    LOG.Info(ELogCategory::General, "오프라인 봇 시작")
        .KV("PlayerId", start.playerId).KV("Name", start.playerName).KV("Waypoints", start.waypoints.size());
}

std::unique_ptr<BotAgent> BotManager::Open(BotAgent::Setup setup, const Clock::time_point now)
{
    auto agent = std::make_unique<BotAgent>(std::move(setup), _data, _config, now);
    agent->SetConnector(_connect(*agent));
    return agent;
}

void BotManager::TickDevBots(const Clock::time_point now)
{
    // World 가 이름을 다 기억했다고 답하기 전엔 붙지 않는다: 모르는 이름으로 들어가면 World 가 사람으로 본다(머리 위 표시 없음, 봇 상태 거절).
    const auto registered = _link && _registeredGeneration != 0 && _confirmedGeneration == _registeredGeneration;

    for (auto& slot : _devSlots)
    {
        if (!slot.agent)
        {
            continue;
        }
        slot.agent->Tick(now);
        if (slot.agent->GetPhase() == BotAgent::EPhase::Finished)
        {
            if (slot.agent->GetLoginRefusal() == Common::EErrorCode::LoginWrongPassword)
            {
                slot.givenUp = true;
                LOG.Error(ELogCategory::General, "개발 봇 계정을 다른 비밀번호로 누가 쓰고 있어 이 자리는 다시 붙지 않는다")
                    .KV("Name", slot.playerName);
            }
            Retire(std::move(slot.agent));
            slot.connectAt = now + _config.devBots.reconnectDelay;
        }
    }

    // 이번 틱에 들어간 봇의 자리까지 세고 나서 새로 붙인다.
    auto loggingIn = LoggingInDevCount();
    for (auto& slot : _devSlots)
    {
        if (slot.agent || slot.givenUp || !registered || now < slot.connectAt || now < _nextDevConnectAt || loggingIn >= _config.devBots.maxLoggingIn)
        {
            continue;
        }
        slot.agent = Open(BotAgent::Setup{
            .kind = BotAgent::EKind::Dev,
            .playerName = slot.playerName,
            .token = slot.token,
            .password = _config.devBots.password,
            .characterClass = slot.characterClass,
            .randomPoints = _config.devBots.path.empty() ? _config.devBots.randomPoints : 0,
            .waypoints = _config.devBots.path,
        }, now);
        ++slot.attempts;
        ++loggingIn;
        _nextDevConnectAt = now + _config.devBots.connectInterval;
    }
}

void BotManager::Retire(std::unique_ptr<BotAgent> agent)
{
    agent->Finish("정리");
    _retired.push_back(std::move(agent));
}
