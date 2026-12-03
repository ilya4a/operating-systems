#include "conn.hpp"

#include <stdexcept>

namespace {

class FifoConnection final : public Conn {
public:
    const char* Name() const override
    {
        return "fifo";
    }

    void PrepareBeforeFork() override
    {
    }

    void OpenAfterFork(Role) override
    {
    }

    bool Read(void*, std::size_t) override
    {
        throw std::logic_error("fifo: чтение ещё не реализовано");
    }

    void Write(const void*, std::size_t) override
    {
        throw std::logic_error("fifo: запись ещё не реализована");
    }

    ~FifoConnection() override
    {
    }
};

}

std::unique_ptr<Conn> MakeConnection()
{
    return std::make_unique<FifoConnection>();
}
