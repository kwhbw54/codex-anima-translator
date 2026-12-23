#include "packet_chat.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>
#include <optional>
#include <pcap/pcap.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr int MaxPackets = 2048;
constexpr qsizetype MaxStreamBytes = 256 * 1024;
constexpr qsizetype MaxSnapshotBytes = 65535;
constexpr qsizetype NameSearchBytes = 256;
constexpr qsizetype MaxMarkerTrailerBytes = 16;
constexpr cact::ConnectionId ProbeConnection = 1;

struct Endpoint {
    quint32 address;
    quint16 port;
};

struct TcpPayload {
    quint32 sequence;
    QByteArrayView bytes;
};

int fail(const char *message)
{
    std::fprintf(stderr, "%s\n", message);
    return 1;
}

std::optional<Endpoint> endpoint(const QString &address, const QString &port)
{
    const QHostAddress host(address);
    const auto number = port.toUShort();
    if (host.protocol() != QAbstractSocket::IPv4Protocol || number == 0) {
        return std::nullopt;
    }
    return Endpoint{host.toIPv4Address(), number};
}

std::optional<qsizetype> ipv4Offset(QByteArrayView packet, int linkType)
{
    if (linkType == DLT_RAW) {
        return 0;
    }
    if (linkType != DLT_EN10MB || packet.size() < 14) {
        return std::nullopt;
    }
    quint16 etherType = qFromBigEndian<quint16>(packet.data() + 12);
    qsizetype offset = 14;
    if (etherType == 0x8100 || etherType == 0x88a8) {
        if (packet.size() < 18) {
            return std::nullopt;
        }
        etherType = qFromBigEndian<quint16>(packet.data() + 16);
        offset = 18;
    }
    return etherType == 0x0800 ? std::optional{offset} : std::nullopt;
}

std::optional<TcpPayload> selectedPayload(QByteArrayView packet, int linkType,
                                          const Endpoint &server, const Endpoint &client)
{
    const auto ipOffset = ipv4Offset(packet, linkType);
    if (!ipOffset || packet.size() - *ipOffset < 20) {
        return std::nullopt;
    }
    const auto ip = packet.sliced(*ipOffset);
    const auto versionAndLength = static_cast<quint8>(ip[0]);
    const qsizetype headerBytes = (versionAndLength & 0x0f) * 4;
    const qsizetype ipBytes = qFromBigEndian<quint16>(ip.data() + 2);
    if ((versionAndLength >> 4) != 4 || headerBytes < 20 || ip[9] != 6 ||
        ipBytes > ip.size() || ipBytes < headerBytes + 20 ||
        (qFromBigEndian<quint16>(ip.data() + 6) & 0x3fff) != 0 ||
        qFromBigEndian<quint32>(ip.data() + 12) != server.address ||
        qFromBigEndian<quint32>(ip.data() + 16) != client.address) {
        return std::nullopt;
    }

    const auto tcp = ip.sliced(headerBytes, ipBytes - headerBytes);
    const qsizetype tcpHeaderBytes = (static_cast<quint8>(tcp[12]) >> 4) * 4;
    if (qFromBigEndian<quint16>(tcp.data()) != server.port ||
        qFromBigEndian<quint16>(tcp.data() + 2) != client.port ||
        tcpHeaderBytes < 20 || tcpHeaderBytes >= tcp.size() || (tcp[13] & 0x04) != 0) {
        return std::nullopt;
    }
    const quint32 sequence = qFromBigEndian<quint32>(tcp.data() + 4);
    return TcpPayload{sequence + ((tcp[13] & 0x02) != 0 ? 1u : 0u), tcp.sliced(tcpHeaderBytes)};
}

struct Result {
    int markers = 0;
    int chatCandidates = 0;
    int namedCandidates = 0;
    int normalCandidates = 0;
    quint16 normalOpcode = 0;
    qsizetype normalTextOffset = 0;
    qsizetype normalBodyStart = 0;
    qsizetype normalBodyBytes = 0;
};

void reportHeaderCandidate(FILE *output, quint16 opcode, qsizetype bodyBytes, qsizetype markerOffset,
                           qsizetype trailerBytes, QByteArrayView beforeMarker, qsizetype markerBytes)
{
    const bool lengthBeforeMarker = beforeMarker.size() >= 2 &&
        qFromLittleEndian<quint16>(beforeMarker.data() + beforeMarker.size() - 2) == markerBytes;
    std::fprintf(output, "header_candidate opcode=0x%04x body_bytes=%lld marker_offset=%lld trailer_bytes=%lld "
                         "marker_size_prefix=%d\n", static_cast<unsigned int>(opcode), static_cast<long long>(bodyBytes),
                         static_cast<long long>(markerOffset), static_cast<long long>(trailerBytes), lengthBeforeMarker);
}

