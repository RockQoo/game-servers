#pragma once

namespace Core
{
    // Ctrl+C / Ctrl+Break 를 받아 종료 콜백을 부른다(SetConsoleCtrlHandler).
    //
    // **콜백은 OS 가 만든 별도 스레드에서 돈다.** 그래서 콜백은 서버의 Stop() 처럼 "다른 스레드에서
    // 불러도 되는" 함수만 불러야 한다.
    //
    // 프로세스에 하나만 둔다(App 멤버). 소멸하면 처리기를 떼고, 도는 중인 콜백이 끝날 때까지 기다린다 --
    // 그래서 App 의 **마지막 멤버**로 둬야 콜백이 이미 사라진 App 을 만지지 않는다.
    class ShutdownSignal
    {
    public:
        using Callback = std::function<void(std::string_view signalName)>;

        ShutdownSignal() = default;
        ~ShutdownSignal();

        ShutdownSignal(const ShutdownSignal&) = delete;
        ShutdownSignal& operator=(const ShutdownSignal&) = delete;

        void Install(Callback callback);

    private:
        static BOOL WINAPI OnConsoleCtrl(DWORD ctrlType);
    };
}
