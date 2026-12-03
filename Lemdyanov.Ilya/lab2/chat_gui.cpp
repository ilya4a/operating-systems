#include "chat_gui.hpp"
#include "chat_window.hpp"

#include <QApplication>
#include <QMetaObject>
#include <QSocketNotifier>

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <exception>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

#include <sys/eventfd.h>
#include <sys/signalfd.h>
#include <unistd.h>

namespace {

class GuiCommands {
public:
    GuiCommands() : fd_(eventfd(0, EFD_CLOEXEC | EFD_SEMAPHORE | EFD_NONBLOCK))
    {
        if (fd_ == -1) {
            throw std::system_error(errno, std::generic_category(), "eventfd");
        }
    }

    ~GuiCommands()
    {
        close(fd_);
    }

    GuiCommands(const GuiCommands&) = delete;
    GuiCommands& operator=(const GuiCommands&) = delete;

    int Descriptor() const { return fd_; }

    void Push(std::optional<Message> message)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (closing_) {
            return;
        }
        const bool stop = !message;
        pending_.push_back(std::move(message));
        int result;
        do {
            result = eventfd_write(fd_, 1);
        } while (result == -1 && errno == EINTR);
        if (result == -1) {
            const int error = errno;
            pending_.pop_back();
            throw std::system_error(error, std::generic_category(), "eventfd_write");
        }
        closing_ = stop;
    }

    std::optional<Message> Take()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        eventfd_t count;
        int result;
        do {
            result = eventfd_read(fd_, &count);
        } while (result == -1 && errno == EINTR);
        if (result == -1) {
            throw std::system_error(errno, std::generic_category(), "eventfd_read");
        }

        auto message = std::move(pending_.front());
        pending_.pop_front();
        return message;
    }

private:
    int fd_;
    std::mutex mutex_;
    std::deque<std::optional<Message>> pending_;
    bool closing_ = false;
};

}

int RunQtHost(char* program_name, const char* transport, int signal_fd,
              const std::function<HostResult(const HostUi&)>& run_session)
{
    int qt_argc = 1;
    char* qt_argv[] = {program_name, nullptr};
    QApplication application(qt_argc, qt_argv);
    QApplication::setApplicationName(QStringLiteral("Локальный чат"));

    GuiCommands commands;
    ChatWindow window(QString::fromUtf8(transport),
                      [&](Message message) { commands.Push(std::move(message)); },
                      [&] { commands.Push(std::nullopt); });

    QSocketNotifier signal_notifier(signal_fd, QSocketNotifier::Read);
    signal_notifier.setEnabled(false);
    QObject::connect(&signal_notifier, &QSocketNotifier::activated, &window, [&] {
        signalfd_siginfo event{};
        while (read(signal_fd, &event, sizeof(event)) == static_cast<ssize_t>(sizeof(event))) {
            if (event.ssi_signo != SIGCHLD) {
                window.close();
                return;
            }
        }
    });

    const HostUi ui{
        commands.Descriptor(),
        [&] { return commands.Take(); },
        [&](const Message& message) {
            QMetaObject::invokeMethod(&window, [&window, message] { window.ShowMessage(message); },
                                      Qt::QueuedConnection);
        },
        [&](const std::string& message) {
            const auto text = QString::fromStdString(message);
            QMetaObject::invokeMethod(&window, [&window, text] { window.ShowStatus(text); },
                                      Qt::QueuedConnection);
        },
    };

    HostResult result{EXIT_FAILURE, false};
    std::exception_ptr failure;
    window.show();
    std::thread worker([&] {
        try {
            result = run_session(ui);
        } catch (const std::exception& error) {
            failure = std::current_exception();
            ui.status(error.what());
        } catch (...) {
            failure = std::current_exception();
        }
        QMetaObject::invokeMethod(&window, [&] {
            signal_notifier.setEnabled(true);
            window.Finish(result.interrupted);
        }, Qt::QueuedConnection);
    });

    application.exec();
    try {
        commands.Push(std::nullopt);
    } catch (...) {
        worker.join();
        throw;
    }
    worker.join();
    if (failure) {
        std::rethrow_exception(failure);
    }
    return result.exit_code;
}
