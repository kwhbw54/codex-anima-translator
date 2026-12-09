#include "chat_history.h"
#include "chat_translation.h"
#include "ollama_translation.h"
#include "overlay.h"
#include "receive_adapter.h"
#include "receive_records.h"
#include "synthetic_chat.h"
#include "term_dictionary_fixture.h"
#include "translation_quantity.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

#include <chrono>
#include <utility>

namespace {

using cact::ChatHistory;
using cact::OllamaTranslationBackend;
using cact::TranslationLanguage;
using namespace std::chrono_literals;

const auto success = QByteArrayLiteral(R"({"done":true,"done_reason":"stop","message":{"role":"assistant","content":" 合成の訳文 "}})");

class LocalOllama {
public:
    struct Request {
        QByteArray requestLine;
        QJsonObject body;
        QPointer<QTcpSocket> socket;
    };

    LocalOllama()
    {
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            auto *socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QTcpSocket::readyRead, socket,
                             [this, socket, wire = QByteArray{}, recorded = false]() mutable {
                wire.append(socket->readAll());
                const auto end = wire.indexOf("\r\n\r\n");
                if (end < 0 || recorded) {
                    return;
                }
                const auto start = end + 4;
                for (const auto &header : wire.first(end).split('\n')) {
                    if (header.toLower().startsWith("content-length:")) {
                        const auto size = header.sliced(15).trimmed().toInt();
                        if (wire.size() - start >= size) {
                            const auto document = QJsonDocument::fromJson(wire.mid(start, size));
                            QVERIFY(document.isObject());
                            requests.append({wire.first(wire.indexOf("\r\n")), document.object(), socket});
                            recorded = true;
                        }
                        return;
                    }
                }
            });
        });
    }

    void respond(int index, const QByteArray &body, const QByteArray &status = "200 OK",
                 const QByteArray &headers = {})
    {
        auto *socket = requests.at(index).socket.data();
        QVERIFY(socket);
        socket->write("HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " +
                      QByteArray::number(body.size()) + "\r\nConnection: close\r\n" + headers + "\r\n" + body);
        socket->disconnectFromHost();
    }

    QTcpServer server;
    QList<Request> requests;
};

class OllamaTest final : public QObject {
    Q_OBJECT

private slots:
    void sharesOneRequestPerEvent();
    void sendsOnlyMatchingGlossaryHints();
    void keepsOriginalVisibleWhenQuantityIsUnverified();
    void verifiesJapaneseOutput_data();
    void verifiesJapaneseOutput();
    void keepsOriginalVisibleWhenOllamaStops();
    void timesOutWithAnActiveResponseAndBoundsTheQueue();
    void rejectsInvalidResponses_data();
    void rejectsInvalidResponses();
    void refusesRedirects();
    void skipsNetworkForJapaneseAndRejectedRequests();
};

