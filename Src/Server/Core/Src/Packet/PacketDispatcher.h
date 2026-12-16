#pragma once

namespace Core
{
    // 정의가 .cpp 에 있다(로그 카테고리가 Core 것이라 헤더에서 부를 수 없다).
    void LogParseFailure(const uint16_t packetId, const size_t payloadBytes);

    template <typename TPacketId, typename TContext>
    class PacketDispatcher
    {
    public:
        using Handler = std::function<void(const TContext&, std::span<const byte>)>;

        template <typename F>
        void Register(const TPacketId id, F&& handler)
        {
            _handlers[id] = std::forward<F>(handler);
        }

        // 전제: self 는 핸들러를 소유한 객체 자신(this)이다 -- 수명을 관리하지 않는다(dispatcher 가 더 오래 살 수 없다).
        // TContext 가 포인터이고 핸들러가 참조를 받으면 한 번 역참조해 넘긴다.
        template <typename TSelf, typename TArg>
        void Register(const TPacketId id, TSelf* const self, void (TSelf::* const method)(TArg, std::span<const byte>))
        {
            _handlers[id] = [self, method](const TContext& context, const std::span<const byte> payloadBytes)
            {
                if constexpr (std::is_invocable_v<decltype(method), TSelf*, const TContext&, std::span<const byte>>)
                {
                    (self->*method)(context, payloadBytes);
                }
                else
                {
                    (self->*method)(*context, payloadBytes);
                }
            };
        }

        // 형식이 깨진 페이로드는 로그 + 버림, 답하지 않는다(정상 클라이언트는 실패할 수 없고, 답하면 통과하는 형식을 알려 주는 셈).
        // TryFromBytes 는 한정 없이 불러 ADL 로 TPacket 네임스페이스(Common)의 것을 찾는다 -- Core 는 와이어 포맷을 모른다.
        // 해석한 패킷은 핸들러를 부르는 람다의 지역 변수라 TPacket&& 로 받는 핸들러는 안의 컨테이너를 옮겨 가도 된다.
        template <typename TSelf, typename TPacket>
        void Register(TSelf* const self, void (TSelf::* const method)(const TContext&, const TPacket&))
        {
            RegisterParsed<TPacket>([self, method](const TContext& context, TPacket&& packet)
            {
                (self->*method)(context, packet);
            });
        }

        template <typename TSelf, typename TPacket>
        void Register(TSelf* const self, void (TSelf::* const method)(const TContext&, TPacket&&))
        {
            RegisterParsed<TPacket>([self, method](const TContext& context, TPacket&& packet)
            {
                (self->*method)(context, std::move(packet));
            });
        }

        template <typename TPacket>
        void Register(void (* const function)(const TContext&, const TPacket&))
        {
            RegisterParsed<TPacket>([function](const TContext& context, TPacket&& packet)
            {
                function(context, packet);
            });
        }

        template <typename TPacket>
        void Register(void (* const function)(const TContext&, TPacket&&))
        {
            RegisterParsed<TPacket>([function](const TContext& context, TPacket&& packet)
            {
                function(context, std::move(packet));
            });
        }

        void Dispatch(const TPacketId id, const TContext& context, const std::span<const byte> payloadBytes) const
        {
            if (const auto it = _handlers.find(id); it != _handlers.end())
            {
                it->second(context, payloadBytes);
            }
        }

        [[nodiscard]] bool HasHandler(const TPacketId id) const
        {
            return _handlers.contains(id);
        }

    private:
        template <typename TPacket, typename TCall>
        void RegisterParsed(const TCall call)
        {
            _handlers[TPacket::kPacketId] = [call](const TContext& context, const std::span<const byte> payloadBytes)
            {
                if (auto packet = ParsePacket<TPacket>(payloadBytes))
                {
                    call(context, std::move(*packet));
                }
            };
        }

        template <typename TPacket>
        [[nodiscard]] static std::optional<TPacket> ParsePacket(const std::span<const byte> payloadBytes)
        {
            std::optional<TPacket> packet{std::in_place};
            if (!TryFromBytes(*packet, payloadBytes))
            {
                LogParseFailure(static_cast<uint16_t>(TPacket::kPacketId), payloadBytes.size());
                return std::nullopt;
            }
            return packet;
        }

        std::unordered_map<TPacketId, Handler> _handlers;
    };
}
