#pragma once

#include <gtest/gtest.h>

#include <future>

#include "Bot/BotRegistry.h"
#include "Bot/ClassSkills.h"
#include "Db/PasswordHash.h"
#include "Handler/B2WHandler.h"
#include "Handler/G2WHandler.h"
#include "Handler/Z2WHandler.h"
#include "Processor/BasicProcessor.h"
#include "Processor/DbProcessor.h"
#include "Processor/LoginProcessor.h"
#include "Processor/ProcessorIds.h"
#include "Processor/TimerProcessor.h"
#include "Processor/WorldMsg.h"
#include "World/KeepAlive.h"
#include "World/PlayerManager.h"
#include "World/ZoneRegistry.h"

#include "Server/Common/Gen/Item.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Gen/ClientWorld.h"
#include "Server/Common/Gen/GatewayWorld.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Packet/PacketHeader.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"

#include "Server/Tests/SessionTap.h"

// 제품 처리기를 진짜 레인(BASIC·DB·TIMER)에 얹고 바깥만 테스트가 쥔다: 링크는 소켓 없는 진짜 Session, DB 는 FakeDbProcessor
// (완료는 테스트가 CompleteDb 로 원하는 순서·결과로 낸다), 시계는 가짜(타이머는 걸지 않고 RunKeepAliveCheck 로 만기를 넣는다).
// 기본은 레인이 하나씩이라 넣은 순서 = 처리 순서다 -- 경합 순서를 하나씩 골라 재현하려는 것이고, 끼어드는 순서는 HoldBasic 으로 고정한다.
namespace WorldFlow
{
    using Common::ChannelId;
    using Common::PlayerId;
    using Common::ZoneId;
    using TestSupport::SentFrame;

    // 제품 메시지(EWorldMsg, 0x10000~)와 겹치지 않는 대역.
    enum class ETestMsg : uint32_t
    {
        // 레인이 여기까지 처리했다는 표시
        Probe = 0x20000,
        // 보류해 둔 DB 요청 하나를 끝낸다(DB 레인에서 콜백)
        DbComplete,
        // 테스트가 풀어 줄 때까지 레인을 막는다
        Hold,
    };

    struct ProbeBody
    {
        std::shared_ptr<std::promise<void>> done;
    };

    struct HoldBody
    {
        std::shared_future<void> release;
    };

    // 소멸자가 풀어, 테스트가 실패로 빠져나가도 TearDown 이 멈추지 않는다.
    class LaneHold
    {
    public:
        explicit LaneHold(std::shared_ptr<std::promise<void>> release) : _release(std::move(release)) {}
        LaneHold(const LaneHold&) = delete;
        LaneHold& operator=(const LaneHold&) = delete;
        LaneHold(LaneHold&&) = default;
        LaneHold& operator=(LaneHold&&) = delete;
        ~LaneHold() { Release(); }

        void Release()
        {
            if (_release)
            {
                _release->set_value();
                _release.reset();
            }
        }

    private:
        std::shared_ptr<std::promise<void>> _release;
    };

    struct DbCompleteBody
    {
        size_t index{};
        bool isSuccess{};
        Core::DbResult resultSets;
    };

    class ProbeProcessor final : public Core::MessageProcessorBase
    {
    public:
        [[nodiscard]] std::string_view Name() const override { return "Probe"; }
        void RegistHandler() override
        {
            Regist(ETestMsg::Probe, &ProbeProcessor::OnProbe);
            Regist(ETestMsg::Hold, &ProbeProcessor::OnHold);
        }

    private:
        void OnProbe(const Core::OwnerId&, const ProbeBody& body) { body.done->set_value(); }
        void OnHold(const Core::OwnerId&, const HoldBody& body) { body.release.wait(); }
    };

    struct DbRequest
    {
        int64_t ownerId{};
        std::vector<Core::DbCommand> commands;
        bool shouldUseTransaction{};
        Core::DbCallback callback;
        bool isCompleted{};

        [[nodiscard]] bool HasProcedure(const std::string_view procedure) const
        {
            return std::ranges::any_of(commands, [procedure](const auto& command)
            {
                return command.procedure == procedure;
            });
        }
    };

