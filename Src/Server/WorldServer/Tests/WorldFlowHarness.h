#pragma once

#include <gtest/gtest.h>

#include <future>

#include "Db/PasswordHash.h"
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

#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Src/Packet/LoginPackets.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/WorldPackets.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Packet/PacketHeader.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"

#include "Server/Tests/SessionTap.h"

// World 흐름 테스트 받침(리뷰 R11). 제품의 처리기(BasicProcessor·LoginProcessor)를 진짜 레인(BASIC·DB)에 얹고,
// 바깥 셋만 테스트가 쥔다:
//
//   존 링크·Gateway 링크  소켓 없는 진짜 Session(SessionTap). World 가 보낸 패킷은 그 세션의 송신 적재에 남아 꺼내 본다.
//                        존·Gateway 가 보내는 것은 제품의 수신 처리기(Z2WHandler·G2WHandler::OnPacket)에 바이트로 넣는다.
//   DB                   DB 레인에 진짜 DbProcessor 대신 FakeDbProcessor 를 얹는다. 요청은 기록만 하고, 완료(콜백)는
//                        테스트가 CompleteDb 로 원하는 순서·결과로 낸다. 결과를 받지 않는 쓰기(UoW)는 기록만 남는다.
//   시간                 기본(WorldFlowTest)은 레인이 하나씩이라 넣은 순서 = 처리 순서다. Pump 가 모든 레인이 조용해질 때까지 기다린다.
//   시계                 무패킷 시간 초과(KeepAlivePolicy)의 시계는 가짜다(AdvanceClock). TIMER 레인에 진짜 TimerProcessor 를 얹되
//                        타이머는 걸지 않고(Start 안 함), 검사 만기는 테스트가 RunKeepAliveCheck 로 넣는다 -- 13초를 실제로 기다리지 않는다.
//
// 레인이 하나라 "두 링크 사이 도착 순서"는 테스트가 넣는 순서로 정한다 -- 경합 순서를 하나씩 골라 재현하는 것이 목적이다.
// 레인 처리 중에 다음 메시지가 끼어드는 순서는 HoldBasic(레인을 잠시 막음)으로 고정한다.
// 레인이 하나면 주인(owner)을 잘못 골라도 같은 레인이라 드러나지 않으므로, 주인 확인은 BASIC 레인 여럿을 띄운
// WorldFlowMultiLaneTest 가 레인별 메시지 수(TakeBasicLaneMessages)로 따로 본다.
namespace WorldFlow
{
    using Common::ChannelId;
    using Common::PlayerId;
    using Common::ZoneId;
    using TestSupport::SentFrame;

    // 테스트 전용 레인 메시지. 제품 메시지(EWorldMsg, 0x10000~)와 겹치지 않는 대역.
    enum class ETestMsg : uint32_t
    {
        Probe = 0x20000,   // 레인이 여기까지 처리했다는 표시
        DbComplete,        // 보류해 둔 DB 요청 하나를 끝낸다(DB 레인에서 콜백)
        Hold,              // 테스트가 풀어 줄 때까지 레인을 막는다
    };

    struct ProbeBody
    {
        std::shared_ptr<std::promise<void>> done;
    };

    struct HoldBody
    {
        std::shared_future<void> release;
    };

