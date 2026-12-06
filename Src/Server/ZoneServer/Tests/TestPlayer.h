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

// 테스트가 존 입장 처리 없이 Player 를 세우는 길. 입장 처리(ZoneProcessor::HandleEnterZone)와 같은 모양이다: 공통 값으로 Player 를 만들고
// 콘텐츠마다 Init 으로 모델 칸을 채운다. 레벨만 전역 GameData 대신 테스트 표(kTestLevels)로 넣는다(PlayerLevel::AddModel) -- 테스트마다
// 전역 GameData 를 다른 표로 바꿔 끼우기 때문이다. **콘텐츠(모델 칸)를 늘리면 여기에도 한 줄**(PlayerContents.cpp 목록과 같은 차례).
namespace TestSupport
{
    // 입장 패킷이 실어 오는 콘텐츠의 시작 상태. 기본은 레벨 1·경험치 0, 나머지 비어 있음.
    struct PlayerStart
    {
        Common::LevelInfo level = Common::kStartLevel;
        std::vector<Common::CurrencyInfo> currencies;
        std::vector<Common::ItemInfo> items;
        std::vector<Common::MailInfo> mails;
    };

    [[nodiscard]] inline std::shared_ptr<Player> MakePlayer(Core::SessionHolder& worldLink, const Core::SessionId clientSessionId,
                                                            const Common::PlayerId playerId, const Common::ZoneId zoneId,
                                                            const float x, const float y, const ClassSpec& classSpec,
                                                            PlayerStart start = {})
    {
        auto player = std::make_shared<Player>(worldLink, clientSessionId, playerId, zoneId, x, y, classSpec);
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

    // 그 칸을 다시 채워 본다. 이미 찼으면 AddModel 이 던지고(false), 비어 있었으면 채워진다(true).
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

    // 비어 있던 모델 칸 수(0 이어야 입장 처리가 칸을 다 채운 것이다, 리뷰 C1-06). **빈 칸은 이 함수가 채워 버리므로 검사가 끝난 Player 에만.**
    // 목록은 아래 static_assert 가 칸 전부와 맞는지 본다 -- 모델을 늘리면 여기에도 한 줄.
    [[nodiscard]] inline int32_t CountEmptyModels(Player& player)
    {
        static_assert(CoversEachPlayerModelSlotOnce<MailModel, CurrencyModel, BagModel, LevelModel>());
        return int32_t{RefillsEmptyModel<MailModel>(player, std::vector<Common::MailInfo>{})}
            + int32_t{RefillsEmptyModel<CurrencyModel>(player, std::vector<Common::CurrencyInfo>{})}
            + int32_t{RefillsEmptyModel<BagModel>(player, std::vector<Common::ItemInfo>{})}
            + int32_t{RefillsEmptyModel<LevelModel>(player, Common::kStartLevel, std::span<const LevelSpec>{kTestLevels})};
    }
}
