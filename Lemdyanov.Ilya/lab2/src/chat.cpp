#include "chat.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

#include <poll.h>
#include <sys/signalfd.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

using Clock = std::chrono::steady_clock;

enum class InputResult { Line, End, Timeout, ClientExited, HostCommand, Interrupted };

struct InputLine {
    std::string text;
    Role role = Role::Host;
    std::chrono::system_clock::time_point submitted_at{};
};

class ConsoleInput {
public:
    ConsoleInput(int client_terminal, int signal_fd, pid_t child_pid, const HostUi* ui)
        : sources_{{{ui && client_terminal >= 0 ? client_terminal : STDIN_FILENO,
                     ui ? Role::Client : Role::Host},
                    {ui ? -1 : client_terminal, Role::Client}}},
          signal_fd_(signal_fd), child_pid_(child_pid), command_fd_(ui ? ui->command_fd : -1)
    {
    }

    InputResult ReadLine(InputLine& line, Clock::time_point deadline)
    {
        for (;;) {
            if (const auto event = ReadSessionEvent()) {
                return *event;
            }
            const auto remaining =
                std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
            if (remaining.count() <= 0) {
                return InputResult::Timeout;
            }

            std::array<pollfd, 4> descriptors{};
            for (std::size_t offset = 0; offset < sources_.size(); ++offset) {
                const auto index = (next_ + offset) % sources_.size();
                auto& source = sources_[index];
                const auto newline = source.pending.find('\n');
                if (newline != std::string::npos) {
                    line = {newline <= kMaxLineSize ? source.pending.substr(0, newline) : std::string{},
                            source.role, source.last_read_at};
                    source.pending.erase(0, newline + 1);
                    next_ = (index + 1) % sources_.size();
                    return InputResult::Line;
                }
                if (source.eof) {
                    if (!source.pending.empty()) {
                        line = {std::exchange(source.pending, {}), source.role, source.last_read_at};
                        return InputResult::Line;
                    }
                    return InputResult::End;
                }
                if (source.pending.size() > kMaxLineSize) {
                    source.pending.clear();
                    source.discarding = true;
                    line = {{}, source.role};
                    return InputResult::Line;
                }
                descriptors[index] = {source.fd, POLLIN, 0};
            }
            descriptors[2] = {signal_fd_, POLLIN, 0};
            descriptors[3] = {command_fd_, POLLIN, 0};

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

            if (descriptors[2].revents != 0) {
                continue;
            }
            if (descriptors[3].revents != 0) {
                return InputResult::HostCommand;
            }
            for (std::size_t index = 0; index < sources_.size(); ++index) {
                if (descriptors[index].revents != 0) {
                    ReadAvailable(sources_[index], descriptors[index].revents);
                }
            }
        }
    }

private:
    static constexpr std::size_t kMaxLineSize = kMaxMessageSize + 64;

    struct Source {
        int fd;
        Role role;
        std::string pending{};
        std::chrono::system_clock::time_point last_read_at{};
        bool eof = false;
        bool discarding = false;
    };

    std::optional<InputResult> ReadSessionEvent() const
    {
        for (;;) {
            signalfd_siginfo event{};
            const auto count = read(signal_fd_, &event, sizeof(event));
            if (count == -1) {
                if (errno == EAGAIN) {
                    return std::nullopt;
                }
                if (errno == EINTR) {
                    continue;
                }
                throw std::system_error(errno, std::generic_category(), "read signalfd");
            }
            if (count != static_cast<ssize_t>(sizeof(event))) {
                throw std::runtime_error("Неполное событие signalfd");
            }
            if (event.ssi_signo != SIGCHLD) {
                return InputResult::Interrupted;
            }
            siginfo_t status{};
            int result;
            do {
                result = waitid(P_PID, child_pid_, &status, WEXITED | WNOHANG | WNOWAIT);
            } while (result == -1 && errno == EINTR);
            if (result == -1) {
                throw std::system_error(errno, std::generic_category(), "waitid");
            }
            if (status.si_pid == child_pid_) {
                return InputResult::ClientExited;
            }
        }
    }

