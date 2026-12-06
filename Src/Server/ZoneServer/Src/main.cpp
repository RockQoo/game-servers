#include "pch.h"
#include "App/ZoneApp.h"
#include "Server/Core/Src/Base/CrashDump.h"

#include "App/ZoneConfig.h"
#include "Data/GameData.h"

#include "Server/Common/Src/NodeId.h"
#include "Server/Core/Src/Base/RUID.h"

namespace
{
    // "1,2" 같은 콤마 구분 zoneId 목록. 한 프로세스가 존 여러 개를 동시에 맡는다는 걸 보여주는 게 목적이라, 실행 인자
    // 하나로 "이 프로세스가 담당할 존 목록"을 받는다. 존의 좌표 범위는 Shared/Data/zones.csv(GameData)가 정하고, 여기서는 번호만 읽는다
    // -- 표에 없는 번호는 GameData::Load 뒤에 main 이 오류로 멈춘다.
    //
    // **zoneId는 1부터 시작한다.** 0을 비워두는 이유는 "존 없음/미배정"을 값 하나로 나타낼 자리가 필요하기 때문이다 --
    // 클라이언트는 입장 전 zoneId를 0으로 들고 있고, World도 라우팅 대상을 못 찾은 상태를 0으로 구분한다.
    struct ZoneListParseResult
    {
        std::vector<Common::ZoneId> zoneIds;
        // 무시한 인자 토큰. 로거 초기화가 파싱보다 뒤라서(로그 파일명이 존 목록으로 정해진다)
        // 여기서 바로 못 찍고, main이 초기화 후에 경고로 남긴다.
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

