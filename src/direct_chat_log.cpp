#include "direct_chat_log.h"

#include "decoder.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QtEndian>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace cact {
namespace {

constexpr auto OwnerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
constexpr QByteArrayView WhisperTest("CACT-W-TEST");
constexpr QByteArrayView MiniTest("CACT-M-TEST");
static_assert(WhisperTest.size() == MiniTest.size());
constexpr qsizetype TestBytes = WhisperTest.size();
constexpr qsizetype MaxBeforeTest = 256 + 4; // sender limit plus two length fields
constexpr qsizetype MaxAfterTest = 32;       // includes an optional /Mini
constexpr int MaxObservationsPerInput = 16;

struct TestFrame {
    int candidates = 0;
    quint16 opcode = 0;
    qsizetype bodyStart = 0;
    qsizetype bodyBytes = 0;
};

// Only inspect headers near a fixed test. Include incomplete candidates in
// the count so that TCP segmentation cannot turn ambiguity into a match.
TestFrame findTestFrame(QByteArrayView buffered, qsizetype position)
{
    TestFrame result;
    const auto firstBody = qMax(StreamDecoder::HeaderBytes, position - MaxBeforeTest);
    for (auto body = firstBody; body <= position; ++body) {
        const auto *header = buffered.data() + body - StreamDecoder::HeaderBytes;
        const auto opcode = qFromLittleEndian<quint16>(header);
        const auto size = qFromLittleEndian<quint32>(header + sizeof(quint16));
        const auto minimum = position - body + TestBytes;
        if (opcode == 0 || size < minimum || size > minimum + MaxAfterTest) {
            continue;
        }
        ++result.candidates;
        result.opcode = opcode;
        result.bodyStart = body;
        result.bodyBytes = size;
    }
    return result;
}

// Store structural comparisons only. A matching length is not proof of the
// message type, and no value from the putative text/sender fields is logged.
void addTestLayout(QJsonObject &row, QByteArrayView body, qsizetype position)
{
    const auto after = body.sliced(position + TestBytes);
    const qsizetype suffixBytes = after.startsWith("/Mini") ? 5 : after.startsWith(" /Mini") ? 6 : 0;
    QString length = QStringLiteral("missing");
    if (position >= 2) {
        const auto bytes = qFromLittleEndian<quint16>(body.data() + position - 2);
        length = bytes == TestBytes ? QStringLiteral("test") :
            suffixBytes && bytes == TestBytes + suffixBytes ? QStringLiteral("test_with_mini") :
            QStringLiteral("other");
    }
    row.insert(QStringLiteral("body_bytes"), qint64(body.size()));
    row.insert(QStringLiteral("before_test_bytes"), qint64(position));
    row.insert(QStringLiteral("after_test_bytes"), qint64(after.size()));
    row.insert(QStringLiteral("length_prefix"), length);
    row.insert(QStringLiteral("mini_suffix"), suffixBytes != 0);
    row.insert(QStringLiteral("trailer_bytes"), qint64(after.size() - suffixBytes));
}

QString testLabel(QByteArrayView data)
{
    if (data.size() < WhisperTest.size() || !data.contains("CACT-")) {
        return {};
    }
    const bool whisper = data.contains(WhisperTest);
    const bool mini = data.contains(MiniTest);
    if (whisper && mini) {
        return QStringLiteral("ambiguous");
    }
    return whisper ? QStringLiteral("whisper") : mini ? QStringLiteral("mini") : QString{};
}

QString channelName(ChatChannel channel)
{
    switch (channel) {
    case ChatChannel::Whisper: return QStringLiteral("whisper");
    case ChatChannel::Private: return QStringLiteral("private");
    case ChatChannel::Unknown: return QStringLiteral("unknown");
    case ChatChannel::Normal: return QStringLiteral("normal");
    case ChatChannel::World: return QStringLiteral("world");
    case ChatChannel::Party: return QStringLiteral("party");
    case ChatChannel::Shout: return QStringLiteral("shout");
    case ChatChannel::Guild: return QStringLiteral("guild");
    default: return QStringLiteral("other");
    }
}

QString reason(DecodeIssue issue)
{
    switch (issue) {
    case DecodeIssue::UnknownOpcode: return QStringLiteral("unknown_opcode");
    case DecodeIssue::BodyTooLarge: return QStringLiteral("body_too_large");
    case DecodeIssue::InvalidNameLength: return QStringLiteral("name_length");
    case DecodeIssue::InvalidMessageLength: return QStringLiteral("message_length");
    case DecodeIssue::TrailingBytes: return QStringLiteral("trailing_bytes");
    case DecodeIssue::InvalidUtf8: return QStringLiteral("invalid_utf8");
    case DecodeIssue::TruncatedFrame: return QStringLiteral("truncated");
    case DecodeIssue::InvalidChatText: return QStringLiteral("invalid_text");
    case DecodeIssue::UnverifiedChatLayout: return QStringLiteral("unverified_layout");
    }
    return QStringLiteral("other");
}

QString handoffName(DirectChatLog::Handoff result)
{
    using Handoff = DirectChatLog::Handoff;
    switch (result) {
    case Handoff::LineReady: return QStringLiteral("line_ready");
    case Handoff::LostSync: return QStringLiteral("lost_sync");
    case Handoff::UnverifiedSpeaker: return QStringLiteral("unverified_speaker");
    case Handoff::Origin: return QStringLiteral("unverified_origin");
    case Handoff::Channel: return QStringLiteral("unmapped_channel");
    case Handoff::Kind: return QStringLiteral("unsupported_kind");
    case Handoff::Text: return QStringLiteral("invalid_text");
    case Handoff::LineSize: return QStringLiteral("line_too_large");
    }
    return QStringLiteral("other");
}

} // namespace