    // 레인을 막아 둔 동안 넣은 메시지는 막힌 메시지 뒤에 넣은 순서대로 줄 선다. 소멸(또는 Release)할 때 풀린다.
    // 테스트가 실패로 빠져나가도 소멸자가 풀어 TearDown 이 멈추지 않는다.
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
        bool succeeded{};
        Core::DbResult result;
    };

    // 레인 끝에 넣는 표시. 이것이 처리되면 그 레인에 그 앞에 넣은 것은 모두 처리됐다(레인 하나 = 스레드 하나, 넣은 순서).
    class ProbeProcessor final : public Core::MessageProcessor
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

    // DB 요청 하나. 테스트가 끝내기 전까지 callback 은 불리지 않는다.
    struct DbRequest
    {
        int64_t ownerId{};
        std::vector<Core::DbCommand> commands;
        bool useTransaction{};
        Core::DbCallback callback;
        bool completed{};

        [[nodiscard]] bool Calls(const std::string_view procedure) const
        {
            return std::ranges::any_of(commands, [procedure](const auto& command) { return command.procedure == procedure; });
        }
    };

    // DB 레인의 가짜 처리기. 진짜 DbProcessor 와 같은 메시지(DbExecute·DbInvoke)를 받는다.
    //
    // 진짜 DbProcessor 는 같은 레인의 요청을 들어온 순서대로 실행하고 콜백을 한 번만 부른다. 가짜도 그것을 벗어나는
    // 완료는 콜백을 부르지 않고 오류로 남긴다(CompleteDb 가 테스트 실패로 바꾼다):
    //   - 이미 끝낸 요청을 다시 끝내기(콜백 두 번)
    //   - 같은 DB 레인에서 콜백이 있는 앞선 요청이 아직 안 끝났는데 뒤 요청을 끝내기(실제 레인에서는 생기지 않는 순서)
    // 콜백이 없는 쓰기(UoW)는 끝낼 일이 없으니 들어온 순간 실행된 것으로 친다 -- 앞선 쓰기가 뒤 요청의 완료를 막지 않는다.
    // 한계: 요청이 들어오는 순서(레인에 줄 서는 순서)는 제품 코드가 정하고 가짜는 기록만 한다. 실행 결과(DbResult)는
    // 테스트가 주므로, "앞선 쓰기가 반영된 값"을 돌려줄지는 테스트가 요청 번호 순서를 보고 맞게 골라야 한다.
    class FakeDbProcessor final : public Core::MessageProcessor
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

        // 지금까지 들어온 요청 전부(들어온 순서). 콜백은 비우고 복사한다 -- 콜백은 DB 레인에서만 부른다(CompleteDb).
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

        // 지난번 뒤로 쌓인 규약 위반(위 주석). 테스트 스레드가 꺼내 실패로 바꾼다.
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
                .useTransaction = body.useTransaction,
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

        // 진짜 DbProcessor::OnExecute 의 끝(콜백 호출)과 같은 자리. DB 레인에서, 그 요청의 주인으로 돈다.
        void OnComplete(const Core::OwnerId& owner, const DbCompleteBody& body)
        {
            Core::DbCallback callback;
            {
                const std::lock_guard lock(_mutex);
                auto& request = _requests.at(body.index);
                if (request.completed)
                {
                    _violations.push_back(std::format("DB 요청 {} 을 두 번 끝냈다(콜백은 한 번만)", body.index));
                    return;
                }
                const auto lane = Core::LaneIndexOf(Core::OwnerId{request.ownerId}, _laneCount, true);
                for (const auto& [earlier, before] : std::views::enumerate(_requests) | std::views::take(body.index))
                {
                    if (before.callback && !before.completed &&
                        Core::LaneIndexOf(Core::OwnerId{before.ownerId}, _laneCount, true) == lane)
                    {
                        _violations.push_back(std::format(
                            "DB 요청 {} 을 같은 레인의 앞선 요청 {} 보다 먼저 끝냈다(실제 레인은 들어온 순서대로 실행)",
                            body.index, earlier));
                        return;
                    }
                }
                request.completed = true;
                callback = request.callback;
            }
            if (callback)
            {
                callback(static_cast<uint64_t>(owner.value), body.succeeded, body.result);
            }
        }

        const size_t _laneCount;
        mutable std::mutex _mutex;
        std::vector<DbRequest> _requests;
        std::vector<std::string> _violations;
    };

    // World 가 존에 보낸 사람 단위 패킷 하나(W2ZPlayerStream 을 깐 것).
    struct ZoneStreamFrame
    {
        int64_t playerId{};
        uint64_t clientSessionId{};
        PacketId innerPacketId{};
        std::vector<byte> innerPayload;

        template <typename TPacket>
        [[nodiscard]] TPacket As() const
        {
            TPacket packet{};
            EXPECT_TRUE(Common::FromBytes(packet, innerPayload));
            return packet;
        }
    };

    // 그 목록에서 안쪽 id 가 맞는 것만.
    [[nodiscard]] inline std::vector<ZoneStreamFrame> Only(const std::vector<ZoneStreamFrame>& frames,
                                                           const PacketId innerPacketId)
    {
        return frames | std::views::filter([innerPacketId](const auto& frame) { return frame.innerPacketId == innerPacketId; })
            | std::ranges::to<std::vector>();
    }

    // World 가 Gateway 로 보낸 패킷 하나(W2GRelay 를 깐 것).
    struct GatewayFrame
    {
        uint64_t clientSessionId{};
        PacketId innerPacketId{};
        std::vector<byte> innerPayload;
    };

    // 태스크 기록. 존의 ZoneUnitOfWork 와 같은 길(태스크 타입 + Common::MakeTaskRecord)로 만든다.
    [[nodiscard]] inline Common::TaskRecord GoldRecord(const int64_t newValue, const int64_t prevValue)
    {
        return Common::MakeTaskRecord(Common::CurrencyUpdateTask(Common::CurrencyInfo{ECurrencyType::Gold, newValue},
                                                                 Common::CurrencyInfo{ECurrencyType::Gold, prevValue})).value();
    }

    [[nodiscard]] inline Common::TaskRecord ItemAddRecord(const Common::ItemInfo& info)
    {
        return Common::MakeTaskRecord(Common::ItemAddTask(info, Common::ItemInfo::kEmpty)).value();
    }

    class WorldFlowTest : public ::testing::Test
    {
    protected:
        static constexpr int32_t kChannelCapacity = 100;
        static constexpr std::string_view kPassword = "pw";

        // BASIC 레인 수. 기본은 1(넣은 순서 = 처리 순서). 주인 확인용 변형(WorldFlowMultiLaneTest)이 바꾼다.
        [[nodiscard]] virtual int32_t BasicLaneCount() const { return 1; }

        // 무패킷 시간 초과 설정. 기본은 제품 기본값(KeepAliveSettings{}), 끈 설정(timeout 0)을 보는 변형이 바꾼다.
        [[nodiscard]] virtual KeepAliveSettings KeepAlive() const { return KeepAliveSettings{}; }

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

            auto login = std::make_unique<LoginProcessor>(_playerManager, *_keepAlive);
            auto& loginRef = *login;
            auto basic = std::make_unique<BasicProcessor>(_playerManager, _zoneRegistry, loginRef, kChannelCapacity, *_keepAlive);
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

        // ── 레인 ─────────────────────────────────────────────────────────────────
        // 모든 레인이 조용해질 때까지 기다린다: 레인마다 끝에 표시를 넣고, 그동안 표시 말고 새로 들어온 메시지가 없으면 끝.
        // 실패(레인이 멈춤)는 치명적 실패다 -- 부르는 쪽은 ASSERT_NO_FATAL_FAILURE 로 감싼다.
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

        // 그 주인의 BASIC 레인을 막는다. 돌려준 것을 쥔 동안 넣은 메시지는 막힌 자리 뒤에 넣은 순서대로 줄 서고,
        // 그 레인이 처리하면서 새로 넣는 메시지는 그것들 뒤에 선다(예: 링크 해제가 대신 만드는 퇴장 완료).
        // 막는 메시지는 받침이 넣은 것이라 TakeBasicLaneMessages 의 레인별 수에서 뺀다(Pump 의 표시와 같다).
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

        // 그 주인이 가는 BASIC 레인 번호(제품과 같은 규칙, Core::LaneIndexOf).
        [[nodiscard]] static size_t BasicLaneOf(const int64_t owner)
        {
            const auto* const producer = Core::ProducerHolder::Instance().GetProducer(Core::EProducerType::Basic);
            return Core::LaneIndexOf(Core::OwnerId{owner}, static_cast<size_t>(producer->LaneCount()), true);
        }

        // 지난번 뒤로 BASIC 레인마다 들어온 메시지 수(받침이 넣은 것 -- Pump 의 표시, HoldBasic 의 막기 -- 는 뺀다).
        // 메시지가 어느 주인으로 들어갔는지 본다.
        [[nodiscard]] std::vector<uint64_t> TakeBasicLaneMessages()
        {
            const auto* const producer = Core::ProducerHolder::Instance().GetProducer(Core::EProducerType::Basic);
            const auto laneCount = static_cast<size_t>(producer->LaneCount());
            _basicLaneBaseline.resize(laneCount, 0);
            _basicHarnessPushes.resize(laneCount, 0);
            std::vector<uint64_t> messages(laneCount, 0);
            for (size_t lane = 0; lane < laneCount; ++lane)
            {
                const auto now = producer->PushCount(lane) - _basicHarnessPushes[lane];
                messages[lane] = now - _basicLaneBaseline[lane];
                _basicLaneBaseline[lane] = now;
            }
            return messages;
        }

        // ── 존 링크(존 -> World) ─────────────────────────────────────────────────
        void ZoneSends(const Core::Session::SPtr& zone, const PacketId packetId, const std::vector<byte>& payload)
        {
            const Core::PacketHeader header{.bodySize = static_cast<uint32_t>(payload.size()),
                                            .id = static_cast<uint16_t>(packetId)};
            _zoneHandler.OnPacket(zone, header, payload);
        }

        void RegisterZone(const Core::Session::SPtr& zone, const ZoneId zoneId, const float xMin)
        {
            ZoneSends(zone, PacketId::Z2WZoneRegister,
                      Common::ToBytes(Common::Z2WZoneRegister{.zoneId = zoneId, .channel = Common::kFirstChannel,
                                                              .xMin = xMin, .xMax = xMin + 100.0f,
                                                              .yMin = 0.0f, .yMax = 100.0f}));
        }

        // 존이 그 사람 봉투(Z2WPlayerStream)에 실어 보내는 것.
        template <typename TPacket>
        void ZoneSendsFor(const Core::Session::SPtr& zone, const PlayerId playerId, const Core::SessionId clientSessionId,
                          const TPacket& packet)
        {
            ZoneSends(zone, PacketId::Z2WPlayerStream,
                      Common::WrapPlayerStream(playerId.Value(), clientSessionId,
                                               static_cast<uint16_t>(TPacket::kPacketId), Common::ToBytes(packet)));
        }

        void ZoneLinkCloses(const Core::Session::SPtr& zone) { _zoneHandler.OnClosed(zone, std::error_code{}); }

        void GatewayLinkCloses() { _gatewayHandler.OnClosed(_gateway, std::error_code{}); }

        // ── Gateway 링크(Gateway -> World) ───────────────────────────────────────
        template <typename TPacket>
        void GatewaySendsFor(const Core::SessionId clientSessionId, const TPacket& packet)
        {
            const auto payload = Common::WrapRelay(clientSessionId, static_cast<uint16_t>(TPacket::kPacketId),
                                                   Common::ToBytes(packet));
            const Core::PacketHeader header{.bodySize = static_cast<uint32_t>(payload.size()),
                                            .id = static_cast<uint16_t>(PacketId::G2WRelay)};
            _gatewayHandler.OnPacket(_gateway, header, payload);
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
            std::vector<ZoneStreamFrame> result;
            for (const auto& frame : _tap.Take(zone))
            {
                if (frame.packetId != PacketId::W2ZPlayerStream)
                {
                    continue;
                }
                Common::W2ZPlayerStream stream{};
                EXPECT_TRUE(Common::FromBytes(stream, frame.payload));
                result.push_back(ZoneStreamFrame{
                    .playerId = stream.envelope.playerId,
                    .clientSessionId = stream.envelope.clientSessionId,
                    .innerPacketId = static_cast<PacketId>(stream.envelope.innerPacketId),
                    .innerPayload = std::vector<byte>(stream.innerPayload.begin(), stream.innerPayload.end()),
                });
            }
            return result;
        }

        // World 가 Gateway 로 보낸 것 전부: 클라이언트에 갈 것(W2GRelay 를 깐 것)과 끊기 지시(W2GDisconnectClient)의 세션. 둘 다 같은 탭에서
        // 꺼내므로 둘을 함께 봐야 하는 TC 는 이것을 쓴다(TakeGateway·TakeGatewayDisconnects 는 다른 쪽을 버린다).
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
                    EXPECT_TRUE(Common::FromBytes(packet, frame.payload));
                    result.disconnects.push_back(packet.clientSessionId);
                    continue;
                }
                const auto view = frame.packetId == PacketId::W2GRelay ? Common::UnwrapRelay(frame.payload)
                                                                      : std::optional<Common::RelayView>{};
                if (!view)
                {
                    continue;
                }
                result.relays.push_back(GatewayFrame{
                    .clientSessionId = view->envelope.clientSessionId,
                    .innerPacketId = static_cast<PacketId>(view->envelope.innerPacketId),
                    .innerPayload = std::vector<byte>(view->innerPayload.begin(), view->innerPayload.end()),
                });
            }
            return result;
        }

        [[nodiscard]] std::vector<GatewayFrame> TakeGateway() { return TakeGatewayAll().relays; }

        // 그 접속에 간 로그인 결과들(보낸 순서).
        [[nodiscard]] static std::vector<Common::W2CLogin> LoginResults(const std::vector<GatewayFrame>& frames,
                                                                        const Core::SessionId clientSessionId)
        {
            std::vector<Common::W2CLogin> results;
            for (const auto& frame : frames)
            {
                if (frame.clientSessionId == clientSessionId && frame.innerPacketId == PacketId::W2CLogin)
                {
                    Common::W2CLogin login{};
                    EXPECT_TRUE(Common::FromBytes(login, frame.innerPayload));
                    results.push_back(login);
                }
            }
            return results;
        }

        // ── DB ───────────────────────────────────────────────────────────────────
        // 보류해 둔 요청 하나를 끝낸다(그 요청의 주인 레인에서 콜백). 끝낸 뒤 레인이 조용해질 때까지 기다린다.
        // 가짜 DB 가 거절한 완료(두 번 끝내기, 같은 레인 순서 뒤집기)는 치명적 실패다.
        void CompleteDb(const size_t index, Core::DbResult result, const bool succeeded = true)
        {
            Core::PushMsg<Core::EProducerType::Db>(ETestMsg::DbComplete, Ids().db, Core::OwnerId{_fakeDb->OwnerOf(index)},
                                                   DbCompleteBody{index, succeeded, std::move(result)});
            ASSERT_NO_FATAL_FAILURE(Pump());
            const auto violations = _fakeDb->TakeViolations();
            for (const auto& violation : violations)
            {
                ADD_FAILURE() << violation;
            }
            ASSERT_TRUE(violations.empty()) << "가짜 DB 가 실제 DB 레인에서 생길 수 없는 완료를 거절했다";
        }

        // CompleteDb 와 같지만 BASIC 레인을 기다리지 않는다 -- HoldBasic 으로 BASIC 을 막아 둔 채 DB 콜백까지만 돌릴 때 쓴다.
        // DB 레인이 조용해질 때까지만 기다린다(콜백이 BASIC 에 넣은 메시지는 막힌 자리 뒤에 줄 선다).
        void CompleteDbWhileBasicIsHeld(const size_t index, Core::DbResult result, const bool succeeded = true)
        {
            Core::PushMsg<Core::EProducerType::Db>(ETestMsg::DbComplete, Ids().db, Core::OwnerId{_fakeDb->OwnerOf(index)},
                                                   DbCompleteBody{index, succeeded, std::move(result)});
            uint64_t probes = 0;
            ASSERT_NO_FATAL_FAILURE(ProbeAllLanes<Core::EProducerType::Db>(_dbProbe, probes));
            ASSERT_TRUE(_fakeDb->TakeViolations().empty());
        }

        // TIMER 레인에 검사 만기 하나를 넣고 TIMER 레인만 기다린다(BASIC 을 막아 둔 채 TIMER 가 고른 후보가 BASIC 에 줄 서는 것을 볼 때).
        void RunKeepAliveCheckWhileBasicIsHeld()
        {
            Core::PushMsg<Core::EProducerType::Timer>(EWorldMsg::TimerKeepAliveTick, Ids().timer, Core::OwnerId{kGlobalQueryKey});
            uint64_t probes = 0;
            ASSERT_NO_FATAL_FAILURE(ProbeAllLanes<Core::EProducerType::Timer>(_timerProbe, probes));
        }

        // 그 주인의 BASIC 레인 끝에 표시를 하나 넣고 처리될 때까지만 기다린다(다른 BASIC 레인을 막아 둔 채 한 레인만 돌릴 때).
        // 표시는 받침이 넣은 것이라 TakeBasicLaneMessages 의 레인별 수에서 뺀다.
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

        // 지난번 뒤로 BASIC 레인 전체에 들어온 메시지 수(TakeBasicLaneMessages 의 합).
        [[nodiscard]] uint64_t TakeBasicMessageCount()
        {
            uint64_t total = 0;
            for (const auto count : TakeBasicLaneMessages())
            {
                total += count;
            }
            return total;
        }

        [[nodiscard]] std::vector<DbRequest> DbRequests() const { return _fakeDb->Requests(); }

        // 이름으로 찾은 플레이어 행(usp_players_select 결과).
        [[nodiscard]] static Core::DbResult SelectResult(const PlayerId playerId, const std::string& playerName)
        {
            return Core::DbResult{Core::DbResultSet{
                Core::DbRow{playerId.Value(), playerName, HashPassword(std::string(kPassword))}}};
        }

        // usp_players_load 결과(① 우편 ② 재화 ③ 가방 ④ 직업·레벨·경험치). 골드·직업·레벨만 채운다. 직업·레벨은 DB 처럼 TINYINT(uint8_t),
        // 경험치는 INT(int64_t 로 읽힌다)로 온다.
        [[nodiscard]] static Core::DbResult LoadResult(const int64_t gold = 0,
                                                       const Common::ECharacterClass characterClass = Common::kDefaultClass,
                                                       const Common::LevelInfo level = Common::kStartLevel)
        {
            Core::DbResultSet currencies;
            if (gold != 0)
            {
                currencies.push_back(Core::DbRow{static_cast<int64_t>(ECurrencyType::Gold), gold});
            }
            return Core::DbResult{Core::DbResultSet{}, std::move(currencies), Core::DbResultSet{},
                                  Core::DbResultSet{Core::DbRow{std::to_underlying(characterClass), level.level, static_cast<int64_t>(level.exp)}}};
        }

        // 마지막으로 들어온 요청 번호. 요청이 없으면 치명적 실패.
        void LastDbRequest(size_t& index) const
        {
            const auto requests = DbRequests();
            ASSERT_FALSE(requests.empty()) << "DB 요청이 하나도 없다";
            index = requests.size() - 1;
        }

        // 마지막으로 들어온 요청이 그 SP 를 부르는지 보고 번호를 돌려준다. 아니면 치명적 실패.
        void LastDbRequestCalling(const std::string_view procedure, size_t& index) const
        {
            ASSERT_NO_FATAL_FAILURE(LastDbRequest(index));
            ASSERT_TRUE(DbRequests().at(index).Calls(procedure)) << "마지막 DB 요청이 " << procedure << " 가 아니다";
        }

        // 로그인 요청만 보내고 이름 조회(usp_players_select)까지 끝낸다. 콘텐츠 적재 요청은 보류된 채 남는다(없을 수도 있다).
        // 이 함수와 아래 함수의 실패는 치명적이다 -- TC 는 ASSERT_NO_FATAL_FAILURE 로 감싸 깨진 상태로 다음 단계를 돌리지 않는다.
        void LoginUntilLoad(const Core::SessionId clientSessionId, const PlayerId playerId, const std::string& playerName)
        {
            GatewaySendsFor(clientSessionId, Common::C2WLogin{.playerName = playerName, .password = std::string(kPassword)});
            ASSERT_NO_FATAL_FAILURE(Pump());
            size_t select = 0;
            ASSERT_NO_FATAL_FAILURE(LastDbRequestCalling("dbo.usp_players_select", select));
            ASSERT_NO_FATAL_FAILURE(CompleteDb(select, SelectResult(playerId, playerName)));
        }

        // 접속 + 로그인 전체(이름 조회 -> 콘텐츠 적재 -> 존 배정). 존 1 채널 1 로 들어간다.
        void ConnectAndLogin(const Core::SessionId clientSessionId, const PlayerId playerId, const std::string& playerName,
                             const int64_t gold = 0, const Common::ECharacterClass characterClass = Common::kDefaultClass)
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

        // TIMER 레인에 검사 만기 하나를 넣고(제품 타이머 콜백과 같은 메시지) 모든 레인이 조용해질 때까지 기다린다.
        void RunKeepAliveCheck()
        {
            Core::PushMsg<Core::EProducerType::Timer>(EWorldMsg::TimerKeepAliveTick, Ids().timer, Core::OwnerId{kGlobalQueryKey});
            ASSERT_NO_FATAL_FAILURE(Pump());
        }

        // World 가 Gateway 로 보낸 것 중 끊기 지시(W2GDisconnectClient)의 세션들. 다른 프레임(W2GRelay)은 버린다.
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

        // World 캐시가 다음 입장에 실어 보낼 골드.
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

        // 가짜 시계(ms). 레인 스레드가 읽으므로 원자값이다. 0 에서 시작하지 않는다(아직 갱신하지 않은 마지막 수신 시각 0 과 겹치지 않게).
        std::atomic<int64_t> _nowMs{1'000'000};
        // SetUp 이 KeepAlive() 설정과 위 가짜 시계로 만든다(레인보다 오래 산다 -- TearDown 이 레인을 먼저 세운다).
        std::unique_ptr<KeepAlivePolicy> _keepAlive;
        Z2WHandler _zoneHandler;
        G2WHandler _gatewayHandler;

        Core::Session::SPtr _gateway;
        Core::Session::SPtr _zone1;
        Core::Session::SPtr _zone2;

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

        // 레인마다 표시를 하나씩 넣고 전부 처리될 때까지 기다린다. 넣은 표시 수를 probes 에 더한다.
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
                Core::PushMsg<TProducer>(ETestMsg::Probe, probe, OwnerForLane(lane, laneCount), ProbeBody{std::move(done)});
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

        // 그 레인으로 가는 가장 작은 주인 값(제품과 같은 규칙).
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

        FakeDbProcessor* _fakeDb{};
        Core::ProcessorId _basicProbe{};
        Core::ProcessorId _dbProbe{};
        Core::ProcessorId _timerProbe{};
        std::vector<uint64_t> _basicHarnessPushes;
        std::vector<uint64_t> _basicLaneBaseline;
    };
}
