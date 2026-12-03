#include "conn.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <ctime>
#include <string>
#include <system_error>
#include <thread>

#include <fcntl.h>
#include <mqueue.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::size_t kChunkSize = 1024;
constexpr mqd_t kInvalidQueue = static_cast<mqd_t>(-1);

mqd_t CreateQueue(const std::string& name, int access)
{
    mq_attr attributes{};
    attributes.mq_maxmsg = 4;
    attributes.mq_msgsize = kChunkSize;
    const mqd_t queue = mq_open(name.c_str(), access | O_CREAT | O_EXCL | O_CLOEXEC,
                                S_IRUSR | S_IWUSR, &attributes);
    if (queue == kInvalidQueue) {
        throw std::system_error(errno, std::generic_category(), "mq_open " + name);
    }
    return queue;
}

mqd_t OpenQueue(const std::string& name, int access, Clock::time_point deadline)
{
    for (;;) {
        const mqd_t queue = mq_open(name.c_str(), access | O_CLOEXEC);
        if (queue != kInvalidQueue) {
            return queue;
        }
        const int error = errno;
        if (error != ENOENT && error != EINTR) {
            throw std::system_error(error, std::generic_category(), "mq_open " + name);
        }
        if (Clock::now() >= deadline) {
            throw std::system_error(ETIMEDOUT, std::generic_category(), "mq_open " + name);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
}

timespec QueueDeadline()
{
    timespec deadline{};
    if (clock_gettime(CLOCK_REALTIME, &deadline) == -1) {
        throw std::system_error(errno, std::generic_category(), "clock_gettime");
    }
    deadline.tv_sec += kOperationTimeout.count();
    return deadline;
}

class QueueConnection final : public Conn {
public:
    const char* Name() const override
    {
        return "mq";
    }

    void PrepareBeforeFork() override
    {
        owner_pid_ = getpid();
        const auto name = "/ipc-chat-mq-" + std::to_string(owner_pid_) + "-" +
                          std::to_string(Clock::now().time_since_epoch().count());
        host_to_client_ = name + "-to-client";
        client_to_host_ = name + "-to-host";
    }

    void OpenAfterFork(Role role) override
    {
        if (role == Role::Host) {
            read_queue_ = CreateQueue(client_to_host_, O_RDONLY);
            write_queue_ = CreateQueue(host_to_client_, O_WRONLY);
        } else {
            const auto deadline = Clock::now() + kOperationTimeout;
            read_queue_ = OpenQueue(host_to_client_, O_RDONLY, deadline);
            write_queue_ = OpenQueue(client_to_host_, O_WRONLY, deadline);
        }
    }

    bool Read(void* buffer, std::size_t count) override
    {
        const auto deadline = QueueDeadline();
        auto* output = static_cast<char*>(buffer);
        while (count != 0) {
            if (read_offset_ == read_size_) {
                ssize_t size;
                do {
                    size = mq_timedreceive(read_queue_, read_buffer_.data(), read_buffer_.size(),
                                           nullptr, &deadline);
                } while (size == -1 && errno == EINTR);
                if (size == -1) {
                    throw std::system_error(errno, std::generic_category(), "mq_timedreceive");
                }
                if (size == 0) {
                    throw std::system_error(EBADMSG, std::generic_category(), "Пустой блок очереди");
                }
                read_size_ = static_cast<std::size_t>(size);
                read_offset_ = 0;
            }

            const auto size = std::min(count, read_size_ - read_offset_);
            std::memcpy(output, read_buffer_.data() + read_offset_, size);
            read_offset_ += size;
            output += size;
            count -= size;
        }
        return true;
    }

    void Write(const void* buffer, std::size_t count) override
    {
        const auto deadline = QueueDeadline();
        const auto* input = static_cast<const char*>(buffer);
        while (count != 0) {
            const auto size = std::min(count, kChunkSize);
            int result;
            do {
                result = mq_timedsend(write_queue_, input, size, 0, &deadline);
            } while (result == -1 && errno == EINTR);
            if (result == -1) {
                throw std::system_error(errno, std::generic_category(), "mq_timedsend");
            }
            input += size;
            count -= size;
        }
    }

    ~QueueConnection() override
    {
        const bool owner = getpid() == owner_pid_;
        if (read_queue_ != kInvalidQueue) {
            if (owner) {
                mq_unlink(client_to_host_.c_str());
            }
            mq_close(read_queue_);
        }
        if (write_queue_ != kInvalidQueue) {
            if (owner) {
                mq_unlink(host_to_client_.c_str());
            }
            mq_close(write_queue_);
        }
    }

private:
    std::string host_to_client_;
    std::string client_to_host_;
    pid_t owner_pid_ = -1;
    mqd_t read_queue_ = kInvalidQueue;
    mqd_t write_queue_ = kInvalidQueue;
    std::array<char, kChunkSize> read_buffer_{};
    std::size_t read_offset_ = 0;
    std::size_t read_size_ = 0;
};

}

std::unique_ptr<Conn> MakeConnection()
{
    return std::make_unique<QueueConnection>();
}
