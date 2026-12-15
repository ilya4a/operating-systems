#include "protocol.hpp"

#include "conn.hpp"

#include <array>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {

using Clock = std::chrono::system_clock;
using Timestamp = Clock::duration;
static_assert(std::numeric_limits<Timestamp::rep>::is_signed &&
              std::numeric_limits<Timestamp::rep>::digits <= std::numeric_limits<std::int64_t>::digits);

constexpr std::size_t kTimestampOffset = 3;
constexpr std::size_t kSizeOffset = kTimestampOffset + sizeof(std::int64_t);
using Header = std::array<std::uint8_t, kSizeOffset + sizeof(std::uint32_t)>;

}

void WriteMessage(Conn& connection, const Message& message)
{
    if (message.text.size() > kMaxMessageSize) {
        throw std::length_error("Сообщение превышает 64 КиБ");
    }

    Header header{
        static_cast<std::uint8_t>(message.kind),
        static_cast<std::uint8_t>(message.sender),
        static_cast<std::uint8_t>(message.recipient),
    };
    const std::int64_t timestamp = message.sent_at.time_since_epoch().count();
    const auto size = static_cast<std::uint32_t>(message.text.size());
    std::memcpy(header.data() + kTimestampOffset, &timestamp, sizeof(timestamp));
    std::memcpy(header.data() + kSizeOffset, &size, sizeof(size));

    connection.Write(header.data(), header.size());
    if (size != 0) {
        connection.Write(message.text.data(), size);
    }
}

std::optional<Message> ReadMessage(Conn& connection)
{
    Header header;
    if (!connection.Read(header.data(), header.size())) {
        return std::nullopt;
    }

    const auto kind = header[0];
    const auto sender = header[1];
    const auto recipient = header[2];
    std::int64_t timestamp;
    std::uint32_t size;
    std::memcpy(&timestamp, header.data() + kTimestampOffset, sizeof(timestamp));
    std::memcpy(&size, header.data() + kSizeOffset, sizeof(size));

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

    if (timestamp < Timestamp::min().count() || timestamp > Timestamp::max().count()) {
        throw std::runtime_error("Некорректное время отправки");
    }

    std::string text(size, '\0');
    if (size != 0 && !connection.Read(text.data(), size)) {
        throw std::runtime_error("Неполный текст сообщения");
    }

    return Message{
        static_cast<Role>(sender),
        static_cast<Recipient>(recipient),
        Clock::time_point{Timestamp{static_cast<Timestamp::rep>(timestamp)}},
        std::move(text),
        static_cast<MessageKind>(kind),
    };
}
