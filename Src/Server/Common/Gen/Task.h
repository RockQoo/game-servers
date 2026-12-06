// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/task.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstdint>

namespace Common
{
    // UnitOfWork 태스크 하나를 가리키는 **평면 값**(와이어에 그대로 실린다). 상위 8비트 = 콘텐츠 카테고리(ETaskCategory),
    // 하위 8비트 = 그 안의 세부 동작(EMailTask 등). 카테고리·세부 동작 enum 과 MakeTaskKind 는 Src/Server/Common/Src/TaskKind.h 에
    // 있고, 거기 static_assert 가 아래 값이 MakeTaskKind(카테고리, 세부 동작)과 같은지 본다.
    // C# 은 TaskKinds 의 ushort 상수다(본문 해석 함수는 Protocol.cs 의 TaskKinds).
    enum class ETaskType : uint16_t
    {
        None = 0x0000,
        // 우편 추가(Mail, Added)
        MailAdd = 0x0101,
        // 우편 삭제(Mail, Removed)
        MailDel = 0x0102,
        // 재화 갱신(Currency, Updated)
        CurrencyUpdate = 0x0201,
        // 새 묶음(Item, Added) -- itemId 는 묶음이 처음 생길 때만 발급한다
        ItemAdd = 0x0301,
        // 묶음 개수 변경(Item, CountChanged)
        ItemCount = 0x0302,
        // 레벨·경험치 갱신(Level, Updated)
        LevelUpdate = 0x0401,
    };
}
