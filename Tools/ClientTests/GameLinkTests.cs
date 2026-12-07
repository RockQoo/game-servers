using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using GameClient.Net;

namespace ClientTests;

/// <summary>
/// <see cref="GameLink.WaitForPacketAsync"/> 깨움(12-07 리뷰 C1-09). 루프백 소켓 하나를 서버 쪽으로 두고 실제 수신 Task 와 엇갈려 본다.
/// </summary>
[TestClass]
public sealed class GameLinkTests
{
    private static async Task<(GameLink Link, Socket Server, TcpListener Listener)> ConnectAsync()
    {
        var listener = new TcpListener(IPAddress.Loopback, 0);
        listener.Start();
        var port = ((IPEndPoint)listener.LocalEndpoint).Port;
        var link = new GameLink();
        var accept = listener.AcceptSocketAsync();
        Assert.IsNull(await link.ConnectAsync("127.0.0.1", port, TimeSpan.FromSeconds(5)));
        var server = await accept;
        server.NoDelay = true;
        return (link, server, listener);
    }

    /// <summary>기다리는 중에 서버가 RST 로 끊으면(받기 실패 예외 경로) 시간 초과까지 자지 않고 바로 깬다.</summary>
    [TestMethod]
    public async Task WaitWakesWhenTheConnectionIsResetWhileWaiting()
    {
        var (link, server, listener) = await ConnectAsync();
        try
        {
            var wait = link.WaitForPacketAsync(TimeSpan.FromSeconds(3));
            await Task.Delay(100);
            Assert.IsFalse(wait.IsCompleted, "아무것도 안 왔는데 깼다");

            var resetAt = Stopwatch.StartNew();
            server.LingerState = new LingerOption(true, 0);
            server.Close();   // linger 0 = RST
            await wait;
            Assert.IsNotNull(link.ClosedReason);
            Assert.IsTrue(resetAt.Elapsed < TimeSpan.FromSeconds(1), $"끊긴 뒤 {resetAt.Elapsed.TotalMilliseconds:F0}ms 뒤에야 깼다(시간 초과 3초)");
        }
        finally
        {
            link.Dispose();
            server.Dispose();
            listener.Stop();
        }
    }

    /// <summary>
    /// 기다리기 시작과 패킷 도착을 수천 번 엇갈려도 깨움을 놓치지 않는다(놓치면 그 회차가 시간 초과 1초까지 잔다).
    /// 놓침은 store-load 재배치가 겹칠 때만 나므로 이 시험이 통과해도 없다는 증명은 아니다 -- 재현용으로 남긴다.
    /// </summary>
    [TestMethod]
    public async Task WaitDoesNotMissAPacketArrivingWhileItStartsWaiting()
    {
        var (link, server, listener) = await ConnectAsync();
        try
        {
            var frame = PacketFrame.Build((PacketId)1, [1, 2, 3], Packets.MaxFrameBodyBytes)!;
            var missed = 0;
            const int rounds = 2000;
            for (var round = 0; round < rounds; ++round)
            {
                var send = Task.Run(() => server.Send(frame));
                var clock = Stopwatch.StartNew();
                while (!link.TryDequeue(out _))
                {
                    await link.WaitForPacketAsync(TimeSpan.FromSeconds(1));
                }

                if (clock.Elapsed > TimeSpan.FromMilliseconds(500))
                {
                    ++missed;
                }

                await send;
            }

            Assert.AreEqual(0, missed, $"{rounds}회 중 {missed}회 깨움을 놓쳤다");
        }
        finally
        {
            link.Dispose();
            server.Dispose();
            listener.Stop();
        }
    }

    /// <summary>
    /// 재현(12-07 4차 리뷰 C1-04): 응답이 먼저 와서 깨어나도 시간 초과 타이머가 끝까지 살아 있으면 로그인 측정 중 타이머가 쌓인다.
    /// 응답으로 깬 기다리기 N 번 뒤 살아 있는 타이머 수(<see cref="Timer.ActiveCount"/>, 프로세스 전체)가 N 만큼 늘지 않아야 한다.
    /// 프로세스 전체 값이라 다른 시험과 겹치지 않게 혼자 돈다.
    /// </summary>
    [TestMethod]
    [DoNotParallelize]
    public async Task WaitWokenByAPacketDoesNotLeaveItsTimeoutTimerRunning()
    {
        var (link, server, listener) = await ConnectAsync();
        try
        {
            var frame = PacketFrame.Build((PacketId)1, [1, 2, 3], Packets.MaxFrameBodyBytes)!;
            const int rounds = 200;
            var before = Timer.ActiveCount;
            for (var round = 0; round < rounds; ++round)
            {
                var wait = link.WaitForPacketAsync(TimeSpan.FromSeconds(60));
                server.Send(frame);
                await wait;
                while (link.TryDequeue(out _))
                {
                }
            }

            var grown = Timer.ActiveCount - before;
            Assert.IsTrue(grown < rounds / 4, $"응답으로 깬 기다리기 {rounds}번 뒤 살아 있는 타이머가 {grown}개 늘었다");
        }
        finally
        {
            link.Dispose();
            server.Dispose();
            listener.Stop();
        }
    }
}