    // 진짜 DbProcessor 처럼 같은 레인은 들어온 순서대로, 콜백은 한 번만: 벗어나는 완료(두 번 끝내기, 같은 레인의 앞선 콜백 요청보다
    // 먼저 끝내기)는 콜백 없이 위반으로 남긴다. 콜백 없는 쓰기(UoW)는 들어온 순간 실행된 것으로 쳐 뒤 요청을 막지 않는다.
    // 한계: 결과는 테스트가 주므로 "앞선 쓰기가 반영된 값"을 돌려줄지는 테스트가 요청 번호 순서를 보고 골라야 한다.
    class FakeDbProcessor final : public Core::MessageProcessorBase
    {
    public:
        explicit FakeDbProcessor(const size_t laneCount) : _laneCount(laneCount) {}

        [[nodiscard]] std::string_view Name() const override { return "FakeDb"; }

        void RegistHandler() override
        {
            Regist(EWorldMsg::DbExecute, &FakeDbProcessor::OnExecute);
            Regist(EWorldMsg::DbInvoke, &FakeDbProcessor::OnInvoke);
            Regist(ETestMsg::DbComplete, &FakeDbProcessor::OnComplete);
        }

        // 콜백은 비우고 복사한다 -- 콜백은 DB 레인에서만 부른다(CompleteDb).
        [[nodiscard]] std::vector<DbRequest> Requests() const
        {
            const std::lock_guard lock(_mutex);
            auto copies = _requests;
            for (auto& copy : copies)
            {
                copy.callback = nullptr;
            }
            return copies;
        }

        [[nodiscard]] std::vector<std::string> TakeViolations()
        {
            const std::lock_guard lock(_mutex);
            return std::exchange(_violations, {});
        }

        [[nodiscard]] int64_t OwnerOf(const size_t index) const
        {
            const std::lock_guard lock(_mutex);
            return _requests.at(index).ownerId;
        }

    private:
        void OnExecute(const Core::OwnerId& owner, const DbExecuteBody& body)
        {
            const std::lock_guard lock(_mutex);
            _requests.push_back(DbRequest{
                .ownerId = owner.value,
                .commands = body.commands,
                .shouldUseTransaction = body.shouldUseTransaction,
                .callback = body.callback,
            });
        }

        void OnInvoke(const Core::OwnerId&, const DbInvokeBody& body)
        {
            if (body.work)
            {
                body.work();
            }
        }

        // 진짜 DbProcessor::OnExecute 의 콜백 호출 자리: DB 레인에서 그 요청의 주인으로 돈다.
        void OnComplete(const Core::OwnerId& owner, const DbCompleteBody& body)
        {
            Core::DbCallback callback;
            {
                const std::lock_guard lock(_mutex);
                auto& request = _requests.at(body.index);
                if (request.isCompleted)
                {
                    _violations.push_back(std::format("DB 요청 {} 을 두 번 끝냈다(콜백은 한 번만)", body.index));
                    return;
                }
                const auto lane = Core::LaneIndexOf(Core::OwnerId{request.ownerId}, _laneCount, true);
                for (const auto& [earlier, before] : std::views::enumerate(_requests) | std::views::take(body.index))
                {
                    if (before.callback && !before.isCompleted &&
                        Core::LaneIndexOf(Core::OwnerId{before.ownerId}, _laneCount, true) == lane)
                    {
                        _violations.push_back(std::format(
                            "DB 요청 {} 을 같은 레인의 앞선 요청 {} 보다 먼저 끝냈다(실제 레인은 들어온 순서대로 실행)",
                            body.index, earlier));
                        return;
                    }
                }
                request.isCompleted = true;
                callback = request.callback;
            }
            if (callback)
            {
                callback(static_cast<uint64_t>(owner.value), body.isSuccess, body.resultSets);
            }
        }

        const size_t _laneCount;
        mutable std::mutex _mutex;
        std::vector<DbRequest> _requests;
        std::vector<std::string> _violations;
    };

    struct ZoneStreamFrame
    {
        int64_t playerId{};
        uint64_t clientSessionId{};
        PacketId innerPacketId{};
        std::vector<byte> innerPayloadBytes;

        template <typename TPacket>
        [[nodiscard]] TPacket As() const
        {
            TPacket packet{};
            EXPECT_TRUE(Common::TryFromBytes(packet, innerPayloadBytes));
            return packet;
        }
    };

    [[nodiscard]] inline std::vector<ZoneStreamFrame> Only(const std::vector<ZoneStreamFrame>& frames,
                                                           const PacketId innerPacketId)
    {
        return frames
            | std::views::filter([innerPacketId](const auto& frame) { return frame.innerPacketId == innerPacketId; })
            | std::ranges::to<std::vector>();
    }

    struct GatewayFrame
    {
        uint64_t clientSessionId{};
        PacketId innerPacketId{};
        std::vector<byte> innerPayloadBytes;
    };

