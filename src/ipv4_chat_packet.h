#pragma once

#include "packet_chat.h"

namespace cact {

struct Ipv4Endpoint {
    quint32 address;
    quint16 port;
    bool operator==(const Ipv4Endpoint &) const = default;
};

enum class PacketLink { Ethernet, RawIpv4 };

[[nodiscard]] std::optional<CapturedTcpSegment> selectedInboundSegment(
    QByteArrayView packet, PacketLink link, const Ipv4Endpoint &server, const Ipv4Endpoint &client);

} // namespace cact
