#include "chat_window.hpp"

#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>

#include <cstdlib>
#include <iostream>
#include <utility>
#include <vector>

namespace {

void Require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

}

int main(int argc, char* argv[])
{
    const QApplication application(argc, argv);
    std::vector<Message> sent;
    int disconnects = 0;
    ChatWindow window(QStringLiteral("fifo"),
                      [&](Message message) { sent.push_back(std::move(message)); },
                      [&] { ++disconnects; });
    window.show();

    auto* text = window.findChild<QLineEdit*>(QStringLiteral("message"));
    auto* recipient = window.findChild<QComboBox*>(QStringLiteral("recipient"));
    auto* send = window.findChild<QPushButton*>(QStringLiteral("send"));
    auto* status = window.findChild<QLabel*>(QStringLiteral("status"));
    auto* history = window.findChild<QPlainTextEdit*>(QStringLiteral("history"));
    Require(text && recipient && send && status && history, "Missing chat controls");
    Require(!send->isEnabled(), "Empty messages must not be sent");

    window.ShowStatus(QStringLiteral("Клиент подключён"));
    Require(status->text() == QStringLiteral("Клиент подключён"), "Connection status is missing");
    text->setText(QStringLiteral("Всем привет"));
    send->click();
    recipient->setCurrentIndex(1);
    text->setText(QStringLiteral("Личное сообщение"));
    send->click();
    Require(sent.size() == 2, "Both messages must be submitted");
    Require(sent[0].sender == Role::Host && sent[0].recipient == Recipient::Everyone &&
                sent[0].text == "Всем привет", "Wrong public message");
    Require(sent[1].recipient == Recipient::Client && sent[1].text == "Личное сообщение",
            "Wrong private message");
    Require(text->text().isEmpty(), "Sending must clear the input");

    window.ShowMessage(sent[0]);
    window.ShowMessage({Role::Client, Recipient::Host, std::chrono::system_clock::now(), "Ответ"});
    const auto transcript = history->toPlainText();
    const auto own = transcript.indexOf(QStringLiteral("Вы (общее): Всем привет"));
    Require(own >= 0 && transcript.indexOf(QStringLiteral("Клиент (личное): Ответ")) > own,
            "History must preserve the order of the messages");

    text->setText(QString(40000, QChar(0x044F)));
    send->click();
    Require(sent.size() == 2 && status->text() == QStringLiteral("Сообщение превышает 64 КиБ"),
            "The UTF-8 byte limit must be enforced");

    window.close();
    Require(disconnects == 1 && window.isVisible(), "Closing must wait for session cleanup");
    window.Finish(false);
    Require(!window.isVisible() && !send->isEnabled(), "Window must close after cleanup");
    return EXIT_SUCCESS;
}
