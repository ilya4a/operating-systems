#include "conn.hpp"
#include "wait_for_io.hpp"

#include <cerrno>
#include <chrono>
#include <system_error>
#include <utility>

#include <sys/socket.h>
#include <unistd.h>

namespace {

using Clock = std::chrono::steady_clock;

class SocketConnection final : public Conn {
public:
    const char* Name() const override
    {
        return "sock";
    }

    void PrepareBeforeFork() override
    {
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, endpoints_) == -1) {
            throw std::system_error(errno, std::generic_category(), "socketpair");
        }
    }

    void OpenAfterFork(Role role) override
    {
        const int local = role == Role::Host ? 0 : 1;
        fd_ = std::exchange(endpoints_[local], -1);
        close(std::exchange(endpoints_[1 - local], -1));
    }

    bool Read(void* buffer, std::size_t count) override
    {
        const auto deadline = Clock::now() + kOperationTimeout;
        auto* bytes = static_cast<char*>(buffer);
        std::size_t received = 0;
        while (received < count) {
            WaitForIo(fd_, POLLIN, deadline, "poll socket");
            const ssize_t result = recv(fd_, bytes + received, count - received, 0);
            if (result > 0) {
                received += static_cast<std::size_t>(result);
            } else if (result == 0) {
                if (received == 0) {
                    return false;
                }
                throw std::system_error(EPIPE, std::generic_category(), "Неполное чтение из сокета");
            } else if (errno != EINTR && errno != EAGAIN) {
                throw std::system_error(errno, std::generic_category(), "recv");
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
            WaitForIo(fd_, POLLOUT, deadline, "poll socket");
            const ssize_t result = send(fd_, bytes + sent, count - sent, MSG_NOSIGNAL);
            if (result > 0) {
                sent += static_cast<std::size_t>(result);
            } else if (result == -1 && errno != EINTR && errno != EAGAIN) {
                throw std::system_error(errno, std::generic_category(), "send");
            }
        }
    }

    ~SocketConnection() override
    {
        for (const int endpoint : endpoints_) {
            if (endpoint != -1) {
                close(endpoint);
            }
        }
        if (fd_ != -1) {
            close(fd_);
        }
    }

private:
    int endpoints_[2] = {-1, -1};
    int fd_ = -1;
};

}

std::unique_ptr<Conn> MakeConnection()
{
    return std::make_unique<SocketConnection>();
}
