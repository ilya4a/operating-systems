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

    const auto sent_at = std::chrono::system_clock::now();
    window.ShowMessage({Role::Client, Recipient::Host, sent_at, "Поздний ответ"});
    window.ShowStatus(QStringLiteral("Обмен продолжается"));
    window.ShowMessage({Role::Host, Recipient::Everyone, sent_at - std::chrono::seconds{1},
                        "Раннее сообщение"});
    window.ShowMessage({Role::Client, Recipient::Host, sent_at, "Метка совпадает"});
    const auto transcript = history->toPlainText();
    const auto earlier = transcript.indexOf(QStringLiteral("Вы (общее): Раннее сообщение"));
    const auto later = transcript.indexOf(QStringLiteral("Клиент (личное): Поздний ответ"));
    Require(earlier >= 0 && later > earlier &&
                transcript.indexOf(QStringLiteral("Клиент (личное): Метка совпадает")) > later,
            "History must sort by send time and keep equal timestamps in arrival order");
    Require(transcript.contains(QStringLiteral("Обмен продолжается")),
            "Reordering must preserve status messages");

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
