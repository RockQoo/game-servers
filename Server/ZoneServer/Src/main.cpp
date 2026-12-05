#include "pch.h"
#include "App/ZoneApp.h"
#include "Server/Core/Src/Base/CrashDump.h"

#include "App/ZoneConfig.h"

#include "Server/Common/Src/NodeId.h"
#include "Server/Core/Src/Base/RUID.h"

namespace
{
    // 존 하나의 크기(월드 단위). 가로세로 같은 정사각형이라 격자가 눈으로 바로 읽힌다.
    // 시야 칸(AoiGrid::kCellSize 25)의 8배 -- 둘레 3x3(Near)이 존의 일부만 덮어야 시야 효과가 보인다.
    constexpr float kZoneSize = 200.0f;

    // 한 행에 놓는 존 개수. 2면 존 4개가 2x2 격자가 된다:
    //
    //     y:[200,400)   존 1   존 2
    //     y:[0,200)     존 3   존 4
    //                   x:[0,200)  x:[200,400)
    //
    // 이 값을 바꾸면 배치가 바뀐다(1이면 세로 한 줄, 4면 가로 한 줄). 클라이언트와 테스트
    // 도구도 같은 값을 갖고 있어야 화면의 격자와 실제 핸드오프 지점이 맞는다.
    constexpr uint32_t kZonesPerRow = 2;

    // 격자의 행 개수. 행 0을 화면 위쪽(y가 큰 쪽)에 놓으려면 전체 높이를 알아야 해서 필요하다
    // -- 이 프로세스는 자기가 담당하는 존만 알기 때문에(예: "1,2") 전체 배치를 인자에서 알아낼
    // 수 없다. zoneId를 이 격자 밖으로 늘리려면(존 5 이상) 이 값을 같이 올려야 하고, 안 올리면
    // ParseZoneList가 그 존을 거부한다(월드 밖에 존을 만들어 조용히 어긋나는 것보다 낫다).
    constexpr uint32_t kZoneRows = 2;

    // "1,2" 같은 콤마 구분 zoneId 목록을 파싱해 ZoneDef 목록으로 만든다. 한 프로세스가 zoneId
    // 여러 개를 동시에 호스팅할 수 있다는 걸 보여주는 게 목적이라, 실행 인자 하나로 "이
    // 프로세스가 담당할 존 목록"을 그대로 config로 넘긴다.
    //
    // 좌표는 zoneId에서 계산한다(격자 규칙). 나중에 크기·위치가 불규칙한 배치가 필요해지면 이
    // 함수만 CSV 로더로 바꾸면 되고, 아래 계층(Def를 그대로 들고 다니는 구조)은 그대로다.
    //
    // **zoneId는 1부터 시작한다.** 0을 비워두는 이유는 "존 없음/미배정"을 값 하나로 나타낼
    // 자리가 필요하기 때문이다 -- 클라이언트는 입장 전 zoneId를 0으로 들고 있고, World도
    // 라우팅 대상을 못 찾은 상태를 0으로 구분할 수 있다. 0을 유효한 존으로 쓰면 "0번 존에
    // 있다"와 "아직 아무 존에도 없다"가 같은 값이 된다.
    struct ZoneListParseResult
    {
        std::vector<ZoneDef> zones;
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
            // 토큰 전체가 숫자여야 한다("1x"도 거부).
            uint32_t zoneId = 0;
            const auto [end, errc] = std::from_chars(token.data(), token.data() + token.size(), zoneId);
            if (errc != std::errc{} || end != token.data() + token.size())
            {
                result.rejectedTokens.push_back(token);
                continue;
            }

            if (zoneId == 0)
            {
                // 여기서 걸러야 격자 첫 칸을 담당하는 존이 둘(0과 1) 생기는 사고를 막는다.
                result.rejectedTokens.push_back(token);
                continue;
            }

            const auto index = zoneId - 1;
            const auto column = index % kZonesPerRow;
            const auto row = index / kZonesPerRow;
            if (row >= kZoneRows)
            {
                result.rejectedTokens.push_back(token);
                continue;
            }

            ZoneDef def{};
            def.zoneId = Common::ZoneId{zoneId};
            def.xMin = static_cast<float>(column) * kZoneSize;
            def.xMax = def.xMin + kZoneSize;
            // 행 0이 위쪽이다 -- y는 위로 증가하므로 행 번호가 커질수록 y가 작아진다.
            def.yMax = static_cast<float>(kZoneRows - row) * kZoneSize;
            def.yMin = def.yMax - kZoneSize;
            result.zones.push_back(def);
        }
        return result;
    }
}

int main(const int argc, char* argv[])
{
    // 실행 인자: [담당 zoneId 목록] [설정 파일] [--channel=N]. 목록은 콤마로 구분하고(예: "1,2") 없으면 "1".
    // **--channel 은 순서와 상관없이 어디에 와도 된다.** 같은 존 목록을 채널 번호만 바꿔 한 벌 더 띄우면 그
    // 존들의 채널이 하나 는다(scripts/start-servers.ps1 -Channels 2).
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
    auto [zones, rejectedTokens] = ParseZoneList(zoneIdListArg);
    const Common::ChannelId channel{channelValue};
    for (auto& def : zones)
    {
        def.channel = channel;
    }

    // 로그 파일명은 이 프로세스가 담당하는 zoneId 목록으로 구분한다(예: zone_server_1_2.log).
    // 담당 존이 하나도 없으면 파일명이 "zone_server_.log"가 되어버리므로 따로 표시한다.
    std::string zoneIdSuffix;
    for (const auto& def : zones)
    {
        if (!zoneIdSuffix.empty())
        {
            zoneIdSuffix += "_";
        }
        zoneIdSuffix += std::to_string(def.zoneId.Value());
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
                    "격자에 없는 zoneId라 무시했다(0은 '존 없음' 예약값, 상한은 kZonesPerRow*kZoneRows)")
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
    if (!zones.empty())
    {
        const auto minZoneId = std::ranges::min(zones, {}, [](const ZoneDef& def) { return def.zoneId; }).zoneId;
        const auto nodeId = Common::ZoneNodeId(channel.Value(), minZoneId.Value());
        if (!nodeId)
        {
            LOG.Error(ELogCategory::Zone, "채널·존 번호가 Zone 노드 번호 대역(100~199)을 넘는다")
                .KV("Channel", channel).KV("MinZoneId", minZoneId);
            return 1;
        }
        Core::Ruid::Init(*nodeId);
    }

    if (zones.empty())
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
        auto config = LoadConfig(std::string(positional.size() > 1 ? positional[1] : "config/zone.cfg"), std::move(zones));

        // 데이터 테이블이 틀리면 여기서 멈춘다(파일 이름·줄 번호가 메시지에 있다).
        auto monsters = MonsterTable::Load(config.monstersPath, config.spawnsPath);
        LOG.Info(ELogCategory::General, "몬스터 테이블").KV("Kinds", monsters.GetMonsterCount());

        ZoneApp app(std::move(config), std::move(monsters));
        app.Run();
    }
    catch (const std::exception& ex)
    {
        LOG.Error(ELogCategory::General, "치명적 오류").KV("Message", ex.what());
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
