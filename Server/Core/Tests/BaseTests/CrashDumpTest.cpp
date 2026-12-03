#include <gtest/gtest.h>

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CrashDump.h"

// CrashDump 는 프로세스에 한 번만 설치되므로, 설치하는 시험은 죽음 테스트(자식 프로세스) 안에서 한다.
// 자식은 덤프를 남긴 뒤 정해진 종료 코드로 끝나고, 부모는 종료 코드와 파일을 확인한다.
namespace
{
    using Core::CrashDump;
    using Core::EDumpKind;
    using Core::EDumpMethod;

    constexpr int kAbortCode = static_cast<int>(0xE0007E71);
    constexpr int kTerminateCode = static_cast<int>(0xE0007E70);
    constexpr int kAccessViolation = static_cast<int>(0xC0000005);

    class CrashDumpTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            const auto* const info = ::testing::UnitTest::GetInstance()->current_test_info();
            // PID 를 넣지 않는다: 죽음 테스트의 자식은 PID 가 달라 부모가 다른 폴더를 보게 된다.
            _directory = std::filesystem::temp_directory_path() /
                         std::format("game-servers-dumps-{}", info->name());
            std::filesystem::remove_all(_directory);
            GTEST_FLAG_SET(death_test_style, "threadsafe");
        }

        void TearDown() override
        {
            std::error_code error;
            std::filesystem::remove_all(_directory, error);
        }

        [[nodiscard]] std::vector<std::filesystem::path> Dumps() const
        {
            std::vector<std::filesystem::path> files;
            if (std::filesystem::exists(_directory))
            {
                for (const auto& entry : std::filesystem::directory_iterator(_directory))
                {
                    if (entry.path().extension() == ".dmp" && entry.file_size() > 0)
                    {
                        files.push_back(entry.path());
                    }
                }
            }
            return files;
        }

        void Install() const
        {
            Core::CrashDumpOptions options;
            options.directory = _directory;
            CrashDump::Install(options);
        }

        std::filesystem::path _directory;
    };

    TEST(CrashDumpBeforeInstallTest, WriteBeforeInstallThrows)
    {
        // 이 프로세스(부모)에서는 아무도 Install 하지 않는다.
        ASSERT_FALSE(CrashDump::IsInstalled());
        EXPECT_THROW(static_cast<void>(CrashDump::Write(EDumpKind::Mini, "x")), Core::CoreException);
    }

    // 살아 있는 프로세스 덤프: 파일이 생기고 프로세스는 계속 돈다. 이름의 reason 은 안전한 문자만 남는다.
    TEST_F(CrashDumpTest, ManualWriteLeavesFileAndProcessContinues)
    {
        EXPECT_EXIT(
            {
                Install();
                const auto snapshot = CrashDump::Write(EDumpKind::Mini, "manual dump!", EDumpMethod::Snapshot);
                const auto direct = CrashDump::Write(EDumpKind::Mini, "manual dump!", EDumpMethod::Direct);
                const bool ok = !snapshot.empty() && !direct.empty() && snapshot != direct &&
                                std::filesystem::file_size(snapshot) > 0 &&
                                snapshot.filename().wstring().find(L"manual_dump_") != std::wstring::npos;
                std::exit(ok ? 0 : 1);
            },
            ::testing::ExitedWithCode(0), "");
        EXPECT_EQ(Dumps().size(), 2u) << "같은 초에 같은 이유로 남겨도 덮어쓰지 않고 _2 를 붙인다";
    }

    TEST_F(CrashDumpTest, InstallTwiceThrows)
    {
        EXPECT_EXIT(
            {
                Install();
                try
                {
                    Install();
                }
                catch (const Core::CoreException&)
                {
                    std::exit(0);
                }
                std::exit(1);
            },
            ::testing::ExitedWithCode(0), "");
    }

    // 접근 위반은 다른 스레드에서 낸다: 테스트 스레드에서는 gtest 가 SEH 로 먼저 잡아 처리기까지 오지 않는다.
    // 실제 서버도 크래시는 레인·I/O 스레드에서 난다.
    TEST_F(CrashDumpTest, AccessViolationLeavesDumpAndExitsWithExceptionCode)
    {
        EXPECT_EXIT(
            {
                Install();
                std::thread([] {
                    volatile int* nullPointer = nullptr;
                    *nullPointer = 1;
                }).join();
            },
            ::testing::ExitedWithCode(kAccessViolation), "");
        EXPECT_EQ(Dumps().size(), 1u);
    }

    // 다른 스레드의 abort(레인 안의 std::abort 같은)도 SIGABRT 처리기로 잡혀 덤프가 남는다.
    TEST_F(CrashDumpTest, AbortOnOtherThreadLeavesDump)
    {
        EXPECT_EXIT(
            {
                Install();
                std::thread([] { std::abort(); }).join();
            },
            ::testing::ExitedWithCode(kAbortCode), "");
        EXPECT_EQ(Dumps().size(), 1u);
    }

    TEST_F(CrashDumpTest, TerminateLeavesDump)
    {
        EXPECT_EXIT(
            {
                Install();
                std::terminate();
            },
            ::testing::ExitedWithCode(kTerminateCode), "");
        EXPECT_EQ(Dumps().size(), 1u);
    }

    // 크래시 뒤 afterCrash(로그 flush 자리)가 불린다: 콜백이 표시 파일을 남기는지로 확인한다.
    TEST_F(CrashDumpTest, AfterCrashCallbackRuns)
    {
        static std::filesystem::path s_marker;
        s_marker = _directory / "after-crash.txt";
        EXPECT_EXIT(
            {
                Core::CrashDumpOptions options;
                options.directory = _directory;
                options.afterCrash = [] { std::ofstream(s_marker) << "flushed"; };
                CrashDump::Install(options);
                std::abort();
            },
            ::testing::ExitedWithCode(kAbortCode), "");
        EXPECT_TRUE(std::filesystem::exists(s_marker));
    }
}
