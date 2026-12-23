#include "chat_history.h"
#include "chat_translation.h"
#include "diagnostic_log.h"
#include "local_translation_server.h"
#include "openai_connection.h"
#include "outgoing_translation.h"

#include <QJsonArray>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

namespace {

using namespace cact;
using test::LocalTranslationServer;

QUrl localEndpoint(const LocalTranslationServer &service)
{
    return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(service.server.serverPort()));
}

QByteArray reply(const QString &text)
{
    const QJsonArray parts{QJsonObject{{"thought", true}, {"text", "not part of the translation"}},
                           QJsonObject{{"text", text}}};
    const QJsonObject content{{"role", "model"}, {"parts", parts}};
    const QJsonObject candidate{{"finishReason", "STOP"}, {"content", content}};
    return QJsonDocument(QJsonObject{{"candidates", QJsonArray{candidate}}}).toJson(QJsonDocument::Compact);
}

class SyntheticLocal final : public TranslationBackend {
public:
    void submit(quint64 id, TranslationRequest request) override
    {
        requests.append(request.text);
        emit finished(id, QStringLiteral("ローカル訳"), true);
    }
    QStringList requests;
};

class GeminiTranslationTest final : public QObject {
    Q_OBJECT

private slots:
    void translatesAndIsolatesProviders_data()
    {
        QTest::addColumn<bool>("cloudOnly");
        QTest::newRow("local enabled") << false;
        QTest::newRow("cloud only") << true;
    }

    void translatesAndIsolatesProviders()
    {
        QFETCH(bool, cloudOnly);
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        LocalTranslationServer server;
        QVERIFY(server.server.listen(QHostAddress::LocalHost));
        OpenAiConnection connection(profile.path(), {}, nullptr, cloudOnly, localEndpoint(server));
        connection.setPrivateChatTranslationEnabled(true);
        ChatHistory history;
        SyntheticLocal local;
        TranslationBackend *primary = cloudOnly ? connection.backend() : &local;
        ChatTranslation translation(history, *primary, nullptr, cloudOnly ? nullptr : connection.backend(),
            cloudOnly ? ChatTranslation::Routing::ChatGptOnly : ChatTranslation::Routing::Local);
        connection.bindTranslation(translation);
        connection.useGeminiKey(QStringLiteral("sk-not-a-google-key"), false);
        QVERIFY(!connection.connected());
        connection.useGeminiKey(QStringLiteral("synthetic-gemini-key"), false);
        QVERIFY(connection.connected() && connection.geminiSelected());
        QVERIFY(!connection.privateChatTranslationEnabled());
        connection.testTranslation();
        QVERIFY(connection.testingTranslation());
        QTRY_COMPARE(server.requests.size(), 1);
        const auto &test = server.requests.first();
        QCOMPARE(test.requestLine, QByteArrayLiteral("POST /v1beta/models/gemini-3.5-flash-lite:generateContent HTTP/1.1"));
        QVERIFY(test.headers.toLower().contains("x-goog-api-key: synthetic-gemini-key"));
        QVERIFY(!test.headers.toLower().contains("authorization:"));
        QVERIFY(!QJsonDocument(test.body).toJson().contains("synthetic-gemini-key"));
        server.respond(0, reply(QStringLiteral("北門に集合してください。")));
        QTRY_VERIFY(!connection.testingTranslation());
        QVERIFY(connection.status().contains(QStringLiteral("接続テスト成功")));
        for (const auto channel : {ChatChannel::Whisper, ChatChannel::Party, ChatChannel::Guild, ChatChannel::Mail}) {
            QVERIFY(translation.appendReceivedChat({{}, QStringLiteral("Synthetic private message."), channel,
                                                    MessageKind::Chat, MessageOrigin::Server}));
        }
        QVERIFY(translation.appendReceivedChat({{}, QStringLiteral("gracias"), ChatChannel::World,
                                                MessageKind::Chat, MessageOrigin::Server}));
        const auto source = QStringLiteral("북문에서 기다릴게요.");
        QVERIFY(translation.appendReceivedChat({QStringLiteral("PrivateSender"), source, ChatChannel::World,
                                                MessageKind::Chat, MessageOrigin::Server}));
        QTRY_COMPARE(server.requests.size(), 2);
        const QStringList expectedLocal = cloudOnly ? QStringList{} : QStringList{QStringLiteral("Synthetic private message.")};
        QCOMPARE(local.requests, expectedLocal);
        const auto &body = server.requests.at(1).body;
        QVERIFY(body.value("systemInstruction").toObject().value("parts").toArray()
                    .first().toObject().value("text").toString().contains(u"MMORPGのチャットの翻訳"));
        const auto contents = body.value("contents").toArray();
        QCOMPARE(contents.size(), 1);
        QCOMPARE(contents.first().toObject().value("parts").toArray().first().toObject().value("text").toString(), source);
        QVERIFY(!QJsonDocument(body).toJson().contains("PrivateSender"));
        QVERIFY(!QJsonDocument(body).toJson().contains("Synthetic private"));
        const auto japanese = QStringLiteral("北門で待っています。");
        server.respond(1, reply(japanese));
        QTRY_COMPARE(history.index(history.rowCount() - 1, 0).data(ChatHistory::TranslationRole).toString(), japanese);

        OutgoingTranslation outgoing(connection);
        QVERIFY(outgoing.style().save(4, 3, QStringLiteral("No emoji")).isEmpty());
        outgoing.setTargetIndex(2);
        outgoing.translate(japanese);
        QTRY_COMPARE(server.requests.size(), 3);
        QVERIFY(QJsonDocument(server.requests.last().body).toJson().contains("into Korean"));
        const auto sent = server.requests.last().body;
        const auto instructions = sent.value("systemInstruction").toObject().value("parts").toArray()
            .first().toObject().value("text").toString();
        QVERIFY(instructions.contains(u"Yo, bro!") && instructions.contains(u"No emoji"));
        QVERIFY(instructions.contains(u"MMORPGのチャットの翻訳"));
        QVERIFY(instructions.contains(OutgoingTranslationFormat));
        QCOMPARE(sent.value("contents").toArray().first().toObject().value("parts").toArray()
                     .first().toObject().value("text").toString(), japanese);
        server.respond(2, reply(source));
        QTRY_COMPARE(outgoing.translation(), source);
        connection.disconnectGemini();
        QVERIFY(!connection.connected() && !connection.geminiSelected());
        QCOMPARE(connection.privateChatTranslationEnabled(), cloudOnly);
        QCOMPARE(server.requests.size(), 3);
    }