Result inspectMarker(const QByteArray &bytes, const QString &marker, FILE *output)
{
    Result result;
    const QByteArray needle = marker.toUtf8();
    const auto protocol = cact::verifiedPacketChatProtocol();
    qsizetype cursor = 0;
    int reportedHeaders = 0;
    while (cursor < bytes.size() && result.markers < 16) {
        const auto offset = bytes.indexOf(needle, cursor);
        if (offset < 0) {
            break;
        }
        ++result.markers;
        cursor = offset + needle.size();
        // The existing candidate decoder validates field lengths and UTF-8.
        // An exact marker at the end of a candidate frame is the only probe input it sees.
        const auto first = std::max<qsizetype>(0, offset - NameSearchBytes - 4 - cact::StreamDecoder::HeaderBytes);
        const auto last = offset - cact::StreamDecoder::HeaderBytes;
        for (auto start = first; start <= last; ++start) {
            const auto *header = bytes.constData() + start;
            const auto opcode = qFromLittleEndian<quint16>(header);
            const qsizetype bodyBytes = qFromLittleEndian<quint32>(header + 2);
            const auto bodyStart = start + cact::StreamDecoder::HeaderBytes;
            const auto end = bodyStart + bodyBytes;
            if (opcode == 0 || end < cursor || end > bytes.size() || end - cursor > MaxMarkerTrailerBytes) {
                continue;
            }
            if (output && reportedHeaders < 16) {
                reportHeaderCandidate(output, opcode, bodyBytes, offset - bodyStart, end - cursor,
                                      QByteArrayView(bytes).sliced(bodyStart, offset - bodyStart), needle.size());
                ++reportedHeaders;
            }
            if (end != cursor) {
                continue;
            }
            // Match the whole decoded field, not a substring of a longer message.
            const auto decoded = protocol.opcodes.decode(opcode, QByteArrayView(bytes).sliced(bodyStart, bodyBytes));
            const auto *event = std::get_if<cact::ChatEvent>(&decoded);
            if (!event || event->message != marker || event->kind != cact::MessageKind::Chat) {
                continue;
            }
            if (event->channel == cact::ChatChannel::Normal && event->origin == cact::MessageOrigin::Unverified) {
                ++result.normalCandidates;
                result.normalOpcode = opcode;
                result.normalTextOffset = offset - bodyStart;
                result.normalBodyStart = bodyStart;
                result.normalBodyBytes = bodyBytes;
            } else if (opcode == cact::NamedChatCandidateOpcode) {
                ++result.chatCandidates;
                result.namedCandidates += !event->sender.isEmpty();
            }
        }
    }
    return result;
}

