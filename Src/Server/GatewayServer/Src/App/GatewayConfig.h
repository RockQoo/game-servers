#pragma once

struct GatewayConfig
{
    uint16_t clientPort{9000};
    std::string worldHost{"127.0.0.1"};
    uint16_t worldPort{9100};
    size_t ioThreadCount{2};
};

// 설정 파일을 읽어 GatewayConfig 하나를 만든다.
//
// **기본값은 위 구조체에만 적는다** -- 읽는 쪽이 구조체의 현재 값을 그대로
// fallback 으로 넘기므로, 기본값이 두 군데에 적혀 갈리는 일이 없다.
// 없는 키는 기본값, 틀린 값(정수가 아니거나 범위 밖)은 예외로 기동을 멈춘다(ConfigFile::GetInt64).
// 오타 키는 WarnUnusedKeys 가 알린다.
[[nodiscard]] GatewayConfig LoadConfig(const std::string& path);
