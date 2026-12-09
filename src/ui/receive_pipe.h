#pragma once

#include "receive_adapter.h"

#include <QSocketNotifier>
#include <QTimer>

namespace cact {

class ReceivePipe final : public QObject {
public:
    enum class Mode { TcpRecords, PublicScreenChat };

    explicit ReceivePipe(StreamDecoder::EventSink events, Mode mode = Mode::TcpRecords);
    ~ReceivePipe() override;

    // Takes ownership of the exclusive read end of the pipe on success.
    [[nodiscard]] bool start(int readFd);

private:
    void readReady();
    void stop();
    void report(ReceiveDiagnostic issue);
    [[nodiscard]] bool feedScreenChat(QByteArrayView bytes);
    void deliverScreenLine();

    std::optional<ReceiveAdapter> adapter_ = std::nullopt;
    StreamDecoder::EventSink screenEvents_;
    QByteArray screenLine_;
    QSocketNotifier notifier_;
    QTimer expiryTimer_;
    TcpReassembler::TimePoint nextDiagnostic_ = {};
    int fd_ = -1;
};

} // namespace cact
