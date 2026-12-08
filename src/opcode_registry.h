#pragma once

#include "chat_event.h"

#include <QByteArrayView>

#include <array>
#include <variant>

namespace cact {

enum class DecodeIssue {
    UnknownOpcode,
    BodyTooLarge,
    InvalidNameLength,
    InvalidMessageLength,
    TrailingBytes,
    InvalidUtf8,
    TruncatedFrame,
};

class OpcodeRegistry {
public:
    static constexpr std::size_t MaxDecoders = 16;
    using Result = std::variant<ChatEvent, DecodeIssue>;
    using BodyDecoder = Result (*)(QByteArrayView);

    [[nodiscard]] bool registerDecoder(quint16 opcode, BodyDecoder decoder);
    [[nodiscard]] Result decode(quint16 opcode, QByteArrayView body) const;

private:
    struct Entry {
        quint16 opcode = 0;
        BodyDecoder decoder = nullptr;
    };

    [[nodiscard]] BodyDecoder find(quint16 opcode) const;

    std::array<Entry, MaxDecoders> entries_{};
    std::size_t size_ = 0;
};

[[nodiscard]] OpcodeRegistry candidateOpcodes();

} // namespace cact
