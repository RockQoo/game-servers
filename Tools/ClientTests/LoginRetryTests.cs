using GameClient.Net;

namespace ClientTests;

// 306 을 다시 보내지 않으면 앞선 접속이 남은 계정(죽은 클라이언트의 반쯤 열린 연결, 같은 접두사로 봇 두 번)은 영영 못 들어간다.
[TestClass]
public sealed class LoginRetryTests
{
    private const int PreviousSessionClosing = (int)ErrorCode.LoginPreviousSessionClosing;

    [TestMethod]
    public void OnlyThePreviousSessionClosingErrorIsRetried()
    {
        Assert.AreEqual(306, PreviousSessionClosing, "서버 EErrorCode 와 같은 값");
        foreach (var other in new[] { ErrorCode.LoginWrongPassword, ErrorCode.LoginInvalidInput, ErrorCode.LoginDbFailure,
                                      ErrorCode.LoginInProgress, ErrorCode.LoginAlreadyAuthenticated, ErrorCode.LoginNoZoneAvailable })
        {
            var retry = new LoginRetry();
            Assert.IsFalse(retry.OnRefused((int)other, 0.0), $"{other} 는 다시 보내지 않는다");
            Assert.IsFalse(retry.Pending);
        }
    }

    [TestMethod]
    public void ResendsOnceAfterTheDelay()
    {
        var retry = new LoginRetry();
        Assert.IsTrue(retry.OnRefused(PreviousSessionClosing, 10.0));
        Assert.IsTrue(retry.Pending);
        Assert.IsFalse(retry.Due(10.0 + LoginRetry.DelaySeconds - 0.01), "지연 전에는 보내지 않는다");
        Assert.IsTrue(retry.Due(10.0 + LoginRetry.DelaySeconds));
        Assert.IsFalse(retry.Due(10.0 + LoginRetry.DelaySeconds + 0.1), "306 하나에 한 번만 보낸다");
        Assert.AreEqual(1, retry.Retries);
        Assert.IsFalse(retry.Pending);
    }

    // 앞선 접속이 끝내 안 나가면(존이 퇴장 완료를 못 보냄) 매번 306 이다.
    [TestMethod]
    public void GivesUpAfterMaxRetries()
    {
        var retry = new LoginRetry();
        var now = 0.0;
        var sent = 0;
        while (retry.OnRefused(PreviousSessionClosing, now))
        {
            now += LoginRetry.DelaySeconds;
            Assert.IsTrue(retry.Due(now));
            sent++;
            now += 0.01;   // 서버 응답 왕복
            Assert.IsTrue(sent <= LoginRetry.MaxRetries, "상한을 넘어 보냈다");
        }

        Assert.AreEqual(LoginRetry.MaxRetries, sent);
        Assert.IsFalse(retry.Pending);
        Assert.IsFalse(retry.Due(now + 10), "그만둔 뒤에는 보내지 않는다");
    }

    // 시한은 첫 306 부터 센다.
    [TestMethod]
    public void GivesUpAtTheDeadlineWhenResponsesAreSlow()
    {
        var retry = new LoginRetry();
        var now = 0.0;
        var sent = 0;
        while (retry.OnRefused(PreviousSessionClosing, now))
        {
            now += LoginRetry.DelaySeconds;
            Assert.IsTrue(retry.Due(now));
            sent++;
            now += 3.0;   // 느린 응답
        }

        Assert.IsTrue(sent < LoginRetry.MaxRetries, "시한이 먼저 걸린다");
        Assert.AreEqual(3, sent, "0.5·4·7.5초에 보내고, 10.5초 응답에서는 다음 보낼 때(11초)가 시한(10초)을 넘어 그만둔다");
    }

    [TestMethod]
    public void AnotherErrorAfterARetryEndsIt()
    {
        var retry = new LoginRetry();
        Assert.IsTrue(retry.OnRefused(PreviousSessionClosing, 0.0));
        Assert.IsTrue(retry.Due(LoginRetry.DelaySeconds));
        Assert.IsFalse(retry.OnRefused((int)ErrorCode.LoginWrongPassword, 1.0));
        Assert.IsFalse(retry.Pending);
    }

    // 지연: 사람이 기다리는 화면이라 짧게, 서버를 두드리지 않게. 시한 < 무패킷 시간 초과(13초): ping 으로 끊기진 않지만 더 두드릴 이유가 없다.
    [TestMethod]
    public void LimitsStayInRange()
    {
        Assert.IsInRange(0.5, 1.0, LoginRetry.DelaySeconds);
        Assert.IsLessThan(13.0, LoginRetry.DeadlineSeconds);
        Assert.IsTrue(LoginRetry.MaxRetries * LoginRetry.DelaySeconds <= LoginRetry.DeadlineSeconds);
    }
}
