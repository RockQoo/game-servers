#pragma once

#include "Unit/Unit.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Task/UnitOfWork.h"
#include "Server/Common/Gen/Error.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

// 요청 하나의 변경을 모아 스코프를 벗어날 때 결말을 낸다: 성공이면 같은 태스크 목록을 World 와 클라이언트에 보내 셋이 어긋나지 않고,
// 실패면 역순으로 되돌리고 오류 코드만 보낸다(바이트·프레임을 못 만들거나 보내기 상한을 넘어도 실패, 요청 번호 0 은 아무것도 안 보냄).
// 주인은 playerId(= 플레이어 unitId)다: World 가 그 값으로 캐시와 레인을 고르므로 세션 id 면 재접속마다 레인이 바뀐다.
// 되돌리기는 모델을 가진 주인(_ownerUnit->RollbackUoW)이 해 이 클래스는 콘텐츠를 모른다.
// 커밋이 소멸자인 이유와 final로 닫는 이유는 Core::UnitOfWork 주석 참고.
class ZoneUnitOfWork final : public Core::UnitOfWork
{
public:
    // 패킷 id 를 손으로 넘기지 않고 타입에서 뽑는다(다른 패킷 id 를 넣는 실수가 컴파일되지 않게). 값은 쓰지 않는다.
    template <typename TPacket>
    ZoneUnitOfWork(const TPacket&, Unit* const ownerUnit)
        : Core::UnitOfWork(static_cast<uint64_t>(ownerUnit->GetUnitId().Value()), Core::Ruid::Create())
        , _requestPacketId(static_cast<uint16_t>(TPacket::kPacketId))
        , _ownerUnit(ownerUnit)
        , _contentLock(ownerUnit->LockContentShared())
        , _isFrozen(ownerUnit->IsCrossingZone())
        , _uncaughtAtStart(std::uncaught_exceptions())
    {
    }

    // 요청 없이 서버가 연 변경(우편 만료 등). 요청 번호 0 으로 클라이언트가 "요청한 적 없는 통지"로 구분한다. 실패는 알리지 않는다.
    explicit ZoneUnitOfWork(Unit* const ownerUnit);

    // 예외가 밖으로 나가면 프로세스가 끝나므로 noexcept + 안에서 잡는다.
    ~ZoneUnitOfWork() noexcept;

    // 롤백하는 쪽은 역순으로 돈다: 나중 변경부터 되돌려야 중간 상태를 거치지 않는다.
    [[nodiscard]] const TaskList& GetTasks() const noexcept { return Tasks(); }

    // 존 이동이나 퇴장이 시작된 뒤라 변경하면 안 된다(Unit::LockContentShared 주석).
    // 요청 처리는 ZoneTransferInProgress 로 거절하고, 틱의 변경은 건너뛴다.
    [[nodiscard]] bool IsFrozen() const noexcept { return _isFrozen; }

    // 성공이 소멸자에서야 정해지므로(태스크 바이트 단계 실패) 성공에 묶인 정리는 판정 전에 하지 말고 여기 건다(예: PlayerMail::Tick 의 미루기 풀기).
    // 건 순서대로, 콜백마다 예외를 따로 삼켜(Error 로그) 뒤 콜백·커밋 보내기는 간다. 소멸자 안에서 불리므로 콜백이 다시 건 것은 이어서 부르고,
    // 매번 자기를 다시 거는 콜백은 끝나지 않으니 두지 않는다. 태스크 추가·SetError 는 판정 뒤라 뜻이 없다.
    void OnCommitted(std::move_only_function<void()> onCommitted)
    {
        _onCommittedHandlers.push_back(std::move(onCommitted));
    }

    // 롤백한 뒤(모델 되돌리기 다음, 오류 결과 전) 건 순서대로 부른다: 모델 밖에서 미리 바꾼 표시(룻의 MarkTaken 등)를 되돌리려고 둔다.
    // 예외는 콜백마다 삼킨다(Error 로그). 커밋되면 부르지 않는다.
    void OnRolledBack(std::move_only_function<void()> onRolledBack)
    {
        _onRolledBackHandlers.push_back(std::move(onRolledBack));
    }

