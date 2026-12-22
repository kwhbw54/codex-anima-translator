#include "tcp_reassembler.h"

#include <algorithm>

namespace cact {
namespace {

constexpr quint32 HalfSequenceSpace = quint32{1} << 31;
constexpr qint64 SequenceSpace = qint64{1} << 32;

} // namespace

void TcpReassembler::start(ConnectionId connection, quint32 firstSequence, TimePoint now)
{
    reset();
    connection_ = connection;
    nextSequence_ = firstSequence;
    lastProgress_ = now;
}

std::optional<TcpIssue> TcpReassembler::feed(TcpSegment segment, TimePoint now,
                                            const ByteSink &onBytes)
{
    if (const auto issue = checkConnection(segment.connection)) {
        return issue;
    }
    if (const auto issue = expire(now)) {
        return issue;
    }
    if (segment.payload.empty()) {
        return std::nullopt;
    }
    if (segment.payload.size() > MaxSegmentBytes) {
        return fail(TcpIssue::SegmentTooLarge);
    }

    const quint32 forward = segment.sequence - nextSequence_;
    if (forward == HalfSequenceSpace) {
        return fail(TcpIssue::OutsideWindow);
    }
    const qint64 offset = forward < HalfSequenceSpace ? forward : qint64{forward} - SequenceSpace;
    if (offset + segment.payload.size() > WindowBytes) {
        return fail(TcpIssue::OutsideWindow);
    }

    // Check all overlaps before delivering anything from this segment.
    for (qsizetype i = 0; i < segment.payload.size(); ++i) {
        const qint64 position = offset + i;
        const quint32 sequence = segment.sequence + static_cast<quint32>(i);
        const auto slot = static_cast<std::size_t>(sequence % StorageBytes);
        const char value = segment.payload.at(i);
        if (position < 0) {
            if (position >= -recentBytes_ && bytes_[slot] != value) {
                return fail(TcpIssue::ConflictingOverlap);
            }
        } else if (pending_.test(slot)) {
            if (bytes_[slot] != value) {
                return fail(TcpIssue::ConflictingOverlap);
            }
        } else {
            bytes_[slot] = value;
            pending_.set(slot);
            ++pendingBytes_;
        }
    }

    const quint32 previous = nextSequence_;
    deliverContiguous(onBytes);
    if (nextSequence_ != previous) {
        lastProgress_ = now;
        gapSince_.reset();
    }
    if (pendingBytes_ > 0 && !gapSince_) {
        gapSince_ = now;
    }
    return std::nullopt;
}

std::optional<TcpIssue> TcpReassembler::expire(TimePoint now)
{
    if (gapSince_ && now - *gapSince_ >= GapTimeout) {
        return fail(TcpIssue::GapTimeout);
    }
    if (idlePolicy_ == IdlePolicy::Expire && isActive() && now - lastProgress_ >= IdleTimeout) {
        return fail(TcpIssue::IdleTimeout);
    }
    return std::nullopt;
}

std::optional<TcpIssue> TcpReassembler::finish(ConnectionId connection)
{
    if (const auto issue = checkConnection(connection)) {
        return issue;
    }
    const bool missing = pendingBytes_ > 0;
    reset();
    if (missing) {
        return TcpIssue::MissingBytes;
    }
    return std::nullopt;
}

void TcpReassembler::reset()
{
    connection_.reset();
    gapSince_.reset();
    pending_.reset();
    pendingBytes_ = 0;
    recentBytes_ = 0;
}

std::optional<TcpIssue> TcpReassembler::checkConnection(ConnectionId connection) const
{
    if (!connection_) {
        return TcpIssue::InactiveConnection;
    }
    if (*connection_ != connection) {
        return TcpIssue::WrongConnection;
    }
    return std::nullopt;
}

TcpIssue TcpReassembler::fail(TcpIssue issue)
{
    reset();
    return issue;
}

void TcpReassembler::deliverContiguous(const ByteSink &onBytes)
{
    auto first = static_cast<std::size_t>(nextSequence_ % StorageBytes);
    while (pending_.test(first)) {
        std::size_t end = first;
        do {
            pending_.reset(end++);
        } while (end < bytes_.size() && pending_.test(end));

        const auto count = static_cast<qsizetype>(end - first);
        nextSequence_ += static_cast<quint32>(count);
        pendingBytes_ -= count;
        recentBytes_ = std::min(WindowBytes, recentBytes_ + count);
        onBytes(QByteArrayView(bytes_.data() + first, count));
        first = static_cast<std::size_t>(nextSequence_ % StorageBytes);
    }
}

} // namespace cact