void OllamaTest::sharesOneRequestPerEvent()
{
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test:1"), ollama.server.serverPort(), 5s);
    ChatHistory history;
    cact::ChatTranslation translation(history, backend);
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);

    const cact::ChatEvent event{QStringLiteral("Synthetic sender"), QStringLiteral("Meet at the next bell.")};
    QVERIFY(translation.append(event, TranslationLanguage::English));
    QVERIFY(translation.append(event, TranslationLanguage::English));
    auto *first = manager.openWindow();
    auto *second = manager.openWindow();
    QVERIFY(first && second);
    QTRY_VERIFY(first->isExposed() && second->isExposed());
    auto *left = first->findChild<cact::OverlayPreferences *>();
    auto *right = second->findChild<cact::OverlayPreferences *>();
    QVERIFY(left && right);
    QTRY_COMPARE(ollama.requests.size(), 1);
    QCOMPARE(ollama.requests.first().requestLine, QByteArrayLiteral("POST /api/chat HTTP/1.1"));
    const auto body = ollama.requests.first().body;
    QCOMPARE(body.value("model").toString(), QStringLiteral("synthetic-test:1"));
    QVERIFY(!body.value("stream").toBool(true));
    QVERIFY(!body.value("think").toBool(true));
    const auto messages = body.value("messages").toArray();
    QCOMPARE(messages.size(), 2);
    QCOMPARE(messages.at(0).toObject().value("role").toString(), QStringLiteral("system"));
    QVERIFY(messages.at(0).toObject().value("content").toString().contains(QStringLiteral("English to Japanese")));
    QCOMPARE(messages.at(1).toObject().value("role").toString(), QStringLiteral("user"));
    QCOMPARE(messages.at(1).toObject().value("content").toString(), event.message);
    QVERIFY(!QJsonDocument(body).toJson().contains(event.sender.toUtf8()));
    QVERIFY(left->index(0, 0).data(ChatHistory::TranslationPendingRole).toBool());
    QVERIFY(right->index(1, 0).data(ChatHistory::TranslationPendingRole).toBool());

    ollama.respond(0, success);
    QTRY_COMPARE(ollama.requests.size(), 2);
    QCOMPARE(ollama.requests.last().body, body);
    const auto translated = QStringLiteral("合成の訳文");
    QCOMPARE(left->index(0, 0).data(ChatHistory::TranslationRole).toString(), translated);
    QCOMPARE(right->index(0, 0).data(ChatHistory::TranslationRole).toString(), translated);
    QVERIFY(left->index(1, 0).data(ChatHistory::TranslationPendingRole).toBool());

    ollama.respond(1, success);
    QTRY_COMPARE(right->index(1, 0).data(ChatHistory::TranslationRole).toString(), translated);
    auto *third = manager.openWindow();
    QVERIFY(third);
    QTRY_VERIFY(third->isExposed());
    QCOMPARE(ollama.requests.size(), 2);
    QCOMPARE(history.rowCount(), 2);
}

void OllamaTest::sendsOnlyMatchingGlossaryHints()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("terms.sqlite"));
    QVERIFY(cact::test::writeTermDictionary(path, {
        {QStringLiteral("healing potions"), QStringLiteral("회복약"), QStringLiteral("回復薬")},
        {QStringLiteral("hidden term"), QStringLiteral("숨김"), QStringLiteral("別の用語")},
    }));
    auto dictionary = cact::TermDictionary::load(path);
    QVERIFY(dictionary);
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), ollama.server.serverPort(), 5s,
                                     std::move(*dictionary));
    QSignalSpy finished(&backend, &cact::TranslationBackend::finished);
    const auto text = QStringLiteral("Please bring two HEALING POTIONS.");
    backend.submit(backend.reserveRequestId(), {text, TranslationLanguage::English, TranslationLanguage::Japanese});
    QTRY_COMPARE(ollama.requests.size(), 1);
    const auto messages = ollama.requests.first().body.value("messages").toArray();
    const auto system = messages.at(0).toObject().value("content").toString();
    QVERIFY(system.contains(QStringLiteral("healing potions")));
    QVERIFY(system.contains(QStringLiteral("回復薬")));
    QVERIFY(!system.contains(QStringLiteral("hidden term")));
    QCOMPARE(messages.at(1).toObject().value("content").toString(), text);
    ollama.respond(0, success);
    QTRY_COMPARE(finished.size(), 1);
    QVERIFY(finished.first().at(2).toBool());
}

