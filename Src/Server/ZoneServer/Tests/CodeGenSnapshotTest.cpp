#include <gtest/gtest.h>

#include <type_traits>
#include <utility>

#include "Server/Common/Src/CharacterClass.h"
#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Gen/Item.h"
#include "Server/Common/Gen/Error.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/TaskKind.h"
#include "App/ZoneDef.h"
#include "Zone/AoiGrid.h"

// 아래 값은 CodeGen 전 손 헤더에서 옮겨 적은 것이다. yml 을 고쳐 값·밑 타입이 바뀌면 와이어·DB 에 실린 옛 값과 어긋나므로
// 빌드가 멈춘다(일부러 바꾼 것이면 여기도 같이 고친다). C# 쪽은 ClientTests CodeGenSnapshotTests.cs.
namespace
{
    template <typename TEnum, typename TUnderlying>
    constexpr bool kUnderlyingIs = std::is_same_v<std::underlying_type_t<TEnum>, TUnderlying>;

    // 와이어에 실리는 열거형의 밑 타입(= 바이트 수)
    static_assert(kUnderlyingIs<Common::PacketId, uint16_t>);
    static_assert(kUnderlyingIs<Common::EErrorCode, int32_t>);
    static_assert(kUnderlyingIs<Common::ETaskType, uint16_t>);
    static_assert(kUnderlyingIs<Common::ECurrencyType, uint8_t>);
    static_assert(kUnderlyingIs<Common::EItemType, uint8_t>);
    static_assert(kUnderlyingIs<Common::ECharacterClass, uint8_t>);
    static_assert(kUnderlyingIs<Common::EUnitKind, uint8_t>);
    static_assert(kUnderlyingIs<Common::ESkillShape, uint8_t>);
    static_assert(kUnderlyingIs<Common::ESkillEffect, uint8_t>);
    static_assert(kUnderlyingIs<Common::ESkillOrigin, uint8_t>);
    static_assert(kUnderlyingIs<Common::EAttackReject, uint8_t>);
    static_assert(kUnderlyingIs<Common::ESkillPhase, uint8_t>);
    static_assert(kUnderlyingIs<Common::ESkillMove, uint8_t>);

    template <typename TEnum>
    constexpr auto U(const TEnum value) noexcept { return std::to_underlying(value); }

    static_assert(U(PacketId::C2ZEcho) == 1 && U(PacketId::C2ZChat) == 2 && U(PacketId::C2ZMove) == 3
                  && U(PacketId::C2ZMailAdd) == 4);
    static_assert(U(PacketId::C2ZMailDel) == 5 && U(PacketId::C2ZMailBuy) == 6 && U(PacketId::C2ZAttack) == 7
                  && U(PacketId::C2ZPickup) == 8);
    static_assert(U(PacketId::Z2CEcho) == 1001 && U(PacketId::Z2CChatNotify) == 1002
                  && U(PacketId::Z2CMoveNotify) == 1003);
    static_assert(U(PacketId::Z2CEnterZoneNotify) == 1004 && U(PacketId::Z2CTaskResult) == 1007
                  && U(PacketId::Z2CUnitAppear) == 1008);
    static_assert(U(PacketId::Z2CUnitDisappear) == 1009 && U(PacketId::Z2CAttackNotify) == 1010
                  && U(PacketId::Z2CAttackRejected) == 1011);
    static_assert(U(PacketId::Z2CRespawnNotify) == 1012 && U(PacketId::Z2CPlayerSnapshot) == 1013
                  && U(PacketId::Z2CSkillNotify) == 1014);
    static_assert(U(PacketId::Z2CLevelUpNotify) == 1015 && U(PacketId::Z2CMoveCorrect) == 1016);
    static_assert(U(PacketId::C2WLogin) == 2001 && U(PacketId::C2WPing) == 2002 && U(PacketId::W2CLogin) == 3002);
    static_assert(U(PacketId::G2WClientConnected) == 4001 && U(PacketId::G2WClientDisconnected) == 4002);
    static_assert(U(PacketId::W2GRelay) == 5001 && U(PacketId::W2GDisconnectClient) == 5002);
    static_assert(U(PacketId::W2ZEnterZone) == 6001 && U(PacketId::W2ZLeaveZone) == 6002
                  && U(PacketId::W2ZRelay) == 6003);
    static_assert(U(PacketId::W2ZPlayerStream) == 6004 && U(PacketId::W2ZGhostSync) == 6005);
    static_assert(U(PacketId::Z2WZoneRegister) == 7001 && U(PacketId::Z2WRelay) == 7002
                  && U(PacketId::Z2WZoneTransfer) == 7003);
    static_assert(U(PacketId::Z2WUnitOfWorkStream) == 7004 && U(PacketId::Z2WLeaveZoneDone) == 7005
                  && U(PacketId::Z2WPlayerStream) == 7007);
    static_assert(U(PacketId::Z2WGhostSync) == 7008);

