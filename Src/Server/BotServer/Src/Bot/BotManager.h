#pragma once

#include "App/BotConfig.h"
#include "Bot/BotAgent.h"
#include "Data/BotGameData.h"
#include "Handler/W2BHandler.h"

// 봇 전부를 틱 스레드 하나에서 돌린다(봇마다 스레드를 두지 않는다: 하는 일이 50ms 에 패킷 몇 개라 가볍다).
// - 오프라인 봇: World 링크로 온 시작마다 하나. 끊기면 지운다(다시 붙지 않는다 -- 사람이 돌아왔거나 계정이 밀려났다).
// - 개발 봇: 설정 수만큼 자리를 두고, 끊기면 reconnect_ms 뒤 같은 계정으로 다시 붙인다. 로그인 중인 수와 접속 간격을 묶는다.
// World 는 개발 봇을 이름 + 증명 값으로 안다: 링크가 열릴 때마다 B2WDevBotRegister 로 알리고, 그 뒤에만 개발 봇을 붙인다.
class BotManager final
{
public:
    using Clock = std::chrono::steady_clock;
    // 봇 접속을 연다(BotApp = Service::Connect, 테스트 = 기록만). nullptr 를 돌려줘도 된다.
    using ConnectFn = std::function<Core::Connector::SPtr(Core::IPacketHandler&)>;

    BotManager(const BotConfig& config, const BotGameData& data, W2BHandler& worldLink, ConnectFn connect);
    ~BotManager();

    BotManager(const BotManager&) = delete;
    BotManager& operator=(const BotManager&) = delete;

    void Tick(Clock::time_point now);

    // 종료: 모든 봇 접속을 닫고 재시도를 멈춘다. 그 뒤 Tick 은 아무것도 하지 않는다.
    void Shutdown();

    // ── 테스트·로그용 ──
    [[nodiscard]] size_t OfflineCount() const noexcept { return _offlineAgents.size(); }
    [[nodiscard]] size_t LoggingInDevCount() const;
    [[nodiscard]] BotAgent* FindAgent(std::string_view playerName) const;
    [[nodiscard]] size_t DevConnectAttempts(size_t index) const { return _devSlots.at(index).attempts; }
    [[nodiscard]] size_t RetiredCount() const noexcept { return _retiredAgents.size(); }

private:
    struct DevSlot
    {
        std::string playerName;
        Common::ECharacterClass characterClass{};
        BotAgent::UPtr agent;
        // World 에 이름과 함께 알리고 봇이 로그인 앞에 보이는 값. 프로세스마다 새로 만든다(설정·로그에 남지 않게).
        Common::BotToken token{};
        Clock::time_point connectAt{};
        size_t attempts{0};
        // 계정을 남이 쓰고 있다(비밀번호가 다르다). 다시 붙어도 같으므로 쉰다.
        bool hasGivenUp{false};
    };

    void OnWorldLink(const W2BHandler::Taken& taken);
    void StartOffline(const Common::W2BOfflineStart& start, Clock::time_point now);
    void TickDevBots(Clock::time_point now);
    void Retire(BotAgent::UPtr agent);
    void LogSkillStats(Clock::time_point now);
    [[nodiscard]] BotAgent::UPtr Open(BotAgent::Setup setup, Clock::time_point now);

    const BotConfig& _config;
    const BotGameData& _data;
    W2BHandler& _worldLink;
    ConnectFn _connect;

    Core::Session::SPtr _link;
    uint64_t _registeredGeneration{0};
    uint64_t _confirmedGeneration{0};
    bool _isShutdown{false};

    std::vector<BotAgent::UPtr> _offlineAgents;
    std::vector<DevSlot> _devSlots;
    Clock::time_point _nextDevConnectAt{};

    // 끝났지만 아직 지우면 안 되는 봇(OnClosed 전, 또는 열림 콜백이 도는 중). 안전해지면 지운다.
    std::vector<BotAgent::UPtr> _retiredAgents;

    // 봇이 어떤 기술을 쓰고 무엇으로 거절당하는지(봇 기술 고르기 확인용)
    static constexpr std::chrono::seconds kSkillStatsInterval{10};
    BotSkillStats _skillStats;
    Clock::time_point _nextSkillStatsAt{};
};
