#include "chat.hpp"

#include <csignal>
#include <cstdlib>
#include <iostream>

#include <sys/eventfd.h>
#include <sys/signalfd.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

void Require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

}

int main()
{
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    Require(sigprocmask(SIG_BLOCK, &mask, nullptr) == 0, "Could not block SIGCHLD");
    const int signal_fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    const int command_fd = eventfd(2, EFD_SEMAPHORE | EFD_CLOEXEC);
    const int terminal_fd = eventfd(0, EFD_CLOEXEC);
    Require(signal_fd >= 0 && command_fd >= 0 && terminal_fd >= 0, "Could not open test descriptors");

    auto connection = MakeConnection();
    connection->PrepareBeforeFork();
    MessageSync sync;
    const pid_t client = fork();
    Require(client >= 0, "Could not fork chat client");
    if (client == 0) {
        alarm(8);
        connection->OpenAfterFork(Role::Client);
        RunChild(*connection, sync);
        return EXIT_SUCCESS;
    }
    connection->OpenAfterFork(Role::Host);

    using Clock = std::chrono::system_clock;
    const auto sent_at = Clock::time_point{Clock::duration{123456789}};
    sync.Send(*connection, {Role::Host, Recipient::Host, sent_at, "client message",
                            MessageKind::ClientInput});
    const auto reply = sync.Receive(*connection, Role::Client);
    Require(reply && reply->sent_at == sent_at, "Forwarding changed the client's original send time");

    const pid_t helper = fork();
    Require(helper >= 0, "Could not fork helper");
    if (helper == 0) {
        _exit(EXIT_SUCCESS);
    }
    siginfo_t helper_status{};
    Require(waitid(P_PID, helper, &helper_status, WEXITED | WNOWAIT) == 0 &&
                helper_status.si_pid == helper, "Helper did not exit");

    bool submitted = false;
    bool displayed = false;
    const HostUi ui{
        command_fd,
        [&]() -> std::optional<Message> {
            eventfd_t count;
            Require(eventfd_read(command_fd, &count) == 0, "Could not read the command");
            if (submitted) {
                return std::nullopt;
            }
            submitted = true;
            return Message{Role::Host, Recipient::Client, sent_at, "host message"};
        },
        [&](const Message& message) {
            Require(message.sent_at == sent_at, "Host dispatch changed the original send time");
            displayed = true;
        },
        [](const std::string&) {},
    };
    RunHost(*connection, sync, client, terminal_fd, signal_fd, &ui);
    Require(submitted && displayed, "Helper exit stopped the chat session");

    int status;
    Require(waitpid(helper, &status, 0) == helper, "Chat reaped an unrelated process");
    Require(waitpid(client, &status, 0) == client && WIFEXITED(status) && WEXITSTATUS(status) == 0,
            "Chat client did not shut down normally");
    close(terminal_fd);
    close(command_fd);
    close(signal_fd);
}
