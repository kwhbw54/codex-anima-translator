#pragma once

#include "chat_event.h"
#include "translation_backend.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

namespace cact::fixture {

QByteArray header(quint16 opcode, quint32 bodyBytes);
QByteArray frame(quint16 opcode, QByteArrayView body);
QByteArray chatFrame(QByteArrayView sender, QByteArrayView message);
QByteArray incomingWhisperFrame(QByteArrayView sender, QByteArrayView message);
QByteArray sentWhisperFrame(QByteArrayView recipient, QByteArrayView message, char trailer = '\0');

struct DemoFrame {
    QByteArray bytes;
    TranslationLanguage language;
    ChatChannel channel;
    MessageKind kind;
};

inline constexpr int DemoEntryCount = 36;
DemoFrame demoFrame(int index);
[[nodiscard]] QString demoTranslation(const TranslationRequest &request);

} // namespace cact::fixture
