#pragma once

#include "protocol.hpp"

#include <cstddef>
#include <memory>

class Conn {
public:
    virtual ~Conn() = default;

    virtual const char* Name() const = 0;
    virtual void PrepareBeforeFork() = 0;
    virtual void OpenAfterFork(Role role) = 0;

    virtual bool Read(void* buffer, std::size_t count) = 0;
    virtual void Write(const void* buffer, std::size_t count) = 0;
};

std::unique_ptr<Conn> MakeConnection();
