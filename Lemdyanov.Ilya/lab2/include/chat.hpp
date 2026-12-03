#pragma once

#include "conn.hpp"
#include "message_sync.hpp"

#include <functional>
#include <sys/types.h>

struct HostUi {
    int command_fd;
    std::function<std::optional<Message>()> take_command;
    std::function<void(const Message&)> display;
    std::function<void(const std::string&)> status;
};

struct HostResult {
    int exit_code;
    bool interrupted;
};

bool RunHost(Conn& connection, MessageSync& sync, pid_t child_pid, int client_terminal,
             int signal_fd, const HostUi* ui = nullptr);
void RunChild(Conn& connection, MessageSync& sync);

bool IsVisibleTo(const Message& message, Role viewer);
void DisplayMessage(const Message& message, Role viewer);
