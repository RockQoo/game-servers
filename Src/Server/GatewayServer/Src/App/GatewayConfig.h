#pragma once

#include "Server/Common/Gen/Limit.h"

struct GatewayConfig
{
    uint16_t clientPort{9000};
    std::string worldHost{"127.0.0.1"};
    uint16_t worldPort{9100};
    size_t ioThreadCount{2};

    // 프레임 본문 상한(바이트). 두 값의 쓰임:
    //   maxClientBodyBytes  클라이언트가 보내는 본문(= 클라이언트 포트에서 받는 것, packet.max_client_body_bytes, 기본 64KB)
    //   maxBodyBytes        그 밖 전부(World 링크 양방향 + 클라이언트에게 보내는 것, packet.max_body_bytes, 기본 1MB)
    // 최소는 각각 Common::kMaxClientSendBodyBytes·kMaxFrameBodyBytes(GatewayConfig.cpp 주석).
    uint32_t maxClientBodyBytes{static_cast<uint32_t>(Common::kMaxClientSendBodyBytes)};
    uint32_t maxBodyBytes{static_cast<uint32_t>(Common::kMaxFrameBodyBytes)};
};

// 설정 파일을 읽어 GatewayConfig 하나를 만든다.
//
// **기본값은 위 구조체에만 적는다** -- 읽는 쪽이 구조체의 현재 값을 그대로
// fallback 으로 넘기므로, 기본값이 두 군데에 적혀 갈리는 일이 없다.
// 없는 키는 기본값, 틀린 값(정수가 아니거나 범위 밖)은 예외로 기동을 멈춘다(ConfigFile::GetInt64).
// 오타 키는 WarnUnusedKeys 가 알린다.
[[nodiscard]] GatewayConfig LoadConfig(const std::string& path);
