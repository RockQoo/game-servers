#pragma once

#include "Server/Common/Gen/BotWorld.h"
#include "Server/Core/Src/Network/IPacketHandler.h"

// World 링크(포트 ports.bot). World 가 넘긴 오프라인 시작을 상자에 쌓고, 틱 스레드(BotManager)가 꺼내 간다.
// 링크가 끊기면 이미 들어간 오프라인 봇은 그대로 둔다(게임 접속은 Gateway 로 따로 있다). 다시 붙으면 개발 봇 이름을 다시 알린다.
class W2BHandler final : public Core::IPacketHandler
{
public:
    void OnSessionOpened(const Core::Session::SPtr& session) override;
    void OnPacket(const Core::Session::SPtr& session, const Core::PacketHeader& header,
                  std::span<const byte> payload) override;
    void OnClosed(const Core::Session::SPtr& session, const std::error_code& reason) override;

    struct Taken
    {
        Core::Session::SPtr link;
        // 링크가 새로 열릴 때마다 오른다. 틱 스레드가 바뀐 것을 보고 개발 봇 이름을 다시 보낸다.
        uint64_t generation{0};
        // World 가 개발 봇 이름을 다 기억했다고 답한 링크의 generation(없으면 0).
        uint64_t confirmedGeneration{0};
        std::vector<Common::W2BOfflineStart> starts;
    };

    // 틱 스레드. 잠금 한 번에 함께 꺼낸다.
    [[nodiscard]] Taken Take();

    [[nodiscard]] bool HasLink();

private:
    std::mutex _mutex;
    Core::Session::SPtr _link;
    uint64_t _generation{0};
    uint64_t _confirmedGeneration{0};
    std::vector<Common::W2BOfflineStart> _starts;
};
