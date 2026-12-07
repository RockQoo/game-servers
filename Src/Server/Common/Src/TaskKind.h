#pragma once

#include <cstdint>
#include <expected>
#include <string_view>
#include <type_traits>
#include <utility>

#include "Server/Common/Gen/Task.h"   // ETaskType, 태스크 타입(MailAddTask 등), TaskRecord(Gen/Info.h)
#include "Server/Common/Src/ErrorCode.h"   // MakeTaskRecord 실패 코드(TaskWriteFailed)

namespace Common
{
    // Core::UnitOfWork::AddTask 로 기록되는 태스크의 taskKind 인코딩 규약.
    // 상위 8비트 = 콘텐츠 카테고리, 하위 8비트 = 그 안의 세부 동작.
    //
    // 패킷 id처럼 번호 대역을 자르지 않는 이유: 패킷은 헤더에 id 하나만 실려서 "어느 링크에서
    // 온 값인지"를 값 자체로 판정해야 하지만, 태스크는 이미 어느 UnitOfWork 스트림인지 확정된
    // 뒤에 읽으므로 그럴 필요가 없다. 대신 카테고리를 명시적으로 들고 있으면 읽는 쪽이
    // switch(카테고리 CategoryOf) -> switch(ETaskType) 2단 분기를 쓸 수 있다.
    //
    // 이 2단 분기는 같은 모양으로 세 곳에서 재사용된다:
    //   1) World  : 카테고리로 어느 캐시(SP 묶음)인지, 그 캐시가 ETaskType 으로 INSERT/DELETE를 고른다
    //   2) Zone   : 롤백 시 카테고리로 어느 콘텐츠 파일인지, 그 파일이 ETaskType 으로 역연산을 고른다
    //   3) 클라이언트 : 내려받은 태스크를 자기 메모리에 그대로 적용한다
    enum class ETaskCategory : uint8_t
    {
        None = 0,
        Mail = 1,
        Currency = 2,
        Item = 3,
        Level = 4,   // 레벨·경험치(Docs/levels.html)
    };

    // 세부 동작은 카테고리마다 따로 센다(카테고리가 다르면 값이 겹쳐도 무방하다). 코드에서 쓰는 이름은 ETaskType 이고,
    // 이 enum 들은 task.yml 의 값이 "카테고리 << 8 | 세부 동작"과 같은지 아래 static_assert 로 보는 데 쓴다.
    // 0은 "세부 동작 없음"으로 비워둬서 taskKind 0 전체가 유효하지 않은 값이 되게 한다.
    enum class EMailTask : uint8_t
    {
        Added = 1,
        Removed = 2,
    };

    // 재화는 추가/삭제가 아니라 값 갱신 하나뿐이다 -- 어느 재화인지는 페이로드에
    // ECurrencyType으로 실린다(종류가 늘어도 세부 동작은 그대로 하나다).
    enum class ECurrencyTask : uint8_t
    {
        Updated = 1,
    };

    // 아이템은 겹쳐 쌓이므로 **묶음이 새로 생기는 것**과 **있는 묶음의 개수가 바뀌는 것**이 다르다.
    // 새 묶음만 itemId(RUID)를 받고, 개수 변경은 그 id 를 가리킨다.
    enum class EItemTask : uint8_t
    {
        Added = 1,
        CountChanged = 2,
    };

    // 레벨·경험치도 재화처럼 "새 값으로 덮는다" 하나뿐이다 -- 레벨과 경험치는 한 쌍(LevelInfo)으로 같이 바뀐다(레벨이 오르면 경험치가
    // 넘친 만큼으로 줄어든다). 따로 태스크를 두면 둘 사이의 시점이 갈린다.
    enum class ELevelTask : uint8_t
    {
        Updated = 1,
    };

    // 카테고리별 세부 동작 enum이 전부 다른 타입이라 템플릿으로 받는다 -- 호출부에서
    // static_cast를 반복하지 않으려는 것이고, is_enum 제약으로 엉뚱한 정수가 섞여 드는 건 막는다.
    template <typename TSubTask>
        requires std::is_enum_v<TSubTask>
    [[nodiscard]] constexpr uint16_t MakeTaskKind(const ETaskCategory category, const TSubTask subTask) noexcept
    {
        return static_cast<uint16_t>((static_cast<uint16_t>(category) << 8)
                                     | static_cast<uint16_t>(static_cast<uint8_t>(subTask)));
    }

