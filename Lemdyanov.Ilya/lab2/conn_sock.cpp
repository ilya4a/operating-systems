#include "conn.hpp"

#include <stdexcept>

namespace {

class SocketConnection final : public Conn {
public:
    const char* Name() const override
    {
        return "sock";
    }

    void PrepareBeforeFork() override
    {
    }

    void OpenAfterFork(Role) override
    {
    }

    bool Read(void*, std::size_t) override
    {
        throw std::logic_error("sock: чтение ещё не реализовано");
    }

    void Write(const void*, std::size_t) override
    {
        throw std::logic_error("sock: запись ещё не реализована");
    }

    ~SocketConnection() override
    {
    }
};

}

std::unique_ptr<Conn> MakeConnection()
{
    return std::make_unique<SocketConnection>();
}
