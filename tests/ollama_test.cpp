#include "chat_history.h"
#include "chat_translation.h"
#include "diagnostic_log.h"
#include "ollama_translation.h"
#include "openai_translation.h"
#include "overlay.h"
#include "outgoing_translation.h"
#include "receive_adapter.h"
#include "receive_records.h"
#include "synthetic_chat.h"
#include "term_dictionary_fixture.h"
#include "translation_quantity.h"

#include <QFile>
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
        QByteArray headers;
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
                            requests.append({wire.first(wire.indexOf("\r\n")), document.object(), socket,
                                             wire.first(end)});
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
    void requestsSelectedOutgoingLanguages();
    void streamsOutgoingChatGptDrafts();
    void translatesAdditionalWorldChatLanguages();
    void rendersPublicChatShorthand();
    void rendersDungeonRecruitmentWithOriginalCounts();
    void fallsBackForPublicChatOnly();
    void fallsBackWithoutOllamaDuringCredentialRestore();
    void fallsBackWhenOllamaStopsOrModelIsMissing();
    void fallsBackForMultilingualPacketChat();
    void streamsChatGptPlanFallback();
    void distinguishesChatGptPlanFailures();
    void translatesSelectedChannelsInChatGptOnlyMode();
    void rotatesDiagnosticLog();
    void keepsOriginalVisibleWhenQuantityIsUnverified();
    void verifiesJapaneseOutput_data();
    void verifiesJapaneseOutput();
    void retriesRejectedLiveKoreanQuantityOnce();
    void retriesUntranslatedChatHistoryLocally();
    void keepsOriginalVisibleWhenOllamaStops();
    void translatesRegionWithJapaneseLabelsAndALongerDeadline();
    void cancelsRegionRequestsWithoutBlockingChat();
    void timesOutWithAnActiveResponseAndBoundsTheQueue();
    void rejectsInvalidResponses_data();
    void rejectsInvalidResponses();
    void refusesRedirects();
    void skipsNetworkForJapaneseAndRejectedRequests();
};

void OllamaTest::requestsSelectedOutgoingLanguages()
{
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test:1"), ollama.server.serverPort(), 5s);
    cact::OutgoingTranslation outgoing(backend);
    const QStringList languages{QStringLiteral("English"), QStringLiteral("Simplified Chinese"),
                                QStringLiteral("Korean"), QStringLiteral("German"),
                                QStringLiteral("French"), QStringLiteral("Russian"),
                                QStringLiteral("Taiwanese Traditional Chinese"), QStringLiteral("Spanish")};
    const QStringList replies{QStringLiteral("Wait at the gate."), QStringLiteral("请在门口等候。"),
                              QStringLiteral("문 앞에서 기다려 주세요."), QStringLiteral("Warten Sie am Tor."),
                              QStringLiteral("Attendez devant la porte."), QStringLiteral("Подождите у ворот."),
                              QStringLiteral("請在門口等候。"), QStringLiteral("Espera en la puerta.")};
    const auto draft = QStringLiteral("門の前で待ってください。");
    QCOMPARE(outgoing.targetLanguages().size(), languages.size());
    QCOMPARE(outgoing.targetIndex(), 0);
    for (int index = 0; index < languages.size(); ++index) {
        outgoing.setTargetIndex(index);
        QVERIFY(outgoing.translation().isEmpty());
        outgoing.translate(draft);
        QTRY_COMPARE(ollama.requests.size(), index + 1);
        const auto messages = ollama.requests.at(index).body.value("messages").toArray();
        QVERIFY(messages.at(0).toObject().value("content").toString().contains(
            QStringLiteral("Japanese to %1.").arg(languages.at(index))));
        QCOMPARE(messages.at(1).toObject().value("content").toString(), draft);
        const QJsonObject message{{"role", QStringLiteral("assistant")}, {"content", replies.at(index)}};
        ollama.respond(index, QJsonDocument(QJsonObject{{"done", true}, {"message", message}}).toJson());
        QTRY_COMPARE(outgoing.translation(), replies.at(index));
    }
}

void OllamaTest::streamsOutgoingChatGptDrafts()
{
    LocalOllama remote;
    QVERIFY(remote.server.listen(QHostAddress::LocalHost));
    cact::OpenAiTranslationBackend backend({},
        QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(remote.server.serverPort())), 5s);
    cact::OutgoingTranslation outgoing(backend);
    const auto draft = QStringLiteral("南門で待って。ランタンを2つ持ってきて。");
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
        outgoing.setTargetIndex(example.targetIndex);
        outgoing.translate(draft);
        QTRY_COMPARE(remote.requests.size(), index + 1);
        const auto &request = remote.requests.at(index);
        QVERIFY(request.body.value("instructions").toString().contains(
            QStringLiteral("Japanese game chat input into %1.").arg(QString::fromLatin1(example.language))));
        QCOMPARE(request.body.value("input").toArray().first().toObject().value("content").toString(), draft);
        QCOMPARE(request.body.value("store"), QJsonValue(false));
        QCOMPARE(request.body.value("stream"), QJsonValue(true));
        const auto translated = QString::fromUtf8(example.translation);
        const QJsonObject message{
            {"type", "message"}, {"role", "assistant"}, {"status", "completed"},
            {"content", QJsonArray{QJsonObject{{"type", "output_text"}, {"text", translated}}}},
        };
        const QJsonObject completed{{"status", "completed"}, {"output", QJsonArray{message}}};
        const auto event = QJsonDocument(QJsonObject{{"type", "response.completed"}, {"response", completed}})
                               .toJson(QJsonDocument::Compact);
        remote.respond(index++, "data: " + event + "\n\n");
        QTRY_COMPARE(outgoing.translation(), translated);
        QVERIFY(outgoing.errorMessage().isEmpty());
    }
}

void OllamaTest::translatesAdditionalWorldChatLanguages()
{
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), ollama.server.serverPort(), 5s);
    ChatHistory history;
    cact::ChatTranslation translation(history, backend, &backend.dictionary());
    const struct {
        const char *original;
        const char *term;
        const char *instruction;
        const char *japanese;
    } cases[] = {
        {"還缺兩位補師（4/6）。", "補師", "Taiwanese Traditional Chinese", "回復役があと2人必要です（4/6人）。"},
        {"Necesitamos 2 sanadores (4/6).", "sanadores", "Spanish", "回復役があと2人必要です（4/6人）。"},
        {"On cherche deux soigneurs (4/6).", "soigneurs", "French", "回復役があと2人必要です（4/6人）。"},
        {"Нужны два лекаря (4/6).", "лекаря", "Russian to Japanese", "回復役があと2人必要です（4/6人）。"},
        {"Wir suchen zwei Heiler (4/6).", "heiler", "German", "回復役があと2人必要です（4/6人）。"},
    };
    for (const auto &example : cases) {
        const auto original = QString::fromUtf8(example.original);
        const auto japanese = QString::fromUtf8(example.japanese);
        QVERIFY(translation.appendReceivedChat({{}, original, cact::ChatChannel::World, cact::MessageKind::Chat,
                                                cact::MessageOrigin::Server}));
        const auto row = history.rowCount() - 1;
        QTRY_COMPARE(ollama.requests.size(), row + 1);
        const auto messages = ollama.requests.last().body.value("messages").toArray();
        const auto instruction = messages.first().toObject().value("content").toString();
        QVERIFY(instruction.contains(QString::fromUtf8(example.instruction)));
        QVERIFY(instruction.contains(QString::fromUtf8(example.term)));
        QVERIFY(instruction.contains(QStringLiteral("回復役")));
        QCOMPARE(messages.at(1).toObject().value("content").toString(), original);
        ollama.respond(row, QJsonDocument(QJsonObject{
            {"done", true}, {"message", QJsonObject{{"role", "assistant"}, {"content", japanese}}},
        }).toJson(QJsonDocument::Compact));
        QTRY_COMPARE(history.index(row, 0).data(ChatHistory::TranslationRole).toString(), japanese);
    }
}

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
    QVERIFY(system.contains(QStringLiteral("translate copper as 銅")));
    QVERIFY(system.contains(QStringLiteral("healing potions")));
    QVERIFY(system.contains(QStringLiteral("回復薬")));
    QVERIFY(!system.contains(QStringLiteral("hidden term")));
    QCOMPARE(messages.at(1).toObject().value("content").toString(), text);
    ollama.respond(0, success);
    QTRY_COMPARE(finished.size(), 1);
    QVERIFY(finished.first().at(2).toBool());
}

void OllamaTest::rendersPublicChatShorthand()
{
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), ollama.server.serverPort(), 5s);
    ChatHistory history;
    cact::ChatTranslation translation(history, backend);
    const auto append = [&translation](const QString &body) {
        return translation.appendReceivedChat({QStringLiteral("Synthetic sender"), body,
                                             cact::ChatChannel::World, cact::MessageKind::Chat});
    };

    const struct {
        const char *body;
        const char *expected;
    } cases[] = {
        {"inv me-", "招待してください"},
        {"ＰＬＺ　ＩＮＶ　ＭＥ!", "招待してください"},
        {"invite me, pls", "招待してください"},
        {" /ALL\tinv me", "招待してください"},
        {"add me to your party", "PTに入れて"},
        {"61+ inv me", "Lv61以上のPTに入れて"},
        {"me", "参加希望です"},
        {"/all me, pls!", "参加希望です"},
        {"ＭＥ!", "参加希望です"},
        {"thx!", "ありがとう"},
        {"np!", "大丈夫！"},
        {" OK! ", "了解！"},
        {" /all GG :)", "おつかれさま！ :)"},
        {" Key ", "鍵"},
        {"brb", "すぐ戻ります"},
        {"omw", "向かっています"},
        {" /all  가유!", "行きますよ"},
        {"ㅎㅎㅎ", "（笑）"},
        {" /all ㅠㅠㅠ ", "（泣）"},
        {"ㅊㅊㅊ!", "おめでとう！"},
        {" /all ㅗㅗ", "（中指を立てるジェスチャー）"},
        {"사, 사… 사랑해요오!!", "あ、あ……愛してますー！！"},
        {"사 사 사랑해애!", "あ、あ、愛してるー！"},
        {"사사사...사랑합니다아아!", "あ、あ、あ……愛してますー！"},
        {"별빛님 업 ㅊㅊㅊ", "별빛さん、レベルアップおめでとうございます"},
        {"Nova 님 59렙 업 ᄎᄎ!", "Novaさん、Lv59到達おめでとうございます"},
        {"합성별 67업 ㅊㅊㅊㅊ", "합성별さん、Lv67到達おめでとうございます"},
        {"레벨 66 업 ㅊㅊ", "Lv66到達おめでとうございます"},
    };
    for (const auto &example : cases) {
        const auto original = QString::fromUtf8(example.body);
        QVERIFY(append(original));
        const auto index = history.index(history.rowCount() - 1, 0);
        QCOMPARE(index.data(ChatHistory::MessageRole).toString(), original);
        QCOMPARE(index.data(ChatHistory::TranslationRole).toString(), QString::fromUtf8(example.expected));
        QVERIFY(!index.data(ChatHistory::TranslationPendingRole).toBool());
    }

    const auto commandOnly = QStringLiteral("/all");
    QVERIFY(append(commandOnly));
    QVERIFY(history.index(history.rowCount() - 1, 0).data(ChatHistory::OriginalOnlyRole).toBool());
    for (const auto &face : {QStringLiteral("o_0"), QStringLiteral("ㅇㅁㅇ"), QStringLiteral("ㅇ___ㅇ"),
                             QStringLiteral("( ◍•㉥•◍ )"), QStringLiteral("/all O.0"), QStringLiteral("凸凸")}) {
        QVERIFY(append(face));
        const auto row = history.index(history.rowCount() - 1, 0);
        QCOMPARE(row.data(ChatHistory::MessageRole).toString(), face);
        QVERIFY(row.data(ChatHistory::OriginalOnlyRole).toBool());
    }
    QVERIFY(ollama.requests.isEmpty());

    const auto contextual = QStringLiteral("/all Inv me when the run starts.");
    QVERIFY(append(contextual));
    const auto contextualRow = history.index(history.rowCount() - 1, 0);
    QCOMPARE(contextualRow.data(ChatHistory::MessageRole).toString(), contextual);
    QTRY_COMPARE(ollama.requests.size(), 1);
    const auto messages = ollama.requests.first().body.value("messages").toArray();
    QCOMPARE(messages.at(1).toObject().value("content").toString(), QStringLiteral("Inv me when the run starts."));
    ollama.respond(0, success);
    QTRY_COMPARE(contextualRow.data(ChatHistory::TranslationRole).toString(), QStringLiteral("合成の訳文"));

    const auto distinctWord = QStringLiteral("/alliance is ready.");
    QVERIFY(append(distinctWord));
    QTRY_COMPARE(ollama.requests.size(), 2);
    const auto distinctMessages = ollama.requests.at(1).body.value("messages").toArray();
    QCOMPARE(distinctMessages.at(1).toObject().value("content").toString(), distinctWord);
    ollama.respond(1, success);
    QTRY_VERIFY(!history.index(history.rowCount() - 1, 0).data(ChatHistory::TranslationPendingRole).toBool());
}

