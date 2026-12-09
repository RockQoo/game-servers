#pragma once

// 표준 헤더는 전부 여기서만 include 한다. 5개 프로젝트(Core·Gateway·World·Zone·Bot) pch 의 표준 헤더 목록이 같아야 한다(Core 공개 헤더가 남의 pch 로 컴파일된다).
// <sql.h>·<bcrypt.h> 는 매크로가 많고 Db/ 몇 파일만 써서 그 파일에 둔다. 소켓 헤더는 Session.h 등이 멤버로 들어 여기 둔다.
// 순서: 표준 헤더가 아래 프로젝트 헤더보다 먼저 와야 한다(LogProxy.h 가 <fstream> 을 못 본 채 파싱된 적이 있다).
// 프로젝트 헤더는 PCH 를 자주 무효화해 넣지 않고, 거의 안 바뀌는 아래 셋만 예외다.
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cassert>
#include <charconv>
#include <chrono>
#include <cmath>
#include <concepts>
#include <condition_variable>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <exception>
#include <expected>
#include <filesystem>
#include <flat_map>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <mdspan>
#include <memory>
#include <mutex>
#include <numbers>
#include <numeric>
#include <optional>
#include <queue>
#include <random>
#include <ranges>
#include <shared_mutex>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
// <winsock2.h> 가 <windows.h> 보다 먼저: 반대면 옛 <winsock.h> 가 끌려와 정의가 겹친다.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <windows.h>

#include "Server/Core/Src/Base/BasicTypes.h"

#include "Server/Core/Src/Log/LogProxy.h"

// 카테고리는 Core 것이 아니라 서버·도구가 공유하는 Common::ELogCategory 를 쓴다.
#include "Server/Common/Src/LogCategory.h"