    // 태스크 하나를 가리키는 **평면 값** ETaskType 은 Shared/Schema/task.yml 이 원본이고 Gen/Task.h 로 생성된다(클라이언트 C# 의
    // TaskKinds 상수도 같은 원본). MakeTaskKind 의 결과와 같은 값이라 와이어에 그대로 실리고, 읽는 쪽은 2단 분기 대신 이 enum
    // 하나로 switch 할 수 있다. yml 에는 16진 값으로 적고, 아래 static_assert 가 "카테고리 << 8 | 세부 동작"과 같은지 본다 --
    // 태스크를 늘리면 yml 값 + 여기 한 줄을 같이 적는다.
    //
    // 2단 인코딩(카테고리 + 세부 동작)을 없애지 않는 이유: World 는 카테고리만 보고 어느 SP
    // 묶음인지 고르는 자리가 있고, 모르는 카테고리를 통째로 건너뛰는 것도 그 층에서 한다.
    // ETaskType 은 "그 값 전체를 아는 쪽"이 쓰는 이름표다.
    template <typename TSubTask>
    [[nodiscard]] constexpr bool IsTaskType(const ETaskType type, const ETaskCategory category, const TSubTask subTask) noexcept
    {
        return static_cast<uint16_t>(type) == MakeTaskKind(category, subTask);
    }
    static_assert(static_cast<uint16_t>(ETaskType::None) == 0);
    static_assert(IsTaskType(ETaskType::MailAdd, ETaskCategory::Mail, EMailTask::Added));
    static_assert(IsTaskType(ETaskType::MailDel, ETaskCategory::Mail, EMailTask::Removed));
    static_assert(IsTaskType(ETaskType::CurrencyUpdate, ETaskCategory::Currency, ECurrencyTask::Updated));
    static_assert(IsTaskType(ETaskType::ItemAdd, ETaskCategory::Item, EItemTask::Added));
    static_assert(IsTaskType(ETaskType::ItemCount, ETaskCategory::Item, EItemTask::CountChanged));
    static_assert(IsTaskType(ETaskType::LevelUpdate, ETaskCategory::Level, ELevelTask::Updated));

    [[nodiscard]] constexpr ETaskCategory CategoryOf(const uint16_t taskKind) noexcept
    {
        return static_cast<ETaskCategory>(static_cast<uint8_t>(taskKind >> 8));
    }

    // ---- 태스크 본문 쓰기·읽기 ----
    //
    // 태스크 타입(MailAddTask 등)은 Gen/Task.h 가 task.yml 의 payload 로 만든 Core::PairedTask 별칭이다. 본문은 모두 같은 모양
    // (payload 구조체 New + Prev)이라 쓰기도 읽기도 하나다: 쓰기는 PairedTask::Write, 읽기는 같은 TTask::ValueType 두 개.

    // 태스크 하나 → 와이어 기록(kind + 본문). ZoneUnitOfWork 가 성공 판정 전에 부르고, 테스트도 존과 같은 바이트를 이것으로 만든다.
    // 쓰기가 실패하면(문자열·목록이 uint16 상한을 넘음) 잘린 바이트를 내지 않고 TaskWriteFailed 를 돌려준다 -- 부른 쪽(ZoneUnitOfWork)이
    // 작업 단위 문맥(UnitId·RequestId)과 함께 로그를 남기고 작업 단위 전체를 롤백한다(3차 리뷰 C1-01·C1-03).
    [[nodiscard]] inline std::expected<TaskRecord, EErrorCode> MakeTaskRecord(const Core::ITask& task)
    {
        Core::ByteWriter writer;
        task.Write(writer);
        if (!writer.IsValid())
        {
            return std::unexpected(EErrorCode::TaskWriteFailed);
        }
        return TaskRecord{.kind = task.Kind(), .payload = writer.TakeBuffer()};
    }

    enum class ETaskReadError : uint8_t
    {
        KindMismatch,    // record.kind 가 TTask 의 종류가 아니다(부른 쪽이 분기를 잘못했다)
        Malformed,       // 바이트가 모자라거나 거짓 길이다
        TrailingBytes,   // 두 값을 다 읽고도 바이트가 남는다(쓰는 쪽과 모양이 다르다)
    };

