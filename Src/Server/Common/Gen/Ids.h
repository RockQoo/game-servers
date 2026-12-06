// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/ids.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstdint>

#include "Server/Core/Src/Base/StrongId.h"

namespace Common
{
    // 플레이어 계정. DB players.player_id
    using PlayerId = Core::StrongId<struct PlayerIdTag, int64_t>;

    // 우편 한 통. DB mails.mail_id (단독 PK)
    using MailId = Core::StrongId<struct MailIdTag, int64_t>;

    // 가방의 아이템 묶음(스택) 하나. DB items.item_id (단독 PK). **묶음이 처음 생길 때만** 발급하고,
    // 같은 종류를 더 주우면 그 묶음의 개수만 는다.
    using ItemId = Core::StrongId<struct ItemIdTag, int64_t>;

    // 존 안에서 움직이고 틱을 받는 것 하나. 플레이어는 자기 PlayerId 와 **같은 값**을 쓰고,
    // 나중에 몬스터가 붙으면 같은 공간에서 따로 발급한다 -- 한 컨테이너에 같이 들어가므로
    // 값이 겹치면 안 된다.
    using UnitId = Core::StrongId<struct UnitIdTag, int64_t>;

    // 존 번호. 1부터 시작하고 0은 "존 없음/미배정" 예약값이다.
    // **RUID가 아니다** -- 2x2 격자의 고정 번호라 사람이 정한다(ParseZoneList).
    using ZoneId = Core::StrongId<struct ZoneIdTag, uint32_t>;

    // 채널 번호. **같은 존 배치를 여러 벌 띄운 것 중 몇 번째인가**이고, 1부터 시작한다(0 = 미배정).
    // 특정 존에 사람이 몰릴 때 부하를 나누려고 있다 -- Zone 프로세스 하나가 채널 하나를 맡고(--channel=N),
    // World 가 입장·존 이동 때 인원을 보고 채널을 고른다. **클라이언트는 채널을 모른다.**
    using ChannelId = Core::StrongId<struct ChannelIdTag, uint16_t>;

    // 기술 번호. Shared/Data/skills.csv 의 id 열(1~254)이고 공격 요청(C2ZAttack)·결과 통지에 1바이트로 실린다. 서버·클라이언트·봇이
    // 같은 csv 를 읽는다. 255 는 몬스터 기본 공격 예약값이다(Common::kMonsterAttackSkill, 수치는 monsters.csv 줄).
    using SkillId = Core::StrongId<struct SkillIdTag, uint8_t>;
}
