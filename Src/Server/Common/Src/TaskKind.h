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
    // taskKind = 상위 8비트 카테고리 | 하위 8비트 세부 동작. 읽는 쪽이 switch(CategoryOf) -> switch(ETaskType) 2단으로 가른다
    // (World 는 카테고리로 캐시를, Zone 롤백은 카테고리로 콘텐츠 파일을 고른다).
    enum class ETaskCategory : uint8_t
    {
        None = 0,
        Mail = 1,
        Currency = 2,
        Item = 3,
        Level = 4,   // 레벨·경험치
    };

    // 세부 동작 enum 은 task.yml 값이 "카테고리 << 8 | 세부 동작"과 같은지 아래 static_assert 로 보는 데만 쓴다(코드는 ETaskType).
    // 0 은 비워 둔다: taskKind 0 이 무효 값이 되게.
    enum class EMailTask : uint8_t
    {
        Added = 1,
        Removed = 2,
    };

    // 어느 재화인지는 페이로드의 ECurrencyType 이라 종류가 늘어도 세부 동작은 하나다.
    enum class ECurrencyTask : uint8_t
    {
        Updated = 1,
    };

    // 새 묶음만 itemId(RUID)를 받고, 개수 변경은 그 id 를 가리킨다.
    enum class EItemTask : uint8_t
    {
        Added = 1,
        CountChanged = 2,
        Removed = 3,
    };

    // 레벨과 경험치는 한 쌍(LevelInfo)으로 덮는다: 따로 태스크를 두면 둘 사이의 시점이 갈린다.
    enum class ELevelTask : uint8_t
    {
        Updated = 1,
    };

    template <typename TSubTask>
        requires std::is_enum_v<TSubTask>
    [[nodiscard]] constexpr uint16_t MakeTaskKind(const ETaskCategory category, const TSubTask subTask) noexcept
    {
        return static_cast<uint16_t>((static_cast<uint16_t>(category) << 8)
                                     | static_cast<uint16_t>(static_cast<uint8_t>(subTask)));
    }

    // ETaskType(원본 Shared/Schema/task.yml)은 MakeTaskKind 결과와 같은 평면 값이다. 태스크를 늘리면 yml 값 + 아래 static_assert 한 줄.
    // 2단 인코딩을 없애지 않는 이유: World 는 카테고리만 보고 캐시를 고르고 모르는 카테고리를 통째로 건너뛴다.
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
    static_assert(IsTaskType(ETaskType::ItemDel, ETaskCategory::Item, EItemTask::Removed));
    static_assert(IsTaskType(ETaskType::LevelUpdate, ETaskCategory::Level, ELevelTask::Updated));

    [[nodiscard]] constexpr ETaskCategory CategoryOf(const uint16_t taskKind) noexcept
    {
        return static_cast<ETaskCategory>(static_cast<uint8_t>(taskKind >> 8));
    }

    // 쓰기가 실패하면(uint16 상한 초과) 잘린 바이트 대신 TaskWriteFailed. 로그는 부른 쪽(ZoneUnitOfWork)이 문맥과 함께 남기고 롤백한다.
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

    // 거절 이유는 PlayerInfo::VerifyUnitOfWork 의 Error 한 줄에 같이 싣는다: 여러 레인 로그가 섞여도 그 줄 하나로 가르게.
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

    // Verify 거절은 버그 신호라 그 Error 한 줄만으로 원인을 쫓게 New·Prev·캐시 값을 싣는다(캐시마다 DescribeForLog).
    // 우편 제목·본문은 바이트 수와 짧은 해시만 싣는다(줄이 길어지지 않게, 원문을 남기지 않게).
    struct TaskVerifyValues
    {
        std::string next;
        std::string prev;
        std::string cached;

        // 고정 글은 여기 한 곳에만 둔다(로그 grep 이 글 하나로 찾게).
        // Unreadable = 캐시가 본문을 읽다 실패, NotApplicable = 값을 싣지 않는 거절(Malformed·UnknownKind).
        [[nodiscard]] static TaskVerifyValues Unreadable() { return {"읽기 실패", "읽기 실패", "읽기 실패"}; }
        [[nodiscard]] static TaskVerifyValues NotApplicable() { return {"-", "-", "-"}; }
    };

    // 캐시는 세부 종류로 분기한 뒤 읽으므로(하나뿐인 재화·레벨은 바로 읽음) KindMismatch 는 "그 캐시가 모르는 세부 종류"다.
    [[nodiscard]] constexpr ETaskVerifyResult ToVerifyResult(const ETaskReadError error) noexcept
    {
        return error == ETaskReadError::KindMismatch ? ETaskVerifyResult::UnknownKind : ETaskVerifyResult::Malformed;
    }

    // 캐시 Verify 의 틀: 본문을 읽고(실패면 ToVerifyResult) matches(New·Prev 쌍)가 거짓이면 Mismatch.
    template <typename TTask, typename TMatches>
        requires Core::IsPairedTask<TTask>
    [[nodiscard]] ETaskVerifyResult VerifyTask(const TaskRecord& record, TMatches&& matches)
    {
        const auto paired = ReadTask<TTask>(record);
        if (!paired)
        {
            return ToVerifyResult(paired.error());
        }
        return matches(*paired) ? ETaskVerifyResult::Ok : ETaskVerifyResult::Mismatch;
    }
}
