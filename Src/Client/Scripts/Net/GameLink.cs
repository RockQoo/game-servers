using System.Collections.Concurrent;
using System.Net.Sockets;

namespace GameClient.Net;

/// <summary>
/// 수신 Task는 프레임만 잘라 큐에 넣고 게임 상태를 건드리지 않는다. 상태는 메인 스레드가 <see cref="TryDequeue"/>로
/// 꺼내며 바꾸므로 화면 쪽 코드에는 잠금이 없다. 송신은 프레임을 배열 하나로 합쳐 세마포어로 한 줄로 세워 써서 프레임이 섞이지 않게 한다.
/// </summary>
public sealed class GameLink : IDisposable
{
    private readonly ConcurrentQueue<InboundPacket> inbound_ = new();
    private readonly SemaphoreSlim sendLock_ = new(1, 1);
    private readonly CancellationTokenSource shutdown_ = new();
    private TcpClient? client_;
    private NetworkStream? stream_;
    private volatile string? closedReason_;
    private TaskCompletionSource? waiter_;   // 부하 봇 로그인 측정만 쓴다

    /// <summary>살아 있으면 null.</summary>
    public string? ClosedReason => closedReason_;

    public bool Connected => stream_ is not null && closedReason_ is null;

    /// <summary>실패하면 예외 대신 이유 문자열을 돌려준다(성공이면 null).</summary>
    public async Task<string?> ConnectAsync(string host, int port, TimeSpan timeout)
    {
        try
        {
            client_ = new TcpClient { NoDelay = true }; // 이동 패킷이 40ms씩 뭉치면 화면이 늦게 따라온다
            using var timer = CancellationTokenSource.CreateLinkedTokenSource(shutdown_.Token);
            timer.CancelAfter(timeout);
            await client_.ConnectAsync(host, port, timer.Token);
            stream_ = client_.GetStream();
            _ = Task.Run(ReceiveLoopAsync);
            return null;
        }
        catch (OperationCanceledException)
        {
            return $"{host}:{port} 접속 시간이 지났습니다";
        }
        catch (Exception ex)
        {
            return $"{host}:{port} 접속 실패: {ex.Message}";
        }
    }

    public bool TryDequeue(out InboundPacket packet) => inbound_.TryDequeue(out packet);

    /// <summary>
    /// 부하 봇 로그인 측정이 응답을 Task.Delay 주기(약 15ms) 없이 바로 보려고 쓴다. 전제: 한 번에 한 곳만 기다린다.
    /// </summary>
    public async Task WaitForPacketAsync(TimeSpan timeout)
    {
        if (!inbound_.IsEmpty || closedReason_ is not null)
        {
            return;
        }

        // 전체 펜스(Interlocked.Exchange)여야 한다: 수신 쪽은 "Enqueue → waiter_ 읽기", 여기는 "waiter_ 쓰기 → 큐 읽기"라
        // Volatile.Write 로는 뒤 읽기가 앞당겨져 양쪽이 다 못 보고 시간 초과까지 잘 수 있다.
        var waiter = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        Interlocked.Exchange(ref waiter_, waiter);
        if (!inbound_.IsEmpty || closedReason_ is not null)   // 걸어 두는 사이에 들어온 것
        {
            Interlocked.Exchange(ref waiter_, null);
            return;
        }

        // 먼저 깨면 타이머를 취소한다: 안 그러면 로그인 측정(초당 수백 번) 동안 타이머가 쌓인다. WaitAsync(timeout)은 시간 초과마다 예외라 안 쓴다.
        // 재현: WaitWokenByAPacketDoesNotLeaveItsTimeoutTimerRunning
        using (var timer = new CancellationTokenSource())
        {
            var timeoutTask = Task.Delay(timeout, timer.Token);
            if (await Task.WhenAny(waiter.Task, timeoutTask).ConfigureAwait(false) != timeoutTask)
            {
                timer.Cancel();
            }
        }

        Interlocked.CompareExchange(ref waiter_, null, waiter);
    }

