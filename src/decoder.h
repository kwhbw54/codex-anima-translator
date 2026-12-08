#pragma once

#include "chat_event.h"

#include <QByteArrayView>

#include <array>
#include <functional>
#include <optional>

namespace cact {

enum class DecodeIssue {
    UnknownOpcode,
    BodyTooLarge,
    InvalidNameLength,
    InvalidMessageLength,
    TrailingBytes,
    InvalidUtf8,
    TruncatedFrame,
};

class StreamDecoder {
public:
    static constexpr qsizetype HeaderBytes = 6;
    static constexpr qsizetype MaxBodyBytes = 64 * 1024;
    static constexpr qsizetype MaxBufferedBytes = HeaderBytes + MaxBodyBytes;

    using EventSink = std::function<void(ChatEvent)>;
    using IssueSink = std::function<void(DecodeIssue)>;

    // Sinks run synchronously in stream order and must not re-enter this decoder.
    void feed(QByteArrayView chunk, const EventSink &onEvent, const IssueSink &onIssue);

    // Report any partial frame and reset before the next stream.
    [[nodiscard]] std::optional<DecodeIssue> finish();
    void reset();

    [[nodiscard]] qsizetype bufferedBytes() const { return buffered_; }
    [[nodiscard]] bool needsReset() const { return blocked_; }

private:
    std::array<char, MaxBufferedBytes> buffer_{};
    qsizetype buffered_ = 0;
    qsizetype frameBytes_ = HeaderBytes;
    bool blocked_ = false;
};

} // namespace cact
