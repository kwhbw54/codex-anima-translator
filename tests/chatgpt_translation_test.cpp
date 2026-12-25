#include "chat_history.h"
#include "chat_translation.h"
#include "local_translation_server.h"
#include "openai_connection.h"
#include "openai_translation.h"
#include "outgoing_translation.h"
#include "receive_pipe.h"
#include "term_dictionary.h"
#include "term_dictionary_fixture.h"

#include <QFile>
#include <QJsonArray>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

#include <chrono>

namespace {

using cact::ChatHistory;
using cact::ChatTranslation;
using cact::TranslationLanguage;
using cact::test::LocalTranslationServer;
using namespace std::chrono_literals;

class TestBackend final : public cact::TranslationBackend {
public:
    bool ready = false;
    QStringList requests;
    bool isAvailable() const override { return ready; }
    void submit(quint64 id, cact::TranslationRequest request) override
    {
        requests.append(request.text);
        emit finished(id, QStringLiteral("北門で待っています。"), ready);
    }
};

class ChatGptTranslationTest final : public QObject {
    Q_OBJECT

private slots:
    void streamsOutgoingChatGptDrafts();
    void distinguishesChatGptPlanFailures();
    void translatesSelectedChannelsInChatGptOnlyMode();
    void restoresAndSavesLiveTranslations_data();
    void restoresAndSavesLiveTranslations();
    void boundsWaitingAndDiscardsFailedOrEvictedRows();
    void recoversChatGptAfterExpiryAndPromptsForRejectedLogin();
};

void ChatGptTranslationTest::restoresAndSavesLiveTranslations_data()
{
    QTest::addColumn<bool>("cloudOnly");
    QTest::newRow("ChatGPT only") << true;
    QTest::newRow("No local model") << false;
}

void ChatGptTranslationTest::restoresAndSavesLiveTranslations()
{
    QFETCH(bool, cloudOnly);
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    const auto archive = profile.filePath(QStringLiteral("history"));
    LocalTranslationServer server;
    QVERIFY(server.server.listen(QHostAddress::LocalHost));
    cact::OpenAiTranslationBackend plan({},
        QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(server.server.serverPort())), 5s);
    TestBackend offline;
    const auto accepted = QStringLiteral("北門で待っています。");
    {
        cact::ChatLog log(archive);
        QVERIFY(log.isOpen());
        ChatHistory history;
        history.restoreChatLog(log);
        cact::TranslationBackend &primary = cloudOnly ? static_cast<cact::TranslationBackend &>(plan) : offline;
        ChatTranslation translation(history, primary, nullptr, cloudOnly ? nullptr : &plan,
            cloudOnly ? ChatTranslation::Routing::ChatGptOnly : ChatTranslation::Routing::Local);
        cact::ReceivePipe input([&](cact::ChatEvent event) {
            QVERIFY(translation.appendReceivedChat(std::move(event)));
        }, cact::ReceivePipe::Mode::PublicChatLines);
        translation.setTranslationChannels(1u << static_cast<int>(cact::ChatChannel::World));
        translation.setCloudRestoring(true);
        const auto line = QByteArrayLiteral(
            R"({"source":"packet","channel":"world","sender":"Fixture","message":"/all Wait by the north gate."})" "\n");
        QVERIFY(input.feedPublicChatLines(line.first(13)));
        QCOMPARE(history.rowCount(), 0);
        QVERIFY(input.feedPublicChatLines(line.sliced(13) + line));
        QVERIFY(input.feedPublicChatLines(
            R"({"source":"packet","channel":"world","sender":"Fixture","message":"gracias"})" "\n"
            R"({"source":"packet","channel":"party","sender":"Fixture","message":"Meet the party."})" "\n"
            R"({"source":"packet","channel":"guild","sender":"Fixture","message":"Meet the guild."})" "\n"
            R"({"source":"packet","channel":"whisper","sender":"Fixture","message":"Private greeting."})" "\n"));
        QCOMPARE(history.rowCount(), 6);
        for (int i = 0; i < history.rowCount(); ++i) {
            QCOMPARE(history.index(i, 0).data(ChatHistory::TranslationPendingRole).toBool(), i < 2);
        }
        QCOMPARE(history.index(2, 0).data(ChatHistory::TranslationRole).toString(), QStringLiteral("ありがとう"));
        QVERIFY(server.requests.isEmpty());
        QVERIFY(plan.setChatGptSession("synthetic-plan-token", QStringLiteral("test-model")));
        translation.setCloudRestoring(false);
        translation.setCloudRestoring(false);
        for (int i = 0; i < 2; ++i) {
            QTRY_COMPARE(server.requests.size(), i + 1);
            const auto &body = server.requests.at(i).body;
            QCOMPARE(body.value("input").toArray().first().toObject().value("content").toString(),
                     QStringLiteral("Wait by the north gate."));
            QVERIFY(!QJsonDocument(body).toJson().contains("Fixture"));
            server.respond(i, QByteArrayLiteral(
                R"(data: {"type":"response.completed","response":{"status":"completed","output":[)"
                R"({"type":"message","role":"assistant","status":"completed","content":[)"
                R"({"type":"output_text","text":"北門で待っています。"}]}]}})" "\n\n"));
            QTRY_COMPARE(history.index(i, 0).data(ChatHistory::TranslationRole).toString(), accepted);
        }
        QVERIFY(offline.requests.isEmpty());
    }
    cact::ChatLog reopened(archive);
    QVERIFY(reopened.isOpen());
    const auto rows = reopened.recent(10);
    QCOMPARE(rows.size(), 3);
    QCOMPARE(rows.at(0).translation, accepted);
    QCOMPARE(rows.at(1).translation, accepted);
    QCOMPARE(rows.at(2).translation, QStringLiteral("ありがとう"));
    QCOMPARE(server.requests.size(), 2);
}

