#include "packet_chat.h"
#include "synthetic_chat.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest/QTest>

namespace {

constexpr auto Directory = "CACT_DIRECT_LOG_DIR";

QByteArray whisper(QByteArrayView text)
{
    // Three UTF-8 bytes reproduce the originally observed text offset of 7.
    return cact::fixture::sentWhisperFrame("ABC", text);
}

QByteArray syncFrames()
{
    return cact::fixture::chatFrame("SyntheticSender", "SyntheticBody").repeated(2);
}

QByteArray deliver(const QByteArray &input)
{
    QByteArray output;
    cact::PacketChatStream stream(cact::verifiedPacketChatProtocol());
    const auto collect = [&](QByteArrayView line) { output.append(line); };
    stream.feed({1, input, false, false, false}, {}, collect);
    stream.feed({1, input, false, false, false}, {}, collect); // retransmission
    return output;
}

QByteArray readLog(const QTemporaryDir &dir)
{
    QFile file(dir.filePath("direct-chat.jsonl"));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

QList<QJsonObject> entries(const QByteArray &file, const QString &event)
{
    QList<QJsonObject> rows;
    for (const auto &line : file.trimmed().split('\n')) {
        const auto object = QJsonDocument::fromJson(line).object();
        if (object.value("event").toString() == event) {
            rows.append(object);
        }
    }
    return rows;
}

} // namespace

class DirectChatLogTest final : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        qunsetenv(Directory);
        qunsetenv("CACT_001F_LOG_DIR");
    }

    void preservesOutputAndRedacts()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto input = syncFrames() + whisper("SensitiveMessage CACT-W-TEST") +
            whisper("CACT-M-TEST/Mini") + whisper("Other/Mini middle") +
            cact::fixture::frame(0x7f01, "SyntheticSender 192.0.2.34 dummy-credential") +
            cact::fixture::frame(0x7f02, "CACT-W-TEST OtherPrivateText");
        const auto baseline = deliver(input);
        QVERIFY(!QFileInfo::exists(dir.filePath("direct-chat.jsonl")));
        QVERIFY(baseline.contains("\"CACT-M-TEST\""));
        QVERIFY(baseline.contains("Other/Mini middle"));
        QCOMPARE(baseline.count('\n'), 5);
        qputenv(Directory, dir.path().toUtf8());
        QCOMPARE(deliver(input), baseline);
        const auto raw = readLog(dir);
        for (const auto *value : {"ABC", "SyntheticSender", "SyntheticBody", "SensitiveMessage",
                                  "OtherPrivateText", "CACT-", "/Mini", "192.0.2.34", "dummy-credential", "7f01"}) {
            QVERIFY(!raw.contains(value));
        }
        for (const auto &line : raw.trimmed().split('\n')) {
            const auto row = QJsonDocument::fromJson(line).object();
            QVERIFY(QDateTime::fromString(row.value("time").toString(), Qt::ISODateWithMs).isValid());
        }
        const auto rows = entries(raw, "decoded");
        QCOMPARE(rows.size(), 3);
        QCOMPARE(rows[0].value("channel").toString(), QStringLiteral("whisper"));
        QCOMPARE(rows[0].value("test").toString(), QStringLiteral("whisper"));
        QCOMPARE(rows[0].value("sender_present"), QJsonValue(false));
        QCOMPARE(rows[1].value("test").toString(), QStringLiteral("mini"));
        QCOMPARE(rows[1].value("channel").toString(), QStringLiteral("private"));
        QCOMPARE(rows[1].value("mini_suffix"), QJsonValue(true));
        QCOMPARE(rows[1].value("handoff").toString(), QStringLiteral("line_ready"));
        QCOMPARE(rows[2].value("mini_suffix"), QJsonValue(false));
        QVERIFY(!rows[2].contains("test"));
        const auto failed = entries(raw, "rejected");
        QCOMPARE(failed.size(), 1);
        QCOMPARE(failed[0].value("reason").toString(), QStringLiteral("unknown_opcode"));
        QCOMPARE(failed[0].value("opcode").toString(), QStringLiteral("0x7f02"));
        QCOMPARE(failed[0].value("test").toString(), QStringLiteral("whisper"));
        QCOMPARE(failed[0].value("before_test_bytes").toInt(-1), 0);
        QCOMPARE(failed[0].value("after_test_bytes").toInt(-1), 17);
        QVERIFY(entries(raw, "before_sync").isEmpty());
        const auto totals = entries(raw, "totals");
        QVERIFY(!totals.isEmpty());
        QCOMPARE(totals.last().value("decoded").toInt(), 5);
        QCOMPARE(totals.last().value("line_ready").toInt(), 5);
        QCOMPARE(totals.last().value("whisper").toInt(), 2);
        QCOMPARE(totals.last().value("private").toInt(), 1);
        QCOMPARE(totals.last().value("unknown").toInt(), 2);
        QCOMPARE(totals.last().value("mini_suffix").toInt(), 1);
        QCOMPARE(totals.last().value("whisper_tests").toInt(), 2);
        QCOMPARE(totals.last().value("mini_tests").toInt(), 1);
