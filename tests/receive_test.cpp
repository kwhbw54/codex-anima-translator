#include "chat_stream.h"
#include "synthetic_chat.h"

#include <QtTest/QTest>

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
    void dropsPartialFrameOnEndAndTimeout();
    void requiresNewConnectionAfterOversizedFrame();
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

} // namespace

QTEST_GUILESS_MAIN(ReceiveTest)
#include "receive_test.moc"