void ChatGptTranslationTest::boundsWaitingAndDiscardsFailedOrEvictedRows()
{
    TestBackend cloud;
    ChatHistory history;
    ChatTranslation translation(history, cloud, nullptr, nullptr, ChatTranslation::Routing::ChatGptOnly);
    const cact::ChatEvent event{{}, QStringLiteral("Wait by the north gate."), cact::ChatChannel::World,
                                cact::MessageKind::Chat, cact::MessageOrigin::Server};
    translation.setCloudRestoring(true);
    translation.setTranslationChannels(1u << static_cast<int>(cact::ChatChannel::World));
    auto whisper = event;
    whisper.channel = cact::ChatChannel::Whisper;
    QVERIFY(translation.appendReceivedChat(whisper));
    QVERIFY(history.index(0, 0).data(ChatHistory::OriginalOnlyRole).toBool());
    translation.setTranslationChannels(~0u);
    constexpr auto limit = cact::HttpTranslationBackend::MaxPendingRequests;
    for (int i = 0; i <= limit; ++i) {
        QVERIFY(translation.appendReceivedChat(event));
    }
    QVERIFY(history.index(limit + 1, 0).data(ChatHistory::TranslationFailedRole).toBool());
    translation.setCloudRestoring(false);
    for (int i = 1; i <= limit; ++i) {
        QVERIFY(history.index(i, 0).data(ChatHistory::TranslationFailedRole).toBool());
    }
    cloud.ready = true;
    translation.setCloudRestoring(false);
    QVERIFY(cloud.requests.isEmpty());

    // A refresh may begin with a still-available session. Only surviving rows use the new one.
    translation.setCloudRestoring(true);
    for (int i = 0; i < limit; ++i) {
        QVERIFY(translation.appendReceivedChat(event));
    }
    for (int i = 0; i < ChatHistory::MaxEntries; ++i) {
        QVERIFY(history.appendOriginal(event));
    }
    QVERIFY(translation.appendReceivedChat(event));
    QVERIFY(cloud.requests.isEmpty());
    translation.setCloudRestoring(false);
    QCOMPARE(cloud.requests, QStringList{event.message});
    QCOMPARE(history.index(history.rowCount() - 1, 0).data(ChatHistory::TranslationRole).toString(),
             QStringLiteral("北門で待っています。"));
}

