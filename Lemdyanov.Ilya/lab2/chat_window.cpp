#include "chat_window.hpp"

#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimeZone>
#include <QVBoxLayout>

#include <exception>
#include <utility>

ChatWindow::ChatWindow(const QString& transport, std::function<void(Message)> send,
                       std::function<void()> disconnect)
    : send_(std::move(send)),
      disconnect_(std::move(disconnect)),
      status_(new QLabel(QStringLiteral("Подключение клиента…"), this)),
      history_(new QPlainTextEdit(this)),
      recipient_(new QComboBox(this)),
      text_(new QLineEdit(this)),
      send_button_(new QPushButton(QStringLiteral("Отправить"), this)),
      close_button_(new QPushButton(QStringLiteral("Завершить"), this))
{
    setWindowTitle(QStringLiteral("Локальный чат — %1").arg(transport));
    resize(720, 480);

    status_->setObjectName(QStringLiteral("status"));
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    history_->setObjectName(QStringLiteral("history"));
    history_->setAccessibleName(QStringLiteral("История сообщений"));
    history_->setReadOnly(true);

    recipient_->setObjectName(QStringLiteral("recipient"));
    recipient_->setAccessibleName(QStringLiteral("Адресат"));
    recipient_->addItem(QStringLiteral("Всем"), static_cast<int>(Recipient::Everyone));
    recipient_->addItem(QStringLiteral("Клиенту"), static_cast<int>(Recipient::Client));
    text_->setObjectName(QStringLiteral("message"));
    text_->setAccessibleName(QStringLiteral("Текст сообщения"));
    text_->setPlaceholderText(QStringLiteral("Введите сообщение"));
    text_->setMaxLength(static_cast<int>(kMaxMessageSize));
    send_button_->setObjectName(QStringLiteral("send"));
    send_button_->setEnabled(false);

    auto* heading = new QHBoxLayout;
    heading->addWidget(status_, 1);
    heading->addWidget(close_button_);

    auto* composer = new QHBoxLayout;
    composer->addWidget(recipient_);
    composer->addWidget(text_, 1);
    composer->addWidget(send_button_);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(heading);
    layout->addWidget(history_, 1);
    layout->addLayout(composer);

    connect(text_, &QLineEdit::textChanged, this, [this](const QString& text) {
        send_button_->setEnabled(running_ && !closing_ && !text.trimmed().isEmpty());
    });
    connect(text_, &QLineEdit::returnPressed, this, [this] { Send(); });
    connect(send_button_, &QPushButton::clicked, this, [this] { Send(); });
    connect(close_button_, &QPushButton::clicked, this, &QWidget::close);
    text_->setFocus();
}

void ChatWindow::ShowMessage(const Message& message)
{
    const auto timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
        message.sent_at.time_since_epoch());
    const auto time = QDateTime::fromMSecsSinceEpoch(timestamp.count(), QTimeZone::systemTimeZone())
                          .toString(QStringLiteral("HH:mm:ss.zzz"));
    const auto sender = message.sender == Role::Host ? QStringLiteral("Вы") : QStringLiteral("Клиент");
    const auto visibility = message.recipient == Recipient::Everyone
                                ? QStringLiteral("общее")
                                : QStringLiteral("личное");
    history_->appendPlainText(QStringLiteral("%1  %2 (%3): %4")
                                  .arg(time, sender, visibility, QString::fromStdString(message.text)));
}

void ChatWindow::ShowStatus(const QString& text)
{
    status_->setText(text);
    history_->appendPlainText(QStringLiteral("— %1").arg(text));
}

void ChatWindow::EnableInput(bool enabled)
{
    recipient_->setEnabled(enabled);
    text_->setEnabled(enabled);
    send_button_->setEnabled(enabled && !text_->text().trimmed().isEmpty());
}

void ChatWindow::Finish(bool close_window)
{
    running_ = false;
    EnableInput(false);
    close_button_->setText(QStringLiteral("Закрыть"));
    close_button_->setEnabled(true);
    if (closing_ || close_window) {
        close();
    }
}

void ChatWindow::closeEvent(QCloseEvent* event)
{
    if (!running_) {
        event->accept();
        return;
    }
    event->ignore();
    if (closing_) {
        return;
    }

    closing_ = true;
    EnableInput(false);
    close_button_->setEnabled(false);
    ShowStatus(QStringLiteral("Завершение сеанса…"));
    try {
        disconnect_();
    } catch (const std::exception& error) {
        ShowStatus(QString::fromUtf8(error.what()));
    }
}

void ChatWindow::Send()
{
    if (!send_button_->isEnabled()) {
        return;
    }
    const auto text = text_->text().toUtf8();
    if (static_cast<std::size_t>(text.size()) > kMaxMessageSize) {
        ShowStatus(QStringLiteral("Сообщение превышает 64 КиБ"));
        return;
    }

    try {
        send_({
            Role::Host,
            static_cast<Recipient>(recipient_->currentData().toInt()),
            std::chrono::system_clock::now(),
            text.toStdString(),
        });
        text_->clear();
        text_->setFocus();
    } catch (const std::exception& error) {
        ShowStatus(QString::fromUtf8(error.what()));
    }
}