void OllamaTest::keepsOriginalVisibleWhenQuantityIsUnverified()
{
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), ollama.server.serverPort(), 5s);
    ChatHistory history;
    cact::ChatTranslation translation(history, backend);
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);

    const auto originalText = QStringLiteral("회복약 두 개를 주세요.");
    const auto frame = cact::fixture::chatFrame("Synthetic sender", originalText.toUtf8());
    cact::ReceiveAdapter input([&translation](cact::ChatEvent event) {
        event.origin = cact::MessageOrigin::Synthetic;
        QVERIFY(translation.append(std::move(event), TranslationLanguage::Korean));
    }, [](cact::ReceiveDiagnostic) { QFAIL("Unexpected synthetic receive diagnostic"); });
    const auto now = cact::TcpReassembler::Clock::now();
    const auto firstSegment = receiveRecord(ReceiveRecord::Segment, 1, 0, frame);
    QVERIFY(input.feed(receiveRecord(ReceiveRecord::Start, 1, 0) + firstSegment + firstSegment, now));
    QCOMPARE(history.rowCount(), 1);
    auto *window = manager.openWindow();
    QVERIFY(window);
    auto *preferences = window->findChild<cact::OverlayPreferences *>();
    QVERIFY(preferences);
    preferences->setShowOriginal(false);
    auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(view);
    QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>());
    auto *delegate = view->property("currentItem").value<QQuickItem *>();
    auto *original = delegate->findChild<QQuickItem *>(QStringLiteral("originalChatText"));
    QVERIFY(original);
    QVERIFY(!original->isVisible());

    QTRY_COMPARE(ollama.requests.size(), 1);
    ollama.respond(0, QByteArrayLiteral(
        R"({"done":true,"message":{"role":"assistant","content":"回復薬を3個ください。"}})"));
    const auto first = history.index(0, 0);
    QTRY_VERIFY(first.data(ChatHistory::TranslationFailedRole).toBool());
    QVERIFY(first.data(ChatHistory::TranslationRole).toString().isEmpty());
    QTRY_VERIFY(original->isVisible());
    QCOMPARE(original->property("text").toString(), originalText);

    QVERIFY(input.feed(receiveRecord(ReceiveRecord::Segment, 1, static_cast<quint32>(frame.size()), frame) +
                       receiveRecord(ReceiveRecord::End, 1), now));
    QTRY_COMPARE(ollama.requests.size(), 2);
    ollama.respond(1, QByteArrayLiteral(
        R"({"done":true,"message":{"role":"assistant","content":"回復薬を2個ください。"}})"));
    QTRY_COMPARE(history.index(1, 0).data(ChatHistory::TranslationRole).toString(), QStringLiteral("回復薬を2個ください。"));
    QVERIFY(first.data(ChatHistory::TranslationFailedRole).toBool());
}

void OllamaTest::verifiesJapaneseOutput_data()
{
    QTest::addColumn<QString>("response");
    QTest::addColumn<bool>("accepted");
    QTest::newRow("mixed-cyrillic") << QStringLiteral("赤いランタンを二つ привези。") << false;
    QTest::newRow("mixed-hangul") << QStringLiteral("赤いランタンを二つ 가져와。") << false;
    QTest::newRow("latin-name") << QStringLiteral("Miraに赤いランタンを二つ持ってきてください。") << true;
}

void OllamaTest::verifiesJapaneseOutput()
{
    QFETCH(QString, response);
    QFETCH(bool, accepted);
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), ollama.server.serverPort(), 5s);
    ChatHistory history;
    cact::ChatTranslation translation(history, backend);
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);
    const auto originalText = QStringLiteral("Bring two red lanterns to Mira.");
    QCOMPARE(cact::checkTranslationQuantities(originalText, TranslationLanguage::English, response),
             cact::QuantityCheck::Preserved);
    QVERIFY(translation.append({QStringLiteral("Synthetic sender"), originalText}, TranslationLanguage::English));
    auto *window = manager.openWindow();
    QVERIFY(window);
    auto *preferences = window->findChild<cact::OverlayPreferences *>();
    QVERIFY(preferences);
    preferences->setShowOriginal(false);
    auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(view);
    QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>());
    auto *delegate = view->property("currentItem").value<QQuickItem *>();
    auto *original = delegate->findChild<QQuickItem *>(QStringLiteral("originalChatText"));
    QVERIFY(original);
    QVERIFY(!original->isVisible());

    const QJsonObject message = {{"role", QStringLiteral("assistant")}, {"content", response}};
    const QJsonDocument body(QJsonObject{{"done", true}, {"message", message}});
    QTRY_COMPARE(ollama.requests.size(), 1);
    ollama.respond(0, body.toJson(QJsonDocument::Compact));
    const auto row = history.index(0, 0);
    QTRY_VERIFY(!row.data(ChatHistory::TranslationPendingRole).toBool());
    QCOMPARE(row.data(ChatHistory::TranslationFailedRole).toBool(), !accepted);
    QCOMPARE(row.data(ChatHistory::TranslationRole).toString(), accepted ? response : QString{});
    QTRY_COMPARE(original->isVisible(), !accepted);
    QCOMPARE(original->property("text").toString(), originalText);
}

