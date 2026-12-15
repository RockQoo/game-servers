#pragma once

namespace Core
{
    // Install 뒤 크래시(처리 안 된 예외·terminate·abort·purecall·CRT 잘못된 인자)는 덤프 후 종료, Write 는 서버를 살린 채 덤프.
    // 덤프는 미리 만든 전용 스레드가 쓴다: 크래시 난 스레드는 요청만 하고 기다려 스택 오버플로에도
    // 쓸 수 있고 그 스레드 스택이 멈춘 그대로 남는다.
    // 디버거가 붙어 있으면 처리 안 된 예외는 디버거가 먼저 받는다.
    enum class EDumpKind : uint8_t
    {
        // 스레드·스택·전역 변수·핸들(수 MB). 크래시 기본
        Mini,
        // 프로세스 메모리 전체(GB 단위일 수 있음)
        Full,
    };

    enum class EDumpMethod : uint8_t
    {
        // copy-on-write 복사본에서 쓴다. 멈추는 것은 복사본을 뜨는 순간뿐(Full 도).
        Snapshot,
        // 쓰는 동안(Full 이면 수 초) 모든 스레드가 멈춘다.
        Direct,
    };

    struct CrashDumpOptions final
    {
        static constexpr std::chrono::milliseconds kDefaultAfterCrashTimeout{1000};

        std::filesystem::path directory = "dumps";
        EDumpKind crashKind = EDumpKind::Mini;
        // 크래시 덤프 뒤 덤프 전용 스레드가 부른다(로그 flush 등). afterCrashTimeout 을 넘으면 기다리지 않는다:
        // 크래시 난 스레드가 로그 잠금을 쥔 채 죽었으면 flush 가 영원히 끝나지 않는다.
        void (*afterCrash)() = nullptr;
        std::chrono::milliseconds afterCrashTimeout{kDefaultAfterCrashTimeout};
    };

    class CrashDump final
    {
    public:
        CrashDump() = delete;

        // 프로세스 시작 때 한 번(두 번 부르면 CoreException).
        static void Install(const CrashDumpOptions& options);

        [[nodiscard]] static bool IsInstalled() noexcept;

        // 실패면 빈 경로. 다 쓸 때까지 부른 스레드가 기다린다(레인 안에서 부르면 그 레인이 멈춘다).
        static std::filesystem::path Write(EDumpKind kind, std::string_view reason,
                                           EDumpMethod method = EDumpMethod::Snapshot);
    };
}
