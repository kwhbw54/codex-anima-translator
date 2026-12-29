#include "decoder.h"
#include "normal_frame_log.h"

#include <QtEndian>

#include <algorithm>
#include <utility>

namespace cact {

StreamDecoder::StreamDecoder(OpcodeRegistry registry)
    : registry_(std::move(registry))
{
}

void StreamDecoder::feed(QByteArrayView chunk, const EventSink &onEvent, const IssueSink &onIssue,
                         NormalFrameLog *normalLog, const RejectionSink &onRejected)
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
                if (onRejected) {
                    onRejected(qFromLittleEndian<quint16>(buffer_.data()), {}, DecodeIssue::BodyTooLarge);
                }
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

        auto decoded = registry_.decode(opcode, body);
        if (normalLog && opcode == NormalChatCandidateOpcode) {
            normalLog->record(body, std::holds_alternative<ChatEvent>(decoded));
        }
        if (auto *event = std::get_if<ChatEvent>(&decoded)) {
            onEvent(std::move(*event));
        } else {
            const auto issue = std::get<DecodeIssue>(decoded);
            if (onRejected) {
                onRejected(opcode, body, issue);
            }
            onIssue(issue);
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
