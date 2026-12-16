#include "pch.h"
#include "App/ZoneApp.h"
#include "Server/Core/Src/Base/ServerMain.h"

#include "App/ZoneConfig.h"
#include "Data/GameData.h"

#include "Server/Common/Src/NodeId.h"
#include "Server/Core/Src/Base/RUID.h"

namespace
{
    // zoneId 0 은 "존 없음" 예약값이다. 표에 없는 번호는 GameData::Load 뒤에 main 이 멈춘다.
    struct ZoneListParseResult
    {
        std::vector<Common::ZoneId> zoneIds;
        // 로거 초기화가 파싱보다 뒤라(로그 파일명이 존 목록으로 정해진다) main 이 초기화 후에 경고로 남긴다.
        std::vector<std::string> rejectedTokens;
    };

    ZoneListParseResult ParseZoneList(const std::string& zoneIdListArg)
    {
        ZoneListParseResult result;
        std::stringstream ss(zoneIdListArg);
        std::string token;
        while (std::getline(ss, token, ','))
        {
            if (token.empty())
            {
                continue;
            }

            // 던지지 않는 파싱을 쓴다: 로거 초기화와 try 블록보다 앞이라 던지면 이유 없이 죽는다.
            uint32_t zoneId = 0;
            const auto [end, errc] = std::from_chars(token.data(), token.data() + token.size(), zoneId);
            // 같은 존을 두 번 맡으면("1,1") 같은 id 의 존이 둘 생겨 World 등록이 겹친다.
            if (errc != std::errc{} || end != token.data() + token.size() || zoneId == 0
                || std::ranges::contains(result.zoneIds, Common::ZoneId{zoneId}))
            {
                result.rejectedTokens.push_back(token);
                continue;
            }
            result.zoneIds.push_back(Common::ZoneId{zoneId});
        }
        return result;
    }

    // 실행 인자: [담당 zoneId 목록 "1,2"] [설정 파일] [--channel=N(어디에 와도 된다)].
    struct CommandLine
    {
        std::vector<std::string_view> positionalArgs;
        uint16_t channelValue = Common::kFirstChannel.Value();
        bool isChannelValid = true;
    };

    CommandLine ParseCommandLine(const std::span<char* const> arguments)
    {
        CommandLine commandLine;
        constexpr std::string_view kChannelOption = "--channel=";
        for (const std::string_view arg : arguments)
        {
            if (!arg.starts_with(kChannelOption))
            {
                commandLine.positionalArgs.push_back(arg);
                continue;
            }
            const auto value = arg.substr(kChannelOption.size());
            const auto [end, errc] =
                std::from_chars(value.data(), value.data() + value.size(), commandLine.channelValue);
            commandLine.isChannelValid =
                errc == std::errc{} && end == value.data() + value.size() && commandLine.channelValue != 0;
        }
        return commandLine;
    }

    std::string LogFileSuffix(const std::vector<Common::ZoneId>& zoneIds, const Common::ChannelId channel)
    {
        std::string zoneIdSuffix;
        for (const auto zoneId : zoneIds)
        {
            if (!zoneIdSuffix.empty())
            {
                zoneIdSuffix += "_";
            }
            zoneIdSuffix += std::to_string(zoneId.Value());
        }
        if (zoneIdSuffix.empty())
        {
            zoneIdSuffix = "none";
        }
        // 1채널은 예전 파일 이름 그대로 둔다(zone_server_1_2.log).
        if (channel != Common::kFirstChannel)
        {
            zoneIdSuffix += std::format("_ch{}", channel.Value());
        }
        return zoneIdSuffix;
    }

