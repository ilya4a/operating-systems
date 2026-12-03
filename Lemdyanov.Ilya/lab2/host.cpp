#include "chat.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>

#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

class SessionSignals {
public:
    SessionSignals()
    {
        sigset_t signals;
        sigemptyset(&signals);
        sigaddset(&signals, SIGINT);
        sigaddset(&signals, SIGTERM);
        sigaddset(&signals, SIGHUP);
        sigaddset(&signals, SIGCHLD);
        if (sigprocmask(SIG_BLOCK, &signals, &original_mask_) == -1) {
            throw std::system_error(errno, std::generic_category(), "sigprocmask");
        }

        fd_ = signalfd(-1, &signals, SFD_CLOEXEC | SFD_NONBLOCK);
        if (fd_ == -1) {
            throw std::system_error(errno, std::generic_category(), "signalfd");
        }
    }

    ~SessionSignals()
    {
        if (fd_ != -1) {
            close(fd_);
        }
    }

    SessionSignals(const SessionSignals&) = delete;
    SessionSignals& operator=(const SessionSignals&) = delete;

    int Descriptor() const { return fd_; }

    void PrepareClient(pid_t host_pid)
    {
        close(fd_);
        fd_ = -1;
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) == -1) {
            throw std::system_error(errno, std::generic_category(), "prctl PR_SET_PDEATHSIG");
        }
        if (getppid() != host_pid) {
            throw std::runtime_error("Хост завершился при запуске клиента");
        }
        sigaddset(&original_mask_, SIGINT);
        if (sigprocmask(SIG_SETMASK, &original_mask_, nullptr) == -1) {
            throw std::system_error(errno, std::generic_category(), "sigprocmask");
        }
    }

private:
    sigset_t original_mask_{};
    int fd_ = -1;
};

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

void KillChild(pid_t child_pid)
{
    if (kill(child_pid, SIGKILL) == -1 && errno != ESRCH) {
        throw std::system_error(errno, std::generic_category(), "kill SIGKILL");
    }
}

pid_t WaitForChildStatus(pid_t child_pid, int& status, int options)
{
    pid_t result;
    do {
        result = waitpid(child_pid, &status, options);
    } while (result == -1 && errno == EINTR);

    if (result == -1) {
        throw std::system_error(errno, std::generic_category(), "waitpid");
    }
    return result;
}

int WaitForChild(pid_t child_pid)
{
    int status = 0;
    const auto deadline = std::chrono::steady_clock::now() + kOperationTimeout;
    while (WaitForChildStatus(child_pid, status, WNOHANG) == 0) {
        if (std::chrono::steady_clock::now() >= deadline) {
            std::cerr << "[хост] Тайм-аут завершения клиента\n";
            KillChild(child_pid);
            WaitForChildStatus(child_pid, status, 0);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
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
        SessionSignals signals;
        if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
            throw std::system_error(errno, std::generic_category(), "signal SIGPIPE");
        }
        auto connection = MakeConnection();
        connection->PrepareBeforeFork();
        MessageSync sync;

        const pid_t host_pid = getpid();
        const pid_t child_pid = fork();
        if (child_pid == -1) {
            throw std::system_error(errno, std::generic_category(), "fork");
        }

        if (child_pid == 0) {
            role = Role::Client;
            signals.PrepareClient(host_pid);
            terminal.AttachClientOutput();
            connection->OpenAfterFork(role);
            RunChild(*connection, sync);
            return EXIT_SUCCESS;
        }

        std::cout << "[хост] Запущен клиент с PID " << child_pid << std::endl;
        try {
            connection->OpenAfterFork(role);
            RunHost(*connection, sync, child_pid, terminal.Descriptor(), signals.Descriptor());
        } catch (const std::exception& error) {
            std::cerr << "[хост] " << error.what() << '\n';
            KillChild(child_pid);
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