void OllamaTest::keepsOriginalVisibleWhenOllamaStops()
{
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    const auto port = ollama.server.serverPort();
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), port, 5s);
    ChatHistory history;
    cact::ChatTranslation translation(history, backend);
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);

    const cact::ChatEvent event{QStringLiteral("Synthetic sender"), QStringLiteral("광장에서 만나요.")};
    QVERIFY(translation.append(event, TranslationLanguage::Korean));
    auto *window = manager.openWindow();
    QVERIFY(window);
    auto *preferences = window->findChild<cact::OverlayPreferences *>();
    QVERIFY(preferences);
    preferences->setShowOriginal(false);
    auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(view);
    QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>());
    auto *delegate = view->property("currentItem").value<QQuickItem *>();
    auto *original = delegate->findChild<QQuickItem *>(QStringLiteral("originalChatText"));
    QVERIFY(original);
    QVERIFY(!original->isVisible());
    QTRY_COMPARE(ollama.requests.size(), 1);
    const auto messages = ollama.requests.first().body.value("messages").toArray();
    QVERIFY(messages.at(0).toObject().value("content").toString().contains(QStringLiteral("Korean to Japanese")));

    ollama.server.close();
    QVERIFY(ollama.requests.first().socket);
    ollama.requests.first().socket->abort();
    const auto entry = history.index(0, 0);
    QTRY_VERIFY(entry.data(ChatHistory::TranslationFailedRole).toBool());
    QVERIFY(!entry.data(ChatHistory::TranslationPendingRole).toBool());
    QVERIFY(entry.data(ChatHistory::TranslationRole).toString().isEmpty());
    QTRY_VERIFY(original->isVisible());
    QCOMPARE(original->property("text").toString(), event.message);
    QVERIFY(!preferences->showOriginal());

    // A new message fails promptly while the service is still stopped.
    QVERIFY(translation.append(event, TranslationLanguage::Korean));
    QTRY_VERIFY_WITH_TIMEOUT(history.index(1, 0).data(ChatHistory::TranslationFailedRole).toBool(), 2000);
    QCOMPARE(ollama.requests.size(), 1);

    QVERIFY(ollama.server.listen(QHostAddress::LocalHost, port));
    QVERIFY(translation.append(event, TranslationLanguage::Korean));
    QTRY_COMPARE(ollama.requests.size(), 2);
    ollama.respond(1, success);
    QTRY_COMPARE(history.index(2, 0).data(ChatHistory::TranslationRole).toString(), QStringLiteral("合成の訳文"));
    QVERIFY(entry.data(ChatHistory::TranslationFailedRole).toBool());
}

void OllamaTest::timesOutWithAnActiveResponseAndBoundsTheQueue()
{
    constexpr auto timeout = 500ms;
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), ollama.server.serverPort(), timeout);
    const cact::TranslationRequest request{QStringLiteral("Synthetic text"), TranslationLanguage::English,
                                           TranslationLanguage::Japanese};
    QSignalSpy finished(&backend, &cact::TranslationBackend::finished);
    QElapsedTimer elapsed;
    elapsed.start();
    for (qsizetype i = 0; i <= OllamaTranslationBackend::MaxPendingRequests; ++i) {
        backend.submit(backend.reserveRequestId(), request);
    }
    QCOMPARE(finished.size(), 1);
    QCOMPARE(finished.first().at(0).toULongLong(), static_cast<quint64>(OllamaTranslationBackend::MaxPendingRequests));
    QVERIFY(!finished.first().at(2).toBool());
    QTRY_COMPARE(ollama.requests.size(), 1);

    QPointer<QTcpSocket> peer = ollama.requests.first().socket;
    QVERIFY(peer);
    peer->write("HTTP/1.1 200 OK\r\nContent-Length: 400\r\n\r\n{");
    QTimer timer;
    connect(&timer, &QTimer::timeout, &timer, [peer] {
        if (peer) {
            peer->write(" ");
        }
    });
    timer.start(30ms);
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), OllamaTranslationBackend::MaxPendingRequests + 1, 2000);
    QVERIFY(elapsed.elapsed() >= timeout.count());
    QSet<quint64> seen;
    for (const auto &result : std::as_const(finished)) {
        seen.insert(result.at(0).toULongLong());
        QVERIFY(!result.at(2).toBool());
        QVERIFY(result.at(1).toString().isEmpty());
    }
    QCOMPARE(seen.size(), finished.size());
}