int readProbe(pcap_t &capture, const Endpoint &server, const Endpoint &client, const QString &marker, bool forward,
              bool normalTest)
{
    const int linkType = pcap_datalink(&capture);
    if ((linkType != DLT_EN10MB && linkType != DLT_RAW) || pcap_snapshot(&capture) > MaxSnapshotBytes) {
        return fail("Use a routed Ethernet or raw IPv4 capture with a snapshot of at most 65535 bytes.");
    }
    if (normalTest) {
        std::fputs("受信準備完了。一般チャットにテスト文を1回だけ送ってください。\n", stderr);
        std::fflush(stderr);
    }
    cact::TcpReassembler tcp(normalTest ? cact::TcpReassembler::IdlePolicy::Keep
                                        : cact::TcpReassembler::IdlePolicy::Expire);
    QByteArray observed;
    int selected = 0;
    bool interrupted = false;
    for (int count = 0; count < MaxPackets; ++count) {
        pcap_pkthdr *header = nullptr;
        const unsigned char *data = nullptr;
        const auto read = pcap_next_ex(&capture, &header, &data);
        if (read == PCAP_ERROR_BREAK) {
            break;
        }
        if (read != 1) {
            if (normalTest && !observed.isEmpty()) {
                interrupted = true;
                break;
            }
            return fail("Packet probe could not read the local stream.");
        }
        const QByteArrayView packet(reinterpret_cast<const char *>(data), header->caplen);
        const auto payload = selectedPayload(packet, linkType, server, client);
        if (!payload) {
            continue;
        }
        ++selected;
        const auto now = cact::TcpReassembler::Clock::now();
        if (!tcp.isActive()) {
            // This is the beginning of the observation, which can start mid-connection.
            tcp.start(ProbeConnection, payload->sequence, now);
        }
        bool exhausted = false;
        const auto issue = tcp.feed({ProbeConnection, payload->sequence, payload->bytes}, now,
                                    [&](QByteArrayView contiguous) {
            if (contiguous.size() > MaxStreamBytes - observed.size()) {
                exhausted = true;
                return;
            }
            observed.append(contiguous.data(), contiguous.size());
        });
        if (issue || exhausted) {
            if (normalTest && !observed.isEmpty()) {
                interrupted = true;
                break;
            }
            return fail("Packet probe stopped at a TCP reconstruction or byte limit.");
        }
    }
    FILE *diagnostics = forward ? stderr : stdout;
    const auto result = inspectMarker(observed, marker, normalTest ? nullptr : diagnostics);
    if (normalTest) {
        QJsonObject report{
            {QStringLiteral("selected_packets"), selected},
            {QStringLiteral("marker_occurrences"), result.markers},
            {QStringLiteral("normal_candidates"), result.normalCandidates},
        };
        if (result.markers == 1 && result.normalCandidates == 1 && result.chatCandidates == 0) {
            report.insert(QStringLiteral("opcode"), QStringLiteral("0x%1").arg(result.normalOpcode, 4, 16, QChar('0')));
            report.insert(QStringLiteral("body_text_offset"), static_cast<qint64>(result.normalTextOffset));
            report.insert(QStringLiteral("trailer_bytes"), 0);
            report.insert(QStringLiteral("sender_verified"), false);
            if (result.normalOpcode == cact::NormalChatCandidateOpcode) {
                cact::NormalFrameLog log;
                log.record(QByteArrayView(observed).sliced(result.normalBodyStart, result.normalBodyBytes), true);
            }
        }
        const auto line = QJsonDocument(report).toJson(QJsonDocument::Compact);
        if (std::printf("%s\n", line.constData()) < 0) {
            return 1;
        }
        return interrupted ? 2 : 0;
    }
    std::fprintf(diagnostics, "selected_packets=%d marker_occurrences=%d chat_candidates=%d candidates_with_sender=%d\n",
                 selected, result.markers, result.chatCandidates, result.namedCandidates);
    if (forward && result.markers == 1 && result.chatCandidates + result.normalCandidates == 1) {
        // The player explicitly supplies this one public test message. The probe does not classify other messages.
        const QJsonObject entry{
            {QStringLiteral("channel"), QStringLiteral("normal")},
            {QStringLiteral("sender"), QStringLiteral("")},
            {QStringLiteral("message"), marker},
        };
        auto record = QJsonDocument(entry).toJson(QJsonDocument::Compact);
        record.append('\n');
        if (std::fwrite(record.constData(), 1, record.size(), stdout) != static_cast<std::size_t>(record.size()) ||
            std::fflush(stdout) != 0) {
            return fail("Could not forward the confirmed test marker to the local pipe.");
        }
    }
    return 0;
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.addHelpOption();
    const QCommandLineOption forwardOption(QStringLiteral("forward-marker"),
                                           QStringLiteral("Forward one exact test marker to the local overlay pipe."));
    parser.addOption(forwardOption);
    const QCommandLineOption normalOption(QStringLiteral("normal-test"),
                                          QStringLiteral("Report only general chat test counts and matched layout."));
    parser.addOption(normalOption);
    parser.addPositionalArgument(QStringLiteral("server-ip"), QStringLiteral("Source IPv4 address."));
    parser.addPositionalArgument(QStringLiteral("server-port"), QStringLiteral("Source TCP port."));
    parser.addPositionalArgument(QStringLiteral("client-ip"), QStringLiteral("Destination IPv4 address."));
    parser.addPositionalArgument(QStringLiteral("client-port"), QStringLiteral("Destination TCP port."));
    parser.addPositionalArgument(QStringLiteral("marker"), QStringLiteral("Exact synthetic text sent in public chat."));
    parser.process(app);
    const auto arguments = parser.positionalArguments();
    if (arguments.size() != 5) {
        parser.showHelp(1);
    }
    const auto server = endpoint(arguments[0], arguments[1]);
    const auto client = endpoint(arguments[2], arguments[3]);
    const auto &marker = arguments[4];
    struct stat input {};
    struct stat output {};
    const struct rlimit noCore {0, 0};
    if (geteuid() == 0 || !server || !client || marker.size() < 12 || marker.size() > 96 ||
        fstat(STDIN_FILENO, &input) != 0 || !S_ISFIFO(input.st_mode) || setrlimit(RLIMIT_CORE, &noCore) != 0) {
        return fail("Run unprivileged with a valid flow, a synthetic marker and a packet pipe.");
    }
    const bool forward = parser.isSet(forwardOption);
    const bool normalTest = parser.isSet(normalOption);
    if (forward && normalTest) {
        return fail("The general chat diagnostic cannot forward messages.");
    }
    if (forward && (fstat(STDOUT_FILENO, &output) != 0 || !S_ISFIFO(output.st_mode))) {
        return fail("Forwarding the test marker requires output to a pipe.");
    }
    alarm(30);
    std::array<char, PCAP_ERRBUF_SIZE> error {};
    const std::unique_ptr<pcap_t, decltype(&pcap_close)> capture(pcap_fopen_offline(stdin, error.data()), pcap_close);
    if (!capture) {
        return fail("Packet probe could not open the input pipe.");
    }
    return readProbe(*capture, *server, *client, marker, forward, normalTest);
}
