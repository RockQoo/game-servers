#include "pch.h"
#include "Server/Core/Src/Network/Service.h"
#include "Server/Core/Src/Network/SendStats.h"

namespace Core
{
    Service::Service(const size_t ioThreadCount)
        : _ioPool(ioThreadCount)
    {
    }

    Service::~Service()
    {
        // IoWorkerPool 소멸자가 Stop/Join 을 한 번 더 하지만, Listener/Connector 를 먼저
        // 끊어야 이미 세워지는 워커로 accept 완료가 들어가지 않는다.
        Stop();
    }

    void Service::AddListener(const std::string& bindAddress, const uint16_t port, IPacketHandler& handler,
                              const PacketLimits limits, const TcpKeepAlive keepAlive)
    {
        // **listen 소켓은 항상 0번 워커에 둔다.** accept 자체는 가벼워 한 스레드로 충분하고,
        // 실제 부하가 걸리는 세션은 Listener 가 풀에서 라운드로빈으로 나눠 붙인다.
        _listeners.push_back(std::make_shared<Listener>(_ioPool.At(0), _ioPool, bindAddress, port, handler, limits,
                                                          _sessionTracker, keepAlive));
    }

    void Service::AddConnector(std::string host, const uint16_t port, IPacketHandler& handler,
                               const PacketLimits limits)
    {
        // **연결마다 다음 워커를 고른다.** Connector 가 만든 세션은 이 워커에 묶여 링크의 송수신이
        // 통째로 이 스레드에서 돈다. 0번에 고정하면 Zone 처럼 링크를 여러 개 여는 프로세스에서
        // 모든 링크가 I/O 스레드 하나에 몰린다.
        _connectors.push_back(std::make_shared<Connector>(_ioPool.Next(), std::move(host), port, handler, limits,
                                                            _sessionTracker));
    }

    void Service::Start()
    {
        // **스레드를 먼저 띄운다.** accept·connect 완료가 오기 전에 그것을 받을 스레드가 돌고 있어야 한다.
        _ioPool.Start();

        for (const auto& listener : _listeners)
        {
            listener->Start();
        }
        for (const auto& connector : _connectors)
        {
            connector->Start();
        }
    }

    void Service::Join()
    {
        _ioPool.Join();
    }

    void Service::LogStats() const
    {
        const auto snapshot = SendStats::Instance().Take();
        if (snapshot.IsIdle())
        {
            return;
        }

        // **PeakDepth 가 이 줄의 핵심**이다. Pending 은 찍는 순간의 값이라 주기 사이에 튄
        // 적체를 놓치지만, 최고치는 그 사이에 한 번이라도 밀렸으면 남는다.
        LOG.Info(ELogCategory::Network, "송신 적체")
            .KV("PendingFrames", snapshot.pendingFrames)
            .KV("PendingBytes", snapshot.pendingBytes)
            .KV("PeakDepth", snapshot.peakDepth)
            .KV("PeakSessionId", snapshot.peakSessionId);
    }

    void Service::LogPerf()
    {
        const auto snapshot = SendStats::Instance().Take();
        const auto now = TrafficStats::Instance().Read();
        const auto last = std::exchange(_lastTraffic, now);

        // 송신 바이트는 둘이다: 넣은 양(EnqBytes -- 레인이 만든 양)과 실제로 나간 양(SentBytes -- 소켓이 비운 양). 앞이 뒤보다 계속 크면
        // 적체(PendingBytes)가 쌓인다. Enq 는 송신 큐에 넣은 횟수(프레임 하나 또는 미리 이어 붙인 묶음 하나), RecvFrames 는 받은 패킷 수다.
        LOG.Info(ELogCategory::Perf, "네트워크")
            .KV("PendingFrames", snapshot.pendingFrames)
            .KV("PendingBytes", snapshot.pendingBytes)
            .KV("PeakDepth", snapshot.peakDepth)
            .KV("Enq", now.enqueued - last.enqueued)
            .KV("EnqBytes", now.enqueuedBytes - last.enqueuedBytes)
            .KV("Sends", now.sends - last.sends)
            .KV("SentBytes", now.sentBytes - last.sentBytes)
            .KV("RecvFrames", now.recvFrames - last.recvFrames)
            .KV("RecvBytes", now.recvBytes - last.recvBytes);
    }

    void Service::Stop()
    {
        // **받는 쪽부터 끊는다.** 워커를 먼저 세우면 아직 열려 있는 listen 소켓의 완료가
        // 갈 곳을 잃는다.
        for (const auto& listener : _listeners)
        {
            listener->Stop();
        }
        for (const auto& connector : _connectors)
        {
            connector->Stop();
        }

        // **워커를 세우기 전에 남은 연결을 닫는다.** 세션은 걸어 둔 수신 작업이 자기를 붙잡아 살아 있어서,
        // 워커부터 세우면 그 수신이 영영 완료되지 않는다 -- 세션도 소켓도 해제되지 않고 상대는 끊김을 모른다.
        // Close 가 넣은 소켓 닫기는 아래 멈춤 신호보다 먼저 완료 포트에 들어가므로 워커가 먼저 처리한다.
        _sessionTracker.CloseAll();

        // Start() 전에 불려도(기동 실패 경로) 아직 돌지 않는 풀을 세우는 것뿐이라 무해하다.
        _ioPool.Stop();
    }
}