void ChatGptTranslationTest::streamsOutgoingChatGptDrafts()
{
    LocalTranslationServer remote;
    QVERIFY(remote.server.listen(QHostAddress::LocalHost));
    cact::OpenAiTranslationBackend backend({},
        QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(remote.server.serverPort())), 5s);
    const cact::TermDictionary dictionary;
    backend.setDictionary(dictionary);
    cact::OutgoingTranslation outgoing(backend);
    const auto draft = QStringLiteral("英雄の南門で待って。ランタンを2つ持ってきて。");
    outgoing.translate(draft);
    QVERIFY(!outgoing.busy());
    QVERIFY(!outgoing.errorMessage().isEmpty());
    QVERIFY(remote.requests.isEmpty());
    QVERIFY(backend.setChatGptSession("synthetic-plan-token", QStringLiteral("gpt-6.2-sol")));

    const struct {
        int targetIndex;
        const char *language;
        const char *translation;
    } cases[] = {
        {0, "English", "Wait at the south gate. Bring two lanterns."},
        {2, "Korean", "남문에서 기다려 주세요. 랜턴 두 개를 가져오세요."},
        {6, "Taiwanese Traditional Chinese", "在南門等一下，帶兩盞燈過來。"},
    };
    int index = 0;
    for (const auto &example : cases) {
        if (index == 1) {
            QVERIFY(outgoing.style().save(3, 0, QStringLiteral("No emoji")).isEmpty());
        }
        outgoing.setTargetIndex(example.targetIndex);
        outgoing.translate(draft);
        QTRY_COMPARE(remote.requests.size(), index + 1);
        const auto &request = remote.requests.at(index);
        const auto stylePrompt = request.body.value("instructions").toString();
        QVERIFY(stylePrompt.contains(u"MMORPGのチャットの翻訳"));
        QCOMPARE(stylePrompt.contains(u"\"target\":\"TOH\""), index == 0);
        QCOMPARE(stylePrompt.contains(cact::DefaultOutgoingTone), index == 0);
        QCOMPARE(stylePrompt.contains(u"No emoji"), index != 0);
        QVERIFY(stylePrompt.contains(cact::OutgoingTranslationFormat));
        QVERIFY(request.body.value("instructions").toString().contains(
            QStringLiteral("Japanese game chat input into %1.").arg(QString::fromLatin1(example.language))));
        QCOMPARE(request.body.value("input").toArray().first().toObject().value("content").toString(), draft);
        QCOMPARE(request.body.value("store"), QJsonValue(false));
        QCOMPARE(request.body.value("stream"), QJsonValue(true));
        const auto translated = QString::fromUtf8(example.translation);
        const QJsonObject commentary{
            {"type", "message"}, {"role", "assistant"}, {"status", "completed"}, {"phase", "commentary"},
            {"content", QJsonArray{QJsonObject{{"type", "output_text"}, {"text", "Preparing a translation."}}}},
        };
        const QJsonObject message{
            {"type", "message"}, {"role", "assistant"}, {"status", "completed"}, {"phase", "final_answer"},
            {"content", QJsonArray{QJsonObject{{"type", "output_text"}, {"text", translated}}}},
        };
        const QJsonObject completed{{"status", "completed"}, {"output", QJsonArray{commentary, message}}};
        const auto event = QJsonDocument(QJsonObject{{"type", "response.completed"}, {"response", completed}})
                               .toJson(QJsonDocument::Compact);
        remote.respond(index++, "data: " + event + "\n\n");
        QTRY_COMPARE(outgoing.translation(), translated);
        QVERIFY(outgoing.errorMessage().isEmpty());
    }
}

