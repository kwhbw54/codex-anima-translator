#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

namespace cact::fixture {

QByteArray header(quint16 opcode, quint32 bodyBytes);
QByteArray frame(quint16 opcode, QByteArrayView body);
QByteArray chatFrame(QByteArrayView sender, QByteArrayView message);

struct DemoFrame {
    QByteArray bytes;
    QString translation;
};

inline constexpr int DemoEntryCount = 36;
DemoFrame demoFrame(int index);

} // namespace cact::fixture
