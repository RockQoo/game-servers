#pragma once

#include <cstdint>
#include <expected>
#include <string_view>
#include <type_traits>
#include <utility>

#include "Server/Common/Gen/Task.h"   // ETaskType, 태스크 타입(MailAddTask 등), TaskRecord(Gen/Info.h)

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

    // 태스크 하나 → 와이어 기록(kind + 본문). ZoneUnitOfWork 가 성공한 작업 단위에서 부르고, 테스트도 존과 같은 바이트를 이것으로 만든다.
    [[nodiscard]] inline TaskRecord MakeTaskRecord(const Core::ITask& task)
    {
        Core::ByteWriter writer;
        task.Write(writer);
        if (!writer.IsValid())
        {
            // 문자열이 uint16 상한을 넘었다(ToBytes 와 같은 처리). 잘린 본문 대신 빈 본문을 실어 World ReadTask 가 Malformed 로 거절하게 한다.
            LOG.Error(ELogCategory::Zone, "태스크 본문 직렬화 실패(길이·개수 상한 초과)")
                .KV("TaskKind", task.Kind());
            return TaskRecord{.kind = task.Kind(), .payload = {}};
        }
        return TaskRecord{.kind = task.Kind(), .payload = writer.TakeBuffer()};
    }

    enum class ETaskReadError : uint8_t
    {
        KindMismatch,    // record.kind 가 TTask 의 종류가 아니다(부른 쪽이 분기를 잘못했다)
        Malformed,       // 바이트가 모자라거나 거짓 길이다
        TrailingBytes,   // 두 값을 다 읽고도 바이트가 남는다(쓰는 쪽과 모양이 다르다)
    };

    // 읽기 실패를 이유와 함께 남긴다. World 캐시 Verify 는 bool 만 돌려주므로, 스트림을 버린 Error 줄 바로 앞에 이 줄이 있으면
    // 본문 모양 문제(빌드 불일치)이고 없으면 Prev 가 캐시와 다른 것(상태 갈림)이다(재리뷰 C1-04).
    [[nodiscard]] inline std::unexpected<ETaskReadError> TaskReadFailed(const TaskRecord& record, const ETaskReadError error,
                                                                        const std::string_view reason)
    {
        LOG.Warning(ELogCategory::Db, "태스크 본문 읽기 실패")
            .KV("TaskKind", record.kind).KV("PayloadBytes", record.payload.size()).KV("Reason", reason);
        return std::unexpected(error);
    }

    // 태스크 하나의 New·Prev. 실패면 이유(로그도 남긴다). 남는 바이트도 실패다 -- 본문 모양은 양쪽이 같은 타입으로 정하므로 남는다면 어긋난 것이다.
    template <typename TTask>
        requires Core::IsPairedTask<TTask>
    [[nodiscard]] std::expected<Core::Paired<typename TTask::ValueType>, ETaskReadError> ReadTask(const TaskRecord& record)
    {
        if (record.kind != TTask::kTaskKind)
        {
            return TaskReadFailed(record, ETaskReadError::KindMismatch, "KindMismatch");
        }

        Core::ByteReader reader(record.payload);
        typename TTask::ValueType next{};
        typename TTask::ValueType prev{};
        reader >> next >> prev;
        if (!reader.IsValid())
        {
            return TaskReadFailed(record, ETaskReadError::Malformed, "Malformed");
        }

        if (reader.ReadPos() != reader.Size())
        {
            return TaskReadFailed(record, ETaskReadError::TrailingBytes, "TrailingBytes");
        }

        return Core::Paired<typename TTask::ValueType>(std::move(next), std::move(prev));
    }
}
