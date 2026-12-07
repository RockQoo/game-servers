using System.Buffers.Binary;
using GameClient.Net;

namespace ClientTests;

/// <summary>
/// 클라이언트·봇 프레임(<c>PacketFrame</c>·<c>FrameReader</c>, GameLink 가 쓴다). 형식은 서버 <c>Core::PacketHeader</c>와 같은
/// <c>[bodySize:4][id:2][본문]</c> 리틀 엔디안이고(서버 쪽 시험은 PacketTests FramingTest), 상한은 보낼 때 64KB·받을 때 1MB 다.
/// </summary>
[TestClass]
public sealed class FrameTests
{
    private static byte[] Body(int size)
    {
        var body = new byte[size];
        for (var i = 0; i < size; ++i)
        {
            body[i] = (byte)(i * 7);
        }

        return body;
    }

    private static byte[] Frame(int bodySize, PacketId id = (PacketId)1) =>
        PacketFrame.Build(id, Body(bodySize), int.MaxValue)!;

    [TestMethod]
    public void HeaderIsBodySizeFourBytesThenIdLittleEndian()
    {
        var frame = PacketFrame.Build((PacketId)0x0A0B, "abc"u8, Packets.MaxClientSendBodyBytes)!;
        CollectionAssert.AreEqual(new byte[] { 3, 0, 0, 0, 0x0B, 0x0A, (byte)'a', (byte)'b', (byte)'c' }, frame);

        var big = PacketFrame.Build((PacketId)7, new byte[0x012345], Packets.MaxFrameBodyBytes)!;
        CollectionAssert.AreEqual(new byte[] { 0x45, 0x23, 0x01, 0x00 }, big[..4], "uint16 을 넘는 길이도 네 바이트에 그대로");
    }

    // 클라이언트가 보내는 상한은 64KB 다(Gateway 가 그 이상이면 끊는다). 경계와 같으면 보낸다.
    [TestMethod]
    public void BuildRefusesBodiesOverTheSendLimit()
    {
        Assert.IsNotNull(PacketFrame.Build((PacketId)1, new byte[Packets.MaxClientSendBodyBytes], Packets.MaxClientSendBodyBytes));
        Assert.IsNull(PacketFrame.Build((PacketId)1, new byte[Packets.MaxClientSendBodyBytes + 1], Packets.MaxClientSendBodyBytes));
    }

    // 64KB 를 넘는 본문도 받기 상한(1MB) 안이면 받고, 상한과 같은 본문도 받는다. 한 바이트씩 와도, 몰아서 와도 같다.
    [TestMethod]
    public void ReceivesBodiesAbove64KbUpToTheReceiveLimit()
    {
        var sizes = new[] { 0, 10, Packets.MaxClientSendBodyBytes + 1, 300_000, Packets.MaxFrameBodyBytes };
        var stream = sizes.SelectMany((size, index) => Frame(size, (PacketId)(index + 1))).ToArray();

        foreach (var chunk in new[] { 1, 7, 4096, stream.Length })
        {
            var reader = new FrameReader(Packets.MaxFrameBodyBytes);
            var got = new List<InboundPacket>();
            for (var offset = 0; offset < stream.Length; offset += chunk)
            {
                reader.Append(stream.AsSpan(offset, Math.Min(chunk, stream.Length - offset)));
                while (reader.TryRead(out var packet) == FrameReadResult.Packet)
                {
                    got.Add(packet);
                }
            }

            Assert.AreEqual(sizes.Length, got.Count, $"chunk={chunk}");
            for (var i = 0; i < sizes.Length; ++i)
            {
                Assert.AreEqual((PacketId)(i + 1), got[i].Id);
                CollectionAssert.AreEqual(Body(sizes[i]), got[i].Body, $"chunk={chunk} size={sizes[i]}");
            }
        }
    }

    // 헤더가 상한보다 큰 길이를 말하면 본문을 기다리지 않고(헤더만 와도) TooLarge, 버퍼도 그 길이만큼 키우지 않는다.
    [TestMethod]
    public void OversizedHeaderIsRejectedBeforeBuffering()
    {
        var reader = new FrameReader(Packets.MaxFrameBodyBytes);
        var header = new byte[Packets.HeaderSize];
        BinaryPrimitives.WriteUInt32LittleEndian(header, (uint)Packets.MaxFrameBodyBytes + 1);
        reader.Append(header);

        Assert.AreEqual(FrameReadResult.TooLarge, reader.TryRead(out _));
        Assert.AreEqual(FrameReader.InitialCapacity, reader.Capacity, "거짓 길이로 버퍼를 키우지 않는다");

        var huge = new FrameReader(Packets.MaxFrameBodyBytes);
        BinaryPrimitives.WriteUInt32LittleEndian(header, uint.MaxValue);
        huge.Append(header);
        Assert.AreEqual(FrameReadResult.TooLarge, huge.TryRead(out _), "int 를 넘는 길이도 음수로 바뀌지 않고 거절한다");
    }

