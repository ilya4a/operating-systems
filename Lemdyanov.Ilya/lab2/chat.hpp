#pragma once

#include "conn.hpp"
#include "message_sync.hpp"

#include <sys/types.h>

void RunHost(Conn& connection, MessageSync& sync, pid_t child_pid);
void RunChild(Conn& connection, MessageSync& sync);
