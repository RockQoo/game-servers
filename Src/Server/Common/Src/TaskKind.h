#pragma once

#include <cstdint>
#include <expected>
#include <string_view>
#include <type_traits>
#include <utility>

#include "Server/Common/Gen/Task.h"   // ETaskType, 태스크 타입(MailAddTask 등), TaskRecord(Gen/Info.h)
#include "Server/Common/Gen/Error.h"   // MakeTaskRecord 실패 코드(TaskWriteFailed)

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
        // 레벨·경험치
        Level = 4,
    };

    inline constexpr int32_t kTaskCategoryShift = 8;

    [[nodiscard]] constexpr uint16_t MakeTaskKind(const ETaskCategory category, const uint8_t subTask) noexcept
    {
        return static_cast<uint16_t>((static_cast<uint16_t>(category) << kTaskCategoryShift) | subTask);
    }

    [[nodiscard]] constexpr ETaskCategory CategoryOf(const uint16_t taskKind) noexcept
    {
        return static_cast<ETaskCategory>(static_cast<uint8_t>(taskKind >> kTaskCategoryShift));
    }

    // ETaskType(원본 Shared/Schema/task.yml)은 카테고리마다 대역 하나라 대역 밖 값은 codegen 이 멈춘다. 여기는 대역과 카테고리 번호의 짝만 본다.
    // 2단 인코딩을 없애지 않는 이유: World 는 카테고리만 보고 캐시를 고르고 모르는 카테고리를 통째로 건너뛴다.
    static_assert(static_cast<uint16_t>(ETaskType::None) == 0);
    static_assert(CategoryOf(std::to_underlying(ETaskType::MailAdd)) == ETaskCategory::Mail);
    static_assert(CategoryOf(std::to_underlying(ETaskType::CurrencyUpdate)) == ETaskCategory::Currency);
    static_assert(CategoryOf(std::to_underlying(ETaskType::ItemAdd)) == ETaskCategory::Item);
    static_assert(CategoryOf(std::to_underlying(ETaskType::LevelUpdate)) == ETaskCategory::Level);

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
        // record.kind 가 TTask 의 종류가 아니다(부른 쪽이 분기를 잘못했다)
        KindMismatch,
        // 바이트가 모자라거나 거짓 길이다
        Malformed,
        // 두 값을 다 읽고도 바이트가 남는다(쓰는 쪽과 모양이 다르다)
        TrailingBytes,
    };

    // 로그는 남기지 않는다: 부른 쪽(World 캐시 Verify)이 이유를 ETaskVerifyResult 로 올리고 PlayerInfo 가 Error 한 줄에 싣는다.
    template <typename TTask>
        requires Core::IsPairedTask<TTask>
    [[nodiscard]] std::expected<Core::Paired<typename TTask::ValueType>, ETaskReadError> ReadTask(
        const TaskRecord& record)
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

    // 거절 이유는 PlayerInfo::IsUnitOfWorkValid 의 Error 한 줄에 같이 싣는다: 여러 레인 로그가 섞여도 그 줄 하나로 가르게.
    enum class ETaskVerifyResult : uint8_t
    {
        Ok,
        // 본문을 못 읽었다(모자람·거짓 길이·남는 바이트) -- 쓰는 쪽과 빌드가 다르다
        Malformed,
        // 이 빌드가 모르는 카테고리·세부 종류 -- 빌드가 다르다
        UnknownKind,
        // 본문은 읽혔는데 New·Prev 가 캐시와 어긋난다 -- 존과 World 상태가 갈렸다
        Mismatch,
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
