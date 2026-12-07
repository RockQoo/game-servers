#pragma once

#include "Server/Core/Src/Metrics/StripedCounters.h"

namespace Core
{
    // 할당이 일어나는 자리마다 몇 번 지나갔나(부하 측정 지표, 기본 꺼짐). malloc 횟수를 정확히 세는 것이 아니라
    // "이 자리를 한 번 지나면 힙 할당이 한두 번 생긴다"는 자리의 통과 횟수다 -- 초당 값이 어느 자리에서 크게 뛰는지 보려는 것이다.
    //
    // 자리 이름은 게임을 모르는 말로 둔다(불변 규칙 1). Fanout·Entity 는 서버가 자기 개념(시야 받는 사람 목록, 몬스터·룻)에 붙여 쓴다.
    //
    // **꺼짐 비용**: Add 는 켜짐 표시를 relaxed 로 한 번 읽고 분기한다(원자 더하기 없음). 켜면 스레드마다 자기 칸에 원자 더하기 하나
    // (StripedCounters -- 모든 레인이 한 계수기를 다투지 않는다).
    enum class EAllocSite : uint8_t
    {
        RecvPayload,   // 받은 본문 버퍼를 새로 잡음(Session::OnRecv -- 수신 한 번의 본문 vector 가 커질 때만, 프레임 수가 아니다)
        SendFrame,     // 보낼 프레임 하나 만들기(BuildFrame)
        LaneMessage,   // 레인 메시지 하나 + 본문(PushMsg)
        UnitOfWork,    // 작업 단위 하나·태스크 기록 하나
        Session,       // 연결 하나(Session 객체)
        Fanout,        // 받는 사람 목록 하나(통지 대상·주변 목록)
        Entity,        // 게임 개체 하나(서버가 정한다)
        Db,            // DB 인자 하나·결과 행 하나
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

        // 프로세스 하나에 하나(서버가 지표를 켤 때 SetEnabled). 테스트는 따로 만들어 쓴다.
        [[nodiscard]] static AllocCounters& Instance() noexcept
        {
            static AllocCounters s_instance;
            return s_instance;
        }

        AllocCounters() = default;
        AllocCounters(const AllocCounters&) = delete;
        AllocCounters& operator=(const AllocCounters&) = delete;

        // 서버가 뜰 때 한 번(레인·io 스레드 전). 도중에 바꿔도 깨지지는 않는다(그 사이 몇 번이 빠지거나 더해질 뿐).
        void SetEnabled(const bool enabled) noexcept { _counters.SetEnabled(enabled); }
        [[nodiscard]] bool IsEnabled() const noexcept { return _counters.IsEnabled(); }

        void Add(const EAllocSite site, const uint64_t count = 1) noexcept { _counters.Add(static_cast<size_t>(site), count); }

        // 지난번 부른 뒤로 더해진 양을 자리마다 꺼내고 비운다. 읽는 쪽은 지표 스레드 하나다.
        [[nodiscard]] Values Take() noexcept { return _counters.Take(); }

    private:
        StripedCounters<kAllocSiteCount> _counters;
    };

    // 할당 자리를 지났다. 꺼져 있으면 아무것도 하지 않는다.
    inline void CountAlloc(const EAllocSite site, const uint64_t count = 1) noexcept
    {
        AllocCounters::Instance().Add(site, count);
    }
}