    private void WakeWaiter() => Interlocked.Exchange(ref waiter_, null)?.TrySetResult();

    /// <summary>본문이 64KB 를 넘으면 보내지 않는다(보냈다면 Gateway 가 연결을 끊는다).</summary>
    public void Send(PacketId id, byte[] body)
    {
        if (!Connected || PacketFrame.Build(id, body, Packets.MaxClientSendBodyBytes) is not { } frame)
        {
            return;
        }

        _ = SendFrameAsync(frame);
    }

    private async Task SendFrameAsync(byte[] frame)
    {
        try
        {
            await sendLock_.WaitAsync(shutdown_.Token);
            try
            {
                await stream_!.WriteAsync(frame, shutdown_.Token);
            }
            finally
            {
                sendLock_.Release();
            }
        }
        catch (Exception ex) when (ex is not OperationCanceledException)
        {
            closedReason_ ??= $"보내기 실패: {ex.Message}";
        }
        catch (OperationCanceledException)
        {
        }
    }

    private async Task ReceiveLoopAsync()
    {
        // 버퍼는 작게 시작해 큰 프레임이 올 때만 자란다: 봇 수백 개가 연결마다 1MB 를 미리 잡지 않게.
        var reader = new FrameReader(Packets.MaxFrameBodyBytes);
        try
        {
            while (!shutdown_.IsCancellationRequested)
            {
                var read = await stream_!.ReadAsync(reader.WritableMemory, shutdown_.Token);
                if (read <= 0)
                {
                    closedReason_ ??= "서버가 연결을 닫았습니다";
                    WakeWaiter();
                    return;
                }

                reader.Commit(read);
                var receivedAt = System.Diagnostics.Stopwatch.GetTimestamp();
                FrameReadResult result;
                while ((result = reader.TryRead(out var packet)) == FrameReadResult.Packet)
                {
                    inbound_.Enqueue(packet with { ReceivedAt = receivedAt });
                }

                if (Volatile.Read(ref waiter_) is not null)
                {
                    WakeWaiter();
                }

                if (result == FrameReadResult.TooLarge)
                {
                    // 이 지점부터는 패킷 경계를 알 수 없다. 계속 읽어 봐야 쓰레기라 연결을 끝낸다.
                    closedReason_ ??= $"본문 크기가 상한({Packets.MaxFrameBodyBytes})을 넘었습니다. 프레임이 깨졌습니다";
                    return;
                }
            }
        }
        catch (OperationCanceledException)
        {
        }
        catch (Exception ex)
        {
            closedReason_ ??= $"받기 실패: {ex.Message}";
        }
        finally
        {
            // 어느 길로 끝나든(받기 실패 예외 포함) 깨운다: 빠뜨리면 기다리는 쪽이 시간 초과까지 잔다.
            // 재현: WaitWakesWhenTheConnectionIsResetWhileWaiting
            WakeWaiter();
        }
    }

    /// <summary>
    /// RST 로 닫는다. 부하 봇 로그인 측정만 쓴다: 접속·닫기를 초당 수백 번 되풀이하면 먼저 닫는 쪽(봇)에 TIME_WAIT 가 쌓여
    /// 임시 포트가 바닥난다. 서버에는 평소 끊김과 같은 길(받기 실패 → 닫기)로 간다.
    /// </summary>
    public void Abort()
    {
        try
        {
            // Close(0) 이어야 RST 다: LingerState 만 세우고 Dispose 하면 TIME_WAIT 가 그대로 남았다.
            client_?.Client.Close(0);
        }
        catch (Exception ex) when (ex is SocketException or ObjectDisposedException)
        {
        }

        Dispose();
    }

    public void Dispose()
    {
        closedReason_ ??= "연결을 닫았습니다";
        shutdown_.Cancel();
        stream_?.Dispose();
        client_?.Dispose();
    }
}
