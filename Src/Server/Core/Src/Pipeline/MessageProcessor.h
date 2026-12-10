#pragma once

#include "Server/Core/Src/Pipeline/Message.h"

namespace Core
{
    class MessageProducer;

    // RegistHandler() 는 AddProcessor 가 기동 때 한 번 부른다. OnMessage() 는 얹힌 레인 스레드에서 돌고 같은 ownerId 끼리는
    // 겹치지 않고 보낸 순서대로다 -- 그래서 ownerId 단위 상태는 락이 없다.
    // 함정: 여러 ownerId 가 같이 보는 상태를 멤버로 두면 그 보호가 깨진다(RwLocked 필요).
    class MessageProcessor
    {
        friend class MessageProducer;

    public:
        using UPtr = std::unique_ptr<MessageProcessor>;

        virtual ~MessageProcessor() = default;

        MessageProcessor(const MessageProcessor&) = delete;
        MessageProcessor& operator=(const MessageProcessor&) = delete;

        [[nodiscard]] virtual std::string_view Name() const = 0;

        virtual void RegistHandler() = 0;

        // 레인 스레드가 부른다. 표에 없으면 버리고 알린다(조용히 사라지면 원인을 찾을 데가 없다).
        void OnMessage(const Message& message)
        {
            const auto found = _handlers.find(message.msgType);
            if (found == _handlers.end())
            {
                LOG.Warning(ELogCategory::General, "등록되지 않은 메시지")
                    .KV("Processor", Name()).KV("MsgType", message.msgType);
                return;
            }

            // 레인 스레드의 마지막 방어선: 여기를 넘은 예외는 std::terminate 다. 메시지 하나를 버리고 레인은 살린다.
            // 예외를 실패로 바꿔 돌려줘야 하는 자리(DB 결과 콜백 등)는 핸들러가 먼저 잡는다.
            try
            {
                found->second(message);
            }
            catch (const std::exception& ex)
            {
                LOG.Error(ELogCategory::General, "메시지 처리 중 예외, 이 메시지를 버린다")
                    .KV("Processor", Name()).KV("MsgType", message.msgType)
                    .KV("OwnerId", message.msgOwnerId.value).KV("What", ex.what());
            }
            catch (...)
            {
                LOG.Error(ELogCategory::General, "메시지 처리 중 알 수 없는 예외, 이 메시지를 버린다")
                    .KV("Processor", Name()).KV("MsgType", message.msgType)
                    .KV("OwnerId", message.msgOwnerId.value);
            }
        }

        [[nodiscard]] ProcessorId GetProcessorId() const noexcept { return _processorId; }

    protected:
        MessageProcessor() = default;

        template <typename TMsgId, typename TSelf, typename TBody>
        void Regist(const TMsgId msgType, void (TSelf::* const method)(const OwnerId&, const TBody&))
        {
            auto* const self = static_cast<TSelf*>(this);
            _handlers[static_cast<uint32_t>(msgType)] =
                [self, method](const Message& message)
                {
                    (self->*method)(message.msgOwnerId, *static_cast<const TBody*>(message.body.get()));
                };
        }

        // 받은 본문을 다른 레인으로 다시 넣을 때 쓴다(const 참조로 받으면 본문 전체를 복사해야 한다).
        template <typename TMsgId, typename TSelf, typename TBody>
        void Regist(const TMsgId msgType,
                    void (TSelf::* const method)(const OwnerId&, const std::shared_ptr<const TBody>&))
        {
            auto* const self = static_cast<TSelf*>(this);
            _handlers[static_cast<uint32_t>(msgType)] =
                [self, method](const Message& message)
                {
                    (self->*method)(message.msgOwnerId, std::static_pointer_cast<const TBody>(message.body));
                };
        }

        template <typename TMsgId, typename TSelf>
        void Regist(const TMsgId msgType, void (TSelf::* const method)(const OwnerId&))
        {
            auto* const self = static_cast<TSelf*>(this);
            _handlers[static_cast<uint32_t>(msgType)] =
                [self, method](const Message& message) { (self->*method)(message.msgOwnerId); };
        }

    private:
        std::unordered_map<uint32_t, std::function<void(const Message&)>> _handlers;

        // AddProcessor 가 채운다(그래서 friend). 그 전에는 유효하지 않다.
        ProcessorId _processorId{};
    };
}