DirectChatLog::DirectChatLog()
{
    const auto directory = qEnvironmentVariable("CACT_DIRECT_LOG_DIR");
    if (directory.isEmpty() || !QDir::isAbsolutePath(directory)) {
        return;
    }
    const QFileInfo info(directory);
    if (!info.isDir() || info.isSymLink()) {
        return;
    }
#ifdef Q_OS_UNIX
    if (info.ownerId() != geteuid() || (info.permissions() & (QFileDevice::WriteGroup | QFileDevice::WriteOther))) {
        return;
    }
#endif
    file_.setFileName(QDir(directory).filePath(QStringLiteral("direct-chat.jsonl")));
    if (open()) {
        write({{"event", "start"}, {"schema", 2}});
    }
}

DirectChatLog::~DirectChatLog()
{
    if (enabled() && inputs_) {
        summary();
    }
}

bool DirectChatLog::open()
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

bool DirectChatLog::rotate()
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

void DirectChatLog::write(QJsonObject row)
{
    if (!enabled()) {
        return;
    }
    const auto now = QDateTime::currentDateTime();
    row.insert(QStringLiteral("time"), now.toOffsetFromUtc(now.offsetFromUtc()).toString(Qt::ISODateWithMs));
    const auto line = QJsonDocument(row).toJson(QJsonDocument::Compact) + '\n';
    if (file_.size() + line.size() > MaxBytes && !rotate()) {
        return;
    }
    if (file_.write(line) != line.size() || !file_.flush()) {
        file_.close();
    }
}

void DirectChatLog::waiting(QByteArrayView buffered, qsizetype appended)
{
    if (!enabled() || appended <= 0 || appended > buffered.size()) {
        return;
    }
    // Reuse the synchronization buffer. Revisit an old marker only when
    // the newly appended bytes can complete its previously missing tail.
    const auto previous = buffered.size() - appended;
    auto cursor = qMax<qsizetype>(0, previous - TestBytes - MaxAfterTest + 1);
    int observations = 0;
    while (observations < MaxObservationsPerInput) {
        const auto position = buffered.indexOf("CACT-", cursor);
        if (position < 0 || buffered.size() - position < TestBytes) {
            break;
        }
        cursor = position + 5;
        const auto marker = buffered.sliced(position, TestBytes);
        if (marker != WhisperTest && marker != MiniTest) {
            continue;
        }
        cursor = position + TestBytes;
        const auto frame = findTestFrame(buffered, position);
        const auto end = frame.bodyStart + frame.bodyBytes;
        const bool update = cursor <= previous;
        if (update && (frame.candidates != 1 || end <= previous || end > buffered.size())) {
            continue;
        }
        QJsonObject row{{"event", update ? "before_sync_layout" : "before_sync"},
                        {"test", marker == WhisperTest ? "whisper" : "mini"},
                        {"candidates", frame.candidates}};
        if (frame.candidates == 0) {
            row.insert("status", "no_header");
        } else if (frame.candidates > 1) {
            row.insert("status", "ambiguous");
        } else if (end > buffered.size()) {
            row.insert("status", "pending");
        } else {
            const auto body = buffered.sliced(frame.bodyStart, frame.bodyBytes);
            cursor = end;
            if (body.count(WhisperTest) + body.count(MiniTest) != 1) {
                row.insert("test", "ambiguous");
                row.insert("status", "ambiguous");
            } else {
                row.insert("status", "candidate");
                row.insert("opcode", QStringLiteral("0x%1").arg(frame.opcode, 4, 16, QLatin1Char('0')));
                addTestLayout(row, body, position - frame.bodyStart);
            }
        }
        write(row);
        ++observations;
    }
}

