using System.Collections.Concurrent;
using System.Net.Sockets;

namespace GameClient.Net;

/// <summary>
/// GatewayServer와의 TCP 연결 하나. <c>[bodySize:4][id:2][본문]</c> 프레임(<see cref="PacketFrame"/>·<see cref="FrameReader"/>)을 풀어 큐에 넣는다.
/// 본문 상한은 보낼 때 <see cref="Packets.MaxClientSendBodyBytes"/>(64KB, Gateway 가 클라이언트에게서 받는 상한), 받을 때 <see cref="Packets.MaxFrameBodyBytes"/>(1MB).
///
/// 수신 Task는 프레임만 자르고 게임 상태를 건드리지 않는다. 상태는 메인 스레드가 <see cref="TryDequeue"/>로
/// 꺼내며 바꾸므로 화면 쪽 코드에는 잠금이 없다. 송신은 한 프레임을 배열 하나로 합쳐 한 번에 쓰고,
/// 쓰기를 세마포어로 한 줄로 세워 프레임이 섞이지 않게 한다.
/// </summary>
public sealed class GameLink : IDisposable
{
    private readonly ConcurrentQueue<InboundPacket> inbound_ = new();
    private readonly SemaphoreSlim sendLock_ = new(1, 1);
    private readonly CancellationTokenSource shutdown_ = new();
    private TcpClient? client_;
    private NetworkStream? stream_;
    private volatile string? closedReason_;
    private TaskCompletionSource? waiter_;   // WaitForPacketAsync 가 기다리는 중이면 있음(부하 봇 로그인 측정만 쓴다)

    /// <summary>연결이 끊긴 이유. 살아 있으면 null.</summary>
    public string? ClosedReason => closedReason_;

    public bool Connected => stream_ is not null && closedReason_ is null;

    /// <summary>접속한다. 실패하면 예외 대신 이유 문자열을 돌려준다(성공이면 null).</summary>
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
    /// 받은 패킷이 큐에 있거나 들어올 때까지(또는 timeout) 기다린다. 주기로 꺼내는 화면·봇은 쓰지 않는다 -- 부하 봇 로그인 측정이
    /// 응답을 Task.Delay 주기(약 15ms) 없이 바로 보려고 쓴다. 한 번에 한 곳만 기다린다.
    /// </summary>
    public async Task WaitForPacketAsync(TimeSpan timeout)
    {
        if (!inbound_.IsEmpty || closedReason_ is not null)
        {
            return;
        }

        // 걸기와 다시 보기 사이는 전체 펜스여야 한다(Interlocked.Exchange). 수신 쪽은 "넣기(Enqueue) → waiter_ 읽기", 여기는
        // "waiter_ 쓰기 → 큐 읽기"라 서로 쓰고 상대 것을 읽는 모양인데, Volatile.Write(release)는 뒤 읽기가 앞당겨지는 것을 막지 않아
        // 양쪽이 다 못 보고 시간 초과까지 잘 수 있다(12-07 리뷰 C1-09).
        var waiter = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        Interlocked.Exchange(ref waiter_, waiter);
        if (!inbound_.IsEmpty || closedReason_ is not null)   // 걸어 두는 사이에 들어온 것
        {
            Interlocked.Exchange(ref waiter_, null);
            return;
        }

        // 응답으로 먼저 깨면 시간 초과 타이머를 바로 취소한다 -- 안 그러면 타이머가 끝까지 살아 로그인 측정(초당 수백 번) 동안 쌓인다
        // (12-07 4차 리뷰 C1-04, ClientTests GameLinkTests). WaitAsync(timeout) 은 시간 초과마다 예외를 던져 쓰지 않는다.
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

    /// <summary>보낸다. 본문이 64KB 를 넘으면 보내지 않는다(보냈다면 Gateway 가 연결을 끊는다).</summary>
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
        // TCP는 경계를 지키지 않는다. 받은 바이트를 쌓아 두고 "헤더가 다 왔나 → 본문이 다 왔나"를 매번 본다(FrameReader).
        // 버퍼는 작게 시작해 큰 프레임이 올 때만 그 크기까지 한 번에 자란다(봇 수백 개가 연결마다 1MB 를 미리 잡지 않게).
        // 256KB 넘게 자랐으면 버퍼가 다 비었을 때 처음 크기로 돌아가고, 그 이하로 자란 것은 그대로 둔다.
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
            // 어느 길로 끝나든(RST 등 받기 실패 예외, 프레임 깨짐, 닫기) 기다리는 쪽을 깨운다 -- 예외 길에서 깨우지 않아 시간 초과까지
            // 잤다(12-07 리뷰 C1-09, ClientTests GameLinkTests).
            WakeWaiter();
        }
    }

    /// <summary>
    /// RST 로 바로 닫는다(linger 0). 부하 봇 로그인 측정만 쓴다 -- 접속·닫기를 초당 수백 번 되풀이하면 먼저 닫는 쪽(봇)에 TIME_WAIT 가 쌓여
    /// 임시 포트가 바닥난다("각 소켓 주소는 하나만 사용할 수 있습니다"). 서버에는 평소 끊김과 같은 길(받기 실패 → 닫기)로 간다.
    /// </summary>
    public void Abort()
    {
        try
        {
            // Close(0) = 기다리지 않고 RST(문서: timeout 0 이면 abortive). LingerState 만 세우고 Dispose 하면 TIME_WAIT 가 그대로 남았다.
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
