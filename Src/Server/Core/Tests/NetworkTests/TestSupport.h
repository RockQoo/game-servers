#pragma once

#include "Server/Core/Src/Network/IPacketHandler.h"
#include "Server/Core/Src/Packet/PacketHeader.h"
#include "Server/Core/Src/Packet/PacketFramer.h"

// Network 테스트 도구: 블로킹 Winsock 클라이언트(서버 반대편)와 콜백을 적어 두는 핸들러.
// 클라이언트를 Core 로 만들지 않는 이유: 시험 대상 코드로 시험 대상을 확인하면 같은 버그가 양쪽에서 가려진다.
namespace TestSupport
{
    // 테스트마다 다른 포트(닫힌 연결의 TIME_WAIT 와 겹치지 않게). 프로세스마다 시작점을 흩뜨린다.
    [[nodiscard]] inline uint16_t NextPort()
    {
        static std::atomic<uint16_t> s_next{static_cast<uint16_t>(42000 + (::GetCurrentProcessId() % 400) * 20)};
        return s_next.fetch_add(1);
    }

    template <typename F>
    bool TryWaitUntil(F&& condition, const std::chrono::milliseconds timeout = std::chrono::seconds{5})
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!condition())
        {
            if (std::chrono::steady_clock::now() > deadline)
            {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        return true;
    }

    // 시험 서버의 기본 본문 상한(받기·보내기 1MB). 상한을 시험하는 테스트만 다른 값을 준다.
    inline constexpr uint32_t kTestBodyLimit = 1024 * 1024;
    inline constexpr Core::PacketLimits kTestLimits{.maxReceiveBody = kTestBodyLimit, .maxSendBody = kTestBodyLimit};

    struct Frame
    {
        uint16_t id{};
        std::vector<byte> payloadBytes;
    };

    class RawClient final
    {
    public:
        using UPtr = std::unique_ptr<RawClient>;

        RawClient()
        {
            WSADATA data{};
            static_cast<void>(::WSAStartup(MAKEWORD(2, 2), &data));
        }

        ~RawClient()
        {
            Close();
            ::WSACleanup();
        }

        RawClient(const RawClient&) = delete;
        RawClient& operator=(const RawClient&) = delete;

        // 리스너가 막 뜬 직후일 수 있어 잠깐 다시 시도한다.
        [[nodiscard]] bool TryConnect(const uint16_t port,
                                      const std::chrono::milliseconds timeout = std::chrono::seconds{3})
        {
            const auto deadline = std::chrono::steady_clock::now() + timeout;
            for (;;)
            {
                _socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
                sockaddr_in address{};
                address.sin_family = AF_INET;
                address.sin_port = ::htons(port);
                ::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
                if (::connect(_socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0)
                {
                    const BOOL noDelay = TRUE;
                    ::setsockopt(_socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay),
                                 sizeof(noDelay));
                    SetReceiveTimeout(std::chrono::seconds{5});
                    return true;
                }
                Close();
                if (std::chrono::steady_clock::now() > deadline)
                {
                    return false;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds{20});
            }
        }

        void SetReceiveTimeout(const std::chrono::milliseconds timeout) const
        {
            const auto ms = static_cast<DWORD>(timeout.count());
            ::setsockopt(_socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ms), sizeof(ms));
        }

        void SetReceiveBuffer(const int32_t bytes) const
        {
            ::setsockopt(_socket, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&bytes), sizeof(bytes));
        }

        [[nodiscard]] bool TrySendAll(const std::span<const byte> data) const
        {
            size_t sent = 0;
            while (sent < data.size())
            {
                const auto chunk = static_cast<int32_t>(std::min<size_t>(data.size() - sent, 64 * 1024));
                const int32_t result = ::send(_socket, reinterpret_cast<const char*>(data.data() + sent), chunk, 0);
                if (result <= 0)
                {
                    return false;
                }
                sent += static_cast<size_t>(result);
            }
            return true;
        }

        [[nodiscard]] bool TrySendFrame(const uint16_t id, const std::span<const byte> payloadBytes) const
        {
            // 시험 클라이언트는 상한 없이 만든다(서버가 받기 상한으로 끊는지를 보려고 일부러 큰 것도 보낸다).
            return TrySendAll(Core::BuildFrame(id, payloadBytes, std::numeric_limits<uint32_t>::max()));
        }

        [[nodiscard]] bool TryReceiveExact(const std::span<byte> outBytes) const
        {
            size_t received = 0;
            while (received < outBytes.size())
            {
                const int32_t result = ::recv(_socket, reinterpret_cast<char*>(outBytes.data() + received),
                                              static_cast<int32_t>(outBytes.size() - received), 0);
                if (result <= 0)
                {
                    return false;
                }
                received += static_cast<size_t>(result);
            }
            return true;
        }

        [[nodiscard]] std::optional<Frame> ReceiveFrame() const
        {
            Core::PacketHeader header{};
            if (!TryReceiveExact(std::span(reinterpret_cast<byte*>(&header), sizeof(header))))
            {
                return std::nullopt;
            }
            Frame frame{header.id, std::vector<byte>(header.bodySize)};
            if (!TryReceiveExact(frame.payloadBytes))
            {
                return std::nullopt;
            }
            return frame;
        }

        // 상대가 연결을 닫았는가(recv 가 0 또는 연결 오류). 시간 안에 아무 일도 없으면 false.
        [[nodiscard]] bool TryWaitForPeerClose(const std::chrono::milliseconds timeout = std::chrono::seconds{3}) const
        {
            SetReceiveTimeout(timeout);
            std::array<char, 256> sinkBytes{};
            for (;;)
            {
                const int32_t result = ::recv(_socket, sinkBytes.data(), static_cast<int32_t>(sinkBytes.size()), 0);
                if (result == 0)
                {
                    return true;
                }
                if (result < 0)
                {
                    const auto error = ::WSAGetLastError();
                    return error == WSAECONNRESET || error == WSAECONNABORTED;
                }
            }
        }

        void Close()
        {
            if (_socket != INVALID_SOCKET)
            {
                ::closesocket(_socket);
                _socket = INVALID_SOCKET;
            }
        }

    private:
        SOCKET _socket{INVALID_SOCKET};
    };

    // 콜백을 적어 두는 핸들러. 콜백은 I/O 스레드에서 오므로 잠금으로 보호한다.
    class RecordingHandler : public Core::IPacketHandler
    {
    public:
        using UPtr = std::unique_ptr<RecordingHandler>;
        using OnPacketCallback =
            std::function<void(const Core::Session::SPtr&, const Core::PacketHeader&, std::span<const byte>)>;

        void OnSessionOpened(const Core::Session::SPtr& session) override
        {
            const std::lock_guard lock(_mutex);
            _sessions.push_back(session);
            _openedCount.fetch_add(1);
        }

        void OnPacket(const Core::Session::SPtr& session,const Core::PacketHeader& header,
                      const std::span<const byte> payloadBytes) override
        {
            {
                const std::lock_guard lock(_mutex);
                _frames.push_back(Frame{header.id, {payloadBytes.begin(), payloadBytes.end()}});
                _packetThreads.insert(std::this_thread::get_id());
            }
            _packetCount.fetch_add(1);
            if (_shouldEcho)
            {
                session->TrySendPacket(header.id, payloadBytes);
            }
            if (_onPacket)
            {
                _onPacket(session, header, payloadBytes);
            }
        }

        void OnClosed(const Core::Session::SPtr& session,const std::error_code& reason) override
        {
            {
                const std::lock_guard lock(_mutex);
                _closedIds.push_back(session->Id());
                _closedLocallyFlags.push_back(Core::IsClosedLocally(reason));
            }
            _closedCount.fetch_add(1);
        }

        [[nodiscard]] Core::Session::SPtr Session(const size_t index) const
        {
            const std::lock_guard lock(_mutex);
            return index < _sessions.size() ? _sessions[index] : nullptr;
        }

        [[nodiscard]] std::vector<Frame> Frames() const
        {
            const std::lock_guard lock(_mutex);
            return _frames;
        }

        [[nodiscard]] std::vector<Core::SessionId> ClosedIds() const
        {
            const std::lock_guard lock(_mutex);
            return _closedIds;
        }

        // 닫힘 통지 순서대로 Core::IsClosedLocally(이유).
        [[nodiscard]] std::vector<bool> ClosedLocally() const
        {
            const std::lock_guard lock(_mutex);
            return _closedLocallyFlags;
        }

        // 세션 참조를 놓는다(테스트 끝에 Session 이 서비스보다 오래 살지 않게).
        void Reset()
        {
            const std::lock_guard lock(_mutex);
            _sessions.clear();
        }

        [[nodiscard]] int32_t OpenedCount() const noexcept { return _openedCount.load(); }

        [[nodiscard]] int32_t PacketCount() const noexcept { return _packetCount.load(); }

        [[nodiscard]] int32_t ClosedCount() const noexcept { return _closedCount.load(); }

        // 받은 패킷을 그대로 돌려보낸다. 세션이 열리기 전에 정한다.
        void SetEcho(const bool shouldEcho) noexcept { _shouldEcho = shouldEcho; }

        // OnPacket 이 기록 뒤에 부른다(I/O 스레드). 세션이 열리기 전에 정한다.
        void SetOnPacket(OnPacketCallback callback) { _onPacket = std::move(callback); }

    private:
        std::atomic<int32_t> _openedCount{0};
        std::atomic<int32_t> _packetCount{0};
        std::atomic<int32_t> _closedCount{0};
        bool _shouldEcho{false};
        OnPacketCallback _onPacket;
        mutable std::mutex _mutex;
        std::vector<Core::Session::SPtr> _sessions;
        std::vector<Frame> _frames;
        std::vector<Core::SessionId> _closedIds;
        std::vector<bool> _closedLocallyFlags;
        std::unordered_set<std::thread::id> _packetThreads;
    };

    [[nodiscard]] inline std::vector<byte> Bytes(const std::string_view text)
    {
        const auto* const begin = reinterpret_cast<const byte*>(text.data());
        return {begin, begin + text.size()};
    }

    template <typename T>
    [[nodiscard]] std::vector<byte> BytesOf(const T& value)
    {
        const auto* const begin = reinterpret_cast<const byte*>(&value);
        return {begin, begin + sizeof(T)};
    }
}
