#include "receive_pipe.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtLogging>

#include <algorithm>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <type_traits>
#include <unistd.h>
#include <utility>

namespace cact {
namespace {

constexpr qsizetype MaxPublicChatLineBytes = 4096;
constexpr qsizetype MaxPublicChatMessageBytes = 2048;
constexpr qsizetype MaxPublicChatSenderBytes = 256;

bool hasControlCharacters(const QString &text)
{
    return std::any_of(text.cbegin(), text.cend(), [](auto character) {
        const auto value = character.unicode();
        return QChar::category(value) == QChar::Other_Control || value == QChar::LineSeparator ||
               value == QChar::ParagraphSeparator;
    });
}

} // namespace

ReceivePipe::ReceivePipe(StreamDecoder::EventSink events, Mode mode)
    : notifier_(QSocketNotifier::Read)
{
    connect(&notifier_, &QSocketNotifier::activated, this, [this] { readReady(); });
    if (mode == Mode::TcpRecords) {
        adapter_.emplace(std::move(events), [this](ReceiveDiagnostic issue) { report(issue); });
        expiryTimer_.setInterval(100);
        connect(&expiryTimer_, &QTimer::timeout, this,
                [this] { adapter_->expire(TcpReassembler::Clock::now()); });
    } else {
        publicChatEvents_ = std::move(events);
    }
}

ReceivePipe::~ReceivePipe()
{
    stop();
}

bool ReceivePipe::start(int readFd)
{
    if (fd_ >= 0 || (adapter_ && !adapter_->isOpen())) {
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
    if (adapter_) {
        expiryTimer_.start();
    }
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
        const QByteArrayView bytes(buffer.data(), size);
        const bool accepted = adapter_ ? adapter_->feed(bytes, TcpReassembler::Clock::now()) : feedPublicChatLines(bytes);
        if (!accepted) {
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
        if (adapter_) {
            adapter_->close();
        }
        publicChatLine_.clear();
    }
}

bool ReceivePipe::feedPublicChatLines(QByteArrayView bytes)
{
    for (const char byte : bytes) {
        if (byte == '\n') {
            deliverPublicChatLine();
            publicChatLine_.clear();
        } else if (publicChatLine_.size() == MaxPublicChatLineBytes) {
            return false;
        } else {
            publicChatLine_.append(byte);
        }
    }
    return true;
}

void ReceivePipe::deliverPublicChatLine()
{
    const auto document = QJsonDocument::fromJson(publicChatLine_);
    if (!document.isObject()) {
        return;
    }
    const auto record = document.object();
    if (record.size() != 3 || record.value(QStringLiteral("channel")).toString() != QLatin1StringView("normal")) {
        return;
    }
    const auto messageValue = record.value(QStringLiteral("message"));
    const auto senderValue = record.value(QStringLiteral("sender"));
    if (!messageValue.isString() || !senderValue.isString()) {
        return;
    }
    auto message = messageValue.toString();
    auto sender = senderValue.toString();
    if (message.trimmed().isEmpty() || message.toUtf8().size() > MaxPublicChatMessageBytes ||
        sender.toUtf8().size() > MaxPublicChatSenderBytes || hasControlCharacters(message) || hasControlCharacters(sender)) {
        return;
    }
    publicChatEvents_({sender.trimmed(), message.trimmed(), ChatChannel::Normal, MessageKind::Chat});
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
