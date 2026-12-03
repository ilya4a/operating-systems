#pragma once

#include <cerrno>
#include <chrono>
#include <system_error>

#include <poll.h>

inline void WaitForIo(int fd, short events, std::chrono::steady_clock::time_point deadline,
                      const char* operation)
{
    pollfd descriptor{fd, events, 0};
    for (;;) {
        const auto remaining =
            std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (remaining.count() <= 0) {
            break;
        }

        const int result = poll(&descriptor, 1, static_cast<int>(remaining.count()));
        if (result > 0) {
            return;
        }
        if (result == 0) {
            break;
        }
        if (errno != EINTR) {
            throw std::system_error(errno, std::generic_category(), operation);
        }
    }
    throw std::system_error(ETIMEDOUT, std::generic_category(), operation);
}
