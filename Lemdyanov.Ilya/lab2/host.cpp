#include "chat.hpp"
#include "chat_gui.hpp"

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

void ReportStatus(const HostUi* ui, const std::string& message, bool error = false)
{
    auto& output = error ? std::cerr : std::cout;
    output << "[хост] " << message << std::endl;
    if (ui) {
        ui->status(message);
    }
}

int WaitForChild(pid_t child_pid, const HostUi* ui)
{
    int status = 0;
    const auto deadline = std::chrono::steady_clock::now() + kOperationTimeout;
    while (WaitForChildStatus(child_pid, status, WNOHANG) == 0) {
        if (std::chrono::steady_clock::now() >= deadline) {
            ReportStatus(ui, "Тайм-аут завершения клиента", true);
            KillChild(child_pid);
            WaitForChildStatus(child_pid, status, 0);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }

    if (WIFEXITED(status)) {
        const int code = WEXITSTATUS(status);
        ReportStatus(ui, "Клиент завершился, код " + std::to_string(code), code != 0);
        return code;
    }

    if (WIFSIGNALED(status)) {
        ReportStatus(ui, "Клиент завершён сигналом " + std::to_string(WTERMSIG(status)), true);
    }
    return EXIT_FAILURE;
}

HostResult RunSession(Conn& connection, MessageSync& sync, pid_t child_pid, int client_terminal,
                      int signal_fd, const HostUi* ui)
{
    bool interrupted;
    try {
        connection.OpenAfterFork(Role::Host);
        if (ui) {
            ui->status("Клиент подключён, PID " + std::to_string(child_pid));
        }
        interrupted = RunHost(connection, sync, child_pid, client_terminal, signal_fd, ui);
    } catch (const std::exception& error) {
        ReportStatus(ui, error.what(), true);
        KillChild(child_pid);
        WaitForChild(child_pid, ui);
        return {EXIT_FAILURE, false};
    }
    return {WaitForChild(child_pid, ui), interrupted};
}

bool HasEnvironmentValue(const char* name)
{
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0';
}

}

int main(int argc, char* argv[])
{
    Role role = Role::Host;

    try {
        bool console = false;
        const char* client_terminal = nullptr;
        for (int i = 1; i < argc; ++i) {
            const std::string_view argument = argv[i];
            if (argument == "--help") {
                std::cout << "Использование: " << argv[0] << " [--console] [--client-tty /dev/pts/N]\n"
                          << "По умолчанию хост открывает окно Qt, клиент работает в терминале запуска.\n"
                          << "Для отдельного терминала выполните в нём tty и sleep infinity,\n"
                          << "затем передайте путь из tty в --client-tty.\n";
                return EXIT_SUCCESS;
            }
            if (argument == "--console") {
                console = true;
            } else if (argument == "--client-tty" && i + 1 < argc && client_terminal == nullptr) {
                client_terminal = argv[++i];
            } else {
                throw std::invalid_argument("Некорректные параметры, см. --help");
            }
        }
        if (!console && !HasEnvironmentValue("DISPLAY") && !HasEnvironmentValue("WAYLAND_DISPLAY") &&
            !HasEnvironmentValue("QT_QPA_PLATFORM")) {
            throw std::runtime_error("Графическая сессия недоступна, для терминала используйте --console");
        }
        const ClientTerminal terminal(client_terminal);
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
        if (console) {
            return RunSession(*connection, sync, child_pid, terminal.Descriptor(),
                              signals.Descriptor(), nullptr).exit_code;
        }

        try {
            const std::string transport = connection->Name();
            return RunQtHost(argv[0], transport.c_str(), signals.Descriptor(), [&](const HostUi& ui) {
                const auto result = RunSession(*connection, sync, child_pid, terminal.Descriptor(),
                                               signals.Descriptor(), &ui);
                connection.reset();
                return result;
            });
        } catch (...) {
            if (connection) {
                KillChild(child_pid);
                WaitForChild(child_pid, nullptr);
            }
            throw;
        }
    } catch (const std::exception& error) {
        std::cerr << (role == Role::Host ? "[хост] " : "[клиент] ")
                  << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