    // 존의 ZoneUnitOfWork 와 같은 길로 만들어 존이 보내는 것과 같은 바이트다.
    [[nodiscard]] inline Common::TaskRecord GoldRecord(const int64_t newValue, const int64_t prevValue)
    {
        return Common::MakeTaskRecord(Common::CurrencyUpdateTask(Common::CurrencyInfo{ECurrencyType::Gold, newValue},
                                                                 Common::CurrencyInfo{ECurrencyType::Gold, prevValue}))
            .value();
    }

    [[nodiscard]] inline Common::TaskRecord ItemAddRecord(const Common::ItemInfo& info)
    {
        return Common::MakeTaskRecord(Common::ItemAddTask(info, Common::ItemInfo::kEmpty)).value();
    }

    // 레인을 다 돌 때까지 기다리고 레인마다 들어온 메시지 수를 센다. 레인에 처리기를 얹는 것은 WorldFlowTest 다.
    class WorldFlowLanes : public ::testing::Test
    {
    protected:
        // ── 레인 ─────────────────────────────────────────────────────────────────
        // 레인마다 끝에 표시를 넣고, 그동안 표시 말고 새로 들어온 메시지가 없으면 조용해진 것이다.
        // 실패는 치명적이다 -- 부르는 쪽은 ASSERT_NO_FATAL_FAILURE 로 감싼다
        // (Pump·CompleteDb*·LastDbRequest*·LoginUntilLoad·ConnectAndLogin·RunKeepAliveCheck* 도 같다).
        void Pump()
        {
            for (int32_t round = 0; round < 100; ++round)
            {
                const auto before = TotalPushes();
                uint64_t probes = 0;
                ASSERT_NO_FATAL_FAILURE(ProbeAllLanes<Core::EProducerType::Basic>(_basicProbe, probes));
                ASSERT_NO_FATAL_FAILURE(ProbeAllLanes<Core::EProducerType::Db>(_dbProbe, probes));
                ASSERT_NO_FATAL_FAILURE(ProbeAllLanes<Core::EProducerType::Timer>(_timerProbe, probes));
                if (TotalPushes() - before == probes)
                {
                    return;
                }
            }
            FAIL() << "레인이 조용해지지 않는다";
        }

        // 쥔 동안 넣은 메시지는 막힌 자리 뒤에 넣은 순서대로 줄 서고, 그 레인이 처리하며 새로 넣는 메시지는 그 뒤에 선다
        // (예: 링크 해제가 대신 만드는 퇴장 완료). 막는 메시지는 TakeBasicLaneMessages 의 수에서 뺀다.
        [[nodiscard]] LaneHold HoldBasic(const Core::OwnerId owner = Core::OwnerId{0})
        {
            auto release = std::make_shared<std::promise<void>>();
            Core::PushMsg<Core::EProducerType::Basic>(ETestMsg::Hold, _basicProbe, owner,
                                                      HoldBody{release->get_future().share()});
            const auto lane = BasicLaneOf(owner.value);
            _basicHarnessPushes.resize(std::max(_basicHarnessPushes.size(), lane + 1), 0);
            ++_basicHarnessPushes[lane];
            return LaneHold{std::move(release)};
        }

        [[nodiscard]] static size_t BasicLaneOf(const int64_t owner)
        {
            const auto* const producer = Core::ProducerHolder::Instance().GetProducer(Core::EProducerType::Basic);
            return Core::LaneIndexOf(Core::OwnerId{owner}, static_cast<size_t>(producer->LaneCount()), true);
        }

        // 지난번 뒤로 레인마다 들어온 메시지 수(받침이 넣은 표시·막기는 뺀다). 메시지가 어느 주인으로 갔는지 본다.
        [[nodiscard]] std::vector<uint64_t> TakeBasicLaneMessages()
        {
            const auto* const producer = Core::ProducerHolder::Instance().GetProducer(Core::EProducerType::Basic);
            const auto laneCount = static_cast<size_t>(producer->LaneCount());
            _basicLaneBaselines.resize(laneCount, 0);
            _basicHarnessPushes.resize(laneCount, 0);
            std::vector<uint64_t> messages(laneCount, 0);
            for (size_t lane = 0; lane < laneCount; ++lane)
            {
                const auto now = producer->PushCount(lane) - _basicHarnessPushes[lane];
                messages[lane] = now - _basicLaneBaselines[lane];
                _basicLaneBaselines[lane] = now;
            }
            return messages;
        }

