#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

class Conn;

enum class Role : std::uint8_t { Host = 0, Client = 1 };
enum class Recipient : std::uint8_t { Everyone = 0, Host = 1, Client = 2 };
enum class MessageKind : std::uint8_t { Chat = 0, ClientInput = 1, Acknowledgment = 2, Stop = 3 };

struct Message {
    Role sender;
    Recipient recipient;
    std::chrono::system_clock::time_point sent_at;
    std::string text;
    MessageKind kind = MessageKind::Chat;
};

void WriteMessage(Conn& connection, const Message& message);
std::optional<Message> ReadMessage(Conn& connection);

inline constexpr auto kOperationTimeout = std::chrono::seconds{5};
inline constexpr auto kClientIdleTimeout = std::chrono::minutes{1};
inline constexpr std::uint32_t kMaxMessageSize = 64 * 1024;