    // 결말이 다 나간 뒤(성공이면 World 스트림·Z2CTaskResult 를 넘긴 뒤, 실패면 오류 결과 뒤) 최종 오류 코드(성공 0)로 한 번 부른다.
    // 성공으로 정한 뒤 보내기 전에 던졌으면 TaskSendFailed 다(태스크 결과가 안 갔다).
    // 요청의 결과 패킷(Z2CNpcShopBuyResult 등)을 Z2CTaskResult 뒤에 보내려고 둔다 -- 결과를 받은 클라이언트가 바뀐 가방을 이미 갖고 있게.
    // 하나만 건다(다시 걸면 앞 것을 바꾼다). 예외는 삼키고 Error 로그.
    void OnFinished(std::move_only_function<void(int32_t)> onFinished) { _onFinished = std::move(onFinished); }

    // 테스트 전용 예외 주입점(제품은 nullptr). 레인을 시작하기 전 한 스레드 테스트에서만 바꾼다(Zone::Set*ForTest 와 같은 규칙).
    // 원자값인 이유: 모든 레인의 소멸자가 잠금 없이 읽는다.
    enum class EFaultPointForTest : uint8_t
    {
        BeforeMakeTaskRecords,
        BeforeWorldStreamBytes,
        BeforeTaskResultBytes,
        // 되돌린 뒤 오류 결과를 보내기 전(롤백 중 단계)
        BeforeErrorResult,
        // 성공 판정·OnCommitted 뒤 프레임을 넘기기 전(판정 뒤 단계)
        BeforeSendFrames,
    };
    static inline std::atomic<void (*)(EFaultPointForTest)> s_faultHookForTest{nullptr};

private:
    // payload 앞에 길이가 있어 읽는 쪽이 모르는 kind(새 태스크 추가 전 빌드)도 건너뛸 수 있다.
    // 하나라도 못 만들면 그 오류 코드를 돌려 소멸자가 롤백한다.
    [[nodiscard]] std::expected<std::vector<Common::TaskRecord>, EErrorCode> MakeTaskRecords() const;

    // 판정 앞에서 프레임까지 다 만든다(만드는 중 예외·보내기 상한 초과 = 롤백). 판정 뒤에는 넘기기만 한다.
    struct CommitBytes
    {
        // 없으면(몬스터·끊김) frames 도 비어 있다.
        Core::Session::SPtr session;
        // Z2WPlayerStream 다음 Z2WRelay(Z2CTaskResult) 두 프레임을 한 덩어리로: SendFrames 한 번에 둘 다 들어가거나 둘 다 안 들어간다.
        std::vector<byte> frames;
    };

    // 그 링크의 보내기 상한으로 만든다(넘으면 CoreException).
    [[nodiscard]] CommitBytes MakeCommitBytes(std::vector<Common::TaskRecord>&& records) const;

    // 소멸자의 판정 전 단계: 못 만들거나 던지면 오류로 표시하고 빈 값을 돌려 롤백으로 보낸다.
    [[nodiscard]] CommitBytes TryMakeCommitBytes();

    // 소멸자의 롤백 단계: 되돌리고, 요청이 있으면 오류 결과를 보내고, 로그를 남긴다. 예외는 소멸자의 바깥 catch 로 간다.
    void RollbackAndReport();

    void RunOnCommitted() noexcept;
    void RunOnRolledBack() noexcept;
    void RunOnFinished() noexcept;

    // catch (...) 안에서만 부른다: UnitId·RequestId 를 실은 Error 한 줄, 로그가 던져도 삼킨다.
    void LogCaughtNoThrow(std::string_view message, std::string_view unknownMessage) const noexcept;

    static void HitFaultPointForTest(EFaultPointForTest point);

    // 주인이 없는 유닛(몬스터)이거나 끊겼으면 nullptr.
    [[nodiscard]] Core::Session::SPtr WorldSession() const;

    void SendTaskError(const int32_t errorCode) const;

    uint16_t _requestPacketId;
    Unit* _ownerUnit;

    // 멤버는 소멸자 본문 다음에 파괴되므로 전송이 끝난 뒤에 풀린다.
    std::shared_lock<std::shared_mutex> _contentLock;
    bool _isFrozen;

    // 소멸 때 이보다 많으면 처리가 예외로 빠져나간 것이라 되돌린다.
    int32_t _uncaughtAtStart;

    std::vector<std::move_only_function<void()>> _onCommittedHandlers;
    std::vector<std::move_only_function<void()>> _onRolledBackHandlers;
    std::move_only_function<void(int32_t)> _onFinished;
    bool _hasSendFailed{false};
};
