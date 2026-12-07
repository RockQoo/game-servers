#include "AllocFailure.h"

#include <cstdlib>
#include <new>

// 이 테스트 실행 파일의 전역 operator new/delete 를 바꾼다(표준이 허용하는 교체). 주입이 없으면 malloc/free 그대로다.
// new[]·nothrow 판은 기본 구현이 이 operator new 를 부르므로 따로 두지 않는다. 정렬 판(align_val_t)은 손대지 않는다.
namespace
{
    thread_local int t_skip = 0;
    thread_local int t_fail = 0;
}

namespace TestSupport
{
    void FailAllocations(const int skip, const int count) noexcept
    {
        t_skip = skip;
        t_fail = count;
    }

    int PendingAllocationFailures() noexcept
    {
        return t_fail;
    }

    void StopFailingAllocations() noexcept
    {
        t_skip = 0;
        t_fail = 0;
    }
}

void* operator new(const std::size_t size)
{
    if (t_fail > 0)
    {
        if (t_skip > 0)
        {
            --t_skip;
        }
        else
        {
            --t_fail;
            throw std::bad_alloc();
        }
    }

    if (void* const memory = std::malloc(size == 0 ? 1 : size))
    {
        return memory;
    }
    throw std::bad_alloc();
}

void operator delete(void* const memory) noexcept
{
    std::free(memory);
}

void operator delete(void* const memory, std::size_t) noexcept
{
    std::free(memory);
}
