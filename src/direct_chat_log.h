#pragma once

#include "opcode_registry.h"

#include <QFile>
#include <QJsonObject>

#include <chrono>

namespace cact {

// One opt-in writer per receiver. Never retain text, names or payload bytes.
// The test labels describe the user's test, never a channel assignment.
class DirectChatLog final {
public:
    static constexpr qint64 MaxBytes = 512 * 1024;
    enum class Handoff { LineReady, LostSync, UnverifiedSpeaker, Origin, Channel, Kind, Text, LineSize };

    DirectChatLog();
    ~DirectChatLog();
    [[nodiscard]] bool enabled() const { return file_.isOpen(); }

    void waiting(QByteArrayView buffered, qsizetype appended);
    void decoded(const ChatEvent &event, Handoff result);
    void rejected(quint16 opcode, ChatChannel candidate, QByteArrayView body, DecodeIssue issue);
    void activity(bool synchronized, bool transportIssue);

private:
    bool open();
    bool rotate();
    void write(QJsonObject row);
    void addTest(QJsonObject &row, const QString &label);
    void summary();

    QFile file_;
    std::chrono::steady_clock::time_point nextSummary_{};
    qint64 inputs_ = 0;
    qint64 decoded_ = 0;
    qint64 ready_ = 0;
    qint64 unknown_ = 0;
    qint64 rejected_ = 0;
    qint64 whisper_ = 0;
    qint64 private_ = 0;
    qint64 miniSuffix_ = 0;
    qint64 whisperTests_ = 0;
    qint64 miniTests_ = 0;
    qint64 transportIssues_ = 0;
    bool synchronized_ = false;
};

} // namespace cact
