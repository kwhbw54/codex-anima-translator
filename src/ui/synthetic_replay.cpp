#include "synthetic_replay.h"

#include "chat_history.h"
#include "chat_stream.h"
#include "synthetic_chat.h"

#include <QtLogging>

#include <utility>

namespace cact {

bool replaySyntheticChat(ChatHistory &history)
{
    static_assert(fixture::DemoEntryCount <= ChatHistory::MaxEntries);
    constexpr ConnectionId connection = 1;
    constexpr quint32 firstChunkBytes = 3;
    constexpr TcpReassembler::TimePoint time;

    ChatStream stream;
    quint32 sequence = 0;
    stream.start(connection, sequence, time);

    bool accepted = true;
    const ChatStream::IssueSink onIssue = [&accepted](ReceiveIssue issue) {
        accepted = false;
        if (const auto *tcp = std::get_if<TcpIssue>(&issue)) {
            qWarning("Synthetic TCP issue (%d)", static_cast<int>(*tcp));
        } else {
            qWarning("Synthetic frame issue (%d)", static_cast<int>(std::get<DecodeIssue>(issue)));
        }
    };

    for (int i = 0; i < fixture::DemoEntryCount; ++i) {
        const auto sample = fixture::demoFrame(i);
        int decoded = 0;
        const StreamDecoder::EventSink onEvent = [&](ChatEvent event) {
            ++decoded;
            event.origin = MessageOrigin::Synthetic;
            accepted = history.append(std::move(event), sample.translation) && accepted;
        };
        const QByteArrayView bytes(sample.bytes);
        stream.feed({connection, sequence + firstChunkBytes, bytes.sliced(firstChunkBytes)},
                    time, onEvent, onIssue);
        stream.feed({connection, sequence, bytes.first(firstChunkBytes)}, time, onEvent, onIssue);
        if (!accepted || decoded != 1) {
            qWarning("Synthetic sample could not be added to the receive model");
            return false;
        }
        sequence += static_cast<quint32>(bytes.size());
    }
    stream.finish(connection, onIssue);
    return accepted;
}

} // namespace cact
