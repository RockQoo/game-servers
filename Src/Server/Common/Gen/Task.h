// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/task.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstdint>

#include "Server/Common/Gen/Info.h"
#include "Server/Core/Src/Task/PairedTask.h"

namespace Common
{
    // UnitOfWork 태스크 하나를 가리키는 **평면 값**(와이어에 그대로 실린다). 상위 8비트 = 콘텐츠 카테고리(ETaskCategory),
    // 하위 8비트 = 그 안의 세부 동작(EMailTask 등). 카테고리·세부 동작 enum 과 MakeTaskKind 는 Src/Server/Common/Src/TaskKind.h 에
    // 있고, 거기 static_assert 가 아래 값이 MakeTaskKind(카테고리, 세부 동작)과 같은지 본다.
    // 본문은 종류마다 payload 구조체 New + Prev(Shared/Schema/task.yml 머리말). C# 은 TaskKinds 의 ushort 상수와 TryRead<이름> 이다.
    enum class ETaskType : uint16_t
    {
        None = 0x0000,
        // 우편 추가(Mail, Added). New = 들어온 우편, Prev = 빈 값
        MailAdd = 0x0101,
        // 우편 삭제(Mail, Removed). New = 빈 값, Prev = 지워진 우편 전체(되돌리기·클라이언트가 mailId 를 본다)
        MailDel = 0x0102,
        // 재화 갱신(Currency, Updated). New·Prev = 같은 종류의 새·이전 잔액
        CurrencyUpdate = 0x0201,
        // 새 묶음(Item, Added) -- itemId 는 묶음이 처음 생길 때만 발급한다. New = 새 묶음 전체, Prev = 빈 값
        ItemAdd = 0x0301,
        // 묶음 개수 변경(Item, CountChanged). New·Prev = 같은 묶음(itemId·종류)의 새·이전 개수
        ItemCount = 0x0302,
        // 묶음 삭제(Item, Removed) -- 다 팔거나 다 먹어 개수가 0 이 됐다. New = 빈 값, Prev = 지워진 묶음 전체(되돌리기가 itemId 까지 그대로 되살린다)
        ItemDel = 0x0303,
        // 레벨·경험치 갱신(Level, Updated). New·Prev = 새·이전 레벨·경험치
        LevelUpdate = 0x0401,
    };

    // ETaskType 종류마다 태스크 타입 하나. 본문은 모두 같은 모양 = payload 구조체 New + Prev(Core::PairedTask, 짝은 타입이 강제한다).
    // 기록은 UnitOfWork::AddTask<타입>(next, prev), 읽기는 Common::ReadTask<타입>(record). 없던 쪽(추가의 Prev, 삭제의 New)은 구조체의 kEmpty.
    using MailAddTask = Core::PairedTask<MailInfo, ETaskType::MailAdd>;
    using MailDelTask = Core::PairedTask<MailInfo, ETaskType::MailDel>;
    using CurrencyUpdateTask = Core::PairedTask<CurrencyInfo, ETaskType::CurrencyUpdate>;
    using ItemAddTask = Core::PairedTask<ItemInfo, ETaskType::ItemAdd>;
    using ItemCountTask = Core::PairedTask<ItemInfo, ETaskType::ItemCount>;
    using ItemDelTask = Core::PairedTask<ItemInfo, ETaskType::ItemDel>;
    using LevelUpdateTask = Core::PairedTask<LevelInfo, ETaskType::LevelUpdate>;
}
