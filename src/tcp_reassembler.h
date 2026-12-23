#pragma once

#include <QByteArrayView>

#include <array>
#include <bitset>
#include <chrono>
#include <functional>
#include <optional>

namespace cact {

using ConnectionId = quint64;

struct TcpSegment {
    ConnectionId connection;
    quint32 sequence;
    QByteArrayView payload;
};

enum class TcpIssue {
    InactiveConnection,
    WrongConnection,
    SegmentTooLarge,
    OutsideWindow,
    ConflictingOverlap,
    MissingBytes,
    GapTimeout,
    IdleTimeout,
};

class TcpReassembler {
public:
    enum class IdlePolicy { Expire, Keep };

    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using ByteSink = std::function<void(QByteArrayView)>;

    static constexpr qsizetype WindowBytes = 64 * 1024;
    static constexpr qsizetype MaxSegmentBytes = WindowBytes;
    static constexpr auto GapTimeout = std::chrono::seconds(2);
    static constexpr auto IdleTimeout = std::chrono::seconds(15);

    explicit TcpReassembler(IdlePolicy idlePolicy = IdlePolicy::Expire) : idlePolicy_(idlePolicy) {}

    // The source supplies a new ID and the sequence of the first payload byte.
    void start(ConnectionId connection, quint32 firstSequence, TimePoint now);
    // The sink receives contiguous bytes synchronously and must not re-enter this object.
    [[nodiscard]] std::optional<TcpIssue> feed(TcpSegment segment, TimePoint now,
                                               const ByteSink &onBytes);
    [[nodiscard]] std::optional<TcpIssue> expire(TimePoint now);
    [[nodiscard]] std::optional<TcpIssue> finish(ConnectionId connection);
    void reset();

    [[nodiscard]] bool isActive() const { return connection_.has_value(); }
    [[nodiscard]] qsizetype bufferedBytes() const { return pendingBytes_; }

private:
    static constexpr qsizetype StorageBytes = 2 * WindowBytes;
    static_assert((StorageBytes & (StorageBytes - 1)) == 0);

    [[nodiscard]] std::optional<TcpIssue> checkConnection(ConnectionId connection) const;
    TcpIssue fail(TcpIssue issue);
    void deliverContiguous(const ByteSink &onBytes);

    // Ahead of nextSequence_ the ring holds pending data. Behind it the ring
    // retains up to WindowBytes delivered bytes for retransmission checks.
    std::array<char, StorageBytes> bytes_{};
    std::bitset<StorageBytes> pending_;
    std::optional<ConnectionId> connection_ = std::nullopt;
    std::optional<TimePoint> gapSince_ = std::nullopt;
    IdlePolicy idlePolicy_;
    TimePoint lastProgress_ = {};
    quint32 nextSequence_ = 0;
    qsizetype pendingBytes_ = 0;
    qsizetype recentBytes_ = 0;
};

} // namespace cact