        // 다른 BASIC 레인을 막아 둔 채 그 주인의 레인 하나만 돌릴 때. 표시는 TakeBasicLaneMessages 의 수에서 뺀다.
        void ProbeBasicLane(const Core::OwnerId owner)
        {
            auto done = std::make_shared<std::promise<void>>();
            auto future = done->get_future();
            Core::PushMsg<Core::EProducerType::Basic>(ETestMsg::Probe, _basicProbe, owner, ProbeBody{std::move(done)});
            const auto lane = BasicLaneOf(owner.value);
            _basicHarnessPushes.resize(std::max(_basicHarnessPushes.size(), lane + 1), 0);
            ++_basicHarnessPushes[lane];
            ASSERT_EQ(future.wait_for(std::chrono::seconds(5)), std::future_status::ready) << "그 레인이 멈췄다";
        }

        [[nodiscard]] uint64_t TakeBasicMessageCount()
        {
            uint64_t total = 0;
            for (const auto count : TakeBasicLaneMessages())
            {
                total += count;
            }
            return total;
        }

        template <Core::EProducerType TProducer>
        void ProbeAllLanes(const Core::ProcessorId probe, uint64_t& probes)
        {
            const auto* const producer = Core::ProducerHolder::Instance().GetProducer(TProducer);
            const auto laneCount = static_cast<size_t>(producer->LaneCount());
            if constexpr (TProducer == Core::EProducerType::Basic)
            {
                _basicHarnessPushes.resize(laneCount, 0);
            }
            std::vector<std::future<void>> futures;
            for (size_t lane = 0; lane < laneCount; ++lane)
            {
                auto done = std::make_shared<std::promise<void>>();
                futures.push_back(done->get_future());
                Core::PushMsg<TProducer>(ETestMsg::Probe, probe, OwnerForLane(lane, laneCount),
                                         ProbeBody{std::move(done)});
                if constexpr (TProducer == Core::EProducerType::Basic)
                {
                    ++_basicHarnessPushes[lane];
                }
            }
            probes += laneCount;
            for (auto& future : futures)
            {
                ASSERT_EQ(future.wait_for(std::chrono::seconds(5)), std::future_status::ready) << "레인이 멈췄다";
            }
        }

        // WorldFlowTest::SetUp 이 레인에 얹는다.
        Core::ProcessorId _basicProbe{};
        Core::ProcessorId _dbProbe{};
        Core::ProcessorId _timerProbe{};

    private:
        [[nodiscard]] static uint64_t TotalPushes()
        {
            uint64_t total = 0;
            for (const auto type : {Core::EProducerType::Basic, Core::EProducerType::Db, Core::EProducerType::Timer})
            {
                const auto* const producer = Core::ProducerHolder::Instance().GetProducer(type);
                for (size_t lane = 0; lane < static_cast<size_t>(producer->LaneCount()); ++lane)
                {
                    total += producer->PushCount(lane);
                }
            }
            return total;
        }

        [[nodiscard]] static Core::OwnerId OwnerForLane(const size_t lane, const size_t laneCount)
        {
            for (int64_t value = 0;; ++value)
            {
                if (Core::LaneIndexOf(Core::OwnerId{value}, laneCount, true) == lane)
                {
                    return Core::OwnerId{value};
                }
            }
        }

        std::vector<uint64_t> _basicHarnessPushes;
        std::vector<uint64_t> _basicLaneBaselines;
    };

    class WorldFlowTest : public WorldFlowLanes
    {
    protected:
        static constexpr int32_t kChannelCapacity = 100;
        static constexpr std::string_view kPassword = "pw";

        [[nodiscard]] virtual int32_t BasicLaneCount() const { return 1; }

        // 변형(끈 설정·하한값)이 바꾼다.
        [[nodiscard]] virtual KeepAliveSettings KeepAlive() const { return KeepAliveSettings{}; }
        [[nodiscard]] virtual LoginLimits Login() const { return LoginLimits{}; }

        // DB 레인은 1개로 둔다 -- 요청 번호가 곧 DB 레인에 줄 선 순서다.
        static constexpr int32_t kDbLaneCount = 1;

