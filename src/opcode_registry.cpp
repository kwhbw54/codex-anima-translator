#include "opcode_registry.h"

#include <QtEndian>

namespace cact {
namespace {

constexpr quint16 ChatOpcodeCandidate = 0x0277;
constexpr qsizetype FieldLengthBytes = sizeof(quint16);

OpcodeRegistry::Result decodeChatCandidate(QByteArrayView body)
{
    if (body.size() < FieldLengthBytes) {
        return DecodeIssue::InvalidNameLength;
    }
    const qsizetype nameBytes = qFromLittleEndian<quint16>(body.data());
    body = body.sliced(FieldLengthBytes);
    if (nameBytes > body.size()) {
        return DecodeIssue::InvalidNameLength;
    }

    const auto name = body.first(nameBytes);
    body = body.sliced(nameBytes);
    if (body.size() < FieldLengthBytes) {
        return DecodeIssue::InvalidMessageLength;
    }
    const qsizetype messageBytes = qFromLittleEndian<quint16>(body.data());
    const auto message = body.sliced(FieldLengthBytes);
    if (messageBytes > message.size()) {
        return DecodeIssue::InvalidMessageLength;
    }
    if (messageBytes < message.size()) {
        return DecodeIssue::TrailingBytes;
    }
    if (!name.isValidUtf8() || !message.isValidUtf8()) {
        return DecodeIssue::InvalidUtf8;
    }

    return ChatEvent{QString::fromUtf8(name), QString::fromUtf8(message),
                     ChatChannel::Unknown, MessageKind::Chat, MessageOrigin::Unverified};
}

} // namespace

bool OpcodeRegistry::registerDecoder(quint16 opcode, BodyDecoder decoder)
{
    if (!decoder || size_ == MaxDecoders || find(opcode)) {
        return false;
    }
    entries_[size_++] = {opcode, decoder};
    return true;
}

OpcodeRegistry::Result OpcodeRegistry::decode(quint16 opcode, QByteArrayView body) const
{
    if (const auto decoder = find(opcode)) {
        return decoder(body);
    }
    return DecodeIssue::UnknownOpcode;
}

OpcodeRegistry::BodyDecoder OpcodeRegistry::find(quint16 opcode) const
{
    for (std::size_t i = 0; i < size_; ++i) {
        if (entries_[i].opcode == opcode) {
            return entries_[i].decoder;
        }
    }
    return nullptr;
}

OpcodeRegistry candidateOpcodes()
{
    OpcodeRegistry registry;
    const bool registered = registry.registerDecoder(ChatOpcodeCandidate, decodeChatCandidate);
    Q_ASSERT(registered);
    Q_UNUSED(registered);
    return registry;
}

} // namespace cact