    static_assert(U(EErrorCode::Success) == 0 && U(EErrorCode::InvalidPayload) == 1
                  && U(EErrorCode::RequestAborted) == 2 && U(EErrorCode::TaskWriteFailed) == 3);
    static_assert(U(EErrorCode::MailNotFound) == 100 && U(EErrorCode::MailAlreadyExists) == 101);
    static_assert(U(EErrorCode::MailBoxFull) == 103 && U(EErrorCode::MailTextTooLong) == 104
                  && U(EErrorCode::MailInvalidDuration) == 105);
    static_assert(U(EErrorCode::MailPriceMismatch) == 106 && U(EErrorCode::MailInvalidText) == 107);
    static_assert(U(EErrorCode::NotEnoughCurrency) == 200 && U(EErrorCode::UnknownCurrencyType) == 201
                  && U(EErrorCode::InvalidCurrencyAmount) == 202 && U(EErrorCode::CurrencyOverflow) == 203);
    static_assert(U(EErrorCode::LoginInvalidInput) == 300 && U(EErrorCode::LoginWrongPassword) == 301
                  && U(EErrorCode::LoginDbFailure) == 302);
    static_assert(U(EErrorCode::LoginAlreadyAuthenticated) == 303 && U(EErrorCode::LoginNoZoneAvailable) == 304
                  && U(EErrorCode::LoginInProgress) == 305);
    static_assert(U(EErrorCode::LoginPreviousSessionClosing) == 306 && U(EErrorCode::LoginClassRequired) == 307);
    static_assert(U(EErrorCode::BagFull) == 400 && U(EErrorCode::ItemNotFound) == 401
                  && U(EErrorCode::UnknownItemType) == 402 && U(EErrorCode::InvalidItemCount) == 403);
    static_assert(U(EErrorCode::LootNotFound) == 500 && U(EErrorCode::LootTooFar) == 501
                  && U(EErrorCode::LootAlreadyTaken) == 502);
    static_assert(U(EErrorCode::ZoneTransferInProgress) == 503 && U(EErrorCode::LootPickerDead) == 504);
    static_assert(U(EErrorCode::InvalidExpAmount) == 600);

    using Common::ETaskType;
    static_assert(U(ETaskType::None) == 0 && U(ETaskType::MailAdd) == 0x0101 && U(ETaskType::MailDel) == 0x0102);
    static_assert(U(ETaskType::CurrencyUpdate) == 0x0201 && U(ETaskType::ItemAdd) == 0x0301
                  && U(ETaskType::ItemCount) == 0x0302);
    static_assert(U(ETaskType::LevelUpdate) == 0x0401);

    static_assert(U(ECurrencyType::None) == 0 && U(ECurrencyType::Gold) == 1);
    static_assert(U(Common::EItemType::None) == 0 && U(Common::EItemType::Material) == 1
                  && U(Common::EItemType::Potion) == 2);
    static_assert(U(Common::ECharacterClass::None) == 0 && U(Common::ECharacterClass::Knight) == 1
                  && U(Common::ECharacterClass::Mage) == 2 && U(Common::ECharacterClass::Archer) == 3);

