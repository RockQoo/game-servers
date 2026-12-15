#include "pch.h"
#include "Processor/TimerProcessor.h"

#include "Processor/ProcessorIds.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"

TimerProcessor::TimerProcessor(PlayerManager::RwLocked& playerManager, const KeepAlivePolicy& keepAlive)
    : _playerManager(playerManager)
    , _keepAlive(keepAlive)
{
}

TimerProcessor::~TimerProcessor()
{
    Stop();
}

void TimerProcessor::RegistHandler()
{
    Regist(EWorldMsg::TimerKeepAliveTick, &TimerProcessor::OnKeepAliveTick);
}

void TimerProcessor::Start()
{
    auto* const timerProducer = Core::GetProducer<Core::EProducerType::Timer>();
    if (timerProducer == nullptr)
    {
        LOG.Warning(ELogCategory::General, "TIMER 레인이 없어 주기 작업을 걸지 않는다");
        return;
    }

    // 만기를 메시지로 넣어야 다른 메시지처럼 레인 통계에 잡힌다.
    if (_keepAlive.IsEnabled())
    {
        _keepAliveTimer = std::make_unique<Core::RepeatingTimer>();
        _keepAliveTimer->Start(_keepAlive.Settings().checkInterval,
            []
            {
                Core::PushMsg<Core::EProducerType::Timer>(
                    EWorldMsg::TimerKeepAliveTick, Ids().timer, Core::OwnerId{kGlobalQueryKey});
            });
    }

    LOG.Info(ELogCategory::General, "주기 작업 타이머 시작")
        .KV("KeepAliveTimeoutMs", _keepAlive.Settings().timeout.count())
        .KV("KeepAliveCheckMs", _keepAlive.IsEnabled() ? _keepAlive.Settings().checkInterval.count() : 0);
}

void TimerProcessor::Stop()
{
    // 객체는 여기서 버리지 않는다: TIMER 레인이 남은 만기를 처리하며 이 포인터를 읽을 수 있다.
    if (_keepAliveTimer)
    {
        _keepAliveTimer->Stop();
    }
}

void TimerProcessor::OnKeepAliveTick(const Core::OwnerId& /*owner*/)
{
    // 원자값만 읽어 낡은 값을 볼 수 있으므로 후보만 고르고, 사람 레인이 같은 판정을 다시 한 뒤에야 끊는다.
    // 목록을 지역 변수로 먼저 받는다: 범위 for 의 범위 식에 두면 읽기 잠금이 반복 내내 산다.
    const auto now = _keepAlive.Now();
    const auto players = _playerManager->Snapshot();
    size_t expired = 0;
    for (const auto& player : players)
    {
        // 인증 플래그를 마지막 수신보다 먼저 읽는다: 인증 확정이 시각을 먼저 쓰고 플래그를 release 로 세우므로 인증을 봤으면
        // 시각은 확정 뒤 값이다(PlayerInfo::TouchReceive 주석).
        const bool isAuthenticated = player->IsAuthenticated();
        if (!_keepAlive.IsExpired(*player, now))
        {
            continue;
        }

        if (!player->gatewaySession)
        {
            continue;
        }

        // 사람 레인에 바로 넣지 않고 Gateway 단계 레인을 거친다: 클라이언트 패킷과 같은 줄에 서야 이미 받았지만 아직 못 넘긴
        // 패킷을 후보가 앞지르지 않는다(앞지르면 낡은 시각으로 살아 있는 클라이언트를 끊는다).
        ++expired;
        const auto owner = isAuthenticated ? Core::OwnerId{player->GetPlayerId().Value()}
                                         : Core::OwnerId{static_cast<int64_t>(player->clientSessionId)};
        Core::PushMsg<Core::EProducerType::Basic>(EWorldMsg::KeepAliveCandidate, Ids().main,
                                                  Core::OwnerId{static_cast<int64_t>(player->gatewaySession->Id())},
                                                  KeepAliveExpiredBody{.clientSessionId = player->clientSessionId,
                                                                       .isBeforeLogin = !isAuthenticated,
                                                                       .owner = owner});
    }

    if (expired > 0)
    {
        LOG.Debug(ELogCategory::General, "무패킷 시간 초과 후보").KV("Count", expired).KV("Players", players.size());
    }
}
