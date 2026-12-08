#include "decoder.h"

#include <QtEndian>

#include <algorithm>

namespace cact {
namespace {

constexpr quint16 ChatOpcode = 0x0277;
constexpr qsizetype FieldLengthBytes = sizeof(quint16);

void decodeChat(QByteArrayView body, const StreamDecoder::EventSink &onEvent,
                const StreamDecoder::IssueSink &onIssue)
{
    if (body.size() < FieldLengthBytes) {
        onIssue(DecodeIssue::InvalidNameLength);
        return;
    }
    const qsizetype nameBytes = qFromLittleEndian<quint16>(body.data());
    body = body.sliced(FieldLengthBytes);
    if (nameBytes > body.size()) {
        onIssue(DecodeIssue::InvalidNameLength);
        return;
    }

    const auto name = body.first(nameBytes);
    body = body.sliced(nameBytes);
    if (body.size() < FieldLengthBytes) {
        onIssue(DecodeIssue::InvalidMessageLength);
        return;
    }
    const qsizetype messageBytes = qFromLittleEndian<quint16>(body.data());
    const auto message = body.sliced(FieldLengthBytes);
    if (messageBytes > message.size()) {
        onIssue(DecodeIssue::InvalidMessageLength);
        return;
    }
    if (messageBytes < message.size()) {
        onIssue(DecodeIssue::TrailingBytes);
        return;
    }
    if (!name.isValidUtf8() || !message.isValidUtf8()) {
        onIssue(DecodeIssue::InvalidUtf8);
        return;
    }

    onEvent({QString::fromUtf8(name), QString::fromUtf8(message)});
}

} // namespace

void StreamDecoder::feed(QByteArrayView chunk, const EventSink &onEvent, const IssueSink &onIssue)
{
    if (blocked_) {
        return;
    }

    while (!chunk.empty()) {
        const qsizetype count = std::min(chunk.size(), frameBytes_ - buffered_);
        std::copy_n(chunk.data(), count, buffer_.data() + buffered_);
        buffered_ += count;
        chunk = chunk.sliced(count);
        if (buffered_ < frameBytes_) {
            continue;
        }

        if (frameBytes_ == HeaderBytes) {
            const quint32 bodyBytes = qFromLittleEndian<quint32>(buffer_.data() + sizeof(quint16));
            if (bodyBytes > MaxBodyBytes) {
                // There is no verified marker to recover a frame boundary.
                buffered_ = 0;
                blocked_ = true;
                onIssue(DecodeIssue::BodyTooLarge);
                return;
            }
            frameBytes_ = HeaderBytes + static_cast<qsizetype>(bodyBytes);
            if (buffered_ < frameBytes_) {
                continue;
            }
        }

        const quint16 opcode = qFromLittleEndian<quint16>(buffer_.data());
        const QByteArrayView body(buffer_.data() + HeaderBytes, frameBytes_ - HeaderBytes);
        buffered_ = 0;
        frameBytes_ = HeaderBytes;

        if (opcode == ChatOpcode) {
            decodeChat(body, onEvent, onIssue);
        } else {
            onIssue(DecodeIssue::UnknownOpcode);
        }
    }
}

std::optional<DecodeIssue> StreamDecoder::finish()
{
    const bool truncated = buffered_ != 0;
    reset();
    if (truncated) {
        return DecodeIssue::TruncatedFrame;
    }
    return std::nullopt;
}

void StreamDecoder::reset()
{
    buffered_ = 0;
    frameBytes_ = HeaderBytes;
    blocked_ = false;
}

} // namespace cact
