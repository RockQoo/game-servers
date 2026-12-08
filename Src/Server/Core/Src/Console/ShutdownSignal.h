#pragma once

namespace Core
{
    // Ctrl+C / Ctrl+Break 로 종료 콜백을 부른다. 콜백은 OS 가 만든 별도 스레드에서 돌아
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

    private:
        static BOOL WINAPI OnConsoleCtrl(DWORD ctrlType);
    };
}
