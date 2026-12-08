#include "receive_pipe.h"

#include <QtLogging>

#include <array>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <type_traits>
#include <unistd.h>
#include <utility>

namespace cact {

ReceivePipe::ReceivePipe(StreamDecoder::EventSink events)
    : adapter_(std::move(events), [this](ReceiveDiagnostic issue) { report(issue); })
    , notifier_(QSocketNotifier::Read)
{
    connect(&notifier_, &QSocketNotifier::activated, this, [this] { readReady(); });
    expiryTimer_.setInterval(100);
    connect(&expiryTimer_, &QTimer::timeout, this,
            [this] { adapter_.expire(TcpReassembler::Clock::now()); });
}

ReceivePipe::~ReceivePipe()
{
    stop();
}

bool ReceivePipe::start(int readFd)
{
    if (fd_ >= 0 || !adapter_.isOpen()) {
        return false;
    }
    struct stat info {};
    if (::fstat(readFd, &info) == -1 || !S_ISFIFO(info.st_mode)) {
        return false;
    }
    const int access = ::fcntl(readFd, F_GETFL);
    const int descriptor = ::fcntl(readFd, F_GETFD);
    if (access == -1 || descriptor == -1 || (access & O_ACCMODE) != O_RDONLY ||
        ::fcntl(readFd, F_SETFD, descriptor | FD_CLOEXEC) == -1 ||
        ::fcntl(readFd, F_SETFL, access | O_NONBLOCK) == -1) {
        return false;
    }
    fd_ = readFd;
    notifier_.setSocket(fd_);
    notifier_.setEnabled(true);
    expiryTimer_.start();
    return true;
}

void ReceivePipe::readReady()
{
    if (fd_ < 0) {
        return;
    }
    std::array<char, 16 * 1024> buffer;
    const auto size = ::read(fd_, buffer.data(), buffer.size());
    if (size > 0) {
        if (!adapter_.feed(QByteArrayView(buffer.data(), size), TcpReassembler::Clock::now())) {
            qWarning("Receive pipe stopped after an invalid IPC record.");
            stop();
        }
        return;
    }
    if (size < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
        return;
    }
    if (size < 0) {
        qWarning("Receive pipe read failed.");
    } else {
        qInfo("Receive pipe reached end of input.");
    }
    stop();
}

void ReceivePipe::stop()
{
    if (fd_ >= 0) {
        notifier_.setEnabled(false);
        expiryTimer_.stop();
        ::close(std::exchange(fd_, -1));
        adapter_.close();
    }
}

void ReceivePipe::report(ReceiveDiagnostic issue)
{
    const auto now = TcpReassembler::Clock::now();
    if (now < nextDiagnostic_) {
        return;
    }
    nextDiagnostic_ = now + std::chrono::seconds(1);
    std::visit([](auto code) {
        const char *category = "IPC";
        if constexpr (std::is_same_v<decltype(code), TcpIssue>) {
            category = "TCP";
        } else if constexpr (std::is_same_v<decltype(code), DecodeIssue>) {
            category = "decode";
        }
        qWarning("Receive diagnostic (%s %d).", category, static_cast<int>(code));
    }, issue);
}

} // namespace cact