void OllamaTest::rendersDungeonRecruitmentWithOriginalCounts()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("recruitment-terms.sqlite"));
    QVERIFY(cact::test::writeTermDictionary(path, {
        {QStringLiteral("Crystal Cave"), {}, QStringLiteral("合成の洞窟")},
        {QStringLiteral("Heroes Tomb"), {}, QStringLiteral("合成の墓")},
        {QStringLiteral("Immoral Cave"), {}, QStringLiteral("合成の別洞窟")},
        {QStringLiteral("Venom Ground"), {}, QStringLiteral("合成の教練場")},
        {QStringLiteral("Synthetic Storm"), QStringLiteral("합성폭풍"), QStringLiteral("合成の嵐")},
    }));
    auto dictionary = cact::TermDictionary::load(path);
    QVERIFY(dictionary);
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), ollama.server.serverPort(), 5s,
                                     std::move(*dictionary));
    ChatHistory history;
    cact::ChatTranslation translation(history, backend, &backend.dictionary());

    const auto appendNotice = [&translation](const QString &notice) {
        return translation.appendReceivedChat({QStringLiteral("Synthetic sender"), notice,
                                             cact::ChatChannel::World, cact::MessageKind::Chat});
    };
    QVERIFY(appendNotice(QStringLiteral("ＣＣ　ＮＥＥＤ　２ＤＰＳ")));
    QCOMPARE(history.index(0, 0).data(ChatHistory::TranslationRole).toString(),
             QStringLiteral("合成の洞窟（CC）、火力役あと2人募集"));
    QVERIFY(appendNotice(QStringLiteral("cc Full Run NEED 2 DPS 4/6")));
    QCOMPARE(history.index(1, 0).data(ChatHistory::TranslationRole).toString(),
             QStringLiteral("合成の洞窟（CC）の通し攻略、火力役あと2人募集（4/6人）"));
    QVERIFY(appendNotice(QStringLiteral("ToH 40+ DPS 4/6")));
    QCOMPARE(history.index(2, 0).data(ChatHistory::TranslationRole).toString(),
             QStringLiteral("英雄、Lv40以上の火力役募集（4/6人）"));
    QVERIFY(appendNotice(QStringLiteral("TOH Lv40+ need 1 healer 4/6")));
    QCOMPARE(history.index(3, 0).data(ChatHistory::TranslationRole).toString(),
             QStringLiteral("英雄、Lv40以上の回復役あと1人募集（4/6人）"));

    const QList<std::pair<QString, QString>> recruitment = {
        {QStringLiteral("vmhard - vghard 46-49 tank (4/6)"),
         QStringLiteral("ビシャス邸宅ハード（VM）・猛毒ハード、Lv46〜49のタンク役募集（4/6人）")},
        {QStringLiteral("ＶＧ ＨＡＲＤ Lv.44–48 NEED 2 HEALERS（3 / 6）"),
         QStringLiteral("猛毒ハード、Lv44〜48の回復役あと2人募集（3/6人）")},
        {QStringLiteral("영던 탱 외 아무나 선착순 3명"),
         QStringLiteral("英雄、タンク以外なら誰でも先着3人")},
        {QStringLiteral("[+42] 영던 탱/딜 모십니다 TOH tank/dps (3/6)"),
         QStringLiteral("英雄、Lv42以上、タンク／火力役募集（3/6人）")},
        {QStringLiteral("영던가실 탱1 딜2 모십니다 (3/6) // toh 42+ tank1, dps2"),
         QStringLiteral("英雄、Lv42以上、タンク1人・火力役2人募集（3/6人）")},
        {QStringLiteral("영던가실 탱1 딜3 모십니다 (2/6) // toh 42+ tank1, dps1"),
         QStringLiteral("英雄、タンク1人・火力役3人募集（2/6人）"
                        "／英語欄はLv42以上、タンク1人・火力役1人募集")},
        {QStringLiteral("IC 37+ req 2/6"),
         QStringLiteral("背徳、Lv37以上の参加者募集（2/6人）")},
        {QStringLiteral("toh REQ 3/6"), QStringLiteral("英雄、参加者募集（3/6人）")},
        {QStringLiteral("TOHも行きますか？"), QStringLiteral("英雄も行きますか？")},
        {QStringLiteral("Ic"), QStringLiteral("背徳")},
        {QStringLiteral("+44 VG hard +51 IC hard boss run healer come on3/6"),
         QStringLiteral("猛毒ハード Lv44以上・背徳ハード Lv51以上のボス攻略、回復役募集（3/6人）")},
        {QStringLiteral("+41 VG HARD +47 IC HARD BOSS RUN HEALER COME ON (4/6)"),
         QStringLiteral("猛毒ハード Lv41以上・背徳ハード Lv47以上のボス攻略、回復役募集（4/6人）")},
        {QStringLiteral("+41 vg hard +47 ic hard boss run healer come on"),
         QStringLiteral("猛毒ハード Lv41以上・背徳ハード Lv47以上のボス攻略、回復役募集")},
        {QStringLiteral("+37 CC full run tank come on 4/6"),
         QStringLiteral("合成の洞窟（CC） Lv37以上の通し攻略、タンク役募集（4/6人）")},
        {QStringLiteral("IC full run 39+ 2/6"),
         QStringLiteral("背徳の通し攻略、Lv39以上の参加者募集（2/6人）")},
        {QStringLiteral("합성탑 - 합성폭풍 아무나 3분 2/5"),
         QStringLiteral("합성탑 - 合成の嵐、誰でも参加可、あと3人募集（2/5人）")},
        {QStringLiteral("아무나 1분 5 / 6"),
         QStringLiteral("誰でも参加可、あと1人募集（5/6人）")},
        {QStringLiteral("VG - IC 아무나 1분 3/6"),
         QStringLiteral("猛毒 - 背徳、誰でも参加可、あと1人募集（3/6人）")},
        {QStringLiteral("어비 어맹 가실 분 오세요 (2/6) VM HARD 46+ VG HARD 51+"),
         QStringLiteral("ビシャス邸宅ハード Lv46以上・猛毒ハード Lv51以上に行く方募集（2/6人）")},
        {QStringLiteral("어맹 가실분 오세요"),
         QStringLiteral("猛毒ハードに行く方募集")},
        {QStringLiteral("어영가실분 3분 오세여 (3/6)"),
         QStringLiteral("英雄ハードに行く方をあと3人募集（3/6人）")},
        {QStringLiteral("/all 어맹 가실 분 두 분 오세여 (4/6) 52+ BOSS RUN"),
         QStringLiteral("猛毒ハードのボス攻略、Lv52以上の参加者をあと2人募集（4/6人）")},
        {QStringLiteral("스승님을구해요!"), QStringLiteral("師匠募集")},
        {QStringLiteral("사던 아무나 출발직전이에요 (3/6)"),
         QStringLiteral("邪悪な英雄の墓、誰でも参加可、まもなく出発（3/6人）")},
        {QStringLiteral("사던 갈 분 계신가요?"),
         QStringLiteral("邪悪な英雄の墓に行く方いますか？")},
        {QStringLiteral("/all 사던가실분있나요!"), QStringLiteral("邪悪な英雄の墓に行く方いますか？")},
        {QStringLiteral("배덕가실 힐러 두분 계세요? (3/6)"),
         QStringLiteral("背徳、回復役あと2人いませんか？（3/6人）")},
        {QStringLiteral("마수 갈 힐러님!! 온리 유!!"),
         QStringLiteral("魔獣地獄、回復役募集。あなたが頼りです！")},
        {QStringLiteral("마수 가실 탱커 분 모셔요 50 dun tank 2/6"),
         QStringLiteral("魔獣地獄（Lv50）、タンク役募集（2/6人）")},
        {QStringLiteral("BI FULL RUN 52+ 4/6"),
         QStringLiteral("魔獣地獄の通し攻略、Lv52以上の参加者募集（4/6人）")},
        {QStringLiteral("마수가실 힐러 한분 오세여 (4/6)"),
         QStringLiteral("魔獣地獄、回復役をあと1人募集（4/6人）")},
        {QStringLiteral("마수가실 힐러한분 오세요 (5/6) BI 51+"),
         QStringLiteral("魔獣地獄、Lv51以上の回復役をあと1人募集（5/6人）")},
        {QStringLiteral("영던가실 탱커한분 오세여 (4/6) TOH 41+ tank"),
         QStringLiteral("英雄、Lv41以上のタンク役をあと1人募集（4/6人）")},
        {QStringLiteral("배덕 갈 힐러두분 모셔요 (3/6) IC 36+ dps"),
         QStringLiteral("背徳、Lv36以上の回復役をあと2人募集（3/6人）／英語欄は火力役募集")},
        {QStringLiteral("마수 가실분 (4/6) // +52 (4/6)"),
         QStringLiteral("魔獣地獄、Lv52以上の参加者募集（4/6人）")},
        {QStringLiteral("영던가실 분 3/6 / 42+ 4/6"),
         QStringLiteral("英雄、Lv42以上の参加者募集（3/6人）／追記（4/6人）")},
        {QStringLiteral("사던 갈 힐러 포함외 세 분 모십니다 (2/6)"),
         QStringLiteral("邪悪な英雄の墓、回復役とほか3人募集（2/6人）")},
        {QStringLiteral("배덕 가실 탱커 포함 두 명 구해요 4/6"),
         QStringLiteral("背徳、タンク役を含めてあと2人募集（4/6人）")},
        {QStringLiteral("39+ IC dps/heal (4/6)"),
         QStringLiteral("背徳、Lv39以上の火力役／回復役募集（4/6人）")},
        {QStringLiteral("+42 TOH 3/6"),
         QStringLiteral("英雄、Lv42以上の参加者募集（3/6人）")},
        {QStringLiteral("37+ IC 배덕가실분 4/6"),
         QStringLiteral("背徳、Lv37以上の参加者募集（4/6人）")},
        {QStringLiteral("VG 33+ VG 33 + dun 맹독 가실분 3/6 딜 힐 heal any"),
         QStringLiteral("猛毒、Lv33以上の火力役／回復役募集、他の職も可（3/6人）")},
        {QStringLiteral("TOH 43+ TOH 43+ dun 영던 가실 분 있나요? 2/6"),
         QStringLiteral("英雄、Lv43以上の参加者いますか？（2/6人）")},
        {QStringLiteral("VG HARD 52+ 어맹 가실분 3/6 힐 dps"),
         QStringLiteral("猛毒ハード、Lv52以上の回復役／火力役募集（3/6人）")},
        {QStringLiteral("VG 33+ VG 33 + dun healer 맹독 힐러 오세요 ~~~"),
         QStringLiteral("猛毒、Lv33以上の回復役募集")},
        {QStringLiteral("IC HARD 54+ ICH 54+ dun dps 어배 딜러 오세요 3/6"),
         QStringLiteral("背徳ハード、Lv54以上の火力役募集（3/6人）")},
        {QStringLiteral("TOH 41+ dun tank/dps 영던 탱 딜 오세요 4/6"),
         QStringLiteral("英雄、Lv41以上のタンク役／火力役募集（4/6人）")},
        {QStringLiteral("영던 42+ TOH healer + anyone ! 2/6"),
         QStringLiteral("英雄、Lv42以上の回復役募集、他の職も可（2/6人）")},
        {QStringLiteral("39+ IC 4/6 any class"),
         QStringLiteral("背徳、Lv39以上の参加者募集、職不問（4/6人）")},
        {QStringLiteral("IC 36+ (3/6) NEED DPS AND HEALER"),
         QStringLiteral("背徳、Lv36以上の火力役／回復役募集（3/6人）")},
        {QStringLiteral("36+ IC looking for tank or dps"),
         QStringLiteral("背徳、Lv36以上のタンク役／火力役募集")},
        {QStringLiteral("[ 35, 50 duns ] need healer 4/6"),
         QStringLiteral("背徳（Lv35）・魔獣地獄（Lv50）、回復役募集（4/6人）")},
        {QStringLiteral("[ 30 , 40 dun ] only healer 4/6"),
         QStringLiteral("猛毒（Lv30）・英雄（Lv40）、回復役のみ募集（4/6人）")},
        {QStringLiteral("[ 35, 58 dun ] 3/6 LF DPS"),
         QStringLiteral("背徳（Lv35）・Lv58のダンジョン、火力役募集（3/6人）")},
        {QStringLiteral("영던 42+ TOH anyone ! 2/6 없으면 그냥 가여"),
         QStringLiteral("英雄、Lv42以上の参加者募集、職不問（2/6人）。ほかに参加希望がなければ出発します")},
        {QStringLiteral("44+ VG HARD POSSIBLE TANKER HEALER DEALER SAVE"),
         QStringLiteral("猛毒ハード、Lv44以上のタンク役／回復役／火力役募集")},
        {QStringLiteral("42+ TOH HARD POSSIBLE DEALER HEALER SAVE 4/6)"),
         QStringLiteral("英雄ハード、Lv42以上の火力役／回復役募集（4/6人）")},
        {QStringLiteral("43+ TOH HARD DEALER HEALER SAVE BOSS RUN 3/6+"),
         QStringLiteral("英雄ハードのボス攻略、Lv43以上の火力役／回復役募集（3/6人＋）")},
        {QStringLiteral("/all TOEH HARD BOSS RUN DEAKER HIVE SAVE 2/6)"),
         QStringLiteral("邪悪な英雄の墓ハードのボス攻略、火力役／ハイブリッド募集（2/6人）")},
        {QStringLiteral("TOEH HARD BOSS RUN DEALER HIVE SAVE 5/6)"),
         QStringLiteral("邪悪な英雄の墓ハードのボス攻略、火力役／ハイブリッド募集（5/6人）")},
        {QStringLiteral("CC 56+ Full Run, last slot DPS 5/6"),
         QStringLiteral("合成の洞窟（CC）の通し攻略、Lv56以上の火力役をあと1人募集（5/6人）")},
        {QStringLiteral("CC 54+ full run, last slot 4/5"),
         QStringLiteral("合成の洞窟（CC）の通し攻略、Lv54以上の参加者をあと1人募集（4/5人）")},
        {QStringLiteral("CC 54+ last 2 spots any class"),
         QStringLiteral("合成の洞窟（CC）、Lv54以上、職不問であと2人募集")},
        {QStringLiteral("CC 56+ full run any class last spot"),
         QStringLiteral("合成の洞窟（CC）の通し攻略、Lv56以上、職不問であと1人募集")},
        {QStringLiteral("BI last spot 51+"), QStringLiteral("魔獣地獄、Lv51以上の参加者をあと1人募集")},
        {QStringLiteral("IC 3/5 NEED TANK"), QStringLiteral("背徳、タンク役募集（3/5人）")},
        {QStringLiteral("BI full run 51+ 3/5 any class"),
         QStringLiteral("魔獣地獄の通し攻略、Lv51以上の参加者募集、職不問（3/5人）")},
        {QStringLiteral("BI 3/5 any class 51+"),
         QStringLiteral("魔獣地獄、Lv51以上の参加者募集、職不問（3/5人）")},
        {QStringLiteral("TOEH req 46+ anny"), QStringLiteral("邪悪な英雄の墓、Lv46以上の参加者募集、職不問")},
        {QStringLiteral("IC req 3/5 tank- dps"), QStringLiteral("背徳、タンク役／火力役募集（3/5人）")},
        {QStringLiteral("TOHH BOSS ONLY 2/6"), QStringLiteral("英雄ハードのボス攻略、参加者募集（2/6人）")},
        {QStringLiteral("BI 51++LF Tank/DPS/Hyb/Heal 2/5"),
         QStringLiteral("魔獣地獄、Lv51以上のタンク役／火力役／ハイブリッド／回復役募集（2/5人）")},
        {QStringLiteral("63++ DUNGEON HEALER ONE DEALER ONE 3/5)"),
         QStringLiteral("ダンジョン、Lv63以上の回復役1人／火力役1人募集（3/5人）")},
        {QStringLiteral("63++ DUNGEON LAST HEALER ONE 4/5)"),
         QStringLiteral("ダンジョン、Lv63以上の回復役1人募集（4/5人）")},
        {QStringLiteral("+42 VG HARD +48 IC HARD BOSS RUN Healer 3/5"),
         QStringLiteral("猛毒ハード Lv42以上・背徳ハード Lv48以上のボス攻略、回復役募集（3/5人）")},
        {QStringLiteral("HARD VG (51+) DPS (4/6)"),
         QStringLiteral("猛毒ハード、Lv51以上の火力役募集（4/6人）")},
        {QStringLiteral("VG Hard (51+) Boss Run // tank (4/6)"),
         QStringLiteral("猛毒ハードのボス攻略、Lv51以上のタンク役募集（4/6人）")},
        {QStringLiteral("[52+] VG Hard dps (5/6)"),
         QStringLiteral("猛毒ハード、Lv52以上の火力役募集（5/6人）")},
        {QStringLiteral("어배 가실 힐 딜러 모셔요 4/6)"),
         QStringLiteral("背徳ハード、回復役／火力役募集（4/6人）")},
        {QStringLiteral("[+52] 어배(IC HARD) BOSS RUN 딜러 DPS 속사/기도/암흑 성기사 제외 (5/6)"),
         QStringLiteral("背徳ハードのボス攻略、Lv52以上の火力役募集（5/6人）。ラピッドシューター・プライヤー・カースドヴァンガードは対象外")},
        {QStringLiteral("어배가실 탱커 두분 구해요 클래스 검열이 있습니다"),
         QStringLiteral("背徳ハード、タンク役をあと2人募集。職の選考あり")},
        {QStringLiteral("46~48 dayliy field mission anyone"),
         QStringLiteral("Lv46〜48のデイリーフィールドミッションに行く方いますか？")},
        {QStringLiteral("field misson at 48 - 53,"), QStringLiteral("Lv48〜53のフィールドミッション")},
        {QStringLiteral("想加入臺灣工會的請加好友霧星098"),
         QStringLiteral("台湾ギルドに入りたい方は、霧星098にフレンド申請してください")},
        {QStringLiteral("어배 가실 힐러님 4/6 / +54 HARD IC 4/6"),
         QStringLiteral("背徳ハード、Lv54以上の回復役募集（4/6人）")},
        {QStringLiteral("38+ IC 배덕가실 탱커 한분 (4/6)"),
         QStringLiteral("背徳、Lv38以上のタンク役をあと1人募集（4/6人）")},
        {QStringLiteral("58+ HARD IC 어배가실 힐러 1분 5/6"),
         QStringLiteral("背徳ハード、Lv58以上の回復役をあと1人募集（5/6人）")},
        {QStringLiteral("Any 56,58, HARD IC, 63 runs ?"),
         QStringLiteral("Lv56・Lv58・背徳ハード・Lv63のどれかに行くPTありますか？")},
        {QStringLiteral("BI anny?"), QStringLiteral("魔獣地獄に行く方いますか？")},
        {QStringLiteral("IC - TOH anyone?"), QStringLiteral("背徳・英雄に行く方いますか？")},
        {QStringLiteral("anyone 52+ for BI full run"),
         QStringLiteral("Lv52以上で魔獣地獄の通し攻略に行く方いますか？")},
        {QStringLiteral("LFP IC 36+"), QStringLiteral("背徳のLv36以上のPTを探しています")},
        {QStringLiteral("LF PARTY FOR TOEH"), QStringLiteral("邪悪な英雄の墓に行くPTを探しています")},
        {QStringLiteral("/all 사던 탱딜힐하이브 모셔요   LF PARTY  FOR TOEH  3/6"),
         QStringLiteral("邪悪な英雄の墓、タンク役／火力役／回復役／ハイブリッド募集（3/6人）")},
        {QStringLiteral("사던 48+ 탱딜 구해요 (4/6) // Looking for a party for TOEH 48+ 4/6"),
         QStringLiteral("邪悪な英雄の墓、Lv48以上のタンク役／火力役募集（4/6人）")},
        {QStringLiteral("어배 가실 딜힐 모셔요 LF PARTY FOR ICH 54+ 5/6"),
         QStringLiteral("背徳ハード、Lv54以上の火力役／回復役募集（5/6人）")},
        {QStringLiteral("traveller's daily quest need tank 1/2 I'm healer"),
         QStringLiteral("旅人のデイリークエスト、タンク役募集（1/2人）。自分は回復役です")},
        {QStringLiteral("daily quest need 1 DPS (2/3) I am tank"),
         QStringLiteral("デイリークエスト、火力役をあと1人募集（2/3人）。自分はタンク役です")},
        {QStringLiteral("IC inv me please"), QStringLiteral("背徳のPTに入れて")},
        {QStringLiteral("Any dungeon goers ? 36,43, 51,. 64"),
         QStringLiteral("Lv36・Lv43・Lv51・Lv64のダンジョンに行く方いますか？")},
        {QStringLiteral("Anyone up for dungeons? 35, 45"),
         QStringLiteral("Lv35・Lv45のダンジョンに行く方いますか？")},
        {QStringLiteral("영던 아무나 오세요 (2/6)"), QStringLiteral("英雄、誰でも参加可（2/6人）")},
        {QStringLiteral("사던 아무나 2분 3/6"), QStringLiteral("邪悪な英雄の墓、誰でも参加可、あと2人募集（3/6人）")},
        {QStringLiteral("사던 아무나 한 분 45 DUN ANY 1 (4/6)"),
         QStringLiteral("邪悪な英雄の墓（Lv45）、職不問であと1人募集（4/6人）")},
        {QStringLiteral("사던 아무나 두분 45dun any2 3/6"),
         QStringLiteral("邪悪な英雄の墓（Lv45）、職不問であと2人募集（3/6人）")},
        {QStringLiteral("사던 아무나 한분 45 dungeon any 2 3/6"),
         QStringLiteral("邪悪な英雄の墓（Lv45）、職不問であと1人募集（3/6人）／英語欄はあと2人募集")},
        {QStringLiteral("마수 아무나 3분 BI any 1 5/6"),
         QStringLiteral("魔獣地獄、職不問であと3人募集／英語欄はあと1人募集（原文のPT表記は5/6人）")},
        {QStringLiteral("마수 아무나 2분 BI any 2 4/5"),
         QStringLiteral("魔獣地獄、職不問であと2人募集（原文のPT表記は4/5人）")},
        {QStringLiteral("영던 가실 아무나 2분 탱커는 없어요"),
         QStringLiteral("英雄、誰でも参加可、あと2人募集。タンク役はいません")},
        {QStringLiteral("영던 가실분 아무나 2분 선착마감"),
         QStringLiteral("英雄、誰でも参加可、あと2人募集。先着順で締め切ります")},
        {QStringLiteral("영던 가실 탱외1 모십니다.3/5"),
         QStringLiteral("英雄、タンク役募集、ほかに職不問で1人（3/5人）")},
        {QStringLiteral("영던 탱 딜 힐 모셔여 [ 4 0 dun ] any 3/5 아무나 오세요"),
         QStringLiteral("英雄（Lv40）、タンク役／火力役／回復役募集、他の職も歓迎（3/5人）")},
        {QStringLiteral("사던 하이브 딜러 오세여 3/6"), QStringLiteral("邪悪な英雄の墓、ハイブリッド／火力役募集（3/6人）")},
        {QStringLiteral("[+46] 사던 딜러/하이브 모십니다 (4/5)"),
         QStringLiteral("邪悪な英雄の墓、Lv46以上、火力役／ハイブリッド募集（4/5人）")},
        {QStringLiteral("사던 하이브님 오시면 좋겠어요..."), QStringLiteral("邪悪な英雄の墓、ハイブリッド募集")},
        {QStringLiteral("사던 하이브 2분 4/6"), QStringLiteral("邪悪な英雄の墓、ハイブリッド2人募集（4/6人）")},
        {QStringLiteral("사던 하이부님 오세요 (5/6)"), QStringLiteral("邪悪な英雄の墓、ハイブリッド募集（5/6人）")},
        {QStringLiteral("버땅 ~ 거섬 필드 미션 가실 분 (2/6)"),
         QStringLiteral("見捨てられた地・巨人の島のフィールドミッションに行く方募集（2/6人）")},
        {QStringLiteral("거섬~버땅~스페 필미가실분~(5/6)"),
         QStringLiteral("巨人の島・見捨てられた地・スペロのフィールドミッションに行く方募集（5/6人）")},
        {QStringLiteral("거섬 ~ 버땅 필미 갈 분!?"),
         QStringLiteral("巨人の島・見捨てられた地のフィールドミッションに行く方募集")},
        {QStringLiteral("버땅 ~ 거섬 갈 분?"), QStringLiteral("見捨てられた地・巨人の島に行く方募集")},
        {QStringLiteral("어맹 3탐 가실 분 4/6 클래스 안 겹치게 갈게요. 귓 부탁드려요."),
         QStringLiteral("猛毒ハード、3回分を一緒に回る方募集（4/6人）。職が重ならないように組みます。参加希望はささやきで連絡してください")},
        {QStringLiteral("어맹 4탐 가실 분 2/6 클래스 안 겹치게 갑니다 귓 부탁드립니다."),
         QStringLiteral("猛毒ハード、4回分を一緒に回る方募集（2/6人）。職が重ならないように組みます。参加希望はささやきで連絡してください")},
        {QStringLiteral("탱커님 오세여 오시면 좋겠어요 맹독팟 3/6"),
         QStringLiteral("猛毒PT、タンク役募集（3/6人）。来てくれると嬉しいです")},
        {QStringLiteral("멋진 탱님 오세요 어맹팟 (3/6) 다시 말하지만 힐러님도 환영해요"),
         QStringLiteral("猛毒ハードPT、頼もしいタンク役募集（3/6人）。改めて、回復役も歓迎です")},
        {QStringLiteral("심심하신 딜러님 와주세요 배덕팟 2/6 누차 말하지만 저렙 힐러님은 다른 힐러님 환영이랍니다"),
         QStringLiteral("背徳PT、手が空いている火力役募集（2/6人）。繰り返しになりますが、低レベルの回復役さんいわく、回復役の追加も歓迎だそうです")},
        {QStringLiteral("어비 어배 가실 2분"), QStringLiteral("ビシャス邸宅ハード・背徳ハードに行く方をあと2人募集")},
        {QStringLiteral("맹독 힐러 없이 갈 두 분 또는 힐러 님 (3/6)"),
         QStringLiteral("猛毒、回復役なしで行ける方をあと2人、または回復役募集（3/6人）")},
        {QStringLiteral("영던 탱커 없이 가실 1분 4/6"),
         QStringLiteral("英雄、タンク役なしで行ける方をあと1人募集（4/6人）")},
        {QStringLiteral("어려운 던전 58+ 가실 힐러 분 2/6"), QStringLiteral("ハードダンジョン、Lv58以上の回復役募集（2/6人）")},
        {QStringLiteral("57+ 덩굴미로 그리고 42+ hard 어영 가실분 모십니다 딜 힐 구해요 4/6)"),
         QStringLiteral("ツル迷路（Lv57以上）・英雄ハード（Lv42以上）、火力役／回復役募集（4/6人）")},
        {QStringLiteral("어비 가실 딜러, 하이브 구해요 (3/6) 검투,저격,무희,기도"),
         QStringLiteral("ビシャス邸宅ハード（VM）、火力役／ハイブリッド募集（3/6人）。募集職は剣闘士・スナイパー・ダンサー・プライヤー")},
        {QStringLiteral("공허 64+ 하이브 두분 모십니다 4/6"), QStringLiteral("空虚の塔、Lv64以上のハイブリッドあと2人募集（4/6人）")},
        {QStringLiteral("맹독 탱 님 모십니다 30 dun tanker 2 3/6"), QStringLiteral("猛毒（Lv30）、タンク役あと2人募集（3/6人）")},
        {QStringLiteral("[ [ 영던 40 DUN ] ] 힐러 , 오세여 40 dun HEALER"),
         QStringLiteral("英雄（Lv40）、回復役募集")},
        {QStringLiteral("[ 배덕 35 dun ] 힐 딜 모셔여 (2/6)"),
         QStringLiteral("背徳（Lv35）、回復役／火力役募集（2/6人）")},
        {QStringLiteral("배덕 힐 딜 모서여 35 dun DPS, HEALER (4/6) !!"),
         QStringLiteral("背徳（Lv35）、回復役／火力役募集（4/6人）")},
        {QStringLiteral("[[ 배덕 ]] 힐 딜 모셔여 2/6 35 dun healer any 3/6"),
         QStringLiteral("背徳（Lv35）、回復役／火力役募集（2/6人）／英語欄は回復役＋職不問で募集（3/6人）")},
        {QStringLiteral("[[ 영던 40 DUN ]] 딜, 외 2 모셔요 2/6 40 dun DPS, ANY 3/6"),
         QStringLiteral("英雄（Lv40）、火力役募集、ほかに職不問で2人（2/6人）／英語欄は火力役＋職不問で募集（3/6人）")},
        {QStringLiteral("배덕 힐러 모셔여 2/6 35 dun HEALER 3/6"),
         QStringLiteral("背徳（Lv35）、回復役募集（2/6人）／英語欄は回復役募集（3/6人）")},
        {QStringLiteral("어배 보탐 검투 제외 딜러 분 모서여 ~~ 2/6 주술도 괜춘 속사수도 가능!"),
         QStringLiteral("背徳ハードのボス攻略、剣闘士以外の火力役募集（2/6人）。シャーマン・ラピッドシューターも可")},
        {QStringLiteral("어맹 보탐 탱커 모십니다 (4/6)"),
         QStringLiteral("猛毒ハードのボス攻略、タンク役募集（4/6人）")},
        {QStringLiteral("어영보탐.. 저격 제외 딜러 한분"),
         QStringLiteral("英雄ハードのボス攻略、スナイパー以外の火力役をあと1人募集")},
        {QStringLiteral("배덕 검투 수호병 무희 학자 제외 아무나 2분"),
         QStringLiteral("背徳、剣闘士・ディフェンダー・ダンサー・学者以外であと2人募集")},
        {QStringLiteral("합성탑 수호/학자 제외 아무나 두분 (4/6)"),
         QStringLiteral("「합성탑」、ディフェンダー・学者以外であと2人募集（4/6人）")},
        {QStringLiteral("영사 가실 탱 딜 힐 하이브 모셔요 40,45 dun any 2/6"),
         QStringLiteral("英雄（Lv40）・邪悪な英雄の墓（Lv45）、タンク役／火力役／回復役／ハイブリッド募集（2/6人）／英語欄は職不問")},
        {QStringLiteral("영 사 힐러 포함 아무나 2 40,45 dun any 3/6"),
         QStringLiteral("英雄（Lv40）・邪悪な英雄の墓（Lv45）、回復役を含めてあと2人募集、ほかは職不問（3/6人）")},
        {QStringLiteral("영사 힐 포함 아무나 두 명 40,45 dun healer, any 4/6"),
         QStringLiteral("英雄（Lv40）・邪悪な英雄の墓（Lv45）、回復役を含めてあと2人募集、ほかは職不問（4/6人）")},
        {QStringLiteral("영사 딜 오세요 40,45 dun DPS 4/6"),
         QStringLiteral("英雄（Lv40）・邪悪な英雄の墓（Lv45）、火力役募集（4/6人）")},
        {QStringLiteral("영사 힐 모셔요 [40,45 dun] only healer 4/6"),
         QStringLiteral("英雄（Lv40）・邪悪な英雄の墓（Lv45）、回復役のみ募集（4/6人）")},
        {QStringLiteral("영사 딜모셔요 ~4/6"), QStringLiteral("英雄・邪悪な英雄の墓、火力役募集（4/6人）")},
        {QStringLiteral("영사던 힐러님~"), QStringLiteral("英雄・邪悪な英雄の墓、回復役募集")},
        {QStringLiteral("영 사 아무나 오세요 40,45 DUN any (2/5)"),
         QStringLiteral("英雄（Lv40）・邪悪な英雄の墓（Lv45）、職不問で参加者募集（2/5人）")},
        {QStringLiteral("영사 가실 아무나 모셔요 40, 45dun any 2/6 예약도 받습니다... 아무나 3 분"),
         QStringLiteral("英雄（Lv40）・邪悪な英雄の墓（Lv45）、職不問で参加者をあと3人募集（2/6人）。予約も受付中")},
        {QStringLiteral("영사던 아무나 구해요 40/45 dungeon ANY 3/5 예약 받습니다! 아무나 두명"),
         QStringLiteral("英雄（Lv40）・邪悪な英雄の墓（Lv45）、職不問で参加者をあと2人募集（3/5人）。予約も受付中")},
        {QStringLiteral("영 사 갈 LAST ONE (3/4)"),
         QStringLiteral("英雄・邪悪な英雄の墓に行く方をあと1人募集（3/4人）")},
        {QStringLiteral("IC+37 DPS. Anyone 3/6"), QStringLiteral("背徳、Lv37以上の火力役募集、他の職も可（3/6人）")},
        {QStringLiteral("IC+37anyone 4/6"), QStringLiteral("背徳、Lv37以上の参加者募集、職不問（4/6人）")},
        {QStringLiteral("IC 37+ Tank, DPS req(2/6)"), QStringLiteral("背徳、Lv37以上のタンク役／火力役募集（2/6人）")},
        {QStringLiteral("IC 37+ Tank1 req(4/6)"), QStringLiteral("背徳、Lv37以上のタンク役1人募集（4/6人）")},
        {QStringLiteral("IC 37+ req (2/6)"), QStringLiteral("背徳、Lv37以上の参加者募集（2/6人）")},
        {QStringLiteral("VT FULL RUN 63+ 3/6"), QStringLiteral("空虚の塔の通し攻略、Lv63以上の参加者募集（3/6人）")},
        {QStringLiteral("TOEH FULL RUN!"), QStringLiteral("邪悪な英雄の墓の通し攻略")},
        {QStringLiteral("ICH & CC boss run need healer 4/6"),
         QStringLiteral("背徳ハード・合成の洞窟（CC）のボス攻略、回復役募集（4/6人）")},
        {QStringLiteral("검투사 켈카장비 두개 사요"), QStringLiteral("剣闘士用のケルカロックス装備を2点買います")},
        {QStringLiteral("유일 손목보호구 먹고 올게요."), QStringLiteral("ユニークの腕装備を拾ってきます")},
        {QStringLiteral("제련 실패해서 3% 확률로 장비가 부서졌습니다. 운영자도 뿌개질 예정"),
         QStringLiteral("精錬に失敗して、3%の確率で装備が壊れました。運営もそのうちぶっ壊れる予定です")},
        {QStringLiteral("온전 - 얼광 - 달오름 숙제 가실 분 (3/6)"),
         QStringLiteral("温泉宿周辺・氷鉱山・月昇りの山の日課に行く方募集（3/6人）")},
        {QStringLiteral("얼광-달오름 필드미션가실분"),
         QStringLiteral("氷鉱山・月昇りの山のフィールドミッションに行く方募集")},
        {QStringLiteral("/all 해오름 달오름 칼바람 필미 하실분 (2/6)"),
         QStringLiteral("日の出の山・月昇りの山・烈風の谷のフィールドミッションに行く方募集（2/6人）")},
        {QStringLiteral("칼바람--달오름--해오름 필드 미션 하실 분 모셔여~"),
         QStringLiteral("烈風の谷・月昇りの山・日の出の山のフィールドミッションに行く方募集")},
        {QStringLiteral("해오름  마을 / 칼바람 요새 미션가실분 오세요"),
         QStringLiteral("日昇りの町・烈風の砦のミッションに行く方募集")},
        {QStringLiteral("달오름산 요새, 해오름 요새 필미하실분?"),
         QStringLiteral("月昇りの山の砦・日の出の山の砦のフィールドミッションに行く方募集")},
        {QStringLiteral("얼음처마 필미 하실 분 모십니다 3/6"),
         QStringLiteral("氷の軒のフィールドミッションに行く方募集（3/6人）")},
        {QStringLiteral("거섬만 미션 하싧분~"), QStringLiteral("巨人の島のミッションだけ行く方募集")},
        {QStringLiteral("얼음 처마만 하는 필드미션 있나요?"),
         QStringLiteral("氷の軒だけ回るフィールドミッションのPTはありますか？")},
        {QStringLiteral("칼바람만 하는 필미 잇나요?"),
         QStringLiteral("烈風の谷だけ回るフィールドミッションのPTはありますか？")},
        {QStringLiteral("Vine Maze BOSS RUN (3/6)"),
         QStringLiteral("ツル迷路のボス攻略、参加者募集（3/6人）")},
        {QStringLiteral("CRYSTAL  CAVE [54+] 2/6 (1 of the slots is reserved so 3/6)"),
         QStringLiteral("合成の洞窟（CC）、Lv54以上の参加者募集（2/6人、予約1枠込みで3/6人）")},
        {QStringLiteral("Crystal Cave [58+] 4/6 (2 slots reserved, need a tank"),
         QStringLiteral("合成の洞窟（CC）、Lv58以上のタンク役募集（4/6人、予約2枠）")},
        {QStringLiteral("/all Crystal Cave [58+] 4/6 (2 slots reserved, need a tank"),
         QStringLiteral("合成の洞窟（CC）、Lv58以上のタンク役募集（4/6人、予約2枠）")},
        {QStringLiteral("Heroes Tomb [41+] 2/6"), QStringLiteral("英雄、Lv41以上の参加者募集（2/6人）")},
        {QStringLiteral("Crystal Cave [54+] need tank 3/6, add me"),
         QStringLiteral("合成の洞窟（CC）、Lv54以上のタンク役募集（3/6人）。参加希望なら連絡して")},
        {QStringLiteral("Crystal Cave [54+] need tank 3/6, send me a join request"),
         QStringLiteral("合成の洞窟（CC）、Lv54以上のタンク役募集（3/6人）。参加希望なら申請して")},
        {QStringLiteral("배덕 영던 갈 분 모십니다 // 35,40 dungeon add me (2/6)"),
         QStringLiteral("背徳（Lv35）・英雄（Lv40）に行く方募集（2/6人）。参加希望なら連絡して")},
        {QStringLiteral("배덕 영던 가실 탱  딜  분 모셔요 35, 40 dun add me tank dps 3/6 ~~"),
         QStringLiteral("背徳（Lv35）・英雄（Lv40）、タンク役／火力役募集（3/6人）。参加希望なら連絡して")},
        {QStringLiteral("영던 배덕 갈 힐러/딜러 분 모십니다 // 40,35 dungeons DPS/HEALER (4/6)"),
         QStringLiteral("英雄（Lv40）・背徳（Lv35）、回復役／火力役募集（4/6人）")},
        {QStringLiteral("배덕 영던 가실 탱 분 모집합니다 35,40dun dps 2/6"),
         QStringLiteral("背徳（Lv35）・英雄（Lv40）、タンク役募集（2/6人）／英語欄は火力役募集")},
        {QStringLiteral("배덕 영던 갈 딜러 분 모십니다 35, 40 dun DPS 5/6  $$"),
         QStringLiteral("背徳（Lv35）・英雄（Lv40）、火力役募集（5/6人） $$")},
        {QStringLiteral("영던 배덕 갈 힐러 분 오세요 40,35 dun add me healer 3/6 __"),
         QStringLiteral("英雄（Lv40）・背徳（Lv35）、回復役募集（3/6人）。参加希望なら連絡して __")},
        {QStringLiteral("배덕 영던 가실 딜러 분 모십니다 35,40 dungeons add me dps 5/6**"),
         QStringLiteral("背徳（Lv35）・英雄（Lv40）、火力役募集（5/6人）。参加希望なら連絡して **")},
        {QStringLiteral("영던 배덕 갈 힐러 분 오세요 40,35 dun healer 3/6 귓말 주세요"),
         QStringLiteral("英雄（Lv40）・背徳（Lv35）、回復役募集（3/6人）。参加希望ならささやきで連絡して")},
        {QStringLiteral("배덕 영던 가실 딜러 분 모십니다 35,40 dun 신청해주세요 dps 4/6"),
         QStringLiteral("背徳（Lv35）・英雄（Lv40）、火力役募集（4/6人）。参加希望なら申請して")},
        {QStringLiteral("영던 배덕 갈 분 구합니다 40,35 dun (2/6) ^^✨"),
         QStringLiteral("英雄（Lv40）・背徳（Lv35）に行く方募集（2/6人） ^^✨")},
    };
    for (const auto &[original, expected] : recruitment) {
        QVERIFY(appendNotice(original));
        const auto row = history.index(history.rowCount() - 1, 0);
        QCOMPARE(row.data(ChatHistory::MessageRole).toString(), original);
        QCOMPARE(row.data(ChatHistory::TranslationRole).toString(), expected);
    }
    QVERIFY(ollama.requests.isEmpty());

    qsizetype requests = 0;
    for (const auto &notice : {
             QStringLiteral("CC full run need 3 DPS 5/6"),
             QStringLiteral("CC 55+ last 2 spots 5/6"),
             QStringLiteral("CC 55+ last slot DPS2 4/6"),
             QStringLiteral("BI 52+ last spot 51+"),
             QStringLiteral("TOEH HARD BOSS RUN DPS HIVE SAVE 4/6+1"),
             QStringLiteral("Crystal Cave [54+] tank add me"),
             QStringLiteral("TOH 40+ DPS 4"),
             QStringLiteral("IC+37 Tank2 5/6"),
             QStringLiteral("[35,50 dun] only tank and any 5/6"),
             QStringLiteral("영 사 힐러 포함 아무나 2 45,40 dun any 3/6"),
             QStringLiteral("영사던 아무나 오세요 45,40 dun any 3/6"),
             QStringLiteral("영사 아무나 모십니다 40,45 dun any 4/5 예약도 받습니다... 아무나 2분"),
             QStringLiteral("영사 아무나 오세요 40,45 dun any 3/5 예약은 안 받습니다"),
             QStringLiteral("영사 갈 last one 2/4"),
             QStringLiteral("영사 갈 last one 4/4"),
             QStringLiteral("합성탑 아무나 3분 4/6"),
             QStringLiteral("광장에서 2분 기다려 주세요."),
             QStringLiteral("칼바람이 많이 불어요."),
             QStringLiteral("해오름 합성지역 필미 하실분"),
             QStringLiteral("칼바람 필미 하실분 (7/6)"),
             QStringLiteral("해오름 필미 하실분 말고 다른 분"),
             QStringLiteral("하이브 필미 하실분"),
             QStringLiteral("VM hard 49-46 tank (4/6)"),
             QStringLiteral("VG hard 44-48 healer (3/6"),
             QStringLiteral("Crystal Cave [54+] 2/6 (1 slot reserved so 4/6)"),
             QStringLiteral("+44 VG hard +51 IC hard boss run healer come on6/6"),
             QStringLiteral("+41 VG hard +47 IC hard boss run healer come on (4/6"),
             QStringLiteral("어비 어맹 가실 분 오세요 (2/6) VG HARD 46+ VM HARD 51+"),
             QStringLiteral("사던 딜러 오세요 (6/6)"),
             QStringLiteral("탱님 오세요 맹독팟 6/6"),
             QStringLiteral("탱님 오세요 맹독팟 3/6 초보는 가입할 수 없어요."),
             QStringLiteral("어맹 힐러 없이 갈 세 분 또는 힐러 님 5/6"),
             QStringLiteral("[[ 배덕 35 dun ] 탱, 모셔여"),
             QStringLiteral("[ 배덕 35 dun ] 탱, 모셔여 37 dun tank"),
             QStringLiteral("영던가실 탱커한분 오세여 (4/6) BI 51+ tank"),
             QStringLiteral("마수가실 딜러두분 오세여 (5/6) BI 51+ dps"),
             QStringLiteral("Any dungeon goers? 36.43"),
             QStringLiteral("영던 가실 힐러포함외 두 분 모셔요 (4/6)"),
             QStringLiteral("51+ BI 배덕가실분 4/6"),
             QStringLiteral("VG 33+ VG 34+ dun 맹독 가실분 3/6 딜 힐"),
             QStringLiteral("VG 33+ VG 34 + dun healer 맹독 힐러 오세요"),
             QStringLiteral("VG 33+ VG 33 + dun healer 맹독 탱커 오세요"),
             QStringLiteral("IC 53+ IC 53 + dun tank 어배 탱커 오세요"),
             QStringLiteral("IC HARD 53+ 배덕 가실분 3/6 탱커 dps"),
             QStringLiteral("영던 40+ IC healer + anyone ! 2/6"),
             QStringLiteral("마수가실 분 4/6 / +51 6/6"),
             QStringLiteral("39+ IC 3/6 anyone 4/6"),
             QStringLiteral("42+ TOH 4/6 anyone 초보는 안됩니다"),
             QStringLiteral("52+ HARD IC 어맹가실 힐러한분 5/6"),
             QStringLiteral("52+ VG hard tank save"),
             QStringLiteral("52+ VG hard BOSS RUN DPS FULL RUN (4/6)"),
             QStringLiteral("[+52] 어배(VG HARD) BOSS RUN 딜러 DPS 속사/기도 제외 (5/6)"),
             QStringLiteral("[+52] 어배(IC HARD) BOSS RUN 탱커 DPS 기도 제외 (5/6)"),
             QStringLiteral("어맹가실분 3분 오세여 (5/6) 52+ BOSS RUN"),
             QStringLiteral("52+ VG HARD tank healer save 4/6+1"),
             QStringLiteral("52~50 daily field mission any"),
             QStringLiteral("field mission at 53 - 48"),
             QStringLiteral("daily quest need 2 tanks 1/2 im healer"),
             QStringLiteral("어배 보탐 검투 제외 딜러 모서여 3/6 낮은 레벨은 안됩니다"),
             QStringLiteral("사던 하이브 2분 (5/6)"),
             QStringLiteral("사던 아무나 한분 40 dun any 1 5/6"),
             QStringLiteral("마수 아무나 2분 IC any 1 5/6"),
             QStringLiteral("영던 탱 딜 힐 모셔여 [ 4 1 dun ] any 3/5 아무나 오세요"),
             QStringLiteral("사던 탱딜 모셔요 LF PARTY FOR BI 4/6"),
             QStringLiteral("사던 48+ 탱딜 모셔요 LF PARTY FOR TOEH 49+ 4/6"),
             QStringLiteral("사던 탱딜 모셔요 (3/6) LF PARTY FOR TOEH 4/6"),
             QStringLiteral("배덕 영던 갈 분 모십니다 40,35 dungeon add me (2/6)"),
             QStringLiteral("영던 배덕 갈 분 구합니다 40,35 dun 2/6** +1 healer"),
             QStringLiteral("영던 배덕 갈 분 구합니다 40,35 dun 2/6/8"),
             QStringLiteral("거섬 필미가실 분 (2/6"),
             QStringLiteral("스승님을 만났어요."),
         }) {
        QVERIFY(appendNotice(notice));
        const auto pending = history.index(history.rowCount() - 1, 0);
        QVERIFY2(pending.data(ChatHistory::TranslationPendingRole).toBool(), qPrintable(notice));
        ++requests;
        QTRY_COMPARE(ollama.requests.size(), requests);
        ollama.respond(requests - 1, {}, "503 Service Unavailable");
        QTRY_VERIFY(!pending.data(ChatHistory::TranslationPendingRole).toBool());
    }
}

