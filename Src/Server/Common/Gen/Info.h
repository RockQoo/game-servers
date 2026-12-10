// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/info.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Server/Common/Gen/Ids.h"
#include "Server/Common/Gen/Item.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

namespace Common
{
    // 우편 한 통. **World와 Zone이 같은 타입을 쓴다.**
    //
    // 예전에는 World가 `World::MailInfo`, Zone이 `Mail::Info`로 따로 선언하고 "필드는 같지만
    // 하는 일이 달라 일부러 나눴다"는 주석을 달아뒀었다. 그런데 이 값은 DB에서 읽어 World가
    // 캐시하고, W2ZEnterZone에 실려 Zone으로 가고, UnitOfWork 스트림으로 다시 World에 돌아온다
    // -- **세 경로가 같은 필드를 같은 순서로 읽고 쓴다.** 선언이 둘이면 한쪽에 필드를 추가했을
    // 때 다른 쪽이 조용히 어긋나고, 그게 와이어에서 드러난다.
    //
    // 나눠야 할 것은 **데이터가 아니라 행위**다. Zone의 Mail::Model(추가/삭제/만료/롤백)과
    // World의 캐시는 여전히 별개 클래스이고, 공유하는 것은 이 구조체 하나뿐이다.
    // 기본 생성 = "값 없음"(IsValid false). 같은 값이 kEmpty 이고, 태스크의 없던 쪽(우편 추가의 Prev, 삭제의 New)에 넣는다(task.yml).
    struct MailInfo
    {
        // 제목 상한(UTF-8 바이트). **Src/Server/Sql/mails.sql 의 NVARCHAR(128)과 짝이다.** NVARCHAR 는 바이트가 아니라 글자 수라
        // ASCII 만 들어와도 넘지 않게 컬럼 크기를 그대로 바이트 상한으로 쓴다(한글이면 42자). 넘겨서 DB 가 "String or binary data
        // would be truncated"로 실패하는 것보다 낫다. Zone 이 우편을 넣기 전에 본다(PlayerMail, MailTextTooLong).
        static constexpr size_t kMaxTitleBytes = 128;
        // 본문 상한(UTF-8 바이트). mails.sql 의 NVARCHAR(1024)와 짝이다(한글이면 341자, 제목과 같은 이유).
        static constexpr size_t kMaxBodyBytes = 1024;
        // 빈 값(기본 초기화). 태스크 본문의 없던 쪽(추가의 Prev, 삭제의 New)에 넣는다 -- "없었다"도 상태다.
        static const MailInfo kEmpty;

        // **전역 유일한 RUID다.** 예전에는 우편함마다 1부터 세는 지역 카운터였는데, 그러면
        // 플레이어끼리 같은 값이 나오고 프로세스를 넘는 핸드오프에서 1부터 다시 시작한다 --
        // DB의 mail_id가 단독 PK(Src/Server/Sql/mails.sql)라 그대로는 쓸 수 없었다.
        MailId mailId{};
        std::string title{};
        std::string body{};
        // 보낸 시각(유닉스 초)
        int64_t sendUt{};
        // 만료 시각(유닉스 초)
        int64_t endUt{};

        SERIALIZE_FIELDS(mailId, title, body, sendUt, endUt)

        [[nodiscard]] constexpr bool operator==(const MailInfo&) const noexcept = default;

        // 기본 생성 = "값 없음"(mailId 가 0).
        [[nodiscard]] bool IsValid() const noexcept { return mailId.IsValid(); }
    };

    inline const MailInfo MailInfo::kEmpty{};

    // 재화 하나의 잔액. **World와 Zone이 같은 타입을 쓴다**(MailInfo와 같은 근거).
    //
    // 이 빌드가 모르는 종류가 와이어로 올 수 있지만, `enum class ... : uint8_t`는 밑바탕
    // 타입이 고정이라 열거자에 없는 값을 담아도 정의된 동작이다. 그래서 정수로 받을 이유가
    // 없고, 모르는 종류를 걸러내는 건 의미를 아는 곳(Currency::Model 생성자)에서 한다 --
    // 모르는 종류 하나 때문에 입장을 막지 않는다.
    // 종류(1바이트) + 잔액(8바이트). 메모리에는 사이에 빈틈이 있어 필드마다 쓴다.
    struct CurrencyInfo
    {
        static constexpr size_t kWireBytes = 9;   // 와이어 고정 크기(생성기 계산)

