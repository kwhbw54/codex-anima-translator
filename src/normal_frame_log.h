#pragma once

#include <QByteArrayView>
#include <QFile>
#include <QHash>

namespace cact {

// Opt-in diagnostics for one receive stream. The four opaque bytes never
// leave memory. Group numbers have no meaning outside the current session.
class NormalFrameLog {
public:
    static constexpr qint64 MaxBytes = 1024 * 1024;
    NormalFrameLog();
    void resetGroups();
    void record(QByteArrayView body, bool decoded);

private:
    bool open();
    bool rotate();
    QFile file_;
    QString session_;
    QHash<quint32, int> groups_;
    qint64 sequence_ = 0;
};

} // namespace cact
