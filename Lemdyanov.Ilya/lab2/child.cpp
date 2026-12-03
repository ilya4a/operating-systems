#include "chat.hpp"

#include <iostream>
#include <stdexcept>

void RunChild(Conn& connection)
{
    const auto message = ReadMessage(connection);
    if (!message) {
        throw std::runtime_error("Хост закрыл связь без сообщения");
    }
    std::cout << "[клиент] Получено: " << message->text << std::endl;

    WriteMessage(connection, {
        Role::Client,
        Recipient::Host,
        std::chrono::system_clock::now(),
        "Привет от клиента",
    });
}