    // 태스크 하나의 New·Prev. 실패면 이유. 남는 바이트도 실패다 -- 본문 모양은 양쪽이 같은 타입으로 정하므로 남는다면 어긋난 것이다.
    // 로그는 남기지 않는다: 부른 쪽(World 캐시 Verify)이 이유를 ETaskVerifyResult 로 올리고 PlayerInfo 가 Error 한 줄에 싣는다.
    template <typename TTask>
        requires Core::IsPairedTask<TTask>
    [[nodiscard]] std::expected<Core::Paired<typename TTask::ValueType>, ETaskReadError> ReadTask(const TaskRecord& record)
    {
        if (record.kind != TTask::kTaskKind)
        {
            return std::unexpected(ETaskReadError::KindMismatch);
        }

        Core::ByteReader reader(record.payload);
        typename TTask::ValueType next{};
        typename TTask::ValueType prev{};
        reader >> next >> prev;
        if (!reader.IsValid())
        {
            return std::unexpected(ETaskReadError::Malformed);
        }

        if (reader.ReadPos() != reader.Size())
        {
            return std::unexpected(ETaskReadError::TrailingBytes);
        }

        return Core::Paired<typename TTask::ValueType>(std::move(next), std::move(prev));
    }

    // World 캐시 Verify 의 결과. 거절이면 PlayerInfo::VerifyUnitOfWork 가 스트림을 버리는 Error 한 줄에 Reason 으로 남긴다(3차 리뷰 C1-02)
    // -- 원인을 다른 줄에서 찾지 않는다(여러 레인의 로그가 섞여도 그 줄 하나로 가른다).
    enum class ETaskVerifyResult : uint8_t
    {
        Ok,
        Malformed,     // 본문을 못 읽었다(모자람·거짓 길이·남는 바이트) -- 쓰는 쪽과 빌드가 다르다
        UnknownKind,   // 이 빌드가 모르는 카테고리·세부 종류 -- 빌드가 다르다
        Mismatch,      // 본문은 읽혔는데 New·Prev 가 캐시와 어긋난다 -- 존과 World 상태가 갈렸다
    };

    [[nodiscard]] constexpr std::string_view ToString(const ETaskVerifyResult result) noexcept
    {
        switch (result)
        {
        case ETaskVerifyResult::Ok:          return "Ok";
        case ETaskVerifyResult::Malformed:   return "Malformed";
        case ETaskVerifyResult::UnknownKind: return "UnknownKind";
        case ETaskVerifyResult::Mismatch:    return "Mismatch";
        }
        return "Unknown";
    }

    // World 캐시 Verify 가 Mismatch 로 거절한 태스크의 값(로그용 글). **World Verify 거절은 일어나면 안 되는 일(버그 신호)** 이라
    // 그 Error 한 줄만으로 원인을 쫓을 수 있게 태스크 New·Prev 와 캐시의 같은 자리 값을 같이 싣는다(리뷰 C1-02, 2026-12-07).
    // 캐시마다 DescribeForLog 가 만든다. 우편 제목·본문은 글 대신 바이트 수와 짧은 해시만 싣는다(로그 한 줄이 길어지지 않게, 원문을 남기지 않게).
    struct TaskVerifyValues
    {
        std::string next;
        std::string prev;
        std::string cached;

        // 값 자리의 고정 글은 여기 한 곳에만 둔다(로그 grep 이 글 하나로 찾게, 리뷰 C1-08 2026-12-07).
        // 본문을 못 읽음(캐시가 읽다 실패) / 값을 싣지 않는 거절(Malformed·UnknownKind, 모르는 카테고리).
        [[nodiscard]] static TaskVerifyValues Unreadable() { return {"읽기 실패", "읽기 실패", "읽기 실패"}; }
        [[nodiscard]] static TaskVerifyValues NotApplicable() { return {"-", "-", "-"}; }
    };

    // ReadTask 실패 → Verify 결과. 캐시는 세부 종류로 분기한 뒤 읽으므로 KindMismatch 는 "그 캐시가 모르는 세부 종류"다
    // (세부 종류가 하나뿐인 재화·레벨 캐시는 분기 없이 바로 읽는다).
    [[nodiscard]] constexpr ETaskVerifyResult ToVerifyResult(const ETaskReadError error) noexcept
    {
        return error == ETaskReadError::KindMismatch ? ETaskVerifyResult::UnknownKind : ETaskVerifyResult::Malformed;
    }
}