void OllamaTest::fallsBackForPublicChatOnly()
{
    const QTemporaryDir directory;
    const auto logPath = directory.filePath(QStringLiteral("cact.log"));
    cact::DiagnosticLog diagnostics(logPath);
    QVERIFY(diagnostics.isEnabled());
    LocalOllama local;
    LocalOllama remote;
    QVERIFY(local.server.listen(QHostAddress::LocalHost));
    QVERIFY(remote.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend ollama(QStringLiteral("synthetic-test"), local.server.serverPort(), 5s);
    cact::OpenAiTranslationBackend luna("synthetic-api-key",
        QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(remote.server.serverPort())), 5s);
    ChatHistory history;
    cact::ChatTranslation translation(history, ollama, nullptr, &luna);

    QVERIFY(translation.appendReceivedChat({QStringLiteral("Public test sender"), QStringLiteral("Open the gate."),
                                         cact::ChatChannel::Normal, cact::MessageKind::Chat}));
    QTRY_COMPARE(local.requests.size(), 1);
    local.respond(0, success);
    QTRY_COMPARE(history.index(0, 0).data(ChatHistory::TranslationRole).toString(), QStringLiteral("合成の訳文"));
    QVERIFY(remote.requests.isEmpty());

    const auto original = QStringLiteral("회복약 두 개를 주세요. Bring three flags too.");
    QVERIFY(translation.appendReceivedChat({QStringLiteral("Public test sender"), original,
                                         cact::ChatChannel::World, cact::MessageKind::Chat}));
    QTRY_COMPARE(local.requests.size(), 2);
    local.respond(1, QByteArrayLiteral(
        R"({"done":true,"message":{"role":"assistant","content":"回復薬 두 개をください。"}})"));
    QTRY_COMPARE(remote.requests.size(), 1);
    const auto &request = remote.requests.first();
    QCOMPARE(request.requestLine, QByteArrayLiteral("POST /v1/responses HTTP/1.1"));
    QVERIFY(request.headers.toLower().contains("authorization: bearer synthetic-api-key"));
    QCOMPARE(request.body.value("model").toString(), QStringLiteral("gpt-6-luna"));
    QCOMPARE(request.body.value("input").toString(), original);
    const auto instructions = request.body.value("instructions").toString();
    QVERIFY(instructions.contains(QStringLiteral("Korean and English")));
    QVERIFY(instructions.contains(QStringLiteral("参加希望なら申請して")));
    QVERIFY(instructions.contains(QStringLiteral("参加希望なら連絡して")));
    QVERIFY(instructions.contains(QStringLiteral("PTに入れて")));
    QCOMPARE(request.body.value("store"), QJsonValue(false));
    QVERIFY(!request.body.contains("tools"));
    QVERIFY(!QJsonDocument(request.body).toJson().contains("Public test sender"));
    QVERIFY(history.index(1, 0).data(ChatHistory::TranslationPendingRole).toBool());

    const auto verified = QByteArrayLiteral(
        R"({"status":"completed","output":[{"type":"message","role":"assistant","status":"completed",)"
        R"("content":[{"type":"output_text","text":"回復薬を2個と旗を3本ください。"}]}]})");
    remote.respond(0, verified);
    QTRY_COMPARE(history.index(1, 0).data(ChatHistory::TranslationRole).toString(),
                 QStringLiteral("回復薬を2個と旗を3本ください。"));

    QVERIFY(translation.appendReceivedChat({{}, original, cact::ChatChannel::Shout, cact::MessageKind::Chat}));
    QTRY_COMPARE(local.requests.size(), 3);
    local.respond(2, {}, "503 Service Unavailable");
    QTRY_COMPARE(remote.requests.size(), 2);
    auto incorrect = verified;
    incorrect.replace("2個", "3個");
    remote.respond(1, incorrect);
    QTRY_VERIFY(history.index(2, 0).data(ChatHistory::TranslationFailedRole).toBool());
    QVERIFY(history.index(2, 0).data(ChatHistory::TranslationRole).toString().isEmpty());

    const cact::ChatEvent privateChat{QStringLiteral("Private test sender"),
        QStringLiteral("CACT_SYNTHETIC_PRIVATE_BODY"), cact::ChatChannel::Whisper, cact::MessageKind::Chat};
    QVERIFY(translation.appendReceivedChat(privateChat));
    QVERIFY(history.index(3, 0).data(ChatHistory::OriginalOnlyRole).toBool());
    QVERIFY(translation.append(privateChat, TranslationLanguage::English));
    QTRY_COMPARE(local.requests.size(), 4);
    local.respond(3, {}, "503 Service Unavailable");
    QTRY_VERIFY(history.index(4, 0).data(ChatHistory::TranslationFailedRole).toBool());
    QCOMPARE(remote.requests.size(), 2);

    QVERIFY(translation.appendReceivedChat({QStringLiteral("합성"), QStringLiteral("/all ") + original, cact::ChatChannel::World,
                                         cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    QTRY_COMPARE(local.requests.size(), 5);
    local.respond(4, {}, "503 Service Unavailable");
    QTRY_COMPARE(remote.requests.size(), 3);
    QCOMPARE(remote.requests.last().body.value("input").toString(), original);
    QVERIFY(!QJsonDocument(remote.requests.last().body).toJson().contains(QStringLiteral("합성").toUtf8()));
    remote.respond(2, verified);
    QTRY_COMPARE(history.index(5, 0).data(ChatHistory::TranslationRole).toString(),
                 QStringLiteral("回復薬を2個と旗を3本ください。"));

    const auto partyBody = QStringLiteral("CACT_SYNTHETIC_PRIVATE_PARTY_BODY");
    cact::ChatEvent partyChat{QStringLiteral("Party test sender"), partyBody, cact::ChatChannel::Party,
                             cact::MessageKind::Chat, cact::MessageOrigin::Unverified};
    QVERIFY(translation.appendReceivedChat(partyChat));
    QVERIFY(history.index(6, 0).data(ChatHistory::OriginalOnlyRole).toBool());
    partyChat.origin = cact::MessageOrigin::Server;
    QVERIFY(translation.appendReceivedChat(partyChat));
    QTRY_COMPARE(local.requests.size(), 6);
    const auto partyRequest = local.requests.last().body.value("messages").toArray();
    QCOMPARE(partyRequest.at(1).toObject().value("content").toString(), partyBody);
    QVERIFY(!QJsonDocument(local.requests.last().body).toJson().contains("Party test sender"));
    local.respond(5, {}, "503 Service Unavailable");
    QTRY_VERIFY(history.index(7, 0).data(ChatHistory::TranslationFailedRole).toBool());
    QCOMPARE(remote.requests.size(), 3);

    QFile log(logPath);
    QVERIFY(log.open(QIODevice::ReadOnly));
    const auto entries = log.readAll();
    QVERIFY(entries.contains("Trying OpenAI fallback (unexpected writing system)"));
    QVERIFY(entries.contains("Chat translation accepted after OpenAI fallback"));
    QVERIFY(entries.contains("Showing original chat (quantity mismatch) after OpenAI fallback"));
    QVERIFY(!entries.contains(original.toUtf8()));
    QVERIFY(!entries.contains("回復薬を2個と旗を3本ください"));
    QVERIFY(!entries.contains("test sender"));
    QVERIFY(!entries.contains("CACT_SYNTHETIC_PRIVATE_BODY"));
    QVERIFY(!entries.contains(partyBody.toUtf8()));
    QVERIFY(!entries.contains(QStringLiteral("합성").toUtf8()));
    QVERIFY(!entries.contains("synthetic-api-key"));
}

void OllamaTest::fallsBackWithoutOllamaDuringCredentialRestore()
{
    using enum cact::ChatChannel;
    LocalOllama remote;
    QVERIFY(remote.server.listen(QHostAddress::LocalHost));
    cact::OpenAiTranslationBackend fallback({},
        QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(remote.server.serverPort())), 5s);
    OllamaTranslationBackend offline(QStringLiteral("synthetic-test"), 0, 5s);
    QSignalSpy localRequests(&offline, &cact::TranslationBackend::finished);
    ChatHistory history;
    cact::ChatTranslation translation(history, offline, nullptr, &fallback);
    translation.setFallbackRestoring(true);
    const auto message = QStringLiteral("북문에서 기다릴게요.");
    for (const auto channel : {World, Party, Guild, Whisper, Mail}) {
        QVERIFY(translation.appendReceivedChat({QStringLiteral("Synthetic Sender"), message, channel,
            cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    }
    QVERIFY(translation.appendReceivedChat({{}, message, World, cact::MessageKind::Chat, cact::MessageOrigin::Client}));
    const auto row = history.index(0, 0);
    QVERIFY(row.data(ChatHistory::TranslationPendingRole).toBool());
    for (int i = 1; i < history.rowCount(); ++i) {
        QVERIFY(!history.index(i, 0).data(ChatHistory::TranslationPendingRole).toBool());
    }
    QVERIFY(remote.requests.isEmpty());
    QVERIFY(fallback.setChatGptSession("synthetic-plan-token", QStringLiteral("gpt-6-luna")));
    translation.setFallbackRestoring(false);
    translation.setFallbackRestoring(false);
    QTRY_COMPARE(remote.requests.size(), 1);
    const auto &request = remote.requests.first().body;
    QCOMPARE(request.value("input").toArray().first().toObject().value("content").toString(), message);
    QVERIFY(!QJsonDocument(request).toJson().contains("Synthetic Sender"));
    remote.respond(0, QByteArrayLiteral(
        R"(data: {"type":"response.completed","response":{"status":"completed","output":[)"
        R"({"type":"message","role":"assistant","status":"completed","content":[)"
        R"({"type":"output_text","text":"北門で待っています。"}]}]}})" "\n\n"));
    QTRY_COMPARE(row.data(ChatHistory::TranslationRole).toString(), QStringLiteral("北門で待っています。"));
    fallback.clearCredential();
    translation.setFallbackRestoring(true);
    QVERIFY(translation.appendReceivedChat({{}, message, World, cact::MessageKind::Chat}));
    const auto rejected = history.index(history.rowCount() - 1, 0);
    QVERIFY(rejected.data(ChatHistory::TranslationPendingRole).toBool());
    translation.setFallbackRestoring(false);
    QVERIFY(rejected.data(ChatHistory::TranslationFailedRole).toBool());
    QCOMPARE(remote.requests.size(), 1);
    QCOMPARE(localRequests.size(), 0);
}

void OllamaTest::fallsBackWhenOllamaStopsOrModelIsMissing()
{
    LocalOllama local;
    LocalOllama remote;
    QVERIFY(local.server.listen(QHostAddress::LocalHost));
    QVERIFY(remote.server.listen(QHostAddress::LocalHost));
    const auto port = local.server.serverPort();
    OllamaTranslationBackend ollama(QStringLiteral("synthetic-test"), port, 5s);
    cact::OpenAiTranslationBackend fallback({},
        QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(remote.server.serverPort())), 5s);
    QVERIFY(fallback.setChatGptSession("synthetic-plan-token", QStringLiteral("gpt-6-luna")));
    ChatHistory history;
    cact::ChatTranslation translation(history, ollama, nullptr, &fallback);
    const cact::ChatEvent chat{{}, QStringLiteral("Meet me at the old well."), cact::ChatChannel::World,
                               cact::MessageKind::Chat, cact::MessageOrigin::Server};
    for (int row = 0; row < 2; ++row) {
        QVERIFY(translation.appendReceivedChat(chat));
        if (row == 0) {
            QTRY_COMPARE(local.requests.size(), 1);
            local.respond(0, R"({"error":"model not found"})", "404 Not Found");
            local.server.close();
        }
        QTRY_COMPARE_WITH_TIMEOUT(remote.requests.size(), row + 1, 2000);
        remote.respond(row, QByteArrayLiteral(
            R"(data: {"type":"response.completed","response":{"status":"completed","output":[)"
            R"({"type":"message","role":"assistant","status":"completed","content":[)"
            R"({"type":"output_text","text":"古い井戸で会いましょう。"}]}]}})" "\n\n"));
        QTRY_COMPARE(history.index(row, 0).data(ChatHistory::TranslationRole).toString(),
                     QStringLiteral("古い井戸で会いましょう。"));
    }
    QVERIFY(local.server.listen(QHostAddress::LocalHost, port));
    QVERIFY(translation.appendReceivedChat(chat));
    QTRY_COMPARE(local.requests.size(), 2);
    local.respond(1, success);
    QTRY_COMPARE(history.index(2, 0).data(ChatHistory::TranslationRole).toString(), QStringLiteral("合成の訳文"));
    QCOMPARE(remote.requests.size(), 2);
}

void OllamaTest::fallsBackForMultilingualPacketChat()
{
    LocalOllama local;
    LocalOllama remote;
    QVERIFY(local.server.listen(QHostAddress::LocalHost));
    QVERIFY(remote.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend ollama(QStringLiteral("synthetic-test"), local.server.serverPort(), 5s);
    cact::OpenAiTranslationBackend fallback("synthetic-api-key",
        QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(remote.server.serverPort())), 5s);
    ChatHistory history;
    cact::ChatTranslation translation(history, ollama, nullptr, &fallback);

    const struct {
        const char *original;
        const char *localResult;
        const char *japanese;
    } cases[] = {
        {"還有人要去南門嗎？", "還有人要去南門嗎？", "ほかに南門へ行く人はいますか？"},
        {"Собираемся у северных ворот.", "", "北門に集合します。"},
        {"사던에서 새 장비 테스트해요. LF PARTY FOR TOEH", "邪悪な英雄の墓で新しい装備を試します。LF PARTY FOR TOEH",
         "邪悪な英雄の墓で新装備を試します。一緒に行く方を募集します。"},
        {"북문에서 기다릴게요. /a Come join the river patrol.", "北門で待っています。 /a Come Join the river patrol.",
         "北門で待っています。川の見回りに参加してください。"},
        {"We are at the north gate. 둘이 기다려요.", "北門で3人待っています。", "北門で2人待っています。"},
        {"VG 33+ 맹독 가실 분 3/6 힐러 dps. 북문에서 출발해요.", "猛毒、Lv33以上の回復役／火力役募集（4/6人）。北門から出発します。",
         "猛毒、Lv33以上の回復役／火力役募集（3/6人）。北門から出発します。"},
        {"Meet at the north gate. 힐러 없이 갈 두 분 또는 힐러님 (3/6).",
         "北門に集合してください。回復役なしで行ける方をあと1人、または回復役募集（3/6人）。",
         "北門に集合してください。回復役なしで行ける方をあと2人、または回復役募集（3/6人）。"},
    };
    for (const auto &example : cases) {
        const auto original = QString::fromUtf8(example.original);
        const auto japanese = QString::fromUtf8(example.japanese);
        QVERIFY(translation.appendReceivedChat({{}, original, cact::ChatChannel::World, cact::MessageKind::Chat,
                                                cact::MessageOrigin::Server}));
        const auto row = history.rowCount() - 1;
        QTRY_COMPARE(local.requests.size(), row + 1);
        QCOMPARE(remote.requests.size(), row);
        local.respond(row, QJsonDocument(QJsonObject{
            {"done", true}, {"message", QJsonObject{{"role", "assistant"}, {"content", QString::fromUtf8(example.localResult)}}},
        }).toJson(QJsonDocument::Compact));
        QTRY_COMPARE(remote.requests.size(), row + 1);
        QCOMPARE(remote.requests.last().body.value("input").toString(), original);
        QVERIFY(remote.requests.last().body.value("instructions").toString().contains(QStringLiteral("Taiwanese")));
        const QJsonObject responseMessage{
            {"type", "message"}, {"role", "assistant"}, {"status", "completed"},
            {"content", QJsonArray{QJsonObject{{"type", "output_text"}, {"text", japanese}}}},
        };
        remote.respond(row, QJsonDocument(QJsonObject{
            {"status", "completed"}, {"output", QJsonArray{responseMessage}},
        }).toJson(QJsonDocument::Compact));
        QTRY_COMPARE(history.index(row, 0).data(ChatHistory::TranslationRole).toString(), japanese);
    }
}

void OllamaTest::streamsChatGptPlanFallback()
{
    LocalOllama local;
    LocalOllama remote;
    QVERIFY(local.server.listen(QHostAddress::LocalHost));
    QVERIFY(remote.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend ollama(QStringLiteral("synthetic-test"), local.server.serverPort(), 5s);
    cact::OpenAiTranslationBackend fallback({},
        QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(remote.server.serverPort())), 5s);
    QVERIFY(!fallback.isAvailable());
    QVERIFY(fallback.setChatGptSession("synthetic-plan-token", QStringLiteral("gpt-6.2-sol")));
    QSignalSpy paused(&fallback, &cact::OpenAiTranslationBackend::planPaused);
    ChatHistory history;
    cact::ChatTranslation translation(history, ollama, nullptr, &fallback);

    const auto original = QStringLiteral("혼자 회복약을 챙길게요. Bring some lanterns. +ㅁ+");
    const auto translated = QStringLiteral("一人で回復薬を用意します。ランタンも持ってきてください。 +ㅁ+");
    const QJsonObject message{
        {"type", "message"}, {"role", "assistant"}, {"status", "completed"},
        {"content", QJsonArray{QJsonObject{{"type", "output_text"}, {"text", translated}}}},
    };
    const QJsonObject completed{{"status", "completed"}, {"output", QJsonArray{message}}};
    const auto event = QJsonDocument(QJsonObject{{"type", "response.completed"}, {"response", completed}})
                           .toJson(QJsonDocument::Compact);

    for (int row = 0; row < 4; ++row) {
        QVERIFY(translation.appendReceivedChat({QStringLiteral("Synthetic Sender"), original,
                                                cact::ChatChannel::World, cact::MessageKind::Chat}));
        QTRY_COMPARE(local.requests.size(), row + 1);
        local.respond(row, {}, "503 Service Unavailable");
        QTRY_COMPARE(remote.requests.size(), row + 1);
        const auto &request = remote.requests.last();
        QCOMPARE(request.body.value("model").toString(), QStringLiteral("gpt-6.2-sol"));
        QCOMPARE(request.body.value("input").toArray().first().toObject().value("content").toString(), original);
        QCOMPARE(request.body.value("store"), QJsonValue(false));
        QCOMPARE(request.body.value("stream"), QJsonValue(true));
        QCOMPARE(request.body.value("reasoning").toObject().value("effort").toString(), QStringLiteral("low"));
        QVERIFY(!request.body.contains("max_output_tokens"));
        QVERIFY(!QJsonDocument(request.body).toJson().contains("Synthetic Sender"));
        QVERIFY(request.headers.toLower().contains("authorization: bearer synthetic-plan-token"));
        QVERIFY(request.headers.toLower().contains("accept: text/event-stream"));

        const auto entry = history.index(row, 0);
        if (row == 0) {
            remote.respond(row, "event: response.completed\r\ndata: " + event + "\r\n\r\n");
            QTRY_COMPARE(entry.data(ChatHistory::TranslationRole).toString(),
                         QStringLiteral("一人で回復薬を用意します。ランタンも持ってきてください。 +□+"));
        } else {
            if (row == 1) {
                remote.respond(row, R"(data: {"type":"response.output_text.delta","delta":"合成の訳文"})" "\n\n");
            } else if (row == 2) {
                remote.respond(row, QJsonDocument(completed).toJson(QJsonDocument::Compact));
            } else {
                remote.respond(row, {}, "429 Too Many Requests");
            }
            QTRY_VERIFY(entry.data(ChatHistory::TranslationFailedRole).toBool());
            QVERIFY(entry.data(ChatHistory::TranslationRole).toString().isEmpty());
        }
    }
    QCOMPARE(paused.size(), 1);
    QCOMPARE(paused.first().first().toInt(), 429);
    QCOMPARE(paused.first().at(1).value<cact::OpenAiTranslationBackend::PlanPauseReason>(),
             cact::OpenAiTranslationBackend::PlanPauseReason::UsageLimit);
    QVERIFY(!fallback.isAvailable());
}

void OllamaTest::distinguishesChatGptPlanFailures()
{
    using Backend = cact::OpenAiTranslationBackend;
    using enum Backend::PlanPauseReason;
    LocalOllama remote;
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

void OllamaTest::translatesSelectedChannelsInChatGptOnlyMode()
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
    LocalOllama remote;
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
    QVERIFY(translation.appendReceivedChat({{}, QStringLiteral("칼바람 해오름 필미 하실 분!"),
                                            cact::ChatChannel::World, cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    QCOMPARE(history.index(history.rowCount() - 1, 0).data(ChatHistory::TranslationRole).toString(),
             QStringLiteral("烈風の谷・日の出の山のフィールドミッションに行く方募集"));
    QVERIFY(remote.requests.isEmpty());

    const auto message = QStringLiteral("Open the north gate and bring two flags.");
    QVERIFY(translation.appendReceivedChat({QStringLiteral("Synthetic public sender"), QStringLiteral("/all ") + message,
                                            cact::ChatChannel::World, cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    QTRY_COMPARE(remote.requests.size(), 1);
    const auto &request = remote.requests.first();
    QCOMPARE(request.body.value("input").toArray().first().toObject().value("content").toString(), message);
    const auto instructions = request.body.value("instructions").toString();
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

    translation.setPrivateChatTranslationEnabled(true);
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
    translation.setPrivateChatTranslationEnabled(false);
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
}

void OllamaTest::rotatesDiagnosticLog()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("cact.log"));
    QFile previous(path);
    QVERIFY(previous.open(QIODevice::WriteOnly));
    QVERIFY(previous.resize(256 * 1024));
    previous.close();

    cact::DiagnosticLog diagnostics(path);
    QVERIFY(diagnostics.isEnabled());
    qCInfo(cact::activityLog, "Synthetic startup diagnostic");
    QFile current(path);
    QVERIFY(current.open(QIODevice::ReadOnly));
    QVERIFY(current.readAll().contains("Synthetic startup diagnostic"));
    QCOMPARE(QFile(path + QStringLiteral(".1")).size(), static_cast<qint64>(256 * 1024));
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
    auto *primary = delegate->findChild<QQuickItem *>(QStringLiteral("primaryChatText"));
    auto *translated = delegate->findChild<QQuickItem *>(QStringLiteral("translatedChatText"));
    QVERIFY(primary);
    QVERIFY(translated);
    QCOMPARE(primary->property("text").toString(), originalText);
    QVERIFY(translated->isVisible());
    QCOMPARE(translated->property("text").toString(), QStringLiteral("翻訳中"));

    QTRY_COMPARE(ollama.requests.size(), 1);
    ollama.respond(0, QByteArrayLiteral(
        R"({"done":true,"message":{"role":"assistant","content":"回復薬を3個ください。"}})"));
    const auto first = history.index(0, 0);
    QTRY_VERIFY(first.data(ChatHistory::TranslationFailedRole).toBool());
    QVERIFY(first.data(ChatHistory::TranslationRole).toString().isEmpty());
    QTRY_COMPARE(primary->property("text").toString(), originalText);
    QVERIFY(!translated->isVisible());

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
    QTest::addColumn<QString>("originalText");
    QTest::addColumn<QString>("response");
    QTest::addColumn<QString>("expected");
    const auto english = QStringLiteral("Bring two red lanterns to Mira.");
    const auto correct = QStringLiteral("Miraに赤いランタンを二つ持ってきてください。");
    QTest::newRow("mixed-cyrillic") << english << QStringLiteral("赤いランタンを二つ привези。") << QString{};
    QTest::newRow("mixed-hangul") << english << QStringLiteral("赤いランタンを二つ 가져와。") << QString{};
    QTest::newRow("latin-name") << english << correct << correct;
    QTest::newRow("dungeon code left in Japanese output") << QStringLiteral("Meet at ToH.")
        << QStringLiteral("TOHで会いましょう。") << QStringLiteral("英雄で会いましょう。");
    QTest::newRow("expanded dungeon code in Japanese output") << QStringLiteral("Meet at ICHARD.")
        << QStringLiteral("背徳の洞窟ハード（IC）で会いましょう。") << QStringLiteral("背徳ハードで会いましょう。");
    QTest::newRow("hard before a dungeon code in Japanese output") << QStringLiteral("Meet at HARD IC.")
        << QStringLiteral("HARD ICで会いましょう。") << QStringLiteral("背徳ハードで会いましょう。");
    QTest::newRow("dungeon code expanded by the model") << QStringLiteral("Meet at VG.")
        << QStringLiteral("猛毒の教練場で会いましょう。") << QStringLiteral("猛毒で会いましょう。");
    QTest::newRow("dungeon code boundaries") << QStringLiteral("Meet ICARUS at the gate.")
        << QStringLiteral("門でICARUSと会いましょう。") << QStringLiteral("門でICARUSと会いましょう。");
    const auto korean = QStringLiteral("드디어 보물 찾았네 ㅎㅎㅎ");
    QTest::newRow("Korean laughter") << korean << QStringLiteral("ついに宝物を見つけたねㅎㅎㅎ")
        << QStringLiteral("ついに宝物を見つけたね（笑）");
    QTest::newRow("untranslated Korean and laughter") << korean << QStringLiteral("ついに 보물 찾았네 ㅎㅎ")
        << QString{};
    QTest::newRow("laughter replaces meaningful text") << korean << QStringLiteral("ㅎㅎㅎ") << QString{};
    const auto mixedTranslation = QStringLiteral("旗を2本持ってきてください。南門で待っています（笑）");
    QTest::newRow("mixed Korean and English chat") << QStringLiteral("Bring two flags. 남문에서 기다릴게요 ㅎㅎ")
        << QStringLiteral("旗を2本持ってきてください。南門で待っていますㅎㅎ") << mixedTranslation;
    const auto placeName = QStringLiteral("The Island of Giantsで会いましょう。");
    QTest::newRow("Latin place name in mixed Korean and English chat")
        << QStringLiteral("The Island of Giants 에서 만나요.") << placeName << placeName;
    const auto friendRequest = QStringLiteral("フレンドに追加してくれる？");
    QTest::newRow("explicit friend-list request stays in context") << QStringLiteral("Can you add me as a friend?")
        << friendRequest << friendRequest;
    const auto soloPlayer = QStringLiteral("タンクでPT探してます。PTに入れて。");
    QTest::newRow("player seeking a party") << QStringLiteral("Tank looking for a group. Add me.")
        << soloPlayer << soloPlayer;
    const auto lookingForMembers = QStringLiteral("月の宝物庫、支援役募集（2/6人）。参加希望ならDiscordで連絡して。");
    QTest::newRow("recruiter names a contact channel") << QStringLiteral("Moon Vault LFM support 2/6 add me on Discord.")
        << lookingForMembers << lookingForMembers;
    const auto reservedSeats = QStringLiteral("月の宝物庫はLv48以上。現在2/6人、予約1枠込みで3/6人です。");
    QTest::newRow("English reservation in an unrecognized recruitment template")
        << QStringLiteral("Moon Vault [48+] 2/6 (one of the slots is reserved so 3/6)")
        << reservedSeats << reservedSeats;
    QTest::newRow("Korean crying") << QStringLiteral("보물을 잃어버렸어 ㅠㅠ")
        << QStringLiteral("宝物をなくした ㅠㅠ") << QStringLiteral("宝物をなくした （泣）");
    QTest::newRow("Korean chat face") << QStringLiteral("재밌네요 +ㅁ+")
        << QStringLiteral("面白いですね +ㅁ+") << QStringLiteral("面白いですね +□+");
    QTest::newRow("chat face absent from Korean source") << QStringLiteral("재밌네요")
        << QStringLiteral("面白いですね +ㅁ+") << QString{};
    const auto party = QStringLiteral("タンクを1人募集しています（3/6人）。");
    QTest::newRow("Korean party occupancy") << QStringLiteral("탱커 한 명 모집해요 (3/6).") << party << party;
    const auto runs = QStringLiteral("北側の洞窟を2回回って終わりにします。");
    QTest::newRow("Korean dungeon run count with no spaces")
        << QStringLiteral("북쪽 동굴 두판더 돌고 끝낼게요.") << runs << runs;
    const auto traditional = QStringLiteral("回復薬を2本持って北門に来てください。");
    QTest::newRow("Traditional Chinese with a counter") << QStringLiteral("請帶兩瓶回復藥到北門。")
        << traditional << traditional;
    QTest::newRow("Traditional Chinese with a Latin name") << QStringLiteral("Mira 請到北門集合。")
        << QStringLiteral("Mira、北門に集合してください。") << QStringLiteral("Mira、北門に集合してください。");
    const auto chineseEcho = QStringLiteral("請在北門集合。");
    QTest::newRow("unchanged Traditional Chinese") << chineseEcho << chineseEcho << QString{};
}

void OllamaTest::verifiesJapaneseOutput()
{
    QFETCH(QString, originalText);
    QFETCH(QString, response);
    QFETCH(QString, expected);
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), ollama.server.serverPort(), 5s);
    ChatHistory history;
    cact::ChatTranslation translation(history, backend);
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);
    const auto source = cact::inferSourceLanguage(originalText);
    QVERIFY(source);
    QCOMPARE(cact::checkTranslationQuantities(originalText, *source, response), cact::QuantityCheck::Preserved);
    QVERIFY(translation.appendReceivedChat({QStringLiteral("Synthetic sender"), originalText, cact::ChatChannel::World,
                                         cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    auto *window = manager.openWindow();
    QVERIFY(window);
    auto *preferences = window->findChild<cact::OverlayPreferences *>();
    QVERIFY(preferences);
    preferences->setShowOriginal(false);
    auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(view);
    QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>());
    auto *delegate = view->property("currentItem").value<QQuickItem *>();
    auto *primary = delegate->findChild<QQuickItem *>(QStringLiteral("primaryChatText"));
    QVERIFY(primary);
    QCOMPARE(primary->property("text").toString(), originalText);

    const QJsonObject message = {{"role", QStringLiteral("assistant")}, {"content", response}};
    const QJsonDocument body(QJsonObject{{"done", true}, {"message", message}});
    QTRY_COMPARE(ollama.requests.size(), 1);
    const auto messages = ollama.requests.first().body.value("messages").toArray();
    QCOMPARE(messages.at(1).toObject().value("content").toString(), originalText);
    if (originalText.contains(QStringLiteral("add me"), Qt::CaseInsensitive)) {
        const auto instruction = messages.at(0).toObject().value("content").toString();
        QVERIFY(instruction.contains(QStringLiteral("参加希望なら申請して")));
        QVERIFY(instruction.contains(QStringLiteral("参加希望なら連絡して")));
        QVERIFY(instruction.contains(QStringLiteral("PTに入れて")));
        QVERIFY(instruction.contains(QStringLiteral("フレンドに追加して")));
    }
    if (*source == TranslationLanguage::Korean) {
        QVERIFY(messages.at(0).toObject().value("content").toString().contains(QStringLiteral("Korean and English")));
    } else if (*source == TranslationLanguage::Chinese) {
        QVERIFY(messages.at(0).toObject().value("content").toString().contains(QStringLiteral("Traditional Chinese")));
    }
    ollama.respond(0, body.toJson(QJsonDocument::Compact));
    const auto row = history.index(0, 0);
    if (*source == TranslationLanguage::Korean && expected.isEmpty()) {
        QTRY_COMPARE(ollama.requests.size(), 2);
        QVERIFY(row.data(ChatHistory::TranslationPendingRole).toBool());
        ollama.respond(1, body.toJson(QJsonDocument::Compact));
    }
    QTRY_VERIFY(!row.data(ChatHistory::TranslationPendingRole).toBool());
    QCOMPARE(row.data(ChatHistory::TranslationFailedRole).toBool(), expected.isEmpty());
    QCOMPARE(row.data(ChatHistory::TranslationRole).toString(), expected);
    QTRY_COMPARE(primary->property("text").toString(), expected.isEmpty() ? originalText : expected);
}

void OllamaTest::retriesRejectedLiveKoreanQuantityOnce()
{
    LocalOllama local;
    QVERIFY(local.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), local.server.serverPort(), 5s);
    ChatHistory history;
    cact::ChatTranslation translation(history, backend);
    const cact::ChatEvent notice{QStringLiteral("Synthetic sender"), QStringLiteral("동굴에 갈 힐러 모셔요 2/6 초보도 괜춘"),
                                cact::ChatChannel::World, cact::MessageKind::Chat, cact::MessageOrigin::Server};
    const auto result = [](const QString &text) {
        return QJsonDocument(QJsonObject{
            {"done", true}, {"message", QJsonObject{{"role", "assistant"}, {"content", text}}},
        }).toJson(QJsonDocument::Compact);
    };
    const auto incorrect = result(QStringLiteral("洞窟に行く回復役を募集（3/6人）。初心者も可。"));
    const auto correct = QStringLiteral("洞窟に行く回復役を募集（2/6人）。初心者も可。");
    QVERIFY(translation.appendReceivedChat(notice));
    QTRY_COMPARE(local.requests.size(), 1);
    local.respond(0, incorrect);
    QTRY_COMPARE(local.requests.size(), 2);
    QVERIFY(history.index(0, 0).data(ChatHistory::TranslationPendingRole).toBool());
    const auto retry = local.requests.last().body.value("messages").toArray();
    QCOMPARE(retry.at(1).toObject().value("content").toString(), notice.message);
    QVERIFY(retry.at(0).toObject().value("content").toString().contains(QStringLiteral("カタカナ")));
    local.respond(1, result(correct));
    QTRY_COMPARE(history.index(0, 0).data(ChatHistory::TranslationRole).toString(), correct);

    QVERIFY(translation.appendReceivedChat(notice));
    QTRY_COMPARE(local.requests.size(), 3);
    local.respond(2, incorrect);
    QTRY_COMPARE(local.requests.size(), 4);
    local.respond(3, incorrect);
    const auto untranslated = history.index(1, 0);
    QTRY_VERIFY(untranslated.data(ChatHistory::TranslationFailedRole).toBool());
    QCOMPARE(untranslated.data(ChatHistory::MessageRole).toString(), notice.message);
    QVERIFY(untranslated.data(ChatHistory::TranslationRole).toString().isEmpty());
    QCOMPARE(local.requests.size(), 4);
}

void OllamaTest::retriesUntranslatedChatHistoryLocally()
{
    using enum cact::ChatChannel;
    using cact::MessageKind;
    using cact::MessageOrigin;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    cact::ChatLog log(profile.filePath(QStringLiteral("chat-history")), true);
    QVERIFY(log.isOpen());
    const auto message = QStringLiteral("어맹 1클 가실 분은 귓 부탁드립니다. 4/6");
    const auto guild = QStringLiteral("길드 광장에서 만나요.");
    const auto translated = QStringLiteral("猛毒ハードを1回クリアしに行く方は、ささやきをお願いします（4/6）。");
    const auto party = QStringLiteral("Let's do two runs. Meet at the side gate first.");
    const auto partyTranslated = QStringLiteral("2周しましょう。先に横の門で集合してください。");
    const auto world = QStringLiteral("/all Is anyone gathering at the south gate?");
    const auto worldTranslated = QStringLiteral("南門に集まる方はいますか？");
    const cact::ChatEvent original{QStringLiteral("Synthetic sender"), message, World,
                                  MessageKind::Chat, MessageOrigin::Server};
    QVERIFY(log.append({{}, party, Party, MessageKind::Chat, MessageOrigin::Server}, {}).id > 0);
    QVERIFY(log.append({{}, world, World, MessageKind::Chat, MessageOrigin::Server}, {}).id > 0);
    QVERIFY(log.append(original, {}).id > 0);
    QVERIFY(log.append({{}, guild, Guild, MessageKind::Chat, MessageOrigin::Server}, {}).id > 0);
    QVERIFY(log.append(original, translated).id > 0);

    LocalOllama local;
    LocalOllama remote;
    QVERIFY(local.server.listen(QHostAddress::LocalHost));
    QVERIFY(remote.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), local.server.serverPort(), 5s);
    cact::OpenAiTranslationBackend fallback("synthetic-api-key",
        QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(remote.server.serverPort())), 5s);
    ChatHistory history;
    history.restoreChatLog(log);
    cact::ChatTranslation translation(history, backend, nullptr, &fallback);

    translation.retryRestoredChat();
    QTRY_COMPARE(local.requests.size(), 1);
    const auto first = local.requests.first().body.value("messages").toArray();
    QCOMPARE(first.at(1).toObject().value("content").toString(), message);
    QVERIFY(first.at(0).toObject().value("content").toString().contains(QStringLiteral("귓속말")));
    const auto badResult = QByteArrayLiteral(
        R"({"done":true,"message":{"role":"assistant","content":"猛毒ハードを1回クリアする方は귓で連絡ください。（4/6）。"}})");
    local.respond(0, badResult);
    QTRY_COMPARE(local.requests.size(), 2);
    const auto retry = local.requests.last().body.value("messages").toArray();
    QCOMPARE(retry.at(1).toObject().value("content").toString(), message);
    QVERIFY(retry.at(0).toObject().value("content").toString().contains(QStringLiteral("カタカナ")));
    QVERIFY(!QJsonDocument(local.requests.last().body).toJson().contains("Synthetic sender"));
    local.respond(1, QJsonDocument(QJsonObject{
        {"done", true}, {"message", QJsonObject{{"role", "assistant"}, {"content", translated}}},
    }).toJson(QJsonDocument::Compact));

    QTRY_COMPARE(history.index(2, 0).data(ChatHistory::TranslationRole).toString(), translated);
    QTRY_COMPARE(local.requests.size(), 3);
    const auto worldRequest = local.requests.last().body.value("messages").toArray();
    QCOMPARE(worldRequest.at(1).toObject().value("content").toString(),
             QStringLiteral("Is anyone gathering at the south gate?"));
    local.respond(2, QJsonDocument(QJsonObject{
        {"done", true}, {"message", QJsonObject{{"role", "assistant"}, {"content", worldTranslated}}},
    }).toJson(QJsonDocument::Compact));
    QTRY_COMPARE(history.index(1, 0).data(ChatHistory::TranslationRole).toString(), worldTranslated);
    QTRY_COMPARE(local.requests.size(), 4);
    const auto partyRequest = local.requests.last().body.value("messages").toArray();
    QCOMPARE(partyRequest.at(1).toObject().value("content").toString(), party);
    local.respond(3, QJsonDocument(QJsonObject{
        {"done", true}, {"message", QJsonObject{{"role", "assistant"}, {"content", partyTranslated}}},
    }).toJson(QJsonDocument::Compact));
    QTRY_COMPARE(history.index(0, 0).data(ChatHistory::TranslationRole).toString(), partyTranslated);
    const auto stored = log.recent(10);
    QCOMPARE(stored.size(), 5);
    QCOMPARE(stored.first().translation, partyTranslated);
    QCOMPARE(stored.at(1).event.message, world);
    QCOMPARE(stored.at(1).translation, worldTranslated);
    QCOMPARE(stored.at(2).event.message, message);
    QCOMPARE(stored.at(2).translation, translated);
    QVERIFY(stored.at(3).translation.isEmpty());
    QCOMPARE(stored.last().translation, translated);
    QCOMPARE(history.rowCount(), 5);
    QVERIFY(remote.requests.isEmpty());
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
    auto *primary = delegate->findChild<QQuickItem *>(QStringLiteral("primaryChatText"));
    QVERIFY(primary);
    QCOMPARE(primary->property("text").toString(), event.message);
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
    QTRY_COMPARE(primary->property("text").toString(), event.message);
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

void OllamaTest::translatesRegionWithJapaneseLabelsAndALongerDeadline()
{
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), ollama.server.serverPort(), 500ms);
    QSignalSpy finished(&backend, &cact::TranslationBackend::finished);
    constexpr auto kind = cact::TranslationRequest::Kind::Region;
    const auto original = QStringLiteral("手紙を読む\n時間\n12-14 10:45\n本文\nMeet us at the west gate.");
    const auto expected = QStringLiteral("手紙を読む\n時間\n12-14 10:45\n本文\n西門で会いましょう。");
    QVERIFY(!cact::inferSourceLanguage(original));
    const auto source = cact::inferSourceLanguage(original, kind);
    QVERIFY(source == TranslationLanguage::English);
    QVERIFY(!cact::translationVerificationFailure(original, *source, expected, true));
    QVERIFY(!cact::inferSourceLanguage(QStringLiteral("おてがみ\n12-14 10:45"), kind));
    const auto chinese = QStringLiteral("手紙を読む\n本文\n離開村莊之前，記得把地圖交給隊長。");
    QVERIFY(!cact::inferSourceLanguage(chinese));
    QVERIFY(cact::inferSourceLanguage(chinese, kind) == TranslationLanguage::Chinese);
    const auto korean = QStringLiteral("手紙を読む\n本文\n손님이 오면 서쪽 문 앞에서 기다려 주세요.");
    QVERIFY(cact::inferSourceLanguage(korean, kind) == TranslationLanguage::Korean);

    const auto id = backend.reserveRequestId();
    backend.submit(id, {original, *source, TranslationLanguage::Japanese, kind});
    QTRY_COMPARE(ollama.requests.size(), 1);
    const auto messages = ollama.requests.front().body.value("messages").toArray();
    const auto instruction = messages.at(0).toObject().value("content").toString();
    QVERIFY(instruction.contains(QStringLiteral("Keep the existing Japanese")));
    QCOMPARE(messages.at(1).toObject().value("content").toString(), original);
    QTest::qWait(550);
    QVERIFY(finished.isEmpty());
    const QJsonObject message{{"role", QStringLiteral("assistant")}, {"content", expected}};
    ollama.respond(0, QJsonDocument(QJsonObject{{"done", true}, {"message", message}}).toJson(QJsonDocument::Compact));
    QTRY_COMPARE(finished.size(), 1);
    QCOMPARE(finished.front().at(0).toULongLong(), id);
    QCOMPARE(finished.front().at(1).toString(), expected);
    QVERIFY(finished.front().at(2).toBool());
}

void OllamaTest::cancelsRegionRequestsWithoutBlockingChat()
{
    LocalOllama ollama;
    QVERIFY(ollama.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend backend(QStringLiteral("synthetic-test"), ollama.server.serverPort(), 5s);
    QSignalSpy finished(&backend, &cact::TranslationBackend::finished);
    const auto active = backend.reserveRequestId();
    const auto waiting = backend.reserveRequestId();
    const auto chat = backend.reserveRequestId();
    const cact::TranslationRequest region{QStringLiteral("Synthetic selection"), TranslationLanguage::English,
                                          TranslationLanguage::Japanese, cact::TranslationRequest::Kind::Region};
    backend.submit(active, region);
    QTRY_COMPARE(ollama.requests.size(), 1);
    backend.submit(waiting, region);
    const auto message = QStringLiteral("Synthetic chat");
    backend.submit(chat, {message, TranslationLanguage::English, TranslationLanguage::Japanese});

    backend.cancel(waiting);
    backend.cancel(active);
    QTRY_COMPARE(finished.size(), 2);
    QCOMPARE(finished.at(0).at(0).toULongLong(), waiting);
    QCOMPARE(finished.at(1).at(0).toULongLong(), active);
    QVERIFY(!finished.at(0).at(2).toBool());
    QVERIFY(!finished.at(1).at(2).toBool());
    QTRY_COMPARE(ollama.requests.size(), 2);
    const auto messages = ollama.requests.last().body.value("messages").toArray();
    QCOMPARE(messages.at(1).toObject().value("content").toString(), message);
    ollama.respond(1, success);
    QTRY_COMPARE(finished.size(), 3);
    QCOMPARE(finished.last().at(0).toULongLong(), chat);
    QVERIFY(finished.last().at(2).toBool());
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
