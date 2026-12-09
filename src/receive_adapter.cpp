#include "receive_adapter.h"

#include <QtEndian>

#include <algorithm>
#include <cstring>
#include <utility>

namespace cact {

ReceiveAdapter::ReceiveAdapter(StreamDecoder::EventSink events, DiagnosticSink diagnostics)
    : events_(std::move(events))
    , diagnostics_(std::move(diagnostics))
    , streamIssues_([this](ReceiveIssue issue) {
        std::visit([this](auto detail) { diagnostics_(detail); }, issue);
    })
{
}

std::optional<ReceiveAdapter::Header> ReceiveAdapter::readHeader() const
{
    const auto *data = buffer_.data();
    if (std::memcmp(data, "CACT", 4) != 0 || data[4] != 1 || data[6] != 0 || data[7] != 0) {
        return std::nullopt;
    }
    const Header header = {
        static_cast<RecordKind>(static_cast<quint8>(data[5])),
        qFromLittleEndian<quint64>(data + 8),
        qFromLittleEndian<quint32>(data + 16),
        qFromLittleEndian<quint32>(data + 20),
    };
    if (header.connection == 0) {
        return std::nullopt;
    }
    switch (header.kind) {
    case RecordKind::Start:
        if (header.payloadBytes == 0) {
            return header;
        }
        break;
    case RecordKind::Segment:
        if (header.payloadBytes > 0 && header.payloadBytes <= TcpReassembler::MaxSegmentBytes) {
            return header;
        }
        break;
    case RecordKind::End:
        if (header.payloadBytes == 0 && header.sequence == 0) {
            return header;
        }
        break;
    }
    return std::nullopt;
}

bool ReceiveAdapter::feed(QByteArrayView bytes, TcpReassembler::TimePoint now)
{
    if (!open_) {
        return false;
    }
    while (!bytes.isEmpty()) {
        const qsizetype goal = HeaderBytes + (header_ ? header_->payloadBytes : 0);
        const auto count = (std::min)(goal - bufferedBytes_, bytes.size());
        std::memcpy(buffer_.data() + bufferedBytes_, bytes.data(), static_cast<std::size_t>(count));
        bufferedBytes_ += count;
        bytes = bytes.sliced(count);
        if (bufferedBytes_ < goal) {
            continue;
        }
        if (!header_) {
            header_ = readHeader();
            if (!header_) {
                diagnostics_(ReceiveAdapterIssue::InvalidRecord);
                bufferedBytes_ = 0;
                close();
                return false;
            }
            if (header_->payloadBytes > 0) {
                continue;
            }
        }
        deliver(*header_, now);
        bufferedBytes_ = 0;
        header_.reset();
    }
    return true;
}

void ReceiveAdapter::deliver(const Header &header, TcpReassembler::TimePoint now)
{
    if (header.kind == RecordKind::Start) {
        if (header.connection <= lastConnection_) {
            diagnostics_(ReceiveAdapterIssue::StaleConnection);
            return;
        }
        finishConnection();
        stream_.start(header.connection, header.sequence, now);
        lastConnection_ = header.connection;
        return;
    }
    if (!stream_.isActive() || header.connection != lastConnection_) {
        diagnostics_(ReceiveAdapterIssue::StaleConnection);
        return;
    }
    if (header.kind == RecordKind::End) {
        finishConnection();
        return;
    }
    const QByteArrayView payload(buffer_.data() + HeaderBytes, header.payloadBytes);
    stream_.feed({header.connection, header.sequence, payload}, now, events_, streamIssues_);
}

void ReceiveAdapter::expire(TcpReassembler::TimePoint now)
{
    stream_.expire(now, streamIssues_);
}

void ReceiveAdapter::close()
{
    if (!open_) {
        return;
    }
    open_ = false;
    if (bufferedBytes_ > 0) {
        diagnostics_(ReceiveAdapterIssue::TruncatedRecord);
    }
    header_.reset();
    bufferedBytes_ = 0;
    finishConnection();
}

void ReceiveAdapter::finishConnection()
{
    if (stream_.isActive()) {
        stream_.finish(lastConnection_, streamIssues_);
    }
}

} // namespace cact
