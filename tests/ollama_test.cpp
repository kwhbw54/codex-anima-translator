#include "chat_history.h"
#include "chat_translation.h"
#include "diagnostic_log.h"
#include "local_translation_server.h"
#include "ollama_translation.h"
#include "openai_translation.h"
#include "overlay.h"
#include "outgoing_translation.h"
#include "receive_adapter.h"
#include "receive_records.h"
#include "synthetic_chat.h"
#include "term_dictionary_fixture.h"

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

using LocalOllama = cact::test::LocalTranslationServer;

class OllamaTest final : public QObject {
    Q_OBJECT

private slots:
    void sharesOneRequestPerEvent();
    void sendsOnlyMatchingGlossaryHints();
    void requestsSelectedOutgoingLanguages();
    void translatesAdditionalWorldChatLanguages();
    void rendersPublicChatShorthand();
    void passesRecruitmentToModelUnchanged();
    void fallsBackForSelectedVerifiedChat();
    void routesSelectedChatWhileOllamaLoads();
    void retriesFailedPreloadBeforeUsingLocalChat();
    void recoversKoreanAfterInvalidChatGptReply_data();
    void recoversKoreanAfterInvalidChatGptReply();
    void fallsBackWithoutOllamaDuringCredentialRestore();
    void fallsBackWhenOllamaStopsOrModelIsMissing();
    void fallsBackForMultilingualPacketChat();
    void streamsChatGptPlanFallback();
    void rotatesDiagnosticLog();
    void displaysTranslationWithQuantityWarning();
    void verifiesJapaneseOutput_data();
    void verifiesJapaneseOutput();
    void keepsLiveKoreanQuantityWithoutRetry();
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
    const auto draft = QStringLiteral("猛毒の門の前で待ってください。");
    QCOMPARE(outgoing.targetLanguages().size(), languages.size());
    QCOMPARE(outgoing.targetIndex(), 0);
    for (int index = 0; index < languages.size(); ++index) {
        if (index == 1) {
            QVERIFY(outgoing.style().save(2, 0, QStringLiteral("No emoji")).isEmpty());
        }
        outgoing.setTargetIndex(index);
        QVERIFY(outgoing.translation().isEmpty());
        outgoing.translate(draft);
        QTRY_COMPARE(ollama.requests.size(), index + 1);
        const auto messages = ollama.requests.at(index).body.value("messages").toArray();
        const auto instructions = messages.at(0).toObject().value("content").toString();
        QVERIFY(instructions.contains(u"MMORPGのチャットの翻訳"));
        QCOMPARE(instructions.contains(u"\"target\":\"VG\""), index == 0);
        QVERIFY(instructions.endsWith(QStringLiteral(
            "Translate the next message into %1. Output only the translated chat line.").arg(languages.at(index))));
        QCOMPARE(instructions.contains(cact::DefaultOutgoingTone), index == 0);
        QCOMPARE(instructions.contains(u"No emoji"), index != 0);
        QVERIFY(messages.at(0).toObject().value("content").toString().contains(
            QStringLiteral("Japanese to %1.").arg(languages.at(index))));
        QCOMPARE(messages.at(1).toObject().value("content").toString(), draft);
        const QJsonObject message{{"role", QStringLiteral("assistant")}, {"content", replies.at(index)}};
        ollama.respond(index, QJsonDocument(QJsonObject{{"done", true}, {"message", message}}).toJson());
        QTRY_COMPARE(outgoing.translation(), replies.at(index));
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
        {"Нужны два лекаря (4/6).", "лекаря", "Russian", "回復役があと2人必要です（4/6人）。"},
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
        QVERIFY(!instruction.contains(u"from English to Japanese"));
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
    QVERIFY(messages.at(0).toObject().value("content").toString().contains(QStringLiteral("entire user message into Japanese")));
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
    QVERIFY(system.contains(u"MMORPGのチャットの翻訳"));
    QVERIFY(system.endsWith(u"Translate the next message into Japanese. Output only the translated chat line."));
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
        {"thx!", "thx!（ありがと！）"},
        {"np!", "np!（大丈夫！）"},
        {" OK! ", "了解！"},
        {" /all GG :)", "GG :)（楽しかった！）"},
        {"GG", "GG（おつ！）"},
        {"gg", "gg（おつ！）"},
        {"ＧＧ！", "ＧＧ！（おつ！）"},
        {"ggWP", "ggWP（おつ、ナイス！）"},
        {"GGs", "GGs（楽しかった！）"},
        {"GG EZ", "GG EZ（楽勝ｗ ※煽り）"},
        {"gl", "gl（がんば！）"},
        {"ty", "ty（ありがと！）"},
        {"You too", "You too（そっちもね！）"},
        {" Key ", "鍵"},
        {"brb", "brb（すぐ戻る！）"},
        {"omw", "omw（今向かってる！）"},
        {" /all  가유!", "行きますよ"},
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

void OllamaTest::passesRecruitmentToModelUnchanged()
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
    class Model final : public cact::TranslationBackend {
    public:
        void submit(quint64 id, cact::TranslationRequest input) override
        {
            requestId = id;
            last = std::move(input.text);
            ++requests;
        }

        quint64 requestId = 0;
        int requests = 0;
        QString last;
    } backend;
    ChatHistory history;
    cact::ChatTranslation translation(history, backend, &*dictionary);
    const auto appendNotice = [&translation](const QString &notice) {
        return translation.appendReceivedChat({QStringLiteral("Synthetic sender"), notice,
                                              cact::ChatChannel::World, cact::MessageKind::Chat});
    };
    // These synthetic pairs are inputs and simulated model replies, not production templates.
    const QList<std::pair<QString, QString>> recruitment = {
        {QStringLiteral("inv me-"), QStringLiteral("招待してください")},
        {QStringLiteral("ＰＬＺ　ＩＮＶ　ＭＥ!"), QStringLiteral("招待してください")},
        {QStringLiteral("invite me, pls"), QStringLiteral("招待してください")},
        {QStringLiteral(" /ALL\tinv me"), QStringLiteral("招待してください")},
        {QStringLiteral("add me to your party"), QStringLiteral("PTに入れて")},
        {QStringLiteral("61+ inv me"), QStringLiteral("Lv61以上のPTに入れて")},
        {QStringLiteral("me"), QStringLiteral("参加希望です")},
        {QStringLiteral("/all me, pls!"), QStringLiteral("参加希望です")},
        {QStringLiteral("ＭＥ!"), QStringLiteral("参加希望です")},
        {QStringLiteral("ㅎㅎㅎ"), QStringLiteral("（笑）")},
        {QStringLiteral(" /all ㅠㅠㅠ "), QStringLiteral("（泣）")},
        {QStringLiteral("ㅊㅊㅊ!"), QStringLiteral("おめでとう！")},
        {QStringLiteral(" /all ㅗㅗ"), QStringLiteral("（中指を立てるジェスチャー）")},
        {QStringLiteral("사, 사… 사랑해요오!!"), QStringLiteral("あ、あ……愛してますー！！")},
        {QStringLiteral("사 사 사랑해애!"), QStringLiteral("あ、あ、愛してるー！")},
        {QStringLiteral("사사사...사랑합니다아아!"), QStringLiteral("あ、あ、あ……愛してますー！")},
        {QStringLiteral("별빛님 업 ㅊㅊㅊ"), QStringLiteral("별빛さん、レベルアップおめでとうございます")},
        {QStringLiteral("Nova 님 59렙 업 ᄎᄎ!"), QStringLiteral("Novaさん、Lv59到達おめでとうございます")},
        {QStringLiteral("합성별 67업 ㅊㅊㅊㅊ"), QStringLiteral("합성별さん、Lv67到達おめでとうございます")},
        {QStringLiteral("레벨 66 업 ㅊㅊ"), QStringLiteral("Lv66到達おめでとうございます")},
        {QStringLiteral("ＣＣ　ＮＥＥＤ　２ＤＰＳ"), QStringLiteral("合成の洞窟（CC）、火力役あと2人募集")},
        {QStringLiteral("cc Full Run NEED 2 DPS 4/6"), QStringLiteral("合成の洞窟（CC）の通し攻略、火力役あと2人募集（4/6人）")},
        {QStringLiteral("ToH 40+ DPS 4/6"), QStringLiteral("英雄、Lv40以上の火力役募集（4/6人）")},
        {QStringLiteral("TOH Lv40+ need 1 healer 4/6"), QStringLiteral("英雄、Lv40以上の回復役あと1人募集（4/6人）")},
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
        {QStringLiteral("/all 수정 동,서쪽 가실 힐러님 2/6 // +54 & +59 CC healer 2/6"),
         QStringLiteral("合成の洞窟（CC）、東（Lv54以上）・西（Lv59以上）、回復役募集（2/6人）")},
        {QStringLiteral("수정동굴 서쪽 / 동쪽 갈 딜러님 (3/6) // 58+ & 53+ Crystal Cave DPS"),
         QStringLiteral("合成の洞窟（CC）、西（Lv58以上）・東（Lv53以上）、火力役募集（3/6人）")},
        {QStringLiteral("/all 덩굴미로 갈 힐러님 2/6 // +59 Vine heal 2/6"),
         QStringLiteral("ツル迷路、Lv59以上の回復役募集（2/6人）")},
        {QStringLiteral("덩굴미로 가실 딜러님 (2/6) // +60 VINE dps (3/6)"),
         QStringLiteral("ツル迷路、Lv60以上の火力役募集（2/6人）／追記（3/6人）")},
        {QStringLiteral("미로 동전퀘 가실 탱제외 두분 (3/6)"),
         QStringLiteral("ツル迷路のコインクエスト、タンク役以外であと2人募集（3/6人）")},
        {QStringLiteral("영던 동전 퀘스트 갈 힐러 제외 한 분 (5/6)"),
         QStringLiteral("英雄のコインクエスト、回復役以外であと1人募集（5/6人）")},
        {QStringLiteral("어배  무희 아인 전술 학자 제외 2 분 오세여"),
         QStringLiteral("背徳ハード、ダンサー・アイン・戦闘術士・学者以外であと2人募集")},
        {QStringLiteral("어맹 전술/수호 제외 3분이여"),
         QStringLiteral("猛毒ハード、戦闘術士・ディフェンダー以外であと3人募集")},
        {QStringLiteral("마수 쉬움 아무나 3  ~~~"),
         QStringLiteral("魔獣地獄（イージー）、誰でも参加可、あと3人募集")},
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
        {QStringLiteral("어맹가실 탱커님 3/6 // +48 HARD VG tank 3/6 클래스 안겹치게 갈게요"),
         QStringLiteral("猛毒ハード、Lv48以上のタンク役募集（3/6人）。職が重ならないように組みます")},
        {QStringLiteral("어배 갈 힐러님 2/6 // +53 HARD IC healer 3/6 클래스 안 겹치게요"),
         QStringLiteral("背徳ハード、Lv53以上の回復役募集（2/6人）／追記（3/6人）。職が重ならないように組みます")},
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
    QVERIFY(appendNotice(QStringLiteral("TOHも行きますか？")));
    QCOMPARE(backend.requests, 0);
    QVERIFY(history.index(0, 0).data(ChatHistory::OriginalOnlyRole).toBool());
    int requests = 0;
    for (const auto &[original, reply] : recruitment) {
        QVERIFY(appendNotice(original));
        const auto row = history.index(history.rowCount() - 1, 0);
        QCOMPARE(row.data(ChatHistory::MessageRole).toString(), original);
        QVERIFY2(row.data(ChatHistory::TranslationPendingRole).toBool(), qPrintable(original));
        ++requests;
        QCOMPARE(backend.requests, requests);
        const auto body = original.trimmed().startsWith(u"/all", Qt::CaseInsensitive)
            ? original.trimmed().sliced(4).trimmed() : original;
        QCOMPARE(backend.last, body);
        emit backend.finished(backend.requestId, reply, true);
        QCOMPARE(row.data(ChatHistory::TranslationRole).toString(), reply);
        QCOMPARE(backend.requests, requests);
    }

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
             QStringLiteral("영던 갈 딜러님 2/6 // +59 Vine dps 2/6"),
             QStringLiteral("수정 동,서쪽 갈 탱커 3/6 // +54 & +59 CC tank 4/6"),
             QStringLiteral("수정 동,서쪽 갈 탱커 3/6 // +54 & +59 CC healer 3/6"),
             QStringLiteral("수정 동,서쪽 갈 탱커 3/6 // +54 & +59 VG tank 3/6"),
             QStringLiteral("수정 동,동쪽 갈 탱커 3/6 // +54 & +59 CC tank 3/6"),
             QStringLiteral("수정 동,서쪽 갈 탱커 6/6 // +54 & +59 CC tank 6/6"),
             QStringLiteral("미로 동전퀘 가실 힐제외 두분 (5/6)"),
             QStringLiteral("어배 검투 제외 2분 기다려 주세요"),
             QStringLiteral("어맹 쉬움 아무나 2"),
             QStringLiteral("마수 쉬움 아무나 2분 후에 출발"),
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
        QCOMPARE(backend.requests, requests);
        QCOMPARE(backend.last, notice);
        emit backend.finished(backend.requestId, {}, false);
        QVERIFY(pending.data(ChatHistory::TranslationFailedRole).toBool());
    }
}

void OllamaTest::fallsBackForSelectedVerifiedChat()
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
        R"({"done":true,"message":{"role":"assistant","content":"두 개를 주세요."}})"));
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
    QTRY_COMPARE(history.index(2, 0).data(ChatHistory::TranslationRole).toString(),
                 QStringLiteral("回復薬を3個と旗を3本ください。"));
    QVERIFY(!history.index(2, 0).data(ChatHistory::TranslationFailedRole).toBool());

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
    QTRY_COMPARE(remote.requests.size(), 4);
    QCOMPARE(remote.requests.last().body.value("input").toString(), partyBody);
    QVERIFY(!QJsonDocument(remote.requests.last().body).toJson().contains("Party test sender"));
    remote.respond(3, verified);
    QTRY_COMPARE(history.index(7, 0).data(ChatHistory::TranslationRole).toString(),
                 QStringLiteral("回復薬を2個と旗を3本ください。"));

    QFile log(logPath);
    QVERIFY(log.open(QIODevice::ReadOnly));
    const auto entries = log.readAll();
    QVERIFY(entries.contains("Trying OpenAI fallback (unexpected writing system)"));
    QVERIFY(entries.contains("Chat translation accepted after OpenAI fallback"));
    QVERIFY(entries.contains("Possible quantity mismatch in displayed chat translation"));
    QVERIFY(!entries.contains(original.toUtf8()));
    QVERIFY(!entries.contains("回復薬を2個と旗を3本ください"));
    QVERIFY(!entries.contains("test sender"));
    QVERIFY(!entries.contains("CACT_SYNTHETIC_PRIVATE_BODY"));
    QVERIFY(!entries.contains(partyBody.toUtf8()));
    QVERIFY(!entries.contains(QStringLiteral("합성").toUtf8()));
    QVERIFY(!entries.contains("synthetic-api-key"));
}

