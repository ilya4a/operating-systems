#include "chat.hpp"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <system_error>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

class ClientTerminal {
public:
    explicit ClientTerminal(const char* path)
    {
        if (path == nullptr) {
            return;
        }

        const int fd = open(path, O_RDWR | O_NOCTTY | O_CLOEXEC);
        if (fd == -1) {
            throw std::system_error(errno, std::generic_category(), path);
        }

        struct stat terminal{};
        struct stat host_input{};
        struct stat host_output{};
        if (!isatty(fd) || fstat(fd, &terminal) == -1 ||
            (fstat(STDIN_FILENO, &host_input) == 0 && S_ISCHR(host_input.st_mode) &&
             terminal.st_rdev == host_input.st_rdev) ||
            (fstat(STDOUT_FILENO, &host_output) == 0 && S_ISCHR(host_output.st_mode) &&
             terminal.st_rdev == host_output.st_rdev)) {
            close(fd);
            throw std::invalid_argument("Укажите отдельный терминал клиента");
        }
        fd_ = fd;
    }

    ~ClientTerminal()
    {
        if (fd_ != -1) {
            close(fd_);
        }
    }

    ClientTerminal(const ClientTerminal&) = delete;
    ClientTerminal& operator=(const ClientTerminal&) = delete;

    int Descriptor() const { return fd_; }

    void AttachClientOutput() const
    {
        if (fd_ == -1) {
            return;
        }
        if (dup2(fd_, STDOUT_FILENO) == -1 || dup2(fd_, STDERR_FILENO) == -1) {
            throw std::system_error(errno, std::generic_category(), "dup2");
        }
        std::cout << "Ввод клиента: <all|host|client> <текст>. Выход: /quit" << std::endl;
    }

private:
    int fd_ = -1;
};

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

int main(int argc, char* argv[])
{
    Role role = Role::Host;

    try {
        if (argc == 2 && std::string_view(argv[1]) == "--help") {
            std::cout << "Использование: " << argv[0] << " [--client-tty /dev/pts/N]\n"
                      << "Для отдельной консоли клиента выполните в ней tty и затем sleep infinity.\n"
                      << "Передайте путь из tty в --client-tty при запуске хоста.\n";
            return EXIT_SUCCESS;
        }
        if (argc != 1 && (argc != 3 || std::string_view(argv[1]) != "--client-tty")) {
            std::cerr << "Использование: " << argv[0] << " [--client-tty /dev/pts/N]\n";
            return EXIT_FAILURE;
        }
        const ClientTerminal terminal(argc == 3 ? argv[2] : nullptr);
        auto connection = MakeConnection();
        connection->PrepareBeforeFork();
        MessageSync sync;

        const pid_t child_pid = fork();
        if (child_pid == -1) {
            throw std::system_error(errno, std::generic_category(), "fork");
        }

        if (child_pid == 0) {
            role = Role::Client;
            terminal.AttachClientOutput();
            connection->OpenAfterFork(role);
            RunChild(*connection, sync);
            return EXIT_SUCCESS;
        }

        std::cout << "[хост] Запущен клиент с PID " << child_pid << std::endl;
        try {
            connection->OpenAfterFork(role);
            RunHost(*connection, sync, child_pid, terminal.Descriptor());
        } catch (const std::exception& error) {
            std::cerr << "[хост] " << error.what() << '\n';
            if (kill(child_pid, SIGKILL) == -1 && errno != ESRCH) {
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
