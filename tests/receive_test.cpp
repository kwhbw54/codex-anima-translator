#include "chat_stream.h"
#include "packet_chat.h"
#include "receive_adapter.h"
#include "receive_records.h"
#include "synthetic_chat.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QTest>
#include <QtEndian>

#include <limits>
#include <utility>

namespace {

using namespace std::chrono_literals;
using cact::ChatStream;
using cact::ConnectionId;
using cact::DecodeIssue;
using cact::TcpIssue;
using cact::TcpReassembler;

constexpr TcpReassembler::TimePoint Start;

struct RecordedTcp {
    std::optional<TcpIssue> feed(ConnectionId connection, quint32 seq, QByteArrayView bytes,
                                 TcpReassembler::TimePoint time = Start)
    {
        return tcp.feed({connection, seq, bytes}, time, [this](QByteArrayView ready) {
            delivered.append(ready);
        });
    }

    TcpReassembler tcp;
    QByteArray delivered;
};

struct RecordedChat {
    void feed(ConnectionId connection, quint32 seq, QByteArrayView bytes,
              TcpReassembler::TimePoint time = Start)
    {
        stream.feed({connection, seq, bytes}, time,
                    [this](cact::ChatEvent event) { messages.append(std::move(event.message)); },
                    [this](cact::ReceiveIssue issue) { issues.append(issue); });
    }

    void finish(ConnectionId connection)
    {
        stream.finish(connection, [this](cact::ReceiveIssue issue) { issues.append(issue); });
    }

