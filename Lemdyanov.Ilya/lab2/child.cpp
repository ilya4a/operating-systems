#include "chat.hpp"

#include <iostream>

void RunChild(Conn& connection)
{
    std::cout << "[клиент] Консольный каркас, транспорт "
              << connection.Name() << std::endl;
}
