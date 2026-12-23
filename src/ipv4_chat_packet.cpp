#include "ipv4_chat_packet.h"

#include <QtEndian>

namespace cact {
namespace {

std::optional<qsizetype> ipv4Offset(QByteArrayView packet, PacketLink link)
{
    if (link == PacketLink::RawIpv4) {
        return 0;
    }
    if (packet.size() < 14) {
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

} // namespace

std::optional<CapturedTcpSegment> selectedInboundSegment(QByteArrayView packet, PacketLink link,
                                                         const Ipv4Endpoint &server, const Ipv4Endpoint &client)
{
    const auto ipOffset = ipv4Offset(packet, link);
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
        tcpHeaderBytes < 20 || tcpHeaderBytes > tcp.size()) {
        return std::nullopt;
    }
    const auto flags = static_cast<quint8>(tcp[13]);
    const bool syn = (flags & 0x02) != 0;
    const quint32 sequence = qFromBigEndian<quint32>(tcp.data() + 4);
    return CapturedTcpSegment{sequence + (syn ? 1u : 0u), tcp.sliced(tcpHeaderBytes),
                              syn, (flags & 0x01) != 0, (flags & 0x04) != 0};
}

} // namespace cact
