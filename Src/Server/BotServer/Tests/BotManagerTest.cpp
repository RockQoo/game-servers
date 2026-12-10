#include <gtest/gtest.h>

#include "Bot/BotManager.h"
#include "BotTestSupport.h"
#include "Server/Common/Gen/Error.h"
#include "Server/Core/Src/Network/Service.h"

namespace
{
    using Clock = std::chrono::steady_clock;
    using namespace std::chrono_literals;

    class BotManagerTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            _config.devBots.connectInterval = 0ms;
            _config.devBots.reconnectDelay = 1000ms;
        }

        BotManager& Manager()
        {
            if (!_manager)
            {
                _manager = std::make_unique<BotManager>(_config, _data, _worldLinkHandler, [this](Core::IPacketHandler& handler)
                {
                    _connects.push_back(&handler);
                    return _network ? _network->Connect("127.0.0.1", kNobodyListens, handler, ClientLinkLimits())
                                    : std::shared_ptr<Core::Connector>{};
                });
            }
            return *_manager;
        }

        void Tick(const std::chrono::milliseconds advance = 50ms)
        {
            _now += advance;
            Manager().Tick(_now);
        }

        // 접속 i 가 열렸다(Gateway 에 붙음). 보낸 것을 볼 세션을 돌려준다.
        Core::Session::SPtr Open(const size_t index)
        {
            auto session = _tap.Make();
            _sessions.push_back(session);
            _connects.at(index)->OnSessionOpened(session);
            return session;
        }

        // confirm: World 가 개발 봇 이름을 다 기억했다고 답한 것까지(같은 링크 몫이면 BotServer 가 이름을 보낸 틱보다 먼저 와도 된다).
        void OpenWorldLink(const bool confirm = true)
        {
            _worldLink = _tap.Make();
            _worldLinkHandler.OnSessionOpened(_worldLink);
            if (confirm)
            {
                BotTest::Deliver(_worldLinkHandler, _worldLink, Common::W2BDevBotRegistered{.count = 0});
            }
        }

        void EnterGame(const size_t index, const Core::Session::SPtr& session, const int64_t playerId,
                       const Common::ECharacterClass characterClass = Common::ECharacterClass::Knight)
        {
            BotTest::Deliver(*_connects.at(index), session,
                             Common::W2CLogin{.errorCode = Common::EErrorCode::Success, .playerId = playerId, .characterClass = characterClass});
            BotTest::Deliver(*_connects.at(index), session,
                             Common::Z2CEnterZoneNotify{.playerId = Common::PlayerId{playerId}, .zoneId = Common::ZoneId{1}});
        }

        static Common::W2BOfflineStart OfflineStart(const int64_t playerId)
        {
            return Common::W2BOfflineStart{.playerId = playerId,
                                           .playerName = std::format("user{}", playerId),
                                           .characterClass = Common::ECharacterClass::Knight,
                                           .token = Common::BotToken{.high = 11, .low = 22},
                                           .attackSkill = Common::SkillId{1},
                                           .waypoints = {Common::Position{120.0f, 100.0f}}};
        }

        // 실제 연결을 여는 시험만 쓴다. 아무도 듣지 않는 포트라 열리지 않고 재시도만 한다.
        static constexpr uint16_t kNobodyListens = 1;

        // 위에 둔다: 세션이 처리기(봇)를 참조로 들고 있어 봇보다 늦게 없어져야 한다(SessionTap 머리말).
        TestSupport::SessionTap _tap;
        std::unique_ptr<Core::Service> _network;
        BotConfig _config{};
        BotGameData _data{BotTest::MakeData()};
        W2BHandler _worldLinkHandler;
        Core::Session::SPtr _worldLink;
        std::vector<Core::IPacketHandler*> _connects;
        std::vector<Core::Session::SPtr> _sessions;
        Clock::time_point _now{Clock::now()};
        std::unique_ptr<BotManager> _manager;
    };

    // ── 개발 봇 ──

    TEST_F(BotManagerTest, DevBotAccountNamesArePrefixUnderscoreNumberFromOne)
    {
        EXPECT_EQ(DevBotName("bot", 0), "bot_1");
        EXPECT_EQ(DevBotName("bot", 9), "bot_10");
        EXPECT_EQ(DevBotName("load", 2), "load_3");
        EXPECT_EQ(DevBotClass(EDevBotClassMode::Alternate, 0), Common::ECharacterClass::Knight);
        EXPECT_EQ(DevBotClass(EDevBotClassMode::Alternate, 1), Common::ECharacterClass::Mage);
        EXPECT_EQ(DevBotClass(EDevBotClassMode::Mage, 0), Common::ECharacterClass::Mage);
    }

    TEST_F(BotManagerTest, DevBotsWaitForTheWorldLinkAndAnnounceTheirNamesFirst)
    {
        _config.devBots.count = 3;
        Tick();
        Tick();
        EXPECT_TRUE(_connects.empty()) << "이름을 알리기 전에 붙으면 World 가 사람으로 본다";

        OpenWorldLink();
        Tick();
        const auto names = BotTest::SentOf<Common::B2WDevBotRegister>(_tap.Take(_worldLink));
        ASSERT_EQ(names.size(), 3u);
        EXPECT_EQ(names[0].playerName, "bot_1");
        EXPECT_EQ(names[2].playerName, "bot_3");

        Tick();
        EXPECT_EQ(_connects.size(), 3u);
    }

    // 이름 알림(World 링크)과 로그인(Gateway)은 다른 길이라 시간을 기다려도 로그인이 알림을 앞지를 수 있다. World 의 확인을 받은 뒤에만 붙는다.
    TEST_F(BotManagerTest, DevBotsConnectOnlyAfterTheWorldConfirmsTheirNames)
    {
        _config.devBots.count = 1;
        _config.devBots.connectInterval = 200ms;
        OpenWorldLink(false);
        Tick();
        Tick(1s);
        Tick(1s);
        EXPECT_TRUE(_connects.empty()) << "확인 전에는 접속 간격이 지나도 붙지 않는다";
        const auto sent = _tap.Take(_worldLink);
        EXPECT_EQ(BotTest::SentOf<Common::B2WDevBotRegister>(sent).size(), 1u);
        const auto done = BotTest::SentOf<Common::B2WDevBotRegisterDone>(sent);
        ASSERT_EQ(done.size(), 1u) << "이름 뒤에 다 보냈다는 표시";
        EXPECT_EQ(done[0].count, 1u);

        BotTest::Deliver(_worldLinkHandler, _worldLink, Common::W2BDevBotRegistered{.count = 1});
        Tick();
        EXPECT_EQ(_connects.size(), 1u);
    }

    TEST_F(BotManagerTest, DevBotLogsInWithoutAClassThenResendsWithItOn307)
    {
        _config.devBots.count = 2;
        OpenWorldLink();
        Tick();
        Tick();
        ASSERT_EQ(_connects.size(), 2u);
        const auto session = Open(1);
        Tick();
        auto logins = BotTest::SentOf<Common::C2WLogin>(_tap.Take(session));
        ASSERT_EQ(logins.size(), 1u);
        EXPECT_EQ(logins[0].playerName, "bot_2");
        EXPECT_EQ(logins[0].password, "test1234");
        EXPECT_EQ(logins[0].characterClass, Common::ECharacterClass::None);

        BotTest::Deliver(*_connects[1], session, Common::W2CLogin{.errorCode = Common::EErrorCode::LoginClassRequired});
        Tick();
        logins = BotTest::SentOf<Common::C2WLogin>(_tap.Take(session));
        ASSERT_EQ(logins.size(), 1u);
        EXPECT_EQ(logins[0].characterClass, Common::ECharacterClass::Mage) << "두 번째 봇은 마법사(번갈아)";
    }

    // World 는 이름이 아니라 BotServer 가 알린 값으로 개발 봇을 가린다: 알림에 값을 싣고, 봇은 같은 값을 로그인 앞에 보인다.
    TEST_F(BotManagerTest, DevBotShowsTheAnnouncedValueBeforeItsLogin)
    {
        _config.devBots.count = 2;
        OpenWorldLink();
        Tick();
        const auto names = BotTest::SentOf<Common::B2WDevBotRegister>(_tap.Take(_worldLink));
        ASSERT_EQ(names.size(), 2u);
        EXPECT_TRUE(names[0].token.high != 0 || names[0].token.low != 0);
        EXPECT_FALSE(names[0].token.high == names[1].token.high && names[0].token.low == names[1].token.low) << "계정마다 다른 값";

        Tick();
        ASSERT_EQ(_connects.size(), 2u);
        const auto session = Open(0);
        Tick();
        const auto frames = _tap.Take(session);
        ASSERT_GE(frames.size(), 2u);
        EXPECT_EQ(frames[0].packetId, PacketId::C2WDevBotProof) << "로그인보다 먼저";
        EXPECT_EQ(frames[1].packetId, PacketId::C2WLogin);
        const auto proofs = BotTest::SentOf<Common::C2WDevBotProof>(frames);
        ASSERT_EQ(proofs.size(), 1u);
        EXPECT_EQ(proofs[0].token.high, names[0].token.high);
        EXPECT_EQ(proofs[0].token.low, names[0].token.low);
    }

    // 사람이 그 이름의 계정을 다른 비밀번호로 먼저 만들었다: 다시 붙어도 계속 틀리므로 그 자리는 쉰다.
    TEST_F(BotManagerTest, DevBotWhoseAccountBelongsToSomeoneElseStopsReconnecting)
    {
        _config.devBots.count = 1;
        OpenWorldLink();
        Tick();
        Tick();
        ASSERT_EQ(_connects.size(), 1u);
        const auto session = Open(0);
        Tick();
        BotTest::Deliver(*_connects[0], session, Common::W2CLogin{.errorCode = Common::EErrorCode::LoginWrongPassword});
        Tick();
        _connects[0]->OnClosed(session, {});
        Tick(10s);
        Tick(10s);
        EXPECT_EQ(_connects.size(), 1u) << "다시 붙지 않는다";
        EXPECT_EQ(Manager().DevConnectAttempts(0), 1u);
    }

    // World 는 링크가 끊긴 사이 개발 봇 이름을 잊었다. 새 링크에 다시 알리고, 그 링크의 확인을 받은 뒤에 붙는다.
    TEST_F(BotManagerTest, DevBotsWaitForTheConfirmAgainAfterTheWorldLinkComesBack)
    {
        _config.devBots.count = 1;
        _config.devBots.connectInterval = 200ms;
        OpenWorldLink();
        Tick();
        Tick(200ms);
        ASSERT_EQ(_connects.size(), 1u);
        const auto session = Open(0);
        EnterGame(0, session, 101);
        Tick();

        _worldLinkHandler.OnClosed(_worldLink, {});
        _connects[0]->OnClosed(session, {});
        Tick();
        Tick(2s);
        EXPECT_EQ(_connects.size(), 1u) << "링크가 없으면 붙지 않는다";

        OpenWorldLink(false);
        Tick();
        EXPECT_EQ(BotTest::SentOf<Common::B2WDevBotRegister>(_tap.Take(_worldLink)).size(), 1u) << "새 링크에 다시 알린다";
        Tick(2s);
        EXPECT_EQ(_connects.size(), 1u) << "새 링크의 확인 전에는 붙지 않는다(앞 링크의 확인은 세지 않는다)";
        BotTest::Deliver(_worldLinkHandler, _worldLink, Common::W2BDevBotRegistered{.count = 1});
        Tick();
        EXPECT_EQ(_connects.size(), 2u);
    }

    TEST_F(BotManagerTest, LoggingInDevBotsAreCappedAndTheNextOneWaitsForASlot)
    {
        _config.devBots.count = 5;
        _config.devBots.maxLoggingIn = 2;
        OpenWorldLink();
        Tick();
        Tick();
        Tick();
        EXPECT_EQ(_connects.size(), 2u) << "로그인 중 2 = 상한";
        EXPECT_EQ(Manager().LoggingInDevCount(), 2u);

        const auto first = Open(0);
        EnterGame(0, first, 101);
        Tick();
        EXPECT_EQ(Manager().LoggingInDevCount(), 2u) << "하나가 들어가 자리가 나자 다음 봇이 붙었다";
        EXPECT_EQ(_connects.size(), 3u);
    }

    TEST_F(BotManagerTest, ConnectIntervalSpacesTheConnections)
    {
        _config.devBots.count = 3;
        _config.devBots.connectInterval = 200ms;
        OpenWorldLink();
        Tick();
        EXPECT_EQ(_connects.size(), 1u) << "확인이 있으면 첫 봇은 바로";
        Tick(100ms);
        EXPECT_EQ(_connects.size(), 1u);
        Tick(100ms);
        EXPECT_EQ(_connects.size(), 2u);
    }

    TEST_F(BotManagerTest, DevBotReconnectsAfterTheDelayWhenItsConnectionCloses)
    {
        _config.devBots.count = 1;
        OpenWorldLink();
        Tick();
        Tick();
        ASSERT_EQ(_connects.size(), 1u);
        const auto session = Open(0);
        EnterGame(0, session, 101);
        Tick();
        ASSERT_NE(Manager().FindAgent("bot_1"), nullptr);
        EXPECT_EQ(Manager().FindAgent("bot_1")->GetPhase(), BotAgent::EPhase::InGame);

        _connects[0]->OnClosed(session, {});
        Tick();
        EXPECT_EQ(Manager().FindAgent("bot_1"), nullptr);
        Tick(500ms);
        EXPECT_EQ(_connects.size(), 1u) << "reconnect_ms(1초) 전";
        Tick(600ms);
        EXPECT_EQ(_connects.size(), 2u);
        EXPECT_EQ(Manager().DevConnectAttempts(0), 2u);
    }

    // Gateway 가 내려가 있는 동안 개발 봇은 로그인 시간 초과마다 새로 붙는다. 열린 적 없이 끝난 봇이 쌓이면 안 된다.
    TEST_F(BotManagerTest, DevBotsThatNeverConnectedAreFreedWhileTheGatewayIsDown)
    {
        _network = std::make_unique<Core::Service>(1);
        _network->Start();
        _config.devBots.count = 1;
        OpenWorldLink();
        Tick();
        for (int attempt = 0; attempt < 3; ++attempt)
        {
            Tick(_config.loginTimeout + 1ms);   // 접속 시간 초과로 끝난다
            Tick(_config.devBots.reconnectDelay + 1ms);   // 지우고 새로 붙는다
        }
        EXPECT_GE(Manager().DevConnectAttempts(0), 3u);
        EXPECT_EQ(Manager().RetiredCount(), 0u);

        _manager->Shutdown();
        _network->Stop();
        _network->Join();
    }

    // ── 오프라인 봇 ──

    TEST_F(BotManagerTest, OfflineStartLogsInWithTheTokenAndRetriesOn306)
    {
        OpenWorldLink();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        Tick();
        ASSERT_EQ(_connects.size(), 1u);
        const auto session = Open(0);
        Tick();
        auto logins = BotTest::SentOf<Common::C2WOfflineLogin>(_tap.Take(session));
        ASSERT_EQ(logins.size(), 1u);
        EXPECT_EQ(logins[0].playerId, 42);
        EXPECT_EQ(logins[0].token.high, 11u);
        EXPECT_EQ(logins[0].token.low, 22u);
        EXPECT_TRUE(BotTest::SentOf<Common::C2WLogin>(_tap.Take(session)).empty()) << "비밀번호 로그인은 쓰지 않는다";

        BotTest::Deliver(*_connects[0], session, Common::W2CLogin{.errorCode = Common::EErrorCode::LoginPreviousSessionClosing});
        Tick();
        EXPECT_TRUE(BotTest::SentOf<Common::C2WOfflineLogin>(_tap.Take(session)).empty()) << "0.5초 뒤 다시";
        Tick(500ms);
        EXPECT_EQ(BotTest::SentOf<Common::C2WOfflineLogin>(_tap.Take(session)).size(), 1u) << "같은 토큰으로 다시 보낸다";
    }

    TEST_F(BotManagerTest, OfflineBotDoesNotComeBackAfterItsConnectionCloses)
    {
        OpenWorldLink();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        Tick();
        const auto session = Open(0);
        EnterGame(0, session, 42);
        Tick();
        EXPECT_EQ(Manager().OfflineCount(), 1u);

        _connects[0]->OnClosed(session, {});   // 사람이 다시 로그인해 World 가 봇을 끊었다
        Tick();
        EXPECT_EQ(Manager().OfflineCount(), 0u);
        Tick(10s);
        EXPECT_EQ(_connects.size(), 1u) << "다시 붙지 않는다";
    }

    TEST_F(BotManagerTest, OfflineBotGivesUpOnARefusedLogin)
    {
        OpenWorldLink();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        Tick();
        const auto session = Open(0);
        Tick();
        BotTest::Deliver(*_connects[0], session, Common::W2CLogin{.errorCode = Common::EErrorCode::LoginOfflineTokenInvalid});
        Tick();
        EXPECT_EQ(Manager().OfflineCount(), 0u);
    }

    TEST_F(BotManagerTest, OfflineStartsBeyondTheLimitAreDropped)
    {
        _config.maxOfflineBots = 2;
        OpenWorldLink();
        for (int64_t id = 1; id <= 3; ++id)
        {
            BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(id));
        }
        Tick();
        EXPECT_EQ(Manager().OfflineCount(), 2u);
        EXPECT_EQ(_connects.size(), 2u);
    }

    // 같은 사람의 두 번째 시작이 자리를 하나 더 잡으면 한 사람이 되풀이해 BotServer 를 채울 수 있다.
    TEST_F(BotManagerTest, SameUserStartingAgainReplacesItsOldBotInsteadOfTakingASecondSeat)
    {
        OpenWorldLink();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        Tick();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(43));
        Tick();
        EXPECT_EQ(Manager().OfflineCount(), 2u) << "42 하나 + 43 하나";
        EXPECT_EQ(_connects.size(), 3u) << "새 시작은 새 접속으로 연다";
    }

    // 서버는 최대 HP 에 레벨의 hp_pct 를 곱한다(레벨 5 = 140%). 직업 기본값만 쓰면 쉬기 기준이 실제보다 높은 HP 에서 걸리지 않는다.
    TEST_F(BotManagerTest, MaxHpFollowsTheLevelSoRestingStartsBelowThirtyPercentOfTheRealMax)
    {
        OpenWorldLink();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        Tick();
        const auto session = Open(0);
        BotTest::Deliver(*_connects[0], session, Common::W2CLogin{.errorCode = Common::EErrorCode::Success, .playerId = 42,
                                                                  .characterClass = Common::ECharacterClass::Knight,
                                                                  .level = Common::LevelInfo{.level = 5, .exp = 0}});
        BotTest::Deliver(*_connects[0], session, Common::Z2CEnterZoneNotify{.playerId = Common::PlayerId{42}, .zoneId = Common::ZoneId{1}});
        Tick();
        // 기사 150 x 140% = 210. 60 은 210 의 29%(쉰다), 150 의 40%(직업 기본값이면 쉬지 않는다).
        BotTest::Deliver(*_connects[0], session, Common::Z2CAttackNotify{.attacker = Common::UnitId{901}, .target = Common::UnitId{42},
                                                                          .skill = Common::SkillId{1}, .damage = 150, .targetHp = 60, .zoneId = Common::ZoneId{1}});
        Tick();
        EXPECT_EQ(Manager().FindAgent("user42")->GetState(), Common::EBotState::Resting);
    }

    // 받은 기술이 그 직업에 없으면 Zone 이 공격마다 거절한다. 봇은 직업의 기본 기술로 바꿔 쓴다.
    TEST_F(BotManagerTest, OfflineBotWithASkillOutsideItsClassUsesTheBasicSkill)
    {
        OpenWorldLink();
        auto start = OfflineStart(42);
        start.attackSkill = Common::SkillId{99};
        BotTest::Deliver(_worldLinkHandler, _worldLink, start);
        Tick();
        const auto session = Open(0);
        EnterGame(0, session, 42);
        Common::Z2CUnitAppear appear{};
        appear.units.push_back(Common::UnitAppearInfo{.unitId = Common::UnitId{901}, .kind = Common::EUnitKind::Monster, .variant = 1,
                                                      .position = {102.0f, 100.0f}, .hp = 40, .maxHp = 40});
        BotTest::Deliver(*_connects[0], session, appear);
        (void)_tap.Take(session);
        Tick();
        const auto attacks = BotTest::SentOf<Common::C2ZAttack>(_tap.Take(session));
        ASSERT_EQ(attacks.size(), 1u);
        EXPECT_EQ(attacks[0].skill, Common::SkillId{1}) << "기사의 기본 기술";
    }

    // 고른 기술(휩쓸기, MP 2)을 쓸 MP 가 없으면 서서 기다리지 않고 기본 기술로 때린다. MP 가 오면 고른 기술로 돌아간다.
    TEST_F(BotManagerTest, SkillWithoutEnoughMpFallsBackToTheBasicSkill)
    {
        OpenWorldLink();
        auto start = OfflineStart(42);
        start.attackSkill = Common::SkillId{2};
        BotTest::Deliver(_worldLinkHandler, _worldLink, start);
        Tick();
        const auto session = Open(0);
        EnterGame(0, session, 42);
        Common::Z2CUnitAppear appear{};
        appear.units.push_back(Common::UnitAppearInfo{.unitId = Common::UnitId{901}, .kind = Common::EUnitKind::Monster, .variant = 1,
                                                      .position = {102.0f, 100.0f}, .hp = 40, .maxHp = 40});
        BotTest::Deliver(*_connects[0], session, appear);
        (void)_tap.Take(session);
        Tick();
        auto attacks = BotTest::SentOf<Common::C2ZAttack>(_tap.Take(session));
        ASSERT_EQ(attacks.size(), 1u);
        EXPECT_EQ(attacks[0].skill, Common::SkillId{1}) << "MP 통지 전(0)은 기본 기술";

        BotTest::Deliver(*_connects[0], session, Common::Z2CMpNotify{.mp = 20, .maxMp = 20, .zoneId = Common::ZoneId{1}});
        Tick(5s);
        attacks = BotTest::SentOf<Common::C2ZAttack>(_tap.Take(session));
        ASSERT_EQ(attacks.size(), 1u);
        EXPECT_EQ(attacks[0].skill, Common::SkillId{2}) << "MP 가 있으면 고른 기술";

        BotTest::Deliver(*_connects[0], session, Common::Z2CAttackRejected{.target = Common::UnitId{901}, .skill = Common::SkillId{2},
                                                                           .reason = Common::EAttackReject::NotEnoughMp});
        Tick(5s);
        attacks = BotTest::SentOf<Common::C2ZAttack>(_tap.Take(session));
        ASSERT_EQ(attacks.size(), 1u);
        EXPECT_EQ(attacks[0].skill, Common::SkillId{1}) << "서버가 MP 부족이라 하면 다음 MP 통지까지 기본 기술";
    }

    // 기술(요청 처리)과 회복(틱)의 MP 통지는 따로 나가 늦게 닿을 수 있다: 순번이 작은 옛 값은 버린다. 새 존은 순번을 0 부터 센다.
    TEST_F(BotManagerTest, OlderMpNotifyThatArrivesLateIsIgnored)
    {
        OpenWorldLink();
        auto start = OfflineStart(42);
        start.attackSkill = Common::SkillId{2};
        BotTest::Deliver(_worldLinkHandler, _worldLink, start);
        Tick();
        const auto session = Open(0);
        EnterGame(0, session, 42);
        Common::Z2CUnitAppear appear{};
        appear.units.push_back(Common::UnitAppearInfo{.unitId = Common::UnitId{901}, .kind = Common::EUnitKind::Monster, .variant = 1,
                                                      .position = {102.0f, 100.0f}, .hp = 40, .maxHp = 40});
        BotTest::Deliver(*_connects[0], session, appear);
        BotTest::Deliver(*_connects[0], session, Common::Z2CMpNotify{.mp = 20, .maxMp = 20, .seq = 7, .zoneId = Common::ZoneId{1}});
        BotTest::Deliver(*_connects[0], session, Common::Z2CMpNotify{.mp = 0, .maxMp = 20, .seq = 6, .zoneId = Common::ZoneId{1}});
        (void)_tap.Take(session);
        Tick();
        auto attacks = BotTest::SentOf<Common::C2ZAttack>(_tap.Take(session));
        ASSERT_EQ(attacks.size(), 1u);
        EXPECT_EQ(attacks[0].skill, Common::SkillId{2}) << "늦게 닿은 옛 값(0)을 버려 MP 20 으로 고른 기술";

        BotTest::Deliver(*_connects[0], session, Common::Z2CEnterZoneNotify{.playerId = Common::PlayerId{42}, .zoneId = Common::ZoneId{2}});
        BotTest::Deliver(*_connects[0], session, appear);
        BotTest::Deliver(*_connects[0], session, Common::Z2CMpNotify{.mp = 0, .maxMp = 20, .seq = 0, .zoneId = Common::ZoneId{2}});
        Tick(5s);
        attacks = BotTest::SentOf<Common::C2ZAttack>(_tap.Take(session));
        ASSERT_EQ(attacks.size(), 1u);
        EXPECT_EQ(attacks[0].skill, Common::SkillId{1}) << "새 존의 순번 0 은 받는다(MP 0 이라 기본 기술)";

        // 옛 존(1)의 큰 순번 통지가 늦게 닿아도 버리고, 새 존 다음 통지를 받는다.
        BotTest::Deliver(*_connects[0], session, Common::Z2CMpNotify{.mp = 0, .maxMp = 20, .seq = 500, .zoneId = Common::ZoneId{1}});
        BotTest::Deliver(*_connects[0], session, Common::Z2CMpNotify{.mp = 20, .maxMp = 20, .seq = 1, .zoneId = Common::ZoneId{2}});
        Tick(5s);
        attacks = BotTest::SentOf<Common::C2ZAttack>(_tap.Take(session));
        ASSERT_EQ(attacks.size(), 1u);
        EXPECT_EQ(attacks[0].skill, Common::SkillId{2}) << "옛 존 순번 500 이 새 존 순번 1 을 막지 않는다";
    }

    // 옛 존의 내 HP 통지(둘레 묶음)는 존 이동 뒤 새 존 입장 HP 보다 늦게 닿을 수 있다. 받으면 가득 찬 새 존 HP 를 낮은 옛 값이 덮어
    // 쉬기에 들어간다(새 존은 가득이라 회복 통지가 더 없다). 서버 쪽 순서: ZoneFlowWireTest.PotionHpQueuedBeforeACrossingTrailsTheZoneTransferAndCarriesTheOldZone
    TEST_F(BotManagerTest, OwnHpNotifyFromThePreviousZoneIsIgnored)
    {
        OpenWorldLink();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        Tick();
        const auto session = Open(0);
        EnterGame(0, session, 42);
        BotTest::Deliver(*_connects[0], session, Common::Z2CEnterZoneNotify{.playerId = Common::PlayerId{42}, .zoneId = Common::ZoneId{2}});
        Common::Z2CUnitAppear appear{};
        appear.units.push_back(Common::UnitAppearInfo{.unitId = Common::UnitId{901}, .kind = Common::EUnitKind::Monster, .variant = 1,
                                                      .position = {102.0f, 100.0f}, .hp = 40, .maxHp = 40});
        BotTest::Deliver(*_connects[0], session, appear);
        BotTest::Deliver(*_connects[0], session,
                         Common::Z2CHpNotify{.unitId = Common::UnitId{42}, .hp = 150, .maxHp = 150, .zoneId = Common::ZoneId{2}});
        BotTest::Deliver(*_connects[0], session,
                         Common::Z2CHpNotify{.unitId = Common::UnitId{42}, .hp = 10, .maxHp = 150, .zoneId = Common::ZoneId{1}});
        (void)_tap.Take(session);
        Tick();

        const auto attacks = BotTest::SentOf<Common::C2ZAttack>(_tap.Take(session));
        EXPECT_EQ(attacks.size(), 1u) << "옛 존 HP 10 을 버려 HP 150 으로 사냥한다(받으면 10/150 < 30% 라 쉰다)";
    }

    // 옛 존에서 맞은 피격 통지도 둘레 묶음이라 새 존 입장 HP 보다 늦게 닿을 수 있다. 새 존은 가득이라 회복 통지가 더 없어
    // 받아들이면 다음 피격까지 옛 값으로 쉬기를 되풀이한다. 서버 쪽 순서: ZoneFlowWireTest.HitQueuedBeforeACrossingTrailsTheZoneTransferAndCarriesTheOldZone
    TEST_F(BotManagerTest, OwnAttackNotifyFromThePreviousZoneIsIgnored)
    {
        OpenWorldLink();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        Tick();
        const auto session = Open(0);
        EnterGame(0, session, 42);
        BotTest::Deliver(*_connects[0], session, Common::Z2CEnterZoneNotify{.playerId = Common::PlayerId{42}, .zoneId = Common::ZoneId{2}});
        BotTest::Deliver(*_connects[0], session,
                         Common::Z2CHpNotify{.unitId = Common::UnitId{42}, .hp = 150, .maxHp = 150, .zoneId = Common::ZoneId{2}});
        BotTest::Deliver(*_connects[0], session, Common::Z2CAttackNotify{.attacker = Common::UnitId{901}, .target = Common::UnitId{42},
                                                                          .skill = Common::SkillId{1}, .damage = 120, .targetHp = 30,
                                                                          .zoneId = Common::ZoneId{1}});
        Tick();
        EXPECT_NE(Manager().FindAgent("user42")->GetState(), Common::EBotState::Resting) << "옛 존 피격 HP 30 으로는 쉬지 않는다";

        BotTest::Deliver(*_connects[0], session, Common::Z2CAttackNotify{.attacker = Common::UnitId{901}, .target = Common::UnitId{42},
                                                                          .skill = Common::SkillId{1}, .damage = 120, .targetHp = 30,
                                                                          .zoneId = Common::ZoneId{2}});
        Tick();
        EXPECT_EQ(Manager().FindAgent("user42")->GetState(), Common::EBotState::Resting) << "새 존 피격 HP 30 은 받아 쉰다";
    }

    // 새 존의 입장 HP 는 둘레 묶음으로 나가 입장 통지보다 늦게(다른 틱에) 닿을 수 있다. 그 사이 틱이 옛 존의 낮은 HP 로
    // 쉬기를 정하면 가득 찬 HP 가 와도 쉬기 시간(8초) 동안 서 있다. 서버 쪽 순서: ZoneFlowWireTest.EnteringHpLeavesAfterTheEnterNotifyOnlyWhenTheBroadcastLaneFlushes
    TEST_F(BotManagerTest, LowHpBotCrossingIntoAZoneDoesNotRestBeforeItsNewHpArrives)
    {
        OpenWorldLink();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        Tick();
        const auto session = Open(0);
        EnterGame(0, session, 42);
        BotTest::Deliver(*_connects[0], session,
                         Common::Z2CHpNotify{.unitId = Common::UnitId{42}, .hp = 150, .maxHp = 150, .zoneId = Common::ZoneId{1}});
        Tick();
        // 옛 존에서 HP 가 30(20%)으로 떨어진 직후 존을 넘었다. 새 존 HP 는 아직 오지 않았다.
        BotTest::Deliver(*_connects[0], session, Common::Z2CAttackNotify{.attacker = Common::UnitId{901}, .target = Common::UnitId{42},
                                                                          .skill = Common::SkillId{1}, .damage = 120, .targetHp = 30,
                                                                          .zoneId = Common::ZoneId{1}});
        BotTest::Deliver(*_connects[0], session, Common::Z2CEnterZoneNotify{.playerId = Common::PlayerId{42}, .zoneId = Common::ZoneId{2}});
        Tick();
        EXPECT_NE(Manager().FindAgent("user42")->GetState(), Common::EBotState::Resting) << "새 존의 내 HP 를 받기 전엔 쉬기를 정하지 않는다";

        BotTest::Deliver(*_connects[0], session,
                         Common::Z2CHpNotify{.unitId = Common::UnitId{42}, .hp = 30, .maxHp = 150, .zoneId = Common::ZoneId{1}});
        Tick();
        EXPECT_NE(Manager().FindAgent("user42")->GetState(), Common::EBotState::Resting) << "늦게 닿은 옛 존 HP 로는 쉬지 않는다";

        BotTest::Deliver(*_connects[0], session,
                         Common::Z2CHpNotify{.unitId = Common::UnitId{42}, .hp = 30, .maxHp = 150, .zoneId = Common::ZoneId{2}});
        Tick();
        EXPECT_EQ(Manager().FindAgent("user42")->GetState(), Common::EBotState::Resting) << "새 존 HP 를 받으면 쉬기가 다시 산다";
    }

    // 서버가 그 대상을 모르거나 이미 죽었다고 거절하면, 같은 대상 앞에 서서 거절만 받지 않고 다른 일을 한다.
    TEST_F(BotManagerTest, MonsterWhoseAttackIsRefusedAsGoneIsNotTargetedAgain)
    {
        OpenWorldLink();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        Tick();
        const auto session = Open(0);
        EnterGame(0, session, 42);
        Common::Z2CUnitAppear appear{};
        appear.units.push_back(Common::UnitAppearInfo{.unitId = Common::UnitId{901}, .kind = Common::EUnitKind::Monster, .variant = 1,
                                                      .position = {102.0f, 100.0f}, .hp = 40, .maxHp = 40});
        BotTest::Deliver(*_connects[0], session, appear);
        Tick();
        ASSERT_EQ(Manager().FindAgent("user42")->GetState(), Common::EBotState::Hunting);

        BotTest::Deliver(*_connects[0], session, Common::Z2CAttackRejected{.target = Common::UnitId{901}, .skill = Common::SkillId{1},
                                                                           .reason = Common::EAttackReject::NoTarget});
        (void)_tap.Take(session);
        Tick(700ms);
        EXPECT_EQ(Manager().FindAgent("user42")->GetState(), Common::EBotState::Moving);
        EXPECT_TRUE(BotTest::SentOf<Common::C2ZAttack>(_tap.Take(session)).empty());
    }

    // 가방이 차 줍기가 거절된 룻을 계속 노리면, 룻이 사라질 때까지(30초) 사냥하지 않고 서 있는다.
    TEST_F(BotManagerTest, LootWhosePickupWasRefusedIsNotTargetedAgain)
    {
        OpenWorldLink();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        Tick();
        const auto session = Open(0);
        EnterGame(0, session, 42);
        Common::Z2CUnitAppear appear{};
        appear.units.push_back(Common::UnitAppearInfo{.unitId = Common::UnitId{700}, .kind = Common::EUnitKind::Loot, .variant = 0,
                                                      .position = {100.5f, 100.0f}});
        appear.units.push_back(Common::UnitAppearInfo{.unitId = Common::UnitId{901}, .kind = Common::EUnitKind::Monster, .variant = 1,
                                                      .position = {103.0f, 100.0f}, .hp = 40, .maxHp = 40});
        BotTest::Deliver(*_connects[0], session, appear);
        Tick();
        ASSERT_EQ(Manager().FindAgent("user42")->GetState(), Common::EBotState::Looting);
        ASSERT_EQ(BotTest::SentOf<Common::C2ZPickup>(_tap.Take(session)).size(), 1u);

        BotTest::Deliver(*_connects[0], session, Common::Z2CTaskResult{.errorCode = static_cast<int32_t>(Common::EErrorCode::BagFull),
                                                                       .requestPacketId = std::to_underlying(PacketId::C2ZPickup)});
        Tick(600ms);
        EXPECT_EQ(Manager().FindAgent("user42")->GetState(), Common::EBotState::Hunting) << "거절된 룻은 건너뛰고 사냥한다";
        EXPECT_TRUE(BotTest::SentOf<Common::C2ZPickup>(_tap.Take(session)).empty());
    }

    // World 가 두 번째 링크를 닫아도, 그 닫힘이 살아 있는 첫 링크를 잊게 하면 BotServer 는 1초마다 다시 붙었다 닫히기를 되풀이한다.
    TEST(W2BHandlerTest, ASecondLinkDoesNotReplaceTheLiveOneAndIsClosed)
    {
        TestSupport::SessionTap tap;
        W2BHandler handler;
        const auto first = tap.Make();
        const auto second = tap.Make();
        handler.OnSessionOpened(first);
        handler.OnSessionOpened(second);
        EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*second)) << "링크는 하나만";
        handler.OnClosed(second, {});

        EXPECT_TRUE(handler.HasLink());
        const auto taken = handler.Take();
        EXPECT_EQ(taken.link, first);
        EXPECT_EQ(taken.generation, 1u) << "새 링크가 아니므로 이름을 다시 알리지 않는다";
        handler.OnClosed(first, {});
        EXPECT_FALSE(handler.HasLink());
    }

    // 개발 봇의 무작위 경로가 고르는 범위(입장 존만이 아니라 모든 존).
    TEST(BotGameDataTest, WorldBoxCoversEveryZone)
    {
        const auto data = BotTest::MakeData();
        const auto world = data.WorldBox();
        EXPECT_EQ(world.minX, 0.0f);
        EXPECT_EQ(world.maxX, 400.0f);
        EXPECT_EQ(world.minY, 0.0f);
        EXPECT_EQ(world.maxY, 200.0f);
        EXPECT_TRUE(world.Contains(Common::Position{300.0f, 100.0f}));
    }

    // 접속 콜백이 Finish 와 겹쳐 늦게 오면(연결 시작이 Stop 앞에서 이미 성공을 봤다) 아무도 그 접속을 닫지 않는다.
    TEST(BotAgentTest, AConnectionThatOpensAfterFinishIsClosedAtOnce)
    {
        TestSupport::SessionTap tap;
        const auto data = BotTest::MakeData();
        const BotConfig config{};
        BotAgent agent(BotAgent::Setup{.kind = BotAgent::EKind::Dev, .playerName = "bot_1"}, data, config, Clock::now());
        agent.Finish("시험");
        const auto session = tap.Make();
        agent.OnSessionOpened(session);
        EXPECT_TRUE(Core::SessionTestAccess::IsClosed(*session));
        agent.OnClosed(session, {});
        EXPECT_TRUE(agent.IsSafeToDelete());
    }

    TEST_F(BotManagerTest, InGameBotSendsItsStateOnlyWhenItChangesAndAgainAfterEnteringAZone)
    {
        OpenWorldLink();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        Tick();
        const auto session = Open(0);
        EnterGame(0, session, 42);
        Tick();
        auto states = BotTest::SentOf<Common::C2ZBotState>(_tap.Take(session));
        ASSERT_EQ(states.size(), 1u);
        EXPECT_EQ(states[0].state, Common::EBotState::Moving) << "경로를 따라 걷는다";

        Tick();
        Tick();
        auto frames = _tap.Take(session);
        EXPECT_TRUE(BotTest::SentOf<Common::C2ZBotState>(frames).empty()) << "같은 상태는 다시 보내지 않는다";
        const auto moves = BotTest::SentOf<Common::C2ZMove>(frames);
        ASSERT_FALSE(moves.empty());
        EXPECT_GT(moves.back().move.x, 100.0f) << "존 1 한가운데(100,100)에서 첫 지점(120,100) 쪽으로";

        // 다른 존으로 넘어가면 새 존은 상태를 모른다(없음으로 시작).
        BotTest::Deliver(*_connects[0], session, Common::Z2CEnterZoneNotify{.playerId = Common::PlayerId{42}, .zoneId = Common::ZoneId{2}});
        Tick();
        states = BotTest::SentOf<Common::C2ZBotState>(_tap.Take(session));
        ASSERT_EQ(states.size(), 1u);
        EXPECT_EQ(states[0].state, Common::EBotState::Moving);
    }

    TEST_F(BotManagerTest, BotHuntsAVisibleMonsterAndSkipsTrainingDummies)
    {
        OpenWorldLink();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        Tick();
        const auto session = Open(0);
        EnterGame(0, session, 42);
        Common::Z2CUnitAppear appear{};
        appear.units.push_back(Common::UnitAppearInfo{.unitId = Common::UnitId{900}, .kind = Common::EUnitKind::Monster, .variant = 10,
                                                      .position = {102.0f, 100.0f}, .hp = 200, .maxHp = 200});
        BotTest::Deliver(*_connects[0], session, appear);
        Tick();
        EXPECT_EQ(Manager().FindAgent("user42")->GetState(), Common::EBotState::Moving) << "ai = dummy 는 사냥하지 않는다";

        appear.units[0] = Common::UnitAppearInfo{.unitId = Common::UnitId{901}, .kind = Common::EUnitKind::Monster, .variant = 1,
                                                 .position = {102.0f, 100.0f}, .hp = 40, .maxHp = 40};
        BotTest::Deliver(*_connects[0], session, appear);
        (void)_tap.Take(session);
        Tick();
        EXPECT_EQ(Manager().FindAgent("user42")->GetState(), Common::EBotState::Hunting);
        const auto attacks = BotTest::SentOf<Common::C2ZAttack>(_tap.Take(session));
        ASSERT_EQ(attacks.size(), 1u);
        EXPECT_EQ(attacks[0].target, Common::UnitId{901});
        EXPECT_EQ(attacks[0].skill, Common::SkillId{1}) << "사람이 고른 공격 기술";

        // 죽으면 부활을 기다린다.
        BotTest::Deliver(*_connects[0], session, Common::Z2CAttackNotify{.attacker = Common::UnitId{901}, .target = Common::UnitId{42},
                                                                          .skill = Common::SkillId{1}, .damage = 150, .targetHp = 0, .zoneId = Common::ZoneId{1}});
        Tick();
        EXPECT_EQ(Manager().FindAgent("user42")->GetState(), Common::EBotState::Dead);
    }

    TEST_F(BotManagerTest, ShutdownFinishesEveryBot)
    {
        _config.devBots.count = 1;
        OpenWorldLink();
        BotTest::Deliver(_worldLinkHandler, _worldLink, OfflineStart(42));
        Tick();
        Tick();
        ASSERT_EQ(_connects.size(), 2u);
        Manager().Shutdown();
        Tick();
        EXPECT_EQ(_connects.size(), 2u);
    }
}
