using System.Buffers.Binary;

namespace GameClient.Net;

/// <summary>받은 패킷 하나. 본문은 이 패킷 몫만 잘라 낸 복사본이다.</summary>
public readonly record struct InboundPacket(PacketId Id, Byte[] BodyBytes)
{
    /// <summary>수신 Task 가 찍는다(Stopwatch 틱, 0 = 모름): 꺼내는 쪽 주기(봇 0.1초)와 상관없이 받은 쪽 지연을 재려고.</summary>
    public Int64 ReceivedAt { get; init; }
}

/// <summary>서버 <c>Core::PacketHeader</c>·<c>Core::BuildFrame</c>와 같은 형식이다.</summary>
public static class PacketFrame
{
    /// <summary>본문이 <paramref name="maxBodySize"/>를 넘으면 null: 보냈다면 서버가 연결을 끊는다.</summary>
    public static Byte[]? Build(PacketId id, ReadOnlySpan<Byte> body, Int32 maxBodySize)
    {
        if (body.Length > maxBodySize)
        {
            return null;
        }

        var frameBytes = new Byte[Packets.HeaderSize + body.Length];
        BinaryPrimitives.WriteUInt32LittleEndian(frameBytes, (UInt32)body.Length);
        BinaryPrimitives.WriteUInt16LittleEndian(frameBytes.AsSpan(Packets.HeaderIdOffset), (UInt16)id);
        body.CopyTo(frameBytes.AsSpan(Packets.HeaderSize));
        return frameBytes;
    }
}

/// <summary>
/// 버퍼는 작게 시작해 지금 기다리는 프레임이 필요한 만큼만 키운다: 연결마다 상한(1MB)을 미리 잡으면 봇 수백 개가 수백 MB 를 쥔다.
/// 헤더가 상한보다 큰 길이를 말하면 본문을 기다리거나 버퍼를 키우기 전에 <see cref="FrameReadResult.TooLarge"/> 를 돌려준다.
/// </summary>
public sealed class FrameReader(Int32 maxBodySize)
{
    /// <summary>평소 패킷(이동·출현 통지)은 이 안에 여러 개가 든다.</summary>
    public const Int32 InitialCapacity = 16 * 1024;

    private const Int32 MinReadSpace = 4 * 1024;

    /// <summary>이보다 크게 자란 버퍼만 다 비었을 때 처음 크기로 돌린다: 드문 큰 패킷 하나로 연결마다 1MB 를 계속 쥐지 않게.</summary>
    private const Int32 ShrinkAbove = 256 * 1024;

    private Byte[] _bytes = new Byte[InitialCapacity];
    private Int32 _start;
    private Int32 _end;

    public Int32 MaxBodySize { get; } = maxBodySize;

    /// <summary>시험·계측용.</summary>
    public Int32 Capacity => _bytes.Length;

    /// <summary>비어 있지 않다.</summary>
    public Memory<Byte> WritableMemory
    {
        get
        {
            EnsureReadSpace();
            return _bytes.AsMemory(_end);
        }
    }

    public void Commit(Int32 count)
    {
        if (count < 0 || _end + count > _bytes.Length)
        {
            throw new ArgumentOutOfRangeException(nameof(count));
        }

        _end += count;
    }

    /// <summary>시험용. 실제 수신은 <see cref="WritableMemory"/>.</summary>
    public void Append(ReadOnlySpan<Byte> data)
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

    public FrameReadResult TryRead(out InboundPacket packet)
    {
        packet = default;
        var filled = _end - _start;
        if (filled < Packets.HeaderSize)
        {
            return FrameReadResult.NeedMore;
        }

        var header = _bytes.AsSpan(_start);
        var bodySize = BinaryPrimitives.ReadUInt32LittleEndian(header);
        if (bodySize > (UInt32)MaxBodySize)
        {
            return FrameReadResult.TooLarge;
        }

        var frameSize = Packets.HeaderSize + (Int32)bodySize;
        if (filled < frameSize)
        {
            return FrameReadResult.NeedMore;
        }

        var id = BinaryPrimitives.ReadUInt16LittleEndian(header[Packets.HeaderIdOffset..]);
        packet = new InboundPacket(
            (PacketId)id, _bytes.AsSpan(_start + Packets.HeaderSize, (Int32)bodySize).ToArray());
        _start += frameSize;
        if (_start == _end)
        {
            _start = _end = 0;
            if (_bytes.Length > ShrinkAbove)
            {
                _bytes = new Byte[InitialCapacity];
            }
        }

        return FrameReadResult.Packet;
    }

    // 기다리는 프레임의 나머지가 남은 자리에 다 들어가면 그대로 둔다: 프레임 크기로 딱 맞게 키운 뒤 끝 4KB 안쪽에서 한 번 더 키우지 않게.
    private void EnsureReadSpace()
    {
        var free = _bytes.Length - _end;
        if (free >= MinReadSpace)
        {
            return;
        }

        var filled = _end - _start;
        var needed = filled + MinReadSpace;
        if (filled >= Packets.HeaderSize)
        {
            var bodySize = BinaryPrimitives.ReadUInt32LittleEndian(_bytes.AsSpan(_start));
            var frameSize = Packets.HeaderSize + (Int64)bodySize;
            if (bodySize <= (UInt32)MaxBodySize && filled < frameSize)
            {
                if (free >= frameSize - filled)
                {
                    return;
                }

                // 프레임이 지금 버퍼에 들어가면 앞으로 당기기만 하고, 안 들어가면 그 프레임 크기로 한 번에 키운다.
                needed = Math.Max((Int32)frameSize, Math.Min(needed, _bytes.Length));
            }
        }

        if (needed > _bytes.Length)
        {
            var grownBytes = new Byte[Math.Max(needed,
                Math.Min(_bytes.Length * 2, Packets.HeaderSize + MaxBodySize + MinReadSpace))];
            Buffer.BlockCopy(_bytes, _start, grownBytes, 0, filled);
            _bytes = grownBytes;
        }
        else
        {
            Buffer.BlockCopy(_bytes, _start, _bytes, 0, filled);
        }

        _start = 0;
        _end = filled;
    }
}

public enum FrameReadResult
{
    Packet,

    NeedMore,

    /// <summary>이 뒤로는 경계를 알 수 없어 연결을 끝낸다.</summary>
    TooLarge,
}
