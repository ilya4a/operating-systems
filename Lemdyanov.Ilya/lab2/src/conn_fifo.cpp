#include "conn.hpp"
#include "wait_for_io.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <string>
#include <system_error>
#include <thread>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

using Clock = std::chrono::steady_clock;

int OpenFifo(const std::string& path, int mode, Clock::time_point deadline)
{
    for (;;) {
        const int fd = open(path.c_str(), mode | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0) {
            return fd;
        }

        const int error = errno;
        if (error != EINTR && error != ENOENT && error != ENXIO) {
            throw std::system_error(error, std::generic_category(), "open " + path);
        }
        if (Clock::now() >= deadline) {
            throw std::system_error(ETIMEDOUT, std::generic_category(), "open " + path);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
}

class FifoConnection final : public Conn {
public:
    const char* Name() const override
    {
        return "fifo";
    }

    void PrepareBeforeFork() override
    {
        if (mkdtemp(directory_.data()) == nullptr) {
            throw std::system_error(errno, std::generic_category(), "mkdtemp");
        }
        owner_pid_ = getpid();
        host_to_client_ = directory_ + "/host_to_client";
        client_to_host_ = directory_ + "/client_to_host";
    }

    void OpenAfterFork(Role role) override
    {
        if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
            throw std::system_error(errno, std::generic_category(), "signal SIGPIPE");
        }

        const bool is_host = role == Role::Host;
        if (is_host) {
            if (mkfifo(host_to_client_.c_str(), S_IRUSR | S_IWUSR) == -1) {
                throw std::system_error(errno, std::generic_category(), "mkfifo " + host_to_client_);
            }
            if (mkfifo(client_to_host_.c_str(), S_IRUSR | S_IWUSR) == -1) {
                throw std::system_error(errno, std::generic_category(), "mkfifo " + client_to_host_);
            }
        }

        const auto deadline = Clock::now() + kOperationTimeout;
        read_fd_ = OpenFifo(is_host ? client_to_host_ : host_to_client_, O_RDONLY, deadline);
        write_fd_ = OpenFifo(is_host ? host_to_client_ : client_to_host_, O_WRONLY, deadline);
    }

    bool Read(void* buffer, std::size_t count) override
    {
        const auto deadline = Clock::now() + kOperationTimeout;
        auto* bytes = static_cast<char*>(buffer);
        std::size_t received = 0;
        while (received < count) {
            WaitForIo(read_fd_, POLLIN, deadline, "poll FIFO");
            const ssize_t result = read(read_fd_, bytes + received, count - received);
            if (result > 0) {
                received += static_cast<std::size_t>(result);
            } else if (result == 0) {
                if (received == 0) {
                    return false;
                }
                throw std::system_error(EPIPE, std::generic_category(), "Неполное чтение из FIFO");
            } else if (errno != EINTR && errno != EAGAIN) {
                throw std::system_error(errno, std::generic_category(), "read FIFO");
            }
        }
        return true;
    }

    void Write(const void* buffer, std::size_t count) override
    {
        const auto deadline = Clock::now() + kOperationTimeout;
        const auto* bytes = static_cast<const char*>(buffer);
        std::size_t sent = 0;
        while (sent < count) {
            WaitForIo(write_fd_, POLLOUT, deadline, "poll FIFO");
            const ssize_t result = write(write_fd_, bytes + sent, count - sent);
            if (result > 0) {
                sent += static_cast<std::size_t>(result);
            } else if (result == -1 && errno != EINTR && errno != EAGAIN) {
                throw std::system_error(errno, std::generic_category(), "write FIFO");
            }
        }
    }

    ~FifoConnection() override
    {
        if (read_fd_ != -1) {
            close(read_fd_);
        }
        if (write_fd_ != -1) {
            close(write_fd_);
        }
        if (getpid() == owner_pid_) {
            unlink(host_to_client_.c_str());
            unlink(client_to_host_.c_str());
            rmdir(directory_.c_str());
        }
    }

private:
    std::string directory_ = "/tmp/ipc-chat-XXXXXX";
    std::string host_to_client_;
    std::string client_to_host_;
    pid_t owner_pid_ = -1;
    int read_fd_ = -1;
    int write_fd_ = -1;
};

}

std::unique_ptr<Conn> MakeConnection()
{
    return std::make_unique<FifoConnection>();
}