void ChatGptTranslationTest::distinguishesChatGptPlanFailures()
{
    using Backend = cact::OpenAiTranslationBackend;
    using enum Backend::PlanPauseReason;
    LocalTranslationServer remote;
    QVERIFY(remote.server.listen(QHostAddress::LocalHost));
    Backend backend({}, QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(remote.server.serverPort())), 5s);
    QSignalSpy paused(&backend, &Backend::planPaused);
    QSignalSpy finished(&backend, &cact::TranslationBackend::finished);

    const struct {
        const char *status;
        const char *body;
        Backend::PlanPauseReason reason;
    } failures[] = {
        {"401 Unauthorized", R"({"error":{"code":"subscription_sharing_invalid_user"}})", Authentication},
        {"403 Forbidden", R"({"error":{"code":"subscription_sharing_user_not_eligible"}})", Permission},
        {"403 Forbidden", R"({"detail":"Synthetic admission failure"})", AccessDenied},
        {"200 OK", "data: {\"type\":\"response.failed\",\"response\":{\"error\":{\"code\":\"subscription_sharing_usage_limit_exceeded\"}}}\n\n",
         UsageLimit},
    };
    for (const auto &failure : failures) {
        QVERIFY(backend.setChatGptSession("synthetic-plan-token", QStringLiteral("catalog-model-first")));
        QVERIFY(backend.setChatGptModel(QStringLiteral("catalog-model-selected")));
        const auto requestId = backend.reserveRequestId();
        const auto row = paused.size();
        backend.submit(requestId, {QStringLiteral("Please meet at the north gate."),
                       TranslationLanguage::English, TranslationLanguage::Japanese});
        QTRY_COMPARE(remote.requests.size(), row + 1);
        QCOMPARE(remote.requests.at(row).body.value("model").toString(), QStringLiteral("catalog-model-selected"));
        remote.respond(row, failure.body, failure.status);
        QTRY_COMPARE(finished.size(), row + 1);
        QTRY_COMPARE(paused.size(), row + 1);
        QCOMPARE(paused.last().at(1).value<Backend::PlanPauseReason>(), failure.reason);
        QVERIFY(!finished.last().at(2).toBool());
        QVERIFY(!backend.isAvailable());
    }
}