        void SetUp() override
        {
            auto& holder = Core::ProducerHolder::Instance();
            holder.InitProducer(Core::EProducerType::Basic, BasicLaneCount());
            holder.InitProducer(Core::EProducerType::Db, kDbLaneCount);
            holder.InitProducer(Core::EProducerType::Timer, 1);

            _keepAlive = std::make_unique<KeepAlivePolicy>(KeepAlive(), [this] {
                return std::chrono::steady_clock::time_point{std::chrono::milliseconds{_nowMs.load()}};
            });

            auto login = std::make_unique<LoginProcessor>(_playerManager, *_keepAlive, _botRegistry, Login());
            auto& loginRef = *login;
            auto basic = std::make_unique<BasicProcessor>(_playerManager, _zoneRegistry, loginRef, kChannelCapacity,
                                                          *_keepAlive, _botRegistry, _classSkills);
            auto fakeDb = std::make_unique<FakeDbProcessor>(static_cast<size_t>(kDbLaneCount));
            _fakeDb = fakeDb.get();

            auto* const basicProducer = holder.GetProducer(Core::EProducerType::Basic);
            auto* const dbProducer = holder.GetProducer(Core::EProducerType::Db);
            Ids().login = basicProducer->AddProcessor(std::move(login));
            Ids().main = basicProducer->AddProcessor(std::move(basic));
            _basicProbe = basicProducer->AddProcessor(std::make_unique<ProbeProcessor>());
            Ids().db = dbProducer->AddProcessor(std::move(fakeDb));
            _dbProbe = dbProducer->AddProcessor(std::make_unique<ProbeProcessor>());
            auto* const timerProducer = holder.GetProducer(Core::EProducerType::Timer);
            Ids().timer = timerProducer->AddProcessor(std::make_unique<TimerProcessor>(_playerManager, *_keepAlive));
            _timerProbe = timerProducer->AddProcessor(std::make_unique<ProbeProcessor>());

            holder.Start();

            _gateway = _tap.Make();
            _zone1 = _tap.Make();
            _zone2 = _tap.Make();
            _botLink = _tap.Make();
            RegisterZone(_zone1, ZoneId{1}, 0.0f);
            RegisterZone(_zone2, ZoneId{2}, 100.0f);
            ASSERT_NO_FATAL_FAILURE(Pump());
            (void)TakeBasicLaneMessages();
        }

        void TearDown() override
        {
            auto& holder = Core::ProducerHolder::Instance();
            holder.Stop();
            holder.Shutdown();
            _fakeDb = nullptr;
            Ids() = WorldProcessorIds{};
        }

        // ── 존 링크(존 -> World) ─────────────────────────────────────────────────
        void ZoneSends(const Core::Session::SPtr& zone, const PacketId packetId, const std::vector<byte>& payloadBytes)
        {
            const Core::PacketHeader header{.bodySize = static_cast<uint32_t>(payloadBytes.size()),
                                            .id = static_cast<uint16_t>(packetId)};
            _zoneHandler.OnPacket(zone, header, payloadBytes);
        }

        void RegisterZone(const Core::Session::SPtr& zone, const ZoneId zoneId, const float xMin)
        {
            ZoneSends(zone, PacketId::Z2WZoneRegister,
                      Common::ToBytes(Common::Z2WZoneRegister{.zoneId = zoneId, .channel = Common::kFirstChannel,
                                                              .xMin = xMin, .xMax = xMin + 100.0f,
                                                              .yMin = 0.0f, .yMax = 100.0f}));
        }

        template <typename TPacket>
        void ZoneSendsFor(const Core::Session::SPtr& zone, const PlayerId playerId,
                          const Core::SessionId clientSessionId, const TPacket& packet)
        {
            ZoneSends(zone, PacketId::Z2WPlayerStream,
                      Common::WrapPlayerStream(playerId.Value(), clientSessionId,
                                               static_cast<uint16_t>(TPacket::kPacketId), Common::ToBytes(packet)));
        }

        void ZoneLinkCloses(const Core::Session::SPtr& zone) { _zoneHandler.OnClosed(zone, std::error_code{}); }

        void GatewayLinkCloses() { _gatewayHandler.OnClosed(_gateway, std::error_code{}); }

        // ── BotServer 링크 ───────────────────────────────────────────────────────
        void BotLinkOpens() { _botHandler.OnSessionOpened(_botLink); }
        void BotLinkCloses() { _botHandler.OnClosed(_botLink, std::error_code{}); }

        template <typename TPacket>
        void BotSends(const TPacket& packet)
        {
            const auto payloadBytes = Common::ToBytes(packet);
            const Core::PacketHeader header{.bodySize = static_cast<uint32_t>(payloadBytes.size()),
                                            .id = std::to_underlying(TPacket::kPacketId)};
            _botHandler.OnPacket(_botLink, header, payloadBytes);
        }

        [[nodiscard]] std::vector<Common::W2BOfflineStart> TakeBotStarts()
        {
            std::vector<Common::W2BOfflineStart> botStarts;
            for (const auto& frame : _tap.Take(_botLink))
            {
                Common::W2BOfflineStart start{};
                if (frame.packetId == PacketId::W2BOfflineStart && Common::TryFromBytes(start, frame.payloadBytes))
                {
                    botStarts.push_back(std::move(start));
                }
            }
            return botStarts;
        }