void DirectChatLog::addTest(QJsonObject &row, const QString &label)
{
    if (!label.isEmpty()) {
        row.insert(QStringLiteral("test"), label);
        whisperTests_ += label == QLatin1StringView("whisper");
        miniTests_ += label == QLatin1StringView("mini");
    }
}

void DirectChatLog::decoded(const ChatEvent &event, Handoff result)
{
    if (!enabled()) {
        return;
    }
    ++decoded_;
    ready_ += result == Handoff::LineReady;
    const bool whisper = event.channel == ChatChannel::Whisper;
    const bool personal = event.channel == ChatChannel::Private;
    const bool suffix = event.isReceivedMiniChat() || QStringView(event.message).trimmed().endsWith(u"/Mini");
    whisper_ += whisper;
    private_ += personal;
    miniSuffix_ += suffix;
    const auto label = event.message.contains(QLatin1StringView("CACT-")) ? testLabel(event.message.toUtf8()) : QString{};
    if (!whisper && !personal && !suffix && label.isEmpty()) {
        return;
    }
    QJsonObject row{{"event", "decoded"}, {"channel", channelName(event.channel)},
                    {"sender_present", !event.sender.isEmpty()}, {"mini_suffix", suffix},
                    {"handoff", handoffName(result)}};
    if (!event.directRecipient.isEmpty()) {
        row.insert(QStringLiteral("sent_echo"), true);
    }
    addTest(row, label);
    write(row);
}

void DirectChatLog::rejected(quint16 opcode, ChatChannel candidate, QByteArrayView body, DecodeIssue issue)
{
    if (!enabled()) {
        return;
    }
    if (issue == DecodeIssue::UnknownOpcode) {
        ++unknown_;
    } else {
        ++rejected_;
    }
    const auto label = testLabel(body);
    // Unknown types include unrelated game traffic. Only describe a specific
    // unknown frame if it contains one of the two fixed synthetic test markers.
    if (label.isEmpty() && candidate != ChatChannel::Whisper && candidate != ChatChannel::Private) {
        return;
    }
    QJsonObject row{{"event", "rejected"}, {"candidate", channelName(candidate)}, {"reason", reason(issue)},
                    {"opcode", QStringLiteral("0x%1").arg(opcode, 4, 16, QLatin1Char('0'))}};
    addTest(row, label);
    if (!label.isEmpty() && label != QLatin1StringView("ambiguous")) {
        const auto marker = label == QLatin1StringView("whisper") ? WhisperTest : MiniTest;
        const auto offset = body.indexOf(marker);
        if (body.lastIndexOf(marker) == offset) {
            addTestLayout(row, body, offset);
        }
    }
    write(row);
}

void DirectChatLog::activity(bool synchronized, bool transportIssue)
{
    if (!enabled()) {
        return;
    }
    ++inputs_;
    transportIssues_ += transportIssue;
    const auto now = std::chrono::steady_clock::now();
    if (synchronized != synchronized_ || transportIssue || now >= nextSummary_) {
        synchronized_ = synchronized;
        summary();
        nextSummary_ = now + std::chrono::seconds(10);
    }
}

void DirectChatLog::summary()
{
    write({{"event", "totals"}, {"synchronized", synchronized_}, {"inputs", inputs_},
           {"decoded", decoded_}, {"line_ready", ready_}, {"unknown", unknown_}, {"rejected", rejected_},
           {"whisper", whisper_}, {"private", private_}, {"mini_suffix", miniSuffix_},
           {"whisper_tests", whisperTests_}, {"mini_tests", miniTests_},
           {"transport_issues", transportIssues_}});
}

} // namespace cact
