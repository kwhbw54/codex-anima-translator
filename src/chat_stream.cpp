#include "chat_stream.h"

#include <utility>

namespace cact {

ChatStream::ChatStream(OpcodeRegistry registry)
    : decoder_(std::move(registry))
{
}

void ChatStream::start(ConnectionId connection, quint32 firstSequence, TcpReassembler::TimePoint now)
{
    tcp_.start(connection, firstSequence, now);
    decoder_.reset();
}

void ChatStream::feed(TcpSegment segment, TcpReassembler::TimePoint now,
                      const StreamDecoder::EventSink &onEvent, const IssueSink &onIssue)
{
    const auto tcpIssue = tcp_.feed(segment, now, [&](QByteArrayView bytes) {
        decoder_.feed(bytes, onEvent, [&](DecodeIssue issue) { onIssue(issue); });
    });
    if (decoder_.needsReset()) {
        tcp_.reset();
    }
    if (!tcp_.isActive()) {
        decoder_.reset();
    }
    if (tcpIssue) {
        onIssue(*tcpIssue);
    }
}

void ChatStream::expire(TcpReassembler::TimePoint now, const IssueSink &onIssue)
{
    if (const auto issue = tcp_.expire(now)) {
        decoder_.reset();
        onIssue(*issue);
    }
}

void ChatStream::finish(ConnectionId connection, const IssueSink &onIssue)
{
    if (const auto issue = tcp_.finish(connection)) {
        onIssue(*issue);
    }
    if (!tcp_.isActive()) {
        if (const auto issue = decoder_.finish()) {
            onIssue(*issue);
        }
    }
}

} // namespace cact
