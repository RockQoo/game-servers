#pragma once

#include "Unit/Unit.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Task/UnitOfWork.h"
#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

// 존 로직에서 요청 하나(= 패킷 하나)를 처리하는 동안의 트랜잭션 경계.
// 여러 모델(우편/재화 등)의 변경을 모았다가 **스코프를 벗어나는 순간** 결말을 낸다:
//   성공 -> 태스크 전량이 World로(Z2WUnitOfWorkStream), 같은 태스크 목록이 그 클라이언트에게도
//           (Z2CTaskResult) 나간다. 클라이언트는 같은 태스크 목록을 자기 메모리에 적용하므로
//           서버와 상태가 어긋나지 않는다.
//   실패 -> 이미 반영된 메모리 변경을 역순으로 되돌리고, 클라이언트에는 에러 코드만 간다
//           (태스크를 바이트로 못 만든 것도, 보낼 프레임(태스크 기록·World 스트림·클라이언트 결과)을 만드는 중 예외가 나거나 링크
//           보내기 상한을 넘은 것도 실패다 -- TaskWriteFailed, MakeTaskRecords·MakeCommitBytes. 보내기 시작한 뒤의 예외는 되돌리지 않는다)
//           (요청 없이 서버가 연 작업 -- 요청 번호 0 -- 은 되돌리기만 하고 아무것도 보내지 않는다).
//
// **주인은 Unit 이고 포인터로 든다.** 되돌리는 방법을 아는 것은 모델을 가진 파생
// (Player)이라, 되돌릴 때 여기서 `_ownerUnit->RollbackUoW(*this)` 한 줄로 넘긴다 --
// 이 클래스가 "우편함이 있나 지갑이 있나"를 알 필요가 없어진다.
//
// **UoW 의 주인은 playerId 다.** 이 값은 직렬화돼 World 로 건너가고, World 는 그 값으로
// 자기 캐시를 찾고 자기 레인을 고른다 -- 그래서 존과 World 가 같은 주인을 쓴다. 세션 id 를
// 쓰면 재접속마다 주인이 바뀌어서, 같은 사람의 변경이 접속할 때마다 다른 레인으로 간다.
//
// **바이트로 바꾸는 일은 이 클래스에 없다.** Core::UnitOfWork 는 목록과 순서만 들고, 태스크 하나의 바이트는
// Core::PairedTask::Write(New 다음 Prev)가, 종류 번호를 붙인 기록(TaskRecord)은 Common::MakeTaskRecord 가 만든다.
// 이 클래스는 커밋 때 그 기록을 모아(MakeTaskRecords) 보내기만 한다 -- 그래서 종류마다의 분기가 어디에도 없다.
//
// 커밋이 소멸자인 이유와 final로 닫는 이유는 Core::UnitOfWork 주석 참고.
class ZoneUnitOfWork final : public Core::UnitOfWork
{
public:
    // 클라이언트 요청을 처리하는 경우. **패킷 구조체를 그대로 받는다** -- id를 손으로 옮겨
    // 적으면 다른 패킷의 id를 넣는 실수가 컴파일을 통과하는데, 타입에서 뽑으면 그럴 수 없다.
    // 값 자체는 쓰지 않고 타입만 본다.
    template <typename TPacket>
    ZoneUnitOfWork(const TPacket&, Unit* const ownerUnit)
        : Core::UnitOfWork(static_cast<uint64_t>(ownerUnit->GetUnitId().Value()), Core::Ruid::Create())
        , _requestPacketId(static_cast<uint16_t>(TPacket::kPacketId))
        , _ownerUnit(ownerUnit)
        , _contentLock(ownerUnit->LockContentShared())
        , _frozen(ownerUnit->IsCrossingZone())
        , _uncaughtAtStart(std::uncaught_exceptions())
    {
    }

