#include "decoder.h"
#include "synthetic_chat.h"

#include <QtTest>

#include <limits>
#include <utility>

namespace {

using cact::ChatEvent;
using cact::DecodeIssue;
using cact::StreamDecoder;
namespace fixture = cact::fixture;

struct RecordedStream {
    explicit RecordedStream(cact::OpcodeRegistry registry = cact::candidateOpcodes())
        : decoder(std::move(registry))
    {
    }

    void feed(QByteArrayView bytes)
    {
        decoder.feed(bytes, [this](ChatEvent event) { events.append(std::move(event)); },
                     [this](DecodeIssue issue) { issues.append(issue); });
    }

    StreamDecoder decoder;
    QList<ChatEvent> events;
    QList<DecodeIssue> issues;
};

class DecoderTest final : public QObject {
    Q_OBJECT

private slots:
    void decodesLiteralLittleEndianFixture();
    void decodesMultilingualTextByteByByte();
    void acceptsEverySplitOfCombinedFrames();
    void skipsUnknownOpcodes();
    void routesRegisteredOpcodes();
    void rejectsDuplicateOrExcessRegistrations();
    void rejectsMalformedBodies_data();
    void rejectsMalformedBodies();
    void reportsIncompleteFramesAtEndOfStream();
    void discardsPartialInputOnReset();
    void stopsOnOversizedHeader_data();
    void stopsOnOversizedHeader();
    void boundsBufferAtMaximumFrameSize();
    void streamsLargeInputWithoutAccumulatingFrames();
};

void DecoderTest::decodesLiteralLittleEndianFixture()
{
    const auto literal = QByteArray::fromHex("77020d00000003004630310600486920e697a5");
    QCOMPARE(fixture::chatFrame("F01", "Hi 日"), literal);

    RecordedStream stream;
    stream.feed(literal);
    QCOMPARE(stream.events.size(), 1);
    QCOMPARE(stream.events.first().sender, QStringLiteral("F01"));
    QCOMPARE(stream.events.first().message, QStringLiteral("Hi 日"));
    QCOMPARE(stream.events.first().channel, cact::ChatChannel::Unknown);
    QCOMPARE(stream.events.first().kind, cact::MessageKind::Chat);
    QCOMPARE(stream.events.first().origin, cact::MessageOrigin::Unverified);
    QVERIFY(stream.issues.isEmpty());
    QVERIFY(!stream.decoder.finish().has_value());
}

void DecoderTest::decodesMultilingualTextByteByByte()
{
    const QString sender = QStringLiteral("Synthetic 가나다");
    const QString message = QStringLiteral("こんにちは / 안녕하세요 / bonjour 🌿\0fin");
    const auto frame = fixture::chatFrame(sender.toUtf8(), message.toUtf8());

    RecordedStream stream;
    const QByteArrayView view(frame);
    for (qsizetype offset = 0; offset < view.size(); ++offset) {
        stream.feed(view.sliced(offset, 1));
        if (offset + 1 < view.size()) {
            QVERIFY(stream.events.isEmpty());
            QCOMPARE(stream.decoder.bufferedBytes(), offset + 1);
        }
    }
    QCOMPARE(stream.events.size(), 1);
    QCOMPARE(stream.events.first().sender, sender);
    QCOMPARE(stream.events.first().message, message);
    QCOMPARE(stream.decoder.bufferedBytes(), 0);
    QVERIFY(stream.issues.isEmpty());
}

void DecoderTest::acceptsEverySplitOfCombinedFrames()
{
    const auto bytes = fixture::chatFrame("Synthetic A", "first") +
                       fixture::chatFrame("", "") +
                       fixture::chatFrame("샘플 B", "最後");
    const QByteArrayView view(bytes);

    for (qsizetype split = 0; split <= view.size(); ++split) {
        RecordedStream stream;
        stream.feed(view.first(split));
        stream.feed({});
        stream.feed(view.sliced(split));
        QCOMPARE(stream.events.size(), 3);
        QCOMPARE(stream.events.at(0).message, QStringLiteral("first"));
        QVERIFY(stream.events.at(1).sender.isEmpty());
        QVERIFY(stream.events.at(1).message.isEmpty());
        QCOMPARE(stream.events.at(2).sender, QStringLiteral("샘플 B"));
        QCOMPARE(stream.events.at(2).message, QStringLiteral("最後"));
        QVERIFY(stream.issues.isEmpty());
        QVERIFY(!stream.decoder.finish().has_value());
    }
}

void DecoderTest::skipsUnknownOpcodes()
{
    auto chatShapedUnknown = fixture::chatFrame("Synthetic alias", "omit this");
    chatShapedUnknown[0] = '\x1f';
    chatShapedUnknown[1] = '\x00';

    RecordedStream stream;
    stream.feed(chatShapedUnknown + fixture::frame(0xffff, {}) +
                fixture::frame(0x0102, QByteArray::fromHex("00ff77")) +
                fixture::chatFrame("Synthetic A", "keep this"));
    QCOMPARE(stream.issues, QList<DecodeIssue>(3, DecodeIssue::UnknownOpcode));
    QCOMPARE(stream.events.size(), 1);
    QCOMPARE(stream.events.first().message, QStringLiteral("keep this"));
    QVERIFY(!stream.decoder.needsReset());
}

void DecoderTest::routesRegisteredOpcodes()
{
    constexpr quint16 fixtureOpcode = 0xf001;
    auto registry = cact::candidateOpcodes();
    QVERIFY(registry.registerDecoder(fixtureOpcode,
        [](QByteArrayView body) -> cact::OpcodeRegistry::Result {
            return ChatEvent{QStringLiteral("Synthetic alternate"), QString::fromUtf8(body)};
        }));
    RecordedStream stream(registry);
    const auto alternateFrame = fixture::frame(fixtureOpcode, "alternate body");
    stream.feed(alternateFrame.first(5));
    QVERIFY(stream.events.isEmpty());
    stream.feed(alternateFrame.sliced(5) + fixture::chatFrame("Synthetic A", "candidate body"));
    QCOMPARE(stream.events.size(), 2);
    QCOMPARE(stream.events.at(0).message, QStringLiteral("alternate body"));
    QCOMPARE(stream.events.at(1).message, QStringLiteral("candidate body"));
    QVERIFY(stream.issues.isEmpty());

    RecordedStream defaults;
    defaults.feed(alternateFrame);
    QVERIFY(defaults.events.isEmpty());
    QCOMPARE(defaults.issues, QList<DecodeIssue>{DecodeIssue::UnknownOpcode});
}

void DecoderTest::rejectsDuplicateOrExcessRegistrations()
{
    cact::OpcodeRegistry registry;
    const auto decode = [](QByteArrayView) -> cact::OpcodeRegistry::Result {
        return DecodeIssue::InvalidNameLength;
    };
    QVERIFY(!registry.registerDecoder(0, nullptr));
    QVERIFY(registry.registerDecoder(0, decode));
    QVERIFY(!registry.registerDecoder(0, [](QByteArrayView) -> cact::OpcodeRegistry::Result {
        return DecodeIssue::InvalidUtf8;
    }));
    QCOMPARE(std::get<DecodeIssue>(registry.decode(0, {})), DecodeIssue::InvalidNameLength);

    for (std::size_t opcode = 1; opcode < cact::OpcodeRegistry::MaxDecoders; ++opcode) {
        QVERIFY(registry.registerDecoder(static_cast<quint16>(opcode), decode));
    }
    QVERIFY(!registry.registerDecoder(0xf001, decode));
    QCOMPARE(std::get<DecodeIssue>(registry.decode(0xf001, {})), DecodeIssue::UnknownOpcode);
}

void DecoderTest::rejectsMalformedBodies_data()
{
    QTest::addColumn<QByteArray>("frame");
    QTest::addColumn<DecodeIssue>("expected");
    const auto body = [](const char *hex) { return fixture::frame(0x0277, QByteArray::fromHex(hex)); };

    QTest::newRow("empty body") << body("") << DecodeIssue::InvalidNameLength;
    QTest::newRow("half name length") << body("01") << DecodeIssue::InvalidNameLength;
    QTest::newRow("name too long") << body("ffff4162") << DecodeIssue::InvalidNameLength;
    QTest::newRow("missing message length") << body("010041") << DecodeIssue::InvalidMessageLength;
    QTest::newRow("half message length") << body("01004101") << DecodeIssue::InvalidMessageLength;
    QTest::newRow("message too long") << body("010041020062") << DecodeIssue::InvalidMessageLength;
    QTest::newRow("trailing byte") << body("01004101006200") << DecodeIssue::TrailingBytes;
    QTest::newRow("stray continuation in name")
        << fixture::chatFrame(QByteArray::fromHex("80"), "sample") << DecodeIssue::InvalidUtf8;
    QTest::newRow("truncated UTF-8 in name")
        << fixture::chatFrame(QByteArray::fromHex("e381"), "sample") << DecodeIssue::InvalidUtf8;
    QTest::newRow("truncated UTF-8 in message")
        << fixture::chatFrame("Synthetic A", QByteArray::fromHex("f09f8c")) << DecodeIssue::InvalidUtf8;
    QTest::newRow("overlong UTF-8 in message")
        << fixture::chatFrame("Synthetic A", QByteArray::fromHex("c0af")) << DecodeIssue::InvalidUtf8;
    QTest::newRow("surrogate in message")
        << fixture::chatFrame("Synthetic A", QByteArray::fromHex("eda080")) << DecodeIssue::InvalidUtf8;
    QTest::newRow("out of range UTF-8 in message")
        << fixture::chatFrame("Synthetic A", QByteArray::fromHex("f4908080")) << DecodeIssue::InvalidUtf8;
}

void DecoderTest::rejectsMalformedBodies()
{
    QFETCH(QByteArray, frame);
    QFETCH(DecodeIssue, expected);

    RecordedStream stream;
    stream.feed(QByteArrayView(frame).first(frame.size() - 1));
    QVERIFY(stream.events.isEmpty());
    QVERIFY(stream.issues.isEmpty());
    stream.feed(frame.last(1) + fixture::chatFrame("Synthetic A", "after malformed body"));
    QCOMPARE(stream.issues, QList<DecodeIssue>{expected});
    QCOMPARE(stream.events.size(), 1);
    QCOMPARE(stream.events.first().message, QStringLiteral("after malformed body"));
    QVERIFY(!stream.decoder.needsReset());
    QVERIFY(!stream.decoder.finish().has_value());
}

void DecoderTest::reportsIncompleteFramesAtEndOfStream()
{
    const auto complete = fixture::chatFrame("Synthetic A", "先頭 🌿");
    const QByteArrayView view(complete);

    for (qsizetype prefix = 1; prefix < view.size(); ++prefix) {
        RecordedStream stream;
        stream.feed(complete + view.first(prefix));
        QCOMPARE(stream.events.size(), 1);
        QVERIFY(stream.issues.isEmpty());
        const auto issue = stream.decoder.finish();
        QVERIFY(issue.has_value());
        QCOMPARE(*issue, DecodeIssue::TruncatedFrame);
        QCOMPARE(stream.decoder.bufferedBytes(), 0);
        QVERIFY(!stream.decoder.finish().has_value());

        stream.feed(complete);
        QCOMPARE(stream.events.size(), 2);
        QCOMPARE(stream.events.last().message, QStringLiteral("先頭 🌿"));
    }
}

void DecoderTest::discardsPartialInputOnReset()
{
    const auto frame = fixture::chatFrame("Synthetic A", "after reset");
    RecordedStream stream;
    stream.feed(QByteArrayView(frame).first(frame.size() - 1));
    QVERIFY(stream.events.isEmpty());
    QVERIFY(stream.decoder.bufferedBytes() > 0);
    stream.decoder.reset();
    QCOMPARE(stream.decoder.bufferedBytes(), 0);
    stream.feed(frame);
    QCOMPARE(stream.events.size(), 1);
    QCOMPARE(stream.events.first().message, QStringLiteral("after reset"));
    QVERIFY(stream.issues.isEmpty());
}

void DecoderTest::stopsOnOversizedHeader_data()
{
    QTest::addColumn<quint32>("declared");
    QTest::newRow("one over limit") << static_cast<quint32>(StreamDecoder::MaxBodyBytes + 1);
    QTest::newRow("high bit") << quint32{0x80000000};
    QTest::newRow("uint32 max") << std::numeric_limits<quint32>::max();
}

void DecoderTest::stopsOnOversizedHeader()
{
    QFETCH(quint32, declared);
    const auto oversized = fixture::header(0x0277, declared);
    const auto valid = fixture::chatFrame("Synthetic A", "after oversized header");

    RecordedStream stream;
    stream.feed(oversized.first(StreamDecoder::HeaderBytes - 1));
    QVERIFY(!stream.decoder.needsReset());
    stream.feed(oversized.last(1) + valid);
    QVERIFY(stream.decoder.needsReset());
    QCOMPARE(stream.decoder.bufferedBytes(), 0);
    stream.feed(valid);
    QVERIFY(stream.events.isEmpty());
    QCOMPARE(stream.issues, QList<DecodeIssue>{DecodeIssue::BodyTooLarge});
    stream.decoder.reset();
    stream.feed(valid);
    QCOMPARE(stream.events.size(), 1);
    QCOMPARE(stream.events.first().message, QStringLiteral("after oversized header"));
    QVERIFY(!stream.decoder.finish().has_value());
}

void DecoderTest::boundsBufferAtMaximumFrameSize()
{
    const QByteArray sender(256, 'A');
    const QByteArray message(StreamDecoder::MaxBodyBytes - 4 - sender.size(), 'B');
    const auto frame = fixture::chatFrame(sender, message);
    QCOMPARE(frame.size(), StreamDecoder::MaxBufferedBytes);

    RecordedStream stream;
    const QByteArrayView view(frame);
    stream.feed(view.chopped(1));
    QCOMPARE(stream.decoder.bufferedBytes(), StreamDecoder::MaxBufferedBytes - 1);
    QVERIFY(stream.events.isEmpty());
    stream.feed(view.last(1));
    QCOMPARE(stream.decoder.bufferedBytes(), 0);
    QCOMPARE(stream.events.size(), 1);
    QCOMPARE(stream.events.first().sender.toUtf8(), sender);
    QCOMPARE(stream.events.first().message.toUtf8(), message);
    QVERIFY(stream.issues.isEmpty());
}

void DecoderTest::streamsLargeInputWithoutAccumulatingFrames()
{
    constexpr int frameCount = 20'000;
    const auto bytes = fixture::chatFrame("Synthetic A", "bulk input").repeated(frameCount);
    QVERIFY(bytes.size() > StreamDecoder::MaxBufferedBytes);

    StreamDecoder decoder;
    int events = 0;
    int issues = 0;
    decoder.feed(bytes, [&events](ChatEvent) { ++events; }, [&issues](DecodeIssue) { ++issues; });
    QCOMPARE(events, frameCount);
    QCOMPARE(issues, 0);
    QCOMPARE(decoder.bufferedBytes(), 0);
    QVERIFY(!decoder.finish().has_value());
}

} // namespace

QTEST_GUILESS_MAIN(DecoderTest)
#include "decoder_test.moc"