        ECurrencyType type{};
        int64_t amount{};

        SERIALIZE_FIELDS(type, amount)
    };

    // 가방의 아이템 묶음(스택) 하나. **World와 Zone이 같은 타입을 쓴다**(MailInfo와 같은 근거) --
    // DB에서 읽어 World가 캐시하고, W2ZEnterZone에 실려 Zone으로 가고, UnitOfWork 스트림으로 돌아온다.
    //
    // itemId 는 묶음이 **처음 생길 때만** 발급하는 RUID 다. 같은 종류를 더 주우면 count 만 는다.
    // 기본 생성 = "값 없음". 같은 값이 kEmpty 이고, 새 묶음 태스크의 Prev 자리("그 묶음이 없었다")에 쓴다(task.yml).
    struct ItemInfo
    {
        static constexpr size_t kWireBytes = 14;   // 와이어 고정 크기(생성기 계산)
        // 빈 값(기본 초기화). 태스크 본문의 없던 쪽(추가의 Prev, 삭제의 New)에 넣는다 -- "없었다"도 상태다.
        static const ItemInfo kEmpty;

        ItemId itemId{};
        // 아이템 번호(Shared/Data/items.csv 의 id). 예전 이름은 itemType(EItemType)이었다: EItemType 이 아이템 분류로 바뀌어
        // 이 칸은 더 이상 종류 enum 이 아니라 표의 번호다. 와이어(uint16)와 DB items.item_type 값(깃털 1·털가죽 2·발톱 3)은 그대로다
        uint16_t templateId{};
        int32_t count{};

        SERIALIZE_FIELDS(itemId, templateId, count)

        // 기본 생성 = "값 없음"(itemId 가 0).
        [[nodiscard]] bool IsValid() const noexcept { return itemId.IsValid(); }
    };

    inline const ItemInfo ItemInfo::kEmpty{};

    // 플레이어 한 명의 레벨과 경험치(Docs/levels.html). **World 와 Zone 이 같은 타입을 쓴다**(CurrencyInfo 와 같은 근거) --
    // DB(players.level·exp) → World LevelCache → W2ZEnterZone → Zone LevelModel → 태스크(LevelUpdate) → World·클라이언트.
    //
    // 수치(다음 레벨까지 필요한 양, HP·피해 백분율)는 코드가 아니라 levels.csv 에 있다. World 는 표를 읽지 않으므로 값을 판정하지 않고
    // 존이 정한 결과를 거울처럼 들고 있는다(이전 값이 캐시와 같은지만 본다, LevelCache::Verify).
    // 레벨(1바이트) + 경험치(4바이트) = 5바이트.
    struct LevelInfo
    {
        static constexpr size_t kWireBytes = 5;   // 와이어 고정 크기(생성기 계산)

        // 1 부터. 상한은 Shared/Data/levels.csv 의 마지막 줄(exp_to_next 0)이 정하고 코드 상한은 uint8_t(255)다
        uint8_t level{1};
        // **이 레벨 안에서** 모은 양(레벨이 오르면 넘친 만큼만 남는다). 최대 레벨이면 0 에 멈춘다
        int32_t exp{};

        SERIALIZE_FIELDS(level, exp)

        [[nodiscard]] constexpr bool operator==(const LevelInfo&) const noexcept = default;
    };

    // UnitOfWork 태스크 하나. `kind` 의 뜻은 Common::ETaskType(task.yml)이 정하고, `payload` 의 내용은 그 kind 가
    // 정한다 -- 패킷은 해석하지 않는다. payload 앞에 길이가 붙어서, 모르는 kind 는 읽는 쪽이 건너뛸 수 있다.
    // World 로 가는 Z2WUnitOfWorkStream 과 클라이언트로 가는 Z2CTaskResult 가 같은 목록을 싣는다.
    struct TaskRecord
    {
        uint16_t kind{};
        std::vector<std::byte> payload{};

        SERIALIZE_FIELDS(kind, payload)
    };
}