void OllamaTest::rejectsInvalidResponses_data()
{
    QTest::addColumn<QByteArray>("body");
    QTest::addColumn<QByteArray>("status");

    QTest::newRow("missing model") << QByteArrayLiteral(R"({"error":"model not found"})") << QByteArray("404 Not Found");
    QTest::newRow("invalid JSON") << QByteArray("{invalid") << QByteArray("200 OK");
    QTest::newRow("incomplete") << QByteArrayLiteral(R"({"done":false,"message":{"role":"assistant","content":"partial"}})")
                                << QByteArray("200 OK");
    QTest::newRow("generation limit") << QByteArrayLiteral(R"({"done":true,"done_reason":"length","message":{"role":"assistant","content":"partial"}})")
                                     << QByteArray("200 OK");
    QTest::newRow("oversized") << (success + QByteArray(OllamaTranslationBackend::MaxResponseBytes, ' '))
                               << QByteArray("200 OK");
}

void OllamaTest::rejectsInvalidResponses()
{
    QFETCH(QByteArray, body);
    QFETCH(QByteArray, status);
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), ollama.server.serverPort(), 4s);
    QSignalSpy finished(&backend, &cact::TranslationBackend::finished);
    const cact::TranslationRequest request{QStringLiteral("Synthetic text"), TranslationLanguage::English,
                                           TranslationLanguage::Japanese};
    backend.submit(backend.reserveRequestId(), request);
    QTRY_COMPARE(ollama.requests.size(), 1);
    ollama.respond(0, body, status);
    QTRY_COMPARE(finished.size(), 1);
    QVERIFY(!finished.first().at(2).toBool());

    // The next event can still use the connection after an error or an aborted response.
    backend.submit(backend.reserveRequestId(), request);
    QTRY_COMPARE(ollama.requests.size(), 2);
    ollama.respond(1, success);
    QTRY_COMPARE(finished.size(), 2);
    QVERIFY(finished.last().at(2).toBool());
}

void OllamaTest::refusesRedirects()
{
    LocalOllama ollama;
    LocalOllama other;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    QVERIFY(other.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), ollama.server.serverPort(), 4s);
    QSignalSpy finished(&backend, &cact::TranslationBackend::finished);
    backend.submit(backend.reserveRequestId(), {QStringLiteral("Synthetic text"), TranslationLanguage::English,
                                                TranslationLanguage::Japanese});
    QTRY_COMPARE(ollama.requests.size(), 1);
    ollama.respond(0, {}, "307 Temporary Redirect",
                   "Location: http://127.0.0.1:" + QByteArray::number(other.server.serverPort()) + "/api/chat\r\n");
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 2000);
    QVERIFY(!finished.first().at(2).toBool());
    QVERIFY(other.requests.isEmpty());
}

void OllamaTest::skipsNetworkForJapaneseAndRejectedRequests()
{
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    QVERIFY(!OllamaTranslationBackend::isLocalModelName(QStringLiteral("test:cloud")));
    QVERIFY(!OllamaTranslationBackend::isLocalModelName(QStringLiteral("test:large-cloud")));
    QVERIFY(!OllamaTranslationBackend::isLocalModelName(QStringLiteral("https://example.invalid/model")));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), ollama.server.serverPort(), 4s);
    QSignalSpy finished(&backend, &cact::TranslationBackend::finished);
    const auto text = QStringLiteral("広場で会いましょう。");
    backend.submit(backend.reserveRequestId(), {text, TranslationLanguage::Japanese, TranslationLanguage::Japanese});
    const QString tooLong(OllamaTranslationBackend::MaxRequestBytes, u'語');
    backend.submit(backend.reserveRequestId(), {tooLong, TranslationLanguage::Korean, TranslationLanguage::Japanese});
    QCOMPARE(finished.size(), 2);
    QCOMPARE(finished.first().at(1).toString(), text);
    QVERIFY(finished.first().at(2).toBool());
    QVERIFY(!finished.last().at(2).toBool());
    QVERIFY(ollama.requests.isEmpty());
}

} // namespace

QTEST_MAIN(OllamaTest)
#include "ollama_test.moc"
