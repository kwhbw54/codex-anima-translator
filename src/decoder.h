#pragma once

#include "opcode_registry.h"

#include <array>
#include <functional>
#include <optional>

namespace cact {

class NormalFrameLog;

class StreamDecoder {
public:
    static constexpr qsizetype HeaderBytes = 6;
    static constexpr qsizetype MaxBodyBytes = 64 * 1024;
    static constexpr qsizetype MaxBufferedBytes = HeaderBytes + MaxBodyBytes;

    using EventSink = std::function<void(ChatEvent)>;
    using IssueSink = std::function<void(DecodeIssue)>;
    // Optional diagnostics for rejected, framed input. The view expires on return.
    using RejectionSink = std::function<void(quint16, QByteArrayView, DecodeIssue)>;

    explicit StreamDecoder(OpcodeRegistry registry = candidateOpcodes());

    // Sinks run synchronously in stream order and must not re-enter this decoder.
    void feed(QByteArrayView chunk, const EventSink &onEvent, const IssueSink &onIssue,
              NormalFrameLog *normalLog = nullptr, const RejectionSink &onRejected = {});

    // Report any partial frame and reset before the next stream.
    [[nodiscard]] std::optional<DecodeIssue> finish();
    void reset();

    [[nodiscard]] qsizetype bufferedBytes() const { return buffered_; }
    [[nodiscard]] bool needsReset() const { return blocked_; }

private:
    OpcodeRegistry registry_;
    std::array<char, MaxBufferedBytes> buffer_{};
    qsizetype buffered_ = 0;
    qsizetype frameBytes_ = HeaderBytes;
    bool blocked_ = false;
};

} // namespace cact
