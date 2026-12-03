#include "message_sync.hpp"

#include <cerrno>
#include <ctime>
#include <new>
#include <system_error>

#include <semaphore.h>
#include <sys/mman.h>
#include <unistd.h>

struct MessageSync::State {
    sem_t from_host;
    sem_t from_client;
};

MessageSync::MessageSync() : owner_pid_(getpid())
{
    void* memory = mmap(nullptr, sizeof(State), PROT_READ | PROT_WRITE,
                        MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) {
        throw std::system_error(errno, std::generic_category(), "mmap");
    }

    state_ = new (memory) State{};
    if (sem_init(&state_->from_host, 1, 0) == -1) {
        const int error = errno;
        munmap(state_, sizeof(State));
        throw std::system_error(error, std::generic_category(), "sem_init");
    }
    if (sem_init(&state_->from_client, 1, 0) == -1) {
        const int error = errno;
        sem_destroy(&state_->from_host);
        munmap(state_, sizeof(State));
        throw std::system_error(error, std::generic_category(), "sem_init");
    }
}

MessageSync::~MessageSync()
{
    if (getpid() == owner_pid_) {
        sem_destroy(&state_->from_client);
        sem_destroy(&state_->from_host);
    }
    munmap(state_, sizeof(State));
}

void MessageSync::Send(Conn& connection, const Message& message)
{
    auto& ready = message.sender == Role::Host ? state_->from_host : state_->from_client;
    if (sem_post(&ready) == -1) {
        throw std::system_error(errno, std::generic_category(), "sem_post");
    }
    WriteMessage(connection, message);
}

std::optional<Message> MessageSync::Receive(Conn& connection, Role sender)
{
    auto& ready = sender == Role::Host ? state_->from_host : state_->from_client;
    timespec deadline{};
    if (clock_gettime(CLOCK_REALTIME, &deadline) == -1) {
        throw std::system_error(errno, std::generic_category(), "clock_gettime");
    }
    deadline.tv_sec += kOperationTimeout.count();

    while (sem_timedwait(&ready, &deadline) == -1) {
        if (errno != EINTR) {
            throw std::system_error(errno, std::generic_category(), "sem_timedwait");
        }
    }
    return ReadMessage(connection);
}

std::optional<Message> MessageSync::ReceiveWhileWaitingForInput(Conn& connection)
{
    while (sem_wait(&state_->from_host) == -1) {
        if (errno != EINTR) {
            throw std::system_error(errno, std::generic_category(), "sem_wait");
        }
    }
    return ReadMessage(connection);
}