void ChatGptTranslationTest::translatesSelectedChannelsInChatGptOnlyMode()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("terms.sqlite"));
    QVERIFY(cact::test::writeTermDictionary(path, {
        {QStringLiteral("north gate"), QStringLiteral("북문"), QStringLiteral("北門")},
        {QStringLiteral("hidden landmark"), QStringLiteral("숨김"), QStringLiteral("別の用語")},
    }));
    auto dictionary = cact::TermDictionary::load(path);
    QVERIFY(dictionary);
    LocalTranslationServer remote;
    QVERIFY(remote.server.listen(QHostAddress::LocalHost));
    cact::OpenAiTranslationBackend plan({},
        QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(remote.server.serverPort())), 5s);
    plan.setDictionary(*dictionary);
    ChatHistory history;
    cact::ChatTranslation translation(history, plan, &*dictionary, nullptr, cact::ChatTranslation::Routing::ChatGptOnly);

    QVERIFY(translation.appendReceivedChat({{}, QStringLiteral("Check the rear entrance."),
                                            cact::ChatChannel::World, cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    QVERIFY(history.index(0, 0).data(ChatHistory::OriginalOnlyRole).toBool());
    QVERIFY(plan.setChatGptSession("synthetic-plan-token", QStringLiteral("gpt-6.2-sol")));
    translation.setTranslationChannels(1u << static_cast<int>(cact::ChatChannel::World));
    for (const auto channel : {cact::ChatChannel::Party, cact::ChatChannel::Guild, cact::ChatChannel::Whisper}) {
        const cact::ChatEvent privateChat{QStringLiteral("Synthetic private sender"), QStringLiteral("Check the rear entrance."),
                                          channel, cact::MessageKind::Chat, cact::MessageOrigin::Server};
        QVERIFY(translation.appendReceivedChat(privateChat));
        QVERIFY(translation.append(privateChat, TranslationLanguage::English));
        QVERIFY(history.index(history.rowCount() - 1, 0).data(ChatHistory::OriginalOnlyRole).toBool());
    }
    QVERIFY(translation.appendReceivedChat({{}, QStringLiteral("gracias"),
                                            cact::ChatChannel::World, cact::MessageKind::Chat, cact::MessageOrigin::Synthetic}));
    QCOMPARE(history.index(history.rowCount() - 1, 0).data(ChatHistory::TranslationRole).toString(), QStringLiteral("ありがとう"));
    QVERIFY(remote.requests.isEmpty());

    const auto message = QStringLiteral("Open the north gate and bring two flags.");
    QVERIFY(translation.appendReceivedChat({QStringLiteral("Synthetic public sender"), QStringLiteral("/all ") + message,
                                            cact::ChatChannel::World, cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    QTRY_COMPARE(remote.requests.size(), 1);
    const auto &request = remote.requests.first();
    QCOMPARE(request.body.value("input").toArray().first().toObject().value("content").toString(), message);
    const auto instructions = request.body.value("instructions").toString();
    QVERIFY(instructions.contains(u"MMORPGのチャットの翻訳"));
    QVERIFY(instructions.contains(QStringLiteral("north gate")));
    QVERIFY(instructions.contains(QStringLiteral("北門")));
    QVERIFY(!instructions.contains(QStringLiteral("hidden landmark")));
    QVERIFY(!QJsonDocument(request.body).toJson().contains("Synthetic public sender"));
    QVERIFY(request.headers.toLower().contains("authorization: bearer synthetic-plan-token"));
    const auto completed = QByteArrayLiteral(
        R"(data: {"type":"response.completed","response":{"status":"completed","output":[)"
        R"({"type":"message","status":"completed","role":"assistant","content":)"
        R"([{"type":"output_text","text":"北門を開けて、旗を2本持ってきてください。"}]}]}})" "\n\n");
    remote.respond(0, completed);
    const auto japanese = QStringLiteral("北門を開けて、旗を2本持ってきてください。");
    QTRY_COMPARE(history.index(history.rowCount() - 1, 0).data(ChatHistory::TranslationRole).toString(),
                 japanese);

    translation.setTranslationChannels(~0u);
    for (const auto channel : {cact::ChatChannel::Party, cact::ChatChannel::Guild, cact::ChatChannel::Whisper}) {
        const auto count = remote.requests.size();
        QVERIFY(translation.appendReceivedChat({QStringLiteral("Synthetic private sender"), message,
                                                channel, cact::MessageKind::Chat, cact::MessageOrigin::Server}));
        QTRY_COMPARE(remote.requests.size(), count + 1);
        QCOMPARE(remote.requests.last().body.value("input").toArray().first().toObject().value("content").toString(), message);
        QVERIFY(!QJsonDocument(remote.requests.last().body).toJson().contains("Synthetic private sender"));
        remote.respond(count, completed);
        QTRY_COMPARE(history.index(history.rowCount() - 1, 0).data(ChatHistory::TranslationRole).toString(), japanese);
    }
    QVERIFY(translation.appendReceivedChat({{}, QStringLiteral("Synthetic unidentified message"),
                                            cact::ChatChannel::Normal, cact::MessageKind::Chat, cact::MessageOrigin::Unverified}));
    QVERIFY(history.index(history.rowCount() - 1, 0).data(ChatHistory::OriginalOnlyRole).toBool());
    QCOMPARE(remote.requests.size(), 4);

    // Turning off private chat cancels the in-flight request and any waiting private requests.
    QVERIFY(translation.appendReceivedChat({{}, message, cact::ChatChannel::Whisper,
                                            cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    QTRY_COMPARE(remote.requests.size(), 5);
    QVERIFY(translation.appendReceivedChat({{}, QStringLiteral("Wait at the south gate."), cact::ChatChannel::Guild,
                                            cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    translation.setTranslationChannels((1u << static_cast<int>(cact::ChatChannel::Shout)) |
                                       (1u << static_cast<int>(cact::ChatChannel::World)));
    QVERIFY(translation.appendReceivedChat({{}, message, cact::ChatChannel::Party,
                                            cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    QVERIFY(history.index(history.rowCount() - 1, 0).data(ChatHistory::OriginalOnlyRole).toBool());
    QVERIFY(translation.appendReceivedChat({{}, message, cact::ChatChannel::Shout,
                                            cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    QTRY_COMPARE(remote.requests.size(), 6);
    QCOMPARE(remote.requests.last().body.value("input").toArray().first().toObject().value("content").toString(), message);
    remote.respond(5, completed);
    QTRY_COMPARE(history.index(history.rowCount() - 1, 0).data(ChatHistory::TranslationRole).toString(), japanese);
    QCOMPARE(remote.requests.size(), 6);
    const auto recruitment = QStringLiteral("칼바람 해오름 필미 하실 분!");
    QVERIFY(translation.appendReceivedChat({{}, recruitment, cact::ChatChannel::World,
                                            cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    QTRY_COMPARE(remote.requests.size(), 7);
    const auto &body = remote.requests.last().body;
    QCOMPARE(body.value("input").toArray().first().toObject().value("content").toString(), recruitment);
    QVERIFY(body.value("instructions").toString().contains(u"烈風の谷"));
    QVERIFY(body.value("instructions").toString().contains(u"日の出の山"));
    const auto reply = QStringLiteral("烈風の谷と日の出の山、フィールドミッション行く人いる？");
    auto answer = completed;
    remote.respond(6, answer.replace(japanese.toUtf8(), reply.toUtf8()));
    QTRY_COMPARE(history.index(history.rowCount() - 1, 0).data(ChatHistory::TranslationRole).toString(), reply);
}

void ChatGptTranslationTest::recoversChatGptAfterExpiryAndPromptsForRejectedLogin()
{
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    QSettings settings(profile.filePath(QStringLiteral("openai.ini")), QSettings::IniFormat);
    settings.setValue(QStringLiteral("openai/provider"), QStringLiteral("chatgpt"));
    settings.sync();
    QFile helper(profile.filePath(QStringLiteral("test.py")));
    QVERIFY(helper.open(QIODevice::WriteOnly));
    const auto script = QByteArrayLiteral(R"PY(import json, sys, time
from pathlib import Path
assert sys.argv[1] == "load-plan"
counter = Path(sys.argv[2]) / "counter"
n = int(counter.read_text()) + 1 if counter.exists() else 1
counter.write_text(str(n))
if n in (2, 4):
    print(json.dumps({"error": "network" if n == 2 else "sign_in_again", "stage": "token_refresh"}))
    sys.exit(1)
now = int(time.time())
print(json.dumps({"provider": "chatgpt", "token": "synthetic-plan-token",
                  "expires_at": now + (2 if n == 1 else 3600), "refresh_at": now + (2 if n == 1 else 1),
                  "models": [{"slug": "gpt-6-luna", "display_name": "Synthetic"}]}))
)PY");
    QCOMPARE(helper.write(script), script.size());
    helper.close();
    cact::OpenAiConnection connection(profile.path(), helper.fileName());
    if (!connection.canRemember()) {
        QSKIP("No credential helper available");
    }
    // Let the actual helper drive the availability of a synthetic, network-free translator.
    TestBackend cloud;
    ChatHistory history;
    ChatTranslation translation(history, cloud, nullptr, nullptr, ChatTranslation::Routing::ChatGptOnly);
    connect(&connection, &cact::OpenAiConnection::changed, &translation, [&] { cloud.ready = connection.connected(); });
    connection.bindTranslation(translation);
    const cact::ChatEvent event{{}, QStringLiteral("Wait by the north gate."), cact::ChatChannel::World,
                                cact::MessageKind::Chat, cact::MessageOrigin::Server};
    QSignalSpy prompt(&connection, &cact::OpenAiConnection::connectionRequested);
    connection.restore(true, {});
    QVERIFY(connection.restoring());
    QVERIFY(translation.appendReceivedChat(event));
    QVERIFY(history.index(0, 0).data(ChatHistory::TranslationPendingRole).toBool());
    QTRY_VERIFY(connection.connected() && !connection.restoring());
    QCOMPARE(cloud.requests.size(), 1);
    QTRY_VERIFY(!connection.connected() && connection.restoring());
    QVERIFY(translation.appendReceivedChat(event));
    QVERIFY(history.index(1, 0).data(ChatHistory::TranslationPendingRole).toBool());
    QCOMPARE(prompt.size(), 0);
    QTRY_VERIFY(connection.connected() && !connection.restoring());
    QCOMPARE(prompt.size(), 0);
    QCOMPARE(cloud.requests.size(), 2);
    QCOMPARE(history.index(1, 0).data(ChatHistory::TranslationRole).toString(), QStringLiteral("北門で待っています。"));
    QTRY_COMPARE(prompt.size(), 1);
    QVERIFY(translation.appendReceivedChat(event));
    QVERIFY(history.index(2, 0).data(ChatHistory::OriginalOnlyRole).toBool());
    QCOMPARE(cloud.requests.size(), 2);
    QVERIFY(!connection.connected());
    QVERIFY(!connection.restoring());
    QVERIFY(connection.status().contains(QStringLiteral("再認証")));
}

} // namespace

QTEST_GUILESS_MAIN(ChatGptTranslationTest)
#include "chatgpt_translation_test.moc"
