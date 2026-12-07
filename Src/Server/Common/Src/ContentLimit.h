#pragma once

#include <cstddef>
#include <cstdint>

// 클라이언트도 쓰는 상한(kMaxClientSendBodyBytes·kMaxFrameBodyBytes 프레임 본문, kMaxChatBytes 채팅 한 줄, kMaxBagSlots 가방 칸 수)은 Shared/Schema/limit.yml 이 원본이고 Gen/Limit.h 로
// 생성된다. 고칠 때는 yml 을 고치고 Scripts/codegen.ps1 을 돌린 뒤 구현한다. 서버만 쓰는 상한은 아래 그대로 둔다.
// 우편 제목·본문 바이트 상한은 Shared/Schema/info.yml 의 MailInfo(Gen/Info.h, Common::MailInfo::kMaxTitleBytes·kMaxBodyBytes),
// 우편함 통 수·묶음 개수·우편 유효 기간·이동 거리 상한은 Zone 설정(Src/Server/Config/zone.cfg, ZoneServer App/ZoneDef.h ZoneLimits)이다.
#include "Server/Common/Gen/Info.h"
#include "Server/Common/Gen/Limit.h"

namespace Common
{
    // 가변 길이 본문의 상한. **Zone/World/클라이언트가 함께 지켜야 하는 계약**이라 여기 있다.
    //
    // 왜 필요한가: 받는 쪽 Core::PacketBuffer는 그 연결의 받기 상한(Core::PacketLimits::maxReceiveBody --
    // 서버끼리·서버->클라이언트는 설정 packet.max_body_bytes, 최소 kMaxFrameBodyBytes = 1MB)을 넘는 본문을 만나면
    // **예외를 던지고 연결을 끊는다.** 콘텐츠가 상한 없이 문자열을 이어 붙이면 그 연결이 죽고, 서버 간 링크(Gateway<->World,
    // Zone<->World)는 재연결이 없어서 그대로 끝난다. 즉 **한 사람의 긴 채팅 한 줄이 그 링크에
    // 붙은 전원을 끊을 수 있다** -- 실제로 재현해서 확인했다(본문 상한이 8192 이던 때).
    //
    // 콘텐츠의 바이트 예산은 설정값이 아니라 컴파일 시간 상수 kMaxFrameBodyBytes 로 잡는다. 설정은 그 값보다 작게 잡을 수 없으므로
    // (ConfigFile::GetInt64 최소) 상수 안에 든 본문은 어느 설정에서도 받는 쪽이 끊지 않는다.
    //
    // 클라이언트 패킷은 홉을 지날 때마다 릴레이 봉투(Common::RelayEnvelope, 10바이트 --
    // 상수는 Packet/RelayEnvelope.h 의 kRelayEnvelopeBytes)에 한 번 더 감싸이므로, 콘텐츠가
    // 쓸 수 있는 실질 예산은 kMaxFrameBodyBytes 보다 그만큼 작다.

    // 설정(packet.max_body_bytes·packet.max_client_body_bytes)으로 올릴 수 있는 본문 상한의 끝(64MB). 하한은 위 상수(kMaxFrameBodyBytes·
    // kMaxClientSendBodyBytes)다. 받기 상한은 거짓 길이 헤더 하나로 버퍼가 얼마나 자랄 수 있는지의 끝이기도 해서 끝없이 열어 두지 않는다.
    inline constexpr int64_t kMaxConfigBodyBytes = 64LL * 1024 * 1024;

    // 우편 한 통(MailInfo)의 최대 와이어 바이트: mailId(8) + 제목(2+128) + 본문(2+1024) + sendUt(8) + endUt(8) = 1180.
    inline constexpr size_t kMaxMailInfoBytes = 8 + (2 + MailInfo::kMaxTitleBytes) + (2 + MailInfo::kMaxBodyBytes) + 8 + 8;

    // 우편 태스크 하나(TaskRecord)가 UnitOfWork 스트림에서 차지하는 최대 바이트: kind(2) + 본문 길이(2) + 본문.
    // 본문은 모든 태스크가 같은 모양 = MailInfo New + Prev 두 개(Core::PairedTask, task.yml)다. 추가·삭제는 한쪽이 빈 값(kEmpty)이지만
    // 타입이 그걸 보장하지는 않으므로 상한은 둘 다 꽉 찬 값으로 잡는다: 2 + 2 + 1180 * 2 = 2364.
    inline constexpr size_t kMaxMailTaskBytes = 2 + 2 + (kMaxMailInfoBytes * 2);

    // **UnitOfWork 하나에 담는 우편 태스크의 최대 통 수.** 서버가 스스로 만드는 일괄 변경
    // (만료)은 이 수로 끊어 여러 틱에 나눈다. 끊지 않으면 상한을 넘는 통부터 프레임 본문 상한(kMaxFrameBodyBytes)을 넘어 작업 단위가
    // 롤백되고(TaskWriteFailed, ZoneUnitOfWork 가 판정 앞에서 프레임을 만든다), 같은 묶음이 매번 실패해 만료가 진행되지 않는다.
    // 스트림 머리와 릴레이 봉투 몫으로 512바이트를 남긴다: (1048576 - 512) / 2364 = 443.
    inline constexpr size_t kMaxMailTasksPerUnitOfWork = (kMaxFrameBodyBytes - 512) / kMaxMailTaskBytes;
    static_assert(kMaxMailTasksPerUnitOfWork >= 1);
}
