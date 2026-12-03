#include "protocol.hpp"

#include "conn.hpp"

#include <stdexcept>
#include <utility>

namespace {

using Clock = std::chrono::system_clock;
using Timestamp = std::chrono::duration<std::int64_t, std::milli>;

}

void WriteMessage(Conn& connection, const Message& message)
{
    if (message.text.size() > kMaxMessageSize) {
        throw std::length_error("Сообщение превышает 64 КиБ");
    }

    const auto sender = static_cast<std::uint8_t>(message.sender);
    const auto kind = static_cast<std::uint8_t>(message.kind);
    const auto recipient = static_cast<std::uint8_t>(message.recipient);
    const auto timestamp = std::chrono::duration_cast<Timestamp>(message.sent_at.time_since_epoch()).count();
    const auto size = static_cast<std::uint32_t>(message.text.size());

    connection.Write(&kind, sizeof(kind));
    connection.Write(&sender, sizeof(sender));
    connection.Write(&recipient, sizeof(recipient));
    connection.Write(&timestamp, sizeof(timestamp));
    connection.Write(&size, sizeof(size));
    if (size != 0) {
        connection.Write(message.text.data(), size);
    }
}

std::optional<Message> ReadMessage(Conn& connection)
{
    std::uint8_t kind;
    if (!connection.Read(&kind, sizeof(kind))) {
        return std::nullopt;
    }

    std::uint8_t sender;
    std::uint8_t recipient;
    std::int64_t timestamp;
    std::uint32_t size;
    if (!connection.Read(&sender, sizeof(sender)) ||
        !connection.Read(&recipient, sizeof(recipient)) ||
        !connection.Read(&timestamp, sizeof(timestamp)) ||
        !connection.Read(&size, sizeof(size))) {
        throw std::runtime_error("Неполный заголовок сообщения");
    }

    if (sender > static_cast<std::uint8_t>(Role::Client) ||
        recipient > static_cast<std::uint8_t>(Recipient::Client)) {
        throw std::runtime_error("Некорректный отправитель или адресат");
    }
    if (kind > static_cast<std::uint8_t>(MessageKind::Stop)) {
        throw std::runtime_error("Некорректный тип сообщения");
    }
    if (size > kMaxMessageSize) {
        throw std::length_error("Сообщение превышает 64 КиБ");
    }

    const Timestamp sent_at{timestamp};
    if (sent_at < std::chrono::duration_cast<Timestamp>(Clock::duration::min()) ||
        sent_at > std::chrono::duration_cast<Timestamp>(Clock::duration::max())) {
        throw std::runtime_error("Некорректное время отправки");
    }

    std::string text(size, '\0');
    if (size != 0 && !connection.Read(text.data(), size)) {
        throw std::runtime_error("Неполный текст сообщения");
    }

    return Message{
        static_cast<Role>(sender),
        static_cast<Recipient>(recipient),
        Clock::time_point{std::chrono::duration_cast<Clock::duration>(sent_at)},
        std::move(text),
        static_cast<MessageKind>(kind),
    };
}