    // RUID 노드 번호는 프로세스마다 달라야 한다(같으면 id 가 겹친다). zoneId 를 그대로 쓰면 World 대역(1~)과 겹쳐
    // 조용히 같은 id 를 발급하므로 Zone 대역을 쓴다(Common::ZoneNodeId).
    [[nodiscard]] int32_t InitRuidForZones(const std::vector<Common::ZoneId>& zoneIds, const Common::ChannelId channel)
    {
        if (zoneIds.empty())
        {
            return EXIT_SUCCESS;
        }
        const auto minZoneId = std::ranges::min(zoneIds);
        const auto nodeId = Common::ZoneNodeId(channel.Value(), minZoneId.Value());
        if (!nodeId)
        {
            LOG.Error(ELogCategory::Zone, "채널·존 번호가 Zone 노드 번호 대역(100~199)을 넘는다")
                .KV("Channel", channel).KV("MinZoneId", minZoneId);
            return 1;
        }
        Core::Ruid::Init(*nodeId);
        return EXIT_SUCCESS;
    }

    [[nodiscard]] int32_t AddZoneDefs(ZoneConfig& config, const std::vector<Common::ZoneId>& zoneIds,
                                   const Common::ChannelId channel)
    {
        for (const auto zoneId : zoneIds)
        {
            const auto* const def = GetGameData().Get<ZoneDef>(zoneId);
            if (!def)
            {
                LOG.Error(ELogCategory::Zone, "zones.csv 에 없는 존을 맡으라고 했다").KV("ZoneId", zoneId);
                return EXIT_FAILURE;
            }
            config.zones.push_back(*def);
            config.zones.back().channel = channel;
        }
        return EXIT_SUCCESS;
    }
}

int main(const int argc, char* argv[])
{
    const auto commandLine = ParseCommandLine(std::span(argv + 1, static_cast<size_t>(std::max(argc - 1, 0))));
    const auto& positionalArgs = commandLine.positionalArgs;
    const std::string zoneIdListArg(positionalArgs.size() > 0 ? positionalArgs[0] : "1");
    auto [zoneIds, rejectedTokens] = ParseZoneList(zoneIdListArg);
    const Common::ChannelId channel{commandLine.channelValue};

    return Core::RunServerMain("logs/zone_server_" + LogFileSuffix(zoneIds, channel) + ".log", [&]
    {
        for (const auto& token : rejectedTokens)
        {
            LOG.Warning(ELogCategory::Zone,
                        "잘못된 zoneId라 무시했다(숫자가 아님, 0 = '존 없음' 예약값, 또는 중복)")
                .KV("Token", token);
        }

        if (!commandLine.isChannelValid)
        {
            LOG.Error(ELogCategory::Zone, "--channel 값이 잘못됐다(1 이상의 정수)");
            return 1;
        }

        if (const auto exitCode = InitRuidForZones(zoneIds, channel); exitCode != EXIT_SUCCESS)
        {
            return exitCode;
        }

        if (zoneIds.empty())
        {
            // 조용히 아무 일도 안 하며 도는 대신 인자 오류로 끝낸다.
            LOG.Error(ELogCategory::Zone, "담당할 존이 없다. zoneId는 1부터 시작한다(예: 1,2)")
                .KV("Arg", zoneIdListArg);
            return 1;
        }

        // 존 목록만 인자로 받는다: 프로세스마다 다른 유일한 값이라 설정 파일은 같이 쓴다.
        auto config = LoadConfig(std::string(positionalArgs.size() > 1 ? positionalArgs[1] : "config/zone.cfg"), {});

        // 레인·네트워크보다 먼저 읽는다: 서버 스레드는 잠금 없이 읽는다.
        GameData::Load(config.dataDir);
        LOG.Info(ELogCategory::General, "데이터 테이블")
            .KV("Zones", GetGameData().GetAll<ZoneDef>().size())
            .KV("MonsterKinds", GetGameData().GetAll<MonsterSpec>().size());

        if (const auto exitCode = AddZoneDefs(config, zoneIds, channel); exitCode != EXIT_SUCCESS)
        {
            return exitCode;
        }

        ZoneApp app(std::move(config));
        app.Run();
        return EXIT_SUCCESS;
    });
}
