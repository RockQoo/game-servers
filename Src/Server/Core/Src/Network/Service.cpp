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
        // IoWorkerPool 소멸자도 Stop 하지만, Listener/Connector 를 먼저 끊어야 세워지는 워커로 accept 완료가 안 간다.
        Stop();
    }

    void Service::AddListener(const std::string& bindAddress, const uint16_t port, IPacketHandler& handler,
                              const PacketLimits limits, const TcpKeepAlive keepAlive)
    {
        // accept 는 가벼워 0번 워커 하나로 충분하다. 세션은 Listener 가 풀에 라운드로빈으로 나눈다.
        _listeners.push_back(std::make_shared<Listener>(_ioPool.At(0), _ioPool, bindAddress, port, handler, limits,
                                                          _sessionTracker, keepAlive));
    }

    void Service::AddConnector(std::string host, const uint16_t port, IPacketHandler& handler,
                               const PacketLimits limits)
    {
        // 연결마다 다음 워커: 0번에 고정하면 링크를 여럿 여는 프로세스(Zone)에서 모든 링크가 스레드 하나에 몰린다.
        const std::lock_guard lock(_connectorsMutex);
        _connectors.push_back(std::make_shared<Connector>(_ioPool.Next(), std::move(host), port, handler, limits,
                                                            _sessionTracker));
    }

    Connector::SPtr Service::Connect(std::string host, const uint16_t port, IPacketHandler& handler,
                                                const PacketLimits limits)
    {
        auto connector = std::make_shared<Connector>(_ioPool.Next(), std::move(host), port, handler, limits,
                                                     _sessionTracker);
        {
            const std::lock_guard lock(_connectorsMutex);
            if (!_isStarted)
            {
                throw std::logic_error("Service::Connect 는 Start() 뒤에만 부른다(앞이면 AddConnector)");
            }
            if (_isStopped)
            {
                throw std::logic_error("Service::Connect 를 Stop() 뒤에 불렀다");
            }
            // 끝난 것은 여기서 걸러 낸다: 봇을 계속 띄우는 프로세스에서 목록이 끝없이 자라지 않게.
            std::erase_if(_connectors, [](const auto& done) { return done->IsFinished(); });
            _connectors.push_back(connector);
        }
        connector->Start();
        return connector;
    }

    void Service::Start()
    {
        // 스레드 먼저: accept·connect 완료가 오기 전에 받을 스레드가 돌고 있어야 한다.
        _ioPool.Start();

        for (const auto& listener : _listeners)
        {
            listener->Start();
        }
        std::vector<Connector::SPtr> connectors;
        {
            const std::lock_guard lock(_connectorsMutex);
            _isStarted = true;
            connectors = _connectors;
        }
        for (const auto& connector : connectors)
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

        // Pending 은 찍는 순간 값이라 주기 사이에 튄 적체는 PeakDepth 로만 보인다.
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

        // EnqBytes(레인이 넣은 양)가 SentBytes(소켓이 비운 양)보다 계속 크면 적체가 쌓인다.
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
        // 받는 쪽부터: 워커를 먼저 세우면 열린 listen 소켓의 완료가 갈 곳을 잃는다.
        for (const auto& listener : _listeners)
        {
            listener->Stop();
        }
        std::vector<Connector::SPtr> connectors;
        {
            const std::lock_guard lock(_connectorsMutex);
            _isStopped = true;
            connectors = _connectors;
        }
        for (const auto& connector : connectors)
        {
            connector->Stop();
        }

        // 워커를 세우기 전에 닫는다: 걸린 수신이 세션을 붙잡아 워커부터 세우면 세션·소켓이 안 풀리고 상대는 끊김을 모른다.
        // Close 가 넣은 닫기는 아래 멈춤 신호보다 먼저 완료 포트에 들어가 먼저 처리된다.
        _sessionTracker.CloseAll();

        // Start() 전에 불려도(기동 실패 경로) 무해하다.
        _ioPool.Stop();
    }
}