    // 요청 없이 서버가 스스로 만든 변경(우편 만료 삭제 등). 결과 패킷의 requestPacketId
    // 자리에 0이 실려서, 클라이언트는 "내가 요청한 적 없는 변경 통지"로 구분한다. 실패(되돌림)는 알리지 않는다.
    explicit ZoneUnitOfWork(Unit* const ownerUnit);

    // 결말을 내는 자리. 예외를 밖으로 내보내면 프로세스가 즉시 종료되므로 noexcept +
    // 내부 try/catch로 막는다.
    ~ZoneUnitOfWork() noexcept;

    // 롤백하는 쪽(Unit::RollbackUoW)이 훑는다. **역순으로 돌 것** -- 나중에 일어난 변경부터
    // 되돌려야 중간 상태를 거치지 않는다.
    [[nodiscard]] const TaskList& GetTasks() const noexcept { return Tasks(); }

    // 존 이동이나 퇴장이 시작된 뒤라 변경하면 안 된다(Unit::LockContentShared 주석).
    // 요청 처리는 ZoneTransferInProgress 로 거절하고, 틱의 변경은 건너뛴다.
    [[nodiscard]] bool IsFrozen() const noexcept { return _frozen; }

    // 작업 단위가 **성공으로 끝났을 때만** 부를 일(소멸자가 성공 판정 뒤, 보내기 전에 부른다). 실패해 되돌리면 부르지 않는다.
    // 성공·실패가 소멸자에서야 정해지는 일(태스크 바이트 단계 실패)이 있어서, 성공에 묶인 정리는 호출부가 판정 전에 하지 않고 여기 맡긴다
    // -- 우편 만료의 "다시 시도 미루기"를 푸는 것(PlayerMail::Tick, 재리뷰 버그 2026-12-07).
    // **여러 개를 건 순서대로 부른다**(한 틱 작업 단위에 콘텐츠가 여럿이면 각자 건다. 재리뷰 2회 C1-02). 콜백마다 따로 예외를 잡아 Error 로그만
    // 남기므로, 하나가 던져도 뒤 콜백과 성공 커밋 보내기는 그대로 간다(재리뷰 2회 C1-01).
    // 콜백은 이 작업 단위의 소멸자 안에서 불린다 -- 콜백 안에서 OnCommitted 를 또 걸면 지금 걸린 것을 다 부른 뒤 이어서 부르고(재리뷰 3회 C1-04),
    // 그 밖의 일(태스크 추가·SetError)은 이미 판정이 끝나 아무 뜻이 없으니 하지 않는다.
    void OnCommitted(std::move_only_function<void()> onCommitted) { _onCommitted.push_back(std::move(onCommitted)); }

    // **테스트 전용 주입점.** 결말을 낼 때 예외가 날 수 있는 자리에서 부른다 -- 그 사이 예외(bad_alloc 등)가 나도
    // 롤백 경로를 타는지(판정 전), 어느 단계였는지 로그에 남는지(롤백 뒤) 보는 테스트(ZoneFlowTest)가 던지는 함수를 넣는다. 제품 코드는 건드리지 않는다(nullptr).
    // **다른 스레드(레인)를 시작하기 전, 한 스레드 테스트에서만 바꾼다**(Zone::Set*ForTest 와 같은 규칙). 모든 레인의 소멸자가
    // 잠금 없이 읽으므로 경합이 없게 원자 변수로 둔다(리뷰 C1-06, 2026-12-07).
    enum class EFaultPointForTest : uint8_t
    {
        BeforeMakeTaskRecords,   // MakeTaskRecords 맨 앞
        BeforeWorldStreamBytes,  // 태스크 기록을 다 만든 뒤, World 로 갈 봉투·프레임을 만들기 전
        BeforeTaskResultBytes,   // World 봉투를 만든 뒤, 클라이언트 결과 봉투를 만들기 전(재리뷰 C1-04)
        BeforeErrorResult,       // 실패로 되돌린 뒤, 클라이언트에 오류 결과를 보내기 전(재리뷰 C1-03, 단계 로그)
        BeforeSendFrames,        // 성공으로 정하고 OnCommitted 를 부른 뒤, 만든 두 프레임을 세션에 넘기기 전(재리뷰 2회 C1-04, 판정 뒤 단계)
    };
    static inline std::atomic<void (*)(EFaultPointForTest)> s_faultHookForTest{nullptr};

private:
    // 성공 판정 바로 앞에서 부른다(이미 실패면 되돌리므로 내보낼 것이 없다).
    // 태스크마다 {kind, payload(개수 + 바이트)} 하나(Common::TaskRecord). payload 앞에 길이가 있어서
    // 읽는 쪽이 그 kind를 아직 모르더라도(새 콘텐츠 태스크가 추가되기 전 빌드) 건너뛰고 다음으로 넘어갈 수 있다.
    // 하나라도 바이트로 못 만들면 Error 로그(UnitId·RequestId·TaskKind) 후 그 오류 코드 -- 소멸자가 그 코드로 롤백한다(3차 리뷰 C1-01).
    [[nodiscard]] std::expected<std::vector<Common::TaskRecord>, EErrorCode> MakeTaskRecords() const;

