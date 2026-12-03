#include "chat.hpp"

#include <iostream>
#include <stdexcept>

void RunHost(Conn& connection, MessageSync& sync, pid_t)
{
    sync.Send(connection, {
        Role::Host,
        Recipient::Client,
        std::chrono::system_clock::now(),
        "Привет от хоста",
    });

    const auto reply = sync.Receive(connection, Role::Client);
    if (!reply) {
        throw std::runtime_error("Клиент закрыл связь без ответа");
    }
    std::cout << "[хост] Получено: " << reply->text << std::endl;
}
