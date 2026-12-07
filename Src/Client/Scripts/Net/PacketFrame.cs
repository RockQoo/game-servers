using System.Buffers.Binary;

namespace GameClient.Net;

/// <summary>받은 패킷 하나. 본문은 이 패킷 몫만 잘라 낸 복사본이다.</summary>
public readonly record struct InboundPacket(PacketId Id, byte[] Body)
{
    /// <summary>수신 Task 가 이 프레임을 잘라 낸 시각(<see cref="System.Diagnostics.Stopwatch.GetTimestamp"/>, 0 = 모름).
    /// 꺼내는 쪽 주기(봇 0.1초)와 상관없이 받은 쪽 지연을 재는 데 쓴다(부하 봇 측정 모드).</summary>
    public long ReceivedAt { get; init; }
}

/// <summary>
/// 프레임 <c>[bodySize:4][id:2][본문]</c>(리틀 엔디안, 서버 <c>Core::PacketHeader</c>·<c>Core::BuildFrame</c>와 같은 형식) 만들기.
/// 본문 상한은 방향마다 다르다: 클라이언트가 보낼 때 <see cref="Packets.MaxClientSendBodyBytes"/>(64KB),
/// 받을 때 <see cref="Packets.MaxFrameBodyBytes"/>(1MB). 둘 다 Shared/Schema/limit.yml 이 원본이다.
/// </summary>
public static class PacketFrame
{
    /// <summary>프레임 하나. 본문이 <paramref name="maxBodySize"/>를 넘으면 null(보내지 않는다 -- 보냈다면 서버가 연결을 끊는다).</summary>
    public static byte[]? Build(PacketId id, ReadOnlySpan<byte> body, int maxBodySize)
    {
        if (body.Length > maxBodySize)
        {
            return null;
        }

        var frame = new byte[Packets.HeaderSize + body.Length];
        BinaryPrimitives.WriteUInt32LittleEndian(frame, (uint)body.Length);
        BinaryPrimitives.WriteUInt16LittleEndian(frame.AsSpan(4), (ushort)id);
        body.CopyTo(frame.AsSpan(Packets.HeaderSize));
        return frame;
    }
}

/// <summary>
/// 받은 바이트를 쌓아 프레임을 자른다(TCP 는 경계를 지키지 않는다). 버퍼는 작게 시작해 **지금 기다리는 프레임이 필요한 만큼만** 키운다 --
/// 연결마다 상한(1MB)을 미리 잡으면 봇 수백 개가 수백 MB 를 쥔다. 헤더가 상한보다 큰 길이를 말하면 본문을 기다리거나 버퍼를 키우기 전에
/// <see cref="FrameReadResult.TooLarge"/> 를 돌려준다(그 뒤로는 경계를 알 수 없어 연결을 끝낸다).
/// 쓰는 법: <see cref="WritableMemory"/>에 읽어 넣고 <see cref="Commit"/> → <see cref="TryRead"/>를 NeedMore 가 나올 때까지.
/// </summary>
public sealed class FrameReader(int maxBodySize)
{
    /// <summary>처음 버퍼 크기. 평소 패킷(이동·출현 통지)은 이 안에 여러 개가 든다.</summary>
    public const int InitialCapacity = 16 * 1024;

    /// <summary>한 번에 읽어 들일 자리의 최소 크기. 남은 자리가 이보다 작으면 앞으로 당기거나 키운다.</summary>
    private const int MinReadSpace = 4 * 1024;

    /// <summary>큰 프레임 때문에 키운 버퍼가 이보다 크면, 다 비었을 때 처음 크기로 돌린다(드문 큰 패킷 하나로 연결마다 1MB 를 계속 쥐지 않게).</summary>
    private const int ShrinkAbove = 256 * 1024;

    private byte[] buffer_ = new byte[InitialCapacity];
    private int start_;
    private int end_;

    public int MaxBodySize { get; } = maxBodySize;

    /// <summary>지금 버퍼 크기(시험·계측용).</summary>
    public int Capacity => buffer_.Length;

    /// <summary>다음 읽기를 받을 자리. 비어 있지 않다.</summary>
    public Memory<byte> WritableMemory
    {
        get
        {
            EnsureReadSpace();
            return buffer_.AsMemory(end_);
        }
    }

