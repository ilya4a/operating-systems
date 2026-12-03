#pragma once

#include "conn.hpp"
#include "message_sync.hpp"

#include <sys/types.h>

void RunHost(Conn& connection, MessageSync& sync, pid_t child_pid, int client_terminal,
             int signal_fd);
void RunChild(Conn& connection, MessageSync& sync);

bool IsVisibleTo(const Message& message, Role viewer);
void DisplayMessage(const Message& message, Role viewer);
