namespace GameClient.Net;

/// <summary>
/// 로그인 다시 보내기. 서버가 <see cref="ErrorCode.LoginPreviousSessionClosing"/>(306)으로 답하면 잠시 뒤 **같은 연결로** <c>C2WLogin</c>을 다시 보낸다.
/// 클라이언트(<c>LoginScreen</c>)와 부하 봇(<c>Bot</c>)이 같이 쓴다.
/// <list type="bullet">
/// <item>306 은 "같은 계정의 앞선 접속이 아직 남아 있다"다. 서버는 그 접속에 끊기를 지시하고(살아 있으면) 그 퇴장(보통 왕복 한 번)이 끝나면 받는다 --
/// 사람·봇이 다시 누르지 않으면 들어가지 못한다(자동 로그인·봇은 누를 사람이 없다).</item>
/// <item>같은 연결로 보내도 된다: 서버는 실패 응답에서 그 연결의 로그인 중 표시를 내리고(<c>LoginProcessor::OnLoginFailure</c>), 인증되지 않은 연결이라
/// 두 번째 로그인을 막지 않는다(<c>WorldTests</c> <c>SameAccountLoginCutsTheOldConnectionAndEntersAfterItLeaves</c>가 같은 연결로 다시 보내 들어간다).</item>
/// <item>상한: <see cref="MaxRetries"/>번, 첫 306 부터 <see cref="DeadlineSeconds"/>초. 넘으면 다시 보내지 않고 부르는 쪽이 지금처럼 실패로 처리한다.</item>
/// </list>
/// 다른 오류는 다시 보내지 않는다(비밀번호·입력 오류는 다시 보내도 같다). 시각은 부르는 쪽 시계(초)로 받는다 -- 테스트가 시간을 넣어 본다.
/// </summary>
public sealed class LoginRetry
{
    /// <summary>306 뒤 다시 보내기까지 기다리는 시간(초). 앞선 접속의 퇴장은 보통 수 ms 라 짧게 두되, 서버를 두드리지 않게 반 초.</summary>
    public const double DelaySeconds = 0.5;

    /// <summary>한 로그인 시도에서 다시 보내는 최대 횟수.</summary>
    public const int MaxRetries = 10;

    /// <summary>첫 306 부터 이 시간(초)이 지나면 더 보내지 않는다. 존이 퇴장 완료를 못 보내는 경우(존 링크 끊김 처리 전 등)에 무한히 두드리지 않게.</summary>
    public const double DeadlineSeconds = 10.0;

    private double firstRefusedAt_ = -1;
    private double resendAt_ = -1;

    /// <summary>지금까지 다시 보낸 횟수(<see cref="Due"/>가 true 를 돌려준 수).</summary>
    public int Retries { get; private set; }

    /// <summary>다시 보내기를 기다리는 중이면 true.</summary>
    public bool Pending => resendAt_ >= 0;

    public static bool IsRetryable(int errorCode) => errorCode == (int)ErrorCode.LoginPreviousSessionClosing;

    /// <summary>
    /// 로그인 실패 응답을 받았다. 다시 보낼 것이면 true(언제 보낼지는 <see cref="Due"/>), 아니면 false -- 다른 오류이거나 상한을 넘었다.
    /// false 면 부르는 쪽이 실패로 처리한다.
    /// </summary>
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

    /// <summary>지금 다시 보낼 때면 true 를 돌려주고 보낸 것으로 센다. 부르는 쪽은 true 일 때 같은 이름·비밀번호로 <c>C2WLogin</c>을 보낸다.</summary>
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
