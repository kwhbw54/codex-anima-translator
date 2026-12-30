#include "synthetic_chat.h"

#include <QtEndian>

#include <array>
#include <limits>
#include <stdexcept>

namespace cact::fixture {
namespace {

struct DemoLine {
    TranslationLanguage language;
    const char *sender;
    const char *message;
    const char *translation;
};

constexpr std::array DemoLines = {
    DemoLine{TranslationLanguage::English, "Synthetic EN", "The group is ready to leave at the next bell.",
             "次の鐘が鳴ったら出発できます。"},
    DemoLine{TranslationLanguage::Korean, "샘플 한국어", "준비되면 광장에서 만나요.",
             "準備ができたら広場で会いましょう。"},
    DemoLine{TranslationLanguage::Japanese, "合成サンプル", "休憩のあとでまた集まりましょう。",
             "休憩のあとでまた集まりましょう。"},
};

constexpr std::array DemoChannels{
    ChatChannel::Unknown, ChatChannel::Normal, ChatChannel::Shout, ChatChannel::World,
    ChatChannel::Party, ChatChannel::Guild, ChatChannel::Whisper, ChatChannel::Private,
    ChatChannel::Anima, ChatChannel::System, ChatChannel::Announcement,
};

void appendField(QByteArray &body, QByteArrayView field)
{
    if (field.size() > std::numeric_limits<quint16>::max()) {
        throw std::length_error("Synthetic chat field is too large");
    }
    char length[sizeof(quint16)];
    qToLittleEndian(static_cast<quint16>(field.size()), length);
    body.append(length, sizeof(length));
    body.append(field);
}

} // namespace

QByteArray header(quint16 opcode, quint32 bodyBytes)
{
    char bytes[6];
    qToLittleEndian(opcode, bytes);
    qToLittleEndian(bodyBytes, bytes + sizeof(opcode));
    return QByteArray(bytes, sizeof(bytes));
}

QByteArray frame(quint16 opcode, QByteArrayView body)
{
    if (static_cast<quint64>(body.size()) > std::numeric_limits<quint32>::max()) {
        throw std::length_error("Synthetic frame body is too large");
    }
    auto bytes = header(opcode, static_cast<quint32>(body.size()));
    bytes.append(body);
    return bytes;
}

QByteArray chatFrame(QByteArrayView sender, QByteArrayView message)
{
    QByteArray body;
    appendField(body, sender);
    appendField(body, message);
    return frame(0x0277, body);
}

QByteArray incomingWhisperFrame(QByteArrayView sender, QByteArrayView message)
{
    QByteArray body;
    appendField(body, sender);
    appendField(body, message);
    return frame(0x00b0, body);
}

QByteArray sentWhisperFrame(QByteArrayView recipient, QByteArrayView message, char trailer)
{
    QByteArray body;
    appendField(body, recipient);
    appendField(body, message);
    body.append(trailer);
    return frame(0x00b1, body);
}

DemoFrame demoFrame(int index)
{
    Q_ASSERT(index >= 0 && index < DemoEntryCount);
    const auto sample = static_cast<std::size_t>(index);
    const auto &line = DemoLines[sample % DemoLines.size()];
    const auto channel = DemoChannels[sample % DemoChannels.size()];
    auto kind = MessageKind::Chat;
    if (channel == ChatChannel::System) {
        kind = MessageKind::Notification;
    } else if (channel == ChatChannel::Announcement) {
        kind = MessageKind::Announcement;
    }
    const auto sender = QStringLiteral("%1 %2").arg(QString::fromUtf8(line.sender)).arg(index + 1);
    return {chatFrame(sender.toUtf8(), line.message), line.language, channel, kind};
}

QString demoTranslation(const TranslationRequest &request)
{
    if (request.target == TranslationLanguage::Japanese) {
        for (const auto &line : DemoLines) {
            if (request.source == line.language && request.text == QString::fromUtf8(line.message)) {
                return QString::fromUtf8(line.translation);
            }
        }
    }
    return {};
}

} // namespace cact::fixture