        // ── Gateway 링크(Gateway -> World) ───────────────────────────────────────
        template <typename TPacket>
        void GatewaySendsFor(const Core::SessionId clientSessionId, const TPacket& packet)
        {
            GatewaySendsRaw(_gateway, clientSessionId, TPacket::kPacketId, Common::ToBytes(packet));
        }

        // Gateway -> World 모양 그대로: 헤더 id 는 패킷ID, 앞 8바이트는 세션ID.
        void GatewaySendsRaw(const Core::Session::SPtr& gateway, const Core::SessionId clientSessionId,
                             const PacketId packetId, const std::span<const byte> data)
        {
            const auto payloadBytes = Common::PrependClientSession(clientSessionId, data);
            const Core::PacketHeader header{.bodySize = static_cast<uint32_t>(payloadBytes.size()),
                                            .id = std::to_underlying(packetId)};
            _gatewayHandler.OnPacket(gateway, header, payloadBytes);
        }

        void ClientConnects(const Core::SessionId clientSessionId)
        {
            GatewaySendsFor(clientSessionId, Common::G2WClientConnected{});
        }

        void ClientDisconnects(const Core::SessionId clientSessionId)
        {
            GatewaySendsFor(clientSessionId, Common::G2WClientDisconnected{});
        }

        // ── World 가 보낸 것 ─────────────────────────────────────────────────────
        [[nodiscard]] std::vector<ZoneStreamFrame> TakeZoneStream(const Core::Session::SPtr& zone)
        {
            std::vector<ZoneStreamFrame> frames;
            for (const auto& frame : _tap.Take(zone))
            {
                if (frame.packetId != PacketId::W2ZPlayerStream)
                {
                    continue;
                }
                Common::W2ZPlayerStream stream{};
                EXPECT_TRUE(Common::TryFromBytes(stream, frame.payloadBytes));
                frames.push_back(ZoneStreamFrame{
                    .playerId = stream.envelope.playerId,
                    .clientSessionId = stream.envelope.clientSessionId,
                    .innerPacketId = static_cast<PacketId>(stream.envelope.innerPacketId),
                    .innerPayloadBytes = std::vector<byte>(stream.innerPayloadBytes.begin(),
                                                           stream.innerPayloadBytes.end()),
                });
            }
            return frames;
        }

        // 릴레이와 끊기 지시를 같은 탭에서 꺼내므로 둘을 함께 봐야 하는 TC 는 이것을 쓴다(TakeGateway·TakeGatewayDisconnects 는 다른 쪽을 버린다).
        struct GatewayTake
        {
            std::vector<GatewayFrame> relays;
            std::vector<uint64_t> disconnects;
        };

        [[nodiscard]] GatewayTake TakeGatewayAll()
        {
            GatewayTake result;
            for (const auto& frame : _tap.Take(_gateway))
            {
                if (frame.packetId == PacketId::W2GDisconnectClient)
                {
                    Common::W2GDisconnectClient packet{};
                    EXPECT_TRUE(Common::TryFromBytes(packet, frame.payloadBytes));
                    result.disconnects.push_back(packet.clientSessionId);
                    continue;
                }
                const auto view = frame.packetId == PacketId::W2GRelay ? Common::UnwrapRelay(frame.payloadBytes)
                                                                      : std::optional<Common::RelayView>{};
                if (!view)
                {
                    continue;
                }
                result.relays.push_back(GatewayFrame{
                    .clientSessionId = view->envelope.clientSessionId,
                    .innerPacketId = static_cast<PacketId>(view->envelope.innerPacketId),
                    .innerPayloadBytes = std::vector<byte>(view->innerPayloadBytes.begin(),
                                                           view->innerPayloadBytes.end()),
                });
            }
            return result;
        }

        [[nodiscard]] std::vector<GatewayFrame> TakeGateway() { return TakeGatewayAll().relays; }

        [[nodiscard]] static std::vector<Common::W2CLogin> LoginResults(const std::vector<GatewayFrame>& frames,
                                                                        const Core::SessionId clientSessionId)
        {
            std::vector<Common::W2CLogin> results;
            for (const auto& frame : frames)
            {
                if (frame.clientSessionId == clientSessionId && frame.innerPacketId == PacketId::W2CLogin)
                {
                    Common::W2CLogin login{};
                    EXPECT_TRUE(Common::TryFromBytes(login, frame.innerPayloadBytes));
                    results.push_back(login);
                }
            }
            return results;
        }