    ChatStream stream;
    QStringList messages;
    QList<cact::ReceiveIssue> issues;
};

struct RecordedAdapter {
    QStringList messages;
    QList<cact::ReceiveDiagnostic> issues;
    cact::ReceiveAdapter adapter = {
        [this](cact::ChatEvent event) { messages.append(std::move(event.message)); },
        [this](cact::ReceiveDiagnostic issue) { issues.append(issue); }};
};

class ReceiveTest final : public QObject {
    Q_OBJECT

private slots:
    void reordersAndDeduplicatesSegments();
    void wrapsSequenceAndRing();
    void stopsAtConflictingOverlaps();
    void isolatesConnectionsAndReportsGaps();
    void boundsWindowAndInputSize();
    void expiresStalledGapsAndIdleStreams();
    void decodesFragmentedAndCombinedFrames();
    void emitsOnlyVerifiedPublicPacketChat();
    void recognizesGeneralLayoutWithoutPublishingUnverifiedSpeech();
    void logsOnlyGeneralMetadataAfterSynchronization();
    void synchronizesAnEstablishedPacketFlow();
    void dropsPartialFrameOnEndAndTimeout();
    void requiresNewConnectionAfterOversizedFrame();
    void readsSplitRecordsAndDeduplicatesSegments();
    void expiresGapsAndRejectsOldConnectionRecords();
    void acceptsMaximumSegment();
    void rejectsInvalidHeaders_data();
    void rejectsInvalidHeaders();
    void discardsPartialRecordAndFrameOnClose();
};

void ReceiveTest::reordersAndDeduplicatesSegments()
{
    RecordedTcp input;
    input.tcp.start(1, 100, Start);
    QVERIFY(!input.feed(1, 104, "efgh"));
    QVERIFY(!input.feed(1, 104, "efgh"));
    QVERIFY(!input.feed(1, 106, "ghij"));
    QCOMPARE(input.tcp.bufferedBytes(), 6);
    QVERIFY(input.delivered.isEmpty());
    QVERIFY(!input.feed(1, 100, "abcd"));
    QCOMPARE(input.delivered, QByteArray("abcdefghij"));
    QCOMPARE(input.tcp.bufferedBytes(), 0);

    QVERIFY(!input.feed(1, 100, "abcdefgh"));
    QVERIFY(!input.feed(1, 108, "ijk"));
    QCOMPARE(input.delivered, QByteArray("abcdefghijk"));
    QVERIFY(!input.tcp.finish(1));
}

void ReceiveTest::wrapsSequenceAndRing()
{
    RecordedTcp input;
    constexpr auto first = std::numeric_limits<quint32>::max() - 3;
    input.tcp.start(1, first, Start);
    QVERIFY(!input.feed(1, 0, "ef"));
    QVERIFY(input.delivered.isEmpty());
    QVERIFY(!input.feed(1, first, "abcd"));
    QVERIFY(!input.feed(1, first + 2, "cdefg"));
    QCOMPARE(input.delivered, QByteArray("abcdefg"));
    QVERIFY(!input.tcp.finish(1));
}

void ReceiveTest::stopsAtConflictingOverlaps()
{
    RecordedTcp input;
    input.tcp.start(1, 100, Start);
    QVERIFY(!input.feed(1, 104, "ef"));
    QCOMPARE(input.feed(1, 100, "abcdXY"), std::optional{TcpIssue::ConflictingOverlap});
    QVERIFY(input.delivered.isEmpty());
    QVERIFY(!input.tcp.isActive());
    QCOMPARE(input.tcp.bufferedBytes(), 0);

    input.tcp.start(2, 200, Start);
    QVERIFY(!input.feed(2, 200, "abcd"));
    QCOMPARE(input.feed(2, 202, "cXef"), std::optional{TcpIssue::ConflictingOverlap});
    QCOMPARE(input.delivered, QByteArray("abcd"));
    QCOMPARE(input.feed(2, 204, "ef"), std::optional{TcpIssue::InactiveConnection});
}

void ReceiveTest::isolatesConnectionsAndReportsGaps()
{
    RecordedTcp first;
    RecordedTcp second;
    first.tcp.start(1, 100, Start);
    second.tcp.start(2, 100, Start);
    QVERIFY(!first.feed(1, 102, "ab"));
    QCOMPARE(first.feed(2, 100, "CD"), std::optional{TcpIssue::WrongConnection});
    QCOMPARE(first.tcp.finish(2), std::optional{TcpIssue::WrongConnection});
    QVERIFY(!second.feed(2, 100, "XY"));
    QCOMPARE(first.tcp.finish(1), std::optional{TcpIssue::MissingBytes});
    QVERIFY(first.delivered.isEmpty());
    QCOMPARE(second.delivered, QByteArray("XY"));

    first.tcp.start(3, 100, Start);
    QCOMPARE(first.feed(1, 102, "ab"), std::optional{TcpIssue::WrongConnection});
    QVERIFY(!first.feed(3, 100, "CD"));
    QCOMPARE(first.delivered, QByteArray("CD"));
    QCOMPARE(first.tcp.bufferedBytes(), 0);
}

void ReceiveTest::boundsWindowAndInputSize()
{
    RecordedTcp input;
    const QByteArray window(TcpReassembler::WindowBytes, 'a');
    constexpr quint32 first = 100;
    input.tcp.start(1, first, Start);
    QVERIFY(!input.feed(1, first + 1, QByteArrayView(window).chopped(1)));
    QCOMPARE(input.tcp.bufferedBytes(), TcpReassembler::WindowBytes - 1);
    QCOMPARE(input.feed(1, first + TcpReassembler::WindowBytes, "x"),
             std::optional{TcpIssue::OutsideWindow});
    QCOMPARE(input.tcp.bufferedBytes(), 0);
    QVERIFY(input.delivered.isEmpty());

    input.tcp.start(2, first, Start);
    QVERIFY(!input.feed(2, first + 1, QByteArrayView(window).chopped(1)));
    QVERIFY(!input.feed(2, first, "a"));
    QCOMPARE(input.delivered, window);
    QVERIFY(!input.feed(2, first + TcpReassembler::WindowBytes, window));
    QVERIFY(!input.feed(2, first, "old retransmission"));
    QCOMPARE(input.delivered.size(), 2 * window.size());
    QCOMPARE(input.feed(2, first, window + "x"), std::optional{TcpIssue::SegmentTooLarge});

    input.tcp.start(3, first, Start);
    QCOMPARE(input.feed(3, first + (quint32{1} << 31), "x"),
             std::optional{TcpIssue::OutsideWindow});
}

void ReceiveTest::expiresStalledGapsAndIdleStreams()
{
    RecordedTcp input;
    input.tcp.start(1, 100, Start);
    QVERIFY(!input.feed(1, 102, "cd", Start + 100ms));
    QVERIFY(!input.feed(1, 102, "cd", Start + 1s));
    QVERIFY(!input.tcp.expire(Start + 2s));
    QCOMPARE(input.tcp.expire(Start + 2100ms), std::optional{TcpIssue::GapTimeout});
    QVERIFY(!input.tcp.isActive());
    QCOMPARE(input.tcp.bufferedBytes(), 0);

    input.tcp.start(2, 100, Start + 3s);
    QVERIFY(!input.feed(2, 101, "b", Start + 3s));
    QVERIFY(!input.feed(2, 103, "d", Start + 3s));
    QVERIFY(!input.feed(2, 100, "a", Start + 4s));
    QVERIFY(!input.tcp.expire(Start + 5s));
    QCOMPARE(input.feed(2, 102, "c", Start + 6s), std::optional{TcpIssue::GapTimeout});
    QCOMPARE(input.delivered, QByteArray("ab"));

    input.tcp.start(3, 100, Start + 7s);
    QVERIFY(!input.feed(3, 100, "a", Start + 8s));
    QVERIFY(!input.feed(3, 100, "a", Start + 22s));
    QVERIFY(!input.feed(3, 101, {}, Start + 22s));
    QCOMPARE(input.tcp.expire(Start + 8s + TcpReassembler::IdleTimeout),
             std::optional{TcpIssue::IdleTimeout});
}

void ReceiveTest::decodesFragmentedAndCombinedFrames()
{
    const auto frame = cact::fixture::chatFrame("Synthetic", "こんにちは 🌿");
    const auto bytes = frame + cact::fixture::frame(0x001f, "unknown") + frame;
    constexpr quint32 first = 42;
    for (qsizetype split = 1; split < bytes.size(); ++split) {
        const QByteArrayView view(bytes);
        const auto second = first + static_cast<quint32>(split);
        RecordedChat input;
        input.stream.start(1, first, Start);
        input.feed(1, second, view.sliced(split));
        input.feed(1, second, view.sliced(split));
        QVERIFY(input.messages.isEmpty());
        input.feed(1, first, view.first(split));
        input.feed(1, first, view);
        input.finish(1);
        QCOMPARE(input.messages, QStringList(2, QStringLiteral("こんにちは 🌿")));
        QCOMPARE(input.issues, QList<cact::ReceiveIssue>{DecodeIssue::UnknownOpcode});
    }
}

void ReceiveTest::emitsOnlyVerifiedPublicPacketChat()
{
    QVERIFY(!cact::isValidPublicChatText({}, QStringLiteral("line\u2028break")));
    QVERIFY(!cact::isValidPublicChatText(QStringLiteral("paragraph\u2029break"), QStringLiteral("chat")));
    constexpr quint16 fixturePublic = 0x1001;
    constexpr quint16 fixturePrivate = 0x1002;
    constexpr quint16 fixtureUnverified = 0x1003;
    constexpr quint16 fixtureOtherSpeakers = 0x1004;
    cact::OpcodeRegistry registry;
    QVERIFY(registry.registerDecoder(fixturePublic, [](QByteArrayView body) -> cact::OpcodeRegistry::Result {
        return cact::ChatEvent{QStringLiteral("Synthetic"), QString::fromUtf8(body), cact::ChatChannel::Normal,
                               cact::MessageKind::Chat, cact::MessageOrigin::Server, cact::SpeakerKind::Player};
    }));
    QVERIFY(registry.registerDecoder(fixtureOtherSpeakers, [](QByteArrayView body) -> cact::OpcodeRegistry::Result {
        const auto speaker = body == "npc" ? cact::SpeakerKind::Npc :
            body == "anima" ? cact::SpeakerKind::Anima : cact::SpeakerKind::Unknown;
        return cact::ChatEvent{QStringLiteral("Synthetic"), QStringLiteral("A public line"), cact::ChatChannel::Normal,
                               cact::MessageKind::Chat, cact::MessageOrigin::Server, speaker};
    }));
    QVERIFY(registry.registerDecoder(fixturePrivate, [](QByteArrayView body) -> cact::OpcodeRegistry::Result {
        return cact::ChatEvent{{}, QString::fromUtf8(body), cact::ChatChannel::Private,
                               cact::MessageKind::Chat, cact::MessageOrigin::Server};
    }));
    QVERIFY(registry.registerDecoder(fixtureUnverified, [](QByteArrayView body) -> cact::OpcodeRegistry::Result {
        return cact::ChatEvent{{}, QString::fromUtf8(body), cact::ChatChannel::Normal,
                               cact::MessageKind::Chat, cact::MessageOrigin::Unverified};
    }));
    cact::PacketChatStream stream({std::move(registry), nullptr});
    QList<QByteArray> records;
    const auto collect = [&records](QByteArrayView line) { records.append(line.toByteArray()); };
    constexpr quint32 first = 42;
    const auto frame = cact::fixture::frame(fixturePublic, "A public line");
    const auto bytes = frame + cact::fixture::frame(fixturePrivate, "private fixture content") +
        cact::fixture::frame(fixtureUnverified, "unverified fixture content") +
        cact::fixture::frame(fixtureOtherSpeakers, "npc") +
        cact::fixture::frame(fixtureOtherSpeakers, "anima") +
        cact::fixture::frame(fixtureOtherSpeakers, "unknown") + frame;
    const QByteArrayView view(bytes);
    stream.feed({first - 20, frame, false, false, false}, Start, collect);
    QVERIFY(records.isEmpty());
    stream.feed({first, {}, true, false, false}, Start, collect);
    stream.feed({first + 3, view.sliced(3), false, false, false}, Start + 60s, collect);
    QVERIFY(records.isEmpty());
    stream.feed({first, view.first(3), false, false, false}, Start + 61s, collect);
    stream.feed({first, view, false, false, false}, Start + 62s, collect);
    QCOMPARE(records.size(), 2);
    for (const auto &record : records) {
        QVERIFY(record.endsWith('\n'));
        const auto json = QJsonDocument::fromJson(record).object();
        QCOMPARE(json.value("channel").toString(), QStringLiteral("normal"));
        QCOMPARE(json.value("speaker").toString(), QStringLiteral("player"));
        QCOMPARE(json.value("sender").toString(), QStringLiteral("Synthetic"));
        QCOMPARE(json.value("message").toString(), QStringLiteral("A public line"));
        QCOMPARE(json.value("source").toString(), QStringLiteral("packet"));
    }
    const auto after = first + static_cast<quint32>(bytes.size());
    stream.feed({after, {}, false, true, false}, Start + 63s, collect);
    stream.feed({after, frame, false, false, false}, Start + 64s, collect);
    QCOMPARE(records.size(), 2);
}

void ReceiveTest::recognizesGeneralLayoutWithoutPublishingUnverifiedSpeech()
{
    const auto protocol = cact::verifiedPacketChatProtocol();
    const auto message = QStringLiteral("Synthetic 一般 chat");
    const auto text = message.toUtf8();
    QByteArray body(6, 'x'); // The first four bytes are opaque, not a verified player identifier.
    qToLittleEndian(static_cast<quint16>(text.size()), body.data() + 4);
    body.append(text);
    const auto decoded = protocol.opcodes.decode(0x001f, body);
    const auto *event = std::get_if<cact::ChatEvent>(&decoded);
    QVERIFY(event);
    QCOMPARE(event->channel, cact::ChatChannel::Normal);
    QCOMPARE(event->message, message);
    QCOMPARE(event->origin, cact::MessageOrigin::Unverified);
    QCOMPARE(event->speaker, cact::SpeakerKind::Unknown);
    QVERIFY(event->sender.isEmpty());
    QVERIFY(std::holds_alternative<DecodeIssue>(protocol.opcodes.decode(0x001f, body + "!")));

    const auto normal = cact::fixture::frame(0x001f, body);
    const auto world = cact::fixture::chatFrame("Synthetic", "Public fixture");
    const auto bytes = normal + world;
    const QByteArrayView view(bytes);
    for (qsizetype split = 1; split <= normal.size(); ++split) {
        cact::PacketChatStream stream(protocol);
        int candidates = 0;
        QList<QByteArray> published;
        const auto feed = [&](quint32 sequence, QByteArrayView part) {
            stream.feed({sequence, part, false, false, false}, Start,
                        [&](QByteArrayView line) { published.append(line.toByteArray()); },
                        [&] { ++candidates; });
        };
        feed(100, view.first(split));
        QCOMPARE(candidates, 0);
        feed(100 + static_cast<quint32>(split), view.sliced(split));
        feed(100, view); // retransmission
        QVERIFY(stream.isSynchronized());
        QCOMPARE(candidates, 1);
        QCOMPARE(published.size(), 1);
        const auto output = QJsonDocument::fromJson(published.front()).object();
        QCOMPARE(output.value("channel").toString(), QStringLiteral("world"));
        QCOMPARE(output.value("message").toString(), QStringLiteral("Public fixture"));
    }
}

void ReceiveTest::logsOnlyGeneralMetadataAfterSynchronization()
{
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    const auto old = qgetenv("CACT_001F_LOG_DIR");
    const auto restore = qScopeGuard([&] {
        if (old.isNull()) {
            qunsetenv("CACT_001F_LOG_DIR");
        } else {
            qputenv("CACT_001F_LOG_DIR", old);
        }
    });
    qunsetenv("CACT_001F_LOG_DIR");
    const auto normal = [](QByteArray prefix, QByteArrayView text) {
        prefix.resize(6);
        qToLittleEndian(static_cast<quint16>(text.size()), prefix.data() + 4);
        prefix.append(text);
        return cact::fixture::frame(0x001f, prefix);
    };
    const auto first = normal("ABCD", "CACT normal abc12345");
    const auto world = cact::fixture::chatFrame("OtherSender", "OtherMessage");
    const auto path = profile.filePath(QStringLiteral("normal-001f.jsonl"));
    const auto ignore = [](QByteArrayView) {};
    {
        cact::PacketChatStream disabled(cact::verifiedPacketChatProtocol());
        disabled.feed({1, first + world, false, false, false}, Start, ignore);
        QVERIFY(!QFile::exists(path));
    }
    qputenv("CACT_001F_LOG_DIR", profile.path().toUtf8());
    {
        cact::PacketChatStream stream(cact::verifiedPacketChatProtocol());
        stream.feed({1, first, false, false, false}, Start, ignore);
        QVERIFY(!stream.isSynchronized());
        QCOMPARE(QFileInfo(path).size(), 0);
        const auto rest = world + normal("ABCD", "SyntheticSecret") + normal("EFGH", "SyntheticSecret") +
            cact::fixture::frame(0x001f, "bad") + first.left(8);
        const auto next = 1u + static_cast<quint32>(first.size());
        stream.feed({next, rest, false, false, false}, Start, ignore);
        stream.feed({next, rest, false, false, false}, Start, ignore);
        QVERIFY(stream.isSynchronized());
        stream.feed({10000, normal("EFGH", "NewConnection") + world, true, false, false}, Start, ignore);
    }
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
#ifndef Q_OS_WIN
    QVERIFY(!(file.permissions() & (QFile::ReadGroup | QFile::ReadOther | QFile::WriteGroup | QFile::WriteOther)));
#endif
    const auto bytes = file.readAll();
    file.close();
    for (const auto *sensitive : {"ABCD", "EFGH", "abc12345", "OtherSender", "OtherMessage",
                                  "SyntheticSecret", "NewConnection", "1145258561"}) {
        QVERIFY(!bytes.contains(sensitive));
    }
    const auto lines = bytes.trimmed().split('\n');
    QCOMPARE(lines.size(), 5);
    QList<QJsonObject> entries;
    for (const auto &line : lines) {
        const auto row = QJsonDocument::fromJson(line).object();
        QCOMPARE(row.value("opcode").toString(), QStringLiteral("0x001F"));
        QCOMPARE(row.value("speaker").toString(), QStringLiteral("unknown"));
        QVERIFY(QDateTime::fromString(row.value("time").toString(), Qt::ISODateWithMs).isValid());
        entries.append(row);
    }
    QCOMPARE(entries[0].value("prefix_group").toInt(), 1);
    QCOMPARE(entries[1].value("prefix_group").toInt(), 1);
    QCOMPARE(entries[2].value("prefix_group").toInt(), 2);
    QCOMPARE(entries[2].value("sequence").toInt(), 3);
    QVERIFY(entries[0].value("test_format").toBool());
    QVERIFY(!entries[1].value("test_format").toBool());
    QVERIFY(!entries[3].value("layout_valid").toBool());
    QVERIFY(!entries[3].contains("prefix_group"));
    QCOMPARE(entries[4].value("prefix_group").toInt(), 1);
    QVERIFY(entries[0].value("session") != entries[4].value("session"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.resize(cact::NormalFrameLog::MaxBytes));
    file.close();
    {
        cact::PacketChatStream rotated(cact::verifiedPacketChatProtocol());
        rotated.feed({1, first + world, false, false, false}, Start, ignore);
    }
    QCOMPARE(QFileInfo(path + QStringLiteral(".1")).size(), cact::NormalFrameLog::MaxBytes);
    QVERIFY(QFileInfo(path).size() > 0 && QFileInfo(path).size() < 1024);
}

void ReceiveTest::synchronizesAnEstablishedPacketFlow()
{
    constexpr quint16 fixtureOpcode = 0x1004;
    cact::OpcodeRegistry registry;
    QVERIFY(registry.registerDecoder(fixtureOpcode, [](QByteArrayView body) -> cact::OpcodeRegistry::Result {
        if (!body.startsWith("sync")) {
            return DecodeIssue::InvalidMessageLength;
        }
        return cact::ChatEvent{{}, QString::fromUtf8(body.sliced(4)), cact::ChatChannel::World,
                               cact::MessageKind::Chat, cact::MessageOrigin::Server};
    }));
    cact::PacketChatProtocol protocol{std::move(registry), [](QByteArrayView bytes) -> std::optional<qsizetype> {
        static const auto prefix = cact::fixture::header(fixtureOpcode, 12) + "sync";
        const auto first = bytes.indexOf(prefix);
        return first < 0 ? std::nullopt : std::optional(first);
    }};
    QVERIFY(protocol.isReady());
    cact::PacketChatStream stream(std::move(protocol));
    QStringList messages;
    const auto collect = [&messages](QByteArrayView line) {
        messages.append(QJsonDocument::fromJson(line.toByteArray()).object().value("message").toString());
    };
    const auto frame = cact::fixture::frame(fixtureOpcode, "syncfirstone");
    const auto bytes = QByteArray("middle of another packet") + frame + frame;
    const QByteArrayView view(bytes);
    const auto split = bytes.size() - 2 * frame.size() + 5;
    constexpr quint32 first = 123;
    stream.feed({first, view.first(split), false, false, false}, Start, collect);
    QVERIFY(messages.isEmpty());
    stream.feed({first + static_cast<quint32>(split), view.sliced(split), false, true, false}, Start + 1s, collect);
    stream.feed({first + static_cast<quint32>(bytes.size()), frame, false, false, false}, Start + 2s, collect);
    QCOMPARE(messages, QStringList(2, QStringLiteral("firstone")));
}

void ReceiveTest::dropsPartialFrameOnEndAndTimeout()
{
    const auto frame = cact::fixture::chatFrame("Synthetic", "sample");
    constexpr quint32 first = 100;
    RecordedChat input;
    input.stream.start(1, first, Start);
    input.feed(1, first, QByteArrayView(frame).first(3));
    input.feed(1, first + 4, QByteArrayView(frame).sliced(4));
    input.finish(1);
    const QList<cact::ReceiveIssue> ended{TcpIssue::MissingBytes, DecodeIssue::TruncatedFrame};
    QCOMPARE(input.issues, ended);
    QVERIFY(input.messages.isEmpty());

    input.issues.clear();
    input.stream.start(2, first, Start);
    input.feed(2, first, QByteArrayView(frame).first(3));
    input.stream.expire(Start + TcpReassembler::IdleTimeout, [&input](cact::ReceiveIssue issue) {
        input.issues.append(issue);
    });

    input.stream.start(3, first, Start + 16s);
    input.feed(2, first + 3, QByteArrayView(frame).sliced(3), Start + 16s);
    input.feed(3, first, frame, Start + 16s);
    input.finish(3);
    const QList<cact::ReceiveIssue> expired{TcpIssue::IdleTimeout, TcpIssue::WrongConnection};
    QCOMPARE(input.issues, expired);
    QCOMPARE(input.messages, QStringList{QStringLiteral("sample")});
}

void ReceiveTest::requiresNewConnectionAfterOversizedFrame()
{
    const auto oversized = cact::fixture::header(0x0277, cact::StreamDecoder::MaxBodyBytes + 1);
    const auto frame = cact::fixture::chatFrame("Synthetic", "sample");
    RecordedChat input;
    input.stream.start(1, 0, Start);
    input.feed(1, 0, oversized + frame);
    input.feed(1, static_cast<quint32>(oversized.size() + frame.size()), frame);
    QVERIFY(input.messages.isEmpty());
    const QList<cact::ReceiveIssue> blocked{DecodeIssue::BodyTooLarge, TcpIssue::InactiveConnection};
    QCOMPARE(input.issues, blocked);

    input.stream.start(2, 0, Start);
    input.feed(2, 0, frame);
    input.finish(2);
    QCOMPARE(input.messages, QStringList{QStringLiteral("sample")});
    QCOMPARE(input.issues, blocked);
}

void ReceiveTest::readsSplitRecordsAndDeduplicatesSegments()
{
    const auto frame = cact::fixture::chatFrame("Synthetic", "sample");
    constexpr quint64 connection = 0x0102030405060708;
    constexpr quint32 first = (std::numeric_limits<quint32>::max)() - 2;
    const QByteArrayView bytes(frame);
    const auto tail = receiveRecord(ReceiveRecord::Segment, connection, 0, bytes.sliced(3));
    const auto records = receiveRecord(ReceiveRecord::Start, connection, first) + tail + tail +
        receiveRecord(ReceiveRecord::Segment, connection, first, bytes.first(3)) +
        receiveRecord(ReceiveRecord::Segment, connection, first, bytes) +
        receiveRecord(ReceiveRecord::Segment, connection, first + static_cast<quint32>(bytes.size()), bytes) +
        receiveRecord(ReceiveRecord::End, connection);

    for (qsizetype split = 0; split < records.size(); ++split) {
        RecordedAdapter input;
        const QByteArrayView chunks(records);
        QVERIFY(input.adapter.feed(chunks.first(split), Start));
        QVERIFY(input.adapter.feed(chunks.sliced(split), Start));
        input.adapter.close();
        QCOMPARE(input.messages, QStringList(2, QStringLiteral("sample")));
        QVERIFY(input.issues.isEmpty());
    }
}

void ReceiveTest::expiresGapsAndRejectsOldConnectionRecords()
{
    const auto frame = cact::fixture::chatFrame("Synthetic", "fresh");
    RecordedAdapter input;
    QVERIFY(input.adapter.feed(receiveRecord(ReceiveRecord::Start, 1, 100) +
        receiveRecord(ReceiveRecord::Segment, 1, 104, QByteArrayView(frame).sliced(4)), Start));
    input.adapter.expire(Start + TcpReassembler::GapTimeout);
    QVERIFY(input.messages.isEmpty());

    const auto next = Start + 3s;
    QVERIFY(input.adapter.feed(receiveRecord(ReceiveRecord::Start, 1, 100) +
        receiveRecord(ReceiveRecord::Start, 2, 100) + receiveRecord(ReceiveRecord::End, 1) +
        receiveRecord(ReceiveRecord::Segment, 1, 100, frame) +
        receiveRecord(ReceiveRecord::Segment, 2, 100, frame) +
        receiveRecord(ReceiveRecord::End, 2), next));
    QCOMPARE(input.messages, QStringList{QStringLiteral("fresh")});
    using cact::ReceiveAdapterIssue;
    const QList<cact::ReceiveDiagnostic> issues{
        TcpIssue::GapTimeout, ReceiveAdapterIssue::StaleConnection, ReceiveAdapterIssue::StaleConnection,
        ReceiveAdapterIssue::StaleConnection};
    QCOMPARE(input.issues, issues);
}

void ReceiveTest::acceptsMaximumSegment()
{
    const auto frame = cact::fixture::frame(
        0x001f, QByteArray(TcpReassembler::MaxSegmentBytes - cact::StreamDecoder::HeaderBytes, 'x'));
    const auto segment = receiveRecord(ReceiveRecord::Segment, 1, 100, frame);
    const QByteArrayView bytes(segment);
    RecordedAdapter input;
    QVERIFY(input.adapter.feed(receiveRecord(ReceiveRecord::Start, 1, 100), Start));
    QVERIFY(input.adapter.feed(bytes.chopped(1), Start));
    QVERIFY(input.issues.isEmpty());
    QVERIFY(input.adapter.feed(bytes.last(1), Start));
    QVERIFY(input.adapter.feed(receiveRecord(ReceiveRecord::End, 1), Start));
    QCOMPARE(input.issues, QList<cact::ReceiveDiagnostic>{DecodeIssue::UnknownOpcode});
}

void ReceiveTest::rejectsInvalidHeaders_data()
{
    QTest::addColumn<QByteArray>("invalid");
    const QByteArray start = receiveRecord(ReceiveRecord::Start, 1);
    auto magic = start;
    magic[0] = 'X';
    auto version = start;
    version[4] = 2;
    auto kind = start;
    kind[5] = 4;
    auto reserved = start;
    reserved[6] = 1;
    QTest::newRow("magic") << magic;
    QTest::newRow("version") << version;
    QTest::newRow("kind") << kind;
    QTest::newRow("reserved") << reserved;
    QTest::newRow("zero-id") << receiveRecord(ReceiveRecord::Start, 0);
    QTest::newRow("start-with-body") << receiveRecord(ReceiveRecord::Start, 1, 0, "x");
    QTest::newRow("end-with-sequence") << receiveRecord(ReceiveRecord::End, 1, 10);
    QTest::newRow("end-with-body") << receiveRecord(ReceiveRecord::End, 1, 0, "x");
    QTest::newRow("empty-segment") << receiveRecord(ReceiveRecord::Segment, 1);
    auto oversized = receiveRecord(ReceiveRecord::Segment, 1);
    qToLittleEndian(quint32{65'537}, oversized.data() + 20);
    QTest::newRow("oversized-segment") << oversized;
}

void ReceiveTest::rejectsInvalidHeaders()
{
    QFETCH(QByteArray, invalid);
    const auto valid = receiveRecord(ReceiveRecord::Start, 2, 100) +
        receiveRecord(ReceiveRecord::Segment, 2, 100, cact::fixture::chatFrame("Synthetic", "sample"));
    RecordedAdapter input;
    QVERIFY(!input.adapter.feed(invalid + valid, Start));
    QVERIFY(!input.adapter.isOpen());
    QVERIFY(!input.adapter.feed(valid, Start));
    input.adapter.close();
    QVERIFY(input.messages.isEmpty());
    QCOMPARE(input.issues, QList<cact::ReceiveDiagnostic>{cact::ReceiveAdapterIssue::InvalidRecord});
}

void ReceiveTest::discardsPartialRecordAndFrameOnClose()
{
    const auto frame = cact::fixture::chatFrame("Synthetic", "sample");
    const QByteArrayView bytes(frame);
    const auto records = receiveRecord(ReceiveRecord::Start, 1, 100) +
        receiveRecord(ReceiveRecord::Segment, 1, 100, bytes.first(3)) +
        receiveRecord(ReceiveRecord::Segment, 1, 103, bytes.sliced(3)).chopped(1);
    RecordedAdapter input;
    QVERIFY(input.adapter.feed(records, Start));
    input.adapter.close();
    input.adapter.close();
    QVERIFY(input.messages.isEmpty());
    const QList<cact::ReceiveDiagnostic> issues{
        cact::ReceiveAdapterIssue::TruncatedRecord, DecodeIssue::TruncatedFrame};
    QCOMPARE(input.issues, issues);
}

} // namespace

QTEST_GUILESS_MAIN(ReceiveTest)
#include "receive_test.moc"