            // **예외를 던지지 않는 파싱을 쓴다.** 이 함수는 로거 초기화와 try 블록보다 앞에서
            // 불려서, std::stoul 이 "abc"·범위 초과에 던지면 이유 없이 프로세스가 죽는다.
            // 토큰 전체가 숫자여야 한다("1x"도 거부). 0 은 "존 없음" 예약값이라 거부한다.
            uint32_t zoneId = 0;
            const auto [end, errc] = std::from_chars(token.data(), token.data() + token.size(), zoneId);
            // 같은 존을 두 번 맡으면("1,1") 같은 id 의 존이 둘 생겨 World 등록이 겹친다 -- 두 번째부터는 거부한다.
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
}

int main(const int argc, char* argv[])
{
    // 실행 인자: [담당 zoneId 목록] [설정 파일] [--channel=N]. 목록은 콤마로 구분하고(예: "1,2") 없으면 "1".
    // **--channel 은 순서와 상관없이 어디에 와도 된다.** 같은 존 목록을 채널 번호만 바꿔 한 벌 더 띄우면 그
    // 존들의 채널이 하나 는다(Scripts/start-servers.ps1 -Channels 2).
    std::vector<std::string_view> positional;
    uint16_t channelValue = Common::kFirstChannel.Value();
    bool channelValid = true;
    constexpr std::string_view kChannelOption = "--channel=";
    for (const std::string_view arg : std::span(argv + 1, static_cast<size_t>(std::max(argc - 1, 0))))
    {
        if (!arg.starts_with(kChannelOption))
        {
            positional.push_back(arg);
            continue;
        }
        const auto value = arg.substr(kChannelOption.size());
        const auto [end, errc] = std::from_chars(value.data(), value.data() + value.size(), channelValue);
        channelValid = errc == std::errc{} && end == value.data() + value.size() && channelValue != 0;
    }

    const std::string zoneIdListArg(positional.size() > 0 ? positional[0] : "1");
    auto [zoneIds, rejectedTokens] = ParseZoneList(zoneIdListArg);
    const Common::ChannelId channel{channelValue};

    // 로그 파일명은 이 프로세스가 담당하는 zoneId 목록으로 구분한다(예: zone_server_1_2.log).
    // 담당 존이 하나도 없으면 파일명이 "zone_server_.log"가 되어버리므로 따로 표시한다.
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
    // 1채널은 예전 파일 이름 그대로 두고, 2채널부터 뒤에 붙인다(zone_server_1_2_ch2.log).
    if (channel != Common::kFirstChannel)
    {
        zoneIdSuffix += std::format("_ch{}", channel.Value());
    }
    Core::Logger::Instance().Initialize("logs/zone_server_" + zoneIdSuffix + ".log", Core::ELogLevel::Info);

    // 크래시(접근 위반, terminate, abort)가 나면 dumps/ 에 덤프를 남기고 남은 로그를 비운 뒤 끝낸다.
    Core::CrashDump::Install({.afterCrash = [] { Core::Logger::Instance().Flush(); }});

    for (const auto& token : rejectedTokens)
    {
        LOG.Warning(ELogCategory::Zone,
                    "잘못된 zoneId라 무시했다(숫자가 아님, 0 = '존 없음' 예약값, 또는 중복)")
            .KV("Token", token);
    }

    if (!channelValid)
    {
        LOG.Error(ELogCategory::Zone, "--channel 값이 잘못됐다(1 이상의 정수)");
        return 1;
    }

    // RUID의 노드 번호. 프로세스마다 달라야 하는데(같으면 id가 겹친다) 이 프로젝트는 담당 존 목록과
    // 채널이 프로세스마다 다르므로 **Zone 대역(100~) + (채널-1) x 10 + 담당 최소 zoneId**를 쓴다
    // (Common::ZoneNodeId) -- 별도 설정 없이 1채널 "1,2" / "3,4" 가 101, 103번, 2채널이 111, 113번이 된다.
    //
    // zoneId를 그대로 쓰지 않는 이유: World 대역이 1번부터라, 예전처럼 zoneId를 그대로 쓰면
    // World 1번과 Zone 1번이 같은 노드 번호가 되어 조용히 같은 id를 발급한다.
    if (!zoneIds.empty())
    {
        const auto minZoneId = std::ranges::min(zoneIds);
        const auto nodeId = Common::ZoneNodeId(channel.Value(), minZoneId.Value());
        if (!nodeId)
        {
            LOG.Error(ELogCategory::Zone, "채널·존 번호가 Zone 노드 번호 대역(100~199)을 넘는다")
                .KV("Channel", channel).KV("MinZoneId", minZoneId);
            return 1;
        }
        Core::Ruid::Init(*nodeId);
    }

    if (zoneIds.empty())
    {
        // 담당 존이 없으면 World에 등록할 것도 없어서 붙어 있어도 아무 일도 하지 않는다.
        // 조용히 도는 대신 인자 오류로 끝낸다.
        LOG.Error(ELogCategory::Zone, "담당할 존이 없다. zoneId는 1부터 시작한다(예: 1,2)")
            .KV("Arg", zoneIdListArg);
        return 1;
    }

    try
    {
        // 담당 존 목록만 인자로 받는다 -- 프로세스마다 달라야 하는 유일한 값이라, 그래야
        // 여러 존 프로세스가 같은 설정 파일을 공유할 수 있다.
        auto config = LoadConfig(std::string(positional.size() > 1 ? positional[1] : "config/zone.cfg"), {});

        // 서버를 띄우기 전에 데이터 테이블을 전부 읽고 서로 맞는지 검사한다. 틀리면 여기서 던져 뜨지 않는다
        // (파일 이름·줄 번호가 메시지에 있다).
        GameData::Load(config.dataDir);
        LOG.Info(ELogCategory::General, "데이터 테이블")
            .KV("Zones", GetGameData().GetAll<ZoneDef>().size())
            .KV("MonsterKinds", GetGameData().GetAll<MonsterSpec>().size());

        // 담당 존은 zones.csv 에 있어야 한다. 좌표 범위는 표에서, 채널은 실행 인자에서.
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

        ZoneApp app(std::move(config));
        app.Run();
    }
    catch (const std::exception& ex)
    {
        LOG.Error(ELogCategory::General, "치명적 오류").KV("Message", ex.what());
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
