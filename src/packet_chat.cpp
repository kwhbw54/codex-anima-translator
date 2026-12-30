#include "packet_chat.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <utility>

namespace cact {
namespace {

constexpr qsizetype MaxMessageBytes = 2048;
constexpr qsizetype MaxSenderBytes = 256;
constexpr qsizetype ChatFieldLengthBytes = 2 * sizeof(quint16);
constexpr qsizetype PartyNameOffset = 4;
constexpr quint16 IncomingWhisperOpcode = 0x00b0;
constexpr quint16 SentWhisperOpcode = 0x00b1;
constexpr QLatin1StringView PrivateChannelName("private");
constexpr auto MaxNamedBodyBytes = MaxSenderBytes + MaxMessageBytes + ChatFieldLengthBytes;
constexpr auto MaxBoundaryBytes = 2 * StreamDecoder::MaxBufferedBytes + StreamDecoder::HeaderBytes +
                                  PartyNameOffset + MaxNamedBodyBytes;

template<ChatChannel Channel>
OpcodeRegistry::Result decodeNamedChat(QByteArrayView body)
{
    if (body.size() > MaxNamedBodyBytes) {
        return DecodeIssue::BodyTooLarge;
    }
    static const auto candidates = candidateOpcodes();
    auto result = candidates.decode(NamedChatCandidateOpcode, body);
    if (auto *event = std::get_if<ChatEvent>(&result)) {
        if (event->sender.trimmed().isEmpty() || !isValidPublicChatText(event->sender, event->message)) {
            return DecodeIssue::InvalidChatText;
        }
        event->channel = Channel;
        event->origin = MessageOrigin::Server;
    }
    return result;
}

template<qsizetype TextOffset, qsizetype TrailerBytes>
std::optional<DecodeIssue> readObservedText(QByteArrayView body, QString &message)
{
    if (body.size() <= TextOffset + TrailerBytes) {
        return DecodeIssue::InvalidMessageLength;
    }
    const auto textBytes = qFromLittleEndian<quint16>(body.data() + TextOffset - sizeof(quint16));
    if (textBytes > MaxMessageBytes || textBytes != body.size() - TextOffset - TrailerBytes) {
        return DecodeIssue::InvalidMessageLength;
    }
    const auto text = body.sliced(TextOffset, textBytes);
    if (!text.isValidUtf8()) {
        return DecodeIssue::InvalidUtf8;
    }
    message = QString::fromUtf8(text);
    if (!isValidPublicChatText({}, message)) {
        return DecodeIssue::InvalidChatText;
    }
    return std::nullopt;
}

template<ChatChannel Channel, qsizetype TextOffset, qsizetype TrailerBytes, MessageOrigin Origin = MessageOrigin::Server>
OpcodeRegistry::Result decodeObservedChat(QByteArrayView body)
{
    QString message;
    // Keep the existing non-fatal outcome for every unverified layout.
    if (readObservedText<TextOffset, TrailerBytes>(body, message)) {
        return DecodeIssue::UnverifiedChatLayout;
    }
    return ChatEvent{{}, std::move(message), Channel, MessageKind::Chat, Origin};
}

template<ChatChannel Channel, qsizetype NameOffset, qsizetype ObservedTextOffset>
OpcodeRegistry::Result decodeNamedOrObservedChat(QByteArrayView body)
{
    if (body.size() > NameOffset) {
        auto named = decodeNamedChat<Channel>(body.sliced(NameOffset));
        if (std::holds_alternative<ChatEvent>(named)) {
            return named;
        }
    }
    return decodeObservedChat<Channel, ObservedTextOffset, 0>(body);
}

struct ChatDecoder {
    quint16 opcode;
    ChatChannel channel;
    QLatin1StringView name;
    OpcodeRegistry::BodyDecoder decode;
    std::optional<DecodeIssue> (*diagnose)(QByteArrayView) = nullptr;
};

template<quint16 Opcode>
std::optional<DecodeIssue> readWhisper(QByteArrayView body, ChatEvent &event)
{
    // Both frames carry a length-prefixed name and message. Only the server
    // echo includes one additional byte, whose meaning is not established.
    if constexpr (Opcode == SentWhisperOpcode) {
        if (body.size() < ChatFieldLengthBytes + 1) {
            return DecodeIssue::InvalidMessageLength;
        }
        body.chop(1);
    }
    if (body.size() < sizeof(quint16) || qFromLittleEndian<quint16>(body.data()) > MaxSenderBytes) {
        return DecodeIssue::InvalidNameLength;
    }
    auto named = decodeNamedChat<ChatChannel::Whisper>(body);
    if (auto *issue = std::get_if<DecodeIssue>(&named)) {
        return *issue;
    }
    event = std::get<ChatEvent>(std::move(named));
    if constexpr (Opcode == SentWhisperOpcode) {
        event.directRecipient = std::exchange(event.sender, QString{});
    }
    // The length on the wire includes the marker. Classify before dropping it.
    constexpr QStringView suffix = u"/Mini";
    const auto text = QStringView(event.message).trimmed();
    event.miniChat = text.endsWith(suffix);
    if (event.miniChat) {
        event.message = text.chopped(suffix.size()).trimmed().toString();
        if (event.message.isEmpty()) {
            return DecodeIssue::InvalidChatText;
        }
    }
    event.channel = event.miniChat ? ChatChannel::Private : ChatChannel::Whisper;
    event.kind = MessageKind::Chat;
    event.origin = MessageOrigin::Server;
    return std::nullopt;
}

QString packetSenderLabel(const ChatEvent &event)
{
    if (event.directRecipient.isEmpty()) {
        return event.sender;
    }
    const auto label = QCoreApplication::translate("DirectChat", "自分 → %1").arg(event.directRecipient);
    // Do not discard the message if adding the label would exceed the IPC limit.
    return label.toUtf8().size() <= MaxSenderBytes ? label : QCoreApplication::translate("DirectChat", "自分");
}

template<quint16 Opcode>
constexpr ChatDecoder whisperDecoder()
{
    static_assert(Opcode == IncomingWhisperOpcode || Opcode == SentWhisperOpcode);
    return {Opcode, ChatChannel::Whisper, QLatin1StringView("whisper"),
            [](QByteArrayView body) -> OpcodeRegistry::Result {
                ChatEvent event;
                if (readWhisper<Opcode>(body, event)) {
                    return DecodeIssue::UnverifiedChatLayout;
                }
                return event;
            },
            [](QByteArrayView body) {
                ChatEvent ignored;
                return readWhisper<Opcode>(body, ignored);
            }};
}

constexpr std::array ChatDecoders{
    ChatDecoder{NamedChatCandidateOpcode, ChatChannel::World, QLatin1StringView("world"), decodeNamedChat<ChatChannel::World>},
    // The observed layout establishes a frame boundary. Its speaker class is still ambiguous.
    ChatDecoder{NormalChatCandidateOpcode, ChatChannel::Normal, QLatin1StringView("normal"),
                decodeObservedChat<ChatChannel::Normal, 6, 0, MessageOrigin::Unverified>},
    ChatDecoder{0x006f, ChatChannel::Shout, QLatin1StringView("shout"), decodeObservedChat<ChatChannel::Shout, 7, 0>},
    ChatDecoder{0x007e, ChatChannel::Party, QLatin1StringView("party"),
                decodeNamedOrObservedChat<ChatChannel::Party, PartyNameOffset, 11>},
    whisperDecoder<IncomingWhisperOpcode>(),
    whisperDecoder<SentWhisperOpcode>(),
    ChatDecoder{0x0113, ChatChannel::Guild, QLatin1StringView("guild"),
                decodeNamedOrObservedChat<ChatChannel::Guild, 0, 7>},
};

const ChatDecoder *chatDecoder(quint16 opcode)
{
    const auto entry = std::find_if(ChatDecoders.begin(), ChatDecoders.end(), [opcode](const auto &decoder) {
        return decoder.opcode == opcode;
    });
    return entry == ChatDecoders.end() ? nullptr : &*entry;
}

struct FrameHeader {
    quint16 opcode;
    qsizetype bodyBytes;
};

std::optional<FrameHeader> completeFrame(QByteArrayView bytes)
{
    if (bytes.size() < StreamDecoder::HeaderBytes) {
        return std::nullopt;
    }
    const auto opcode = qFromLittleEndian<quint16>(bytes.data());
    const auto bodyBytes = qFromLittleEndian<quint32>(bytes.data() + sizeof(quint16));
    if (opcode == 0 || bodyBytes > StreamDecoder::MaxBodyBytes ||
        bodyBytes > bytes.size() - StreamDecoder::HeaderBytes) {
        return std::nullopt;
    }
    return FrameHeader{opcode, static_cast<qsizetype>(bodyBytes)};
}

bool confirmsBoundary(QByteArrayView bytes)
{
    // A second validated chat frame or two complete frames support the boundary.
    for (int count = 0; count < 2; ++count) {
        const auto next = completeFrame(bytes);
        if (!next) {
            return false;
        }
        if (const auto *decoder = chatDecoder(next->opcode)) {
            const auto body = bytes.sliced(StreamDecoder::HeaderBytes, next->bodyBytes);
            if (std::holds_alternative<ChatEvent>(decoder->decode(body))) {
                return true;
            }
            if (next->opcode == NamedChatCandidateOpcode) {
                return false;
            }
        }
        bytes = bytes.sliced(StreamDecoder::HeaderBytes + next->bodyBytes);
    }
    return true;
}

std::optional<qsizetype> findChatBoundary(QByteArrayView bytes)
{
    const auto last = bytes.size() - StreamDecoder::HeaderBytes;
    for (qsizetype start = 0; start <= last; ++start) {
        const auto *decoder = chatDecoder(qFromLittleEndian<quint16>(bytes.data() + start));
        if (!decoder) {
            continue;
        }
        const auto candidate = bytes.sliced(start);
        const auto frame = completeFrame(candidate);
        if (frame && std::holds_alternative<ChatEvent>(
                decoder->decode(candidate.sliced(StreamDecoder::HeaderBytes, frame->bodyBytes))) &&
            confirmsBoundary(candidate.sliced(StreamDecoder::HeaderBytes + frame->bodyBytes))) {
            return start;
        }
    }
    return std::nullopt;
}

bool hasControlCharacters(const QString &text)
{
    return std::any_of(text.cbegin(), text.cend(), [](const QChar character) {
        const auto category = character.category();
        return category == QChar::Other_Control || category == QChar::Separator_Line ||
               category == QChar::Separator_Paragraph;
    });
}

} // namespace

QString packetChatChannelName(ChatChannel channel)
{
    if (channel == ChatChannel::Private) {
        return QString(PrivateChannelName);
    }
    const auto entry = std::find_if(ChatDecoders.begin(), ChatDecoders.end(), [channel](const auto &decoder) {
        return decoder.channel == channel;
    });
    return entry == ChatDecoders.end() ? QString{} : QString(entry->name);
}

ChatChannel packetChatChannel(QStringView name)
{
    if (name == PrivateChannelName) {
        return ChatChannel::Private;
    }
    const auto entry = std::find_if(ChatDecoders.begin(), ChatDecoders.end(), [name](const auto &decoder) {
        return decoder.name == name;
    });
    return entry == ChatDecoders.end() ? ChatChannel::Unknown : entry->channel;
}

bool isValidPublicChatText(const QString &sender, const QString &message)
{
    return !message.trimmed().isEmpty() && message.toUtf8().size() <= MaxMessageBytes &&
           sender.toUtf8().size() <= MaxSenderBytes && !hasControlCharacters(message) &&
           !hasControlCharacters(sender);
}

bool isPartyControlMessage(const ChatEvent &event)
{
    if (event.channel != ChatChannel::Party || event.origin != MessageOrigin::Server) {
        return false;
    }
    static const QRegularExpression command(QStringLiteral(
        R"(\ASET\h+PARTY\h+CMD\h+ZONE:[0-9]+\h+X:[+-]?[0-9]+\h+Z:[+-]?[0-9]+\h+TYPE:[0-9]+\h+NAME:[^\s\h]+\z)"));
    return command.match(event.message.trimmed()).hasMatch();
}

PacketChatProtocol verifiedPacketChatProtocol()
{
    OpcodeRegistry opcodes;
    for (const auto &decoder : ChatDecoders) {
        const bool registered = opcodes.registerDecoder(decoder.opcode, decoder.decode);
        Q_ASSERT(registered);
        Q_UNUSED(registered);
    }
    return {std::move(opcodes), findChatBoundary};
}

PacketChatStream::PacketChatStream(PacketChatProtocol protocol)
    : decoder_(std::move(protocol.opcodes)), findBoundary_(protocol.findBoundary)
{
}

void PacketChatStream::reset()
{
    tcp_.reset();
    decoder_.reset();
    normalLog_.resetGroups();
    unaligned_.clear();
    aligned_ = false;
}

void PacketChatStream::consume(QByteArrayView bytes, const StreamDecoder::EventSink &onEvent)
{
    const auto decode = [&](QByteArrayView input) {
        bool valid = true;
        StreamDecoder::RejectionSink rejected;
        if (directLog_.enabled()) {
            rejected = [this](quint16 opcode, QByteArrayView body, DecodeIssue issue) {
                const auto *decoder = chatDecoder(opcode);
                const auto candidate = decoder ? decoder->channel : ChatChannel::Unknown;
                if (decoder && decoder->diagnose && issue == DecodeIssue::UnverifiedChatLayout) {
                    issue = decoder->diagnose(body).value_or(issue);
                }
                directLog_.rejected(opcode, candidate, body, issue);
            };
        }
        decoder_.feed(input, [&](ChatEvent event) {
            if (valid) {
                onEvent(std::move(event));
            } else {
                directLog_.decoded(event, DirectChatLog::Handoff::LostSync);
            }
        }, [&](DecodeIssue issue) {
            if (issue != DecodeIssue::UnknownOpcode && issue != DecodeIssue::UnverifiedChatLayout) {
                valid = false;
            }
        }, &normalLog_, rejected);
        if (!valid) {
            decoder_.reset();
            aligned_ = false;
        }
    };
    if (aligned_) {
        decode(bytes);
        return;
    }

    unaligned_.append(bytes.data(), bytes.size());
    const auto boundary = findBoundary_(unaligned_);
    if (boundary && *boundary >= 0 && *boundary < unaligned_.size()) {
        const auto previous = unaligned_.size() - bytes.size();
        if (*boundary > previous) {
            directLog_.waiting(QByteArrayView(unaligned_).first(*boundary), *boundary - previous);
        }
        aligned_ = true;
        decode(QByteArrayView(unaligned_).sliced(*boundary));
        unaligned_.clear();
    } else {
        directLog_.waiting(unaligned_, bytes.size());
        if (unaligned_.size() > MaxBoundaryBytes) {
            unaligned_.remove(0, unaligned_.size() - MaxBoundaryBytes);
        }
    }
}

void PacketChatStream::feed(CapturedTcpSegment segment, TcpReassembler::TimePoint now,
                            const TcpReassembler::ByteSink &onPublicLine,
                            const std::function<void()> &onUnclassifiedNormal)
{
    if (segment.rst) {
        reset();
        directLog_.activity(false, false);
        ended_ = true;
        return;
    }
    if (segment.syn && initialSequence_ != segment.sequence) {
        reset();
        initialSequence_ = segment.sequence;
        tcp_.start(++connection_, segment.sequence, now);
        aligned_ = !findBoundary_;
        ended_ = false;
    }
    if (ended_) {
        return;
    }
    if (!tcp_.isActive()) {
        if (!findBoundary_ || segment.bytes.empty()) {
            return;
        }
        tcp_.start(++connection_, segment.sequence, now);
    }

    const auto emitPublicChat = [&](ChatEvent event) {
        using Handoff = DirectChatLog::Handoff;
        if (event.channel == ChatChannel::Normal &&
            (event.origin != MessageOrigin::Server || event.speaker != SpeakerKind::Player)) {
            directLog_.decoded(event, Handoff::UnverifiedSpeaker);
            if (event.speaker == SpeakerKind::Unknown && onUnclassifiedNormal) {
                onUnclassifiedNormal();
            }
            return;
        }
        if (event.origin != MessageOrigin::Server) {
            directLog_.decoded(event, Handoff::Origin);
            return;
        }
        if (event.channel == ChatChannel::Private && !event.isReceivedMiniChat()) {
            directLog_.decoded(event, Handoff::Channel);
            return;
        }
        const auto channel = packetChatChannelName(event.channel);
        if (channel.isEmpty() || event.kind != MessageKind::Chat || !isValidPublicChatText(event.sender, event.message)) {
            directLog_.decoded(event, channel.isEmpty() ? Handoff::Channel :
                               event.kind != MessageKind::Chat ? Handoff::Kind : Handoff::Text);
            return;
        }
        QJsonObject record{
            {QStringLiteral("channel"), channel},
            {QStringLiteral("sender"), packetSenderLabel(event)},
            {QStringLiteral("message"), event.message},
            {QStringLiteral("source"), QStringLiteral("packet")},
        };
        if (event.channel == ChatChannel::Normal) {
            record.insert(QStringLiteral("speaker"), QStringLiteral("player"));
        } else if (event.isReceivedMiniChat()) {
            record.insert(QStringLiteral("subtype"), QStringLiteral("mini"));
        }
        auto line = QJsonDocument(record).toJson(QJsonDocument::Compact);
        if (line.size() <= MaxPublicChatLineBytes) {
            line.append('\n');
            onPublicLine(line);
            directLog_.decoded(event, Handoff::LineReady);
        } else {
            directLog_.decoded(event, Handoff::LineSize);
        }
    };
    const auto issue = tcp_.feed({connection_, segment.sequence, segment.bytes}, now, [&](QByteArrayView bytes) {
        consume(bytes, emitPublicChat);
    });
    if (issue || segment.fin) {
        reset();
        ended_ = segment.fin;
    }
    directLog_.activity(aligned_, issue.has_value());
}

} // namespace cact
