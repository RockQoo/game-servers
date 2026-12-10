#pragma once

namespace Core
{
    // Ctrl+C / Ctrl+Break / 창 닫기·로그오프·시스템 종료로 종료 콜백을 부른다. 콜백은 OS 가 만든 별도 스레드에서 돌아
    // 다른 스레드에서 불러도 되는 함수(Stop() 등)만 불러야 한다.
    // 프로세스에 하나, App 의 마지막 멤버로 둔다: 소멸이 도는 중인 콜백을 기다리므로 콜백이 사라진 App 을 만지지 않게.
    class ShutdownSignal
    {
    public:
        using Callback = std::function<void(std::string_view signalName)>;

        ShutdownSignal() = default;
        ~ShutdownSignal();

        ShutdownSignal(const ShutdownSignal&) = delete;
        ShutdownSignal& operator=(const ShutdownSignal&) = delete;

        void Install(Callback callback);

        // 서버 공통: 받은 시그널을 Info 로그로 남기고 stop 을 부른다.
        void InstallStop(std::function<void()> stop);

        // 종료 절차(큐 비우기·DB 쓰기·로그 비우기)를 다 마친 뒤 부른다. 창 닫기 처리기가 이것을 기다렸다가 돌아가야
        // OS 가 프로세스를 끝낸다. 부르지 못하고 소멸해도 소멸자가 대신 알린다.
        void MarkFinished() const;

    private:
        static BOOL WINAPI OnConsoleCtrl(DWORD ctrlType);
    };
}
