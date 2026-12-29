#pragma once

#include "decoder.h"
#include "direct_chat_log.h"
#include "normal_frame_log.h"
#include "tcp_reassembler.h"

#include <functional>

namespace cact {

inline constexpr qsizetype MaxPublicChatLineBytes = 4096;

[[nodiscard]] bool isValidPublicChatText(const QString &sender, const QString &message);
[[nodiscard]] bool isPartyControlMessage(const ChatEvent &event);
[[nodiscard]] QString packetChatChannelName(ChatChannel channel);
[[nodiscard]] ChatChannel packetChatChannel(QStringView name);

struct CapturedTcpSegment {
    quint32 sequence;
    QByteArrayView bytes;
    bool syn;
    bool fin;
    bool rst;
};

struct PacketChatProtocol {
    // The boundary finder must recognize a verified start in the game protocol.
    using FindBoundary = std::optional<qsizetype> (*)(QByteArrayView);

    OpcodeRegistry opcodes;
    FindBoundary findBoundary = nullptr;
    [[nodiscard]] bool isReady() const { return !opcodes.isEmpty() && findBoundary; }
};

[[nodiscard]] PacketChatProtocol verifiedPacketChatProtocol();

class PacketChatStream {
public:
    explicit PacketChatStream(PacketChatProtocol protocol);

    // Accept one direction of an already matched TCP flow. An existing
    // connection needs a verified frame boundary before decoding can start.
    void feed(CapturedTcpSegment segment, TcpReassembler::TimePoint now,
              const TcpReassembler::ByteSink &onPublicLine, const std::function<void()> &onUnclassifiedNormal = {});
    [[nodiscard]] bool isSynchronized() const { return aligned_; }

private:
    void reset();
    void consume(QByteArrayView bytes, const StreamDecoder::EventSink &onEvent);

    TcpReassembler tcp_{TcpReassembler::IdlePolicy::Keep};
    StreamDecoder decoder_;
    NormalFrameLog normalLog_;
    DirectChatLog directLog_;
    PacketChatProtocol::FindBoundary findBoundary_;
    QByteArray unaligned_;
    bool aligned_ = false;
    bool ended_ = false;
    ConnectionId connection_ = 0;
    std::optional<quint32> initialSequence_;
};

} // namespace cact
