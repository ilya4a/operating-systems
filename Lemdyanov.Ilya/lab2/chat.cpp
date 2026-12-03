#include "chat.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdio>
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

struct InputLine {
    std::string text;
    Role role = Role::Host;
};

class ConsoleInput {
public:
    explicit ConsoleInput(int client_terminal)
        : sources_{{{STDIN_FILENO, Role::Host}, {client_terminal, Role::Client}}}
    {
    }

    InputResult ReadLine(InputLine& line, Clock::time_point deadline)
    {
        for (;;) {
            const auto remaining =
                std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
            if (remaining.count() <= 0) {
                return InputResult::Timeout;
            }

            std::array<pollfd, 2> descriptors{};
            for (std::size_t offset = 0; offset < sources_.size(); ++offset) {
                const auto index = (next_ + offset) % sources_.size();
                auto& source = sources_[index];
                const auto newline = source.pending.find('\n');
                if (newline != std::string::npos) {
                    line = {source.pending.substr(0, newline), source.role};
                    source.pending.erase(0, newline + 1);
                    next_ = (index + 1) % sources_.size();
                    return InputResult::Line;
                }
                if (source.eof) {
                    if (!source.pending.empty()) {
                        line = {std::exchange(source.pending, {}), source.role};
                        return InputResult::Line;
                    }
                    return InputResult::End;
                }
                if (source.pending.size() > kMaxMessageSize + 64) {
                    throw std::length_error("Слишком длинная строка ввода");
                }
                descriptors[index] = {source.fd, POLLIN, 0};
            }

            const int ready = poll(descriptors.data(), descriptors.size(),
                                   static_cast<int>(remaining.count()));
            if (ready == 0) {
                return InputResult::Timeout;
            }
            if (ready == -1) {
                if (errno == EINTR) {
                    continue;
                }
                throw std::system_error(errno, std::generic_category(), "poll");
            }

            for (std::size_t index = 0; index < sources_.size(); ++index) {
                if (descriptors[index].revents != 0) {
                    ReadAvailable(sources_[index], descriptors[index].revents);
                }
            }
        }
    }

private:
    struct Source {
        int fd;
        Role role;
        std::string pending{};
        bool eof = false;
    };

    static void ReadAvailable(Source& source, short events)
    {
        char buffer[4096];
        const ssize_t count = read(source.fd, buffer, sizeof(buffer));
        if (count > 0) {
            source.pending.append(buffer, static_cast<std::size_t>(count));
        } else if (count == 0 || (errno == EIO && (events & POLLHUP) != 0)) {
            source.eof = true;
        } else if (errno != EINTR && errno != EAGAIN) {
            throw std::system_error(errno, std::generic_category(), "read console");
        }
    }

    std::array<Source, 2> sources_;
    std::size_t next_ = 0;
};

std::optional<Message> ParseMessage(const InputLine& line, bool shared_console)
{
    std::istringstream input(line.text);
    Role role = line.role;
    if (shared_console) {
        std::string sender;
        input >> sender;
        if (sender == "host") {
            role = Role::Host;
        } else if (sender == "client") {
            role = Role::Client;
        } else {
            return std::nullopt;
        }
    }

    std::string recipient;
    std::string text;
    if (!(input >> recipient) || !std::getline(input >> std::ws, text) || text.empty() ||
        text.size() > kMaxMessageSize) {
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

void RunHost(Conn& connection, MessageSync& sync, pid_t child_pid, int client_terminal)
{
    const bool shared_console = client_terminal == -1;
    std::cout << "Ввод: ";
    if (shared_console) {
        std::cout << "<host|client> ";
    }
    std::cout << "<all|host|client> <текст>. Выход: /quit" << std::endl;

    ConsoleInput input(client_terminal);
    auto last_client_message = Clock::now();
    for (;;) {
        InputLine line;
        const auto result = input.ReadLine(line, last_client_message + kClientIdleTimeout);
        if (result == InputResult::Timeout) {
            std::cerr << "[хост] Клиент не отправлял сообщения одну минуту" << std::endl;
            if (kill(child_pid, SIGKILL) == -1 && errno != ESRCH) {
                throw std::system_error(errno, std::generic_category(), "kill SIGKILL");
            }
            return;
        }
        if (result == InputResult::End || line.text == "/quit") {
            sync.Send(connection, {
                Role::Host, Recipient::Client, std::chrono::system_clock::now(), {}, MessageKind::Stop,
            });
            return;
        }

        auto message = ParseMessage(line, shared_console);
        if (!message) {
            if (line.role == Role::Client) {
                if (dprintf(client_terminal, "Ожидается <all|host|client> <текст до 64 КиБ>\n") == -1) {
                    throw std::system_error(errno, std::generic_category(), "write client terminal");
                }
            } else {
                std::cerr << "Ожидается " << (shared_console ? "<host|client> " : "")
                          << "<all|host|client> <текст до 64 КиБ>\n";
            }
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
