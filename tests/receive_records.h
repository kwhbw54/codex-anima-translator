#pragma once

#include <QByteArray>
#include <QtEndian>

enum class ReceiveRecord : quint8 { Start = 1, Segment = 2, End = 3 };

inline QByteArray receiveRecord(ReceiveRecord kind, quint64 connection, quint32 sequence = 0,
                                QByteArrayView payload = {})
{
    QByteArray record(24, '\0');
    record.replace(0, 4, "CACT");
    record[4] = 1;
    record[5] = static_cast<char>(kind);
    qToLittleEndian(connection, record.data() + 8);
    qToLittleEndian(sequence, record.data() + 16);
    qToLittleEndian(static_cast<quint32>(payload.size()), record.data() + 20);
    record.append(payload);
    return record;
}
