#pragma once

#include <cstddef>
#include <cstdint>

// 클라이언트도 쓰는 상한은 Shared/Schema/limit.yml → Gen/Limit.h, 우편 제목·본문 상한은 info.yml 의 MailInfo,
// 우편함 통 수·묶음 개수 등 운영 상한은 Zone 설정(zone.cfg, ZoneDef.h ZoneLimits)이다. 여기는 서버만 쓰는 상한.
#include "Server/Common/Gen/Info.h"
#include "Server/Common/Gen/Limit.h"

namespace Common
{
    // 가변 길이 본문은 받기 상한을 넘으면 받는 쪽 PacketBuffer 가 연결을 끊고, 서버 간 링크는 재연결이 없다 --
    // 한 사람의 긴 채팅 한 줄이 링크에 붙은 전원을 끊을 수 있다. 그래서 콘텐츠 예산은 설정이 아니라 상수
    // kMaxFrameBodyBytes 로 잡는다(설정은 이보다 작게 못 잡으므로 어느 설정에서도 안전). 실제 예산은 홉마다 붙는
    // 릴레이 봉투(kRelayEnvelopeBytes)만큼 더 작다.

    // 설정으로 올릴 수 있는 본문 상한의 끝. 거짓 길이 헤더 하나로 받기 버퍼가 자랄 수 있는 끝이기도 해서 끝없이 열어 두지 않는다.
    inline constexpr int64_t kMaxConfigBodyBytes = 64LL * 1024 * 1024;

    inline constexpr size_t kMaxMailInfoBytes = 8 + (2 + MailInfo::kMaxTitleBytes) + (2 + MailInfo::kMaxBodyBytes) + 8
        + 8;

    // kind(2) + 본문 길이(2) + New·Prev. 추가·삭제는 한쪽이 kEmpty 지만 타입이 보장하지 않아 둘 다 꽉 찬 값으로 잡는다.
    inline constexpr size_t kMaxMailTaskBytes = 2 + 2 + (kMaxMailInfoBytes * 2);

    // 서버가 스스로 만드는 일괄 변경(만료)은 이 수로 끊어 여러 틱에 나눈다. 안 끊으면 프레임 상한을 넘어 TaskWriteFailed 로
    // 롤백되고 같은 묶음이 매번 실패해 만료가 멈춘다. 512 는 스트림 머리·릴레이 봉투 몫.
    inline constexpr size_t kMaxMailTasksPerUnitOfWork = (kMaxFrameBodyBytes - 512) / kMaxMailTaskBytes;
    static_assert(kMaxMailTasksPerUnitOfWork >= 1);
}
