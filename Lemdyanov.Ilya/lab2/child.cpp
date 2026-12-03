#include "chat.hpp"

#include <stdexcept>

void RunChild(Conn& connection, MessageSync& sync)
{
    for (;;) {
        auto message = sync.ReceiveWhileWaitingForInput(connection);
        if (!message || message->sender != Role::Host) {
            throw std::runtime_error("Неожиданное сообщение хоста");
        }

        switch (message->kind) {
        case MessageKind::Stop:
            return;
        case MessageKind::ClientInput:
            message->sender = Role::Client;
            message->sent_at = std::chrono::system_clock::now();
            message->kind = MessageKind::Chat;
            DisplayMessage(*message, Role::Client);
            sync.Send(connection, *message);
            break;
        case MessageKind::Chat:
            DisplayMessage(*message, Role::Client);
            sync.Send(connection, {
                Role::Client, Recipient::Host, std::chrono::system_clock::now(), {},
                MessageKind::Acknowledgment,
            });
            break;
        case MessageKind::Acknowledgment:
            throw std::runtime_error("Неожиданное подтверждение от хоста");
        }
    }
}
