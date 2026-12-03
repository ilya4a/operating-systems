#include "chat.hpp"

#include <iostream>
#include <stdexcept>

void RunHost(Conn& connection, pid_t)
{
    WriteMessage(connection, {
        Role::Host,
        Recipient::Client,
        std::chrono::system_clock::now(),
        "Привет от хоста",
    });

    const auto reply = ReadMessage(connection);
    if (!reply) {
        throw std::runtime_error("Клиент закрыл связь без ответа");
    }
    std::cout << "[хост] Получено: " << reply->text << std::endl;
}
