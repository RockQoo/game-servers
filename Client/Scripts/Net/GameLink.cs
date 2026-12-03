using System.Buffers.Binary;
using System.Collections.Concurrent;
using System.Net.Sockets;

namespace GameClient.Net;

/// <summary>받은 패킷 하나. 본문은 이 패킷 몫만 잘라 낸 복사본이다.</summary>
public readonly record struct InboundPacket(PacketId Id, byte[] Body);

/// <summary>
/// GatewayServer와의 TCP 연결 하나. <c>[bodySize:2][id:2][본문]</c> 프레임을 풀어 큐에 넣는다.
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

    public void Send(PacketId id, byte[] body)
    {
        if (!Connected || body.Length > Packets.MaxBodySize)
        {
            return;
        }

        var frame = new byte[Packets.HeaderSize + body.Length];
        BinaryPrimitives.WriteUInt16LittleEndian(frame, (ushort)body.Length);
        BinaryPrimitives.WriteUInt16LittleEndian(frame.AsSpan(2), (ushort)id);
        body.CopyTo(frame, Packets.HeaderSize);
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
        // TCP는 경계를 지키지 않는다. 받은 바이트를 쌓아 두고 "헤더가 다 왔나 → 본문이 다 왔나"를 매번 본다.
        var buffer = new byte[Packets.HeaderSize + Packets.MaxBodySize + 8192];
        var filled = 0;
        try
        {
            while (!shutdown_.IsCancellationRequested)
            {
                var read = await stream_!.ReadAsync(buffer.AsMemory(filled), shutdown_.Token);
                if (read <= 0)
                {
                    closedReason_ ??= "서버가 연결을 닫았습니다";
                    return;
                }

                filled += read;
                var offset = 0;
                while (filled - offset >= Packets.HeaderSize)
                {
                    var bodySize = BinaryPrimitives.ReadUInt16LittleEndian(buffer.AsSpan(offset));
                    var id = BinaryPrimitives.ReadUInt16LittleEndian(buffer.AsSpan(offset + 2));
                    if (bodySize > Packets.MaxBodySize)
                    {
                        // 이 지점부터는 패킷 경계를 알 수 없다. 계속 읽어 봐야 쓰레기라 연결을 끝낸다.
                        closedReason_ ??= $"본문 크기가 상한을 넘었습니다({bodySize}). 프레임이 깨졌습니다";
                        return;
                    }

                    if (filled - offset < Packets.HeaderSize + bodySize)
                    {
                        break;
                    }

                    var body = buffer.AsSpan(offset + Packets.HeaderSize, bodySize).ToArray();
                    inbound_.Enqueue(new InboundPacket((PacketId)id, body));
                    offset += Packets.HeaderSize + bodySize;
                }

                // 남은 조각을 앞으로 당긴다. 버퍼가 최대 프레임보다 커서 다음 읽기 자리는 항상 남는다.
                Buffer.BlockCopy(buffer, offset, buffer, 0, filled - offset);
                filled -= offset;
            }
        }
        catch (OperationCanceledException)
        {
        }
        catch (Exception ex)
        {
            closedReason_ ??= $"받기 실패: {ex.Message}";
        }
    }

    public void Dispose()
    {
        closedReason_ ??= "연결을 닫았습니다";
        shutdown_.Cancel();
        stream_?.Dispose();
        client_?.Dispose();
    }
}