    void savesRestoresAndRemovesOnlyTheGeminiKey()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        QFile helper(profile.filePath(QStringLiteral("test.py")));
        QVERIFY(helper.open(QIODevice::WriteOnly));
        const auto script = QByteArrayLiteral(R"PY(import json, sys
from pathlib import Path
assert len(sys.argv) == 3
marker = Path(sys.argv[2]) / "stored"
token = "synthetic" + "-saved-key"
if sys.argv[1] == "save-gemini-key":
    assert sys.stdin.buffer.read() == token.encode()
    marker.touch()
elif sys.argv[1] == "load-gemini-key":
    assert marker.exists()
elif sys.argv[1] == "remove-gemini-key":
    marker.unlink()
    print(json.dumps({"provider":"gemini-removed"}))
    sys.exit(0)
else:
    sys.exit(1)
print(json.dumps({"provider":"gemini", "token":token}))
)PY");
        QCOMPARE(helper.write(script), script.size());
        helper.close();
        LocalTranslationServer server;
        QVERIFY(server.server.listen(QHostAddress::LocalHost));
        {
            OpenAiConnection first(profile.path(), helper.fileName(), nullptr, true, localEndpoint(server));
            if (!first.canRemember()) {
                QSKIP("No credential helper available");
            }
            first.useGeminiKey(QStringLiteral("synthetic-saved-key"), true);
            QTRY_VERIFY(first.connected() && !first.busy());
        }
        QFile settings(profile.filePath(QStringLiteral("openai.ini")));
        QVERIFY(settings.open(QIODevice::ReadOnly));
        QVERIFY(!settings.readAll().contains("synthetic-saved-key"));
        settings.close();
        OpenAiConnection restored(profile.path(), helper.fileName(), nullptr, false, localEndpoint(server));
        ChatHistory history;
        OpenAiTranslationBackend offline({});
        ChatTranslation translation(history, offline, nullptr, restored.backend());
        restored.bindTranslation(translation);
        restored.restore(false, "synthetic-unrelated-key");
        QVERIFY(restored.restoring());
        QVERIFY(translation.appendReceivedChat({{}, QStringLiteral("Wait near the gate."),
            ChatChannel::World, MessageKind::Chat, MessageOrigin::Server}));
        QVERIFY(history.index(0, 0).data(ChatHistory::TranslationPendingRole).toBool());
        QTRY_VERIFY(restored.connected() && restored.geminiSelected());
        QTRY_COMPARE(server.requests.size(), 1);
        QVERIFY(server.requests.first().headers.toLower().contains("x-goog-api-key: synthetic-saved-key"));
        QVERIFY(!server.requests.first().headers.contains("synthetic-unrelated-key"));
        server.respond(0, reply(QStringLiteral("門のそばで待ってください。")));
        QTRY_COMPARE(history.index(0, 0).data(ChatHistory::TranslationRole).toString(),
                     QStringLiteral("門のそばで待ってください。"));
        restored.useApiKey(QStringLiteral("sk-synthetic-key"), false);
        QVERIFY(restored.connected() && !restored.geminiSelected() && restored.geminiStored());
        restored.useSavedGeminiKey();
        QVERIFY(!restored.restoring());
        QTRY_VERIFY(!restored.busy() && restored.connected() && restored.geminiSelected());
        restored.disconnectGemini();
        QTRY_VERIFY(!restored.busy() && !restored.connected());
        QVERIFY(!restored.geminiStored());
        restored.useGeminiKey(QStringLiteral("synthetic-saved-key"), true);
        QTRY_VERIFY(!restored.busy() && restored.geminiStored());
        restored.useApiKey(QStringLiteral("sk-synthetic-key"), false);
        restored.disconnectGemini();
        QTRY_VERIFY(!restored.busy() && !restored.geminiStored());
        QVERIFY(restored.connected() && !restored.geminiSelected());
        QCOMPARE(server.requests.size(), 1);
        QVERIFY(!QFile::exists(profile.filePath(QStringLiteral("stored"))));
        OpenAiConnection after(profile.path(), helper.fileName());
        after.restore(false, {});
        QVERIFY(!after.geminiSelected() && !after.busy() && !after.connected());
    }

    void handlesLimitsBlocksAndRejectedCredentials()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        const auto log = profile.filePath(QStringLiteral("test.log"));
        DiagnosticLog diagnostics(log);
        LocalTranslationServer server;
        QVERIFY(server.server.listen(QHostAddress::LocalHost));
        OpenAiConnection connection(profile.path(), {}, nullptr, false, localEndpoint(server));
        connection.useGeminiKey(QStringLiteral("synthetic-google-secret"), false);
        QSignalSpy prompt(&connection, &OpenAiConnection::connectionRequested);
        const auto error = QByteArrayLiteral(R"({"error":{"message":"synthetic-google-secret"}})");
        connection.testTranslation();
        QTRY_COMPARE(server.requests.size(), 1);
        server.respond(0, error, "429 Too Many Requests");
        QTRY_VERIFY(!connection.testingTranslation());
        QVERIFY(connection.connected());
        QVERIFY(connection.status().contains(QStringLiteral("429")));
        connection.testTranslation();
        QTRY_COMPARE(server.requests.size(), 2);
        server.respond(1, reply(QStringLiteral("不完全な訳文")).replace("STOP", "MAX_TOKENS"));
        QTRY_VERIFY(!connection.testingTranslation());
        QVERIFY(!connection.status().contains(QStringLiteral("不完全な訳文")));
        connection.testTranslation();
        QTRY_COMPARE(server.requests.size(), 3);
        server.respond(2, error, "403 Forbidden");
        QTRY_VERIFY(!connection.testingTranslation());
        QVERIFY(!connection.connected());
        QCOMPARE(prompt.size(), 1);
        QVERIFY(connection.status().contains(QStringLiteral("403")));
        QVERIFY(!connection.status().contains(QStringLiteral("synthetic-google-secret")));
        connection.useGeminiKey(QStringLiteral("synthetic-google-secret"), false);
        connection.testTranslation();
        QTRY_COMPARE(server.requests.size(), 4);
        server.respond(3, error, "400 Bad Request");
        QTRY_VERIFY(!connection.testingTranslation());
        QVERIFY(connection.connected());
        connection.testTranslation();
        QTRY_COMPARE(server.requests.size(), 5);
        server.respond(4, R"({"error":{"details":[{"reason":"API_KEY_INVALID"}]}})", "400 Bad Request");
        QTRY_VERIFY(!connection.testingTranslation());
        QVERIFY(!connection.connected());
        QCOMPARE(prompt.size(), 2);
        QVERIFY(connection.status().contains(QStringLiteral("認証を拒否")));
        QFile results(log);
        QVERIFY(results.open(QIODevice::ReadOnly));
        QVERIFY(!results.readAll().contains("synthetic-google-secret"));
    }

    void rejectsInvalidEndpointsAndReplacedKeys()
    {
        GeminiTranslationBackend invalid(QUrl(QStringLiteral("https://example.invalid")));
        QVERIFY(!invalid.setApiKey("test"));
        LocalTranslationServer server;
        QVERIFY(server.server.listen(QHostAddress::LocalHost));
        GeminiTranslationBackend backend(localEndpoint(server));
        QVERIFY(!backend.setApiKey("key\nvalue"));
        QVERIFY(backend.setApiKey("first-synthetic-key"));
        QSignalSpy finished(&backend, &TranslationBackend::finished);
        const TranslationRequest request{QStringLiteral("Wait by the gate."), TranslationLanguage::English,
                                         TranslationLanguage::Japanese};
        backend.submit(backend.reserveRequestId(), request);
        backend.submit(backend.reserveRequestId(), request);
        QTRY_COMPARE(server.requests.size(), 1);
        QVERIFY(backend.setApiKey("second-synthetic-key"));
        server.respond(0, reply(QStringLiteral("古い訳文")));
        QTRY_COMPARE(finished.size(), 2);
        for (const auto &event : finished) {
            QVERIFY(!event.at(2).toBool());
        }
        QCOMPARE(server.requests.size(), 1);
        QVERIFY(backend.isAvailable());
    }
};

} // namespace

QTEST_GUILESS_MAIN(GeminiTranslationTest)
#include "gemini_translation_test.moc"