    // 연결마다 1MB 를 미리 잡지 않는다: 작은 패킷만 오면 처음 크기 그대로, 큰 프레임이 오면 그만큼 자랐다가 비면 다시 줄어든다.
    [TestMethod]
    public void BufferGrowsOnlyForLargeFramesAndShrinksBack()
    {
        var reader = new FrameReader(Packets.MaxFrameBodyBytes);
        for (var i = 0; i < 1000; ++i)
        {
            reader.Append(Frame(100));
            Assert.AreEqual(FrameReadResult.Packet, reader.TryRead(out _));
        }

        Assert.AreEqual(FrameReader.InitialCapacity, reader.Capacity, "작은 패킷만이면 키우지 않는다");

        var big = Frame(500_000);
        reader.Append(big.AsSpan(0, Packets.HeaderSize + 10));
        Assert.AreEqual(FrameReadResult.NeedMore, reader.TryRead(out _));
        reader.Append(big.AsSpan(Packets.HeaderSize + 10));
        Assert.IsTrue(reader.Capacity >= big.Length);
        Assert.AreEqual(FrameReadResult.Packet, reader.TryRead(out var packet));
        Assert.AreEqual(500_000, packet.Body.Length);
        Assert.AreEqual(FrameReader.InitialCapacity, reader.Capacity, "다 비면 처음 크기로 돌아간다");
    }

    // 실제 소켓처럼 WritableMemory 에 조각(chunk 바이트까지)으로 읽어 넣고, 버퍼가 몇 번 자랐는지 센다.
    private static int FeedInChunks(FrameReader reader, byte[] data, int chunk)
    {
        var grows = 0;
        var offset = 0;
        while (offset < data.Length)
        {
            var before = reader.Capacity;
            var target = reader.WritableMemory.Span;
            if (reader.Capacity > before)
            {
                ++grows;
            }

            var count = Math.Min(Math.Min(target.Length, chunk), data.Length - offset);
            data.AsSpan(offset, count).CopyTo(target);
            reader.Commit(count);
            offset += count;
        }

        return grows;
    }

    // 큰 프레임 하나는 한 번에 그 프레임 크기로 자란다(조각으로 와서 프레임 끝 4KB 안쪽에 닿아도 두 번째로 자라지 않는다). 리뷰 C1-01 재현.
    [TestMethod]
    public void LargeFrameInChunksGrowsOnceToTheFrameSize()
    {
        var reader = new FrameReader(Packets.MaxFrameBodyBytes);
        var frame = Frame(120_000);
        var grows = FeedInChunks(reader, frame, 4096);
        Assert.AreEqual(1, grows, $"큰 프레임 하나에 한 번만 자란다(자란 횟수 {grows}, 크기 {reader.Capacity})");
        Assert.AreEqual(frame.Length, reader.Capacity, "기다리는 프레임 크기만큼만 자란다");
        Assert.AreEqual(FrameReadResult.Packet, reader.TryRead(out var packet));
        Assert.AreEqual(120_000, packet.Body.Length);
    }

    // 줄이는 조건은 "256KB 를 넘게 자랐고 다 비었을 때"다: 그보다 작게 자란 버퍼는 다 비어도 그대로 두고(다음 큰 프레임에 다시 잡지 않게),
    // 넘게 자란 버퍼는 다 비면 처음 크기로 돌린다. 조각으로 받아도 같다.
    [TestMethod]
    public void ShrinksWhenEmptyOnlyAfterGrowingPast256Kb()
    {
        var reader = new FrameReader(Packets.MaxFrameBodyBytes);
        var medium = Frame(120_000);
        FeedInChunks(reader, medium, 4096);
        Assert.AreEqual(FrameReadResult.Packet, reader.TryRead(out _));
        Assert.AreEqual(medium.Length, reader.Capacity, "256KB 이하로 자란 버퍼는 비어도 줄이지 않는다");

        var large = Frame(300_000);
        Assert.AreEqual(1, FeedInChunks(reader, large, 4096));
        Assert.AreEqual(FrameReadResult.Packet, reader.TryRead(out var packet));
        Assert.AreEqual(300_000, packet.Body.Length);
        Assert.AreEqual(FrameReader.InitialCapacity, reader.Capacity, "256KB 넘게 자란 버퍼는 다 비면 처음 크기로 돌아간다");
    }

    // 프레임 크기로 딱 맞게 잡은 뒤에도 이어 오는 작은 프레임들을 끝까지 받는다(읽을 자리가 비지 않는다).
    [TestMethod]
    public void FramesAfterAnExactSizeGrowthStillArrive()
    {
        var reader = new FrameReader(Packets.MaxFrameBodyBytes);
        var stream = new List<byte>();
        stream.AddRange(Frame(120_000));
        for (var i = 0; i < 50; ++i)
        {
            stream.AddRange(Frame(1000 + i));
        }

        var data = stream.ToArray();
        var received = new List<int>();
        var offset = 0;
        while (offset < data.Length)
        {
            var target = reader.WritableMemory.Span;
            Assert.IsTrue(target.Length > 0);
            var count = Math.Min(Math.Min(target.Length, 4096), data.Length - offset);
            data.AsSpan(offset, count).CopyTo(target);
            reader.Commit(count);
            offset += count;
            while (reader.TryRead(out var packet) == FrameReadResult.Packet)
            {
                received.Add(packet.Body.Length);
            }
        }

        Assert.AreEqual(51, received.Count);
        Assert.AreEqual(120_000, received[0]);
        Assert.AreEqual(1049, received[^1]);
    }
}
