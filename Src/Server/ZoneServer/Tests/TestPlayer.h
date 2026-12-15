#pragma once

#include "TestClasses.h"

#include "Player/BagModel.h"
#include "Player/CurrencyModel.h"
#include "Player/LevelModel.h"
#include "Player/MailModel.h"
#include "Player/Player.h"
#include "Player/PlayerBag.h"
#include "Player/PlayerCurrency.h"
#include "Player/PlayerLevel.h"
#include "Player/PlayerMail.h"

#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

// 존 입장 처리(ZoneProcessor::HandleEnterZone)와 같은 모양으로 Player 를 세운다. 레벨만 테스트 표(kTestLevels)로 넣는다:
// 테스트마다 전역 GameData 를 다른 표로 바꿔 끼우기 때문이다. 콘텐츠(모델 칸)를 늘리면 여기에도 한 줄(PlayerContents.cpp 와 같은 차례).
namespace TestSupport
{
    struct PlayerStart
    {
        Common::LevelInfo level = Common::kStartLevel;
        std::vector<Common::CurrencyInfo> currencies;
        std::vector<Common::ItemInfo> items;
        std::vector<Common::MailInfo> mails;
    };

    [[nodiscard]] inline Player::SPtr MakePlayer(Core::SessionHolder& worldLink, const Core::SessionId clientSessionId,
                                                 const Common::PlayerId playerId, const Common::ZoneId zoneId,
                                                 const float x, const float y, const ClassSpec& classSpec,
                                                 PlayerStart start = {})
    {
        auto player = std::make_shared<Player>(worldLink, ClientRoute{.clientSessionId = clientSessionId}, playerId,
                                               zoneId, x, y, classSpec);
        Common::W2ZEnterZone packet{
            .level = start.level,
            .mails = std::move(start.mails),
            .currencies = std::move(start.currencies),
            .items = std::move(start.items),
        };
        PlayerMail::Init(*player, packet);
        PlayerCurrency::Init(*player, packet);
        PlayerBag::Init(*player, packet);
        PlayerLevel::AddModel(*player, packet.level, kTestLevels);
        return player;
    }

    // 이미 찼으면 AddModel 이 던져 false, 비어 있었으면 채우고 true.
    template <PlayerModelType T, typename... Args>
    [[nodiscard]] bool RefillsEmptyModel(Player& player, Args&&... args)
    {
        try
        {
            player.AddModel<T>(std::forward<Args>(args)...);
            return true;
        }
        catch (const std::logic_error&)
        {
            return false;
        }
    }

    // 빈 칸은 이 함수가 채워 버리므로 검사가 끝난 Player 에만 쓴다. 모델을 늘리면 여기에도 한 줄(아래 static_assert 가 빠짐을 잡는다).
    [[nodiscard]] inline int32_t CountEmptyModels(Player& player)
    {
        static_assert(IsEachSlotCoveredOnce<EPlayerModel, MailModel, CurrencyModel, BagModel, LevelModel>());
        return int32_t{RefillsEmptyModel<MailModel>(player, std::vector<Common::MailInfo>{})}
            + int32_t{RefillsEmptyModel<CurrencyModel>(player, std::vector<Common::CurrencyInfo>{})}
            + int32_t{RefillsEmptyModel<BagModel>(player, std::vector<Common::ItemInfo>{})}
            + int32_t{RefillsEmptyModel<LevelModel>(player, Common::kStartLevel,
                                                    std::span<const LevelSpec>{kTestLevels})};
    }
}