void OllamaTest::routesSelectedChatWhileOllamaLoads()
{
    using enum cact::ChatChannel;
    LocalOllama local;
    LocalOllama remote;
    QVERIFY(local.server.listen(QHostAddress::LocalHost));
    QVERIFY(remote.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend ollama(QStringLiteral("synthetic:1"), local.server.serverPort(), 5s, {}, true);
    cact::OpenAiTranslationBackend fallback({},
        QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(remote.server.serverPort())), 5s);
    ChatHistory history;
    cact::ChatTranslation translation(history, ollama, nullptr, &fallback);
    ollama.preload();
    ollama.preload();
    QVERIFY(ollama.isWarmingUp());
    QTRY_COMPARE(local.requests.size(), 1);
    QCOMPARE(local.requests.first().requestLine, QByteArrayLiteral("POST /api/generate HTTP/1.1"));
    const QJsonObject expected{{"model", "synthetic:1"}, {"stream", false}, {"keep_alive", -1},
                               {"options", QJsonObject{{"num_ctx", 4096}}}};
    QCOMPARE(local.requests.first().body, expected);

    translation.setCloudRestoring(true);
    const auto message = QStringLiteral("Meet at the north gate.");
    QVERIFY(translation.appendReceivedChat({QStringLiteral("Synthetic sender"), message, World,
        cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    const auto party = QStringLiteral("Bring the party supplies.");
    translation.setTranslationChannels(1u << static_cast<int>(World));
    for (const auto channel : {Party, Guild, Whisper, Mail}) {
        QVERIFY(translation.appendReceivedChat({{}, party, channel, cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    }
    QVERIFY(remote.requests.isEmpty());
    QVERIFY(fallback.setChatGptSession("synthetic-plan-token", QStringLiteral("gpt-6-luna")));
    translation.setCloudRestoring(false);
    QTRY_COMPARE(remote.requests.size(), 1);
    QCOMPARE(remote.requests.first().body.value("input").toArray().first().toObject().value("content").toString(), message);
    QCOMPARE(local.requests.size(), 1);

    // Keep the cloud reply in flight while local processing resumes. No replay on either service.
    local.respond(0, R"({"model":"synthetic:1","done":true,"done_reason":"load"})");
    QTRY_VERIFY(!ollama.isWarmingUp());
    translation.setTranslationChannels(~0u);
    QVERIFY(translation.appendReceivedChat({{}, party, Party, cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    QTRY_COMPARE(local.requests.size(), 2);
    QCOMPARE(local.requests.last().body.value("messages").toArray().last().toObject().value("content").toString(), party);
    local.respond(1, success);
    const auto next = QStringLiteral("Bring two blue flags.");
    QVERIFY(translation.appendReceivedChat({{}, next, World, cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    QTRY_COMPARE(local.requests.size(), 3);
    QCOMPARE(local.requests.last().requestLine, QByteArrayLiteral("POST /api/chat HTTP/1.1"));
    QCOMPARE(local.requests.last().body.value("keep_alive").toInt(), -1);
    QCOMPARE(local.requests.last().body.value("messages").toArray().last().toObject().value("content").toString(), next);
    local.respond(2, success);
    remote.respond(0, QByteArrayLiteral(
        R"(data: {"type":"response.completed","response":{"status":"completed","output":[)"
        R"({"type":"message","role":"assistant","status":"completed","content":[)"
        R"({"type":"output_text","text":"北門に集合。"}]}]}})" "\n\n"));
    QTRY_COMPARE(history.index(0, 0).data(ChatHistory::TranslationRole).toString(), QStringLiteral("北門に集合。"));
    QVERIFY(history.index(1, 0).data(ChatHistory::OriginalOnlyRole).toBool());
    QTRY_COMPARE(history.index(5, 0).data(ChatHistory::TranslationRole).toString(), QStringLiteral("合成の訳文"));
    QTRY_COMPARE(history.index(6, 0).data(ChatHistory::TranslationRole).toString(), QStringLiteral("合成の訳文"));
    QCOMPARE(remote.requests.size(), 1);
    QCOMPARE(local.requests.size(), 3);
}

void OllamaTest::retriesFailedPreloadBeforeUsingLocalChat()
{
    LocalOllama local;
    LocalOllama remote;
    QVERIFY(local.server.listen(QHostAddress::LocalHost));
    QVERIFY(remote.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend ordinary(QStringLiteral("synthetic"), local.server.serverPort(), 5s);
    ordinary.preload();
    QVERIFY(!ordinary.isWarmingUp());
    OllamaTranslationBackend ollama(QStringLiteral("synthetic"), local.server.serverPort(), 1s, {}, true);
    cact::OpenAiTranslationBackend fallback("synthetic-api-key",
        QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(remote.server.serverPort())), 5s);
    ChatHistory history;
    cact::ChatTranslation translation(history, ollama, nullptr, &fallback);
    ollama.preload();
    QTRY_COMPARE(local.requests.size(), 1);
    QVERIFY(translation.append({{}, QStringLiteral("Wait behind the gate."), cact::ChatChannel::Party,
        cact::MessageKind::Chat, cact::MessageOrigin::Server}, TranslationLanguage::English));
    local.respond(0, R"({"model":"unrelated","done":true,"done_reason":"load"})");
    QTRY_VERIFY(history.index(0, 0).data(ChatHistory::TranslationFailedRole).toBool());
    QVERIFY(ollama.isWarmingUp());
    QVERIFY(translation.appendReceivedChat({{}, QStringLiteral("Open the gate."), cact::ChatChannel::World,
        cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    QTRY_COMPARE(remote.requests.size(), 1);
    QCOMPARE(remote.requests.first().body.value("input").toString(), QStringLiteral("Open the gate."));
    remote.respond(0, {}, "503 Service Unavailable");
    QTRY_VERIFY(history.index(1, 0).data(ChatHistory::TranslationFailedRole).toBool());
    QTRY_COMPARE_WITH_TIMEOUT(local.requests.size(), 2, 4000);
    QCOMPARE(local.requests.last().requestLine, QByteArrayLiteral("POST /api/generate HTTP/1.1"));
    local.respond(1, R"({"model":"synthetic:latest","done":true,"done_reason":"load"})");
    QTRY_VERIFY(!ollama.isWarmingUp());
    QCOMPARE(remote.requests.size(), 1);
    QCOMPARE(local.requests.size(), 2);
}

void OllamaTest::recoversKoreanAfterInvalidChatGptReply_data()
{
    QTest::addColumn<bool>("cloudCorrect");
    QTest::addColumn<bool>("restore");
    QTest::addColumn<bool>("switchService");
    QTest::addColumn<bool>("recoverLocally");
    QTest::newRow("verified cloud response") << true << false << false << false;
    QTest::newRow("verified local retry") << false << false << false << true;
    QTest::newRow("restoration preserves local retry") << false << true << false << true;
    QTest::newRow("reject non-Japanese replies after one retry") << false << false << false << false;
    QTest::newRow("no retry after a provider switch") << false << false << true << false;
}

void OllamaTest::recoversKoreanAfterInvalidChatGptReply()
{
    QFETCH(bool, cloudCorrect);
    QFETCH(bool, restore);
    QFETCH(bool, switchService);
    QFETCH(bool, recoverLocally);
    LocalOllama local, remote;
    QVERIFY(local.server.listen(QHostAddress::LocalHost));
    QVERIFY(remote.server.listen(QHostAddress::LocalHost));
    OllamaTranslationBackend ollama(QStringLiteral("synthetic-test"), local.server.serverPort(), 5s);
    cact::OpenAiTranslationBackend plan({},
        QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(remote.server.serverPort())), 5s);
    QVERIFY(plan.setChatGptSession("synthetic-plan-token", QStringLiteral("test-model")));
    ChatHistory history;
    cact::ChatTranslation translation(history, ollama, nullptr, &plan);
    const auto source = QStringLiteral("수정 12개당 토큰 1개로 교환돼요.");
    const auto target = QStringLiteral("水晶12個につきトークン1個に交換できます。");
    const auto localReply = QByteArrayLiteral(
        R"({"done":true,"message":{"role":"assistant","content":"水晶12個につきトークン1個に交換できます。"}})");
    const auto cloudReply = QByteArrayLiteral(
        R"(data: {"type":"response.completed","response":{"status":"completed","output":[)"
        R"({"type":"message","role":"assistant","status":"completed","content":[)"
        R"({"type":"output_text","text":"水晶12個につきトークン1個に交換できます。"}]}]}})" "\n\n");
    const auto wrong = [](QByteArray data) { return data.replace("水晶12個につきトークン1個に交換できます。", "I cannot translate this."); };
    QSignalSpy localFinished(&ollama, &cact::TranslationBackend::finished);
    translation.setCloudRestoring(restore);
    QVERIFY(translation.appendReceivedChat({QStringLiteral("Synthetic"), QStringLiteral("/all ") + source,
        cact::ChatChannel::World, cact::MessageKind::Chat, cact::MessageOrigin::Server}));
    const auto row = history.index(0, 0);
    QTRY_COMPARE(local.requests.size(), 1);
    local.respond(0, wrong(localReply));
    if (restore) {
        QTRY_COMPARE(localFinished.size(), 1);
        QVERIFY(remote.requests.isEmpty());
        translation.setCloudRestoring(false);
    }
    QTRY_COMPARE(remote.requests.size(), 1);
    const auto request = remote.requests.first().body;
    QCOMPARE(request.value("input").toArray().first().toObject().value("content").toString(), source);
    QVERIFY(request.value("instructions").toString().contains(u"個につき"));
    QVERIFY(request.value("instructions").toString().contains(u"MMORPGのチャットの翻訳"));
    QVERIFY(!QJsonDocument(request).toJson().contains("Synthetic"));
    if (switchService) {
        translation.setCloudRoute(cact::ChatTranslation::CloudRoute::GeminiDirect);
    }
    remote.respond(0, cloudCorrect ? cloudReply : wrong(cloudReply));
    const bool retry = !cloudCorrect && !switchService;
    if (retry) {
        QTRY_COMPARE(local.requests.size(), 2);
        QVERIFY(row.data(ChatHistory::TranslationPendingRole).toBool());
        const auto messages = local.requests.last().body.value("messages").toArray();
        QCOMPARE(messages.at(1).toObject().value("content").toString(), source);
        const auto instructions = messages.at(0).toObject().value("content").toString();
        QVERIFY(instructions.contains(u"カタカナ") && instructions.contains(u"個につき"));
        QVERIFY(instructions.contains(u"MMORPGのチャットの翻訳"));
        local.respond(1, recoverLocally ? localReply : wrong(localReply));
    }
    QTRY_VERIFY(!row.data(ChatHistory::TranslationPendingRole).toBool());
    const bool accepted = cloudCorrect || recoverLocally;
    QCOMPARE(row.data(ChatHistory::TranslationFailedRole).toBool(), !accepted);
    QCOMPARE(row.data(ChatHistory::TranslationRole).toString(), accepted ? target : QString{});
    QCOMPARE(remote.requests.size(), 1);
    QCOMPARE(local.requests.size(), retry ? 2 : 1);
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
    translation.setCloudRestoring(true);
    const auto message = QStringLiteral("북문에서 기다릴게요.");
    translation.setTranslationChannels(1u << static_cast<int>(World));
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
    translation.setCloudRestoring(false);
    translation.setCloudRestoring(false);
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
    translation.setCloudRestoring(true);
    QVERIFY(translation.appendReceivedChat({{}, message, World, cact::MessageKind::Chat}));
    const auto rejected = history.index(history.rowCount() - 1, 0);
    QVERIFY(rejected.data(ChatHistory::TranslationPendingRole).toBool());
    translation.setCloudRestoring(false);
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
        {"사던에서 새 장비 테스트해요. LF PARTY FOR TOEH", "LF PARTY FOR TOEH",
         "邪悪な英雄の墓で新装備を試します。一緒に行く方を募集します。"},
        {"북문에서 기다릴게요. /a Come join the river patrol.", "Translation: 北門で待っています。",
         "北門で待っています。川の見回りに参加してください。"},
        {"We are at the north gate. 둘이 기다려요.", "我們在這裡等你。", "北門で2人待っています。"},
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
            QTRY_COMPARE(entry.data(ChatHistory::TranslationRole).toString(), translated);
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

void OllamaTest::displaysTranslationWithQuantityWarning()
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
    const auto response = QStringLiteral("回復薬を3個ください。");
    QTRY_COMPARE(first.data(ChatHistory::TranslationRole).toString(), response);
    QTRY_COMPARE(primary->property("text").toString(), response);
    QVERIFY(!translated->isVisible());

    QVERIFY(input.feed(receiveRecord(ReceiveRecord::Segment, 1, static_cast<quint32>(frame.size()), frame) +
                       receiveRecord(ReceiveRecord::End, 1), now));
    QTRY_COMPARE(ollama.requests.size(), 2);
    ollama.respond(1, QByteArrayLiteral(
        R"({"done":true,"message":{"role":"assistant","content":"回復薬を2個ください。"}})"));
    QTRY_COMPARE(history.index(1, 0).data(ChatHistory::TranslationRole).toString(), QStringLiteral("回復薬を2個ください。"));
    QCOMPARE(first.data(ChatHistory::TranslationRole).toString(), response);
}

void OllamaTest::verifiesJapaneseOutput_data()
{
    QTest::addColumn<QString>("originalText");
    QTest::addColumn<QString>("response");
    QTest::addColumn<QString>("expected");
    const auto english = QStringLiteral("Bring two red lanterns to Mira.");
    const auto correct = QStringLiteral("Miraに赤いランタンを二つ持ってきてください。");
    QTest::newRow("mixed-cyrillic") << english << QStringLiteral("赤いランタンを二つ привези。") << QStringLiteral("赤いランタンを二つ привези。");
    QTest::newRow("mixed-hangul") << english << QStringLiteral("赤いランタンを二つ 가져와。") << QStringLiteral("赤いランタンを二つ 가져와。");
    QTest::newRow("latin-name") << english << correct << correct;
    QTest::newRow("dungeon code left in Japanese output") << QStringLiteral("Meet at ToH.")
        << QStringLiteral("TOHで会いましょう。") << QStringLiteral("TOHで会いましょう。");
    QTest::newRow("expanded dungeon code in Japanese output") << QStringLiteral("Meet at ICHARD.")
        << QStringLiteral("背徳の洞窟ハード（IC）で会いましょう。") << QStringLiteral("背徳の洞窟ハード（IC）で会いましょう。");
    QTest::newRow("hard before a dungeon code in Japanese output") << QStringLiteral("Meet at HARD IC.")
        << QStringLiteral("HARD ICで会いましょう。") << QStringLiteral("HARD ICで会いましょう。");
    QTest::newRow("dungeon code expanded by the model") << QStringLiteral("Meet at VG.")
        << QStringLiteral("猛毒の教練場で会いましょう。") << QStringLiteral("猛毒の教練場で会いましょう。");
    QTest::newRow("dungeon code boundaries") << QStringLiteral("Meet ICARUS at the gate.")
        << QStringLiteral("門でICARUSと会いましょう。") << QStringLiteral("門でICARUSと会いましょう。");
    const auto korean = QStringLiteral("드디어 보물 찾았네 ㅎㅎㅎ");
    QTest::newRow("Korean laughter") << korean << QStringLiteral("ついに宝物を見つけたねㅎㅎㅎ") << QStringLiteral("ついに宝物を見つけたねㅎㅎㅎ");
    QTest::newRow("untranslated Korean and laughter") << korean << QStringLiteral("ついに 보물 찾았네 ㅎㅎ") << QStringLiteral("ついに 보물 찾았네 ㅎㅎ");
    QTest::newRow("laughter replaces meaningful text") << korean << QStringLiteral("ㅎㅎㅎ") << QString{};
    QTest::newRow("mixed Korean and English chat") << QStringLiteral("Bring two flags. 남문에서 기다릴게요 ㅎㅎ")
        << QStringLiteral("旗を2本持ってきてください。南門で待っていますㅎㅎ") << QStringLiteral("旗を2本持ってきてください。南門で待っていますㅎㅎ");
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
        << QStringLiteral("宝物をなくした ㅠㅠ") << QStringLiteral("宝物をなくした ㅠㅠ");
    QTest::newRow("Korean chat face") << QStringLiteral("재밌네요 +ㅁ+")
        << QStringLiteral("面白いですね +ㅁ+") << QStringLiteral("面白いですね +ㅁ+");
    QTest::newRow("chat face absent from Korean source") << QStringLiteral("재밌네요")
        << QStringLiteral("面白いですね +ㅁ+") << QStringLiteral("面白いですね +ㅁ+");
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

void OllamaTest::keepsLiveKoreanQuantityWithoutRetry()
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
    const auto reply = QStringLiteral("洞窟に行く回復役を募集（3/6人）。初心者も可。");
    QVERIFY(translation.appendReceivedChat(notice));
    QTRY_COMPARE(local.requests.size(), 1);
    local.respond(0, result(reply));
    QTRY_COMPARE(history.index(0, 0).data(ChatHistory::TranslationRole).toString(), reply);
    QCOMPARE(local.requests.size(), 1);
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
        R"({"done":true,"message":{"role":"assistant","content":"The user message is: 参加希望。"}})");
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
    QVERIFY(messages.at(0).toObject().value("content").toString().contains(QStringLiteral("entire user message into Japanese")));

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
