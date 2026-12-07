#pragma once

namespace Core
{
    // `key = value` 한 줄짜리 설정 파일.
    //
    //   # 로 시작하거나 공백 뒤에 오는 # 부터는 주석
    //   중첩은 점으로 평탄화한다  ->  pools.player_threads = 8
    //
    // **왜 파서를 직접 만들었나**: 이 저장소는 외부 라이브러리 없이 표준 C++와 Windows API만
    // 쓰고, 설정 파일 하나 읽자고 그 조건을 깨지 않으려는 것이다. TOML/JSON/YAML 은 표준 C++에 파서가
    // 없어 셋 다 라이브러리를 가져와야 한다.
    //
    // **없는 키와 틀린 값의 처리가 다르다.**
    //   없는 키  -> 호출부가 준 기본값을 쓴다(설정 파일이 아예 없어도 뜬다)
    //   틀린 값  -> 던진다. 기본값으로 덮으면 "왜 9200이 아니라 9100에 붙지"를 런타임에 추적하게 된다
    class ConfigFile
    {
    public:
        // 파일이 없으면 빈 상태로 돌아온다 -- 그 판단(경고만 할지 끝낼지)은 호출부 몫이다.
        [[nodiscard]] static ConfigFile Load(const std::string& path);

        [[nodiscard]] bool IsLoaded() const noexcept { return _loaded; }

        [[nodiscard]] std::string GetString(const std::string_view key, const std::string_view fallback) const;
        [[nodiscard]] uint16_t GetPort(const std::string_view key, const uint16_t fallback) const;
        [[nodiscard]] size_t GetSize(const std::string_view key, const size_t fallback) const;
        [[nodiscard]] std::chrono::milliseconds GetMilliseconds(const std::string_view key,
                                                                 const std::chrono::milliseconds fallback) const;
        [[nodiscard]] std::chrono::microseconds GetMicroseconds(const std::string_view key,
                                                                 const std::chrono::microseconds fallback) const;

        // 주기 하나를 읽는다: 0(끔)이거나 [minValue, maxValue] 안이어야 한다. 그 밖(1 ~ minValue - 1 포함)이면 던진다 --
        // "끌 수 있지만 켜면 너무 짧으면 안 되는" 주기(부하 지표 intervals.perf_ms 등)에 쓴다.
        [[nodiscard]] std::chrono::milliseconds GetMillisecondsOrOff(const std::string_view key,
                                                                      const std::chrono::milliseconds fallback,
                                                                      const std::chrono::milliseconds minValue,
                                                                      const std::chrono::milliseconds maxValue) const;

        // 정수 하나를 [minValue, maxValue] 안에서 읽는다. 정수가 아니거나 범위 밖이면 던진다(위 Get* 이 모두 이것을 쓴다).
        [[nodiscard]] int64_t GetInt64(const std::string_view key, const int64_t fallback,
                                        const int64_t minValue, const int64_t maxValue) const;

        // 파일에는 있는데 아무도 읽지 않은 키를 경고로 남긴다. **오타를 잡는 유일한 수단**이다 --
        // `pool.player_threads`라고 잘못 적으면 그냥 기본값으로 뜨고 아무 증상이 없다.
        void WarnUnusedKeys() const;

    private:
        [[nodiscard]] const std::string* Find(const std::string_view key) const;

        std::unordered_map<std::string, std::string> _values;

        // 읽힌 키 기록용이라 const 메서드에서 채운다.
        mutable std::unordered_set<std::string> _used;

        std::string _path;
        bool _loaded{false};
    };
}
