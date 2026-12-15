#pragma once

#include "Server/Core/Src/Metrics/StripedCounters.h"

namespace Core
{
    // malloc 횟수가 아니라 "할당이 한두 번 생기는 자리"의 통과 횟수다(어느 자리가 튀는지 보려는 것, 기본 꺼짐).
    // 자리 이름은 게임을 모르는 말로 둔다(불변 규칙 1). Fanout·Entity 는 서버가 자기 개념에 붙여 쓴다.
    // 꺼져 있으면 Add 는 relaxed 읽기 + 분기 하나(원자 더하기 없음).
    // 한 번 = UnitOfWork 작업 단위·태스크 기록 하나, Db 인자·결과 행 하나, Fanout 받는 사람 목록 하나, Entity 서버 개체 하나.
    enum class EAllocSite : uint8_t
    {
        // 수신 본문 vector 가 커질 때만(프레임 수가 아니다)
        RecvPayload,
        SendFrame,
        LaneMessage,
        UnitOfWork,
        Session,
        Fanout,
        Entity,
        Db,
        Count,
    };

    [[nodiscard]] constexpr std::string_view ToString(const EAllocSite site) noexcept
    {
        switch (site)
        {
        case EAllocSite::RecvPayload: return "RecvPayload";
        case EAllocSite::SendFrame:   return "SendFrame";
        case EAllocSite::LaneMessage: return "LaneMessage";
        case EAllocSite::UnitOfWork:  return "UnitOfWork";
        case EAllocSite::Session:     return "Session";
        case EAllocSite::Fanout:      return "Fanout";
        case EAllocSite::Entity:      return "Entity";
        case EAllocSite::Db:          return "Db";
        case EAllocSite::Count:       break;
        }
        return "?";
    }

    inline constexpr size_t kAllocSiteCount = static_cast<size_t>(EAllocSite::Count);

    class AllocCounters final
    {
    public:
        using Values = std::array<uint64_t, kAllocSiteCount>;

        // 테스트는 Instance 대신 따로 만들어 쓴다.
        [[nodiscard]] static AllocCounters& Instance() noexcept
        {
            static AllocCounters s_instance;
            return s_instance;
        }

        AllocCounters() = default;
        AllocCounters(const AllocCounters&) = delete;
        AllocCounters& operator=(const AllocCounters&) = delete;

        // 레인·io 스레드 전에 한 번. 도중에 바꿔도 깨지지 않고 몇 번이 빠지거나 더해질 뿐이다.
        void SetEnabled(const bool isEnabled) noexcept { _counters.SetEnabled(isEnabled); }
        [[nodiscard]] bool IsEnabled() const noexcept { return _counters.IsEnabled(); }

        void Add(const EAllocSite site, const uint64_t count = 1) noexcept
        {
            _counters.Add(static_cast<size_t>(site), count);
        }

        // 읽는 쪽은 지표 스레드 하나만.
        [[nodiscard]] Values Take() noexcept { return _counters.Take(); }

    private:
        StripedCounters<kAllocSiteCount> _counters;
    };

    inline void CountAlloc(const EAllocSite site, const uint64_t count = 1) noexcept
    {
        AllocCounters::Instance().Add(site, count);
    }
}
