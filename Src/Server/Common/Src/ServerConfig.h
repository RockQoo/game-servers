#pragma once

#include "Server/Common/Src/ContentLimit.h"

#include "Server/Core/Src/Base/ConfigFile.h"

// 서버 설정 읽기에서 여러 서버가 같이 쓰는 부분.
namespace Common
{
    // 파일이 없으면 경고 한 줄 뒤 빈 상태로 돌아온다(모든 키가 기본값).
    [[nodiscard]] inline Core::ConfigFile LoadConfigFile(const std::string& path)
    {
        auto file = Core::ConfigFile::Load(path);
        if (!file.IsLoaded())
        {
            LOG.Warning(ELogCategory::General, "설정 파일이 없어 기본값으로 뜬다").KV("Path", path);
        }
        return file;
    }

    // 본문 상한 키. 최소가 Common 상수인 이유: CodeGen 의 패킷 예산과 콘텐츠의 바이트 예산(입장 우편 자르기 등)을 컴파일 시간에
    // 그 상수로 계산하므로, 설정이 더 작으면 검사를 통과한 패킷이 받는 쪽에서 끊긴다. 그래서 설정은 올릴 수만 있다.
    [[nodiscard]] inline uint32_t ReadMaxBodyBytes(const Core::ConfigFile& file, const std::string_view key,
                                                   const uint32_t fallback, const int64_t minBytes)
    {
        return static_cast<uint32_t>(file.GetInt64(key, fallback, minBytes, kMaxConfigBodyBytes));
    }
}
