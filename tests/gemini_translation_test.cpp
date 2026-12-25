#include "chat_history.h"
#include "chat_translation.h"
#include "diagnostic_log.h"
#include "local_translation_server.h"
#include "openai_connection.h"
#include "outgoing_translation.h"
#include "receive_pipe.h"
#include "term_dictionary.h"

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
        if (delayed) {
            pendingId = id;
        } else {
            emit finished(id, QStringLiteral("ローカル訳"), true);
        }
    }
    bool delayed = false;
    quint64 pendingId = 0;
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
        translation.setTranslationChannels(1u << static_cast<int>(ChatChannel::World));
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
        QVERIFY(local.requests.isEmpty());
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

        const TermDictionary dictionary;
        connection.setDictionary(dictionary);
        OutgoingTranslation outgoing(connection);
        QVERIFY(outgoing.style().save(4, 3, QStringLiteral("No emoji")).isEmpty());
        outgoing.setTargetIndex(2);
        const auto draft = QStringLiteral("猛毒の") + japanese;
        outgoing.translate(draft);
        QTRY_COMPARE(server.requests.size(), 3);
        QVERIFY(QJsonDocument(server.requests.last().body).toJson().contains("into Korean"));
        const auto sent = server.requests.last().body;
        const auto instructions = sent.value("systemInstruction").toObject().value("parts").toArray()
            .first().toObject().value("text").toString();
        QVERIFY(instructions.contains(u"Yo, bro!") && instructions.contains(u"No emoji"));
        QVERIFY(instructions.contains(u"MMORPGのチャットの翻訳"));
        QVERIFY(instructions.contains(OutgoingTranslationFormat));
        QVERIFY(instructions.contains(u"\"target\":\"맹독\""));
        QCOMPARE(sent.value("contents").toArray().first().toObject().value("parts").toArray()
                     .first().toObject().value("text").toString(), draft);
        server.respond(2, reply(source));
        QTRY_COMPARE(outgoing.translation(), source);
        connection.disconnectGemini();
        QVERIFY(!connection.connected() && !connection.geminiSelected());
        QCOMPARE(server.requests.size(), 3);
    }

    void geminiFallbackFollowsFiltersAfterLocalFailure()
    {
        QTemporaryDir profile;
        LocalTranslationServer server;
        QVERIFY(server.server.listen(QHostAddress::LocalHost));
        OpenAiConnection connection(profile.path(), {}, nullptr, false, localEndpoint(server));
        SyntheticLocal local;
        ChatHistory history;
        ChatTranslation translation(history, local, nullptr, connection.backend());
        connection.bindTranslation(translation);
        connection.useGeminiKey(QStringLiteral("synthetic-one"), false);
        QVERIFY(!connection.geminiFallback());
        connection.setGeminiFallback(true);
        QVERIFY(connection.geminiFallback());
        const auto receive = [&](ChatChannel channel, const QString &text) {
            return translation.appendReceivedChat({QStringLiteral("SyntheticSender"), text, channel,
                                                   MessageKind::Chat, MessageOrigin::Server});
        };
        QVERIFY(receive(ChatChannel::World, QStringLiteral("Local success.")));
        QCOMPARE(history.index(0, 0).data(ChatHistory::TranslationRole).toString(), QStringLiteral("ローカル訳"));
        local.delayed = true;
        QVERIFY(receive(ChatChannel::Party, QStringLiteral("Private party.")));
        QCOMPARE(local.requests.size(), 2);
        translation.setTranslationChannels(1u << static_cast<int>(ChatChannel::World));
        emit local.finished(local.pendingId, {}, false);
        QVERIFY(receive(ChatChannel::World, QStringLiteral("Previous key.")));
        connection.useGeminiKey(QStringLiteral("synthetic-two"), false);
        QVERIFY(!connection.geminiFallback());
        connection.setGeminiFallback(true);
        emit local.finished(local.pendingId, {}, false);
        QVERIFY(receive(ChatChannel::World, QStringLiteral("Wait by the south gate.")));
        QCOMPARE(local.requests.size(), 4);
        emit local.finished(local.pendingId, {}, false);
        QTRY_COMPARE(server.requests.size(), 1);
        const auto &request = server.requests.first();
        QVERIFY(request.headers.toLower().contains("x-goog-api-key: synthetic-two"));
        const auto body = QJsonDocument(request.body).toJson();
        QVERIFY(body.contains("Wait by the south gate."));
        QVERIFY(!body.contains("SyntheticSender") && !body.contains("Private party") && !body.contains("Previous key"));
        const auto result = QStringLiteral("南門で待ってください。");
        server.respond(0, reply(result));
        QTRY_COMPARE(history.index(3, 0).data(ChatHistory::TranslationRole).toString(), result);
        QCOMPARE(server.requests.size(), 1);
    }

    void windowsGeminiUsesOverlayChannelsAcrossKeys()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        LocalTranslationServer server;
        QVERIFY(server.server.listen(QHostAddress::LocalHost));
        OpenAiConnection connection(profile.path(), {}, nullptr, true, localEndpoint(server));
        ChatHistory history;
        ChatTranslation translation(history, connection, nullptr, nullptr, ChatTranslation::Routing::ChatGptOnly);
        connection.bindTranslation(translation);
        ReceivePipe receiver([&](ChatEvent event) {
            QVERIFY(translation.appendReceivedChat(std::move(event)));
        }, ReceivePipe::Mode::PublicChatLines);
        connection.useGeminiKey(QStringLiteral("synthetic-first"), false);
        connection.setGeminiFallback(true);
        QVERIFY(!connection.geminiFallback());
        const auto packet = [](const QString &channel) {
            return QJsonDocument(QJsonObject{{"channel", channel}, {"sender", "SyntheticSender"},
                                             {"message", "Wait near the gate."}, {"source", "packet"}})
                       .toJson(QJsonDocument::Compact) + '\n';
        };
        translation.setTranslationChannels(0);
        QVERIFY(receiver.feedPublicChatLines(packet(QStringLiteral("party"))));
        QVERIFY(history.index(0, 0).data(ChatHistory::OriginalOnlyRole).toBool());
        translation.setTranslationChannels(~0u);
        QVERIFY(translation.appendReceivedChat({{}, QStringLiteral("Unverified player."), ChatChannel::Party,
                                               MessageKind::Chat, MessageOrigin::Unverified}));
        QVERIFY(translation.appendReceivedChat({{}, QStringLiteral("Excluded mail."), ChatChannel::Mail,
                                               MessageKind::Mail, MessageOrigin::Server}));
        QCOMPARE(connection.modelNames().size(), 3);
        connection.selectModel(2);
        QCOMPARE(connection.selectedModelIndex(), 2);
        int count = 0;
        for (const auto &channel : {QStringLiteral("party"), QStringLiteral("guild"), QStringLiteral("whisper")}) {
            QVERIFY(receiver.feedPublicChatLines(packet(channel)));
            ++count;
            QTRY_COMPARE(server.requests.size(), count);
            const auto &request = server.requests.last();
            QVERIFY(request.requestLine.contains("gemini-3.8-flash:generateContent"));
            const auto body = QJsonDocument(request.body).toJson();
            QVERIFY(body.contains("Wait near the gate."));
            QVERIFY(!body.contains("SyntheticSender") && !body.contains("Excluded mail") && !body.contains("Unverified player"));
            const auto japanese = QStringLiteral("門のそばで待ってください。");
            server.respond(count - 1, reply(japanese));
            QTRY_COMPARE(history.index(history.rowCount() - 1, 0).data(ChatHistory::TranslationRole).toString(), japanese);
        }
        QVERIFY(receiver.feedPublicChatLines(packet(QStringLiteral("party")) + packet(QStringLiteral("guild"))));
        QTRY_COMPARE(server.requests.size(), count + 1);
        translation.setTranslationChannels(0);
        for (int row = history.rowCount() - 2; row < history.rowCount(); ++row) {
            QVERIFY(!history.index(row, 0).data(ChatHistory::TranslationPendingRole).toBool());
        }
        connection.useGeminiKey(QStringLiteral("synthetic-second"), false);
        QCOMPARE(connection.selectedModelIndex(), 0);
        QVERIFY(receiver.feedPublicChatLines(packet(QStringLiteral("whisper"))));
        QVERIFY(history.index(history.rowCount() - 1, 0).data(ChatHistory::OriginalOnlyRole).toBool());
        QCOMPARE(server.requests.size(), count + 1);
        connection.disconnectGemini();
    }

    void upgradeIgnoresLegacyPerProviderSettings()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        {
            QSettings settings(profile.filePath(QStringLiteral("openai.ini")), QSettings::IniFormat);
            settings.setValue("openai/provider", "gemini");
            settings.setValue("openai/enabled", true);
            settings.setValue("gemini/saved", true);
            settings.setValue("accounts/gemini/translatePrivateChat", false);
            settings.setValue("openai/translatePrivateChat", true);
        }
        QFile helper(profile.filePath(QStringLiteral("helper.py")));
        QVERIFY(helper.open(QIODevice::WriteOnly));
        helper.write(R"PY(import json, sys
assert sys.argv[1] == "load-gemini-key"
print(json.dumps({"provider":"gemini","token":"synthetic-legacy-secret"}))
)PY");
        helper.close();
        const auto logPath = profile.filePath(QStringLiteral("test.log"));
        DiagnosticLog diagnostics(logPath);
        QVERIFY(diagnostics.isEnabled());
        LocalTranslationServer server;
        QVERIFY(server.server.listen(QHostAddress::LocalHost));
        OpenAiConnection connection(profile.path(), helper.fileName(), nullptr, true, localEndpoint(server));
        if (!connection.canRemember()) {
            QSKIP("No credential helper available");
        }
        ChatHistory history;
        ChatTranslation translation(history, connection, nullptr, nullptr, ChatTranslation::Routing::ChatGptOnly);
        connection.bindTranslation(translation);
        const auto receive = [&] {
            return translation.appendReceivedChat({QStringLiteral("SyntheticSender"), QStringLiteral("Wait near the tower."),
                ChatChannel::Party, MessageKind::Chat, MessageOrigin::Server});
        };
        connection.restore(true, {});
        QVERIFY(receive());
        QVERIFY(history.index(0, 0).data(ChatHistory::TranslationPendingRole).toBool());
        translation.setTranslationChannels(0);
        QTRY_VERIFY(connection.connected() && !connection.busy());
        QVERIFY(receive());
        QVERIFY(server.requests.isEmpty());
        translation.setTranslationChannels(~0u);
        QVERIFY(receive());
        QTRY_COMPARE(server.requests.size(), 1);
        const auto translated = QStringLiteral("塔の近くで待って。");
        server.respond(0, reply(translated));
        QTRY_COMPARE(history.index(2, 0).data(ChatHistory::TranslationRole).toString(), translated);
        QFile log(logPath);
        QVERIFY(log.open(QIODevice::ReadOnly));
        const auto lines = log.readAll();
        QVERIFY(lines.contains("CACT version=" + DiagnosticLog::version().toUtf8()));
        QVERIFY(lines.contains("Gemini key operation=restore result=ok"));
        QVERIFY(lines.contains("reason=overlay_filter"));
        QVERIFY(!lines.contains("synthetic-legacy-secret") && !lines.contains("SyntheticSender") &&
                !lines.contains("Wait near the tower.") && !lines.contains(profile.path().toUtf8()));
    }

    void geminiRegistrationsKeepSeparateModels()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        QFile helper(profile.filePath(QStringLiteral("helper.py")));
        QVERIFY(helper.open(QIODevice::WriteOnly));
        const auto script = QByteArrayLiteral(R"PY(import json, sys
from pathlib import Path
profile = Path(sys.argv[2])
profile.mkdir(exist_ok=True)
marker = profile / "registration"
if sys.argv[1] == "save-gemini-key":
    marker.touch()
elif sys.argv[1] == "remove-gemini-key":
    marker.unlink()
    print(json.dumps({"provider":"gemini-removed"}))
    sys.exit(0)
assert marker.is_file()
print(json.dumps({"provider":"gemini", "token":"mock-a" if not profile.name.startswith("gemini-") else "mock-b"}))
)PY");
        QCOMPARE(helper.write(script), script.size());
        helper.close();
        LocalTranslationServer server;
        QVERIFY(server.server.listen(QHostAddress::LocalHost));
        {
            OpenAiConnection connection(profile.path(), helper.fileName(), nullptr, true, localEndpoint(server));
            if (!connection.canRemember()) {
                QSKIP("No credential helper available");
            }
            connection.useGeminiKey(QStringLiteral("mock-a"), true);
            QTRY_VERIFY(connection.connected() && !connection.busy());
            connection.selectModel(1);
            connection.useGeminiKey(QStringLiteral("mock-b"), true);
            QTRY_VERIFY(!connection.busy());
            QCOMPARE(connection.geminiKeyNames().size(), 2);
            QCOMPARE(connection.activeGeminiKeyIndex(), 1);
            QCOMPARE(connection.selectedModelIndex(), 0);
            connection.selectSavedGeminiKey(0);
            QTRY_VERIFY(!connection.busy());
            QCOMPARE(connection.selectedModelIndex(), 1);
        }
        OpenAiConnection restored(profile.path(), helper.fileName(), nullptr, true, localEndpoint(server));
        ChatHistory history;
        ChatTranslation translation(history, *restored.backend(), nullptr, nullptr, ChatTranslation::Routing::ChatGptOnly);
        restored.bindTranslation(translation);
        ReceivePipe receiver([&](ChatEvent event) {
            QVERIFY(translation.appendReceivedChat(std::move(event)));
        }, ReceivePipe::Mode::PublicChatLines);
        restored.restore(true, {});
        QTRY_VERIFY(restored.connected() && !restored.busy());
        QCOMPARE(restored.selectedModelIndex(), 1);
        restored.testTranslation();
        QTRY_COMPARE(server.requests.size(), 1);
        QVERIFY(server.requests.first().requestLine.contains("gemini-3.6-flash:generateContent"));
        QVERIFY(server.requests.first().headers.toLower().contains("x-goog-api-key: mock-a"));
        server.respond(0, reply(QStringLiteral("北門に集合してください。")));
        QTRY_VERIFY(!restored.testingTranslation());
        // Match Windows startup: bind before restoring the saved key, then receive a new PT line.
        QVERIFY(receiver.feedPublicChatLines(QByteArrayLiteral(
            R"({"channel":"party","sender":"SyntheticSender","message":"Please wait at the north gate.","source":"packet"})" "\n")));
        QTRY_COMPARE(server.requests.size(), 2);
        const auto &party = server.requests.last();
        QVERIFY(party.headers.toLower().contains("x-goog-api-key: mock-a"));
        QVERIFY(party.requestLine.contains("gemini-3.6-flash:generateContent"));
        const auto partyJson = QJsonDocument(party.body).toJson();
        QVERIFY(partyJson.contains("Please wait at the north gate."));
        QVERIFY(!partyJson.contains("SyntheticSender"));
        const auto translated = QStringLiteral("北門で待ってください。");
        server.respond(1, reply(translated));
        QTRY_COMPARE(history.index(0, 0).data(ChatHistory::TranslationRole).toString(), translated);
        restored.useGeminiKey(QStringLiteral("temporary"), false);
        restored.disconnectGemini();
        QCOMPARE(restored.geminiKeyNames().size(), 2);
        restored.selectSavedGeminiKey(1);
        QTRY_VERIFY(!restored.busy() && restored.connected());
        restored.disconnectGemini();
        QTRY_VERIFY(!restored.busy());
        QCOMPARE(restored.geminiKeyNames().size(), 1);
        restored.useSavedGeminiKey();
        QTRY_VERIFY(restored.connected() && !restored.busy());
        QFile settings(profile.filePath(QStringLiteral("openai.ini")));
        QVERIFY(settings.open(QIODevice::ReadOnly));
        const auto contents = settings.readAll();
        QVERIFY(!contents.contains("mock-a") && !contents.contains("mock-b") && !contents.contains("temporary"));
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
