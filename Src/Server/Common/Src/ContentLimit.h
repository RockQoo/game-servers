#pragma once

#include <cstddef>
#include <cstdint>

// 클라이언트도 쓰는 상한(kMaxChatBytes 채팅 한 줄, kMaxBagSlots 가방 칸 수)은 Shared/Schema/limit.yml 이 원본이고 Gen/Limit.h 로
// 생성된다. 고칠 때는 yml 을 고치고 Scripts/codegen.ps1 을 돌린 뒤 구현한다. 서버만 쓰는 상한은 아래 그대로 둔다.
#include "Server/Common/Gen/Limit.h"

namespace Common
{
    // 가변 길이 본문의 상한. **Zone/World/클라이언트가 함께 지켜야 하는 계약**이라 여기 있다.
    //
    // 왜 필요한가: 프레임 헤더의 bodySize가 uint16이고 받는 쪽 Core::PacketBuffer는
    // PacketHeader::MaxBodySize()(8192)를 넘는 본문을 만나면 **예외를 던지고 연결을 끊는다.**
    // 콘텐츠가 상한 없이 문자열을 이어 붙이면 그 연결이 죽고, 서버 간 링크(Gateway<->World,
    // Zone<->World)는 재연결이 없어서 그대로 끝난다. 즉 **한 사람의 긴 채팅 한 줄이 그 링크에
    // 붙은 전원을 끊을 수 있다** -- 실제로 재현해서 확인했다.
    //
    // 클라이언트 패킷은 홉을 지날 때마다 릴레이 봉투(Common::RelayEnvelope, 10바이트 --
    // 상수는 Packet/RelayEnvelope.h 의 kRelayEnvelopeBytes)에 한 번 더 감싸이므로, 콘텐츠가
    // 쓸 수 있는 실질 예산은 8192보다 그만큼 작다.

    // 우편 제목/본문(UTF-8 바이트). **Src/Server/Sql/mails.sql의 NVARCHAR(128)/(1024)와 짝이다.**
    // NVARCHAR는 바이트가 아니라 문자 수라, ASCII만 들어와도 넘지 않도록 **컬럼 크기를 그대로
    // 바이트 상한으로** 쓴다(한글이면 42자/341자가 되지만, 넘겨서 DB가 "String or binary data
    // would be truncated"로 실패하는 것보다 낫다).
    inline constexpr size_t kMaxMailTitleBytes = 128;
    inline constexpr size_t kMaxMailBodyBytes = 1024;

    // 우편함 한 개가 가질 수 있는 통 수. 이것만으로는 위 8192를 보장하지 못한다 --
    // 제목·본문이 길면 몇 통만으로도 넘는다. 그래서 World가 W2ZEnterZone 본문을 만들 때
    // **바이트 예산으로 한 번 더 잘라낸다**(BasicProcessor::SendEnterZone).
    inline constexpr size_t kMaxMailCount = 100;

    // 묶음 하나의 최대 개수. 묶음이 가득 차면 같은 종류라도 새 묶음(새 itemId)을 만든다(칸 수 kMaxBagSlots 는 Gen/Limit.h).
    inline constexpr int32_t kMaxItemStack = 999;

    // 우편 유효 기간(초). 클라이언트가 보낸 값을 그대로 현재 시각에 더하므로, 하한이 없으면
    // 0이나 음수로 "만들자마자 만료되는 우편"이, 상한이 없으면 int64 덧셈 오버플로가 생긴다.
    inline constexpr int64_t kMinMailDurationSec = 1;
    inline constexpr int64_t kMaxMailDurationSec = 365LL * 24 * 60 * 60;

    [[nodiscard]] constexpr bool IsValidMailDuration(const int64_t durationSec) noexcept
    {
        return durationSec >= kMinMailDurationSec && durationSec <= kMaxMailDurationSec;
    }

    // 우편 한 통(MailInfo)의 최대 와이어 바이트: mailId(8) + 제목(2+128) + 본문(2+1024) + sendUt(8) + endUt(8) = 1180.
    inline constexpr size_t kMaxMailInfoBytes = 8 + (2 + kMaxMailTitleBytes) + (2 + kMaxMailBodyBytes) + 8 + 8;

    // 우편 태스크 하나(TaskRecord)가 UnitOfWork 스트림에서 차지하는 최대 바이트: kind(2) + 본문 길이(2) + 본문.
    // 본문은 모든 태스크가 같은 모양 = MailInfo New + Prev 두 개(Core::PairedTask, task.yml)다. 추가·삭제는 한쪽이 빈 값(kEmpty)이지만
    // 타입이 그걸 보장하지는 않으므로 상한은 둘 다 꽉 찬 값으로 잡는다: 2 + 2 + 1180 * 2 = 2364.
    inline constexpr size_t kMaxMailTaskBytes = 2 + 2 + (kMaxMailInfoBytes * 2);

    // **UnitOfWork 하나에 담는 우편 태스크의 최대 통 수.** 서버가 스스로 만드는 일괄 변경
    // (만료)은 이 수로 끊어 여러 틱에 나눈다. 끊지 않으면 상한을 넘는 통부터 8192를 넘어 World 보고와
    // 클라이언트 통지가 버려지고, 존 메모리에서만 지워진 채 상태가 갈린다.
    // 스트림 머리와 릴레이 봉투 몫으로 512바이트를 남긴다: (8192 - 512) / 2364 = 3.
    inline constexpr size_t kMaxMailTasksPerUnitOfWork = (8192 - 512) / kMaxMailTaskBytes;
    static_assert(kMaxMailTasksPerUnitOfWork >= 1);
}