        // ── DB ───────────────────────────────────────────────────────────────────
        // 가짜 DB 가 거절한 완료(두 번 끝내기, 같은 레인 순서 뒤집기)는 치명적 실패다.
        void CompleteDb(const size_t index, Core::DbResult resultSets, const bool isSuccess = true)
        {
            Core::PushMsg<Core::EProducerType::Db>(ETestMsg::DbComplete, Ids().db,
                                                   Core::OwnerId{_fakeDb->OwnerOf(index)},
                                                   DbCompleteBody{index, isSuccess, std::move(resultSets)});
            ASSERT_NO_FATAL_FAILURE(Pump());
            const auto violations = _fakeDb->TakeViolations();
            for (const auto& violation : violations)
            {
                ADD_FAILURE() << violation;
            }
            ASSERT_TRUE(violations.empty()) << "가짜 DB 가 실제 DB 레인에서 생길 수 없는 완료를 거절했다";
        }

        // HoldBasic 으로 BASIC 을 막아 둔 채 DB 콜백까지만 돌릴 때: DB 레인만 기다린다(콜백이 BASIC 에 넣은 것은 막힌 자리 뒤에 줄 선다).
        void CompleteDbWhileBasicIsHeld(const size_t index, Core::DbResult resultSets, const bool isSuccess = true)
        {
            Core::PushMsg<Core::EProducerType::Db>(ETestMsg::DbComplete, Ids().db,
                                                   Core::OwnerId{_fakeDb->OwnerOf(index)},
                                                   DbCompleteBody{index, isSuccess, std::move(resultSets)});
            uint64_t probes = 0;
            ASSERT_NO_FATAL_FAILURE(ProbeAllLanes<Core::EProducerType::Db>(_dbProbe, probes));
            ASSERT_TRUE(_fakeDb->TakeViolations().empty());
        }

        // BASIC 을 막아 둔 채 TIMER 가 고른 후보가 BASIC 에 줄 서는 것을 볼 때: TIMER 레인만 기다린다.
        void RunKeepAliveCheckWhileBasicIsHeld()
        {
            Core::PushMsg<Core::EProducerType::Timer>(EWorldMsg::TimerKeepAliveTick, Ids().timer,
                                                      Core::OwnerId{kGlobalQueryKey});
            uint64_t probes = 0;
            ASSERT_NO_FATAL_FAILURE(ProbeAllLanes<Core::EProducerType::Timer>(_timerProbe, probes));
        }

        [[nodiscard]] std::vector<DbRequest> DbRequests() const { return _fakeDb->Requests(); }

        [[nodiscard]] static Core::DbResult SelectResult(const PlayerId playerId, const std::string& playerName)
        {
            return Core::DbResult{Core::DbResultSet{
                Core::DbRow{playerId.Value(), playerName, HashPassword(std::string(kPassword))}}};
        }

        // usp_players_load 결과(① 우편 ② 재화 ③ 가방 ④ 직업·레벨·경험치). 타입은 DB 가 주는 그대로: 직업·레벨 TINYINT(uint8_t),
        // 경험치 INT(int64_t 로 읽힌다).
        [[nodiscard]] static Core::DbResult LoadResult(
            const int64_t gold = 0, const Common::ECharacterClass characterClass = Common::kDefaultClass,
            const Common::LevelInfo level = Common::kStartLevel)
        {
            Core::DbResultSet currencies;
            if (gold != 0)
            {
                currencies.push_back(Core::DbRow{static_cast<int64_t>(ECurrencyType::Gold), gold});
            }
            return Core::DbResult{Core::DbResultSet{}, std::move(currencies), Core::DbResultSet{},
                                  Core::DbResultSet{Core::DbRow{std::to_underlying(characterClass), level.level,
                                                                static_cast<int64_t>(level.exp)}}};
        }

        void LastDbRequest(size_t& index) const
        {
            const auto requests = DbRequests();
            ASSERT_FALSE(requests.empty()) << "DB 요청이 하나도 없다";
            index = requests.size() - 1;
        }

        void LastDbRequestCalling(const std::string_view procedure, size_t& index) const
        {
            ASSERT_NO_FATAL_FAILURE(LastDbRequest(index));
            ASSERT_TRUE(DbRequests().at(index).HasProcedure(procedure)) << "마지막 DB 요청이 " << procedure << " 가 아니다";
        }

