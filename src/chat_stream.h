#pragma once

#include "decoder.h"
#include "tcp_reassembler.h"

namespace cact {

using ReceiveIssue = std::variant<TcpIssue, DecodeIssue>;

class ChatStream {
public:
    using IssueSink = std::function<void(ReceiveIssue)>;

    explicit ChatStream(OpcodeRegistry registry = candidateOpcodes());

    void start(ConnectionId connection, quint32 firstSequence, TcpReassembler::TimePoint now);
    // Events and diagnostics are synchronous. The sinks must not re-enter this stream.
    void feed(TcpSegment segment, TcpReassembler::TimePoint now,
              const StreamDecoder::EventSink &onEvent, const IssueSink &onIssue);
    void expire(TcpReassembler::TimePoint now, const IssueSink &onIssue);
    void finish(ConnectionId connection, const IssueSink &onIssue);
    [[nodiscard]] bool isActive() const { return tcp_.isActive(); }

private:
    TcpReassembler tcp_;
    StreamDecoder decoder_;
};

} // namespace cact
