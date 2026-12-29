#include "receive_pipe.h"
#include "diagnostic_log.h"
#include "packet_chat.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtLogging>

#include <array>
#include <cerrno>
#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <type_traits>
#include <utility>

namespace cact {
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
#ifdef Q_OS_UNIX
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
#else
    Q_UNUSED(readFd);
    return false;
#endif
}

void ReceivePipe::readReady()
{
#ifdef Q_OS_UNIX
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
#endif
}

void ReceivePipe::stop()
{
#ifdef Q_OS_UNIX
    if (fd_ >= 0) {
        notifier_.setEnabled(false);
        expiryTimer_.stop();
        ::close(std::exchange(fd_, -1));
        if (adapter_) {
            adapter_->close();
        }
        publicChatLine_.clear();
    }
#endif
}

bool ReceivePipe::feedPublicChatLines(QByteArrayView bytes)
{
    if (!publicChatEvents_) {
        return false;
    }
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
    const auto channel = packetChatChannel(record.value(QStringLiteral("channel")).toString());
    const bool general = channel == ChatChannel::Normal;
    const bool personal = channel == ChatChannel::Private;
    const bool fromPacket = record.size() == (general || personal ? 5 : 4) &&
        (!general || record.value(QStringLiteral("speaker")).toString() == QLatin1StringView("player")) &&
        (!personal || record.value(QStringLiteral("subtype")).toString() == QLatin1StringView("mini")) &&
        record.value(QStringLiteral("source")).toString() == QLatin1StringView("packet");
    if (channel == ChatChannel::Unknown || (!fromPacket && (record.size() != 3 || !isPublicChatChannel(channel)))) {
        return;
    }
    const auto messageValue = record.value(QStringLiteral("message"));
    const auto senderValue = record.value(QStringLiteral("sender"));
    if (!messageValue.isString() || !senderValue.isString()) {
        return;
    }
    auto message = messageValue.toString();
    auto sender = senderValue.toString();
    if ((fromPacket && channel == ChatChannel::World && sender.trimmed().isEmpty()) ||
        !isValidPublicChatText(sender, message)) {
        return;
    }
    ChatEvent event{fromPacket ? std::move(sender) : sender.trimmed(), message.trimmed(), channel, MessageKind::Chat,
                    fromPacket ? MessageOrigin::Server : MessageOrigin::Unverified};
    if (fromPacket && general) {
        event.speaker = SpeakerKind::Player;
    }
    event.miniChat = fromPacket && personal;
    if (isPartyControlMessage(event)) {
        return;
    }
    if (fromPacket) {
        const auto name = packetChatChannelName(channel).toLatin1();
        qCInfo(activityLog, "Verified packet chat received (%s) sender_present=%d", name.constData(), !event.sender.isEmpty());
    }
    publicChatEvents_(std::move(event));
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