    /// <summary><see cref="WritableMemory"/>에 <paramref name="count"/>바이트를 받았다.</summary>
    public void Commit(int count)
    {
        if (count < 0 || end_ + count > buffer_.Length)
        {
            throw new ArgumentOutOfRangeException(nameof(count));
        }

        end_ += count;
    }

    /// <summary>받은 바이트를 그대로 붙인다(시험용, 실제 수신은 <see cref="WritableMemory"/>).</summary>
    public void Append(ReadOnlySpan<byte> data)
    {
        while (!data.IsEmpty)
        {
            var target = WritableMemory.Span;
            var count = Math.Min(target.Length, data.Length);
            data[..count].CopyTo(target);
            Commit(count);
            data = data[count..];
        }
    }

    /// <summary>온전한 프레임이 있으면 꺼낸다. 본문은 이 패킷 몫만 잘라 낸 복사본이다.</summary>
    public FrameReadResult TryRead(out InboundPacket packet)
    {
        packet = default;
        var filled = end_ - start_;
        if (filled < Packets.HeaderSize)
        {
            return FrameReadResult.NeedMore;
        }

        var header = buffer_.AsSpan(start_);
        var bodySize = BinaryPrimitives.ReadUInt32LittleEndian(header);
        if (bodySize > (uint)MaxBodySize)
        {
            return FrameReadResult.TooLarge;
        }

        var frameSize = Packets.HeaderSize + (int)bodySize;
        if (filled < frameSize)
        {
            return FrameReadResult.NeedMore;
        }

        var id = BinaryPrimitives.ReadUInt16LittleEndian(header[4..]);
        packet = new InboundPacket((PacketId)id, buffer_.AsSpan(start_ + Packets.HeaderSize, (int)bodySize).ToArray());
        start_ += frameSize;
        if (start_ == end_)
        {
            start_ = end_ = 0;
            if (buffer_.Length > ShrinkAbove)
            {
                buffer_ = new byte[InitialCapacity];
            }
        }

        return FrameReadResult.Packet;
    }

    // 읽을 자리를 만든다. 기다리는 프레임 크기(헤더가 왔으면 그 길이, 상한은 TryRead 가 이미 봤다)까지만 키우고, 그전엔 앞으로 당기기만 한다.
    // 기다리는 프레임의 나머지가 남은 자리에 다 들어가면 그대로 둔다 -- 프레임 크기로 딱 맞게 키운 뒤 끝 4KB 안쪽에서 한 번 더 키우지 않게.
    private void EnsureReadSpace()
    {
        var free = buffer_.Length - end_;
        if (free >= MinReadSpace)
        {
            return;
        }

        var filled = end_ - start_;
        var needed = filled + MinReadSpace;
        if (filled >= Packets.HeaderSize)
        {
            var bodySize = BinaryPrimitives.ReadUInt32LittleEndian(buffer_.AsSpan(start_));
            var frameSize = Packets.HeaderSize + (long)bodySize;
            if (bodySize <= (uint)MaxBodySize && filled < frameSize)
            {
                if (free >= frameSize - filled)
                {
                    return;
                }

                // 프레임이 지금 버퍼에 들어가면 앞으로 당기기만 하고, 안 들어가면 그 프레임 크기로 한 번에 키운다.
                needed = Math.Max((int)frameSize, Math.Min(needed, buffer_.Length));
            }
        }

        if (needed > buffer_.Length)
        {
            var grown = new byte[Math.Max(needed, Math.Min(buffer_.Length * 2, Packets.HeaderSize + MaxBodySize + MinReadSpace))];
            Buffer.BlockCopy(buffer_, start_, grown, 0, filled);
            buffer_ = grown;
        }
        else
        {
            Buffer.BlockCopy(buffer_, start_, buffer_, 0, filled);
        }

        start_ = 0;
        end_ = filled;
    }
}

public enum FrameReadResult
{
    /// <summary>패킷 하나를 꺼냈다.</summary>
    Packet,

    /// <summary>프레임이 아직 다 오지 않았다. 더 읽는다.</summary>
    NeedMore,

    /// <summary>헤더의 본문 크기가 상한을 넘었다. 이 뒤로는 경계를 알 수 없어 연결을 끝낸다.</summary>
    TooLarge,
}
