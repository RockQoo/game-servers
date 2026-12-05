#pragma once

#include "App/ZoneConfig.h"
#include "Data/MonsterTable.h"
#include "Handler/W2ZHandler.h"
#include "Zone/Zone.h"

#include "Server/Core/Src/Console/KeyBinder.h"
#include "Server/Core/Src/Console/ShutdownSignal.h"
#include "Server/Core/Src/Network/Service.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"

namespace Core
{
    class RepeatingTimer;
}

class TimerProcessor;

// 전체를 조립하는 곳. **레인이 다섯이고 주인이 서로 다르다**는 것이 이 파일에서 읽혀야 한다:
//
//   (소켓)     담당 존마다 World 링크 하나. 파이프라인 레인이 아니다
//   LB         owner = 링크의 zoneId    봉투를 깐다
//   BASIC      owner = playerId        판단·예약·입퇴장·콘텐츠
//   TICK       owner = 존 틱 주인      적분·경계 판정 (해시를 끄는 유일한 레인)
//   BROADCAST  owner = zoneId          팬아웃 전송
//   TIMER      owner = 고정 상수       만기 판정만
class ZoneApp
{
public:
    ZoneApp(ZoneConfig config, MonsterTable monsters);
    ~ZoneApp();

    void Run();
    void Stop();

private:
    void InitProducers();
    void SetupSignalHandling();

    // 담당 존 하나가 들고 있는 것. **연결이 존마다 하나라 링크도 여기 있다.**
    //
    // worldLink 를 unique_ptr 로 드는 이유: Zone 과 두 프로세서가 이 객체의 **참조**를
    // 들고 있어서 주소가 고정돼야 한다. vector 가 재할당되면 그 참조가 전부 매달린다.
    struct ZoneRuntime
    {
        std::unique_ptr<Core::SessionHolder> worldLink;
        Zone::SPtr zone;
        std::unique_ptr<W2ZHandler> handler;
    };

    ZoneConfig _config;

    // 몬스터 자리(MonsterSpawner)가 행의 주소를 들고 있으므로 존(_zones)보다 먼저 선언한다 -- 존보다 늦게 파괴된다.
    MonsterTable _monsters;

    // 존 서버는 클라이언트를 직접 accept 하지 않아서 Listener 가 없다 -- 나가는 연결뿐이다.
    Core::Service _network;

    std::vector<ZoneRuntime> _zones;

    // 소유권은 TIMER 레인에 있고 여기 남는 것은 포인터뿐이다. 타이머를 걸고 끄는 데 쓴다.
    TimerProcessor* _timerProcessor{nullptr};

    // F키 테스트 하네스. 콜백은 전용 입력 스레드에서 돈다(레인이 아니다).
    Core::KeyBinder _keyBinder;
    std::unique_ptr<Core::RepeatingTimer> _statsTimer;

    // 종료 요청. Stop() 은 시그널 핸들러(OS 가 만든 스레드)에서 불리고 Run() 이 이것을 기다린다 -- 네트워크를
    // 바로 멈추지 않고, Run() 이 레인과 송신을 비운 뒤에 멈추기 위해서다.
    std::mutex _stopMutex;
    std::condition_variable _stopCondition;
    bool _stopRequested{false};

    // **마지막 멤버다.** 가장 먼저 소멸하며 도는 Ctrl+C 콜백을 기다리므로, 콜백이 만지는 위 멤버들
    // (_stopMutex 등)이 그동안 살아 있다.
    Core::ShutdownSignal _shutdownSignal;
};
