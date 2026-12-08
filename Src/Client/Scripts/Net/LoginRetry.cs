namespace GameClient.Net;

/// <summary>
/// 306(<see cref="ErrorCode.LoginPreviousSessionClosing"/>)은 같은 계정의 앞선 접속이 퇴장 중이라는 뜻이라 끝난 뒤 다시 보내야 들어간다(자동 로그인·봇은 누를 사람이 없다).
/// 같은 연결로 다시 보내도 된다: 실패 응답(<c>LoginProcessor::OnLoginFailure</c>)이 로그인 중 표시를 내리고 인증 전이라 막히지 않는다
/// (WorldTests <c>SameAccountLoginCutsTheOldConnectionAndEntersAfterItLeaves</c>). 다른 오류는 다시 보내도 같아 보내지 않는다.
/// 시각은 부르는 쪽 시계(초)로 받는다: 테스트가 시간을 넣는다.
/// </summary>
public sealed class LoginRetry
{
    /// <summary>앞선 접속의 퇴장은 보통 수 ms 라 짧게 두되, 서버를 두드리지 않게 반 초.</summary>
    public const double DelaySeconds = 0.5;

    public const int MaxRetries = 10;

    /// <summary>첫 306 부터 센다. 존이 퇴장 완료를 못 보내는 경우(존 링크 끊김 처리 전 등)에 무한히 두드리지 않게.</summary>
    public const double DeadlineSeconds = 10.0;

    private double firstRefusedAt_ = -1;
    private double resendAt_ = -1;

    /// <summary><see cref="Due"/>가 true 를 돌려준 수.</summary>
    public int Retries { get; private set; }

    public bool Pending => resendAt_ >= 0;

    public static bool IsRetryable(int errorCode) => errorCode == (int)ErrorCode.LoginPreviousSessionClosing;

    /// <summary>false(다른 오류이거나 상한을 넘음)면 부르는 쪽이 실패로 처리한다. 보낼 때는 <see cref="Due"/>가 정한다.</summary>
    public bool OnRefused(int errorCode, double now)
    {
        if (!IsRetryable(errorCode))
        {
            return false;
        }

        if (firstRefusedAt_ < 0)
        {
            firstRefusedAt_ = now;
        }

        if (Retries >= MaxRetries || now + DelaySeconds - firstRefusedAt_ > DeadlineSeconds)
        {
            resendAt_ = -1;
            return false;
        }

        resendAt_ = now + DelaySeconds;
        return true;
    }

    /// <summary>true 면 보낸 것으로 센다: 부르는 쪽이 반드시 같은 이름·비밀번호로 <c>C2WLogin</c>을 보낸다.</summary>
    public bool Due(double now)
    {
        if (resendAt_ < 0 || now < resendAt_)
        {
            return false;
        }

        resendAt_ = -1;
        Retries++;
        return true;
    }
}