        // 이름 조회까지 끝낸다. 콘텐츠 적재 요청은 보류된 채 남는다(없을 수도 있다).
        void LoginUntilLoad(const Core::SessionId clientSessionId, const PlayerId playerId,
                            const std::string& playerName)
        {
            GatewaySendsFor(clientSessionId,
                            Common::C2WLogin{.playerName = playerName, .password = std::string(kPassword)});
            ASSERT_NO_FATAL_FAILURE(Pump());
            size_t select = 0;
            ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_select", select));
            ASSERT_NO_FATAL_FAILURE(CompleteDb(select, SelectResult(playerId, playerName)));
        }

        // 존 1 채널 1 로 들어간다.
        void ConnectAndLogin(const Core::SessionId clientSessionId, const PlayerId playerId,
                             const std::string& playerName, const int64_t gold = 0,
                             const Common::ECharacterClass characterClass = Common::kDefaultClass)
        {
            ClientConnects(clientSessionId);
            ASSERT_NO_FATAL_FAILURE(Pump());
            ASSERT_NO_FATAL_FAILURE(LoginUntilLoad(clientSessionId, playerId, playerName));
            size_t load = 0;
            ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_load", load));
            ASSERT_NO_FATAL_FAILURE(CompleteDb(load, LoadResult(gold, characterClass)));
            ASSERT_NE(_playerManager->Get(playerId), nullptr) << "로그인이 끝나 playerId 로 찾혀야 한다";
        }

        // ── 시계·무패킷 시간 초과 ────────────────────────────────────────────────
        void AdvanceClock(const std::chrono::milliseconds by) { _nowMs.fetch_add(by.count()); }

        // 제품 타이머 콜백과 같은 메시지를 넣는다.
        void RunKeepAliveCheck()
        {
            Core::PushMsg<Core::EProducerType::Timer>(EWorldMsg::TimerKeepAliveTick, Ids().timer,
                                                      Core::OwnerId{kGlobalQueryKey});
            ASSERT_NO_FATAL_FAILURE(Pump());
        }

        [[nodiscard]] std::vector<uint64_t> TakeGatewayDisconnects() { return TakeGatewayAll().disconnects; }

        // ── 상태 ─────────────────────────────────────────────────────────────────
        [[nodiscard]] PlayerInfo::SPtr Player(const Core::SessionId clientSessionId) const
        {
            return _playerManager->Get(clientSessionId);
        }

        [[nodiscard]] int32_t Population(const ZoneId zoneId) const
        {
            const auto zone = _zoneRegistry->Find(ZoneKey{zoneId, Common::kFirstChannel});
            return zone ? zone->Population() : -1;
        }

        [[nodiscard]] static int64_t CachedGold(const PlayerInfo& player)
        {
            Common::W2ZEnterZone enter;
            player.currencyCache.OutEnterZone(enter);
            for (const auto& currency : enter.currencies)
            {
                if (currency.type == ECurrencyType::Gold)
                {
                    return currency.amount;
                }
            }
            return 0;
        }

        [[nodiscard]] static int64_t GoldIn(const Common::W2ZEnterZone& enter)
        {
            for (const auto& currency : enter.currencies)
            {
                if (currency.type == ECurrencyType::Gold)
                {
                    return currency.amount;
                }
            }
            return 0;
        }

        // 세션·워커가 표·레인보다 오래 살아야 해서 맨 위에 둔다.
        TestSupport::SessionTap _tap;

        PlayerManager::RwLocked _playerManager;
        ZoneRegistry::RwLocked _zoneRegistry;

        // 레인 스레드가 읽어 원자값. 0 에서 시작하지 않는다(time_point 기본값 0 과 섞이지 않게).
        std::atomic<int64_t> _nowMs{1'000'000};
        // 레인보다 오래 산다(TearDown 이 레인을 먼저 세운다).
        KeepAlivePolicy::UPtr _keepAlive;
        Z2WHandler _zoneHandler;
        G2WHandler _gatewayHandler;
        B2WHandler _botHandler;

        // 레인보다 오래 산다. 토큰 유효 시간은 제품 기본값(30초).
        BotRegistry _botRegistry{std::chrono::milliseconds{30000}};
        ClassSkills _classSkills =
            ClassSkills::Parse("id,key,basic_skills,skills\n1,knight,1,2|3|7\n2,mage,4,5|6|7\n3,archer,30,\n");

        Core::Session::SPtr _gateway;
        Core::Session::SPtr _zone1;
        Core::Session::SPtr _zone2;
        Core::Session::SPtr _botLink;

    private:
        FakeDbProcessor* _fakeDb{};
    };
}
