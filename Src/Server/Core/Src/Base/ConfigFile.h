#pragma once

namespace Core
{
    // `key = value` 줄 파일(# 주석, 중첩은 `pools.player_threads` 처럼 점으로). 외부 라이브러리 없이
    // 가려고 직접 파싱한다. 없는 키는 호출부 기본값, 틀린 값은 던진다(기본값으로 덮으면 원인 추적이 어렵다).
    class ConfigFile
    {
    public:
        // 파일이 없으면 빈 상태로 돌아온다(경고만 할지 끝낼지는 호출부 몫).
        [[nodiscard]] static ConfigFile Load(const std::string& path);

        [[nodiscard]] bool IsLoaded() const noexcept { return _isLoaded; }

        [[nodiscard]] std::string GetString(const std::string_view key, const std::string_view fallback) const;
        [[nodiscard]] uint16_t GetPort(const std::string_view key, const uint16_t fallback) const;
        [[nodiscard]] size_t GetSize(const std::string_view key, const size_t fallback) const;
        [[nodiscard]] std::chrono::milliseconds GetMilliseconds(const std::string_view key,
                                                                 const std::chrono::milliseconds fallback) const;
        [[nodiscard]] std::chrono::microseconds GetMicroseconds(const std::string_view key,
                                                                 const std::chrono::microseconds fallback) const;

        // 0(끔)이거나 [minValue, maxValue] 안이어야 한다(1 ~ minValue - 1 도 던진다).
        [[nodiscard]] std::chrono::milliseconds GetMillisecondsOrOff(const std::string_view key,
                                                                      const std::chrono::milliseconds fallback,
                                                                      const std::chrono::milliseconds minValue,
                                                                      const std::chrono::milliseconds maxValue) const;

        // 정수가 아니거나 범위 밖이면 던진다.
        [[nodiscard]] int64_t GetInt64(const std::string_view key, const int64_t fallback,
                                        const int64_t minValue, const int64_t maxValue) const;

        // 실수가 아니거나(nan·inf 포함) 범위 밖이면 던진다.
        [[nodiscard]] double GetDouble(const std::string_view key, const double fallback,
                                       const double minValue, const double maxValue) const;

        // 키 오타를 잡는 유일한 수단이다: 잘못 적은 키는 기본값으로 뜨고 아무 증상이 없다.
        void WarnUnusedKeys() const;

    private:
        [[nodiscard]] const std::string* Find(const std::string_view key) const;

        std::unordered_map<std::string, std::string> _values;

        mutable std::unordered_set<std::string> _usedKeys;

        std::string _path;
        bool _isLoaded{false};
    };
}
