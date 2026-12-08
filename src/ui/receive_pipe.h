#pragma once

#include "receive_adapter.h"

#include <QSocketNotifier>
#include <QTimer>

namespace cact {

class ReceivePipe final : public QObject {
public:
    explicit ReceivePipe(StreamDecoder::EventSink events);
    ~ReceivePipe() override;

    // Takes ownership of the exclusive read end of the pipe on success.
    [[nodiscard]] bool start(int readFd);

private:
    void readReady();
    void stop();
    void report(ReceiveDiagnostic issue);

    ReceiveAdapter adapter_;
    QSocketNotifier notifier_;
    QTimer expiryTimer_;
    TcpReassembler::TimePoint nextDiagnostic_ = {};
    int fd_ = -1;
};

} // namespace cact
