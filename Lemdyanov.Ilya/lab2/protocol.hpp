#pragma once

#include <chrono>
#include <string>

enum class Role { Host, Client };
enum class Recipient { Everyone, Host, Client };

struct Message {
    Role sender;
    Recipient recipient;
    std::chrono::system_clock::time_point sent_at;
    std::string text;
};

inline constexpr auto kOperationTimeout = std::chrono::seconds{5};
inline constexpr auto kClientIdleTimeout = std::chrono::minutes{1};