    using namespace Common;
    static_assert(U(EUnitKind::Player) == 0 && U(EUnitKind::Monster) == 1 && U(EUnitKind::Loot) == 2);
    static_assert(U(ESkillShape::Single) == 0 && U(ESkillShape::Circle) == 1 && U(ESkillShape::Fan) == 2
                  && U(ESkillShape::Line) == 3 && U(ESkillShape::Self) == 4 && U(ESkillShape::Chain) == 5);
    static_assert(U(ESkillMove::None) == 0 && U(ESkillMove::Lunge) == 1 && U(ESkillMove::Charge) == 2
                  && U(ESkillMove::Blink) == 3);
    static_assert(U(ESkillEffect::None) == 0 && U(ESkillEffect::ReflectKill) == 1);
    static_assert(U(ESkillOrigin::Self) == 0 && U(ESkillOrigin::Target) == 1);
    static_assert(U(EAttackReject::UnknownSkill) == 1 && U(EAttackReject::AttackerDead) == 2
                  && U(EAttackReject::NoTarget) == 3);
    static_assert(U(EAttackReject::TargetDead) == 4 && U(EAttackReject::OutOfRange) == 5
                  && U(EAttackReject::Cooldown) == 6 && U(EAttackReject::Casting) == 7);
    static_assert(U(EAttackReject::NotEnoughMp) == 8 && U(EAttackReject::BadAim) == 9);
    static_assert(U(ESkillPhase::CastStart) == 0 && U(ESkillPhase::CastCancel) == 1 && U(ESkillPhase::Launch) == 2
                  && U(ESkillPhase::EffectStart) == 3 && U(ESkillPhase::Swing) == 4 && U(ESkillPhase::Move) == 5);

    static_assert(std::is_same_v<decltype(kMaxChatBytes), const size_t> && kMaxChatBytes == 256);
    static_assert(std::is_same_v<decltype(kMaxBagSlots), const size_t> && kMaxBagSlots == 20);
    static_assert(std::is_same_v<decltype(kMaxClassSkills), const size_t> && kMaxClassSkills == 12);
    static_assert(std::is_same_v<decltype(kMaxClassBasicSkills), const size_t> && kMaxClassBasicSkills == 3);
    static_assert(kChainStepMs == 100 && kChainDamageFalloff == 0.8f && kLungeContactDistance == 5.0f);
    static_assert(std::is_same_v<decltype(kMonsterAttackSkill), const SkillId> && kMonsterAttackSkill == SkillId{255});
    static_assert(kPickupRange == 3.0f && kMaxPlayerMoveSpeed == 30.0f && kGhostRangeSlack == 3.0f
                  && kCastMoveTolerance == 0.25f);
    static_assert(kClientLagSlack == 30.0f * 0.05f);
    static_assert(kMaxPlayerAttackRange == 25.0f - 3.0f - 30.0f * 0.05f && kMaxPlayerAttackRange == 20.5f);
    static_assert(std::is_same_v<decltype(AoiGrid::kCellSize), const float> && AoiGrid::kCellSize == 25.0f);
    // 손에 남은 상수(옮기지 않음)도 그대로
    static_assert(kPlayerRespawnMs == 3000);
    // info.yml 로 옮긴 우편 상한
    static_assert(MailInfo::kMaxTitleBytes == 128 && MailInfo::kMaxBodyBytes == 1024 && kMaxMailInfoBytes == 1180);
    // zone.cfg 로 옮긴 상한의 기본값(설정이 없을 때·테스트)이 옮기기 전 상수와 같다.
    static_assert(ZoneLimits{}.maxMoveStep == 100.0f && ZoneLimits{}.maxMailCount == 100
                  && ZoneLimits{}.maxItemStack == 999);
    static_assert(ZoneLimits{}.mailDurationMinSec == 1 && ZoneLimits{}.mailDurationMaxSec == 365LL * 24 * 60 * 60);
}

TEST(CodeGenSnapshotTest, GeneratedValuesMatchHandWrittenOnes)
{
    // 검사는 위 static_assert 가 컴파일 때 끝냈다. 실행 목록에 남기려는 자리다.
    EXPECT_EQ(Common::DirectionOf(PacketId::Z2CLevelUpNotify), Common::EPacketDirection::Z2C);
    EXPECT_TRUE(Common::IsClientPacket(std::to_underlying(PacketId::C2WLogin)));
    // 서버 → 클라이언트 대역은 클라이언트가 보내지 않는다
    EXPECT_FALSE(Common::IsClientPacket(std::to_underlying(PacketId::W2CLogin)));
    EXPECT_FALSE(Common::IsClientPacket(std::to_underlying(PacketId::G2WClientConnected)));
}
