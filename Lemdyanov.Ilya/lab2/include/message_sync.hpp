#pragma once

#include "protocol.hpp"

#include <sys/types.h>

class MessageSync {
public:
    MessageSync();
    ~MessageSync();

    MessageSync(const MessageSync&) = delete;
    MessageSync& operator=(const MessageSync&) = delete;

    void Send(Conn& connection, const Message& message);
    std::optional<Message> Receive(Conn& connection, Role sender);
    std::optional<Message> ReceiveWhileWaitingForInput(Conn& connection);

private:
    struct State;
    State* state_;
    pid_t owner_pid_;
};
