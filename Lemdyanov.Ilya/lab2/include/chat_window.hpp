#pragma once

#include "protocol.hpp"

#include <QWidget>

#include <functional>
#include <vector>

class QCloseEvent;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

class ChatWindow final : public QWidget {
public:
    ChatWindow(const QString& transport, std::function<void(Message)> send,
               std::function<void()> disconnect);

    void ShowMessage(const Message& message);
    void ShowStatus(const QString& text);
    void Finish(bool close_window);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    struct HistoryEntry {
        std::chrono::system_clock::time_point sent_at;
        QString text;
    };

    void Send();
    void EnableInput(bool enabled);

    std::function<void(Message)> send_;
    std::function<void()> disconnect_;
    QLabel* status_;
    QPlainTextEdit* history_;
    QComboBox* recipient_;
    QLineEdit* text_;
    QPushButton* send_button_;
    QPushButton* close_button_;
    std::vector<HistoryEntry> history_entries_;
    bool running_ = true;
    bool closing_ = false;
};
