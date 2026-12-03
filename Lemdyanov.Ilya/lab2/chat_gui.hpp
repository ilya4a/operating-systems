#pragma once

#include "chat.hpp"

int RunQtHost(char* program_name, const char* transport, int signal_fd,
              const std::function<HostResult(const HostUi&)>& run_session);
