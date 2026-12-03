#include "chat.hpp"

#include <cerrno>
#include <csignal>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

#include <poll.h>
#include <unistd.h>

namespace {

using Clock = std::chrono::steady_clock;

enum class InputResult { Line, End, Timeout };

class ConsoleInput {
public:
    InputResult ReadLine(std::string& line, Clock::time_point deadline)
    {
        for (;;) {
            const auto remaining =
                std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
            if (remaining.count() <= 0) {
                return InputResult::Timeout;
            }

            const auto newline = pending_.find('\n');
            if (newline != std::string::npos) {
                line = pending_.substr(0, newline);
                pending_.erase(0, newline + 1);
                return InputResult::Line;
            }
            if (eof_) {
                if (pending_.empty()) {
                    return InputResult::End;
                }
                line = std::exchange(pending_, {});
                return InputResult::Line;
            }
            if (pending_.size() > kMaxMessageSize + 64) {
                throw std::length_error("Слишком длинная строка ввода");
            }

            pollfd descriptor{STDIN_FILENO, POLLIN, 0};
            const int ready = poll(&descriptor, 1, static_cast<int>(remaining.count()));
            if (ready == 0) {
                return InputResult::Timeout;
            }
            if (ready == -1) {
                if (errno == EINTR) {
                    continue;
                }
                throw std::system_error(errno, std::generic_category(), "poll stdin");
            }

            char buffer[4096];
            const ssize_t count = read(STDIN_FILENO, buffer, sizeof(buffer));
            if (count > 0) {
                pending_.append(buffer, static_cast<std::size_t>(count));
            } else if (count == 0) {
                eof_ = true;
            } else if (errno != EINTR && errno != EAGAIN) {
                throw std::system_error(errno, std::generic_category(), "read stdin");
            }
        }
    }

private:
    std::string pending_;
    bool eof_ = false;
};

std::optional<Message> ParseMessage(const std::string& line)
{
    std::istringstream input(line);
    std::string sender;
    std::string recipient;
    std::string text;
    if (!(input >> sender >> recipient) || !std::getline(input >> std::ws, text) || text.empty() ||
        text.size() > kMaxMessageSize) {
        return std::nullopt;
    }

    Role role;
    if (sender == "host") {
        role = Role::Host;
    } else if (sender == "client") {
        role = Role::Client;
    } else {
        return std::nullopt;
    }

    Recipient target;
    if (recipient == "all") {
        target = Recipient::Everyone;
    } else if (recipient == "host") {
        target = Recipient::Host;
    } else if (recipient == "client") {
        target = Recipient::Client;
    } else {
        return std::nullopt;
    }

    return Message{role, target, std::chrono::system_clock::now(), std::move(text)};
}

Message ReceiveClientMessage(Conn& connection, MessageSync& sync, MessageKind expected)
{
    auto reply = sync.Receive(connection, Role::Client);
    if (!reply || reply->sender != Role::Client || reply->kind != expected) {
        throw std::runtime_error("Неожиданный ответ клиента");
    }
    return std::move(*reply);
}

}

bool IsVisibleTo(const Message& message, Role viewer)
{
    const auto recipient = viewer == Role::Host ? Recipient::Host : Recipient::Client;
    return message.sender == viewer || message.recipient == Recipient::Everyone ||
           message.recipient == recipient;
}

void DisplayMessage(const Message& message, Role viewer)
{
    if (!IsVisibleTo(message, viewer)) {
        return;
    }

    const char* participant = viewer == Role::Host ? "хост" : "клиент";
    const char* sender = message.sender == Role::Host ? "хост" : "клиент";
    const char* visibility = message.recipient == Recipient::Everyone ? "общее" : "личное";
    std::cout << '[' << participant << "] " << sender << " (" << visibility << "): "
              << message.text << std::endl;
}

void RunHost(Conn& connection, MessageSync& sync, pid_t child_pid)
{
    std::cout << "Ввод: <host|client> <all|host|client> <текст>. Выход: /quit" << std::endl;

    ConsoleInput input;
    auto last_client_message = Clock::now();
    for (;;) {
        std::string line;
        const auto result = input.ReadLine(line, last_client_message + kClientIdleTimeout);
        if (result == InputResult::Timeout) {
            std::cerr << "[хост] Клиент не отправлял сообщения одну минуту" << std::endl;
            if (kill(child_pid, SIGKILL) == -1 && errno != ESRCH) {
                throw std::system_error(errno, std::generic_category(), "kill SIGKILL");
            }
            return;
        }
        if (result == InputResult::End || line == "/quit") {
            sync.Send(connection, {
                Role::Host, Recipient::Client, std::chrono::system_clock::now(), {}, MessageKind::Stop,
            });
            return;
        }

        auto message = ParseMessage(line);
        if (!message) {
            std::cerr << "[хост] Ожидается <host|client> <all|host|client> <текст до 64 КиБ>\n";
            continue;
        }

        if (message->sender == Role::Host) {
            DisplayMessage(*message, Role::Host);
            if (IsVisibleTo(*message, Role::Client)) {
                sync.Send(connection, *message);
                ReceiveClientMessage(connection, sync, MessageKind::Acknowledgment);
            }
        } else {
            message->sender = Role::Host;
            message->kind = MessageKind::ClientInput;
            sync.Send(connection, *message);
            const auto reply = ReceiveClientMessage(connection, sync, MessageKind::Chat);
            last_client_message = Clock::now();
            DisplayMessage(reply, Role::Host);
        }
    }
}