    static void ReadAvailable(Source& source, short events)
    {
        char buffer[4096];
        const ssize_t count = read(source.fd, buffer, sizeof(buffer));
        if (count > 0) {
            source.last_read_at = std::chrono::system_clock::now();
            std::string_view input(buffer, static_cast<std::size_t>(count));
            if (source.discarding) {
                const auto newline = input.find('\n');
                if (newline == std::string_view::npos) {
                    return;
                }
                input.remove_prefix(newline + 1);
                source.discarding = false;
            }
            source.pending.append(input);
        } else if (count == 0 || (errno == EIO && (events & POLLHUP) != 0)) {
            source.eof = true;
        } else if (errno != EINTR && errno != EAGAIN) {
            throw std::system_error(errno, std::generic_category(), "read console");
        }
    }

    std::array<Source, 2> sources_;
    int signal_fd_;
    pid_t child_pid_;
    int command_fd_;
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

    return Message{role, target, line.submitted_at, std::move(text)};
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
    if (!std::cout) {
        throw std::runtime_error("Не удалось вывести сообщение");
    }
}

bool RunHost(Conn& connection, MessageSync& sync, pid_t child_pid, int client_terminal,
             int signal_fd, const HostUi* ui)
{
    const bool shared_console = !ui && client_terminal == -1;
    if (!ui || client_terminal == -1) {
        std::cout << (ui ? "Ввод клиента: " : "Ввод: ");
        if (shared_console) {
            std::cout << "<host|client> ";
        }
        std::cout << "<all|host|client> <текст>. Выход: /quit" << std::endl;
    }

    const auto stop = [&] {
        sync.Send(connection, {
            Role::Host, Recipient::Client, std::chrono::system_clock::now(), {}, MessageKind::Stop,
        });
    };
    const auto display = [&](const Message& message) {
        if (!ui) {
            DisplayMessage(message, Role::Host);
        } else if (IsVisibleTo(message, Role::Host)) {
            ui->display(message);
        }
    };

    ConsoleInput input(client_terminal, signal_fd, child_pid, ui);
    auto last_client_message = Clock::now();
    for (;;) {
        InputLine line;
        const auto result = input.ReadLine(line, last_client_message + kClientIdleTimeout);
        if (result == InputResult::ClientExited) {
            return false;
        }
        if (result == InputResult::Timeout) {
            const std::string reason = "Клиент не отправлял сообщения одну минуту";
            std::cerr << "[хост] " << reason << std::endl;
            if (ui) {
                ui->status(reason);
            }
            if (kill(child_pid, SIGKILL) == -1 && errno != ESRCH) {
                throw std::system_error(errno, std::generic_category(), "kill SIGKILL");
            }
            return false;
        }
        if (result == InputResult::End || result == InputResult::Interrupted ||
            line.text == "/quit") {
            stop();
            return result == InputResult::Interrupted;
        }

        auto message = result == InputResult::HostCommand
                           ? ui->take_command()
                           : ParseMessage(line, shared_console);
        if (!message) {
            if (result == InputResult::HostCommand) {
                stop();
                return false;
            }
            if (line.role == Role::Client) {
                const int output = client_terminal == -1 ? STDERR_FILENO : client_terminal;
                if (dprintf(output, "Ожидается <all|host|client> <текст до 64 КиБ>\n") == -1) {
                    throw std::system_error(errno, std::generic_category(), "write client terminal");
                }
            } else {
                std::cerr << "Ожидается " << (shared_console ? "<host|client> " : "")
                          << "<all|host|client> <текст до 64 КиБ>\n";
            }
            continue;
        }

        if (message->sender == Role::Host) {
            display(*message);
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
            display(reply);
        }
    }
}
