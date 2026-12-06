#pragma once

#include "Player/LevelSpec.h"
#include "Player/PlayerContents.h"
#include "Unit/CombatComponent.h"

#include "Server/Common/Src/LevelInfo.h"

class Zone;

// **경험치·레벨 콘텐츠**(LevelModel, Docs/levels.html). 콘텐츠 하나 = 파일 하나. 받는 클라이언트 패킷은 없다 --
// 경험치는 서버가 처치로 스스로 주는 것뿐이다.
//
// 길은 처치 즉시 아이템 지급과 같다: TICK(Resolve)이 처치자를 보고 EZoneMsg::KillLoot 에 경험치를 실어 처치자 BASIC 레인에 넘기고,
// 그 레인이 처치한 그 객체인지 확인한 뒤(ZoneProcessor::OnKillLoot) 여기를 부른다. 반사 처치·일반 처치 모두 같다.
class PlayerLevel final
{
public:
    PlayerLevel() = delete;

    // 입장 패킷의 레벨과 전역 레벨 표(levels.csv)로 레벨 칸을 채운다(AddModel).
    static void Init(Player& player, Common::W2ZEnterZone& packet);

    // 레벨 칸을 채우고 그 레벨을 전투 칸(최대 HP·둘레에 보이는 레벨)에 옮긴다 -- 전투 칸은 Player 생성자가 직업 HP·시작 레벨로 세워 둔 것이라
    // 가득 찬 새 최대 HP 가 된다. Init 이 부르고, 전역 표 없이 자기 표로 세우는 테스트도 부른다(Tests/TestPlayer.h). **AddUnit 전에만.**
    static void AddModel(Player& player, const Common::LevelInfo start, const std::span<const LevelSpec> table);

    // **그 사람의 BASIC 레인에서만**(레벨 모델은 BASIC 전용). 경험치를 작업 단위 하나(요청 번호 0)로 더하고, 레벨이 오르면 같은 작업 단위
    // 안에서 전투 칸(최대 HP·보이는 레벨)을 바꾼다 -- 예외로 되돌리면 Rollback 이 둘 다 되돌린다. 작업 단위가 커밋된 뒤(스코프를
    // 나온 뒤)에만 둘레에 Z2CLevelUpNotify 를 보낸다.
    //
    // 주지 않는 경우: exp 0 이하, 이미 최대 레벨, 존 이동 중(얼림 -- 줍기·즉시 지급과 같은 규칙, 그 경험치는 사라진다).
    // **쓰러져 있어도 준다** -- 룻은 바닥에 남아 일어나서 주울 수 있지만 경험치는 남길 곳이 없다. 쓰러진 채 레벨이 오르면 HP 는 0 그대로이고
    // 부활하면 새 최대 HP 로 찬다(CombatComponent::ApplyLevel).
    static void GrantKillExp(Player& player, Zone& zone, int32_t exp);

    // 지금 레벨을 전투 칸에 옮긴다(최대 HP = 직업 HP x hp_pct, 둘레에 보이는 레벨). **BASIC 레인**(레벨은 잠금 없이 읽고), 전투 칸 잠금 한 줄. healToFull 은 레벨 업(살아 있으면 가득), 아니면 되돌리기(넘치는 HP 만 자름) -- CombatComponent::ApplyLevel. 바꾼 뒤 HP 를 돌려준다.
    static CombatComponent::HpView ApplyLevelStats(Player& player, const bool healToFull);

    static void Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink);

    static void OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot);
};
