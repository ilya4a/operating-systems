#include "chat.hpp"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <system_error>

#include <sys/wait.h>
#include <unistd.h>

namespace {

int WaitForChild(pid_t child_pid)
{
    int status = 0;
    pid_t result;
    do {
        result = waitpid(child_pid, &status, 0);
    } while (result == -1 && errno == EINTR);

    if (result == -1) {
        throw std::system_error(errno, std::generic_category(), "waitpid");
    }

    if (WIFEXITED(status)) {
        const int code = WEXITSTATUS(status);
        std::cout << "[хост] Клиент завершился, код " << code << '\n';
        return code;
    }

    if (WIFSIGNALED(status)) {
        std::cerr << "[хост] Клиент завершён сигналом " << WTERMSIG(status) << '\n';
    }
    return EXIT_FAILURE;
}

}

int main()
{
    Role role = Role::Host;

    try {
        auto connection = MakeConnection();
        connection->PrepareBeforeFork();
        MessageSync sync;

        const pid_t child_pid = fork();
        if (child_pid == -1) {
            throw std::system_error(errno, std::generic_category(), "fork");
        }

        if (child_pid == 0) {
            role = Role::Client;
            connection->OpenAfterFork(role);
            RunChild(*connection, sync);
            return EXIT_SUCCESS;
        }

        std::cout << "[хост] Запущен клиент с PID " << child_pid << std::endl;
        try {
            connection->OpenAfterFork(role);
            RunHost(*connection, sync, child_pid);
        } catch (const std::exception& error) {
            std::cerr << "[хост] " << error.what() << '\n';
            if (kill(child_pid, SIGTERM) == -1 && errno != ESRCH) {
                std::cerr << "[хост] " << std::system_error(
                    errno, std::generic_category(), "kill").what() << '\n';
            }
            WaitForChild(child_pid);
            return EXIT_FAILURE;
        }

        return WaitForChild(child_pid);
    } catch (const std::exception& error) {
        std::cerr << (role == Role::Host ? "[хост] " : "[клиент] ")
                  << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
