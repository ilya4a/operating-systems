#pragma once

#include "conn.hpp"

#include <sys/types.h>

void RunHost(Conn& connection, pid_t child_pid);
void RunChild(Conn& connection);
