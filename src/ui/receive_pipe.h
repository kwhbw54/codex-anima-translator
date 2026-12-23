#pragma once

#include "receive_adapter.h"

#include <QSocketNotifier>
#include <QTimer>

namespace cact {

class ReceivePipe final : public QObject {
public:
    enum class Mode { TcpRecords, PublicChatLines };

    explicit ReceivePipe(StreamDecoder::EventSink events, Mode mode = Mode::TcpRecords);
    ~ReceivePipe() override;

    // Takes ownership of the exclusive read end of the pipe on success.
    [[nodiscard]] bool start(int readFd);
    // A dedicated capture process can provide the same framed chat lines via QProcess.
    [[nodiscard]] bool feedPublicChatLines(QByteArrayView bytes);

private:
    void readReady();
    void stop();
    void report(ReceiveDiagnostic issue);
    void deliverPublicChatLine();

    std::optional<ReceiveAdapter> adapter_ = std::nullopt;
    StreamDecoder::EventSink publicChatEvents_;
    QByteArray publicChatLine_;
    QSocketNotifier notifier_;
    QTimer expiryTimer_;
    TcpReassembler::TimePoint nextDiagnostic_ = {};
    int fd_ = -1;
};

} // namespace cact