    // 성공일 때 보낼 바이트. 판정 앞에서 **프레임까지** 다 만들어 두고(만드는 중 예외·보내기 상한 초과 = 롤백), 판정 뒤에는
    // 세션에 한 번에 넘기기만 한다(리뷰 C1-03, 재리뷰 C1-01).
    struct CommitBytes
    {
        Core::Session::SPtr session;   // World 링크. 없으면(몬스터·끊김) 보낼 곳이 없어 frames 도 비어 있다.
        // 이어 붙인 두 프레임: Z2WPlayerStream(사람 단위 봉투 + Z2WUnitOfWorkStream) 다음 Z2WRelay(중계 봉투 + Z2CTaskResult,
        // 같은 태스크 목록). 한 덩어리라 Session::SendFrames 한 번(잠금 한 번)에 둘 다 들어가거나 둘 다 안 들어간다.
        std::vector<byte> frames;
    };

    // 태스크 기록으로 World 스트림과 클라이언트 결과 프레임을 그 링크의 보내기 상한으로 만든다(넘으면 CoreException).
    // World 링크가 없으면 아무것도 만들지 않는다.
    [[nodiscard]] CommitBytes MakeCommitBytes(std::vector<Common::TaskRecord>&& records) const;

    // 성공 판정 뒤 OnCommitted 콜백을 건 순서대로 부른다. 콜백의 예외는 하나씩 잡아 Error 로그만 남긴다(재리뷰 2회 C1-01).
    void RunOnCommitted() noexcept;

    // 테스트 주입점이 걸려 있으면 부른다(제품은 원자 변수 읽기 한 번).
    static void HitFaultPointForTest(EFaultPointForTest point);

    // 주인의 World 링크 세션. 주인이 없는 유닛(몬스터)이거나 끊겼으면 nullptr.
    [[nodiscard]] Core::Session::SPtr WorldSession() const;

    // 실패 결과(Z2CTaskResult, 에러 코드만 -- 되돌렸으므로 적용할 태스크가 없다)를 그 클라이언트에게 보낸다.
    void SendTaskError(const int32_t errorCode) const;

    uint16_t _requestPacketId;
    Unit* _ownerUnit;

    // 소멸자 본문(전송)이 끝난 뒤에 풀린다 -- 멤버는 소멸자 본문 다음에 파괴된다.
    std::shared_lock<std::shared_mutex> _contentLock;
    bool _frozen;

    // 만들 때 진행 중이던 예외 수. 소멸 때 이보다 많으면 요청 처리가 예외로 빠져나간 것이라 커밋하지 않고 되돌린다.
    int _uncaughtAtStart;

    // 성공 판정 뒤에 부를 일(OnCommitted), 건 순서대로. 대개 비었거나 하나다.
    std::vector<std::move_only_function<void()>> _onCommitted;
};