#ifndef Q_OS_WIN
        const auto mode = QFileInfo(dir.filePath("direct-chat.jsonl")).permissions();
        QVERIFY(!(mode & (QFileDevice::ReadGroup | QFileDevice::WriteGroup |
                          QFileDevice::ReadOther | QFileDevice::WriteOther)));
#endif
    }

    void failureReasonsDoNotChangeSynchronization()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto bad = cact::fixture::frame(0x00b1, "bad");
        const auto input = syncFrames() + bad + whisper(QByteArray(2, char(0xff))) +
            whisper("Private\nText") + whisper("AfterFailures");
        const auto baseline = deliver(input);
        QVERIFY(baseline.contains("AfterFailures"));
        qputenv(Directory, dir.path().toUtf8());
        QCOMPARE(deliver(input), baseline);
        const auto failed = entries(readLog(dir), "rejected");
        QCOMPARE(failed.size(), 3);
        QCOMPARE(failed[0].value("reason").toString(), QStringLiteral("message_length"));
        QCOMPARE(failed[1].value("reason").toString(), QStringLiteral("invalid_utf8"));
        QCOMPARE(failed[2].value("reason").toString(), QStringLiteral("invalid_text"));
        for (const auto &row : failed) {
            QCOMPARE(row.value("candidate").toString(), QStringLiteral("whisper"));
        }
        const auto result = cact::verifiedPacketChatProtocol().opcodes.decode(0x00b1, "bad");
        QVERIFY(std::holds_alternative<cact::DecodeIssue>(result));
        QCOMPARE(std::get<cact::DecodeIssue>(result), cact::DecodeIssue::UnverifiedChatLayout);
    }

    void markerBeforeSyncSurvivesSplitWithoutPublishing()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv(Directory, dir.path().toUtf8());
        cact::PacketChatStream stream(cact::verifiedPacketChatProtocol());
        int published = 0;
        const auto count = [&](QByteArrayView) { ++published; };
        stream.feed({1, "CACT-M-", false, false, false}, {}, count);
        stream.feed({8, "TEST", false, false, false}, {}, count);
        stream.feed({8, "TEST", false, false, false}, {}, count);
        stream.feed({12, "MorePrivateData", false, false, false}, {}, count);
        QCOMPARE(published, 0);
        QVERIFY(!stream.isSynchronized());
        const auto raw = readLog(dir);
        const auto seen = entries(raw, "before_sync");
        QCOMPARE(seen.size(), 1);
        QCOMPARE(seen[0].value("test").toString(), QStringLiteral("mini"));
        QCOMPARE(seen[0].value("status").toString(), QStringLiteral("no_header"));
        QVERIFY(!seen[0].contains("opcode"));
        QVERIFY(entries(raw, "before_sync_layout").isEmpty());
        QVERIFY(!raw.contains("MorePrivateData"));
        QVERIFY(!raw.contains("CACT-M-"));
    }

    void identifiesBothLayoutsBeforeSync()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto first = whisper("CACT-W-TEST");
        const auto second = cact::fixture::frame(0x7002, whisper("CACT-M-TEST/Mini").sliced(6));
        const auto input = "PrivatePrefix" + first + second;
        QVERIFY(deliver(input).isEmpty());
        QVERIFY(readLog(dir).isEmpty());
        qputenv(Directory, dir.path().toUtf8());
        QVERIFY(deliver(input).isEmpty());
        const auto raw = readLog(dir);
        for (const auto *value : {"PrivatePrefix", "ABC", "CACT-", "/Mini"}) {
            QVERIFY(!raw.contains(value));
        }
        const auto starts = entries(raw, "start");
        QCOMPARE(starts.size(), 1);
        QCOMPARE(starts.first().value("schema").toInt(), 2);
        const auto seen = entries(raw, "before_sync");
        QCOMPARE(seen.size(), 2);
        for (const auto &row : seen) {
            QCOMPARE(row.value("status").toString(), QStringLiteral("candidate"));
            QCOMPARE(row.value("candidates").toInt(), 1);
            QCOMPARE(row.value("before_test_bytes").toInt(-1), 7);
            QCOMPARE(row.value("trailer_bytes").toInt(-1), 1);
        }
        QCOMPARE(seen[0].value("test").toString(), QStringLiteral("whisper"));
        QCOMPARE(seen[0].value("opcode").toString(), QStringLiteral("0x00b1"));
        QCOMPARE(seen[0].value("body_bytes").toInt(-1), 19);
        QCOMPARE(seen[0].value("after_test_bytes").toInt(-1), 1);
        QCOMPARE(seen[0].value("mini_suffix"), QJsonValue(false));
        QCOMPARE(seen[0].value("length_prefix").toString(), QStringLiteral("test"));
        QCOMPARE(seen[1].value("test").toString(), QStringLiteral("mini"));
        QCOMPARE(seen[1].value("opcode").toString(), QStringLiteral("0x7002"));
        QCOMPARE(seen[1].value("body_bytes").toInt(-1), 24);
        QCOMPARE(seen[1].value("after_test_bytes").toInt(-1), 6);
        QCOMPARE(seen[1].value("mini_suffix"), QJsonValue(true));
        QCOMPARE(seen[1].value("length_prefix").toString(), QStringLiteral("test_with_mini"));
        QVERIFY(entries(raw, "before_sync_layout").isEmpty());
        const auto totals = entries(raw, "totals");
        QVERIFY(!totals.isEmpty());
        QCOMPARE(totals.last().value("synchronized"), QJsonValue(false));
        QCOMPARE(totals.last().value("whisper_tests").toInt(-1), 0);
        QCOMPARE(totals.last().value("mini_tests").toInt(-1), 0);
    }

    void waitsForSplitSuffixAndTrailerThenDecodesOnce()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv(Directory, dir.path().toUtf8());
        cact::PacketChatStream stream(cact::verifiedPacketChatProtocol());
        const auto input = whisper("CACT-M-TEST/Mini");
        QByteArray output;
        const auto collect = [&](QByteArrayView line) { output.append(line); };
        for (qsizetype i = 0; i < input.size(); ++i) {
            const auto byte = QByteArrayView(input).sliced(i, 1);
            stream.feed({1u + quint32(i), byte, false, false, false}, {}, collect);
            stream.feed({1u + quint32(i), byte, false, false, false}, {}, collect);
            if (i + 1 < input.size()) {
                QVERIFY(entries(readLog(dir), "before_sync_layout").isEmpty());
            }
        }
        QVERIFY(output.isEmpty());
        QVERIFY(!stream.isSynchronized());
        const auto seen = entries(readLog(dir), "before_sync");
        QCOMPARE(seen.size(), 1);
        QCOMPARE(seen.first().value("status").toString(), QStringLiteral("pending"));
        QVERIFY(!seen.first().contains("opcode"));
        const auto updates = entries(readLog(dir), "before_sync_layout");
        QCOMPARE(updates.size(), 1);
        const auto row = updates.first();
        QCOMPARE(row.value("opcode").toString(), QStringLiteral("0x00b1"));
        QCOMPARE(row.value("test").toString(), QStringLiteral("mini"));
        QCOMPARE(row.value("mini_suffix"), QJsonValue(true));
        QCOMPARE(row.value("length_prefix").toString(), QStringLiteral("test_with_mini"));
        const auto sync = syncFrames();
        stream.feed({1u + quint32(input.size()), sync, false, false, false}, {}, collect);
        QVERIFY(stream.isSynchronized());
        QCOMPARE(output.count("\"CACT-M-TEST\""), 1);
        const auto raw = readLog(dir);
        QCOMPARE(entries(raw, "before_sync_layout").size(), 1);
        QCOMPARE(entries(raw, "decoded").size(), 1);
        const auto totals = entries(raw, "totals");
        QVERIFY(!totals.isEmpty());
        QCOMPARE(totals.last().value("mini_tests").toInt(-1), 1);
    }

    void receivesWhisperAndMiniFromAnEstablishedConnection()
    {
        using cact::fixture::incomingWhisperFrame;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto ordinary = incomingWhisperFrame("SyntheticSender", "CACT-W-TEST");
        const auto mini = incomingWhisperFrame("TestB", "CACT-M-TEST/Mini");
        const auto expected = deliver(ordinary + mini);
        QCOMPARE(expected.count('\n'), 2);
        QVERIFY(!expected.contains("/Mini"));
        qputenv(Directory, dir.path().toUtf8());
        cact::PacketChatStream stream(cact::verifiedPacketChatProtocol());
        QByteArray output;
        const auto collect = [&](QByteArrayView line) { output.append(line); };
        const auto input = "SyntheticPrefix" + ordinary + mini;
        for (qsizetype i = 0; i < input.size(); ++i) {
            const auto byte = QByteArrayView(input).sliced(i, 1);
            stream.feed({1u + quint32(i), byte, false, false, false}, {}, collect);
            stream.feed({1u + quint32(i), byte, false, false, false}, {}, collect);
            if (i + 1 < input.size()) {
                QVERIFY(output.isEmpty());
            }
        }
        QVERIFY(stream.isSynchronized());
        QCOMPARE(output, expected);
        const auto lines = output.trimmed().split('\n');
        QCOMPARE(lines.size(), 2);
        for (int i = 0; i < 2; ++i) {
            const auto record = QJsonDocument::fromJson(lines.at(i)).object();
            QCOMPARE(record.value("channel").toString(), i ? QStringLiteral("private") : QStringLiteral("whisper"));
            QCOMPARE(record.value("subtype").toString(), i ? QStringLiteral("mini") : QString{});
            QCOMPARE(record.value("source").toString(), QStringLiteral("packet"));
            QCOMPARE(record.value("sender").toString(), i ? QStringLiteral("TestB") : QStringLiteral("SyntheticSender"));
            QCOMPARE(record.value("message").toString(), i ? QStringLiteral("CACT-M-TEST") : QStringLiteral("CACT-W-TEST"));
        }
        const auto raw = readLog(dir);
        for (const auto *secret : {"CACT-", "/Mini", "SyntheticSender", "TestB", "SyntheticPrefix"}) {
            QVERIFY(!raw.contains(secret));
        }
        const auto rows = entries(raw, "decoded");
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.first().value("channel").toString(), QStringLiteral("whisper"));
        QCOMPARE(rows.last().value("channel").toString(), QStringLiteral("private"));
        QCOMPARE(rows.first().value("mini_suffix"), QJsonValue(false));
        QCOMPARE(rows.last().value("mini_suffix"), QJsonValue(true));
        const auto totals = entries(raw, "totals").last();
        QCOMPARE(totals.value("whisper").toInt(), 1);
        QCOMPARE(totals.value("private").toInt(), 1);
        QCOMPARE(totals.value("whisper_tests").toInt(), 1);
        QCOMPARE(totals.value("mini_tests").toInt(), 1);
        QCOMPARE(totals.value("line_ready").toInt(), 2);
    }

    void carriesIncomingSenderAcrossBothDirectChannels()
    {
        using cact::fixture::incomingWhisperFrame;
        const QByteArray kana("テストネコ");
        QCOMPARE(kana.size(), 15);
        const auto pair = incomingWhisperFrame(kana, "CACT-W-TEST") +
                          incomingWhisperFrame(kana, "CACT-M-TEST/Mini");
        const auto input = pair + incomingWhisperFrame("TestA", "Again /Mini") +
            incomingWhisperFrame("테스트", "Again") + whisper("NoName") + whisper("Legacy");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto expected = deliver(input);
        qputenv(Directory, dir.path().toUtf8());
        const auto output = deliver(input);
        QCOMPARE(output, expected);
        const auto lines = output.trimmed().split('\n');
        QCOMPARE(lines.size(), 6);
        const auto at = [&](int index) { return QJsonDocument::fromJson(lines.at(index)).object(); };
        QCOMPARE(at(0).value("sender").toString(), QString::fromUtf8(kana));
        QCOMPARE(at(1).value("sender").toString(), QString::fromUtf8(kana));
        QCOMPARE(at(0).value("channel").toString(), QStringLiteral("whisper"));
        QCOMPARE(at(1).value("channel").toString(), QStringLiteral("private"));
        QCOMPARE(at(1).value("message").toString(), QStringLiteral("CACT-M-TEST"));
        QCOMPARE(at(2).value("sender").toString(), QStringLiteral("TestA"));
        QCOMPARE(at(3).value("sender").toString(), QStringLiteral("테스트"));
        QCOMPARE(at(4).value("sender").toString(), QStringLiteral("自分 → ABC"));
        QCOMPARE(at(5).value("sender").toString(), QStringLiteral("自分 → ABC"));
        const auto raw = readLog(dir);
        QVERIFY(!raw.contains(kana) && !raw.contains("TestA") && !raw.contains("테스트"));
        QVERIFY(!raw.contains("CACT-") && !raw.contains("Again"));
        const auto decoded = entries(raw, "decoded");
        QCOMPARE(decoded.size(), 6);
        for (int i = 0; i < decoded.size(); ++i) {
            QCOMPARE(decoded[i].value("sender_present").toBool(), i < 4);
        }
    }

    void separatesSentAndIncomingDirectMessages()
    {
        using namespace cact::fixture;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv(Directory, dir.path().toUtf8());
        const QByteArray peer("テストネコ");
        const auto mini = sentWhisperFrame(peer, "CACT-M-TEST/Mini");
        const auto normal = sentWhisperFrame(peer, "CACT-W-TEST", '\x01');
        QCOMPARE(mini.size(), 6 + 36);
        QCOMPARE(normal.size(), 6 + 31);
        const auto input = mini + normal + incomingWhisperFrame(peer, "CACT-M-TEST/Mini") +
            incomingWhisperFrame(peer, "CACT-W-TEST") + sentWhisperFrame("ABC", "Again /Mini") +
            sentWhisperFrame("LongerName", "Keep /Mini within") + sentWhisperFrame(QByteArray(256, 'X'), "Long");
        const auto output = deliver(input);
        QCOMPARE(output.count('\n'), 7);
        const auto lines = output.trimmed().split('\n');
        const auto at = [&](int i) { return QJsonDocument::fromJson(lines.at(i)).object(); };
        for (int i = 0; i < 4; ++i) {
            const auto row = at(i);
            QCOMPARE(row.value("channel").toString(), i % 2 ? QStringLiteral("whisper") : QStringLiteral("private"));
            QCOMPARE(row.value("sender").toString(), i < 2 ? QStringLiteral("自分 → テストネコ") : QString::fromUtf8(peer));
            QCOMPARE(row.value("source").toString(), QStringLiteral("packet"));
            QCOMPARE(row.value("subtype").toString(), i % 2 ? QString{} : QStringLiteral("mini"));
            QCOMPARE(row.value("message").toString(), i % 2 ? QStringLiteral("CACT-W-TEST") : QStringLiteral("CACT-M-TEST"));
        }
        QCOMPARE(at(4).value("sender").toString(), QStringLiteral("自分 → ABC"));
        QCOMPARE(at(4).value("message").toString(), QStringLiteral("Again"));
        QCOMPARE(at(5).value("sender").toString(), QStringLiteral("自分 → LongerName"));
        QCOMPARE(at(5).value("message").toString(), QStringLiteral("Keep /Mini within"));
        QCOMPARE(at(6).value("sender").toString(), QStringLiteral("自分"));
        const auto raw = readLog(dir);
        QVERIFY(!raw.contains(peer) && !raw.contains("LongerName") && !raw.contains("CACT-"));
        const auto rows = entries(raw, "decoded");
        QCOMPARE(rows.size(), 7);
        for (int i = 0; i < rows.size(); ++i) {
            const bool sent = i < 2 || i >= 4;
            QCOMPARE(rows.at(i).value("sent_echo").toBool(), sent);
            QCOMPARE(rows.at(i).value("sender_present").toBool(), !sent);
        }
    }

    void rejectsMalformedSentMessagesAndKeepsNextFrame()
    {
        using namespace cact::fixture;
        auto wrongSize = sentWhisperFrame("ABC", "Hidden");
        qToLittleEndian<quint16>(257, wrongSize.data() + 6);
        auto missing = sentWhisperFrame("ABC", "Hidden/Mini");
        missing.chop(1);
        qToLittleEndian<quint32>(quint32(missing.size() - 6), missing.data() + 2);
        auto extra = sentWhisperFrame("テストネコ", "Hidden/Mini");
        extra.append('x');
        qToLittleEndian<quint32>(quint32(extra.size() - 6), extra.data() + 2);
        const auto invalid = wrongSize + missing + extra + sentWhisperFrame("", "Hidden") +
            sentWhisperFrame("   ", "Hidden") + sentWhisperFrame("Bad\nName", "Hidden") +
            sentWhisperFrame(QByteArray(3, char(0xff)), "Hidden") + sentWhisperFrame("Test", " /Mini") +
            sentWhisperFrame("Test", QByteArray(2049, 'x')) + sentWhisperFrame("Test", "");
        const auto output = deliver(syncFrames() + invalid + sentWhisperFrame("NewPeer", "Ready/Mini"));
        QCOMPARE(output.count('\n'), 3);
        QVERIFY(!output.contains("Hidden"));
        const auto last = QJsonDocument::fromJson(output.trimmed().split('\n').last()).object();
        QCOMPARE(last.value("channel").toString(), QStringLiteral("private"));
        QCOMPARE(last.value("sender").toString(), QStringLiteral("自分 → NewPeer"));
        QCOMPARE(last.value("message").toString(), QStringLiteral("Ready"));
    }

    void rejectsMalformedDirectSendersWithoutMisattributingLaterMessages()
    {
        using cact::fixture::incomingWhisperFrame;
        auto wrongSize = incomingWhisperFrame("SyntheticSender", "Hidden");
        wrongSize[6] = 14; // The actual 15-byte name must not be cut short.
        auto oversizedName = incomingWhisperFrame("SyntheticSender", "Hidden/Mini");
        // The length field at offset 17 must not rescue a malformed sender.
        qToLittleEndian<quint16>(257, oversizedName.data() + 6);
        auto trailing = incomingWhisperFrame("TestA", "Hidden");
        trailing.append('x');
        qToLittleEndian<quint32>(quint32(trailing.size() - 6), trailing.data() + 2);
        const auto invalid = wrongSize + oversizedName + trailing +
            incomingWhisperFrame("", "Hidden") + incomingWhisperFrame("   ", "Hidden") +
            incomingWhisperFrame(QByteArray(15, char(0xff)), "Hidden/Mini") +
            incomingWhisperFrame("Bad\nSender", "Hidden") +
            incomingWhisperFrame(QByteArray(257, 'X'), "Hidden/Mini") +
            incomingWhisperFrame("Demo", " /Mini");
        const auto output = deliver(syncFrames() + invalid + incomingWhisperFrame("Next", "Ready/Mini"));
        QCOMPARE(output.count('\n'), 3);
        QVERIFY(!output.contains("Hidden"));
        const auto last = QJsonDocument::fromJson(output.trimmed().split('\n').last()).object();
        QCOMPARE(last.value("channel").toString(), QStringLiteral("private"));
        QCOMPARE(last.value("sender").toString(), QStringLiteral("Next"));
        QCOMPARE(last.value("message").toString(), QStringLiteral("Ready"));
    }

    void rejectsInvalidWhispersAndPreservesLiteralText()
    {
        const auto messageFrame = [](QByteArrayView text) {
            return cact::fixture::incomingWhisperFrame("SyntheticSender", text);
        };
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv(Directory, dir.path().toUtf8());
        auto badLength = messageFrame("Bad length");
        badLength[6 + 17] = 100;
        const auto invalid = badLength + messageFrame(QByteArray(2, char(0xff))) +
            messageFrame("bad\ntext") + messageFrame(QByteArray(2049, 'x')) +
            messageFrame({}) + messageFrame(" /Mini") + cact::fixture::frame(0x00b0, "short");
        const auto output = deliver(syncFrames() + invalid + messageFrame("Find /Mini here") +
            messageFrame("会いましょう /Mini") + messageFrame("Case/mini") +
            cact::fixture::chatFrame("Synthetic", "World/Mini") + whisper("Legacy"));
        QCOMPARE(output.count('\n'), 7);
        QVERIFY(output.contains("\"Find /Mini here\""));
        QVERIFY(output.contains("\"会いましょう\""));
        QVERIFY(output.contains("\"Case/mini\""));
        QVERIFY(output.contains("\"World/Mini\""));
        QVERIFY(output.contains("\"Legacy\""));
        QCOMPARE(output.count("\"channel\":\"private\""), 1);
        QCOMPARE(output.count("\"channel\":\"whisper\""), 3);
        const auto failed = entries(readLog(dir), "rejected");
        QVERIFY(failed.size() >= 3);
        QCOMPARE(failed.at(0).value("reason").toString(), QStringLiteral("message_length"));
        QCOMPARE(failed.at(1).value("reason").toString(), QStringLiteral("invalid_utf8"));
        QCOMPARE(failed.at(2).value("reason").toString(), QStringLiteral("invalid_text"));
    }

    void keepsDiscardedPrefixSeparateFromSynchronizedFrames()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv(Directory, dir.path().toUtf8());
        const auto prefix = cact::fixture::frame(0x7003, "HiddenCACT-M-TEST /Mini");
        const auto input = prefix + syncFrames() + whisper("CACT-W-TEST");
        const auto output = deliver(input);
        QVERIFY(!output.contains("CACT-M-TEST"));
        QCOMPARE(output.count("CACT-W-TEST"), 1);
        const auto raw = readLog(dir);
        QVERIFY(!raw.contains("Hidden"));
        const auto seen = entries(raw, "before_sync");
        QCOMPARE(seen.size(), 1);
        QCOMPARE(seen.first().value("opcode").toString(), QStringLiteral("0x7003"));
        QCOMPARE(seen.first().value("length_prefix").toString(), QStringLiteral("other"));
        QCOMPARE(seen.first().value("mini_suffix"), QJsonValue(true));
        QCOMPARE(seen.first().value("trailer_bytes").toInt(-1), 0);
        QCOMPARE(entries(raw, "decoded").size(), 1);
    }

    void doesNotSelectAmbiguousOrInvalidHeaders()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv(Directory, dir.path().toUtf8());
        const auto inner = cact::fixture::frame(0x7001, "CACT-W-TEST");
        QVERIFY(deliver(cact::fixture::frame(0x7002, inner)).isEmpty());
        QVERIFY(deliver(cact::fixture::header(0x7002, inner.size() + 1) + inner).isEmpty());
        QVERIFY(deliver(cact::fixture::frame(0x7003, "CACT-W-TEST CACT-M-TEST")).isEmpty());
        QVERIFY(deliver(cact::fixture::frame(0, "CACT-M-TEST")).isEmpty());
        QVERIFY(deliver(cact::fixture::header(0x7004, 0xffffffffu) + "CACT-W-TEST").isEmpty());
        QVERIFY(deliver(cact::fixture::frame(0x7005, "CACT-M-TEST" + QByteArray(33, 'X'))).isEmpty());
        QVERIFY(deliver(cact::fixture::frame(0x7006, "CACT-M-other")).isEmpty());
        const auto seen = entries(readLog(dir), "before_sync");
        QCOMPARE(seen.size(), 6);
        for (int i = 0; i < seen.size(); ++i) {
            const auto &row = seen[i];
            QCOMPARE(row.value("status").toString(), i < 3 ? QStringLiteral("ambiguous") : QStringLiteral("no_header"));
            QVERIFY(!row.contains("opcode"));
            QVERIFY(!row.contains("body_bytes"));
        }
        QCOMPARE(seen[0].value("candidates").toInt(), 2);
        QCOMPARE(seen[1].value("candidates").toInt(), 2);
        QCOMPARE(seen[2].value("test").toString(), QStringLiteral("ambiguous"));
    }

    void countsFilteredPrivateWithoutEnablingIt()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv(Directory, dir.path().toUtf8());
        cact::OpcodeRegistry registry;
        constexpr quint16 synthetic = 0x7001;
        QVERIFY(registry.registerDecoder(synthetic, [](QByteArrayView body) -> cact::OpcodeRegistry::Result {
            return cact::ChatEvent{QStringLiteral("FakeSender"), QString::fromUtf8(body), cact::ChatChannel::Private,
                                   cact::MessageKind::Chat, cact::MessageOrigin::Server};
        }));
        cact::PacketChatStream stream({std::move(registry), nullptr});
        const auto frame = cact::fixture::frame(synthetic, "CACT-M-TEST");
        int published = 0;
        stream.feed({1, frame, true, false, false}, {}, [&](QByteArrayView) { ++published; });
        QCOMPARE(published, 0);
        const auto raw = readLog(dir);
        QVERIFY(!raw.contains("FakeSender"));
        const auto rows = entries(raw, "decoded");
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows[0].value("channel").toString(), QStringLiteral("private"));
        QCOMPARE(rows[0].value("handoff").toString(), QStringLiteral("unmapped_channel"));
        QCOMPARE(rows[0].value("sender_present"), QJsonValue(true));
        const auto totals = entries(raw, "totals");
        QVERIFY(!totals.isEmpty());
        QCOMPARE(totals.last().value("private").toInt(), 1);
        QCOMPARE(totals.last().value("line_ready").toInt(-1), 0);
    }

    void taggedUnknownSplitAcrossSegments()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv(Directory, dir.path().toUtf8());
        cact::PacketChatStream stream(cact::verifiedPacketChatProtocol());
        const auto input = syncFrames() + cact::fixture::frame(0x7002, "prefixCACT-M-TESTxyz");
        const QByteArrayView view(input);
        const auto split = input.size() - 7;
        const auto ignore = [](QByteArrayView) {};
        stream.feed({1, view.first(split), false, false, false}, {}, ignore);
        QVERIFY(stream.isSynchronized());
        QVERIFY(entries(readLog(dir), "rejected").isEmpty());
        stream.feed({1u + quint32(split), view.sliced(split), false, false, false}, {}, ignore);
        const auto failed = entries(readLog(dir), "rejected");
        QCOMPARE(failed.size(), 1);
        QCOMPARE(failed[0].value("test").toString(), QStringLiteral("mini"));
        QCOMPARE(failed[0].value("before_test_bytes").toInt(-1), 6);
        QCOMPARE(failed[0].value("after_test_bytes").toInt(-1), 3);
        QCOMPARE(failed[0].value("candidate").toString(), QStringLiteral("unknown"));
    }

    void boundedRotationAndInvalidPaths()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto input = syncFrames() + whisper("SyntheticMessage");
        const auto baseline = deliver(input);
        qputenv(Directory, dir.path().toUtf8());
        QFile file(dir.filePath("direct-chat.jsonl"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.resize(cact::DirectChatLog::MaxBytes));
        file.close();
        QCOMPARE(deliver(input), baseline);
        const auto archive = file.fileName() + QStringLiteral(".1");
        QCOMPARE(QFileInfo(archive).size(), cact::DirectChatLog::MaxBytes);
        QVERIFY(!readLog(dir).isEmpty());
        QVERIFY(file.size() <= cact::DirectChatLog::MaxBytes);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.resize(cact::DirectChatLog::MaxBytes));
        file.close();
        QCOMPARE(deliver(input), baseline);
        QVERIFY(!QFileInfo::exists(archive + QStringLiteral(".1")));
        QCOMPARE(entries(readLog(dir), "decoded").size(), 1);
        qputenv(Directory, "relative-path");
        QVERIFY(!cact::DirectChatLog{}.enabled());
        qputenv(Directory, file.fileName().toUtf8());
        QCOMPARE(deliver(input), baseline);
#ifndef Q_OS_WIN
        qputenv(Directory, dir.path().toUtf8());
        QVERIFY(file.remove());
        QVERIFY(QFile::link(archive, file.fileName()));
        QCOMPARE(deliver(input), baseline);
        QCOMPARE(QFileInfo(archive).size(), cact::DirectChatLog::MaxBytes);
        QVERIFY(QFileInfo(file).isSymLink());
#endif
    }
};

QTEST_GUILESS_MAIN(DirectChatLogTest)
#include "direct_chat_log_test.moc"
