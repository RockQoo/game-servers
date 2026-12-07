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
    Regist(EWorldMsg::TimerShortTick, &TimerProcessor::OnShortTick);
    Regist(EWorldMsg::TimerLongTick,  &TimerProcessor::OnLongTick);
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

    // 만기 자체는 통계를 남기지 않으므로, 만기 핸들러는 다시 PushMsg로 이 레인에 넣는다
    // (그래야 다른 메시지와 같은 취급을 받는다).
    _shortTimer = std::make_unique<Core::RepeatingTimer>();
    _shortTimer->Start(std::chrono::duration_cast<std::chrono::milliseconds>(kShortInterval),
        []
        {
            Core::PushMsg<Core::EProducerType::Timer>(
                EWorldMsg::TimerShortTick, Ids().timer, Core::OwnerId{kGlobalQueryKey});
        });

    _longTimer = std::make_unique<Core::RepeatingTimer>();
    _longTimer->Start(std::chrono::duration_cast<std::chrono::milliseconds>(kLongInterval),
        []
        {
            Core::PushMsg<Core::EProducerType::Timer>(
                EWorldMsg::TimerLongTick, Ids().timer, Core::OwnerId{kGlobalQueryKey});
        });

    // 무패킷 시간 초과 검사. 새 스레드가 아니라 같은 스레드풀 타이머 + TIMER 레인이다. 끈 설정(timeout 0)이면 걸지 않는다.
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
        .KV("ShortMinutes", kShortInterval.count())
        .KV("LongMinutes", std::chrono::duration_cast<std::chrono::minutes>(kLongInterval).count())
        .KV("KeepAliveTimeoutMs", _keepAlive.Settings().timeout.count())
        .KV("KeepAliveCheckMs", _keepAlive.IsEnabled() ? _keepAlive.Settings().checkInterval.count() : 0);
}

void TimerProcessor::Stop()
{
    // 만드는 역순으로 멈춘다. Stop() 뒤에는 새 만기가 예약되지 않으므로, 이 다음에 TIMER
    // 레인을 세우면 이미 들어온 만기까지만 소진되고 끝난다.
    //
    // **객체는 여기서 버리지 않는다.** TIMER 레인이 아직 남은 만기를 처리하며 이 포인터를 읽을 수 있다.
    // 레인이 멈춘 뒤 이 처리기와 함께(소멸자에서) 사라진다.
    if (_keepAliveTimer)
    {
        _keepAliveTimer->Stop();
    }
    if (_longTimer)
    {
        _longTimer->Stop();
    }
    if (_shortTimer)
    {
        _shortTimer->Stop();
    }
}

void TimerProcessor::OnShortTick(const Core::OwnerId& /*owner*/)
{
    ++_shortTickCount;

    // 아직 붙은 작업이 없다. 붙일 때는 **여기서 처리하지 말고** 그 작업의 주인으로 원래
    // 레인에 넣는다 -- 예: PushMsg<Basic>(msgId, Ids().main, OwnerId(playerId), body).
    LOG.Info(ELogCategory::General, "5분 주기 만기")
        .KV("Count", _shortTickCount)
        .KV("Bypass", _shortTimer ? _shortTimer->BypassCount() : 0);
}

void TimerProcessor::OnLongTick(const Core::OwnerId& /*owner*/)
{
    ++_longTickCount;

    LOG.Info(ELogCategory::General, "1시간 주기 만기")
        .KV("Count", _longTickCount)
        .KV("Bypass", _longTimer ? _longTimer->BypassCount() : 0);
}

void TimerProcessor::OnKeepAliveTick(const Core::OwnerId& /*owner*/)
{
    // 표는 목록을 뜰 때만 잠근다. 판정은 원자값(인증·떠나는 중·끊기 요청·마지막 수신)만 읽으므로 낡은 값을 볼 수 있다 --
    // 그래서 여기서는 후보만 고르고, 그 사람 레인이 넣은 순서대로 같은 판정을 다시 한 뒤에야 끊는다.
    // 목록을 먼저 지역 변수로 받는다 -- 범위 for 의 초기식에 두면 읽기 잠금이 반복 내내 살 수 있다.
    // 목록은 사람마다 shared_ptr 복사다. 존 링크 해제(BasicProcessor::RemoveZoneLink)의 전수 조회와 같은 방식이고, 비용이 측정에서 보이면
    // 잠금 안에서 바로 판정해 후보만 모으는 쪽으로 바꾼다(리뷰 C1-04, 지금 규모에서는 측정 전).
    const auto now = _keepAlive.Now();
    const auto players = _playerManager->Snapshot();
    size_t expired = 0;
    for (const auto& player : players)
    {
        // **인증 플래그를 판정(마지막 수신)보다 먼저 읽는다.** 인증 확정은 시각을 먼저 새로 쓰고 플래그를 release 로 세우므로(LoginProcessor
        // ::OnPlayerLoaded), 여기서 인증을 봤으면 뒤에 읽는 시각은 로그인 확정 뒤 값이다(리뷰 C1-02). 인증 전으로 봤으면 로그인 전 레인으로 넣고,
        // 그 레인이 로그인 진행 중(loginInProgress)인지 다시 본다.
        const bool authenticated = player->IsAuthenticated();
        if (!_keepAlive.IsExpired(*player, now))
        {
            continue;
        }

        // 끊기를 보낼 Gateway 링크가 없으면 지시할 곳이 없다(그 사람 레인도 같은 이유로 거른다).
        if (!player->gatewaySession)
        {
            continue;
        }

        // 주인은 그 사람 패킷과 같은 레인이다(불변 규칙 3): 로그인 전 clientSessionId, 뒤 playerId.
        // **그 레인에 바로 넣지 않고 Gateway 단계 레인(owner = Gateway 세션 id)을 거친다**(2차 리뷰 C1-02). 클라이언트 패킷도 그 레인
        // (G2WHandler → OnRecvStream)을 지나 사람 레인으로 가고 시각은 거기서 갱신하므로, 같은 줄에 서야 World 가 이미 받았지만 그 레인이
        // 밀려 아직 못 넘긴 패킷을 후보가 앞지르지 않는다(앞지르면 사람 레인이 낡은 시각으로 다시 판정해 살아 있는 클라이언트를 끊는다).
        ++expired;
        const auto owner = authenticated ? Core::OwnerId{player->GetPlayerId().Value()}
                                         : Core::OwnerId{static_cast<int64_t>(player->clientSessionId)};
        Core::PushMsg<Core::EProducerType::Basic>(
            EWorldMsg::KeepAliveCandidate, Ids().main, Core::OwnerId{static_cast<int64_t>(player->gatewaySession->Id())},
            KeepAliveExpiredBody{.clientSessionId = player->clientSessionId, .beforeLogin = !authenticated, .owner = owner});
    }

    if (expired > 0)
    {
        LOG.Debug(ELogCategory::General, "무패킷 시간 초과 후보").KV("Count", expired).KV("Players", players.size());
    }
}
