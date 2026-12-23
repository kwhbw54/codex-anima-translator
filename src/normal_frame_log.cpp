#include "normal_frame_log.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>
#include <QtEndian>

#include <algorithm>

namespace cact {
namespace {

constexpr int MaxGroups = 4096;
constexpr auto OwnerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner;

bool hasTestFormat(QByteArrayView text)
{
    constexpr QByteArrayView prefix("CACT normal ");
    return text.size() == prefix.size() + 8 && text.startsWith(prefix) &&
        std::all_of(text.begin() + prefix.size(), text.end(), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        });
}

} // namespace

NormalFrameLog::NormalFrameLog()
{
    const auto directory = qEnvironmentVariable("CACT_001F_LOG_DIR");
    if (directory.isEmpty() || !QDir::isAbsolutePath(directory)) {
        return;
    }
    const QFileInfo info(directory);
    if (!info.isDir() || info.isSymLink()) {
        return;
    }
    file_.setFileName(QDir(directory).filePath(QStringLiteral("normal-001f.jsonl")));
    if (open()) {
        resetGroups();
    }
}

bool NormalFrameLog::open()
{
    const QFileInfo info(file_);
    if (info.isSymLink() || (info.exists() && !info.isFile()) ||
        !file_.open(QIODevice::WriteOnly | QIODevice::Append, OwnerOnly)) {
        return false;
    }
    if (!file_.setPermissions(OwnerOnly)) {
        file_.close();
        return false;
    }
    return true;
}

bool NormalFrameLog::rotate()
{
    file_.close();
    const auto path = file_.fileName();
    const auto previous = path + QStringLiteral(".1");
    const QFileInfo archive(previous);
    if (archive.isSymLink() || (archive.exists() && (!archive.isFile() || !QFile::remove(previous)))) {
        return false;
    }
    return QFile::rename(path, previous) && open();
}

void NormalFrameLog::resetGroups()
{
    if (file_.isOpen()) {
        groups_.clear();
        session_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        sequence_ = 0;
    }
}

void NormalFrameLog::record(QByteArrayView body, bool decoded)
{
    if (!file_.isOpen()) {
        return;
    }
    const auto now = QDateTime::currentDateTime();
    QJsonObject entry{
        {QStringLiteral("time"), now.toOffsetFromUtc(now.offsetFromUtc()).toString(Qt::ISODateWithMs)},
        {QStringLiteral("session"), session_},
        {QStringLiteral("sequence"), ++sequence_},
        {QStringLiteral("opcode"), QStringLiteral("0x001F")},
        {QStringLiteral("body_bytes"), static_cast<qint64>(body.size())},
        {QStringLiteral("layout_valid"), decoded},
        {QStringLiteral("speaker"), QStringLiteral("unknown")},
    };
    if (decoded && body.size() >= 6) {
        const auto key = qFromLittleEndian<quint32>(body.data());
        if (!groups_.contains(key) && groups_.size() < MaxGroups) {
            groups_.insert(key, static_cast<int>(groups_.size()) + 1);
        }
        const auto group = groups_.value(key);
        entry.insert(QStringLiteral("prefix_group"), group ? QJsonValue(group) : QJsonValue(QJsonValue::Null));
        entry.insert(QStringLiteral("text_bytes"), static_cast<qint64>(body.size() - 6));
        entry.insert(QStringLiteral("test_format"), hasTestFormat(body.sliced(6)));
    }
    const auto line = QJsonDocument(entry).toJson(QJsonDocument::Compact) + '\n';
    if (file_.size() + line.size() > MaxBytes && !rotate()) {
        return;
    }
    if (file_.write(line) != line.size() || !file_.flush()) {
        file_.close();
    }
}

} // namespace cact
