#include "chat.hpp"

#include <iostream>
#include <stdexcept>

void RunChild(Conn& connection, MessageSync& sync)
{
    const auto message = sync.Receive(connection, Role::Host);
    if (!message) {
        throw std::runtime_error("Хост закрыл связь без сообщения");
    }
    std::cout << "[клиент] Получено: " << message->text << std::endl;

    sync.Send(connection, {
        Role::Client,
        Recipient::Host,
        std::chrono::system_clock::now(),
        "Привет от клиента",
    });
}
