#pragma once

#include "chat_stream.h"

#include <array>
#include <optional>

namespace cact {

enum class ReceiveAdapterIssue { InvalidRecord, TruncatedRecord, StaleConnection };
using ReceiveDiagnostic = std::variant<ReceiveAdapterIssue, TcpIssue, DecodeIssue>;

class ReceiveAdapter final {
public:
    using DiagnosticSink = std::function<void(ReceiveDiagnostic)>;
    static constexpr qsizetype HeaderBytes = 24;

    ReceiveAdapter(StreamDecoder::EventSink events, DiagnosticSink diagnostics);
    Q_DISABLE_COPY_MOVE(ReceiveAdapter)

    // Both sinks run synchronously and must not re-enter the adapter.
    [[nodiscard]] bool feed(QByteArrayView bytes, TcpReassembler::TimePoint now);
    void expire(TcpReassembler::TimePoint now);
    void close();
    [[nodiscard]] bool isOpen() const { return open_; }

private:
    enum class RecordKind : quint8 { Start = 1, Segment = 2, End = 3 };

    struct Header {
        RecordKind kind;
        ConnectionId connection;
        quint32 sequence;
        quint32 payloadBytes;
    };

    [[nodiscard]] std::optional<Header> readHeader() const;
    void deliver(const Header &header, TcpReassembler::TimePoint now);
    void finishConnection();

    ChatStream stream_;
    StreamDecoder::EventSink events_;
    DiagnosticSink diagnostics_;
    ChatStream::IssueSink streamIssues_;
    std::array<char, HeaderBytes + TcpReassembler::MaxSegmentBytes> buffer_{};
    std::optional<Header> header_ = std::nullopt;
    qsizetype bufferedBytes_ = 0;
    ConnectionId lastConnection_ = 0;
    bool open_ = true;
};

} // namespace cact
