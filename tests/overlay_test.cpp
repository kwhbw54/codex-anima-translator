#include "chat_history.h"
#include "chat_log.h"
#include "chat_stream.h"
#include "chat_translation.h"
#include "diagnostic_log.h"
#include "openai_connection.h"
#include "overlay.h"
#include "packet_chat.h"
#include "receive_pipe.h"
#include "receive_records.h"
#include "synthetic_chat.h"
#include "synthetic_replay.h"
#include "term_dictionary.h"

#include <QAbstractItemModelTester>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QFile>
#include <QMimeData>
#include <QPointer>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSettings>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest>

#include <algorithm>
#include <array>
#include <fcntl.h>
#include <unistd.h>
#include <utility>

namespace {

struct SyntheticReception {
    cact::ChatHistory history;
    cact::SyntheticTranslationBackend backend;
    cact::ChatTranslation translation = {history, backend};
};

class ControlledTranslationBackend final : public cact::TranslationBackend {
public:
    struct Job {
        quint64 id;
        cact::TranslationRequest request;
    };

    void submit(quint64 id, cact::TranslationRequest request) override
    {
        jobs.append({id, std::move(request)});
    }

    void complete(int job, const QString &text, bool succeeded)
    {
        emit finished(jobs.at(job).id, text, succeeded);
    }

    QList<Job> jobs;
};

void wheel(QQuickWindow &window, QQuickItem &view, int angleDelta)
{
    const auto point = view.mapToScene(QPointF(36, 40));
    QWheelEvent wheel(point, window.mapToGlobal(point.toPoint()), {}, {0, angleDelta},
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    wheel.setTimestamp(1000);
    QCoreApplication::sendEvent(&window, &wheel);
}

void click(QQuickWindow &window, QQuickItem &item)
{
    const auto point = item.mapToScene(QPointF(item.width() / 2, item.height() / 2));
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, point.toPoint());
}

void showSettings(cact::OverlayManager &manager, QQuickWindow *overlay, QQuickWindow *settings)
{
    manager.showSettings(overlay);
    // A minimized offscreen surface can be exposed at 1x1 until resized.
    settings->resize(520, 670);
    QTRY_COMPARE(settings->size(), QSize(520, 670));
    QTRY_VERIFY(settings->isExposed());
}

QList<QQuickWindow *> directWindows(const QObject &parent)
{
    return parent.findChildren<QQuickWindow *>(QString(), Qt::FindDirectChildrenOnly);
}

class OverlayTest final : public QObject {
    Q_OBJECT

private slots:
    void retainsNewestHistory();
    void showsAndScrollsSyntheticChat();
    void sharesHistoryWithIndependentWindows();
    void appliesChannelPreferencesIndependently();
    void followsNewMessagesUnlessBrowsingHistory();
    void followsGuildChatInNormalDisplayAtCapacity();
    void sharesTranslationAcrossWindows();
    void queuesOnlyCompleteSyntheticMessagesAcrossReconnect();
    void displaysPipeChatInSharedHistory();
    void translatesVerifiedIncomingChat();
    void separatesMiniChatTranslationAndHistory_data();
    void separatesMiniChatTranslationAndHistory();
    void displaysMiniChatOnlyOnSelectedOverlays_data();
    void displaysMiniChatOnlyOnSelectedOverlays();
    void learnsDungeonAliasesFromMatchingRecruitment();
    void boundsPendingTranslationsAndDropsEvictedResults();
    void startsAndEndsOneMove();
    void movesFromTheForegroundGrip();
    void previewsAndCopiesAnOutgoingDraft();
    void previewsWindowsGameDraftBeforePasting();
    void removesOverlayBackgroundAtMinimumOpacity();
    void opensChatGptConnectionFromOverlaySettings();
    void retriesRejectedChatGptCodeAndSeparatesAccounts();
    void filtersTranslationAcrossOverlays();
    void restoresWindowPreferences();
    void migratesLegacyWindowPreferences();
    void keepsPrivateContentInMemory();
    void restoresPublicChatWithoutRewritingHistory();
    void displaysSavedOrLocallyRetriedRecruitment_data();
    void displaysSavedOrLocallyRetriedRecruitment();
    void archivesOptedInPartyGuildAndWhisper();
    void skipsArchivedPartyControlMessages();
    void rotatesDailyChatFilesAndRestoresTheNewestRows();
    void browsesSavedChatWithTheOverlayChannelFilter();
    void translatesEarlierArchiveRowsAcrossOverlays();
    void savesAllOpenWindowsWhenQuitting();
    void recordBrowserUrl(const QUrl &url) { browserUrl_ = url; }

private:
    QUrl browserUrl_;
};

void OverlayTest::retainsNewestHistory()
{
    cact::ChatHistory history;
    const QAbstractItemModelTester tester(&history, QAbstractItemModelTester::FailureReportingMode::QtTest);
    for (int i = 0; i < cact::ChatHistory::MaxEntries + 5; ++i) {
        const auto sequence = QString::number(i);
        QVERIFY(history.append({QStringLiteral("Synthetic A"), sequence},
                               QStringLiteral("訳文 %1").arg(sequence)));
    }

    const QString tooLong(cact::ChatHistory::MaxFieldUnits + 1, u'x');
    QVERIFY(!history.append({QStringLiteral("Synthetic A"), tooLong}, {}));
    QVERIFY(!history.append({QStringLiteral("Synthetic A"), QStringLiteral("Preview")}, tooLong));
    QCOMPARE(history.rowCount(), cact::ChatHistory::MaxEntries);
    const auto oldest = history.index(0, 0);
    const auto newest = history.index(history.rowCount() - 1, 0);
    QCOMPARE(history.data(oldest, cact::ChatHistory::MessageRole).toString(), QStringLiteral("5"));
    QCOMPARE(history.data(newest, cact::ChatHistory::TranslationRole).toString(),
             QStringLiteral("訳文 %1").arg(cact::ChatHistory::MaxEntries + 4));
}

void OverlayTest::learnsDungeonAliasesFromMatchingRecruitment()
{
    using enum cact::ChatChannel;
    using enum cact::MessageOrigin;
    using enum cact::TranslationLanguage;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    const auto path = profile.filePath(QStringLiteral("learned-dungeon-aliases.json"));
    cact::TermDictionary dictionary;
    dictionary.loadLearnedDungeonAliases(path);
    cact::ChatHistory history;
    ControlledTranslationBackend backend;
    cact::ChatTranslation translation(history, backend, &dictionary);
    const auto first = QStringLiteral("푸른탑 아무나 한분 // VG any 1 5/6");
    const auto append = [&](const QString &text, cact::MessageOrigin origin = Server, cact::ChatChannel channel = World) {
        return translation.appendReceivedChat({QStringLiteral("Synthetic sender"), text, channel, cact::MessageKind::Chat, origin});
    };
    QVERIFY(append(QStringLiteral("푸른탑 아무나 한분 45 dun any 1 5/6")));
    QVERIFY(append(QStringLiteral("푸른탑 아무나 한분 VG any 2 3/6")));
    QVERIFY(append(first, Unverified));
    QVERIFY(append(first, Server, Whisper));
    QCOMPARE(backend.jobs.last().request.text, first);
    QVERIFY(append(first, Server, Party));
    QCOMPARE(backend.jobs.last().request.text, first);
    QCOMPARE(backend.jobs.size(), 5);
    QVERIFY(!QFile::exists(path));

    QVERIFY(append(first));
    QCOMPARE(backend.jobs.last().request.text, first);
    QVERIFY(QFile::exists(path));
    QVERIFY(dictionary.lookup(u"푸른탑", Korean, Japanese).isEmpty());
    QVERIFY(append(QStringLiteral("푸른탑 아무나 한 분 vg ANY 1 (5/6)")));
    QVERIFY(dictionary.lookup(u"푸른탑", Korean, Japanese).isEmpty());
    QVERIFY(append(QStringLiteral("푸른탑 아무나 두 분 VG any 2 4/6")));
    QCOMPARE(dictionary.lookup(u"푸른탑", Korean, Japanese), QStringLiteral("猛毒"));
    const auto hints = dictionary.hints(u"푸른탑에서 기다려요.", Korean, Japanese);
    QCOMPARE(hints.size(), 1);
    QCOMPARE(hints.first().target, QStringLiteral("猛毒"));
    QVERIFY(append(QStringLiteral("푸른탑 아무나 두 분 4/6")));
    QCOMPARE(backend.jobs.size(), 9);
    QCOMPARE(backend.jobs.last().request.text, QStringLiteral("푸른탑 아무나 두 분 4/6"));
    QVERIFY(dictionary.glossaryInstruction(backend.jobs.last().request).contains(u"猛毒"));

    cact::TermDictionary reopened;
    reopened.loadLearnedDungeonAliases(path);
    QCOMPARE(reopened.lookup(u"푸른탑", Korean, Japanese), QStringLiteral("猛毒"));
    QVERIFY(append(QStringLiteral("푸른탑 아무나 한분 IC any 1 5/6")));
    QVERIFY(dictionary.lookup(u"푸른탑", Korean, Japanese).isEmpty());
    reopened.loadLearnedDungeonAliases(path);
    QVERIFY(reopened.lookup(u"푸른탑", Korean, Japanese).isEmpty());

    QFile stored(path);
    QVERIFY(stored.open(QIODevice::ReadOnly));
    QVERIFY(!(stored.permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther)));
    const auto contents = stored.readAll();
    QVERIFY(!contents.contains(first.toUtf8()));
    QVERIFY(!contents.contains("Synthetic sender"));
}

void OverlayTest::restoresPublicChatWithoutRewritingHistory()
{
    using enum cact::ChatChannel;
    using enum cact::MessageOrigin;
    using cact::MessageKind;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    const auto path = profile.filePath(QStringLiteral("chat-history"));
    const cact::ChatEvent world{QStringLiteral("Synthetic"), QStringLiteral("The west gate is open."),
                                World, MessageKind::Chat, Server};
    const auto notice = QStringLiteral("+38 VM hard +42 VG hard boss run healer come on4/6");
    const auto bilingual = QStringLiteral("어맹 가실 분 오세요 (1/6) VG HARD 47+");
    const auto mentor = QStringLiteral("스승님 모십니다!");
    const auto dungeonTour = QStringLiteral("영던 배덕 갈 딜러 분 오세요 40, 35 duns add me DPS 2/6__");
    const auto reservation = QStringLiteral("/ALL　Crystal Cave [56+] 2/6 (1 spot reserved so 3/6)");
    {
        cact::ChatLog log(path);
        QVERIFY(log.isOpen());
        cact::ChatHistory history;
        history.restoreChatLog(log);
        const auto pending = history.appendPending(world);
        QVERIFY(pending.isValid());
        history.finishTranslation(pending, QStringLiteral("西門が開いています。"), true);
        // Two arrivals with the same text are separate entries, including an unfinished translation.
        QVERIFY(history.appendPending(world).isValid());
        QVERIFY(history.appendOriginal({{}, QStringLiteral("Please wait here."), Normal, MessageKind::Chat, Unverified}));
        QVERIFY(history.appendOriginal({{}, notice, World, MessageKind::Chat, Server}));
        QVERIFY(history.append({{}, bilingual, World, MessageKind::Chat, Server},
                               QStringLiteral("架空のカタカナ名に行く方募集（1/6人）")));
        QVERIFY(history.append({{}, mentor, World, MessageKind::Chat, Server}, QStringLiteral("師匠に会います。")));
        QVERIFY(history.appendOriginal({{}, dungeonTour, World, MessageKind::Chat, Server}));
        QVERIFY(history.appendOriginal({{}, reservation, World, MessageKind::Chat, Server}));
        for (const auto channel : {Party, Guild, Whisper, Private, Mail}) {
            QVERIFY(history.appendOriginal(
                {{}, QStringLiteral("CACT_SYNTHETIC_PRIVATE_HISTORY"), channel, MessageKind::Chat, Server}));
        }
        QVERIFY(history.appendOriginal({{}, QStringLiteral("Synthetic demo"), Shout, MessageKind::Chat, Synthetic}));
        QVERIFY(history.appendOriginal({{}, QStringLiteral("Synthetic notice"), World, MessageKind::Notification, Server}));
        QCOMPARE(history.rowCount(), 15);
    }
    {
        cact::ChatLog log(path);
        QVERIFY(log.isOpen());
        cact::ChatHistory history;
        history.restoreChatLog(log, cact::formatArchivedChat);
        QCOMPARE(history.rowCount(), 8);
        const auto first = history.index(0, 0);
        const auto second = history.index(1, 0);
        const auto third = history.index(2, 0);
        QCOMPARE(first.data(cact::ChatHistory::SenderRole).toString(), world.sender);
        QCOMPARE(first.data(cact::ChatHistory::MessageRole).toString(), world.message);
        QCOMPARE(first.data(cact::ChatHistory::TranslationRole).toString(), QStringLiteral("西門が開いています。"));
        QCOMPARE(second.data(cact::ChatHistory::MessageRole).toString(), world.message);
        QVERIFY(!second.data(cact::ChatHistory::TranslationPendingRole).toBool());
        QVERIFY(second.data(cact::ChatHistory::OriginalOnlyRole).toBool());
        QCOMPARE(third.data(cact::ChatHistory::ChannelRole).toInt(), static_cast<int>(Normal));
        QCOMPARE(third.data(cact::ChatHistory::OriginRole).toInt(), static_cast<int>(Unverified));
        const auto fourth = history.index(3, 0);
        QCOMPARE(fourth.data(cact::ChatHistory::MessageRole).toString(), notice);
        QVERIFY(fourth.data(cact::ChatHistory::OriginalOnlyRole).toBool());
        QCOMPARE(history.index(4, 0).data(cact::ChatHistory::TranslationRole).toString(),
                 QStringLiteral("架空のカタカナ名に行く方募集（1/6人）"));
        QCOMPARE(history.index(5, 0).data(cact::ChatHistory::MessageRole).toString(), mentor);
        QCOMPARE(history.index(5, 0).data(cact::ChatHistory::TranslationRole).toString(), QStringLiteral("師匠に会います。"));
        QCOMPARE(history.index(6, 0).data(cact::ChatHistory::MessageRole).toString(), dungeonTour);
        QVERIFY(history.index(6, 0).data(cact::ChatHistory::OriginalOnlyRole).toBool());
        QCOMPARE(history.index(7, 0).data(cact::ChatHistory::MessageRole).toString(), reservation);
        QVERIFY(history.index(7, 0).data(cact::ChatHistory::OriginalOnlyRole).toBool());
        QVERIFY(third.data(cact::ChatHistory::OriginalOnlyRole).toBool());
        const auto stored = log.recent(10);
        QCOMPARE(stored.size(), 8);
        QVERIFY(stored.at(3).translation.isEmpty());
        QCOMPARE(stored.at(4).translation, QStringLiteral("架空のカタカナ名に行く方募集（1/6人）"));
        QCOMPARE(stored.at(5).translation, QStringLiteral("師匠に会います。"));
        QVERIFY(stored.at(6).translation.isEmpty());
        QCOMPARE(stored.back().event.message, reservation);
        QVERIFY(stored.back().translation.isEmpty());
    }
    for (const auto &file : QDir(path).entryList(QDir::Files)) {
        QFile stored(QDir(path).filePath(file));
        QVERIFY(stored.open(QIODevice::ReadOnly));
        QVERIFY(!stored.readAll().contains("CACT_SYNTHETIC_PRIVATE_HISTORY"));
    }
}

void OverlayTest::archivesOptedInPartyGuildAndWhisper()
{
    using enum cact::ChatChannel;
    using enum cact::MessageOrigin;
    using cact::MessageKind;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("chat-history"));
    const auto partyTranslation = QStringLiteral("合成のパーティーチャットの訳");
    {
        cact::ChatLog log(path, true);
        QVERIFY(log.isOpen());
        QVERIFY(log.append({{}, QStringLiteral("A synthetic public message."), World, MessageKind::Chat, Server}, {}).id > 0);
        for (const auto channel : {Party, Guild, Whisper}) {
            QVERIFY(log.append({QStringLiteral("Tester"), QStringLiteral("Synthetic private message"),
                                channel, MessageKind::Chat, Server},
                               channel == Party ? partyTranslation : QString{}).id > 0);
            QCOMPARE(log.append({{}, QStringLiteral("Synthetic unverified message"),
                                 channel, MessageKind::Chat, Unverified}, {}).id, 0);
        }
        for (const auto channel : {Private, Mail}) {
            QCOMPARE(log.append({{}, QStringLiteral("Synthetic other private content"),
                                 channel, MessageKind::Chat, Server}, {}).id, 0);
        }
        cact::ChatHistory restored;
        restored.restoreChatLog(log, [](QStringView, QStringView saved) {
            return saved.isEmpty() ? QStringLiteral("公開チャットの訳") : saved.toString();
        });
        QCOMPARE(restored.rowCount(), 4);
        QCOMPARE(restored.index(0, 0).data(cact::ChatHistory::TranslationRole).toString(), QStringLiteral("公開チャットの訳"));
        QCOMPARE(restored.index(1, 0).data(cact::ChatHistory::TranslationRole).toString(), partyTranslation);
        for (int row = 1; row < 4; ++row) {
            const auto index = restored.index(row, 0);
            QCOMPARE(index.data(cact::ChatHistory::MessageRole).toString(), QStringLiteral("Synthetic private message"));
            QCOMPARE(index.data(cact::ChatHistory::OriginalOnlyRole).toBool(), row != 1);
        }
    }
    cact::ChatLog publicOnly(path);
    QVERIFY(publicOnly.isOpen());
    const auto history = publicOnly.recent(1);
    QCOMPARE(history.size(), 1);
    QCOMPARE(history.front().event.channel, World);
}

void OverlayTest::skipsArchivedPartyControlMessages()
{
    using cact::ChatLog;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    ChatLog log(profile.path(), true);
    QVERIFY(log.isOpen());
    const auto now = QDateTime::currentDateTime();
    const auto appendParty = [&](const QString &text) {
        return log.append({QStringLiteral("Synthetic"), text, cact::ChatChannel::Party,
                           cact::MessageKind::Chat, cact::MessageOrigin::Server}, {}, now);
    };
    const auto earlier = appendParty(QStringLiteral("Meet by the bridge."));
    const auto legacyPlaceholder = QStringLiteral("Synthetic legacy row");
    const auto command = QStringLiteral("SET PARTY CMD ZONE:17 X:-48 Z:82 TYPE:4 NAME:Synthetic");
    QVERIFY(earlier.id > 0);
    QVERIFY(appendParty(legacyPlaceholder).id > 0);
    const auto later = appendParty(QStringLiteral("I'm on my way."));
    QVERIFY(later.id > 0);
    QVERIFY(appendParty(legacyPlaceholder).id > 0);
    QVERIFY(appendParty(legacyPlaceholder).id > 0);

    const auto connection = QStringLiteral("legacy-party-archive");
    const auto removeConnection = qScopeGuard([&connection] { QSqlDatabase::removeDatabase(connection); });
    {
        auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(profile.filePath(QStringLiteral("chat-%1.sqlite3").arg(now.date().toString(Qt::ISODate))));
        QVERIFY(db.open());
        QSqlQuery query(db);
        QVERIFY(query.prepare(QStringLiteral("UPDATE messages SET message = ? WHERE message = ?")));
        query.addBindValue(command);
        query.addBindValue(legacyPlaceholder);
        QVERIFY(query.exec());
        QCOMPARE(query.numRowsAffected(), 3);
    }

    const auto recent = log.recent(2);
    QCOMPARE(recent.size(), 2);
    QVERIFY(recent.front().location == earlier);
    QVERIFY(recent.back().location == later);
    const auto newer = log.page(earlier, ChatLog::Direction::Newer, 1, ~quint32{0});
    QCOMPARE(newer.size(), 1);
    QVERIFY(newer.front().location == later);
    QVERIFY(appendParty(command).id == 0);
}

void OverlayTest::rotatesDailyChatFilesAndRestoresTheNewestRows()
{
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    const auto today = QDate::currentDate();
    const auto expired = today.addDays(-cact::ChatLog::RetentionDays);
    const auto expiredFile = profile.filePath(QStringLiteral("chat-%1.sqlite3").arg(expired.toString(Qt::ISODate)));
    const auto unrelatedFile = profile.filePath(QStringLiteral("notes-%1.sqlite3").arg(expired.toString(Qt::ISODate)));
    for (const auto &path : {expiredFile, expiredFile + QStringLiteral("-journal"), unrelatedFile}) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("synthetic"), 9);
    }
    const cact::ChatEvent event{QStringLiteral("Synthetic"), QStringLiteral("The lamps are lit."),
                                cact::ChatChannel::Shout, cact::MessageKind::Chat, cact::MessageOrigin::Server};
    const auto oldest = expired.addDays(1);
    const auto yesterday = today.addDays(-1);
    {
        cact::ChatLog log(profile.path());
        QVERIFY(log.isOpen());
        QVERIFY(!QFile::exists(expiredFile));
        QVERIFY(!QFile::exists(expiredFile + QStringLiteral("-journal")));
        QVERIFY(QFile::exists(unrelatedFile));
        QVERIFY(log.append(event, {}, QDateTime(oldest, QTime(12, 0))).id > 0);
        const auto beforeMidnight = log.append(event, {}, QDateTime(yesterday, QTime(23, 59)));
        QVERIFY(beforeMidnight.id > 0);
        QVERIFY(log.append(event, {}, QDateTime(today, QTime(0, 0))).id > 0);
        log.saveTranslation(beforeMidnight, QStringLiteral("照明が点いています。"));
        const auto latest = log.recent(2);
        QCOMPARE(latest.size(), 2);
        QCOMPARE(latest.front().translation, QStringLiteral("照明が点いています。"));
        QVERIFY(latest.back().translation.isEmpty());

        for (int i = 0; i < cact::ChatHistory::MaxEntries + 1; ++i) {
            auto row = event;
            row.message = QStringLiteral("Synthetic arrival %1").arg(i);
            QVERIFY(log.append(row, {}, QDateTime(today, QTime(12, 0))).id > 0);
        }
    }
    cact::ChatLog log(profile.path());
    QVERIFY(log.isOpen());
    const auto files = QDir(profile.path()).entryList({QStringLiteral("chat-*.sqlite3")}, QDir::Files);
    QCOMPARE(files.size(), 3);
    cact::ChatHistory history;
    history.restoreChatLog(log);
    QCOMPARE(history.rowCount(), cact::ChatHistory::MaxEntries);
    QCOMPARE(history.index(0, 0).data(cact::ChatHistory::MessageRole).toString(),
             QStringLiteral("Synthetic arrival 1"));
    QCOMPARE(history.index(history.rowCount() - 1, 0).data(cact::ChatHistory::MessageRole).toString(),
             QStringLiteral("Synthetic arrival %1").arg(cact::ChatHistory::MaxEntries));
}

void OverlayTest::displaysSavedOrLocallyRetriedRecruitment_data()
{
    QTest::addColumn<QString>("original");
    QTest::addColumn<QString>("cached");
    QTest::addColumn<QString>("translated");
    QTest::newRow("untranslated English") << QStringLiteral("IC Hard (53+) Boss Run // tank (4/6)") << QString{}
        << QStringLiteral("背徳ハードのボス攻略、Lv53以上のタンク役募集（4/6人）");
    QTest::newRow("bilingual recruitment with stale difficulty")
        << QStringLiteral("TOH 42+ TOH 42 + dun 영던 가실 분 4/6 탱 힐 heal any")
        << QStringLiteral("英雄ハードの参加者募集（4/6人）")
        << QStringLiteral("英雄、Lv42以上のタンク役／回復役募集、他の職も可（4/6人）");
    QTest::newRow("untranslated Korean recruitment with an alternative role")
        << QStringLiteral("사던 탱커 없이 갈 세 분 아니면 탱커님 (2/6)") << QString{}
        << QStringLiteral("邪悪な英雄の墓、タンク役なしで行ける方をあと3人、またはタンク役募集（2/6人）");
    QTest::newRow("bilingual recruitment with a dungeon abbreviation and repeated role")
        << QStringLiteral("TOH 42+ TOH 42 + dun dps 영던 딜러 오세요 ~~~")
        << QStringLiteral("英雄ハード Lv42 デュン 火力役募集")
        << QStringLiteral("英雄、Lv42以上の火力役募集");
}

void OverlayTest::displaysSavedOrLocallyRetriedRecruitment()
{
    QFETCH(QString, original);
    QFETCH(QString, cached);
    QFETCH(QString, translated);
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    cact::ChatLog log(profile.filePath(QStringLiteral("chat-history")));
    QVERIFY(log.isOpen());
    QVERIFY(log.append({QStringLiteral("Synthetic sender"), original, cact::ChatChannel::World,
                        cact::MessageKind::Chat, cact::MessageOrigin::Server}, cached).id > 0);

    cact::ChatHistory history;
    history.restoreChatLog(log, cact::formatArchivedChat);
    ControlledTranslationBackend backend;
    cact::ChatTranslation chat(history, backend);
    chat.retryRestoredChat();
    if (cached.isEmpty()) {
        QTRY_COMPARE(backend.jobs.size(), 1);
        QCOMPARE(backend.jobs.first().request.text, original);
        backend.complete(0, translated, true);
    } else {
        QVERIFY(backend.jobs.isEmpty());
    }
    const auto expected = cached.isEmpty() ? translated : cached;
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);
    auto *window = manager.openWindow();
    QVERIFY(window);
    auto *preferences = window->findChild<cact::OverlayPreferences *>();
    auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(preferences && view);
    preferences->setShowOriginal(false);

    for (const bool historyMode : {false, true}) {
        preferences->setHistoryMode(historyMode);
        QTRY_COMPARE(view->property("count").toInt(), 1);
        QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>());
        auto *entry = view->property("currentItem").value<QQuickItem *>();
        auto *primary = entry->findChild<QQuickItem *>(QStringLiteral("primaryChatText"));
        QVERIFY(primary);
        QTRY_COMPARE(primary->property("text").toString(), expected);
    }
}

void OverlayTest::browsesSavedChatWithTheOverlayChannelFilter()
{
    using enum cact::ChatChannel;
    using enum cact::MessageOrigin;
    using cact::MessageKind;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    cact::ChatLog log(profile.path(), true);
    QVERIFY(log.isOpen());
    const auto today = QDate::currentDate();
    for (int row = 0; row < 251; ++row) {
        const QDateTime received(row < 130 ? today.addDays(-1) : today, QTime(10, 0));
        QVERIFY(log.append({{}, QStringLiteral("Guild %1").arg(row), Guild, MessageKind::Chat, Server},
                           {}, received).id > 0);
    }
    for (int row = 0; row < cact::ChatHistory::MaxEntries; ++row) {
        QVERIFY(log.append({{}, QStringLiteral("Synthetic world chat"), World, MessageKind::Chat, Server},
                           {}, QDateTime(today, QTime(11, 0))).id > 0);
    }

    cact::ChatHistory live;
    live.restoreChatLog(log);
    QQmlEngine engine;
    cact::OverlaySettings guildSettings;
    guildSettings.visibleChannels = quint32{1} << static_cast<int>(Guild);
    const auto settingsPath = profile.filePath(QStringLiteral("overlays.json"));
    QVERIFY(cact::writeOverlaySettings(settingsPath, {guildSettings}));
    cact::OverlayManager manager(engine, live, settingsPath);
    QVERIFY(manager.restoreWindows());
    const auto overlays = directWindows(manager);
    QCOMPARE(overlays.size(), 1);
    auto *window = overlays.first();
    auto *preferences = window->findChild<cact::OverlayPreferences *>();
    auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(preferences && view);
    QVERIFY(!preferences->historyMode());
    QCOMPARE(preferences->rowCount(), 100);
    QCOMPARE(preferences->index(0, 0).data(cact::ChatHistory::MessageRole).toString(), QStringLiteral("Guild 151"));
    QCOMPARE(preferences->index(99, 0).data(cact::ChatHistory::MessageRole).toString(), QStringLiteral("Guild 250"));
    QTRY_COMPARE(view->property("count").toInt(), 100);
    QTRY_VERIFY(view->property("atYEnd").toBool());
    auto *settings = directWindows(*window).first();
    showSettings(manager, window, settings);
    auto *historyToggle = settings->findChild<QQuickItem *>(QStringLiteral("historyModeSetting"));
    QVERIFY(historyToggle);
    click(*settings, *historyToggle);
    QVERIFY(preferences->historyMode());
    QTRY_VERIFY(!window->flags().testFlag(Qt::WindowTransparentForInput));
    QCOMPARE(preferences->rowCount(), 100);
    QCOMPARE(preferences->index(0, 0).data(cact::ChatHistory::MessageRole).toString(), QStringLiteral("Guild 151"));
    QTRY_VERIFY(view->property("atYEnd").toBool());

    QVERIFY(QMetaObject::invokeMethod(view, "positionViewAtBeginning"));
    QTRY_VERIFY(view->property("atYBeginning").toBool());
    wheel(*window, *view, 120);
    QTRY_COMPARE(preferences->rowCount(), 200);
    QCOMPARE(preferences->index(0, 0).data(cact::ChatHistory::MessageRole).toString(), QStringLiteral("Guild 51"));
    QTRY_VERIFY(!view->property("atYBeginning").toBool());

    QVERIFY(QMetaObject::invokeMethod(view, "positionViewAtBeginning"));
    QTRY_VERIFY(view->property("atYBeginning").toBool());
    wheel(*window, *view, 120);
    QTRY_COMPARE(preferences->index(0, 0).data(cact::ChatHistory::MessageRole).toString(), QStringLiteral("Guild 0"));
    QCOMPARE(preferences->rowCount(), 200);

    QVERIFY(QMetaObject::invokeMethod(view, "positionViewAtEnd"));
    QTRY_VERIFY(view->property("atYEnd").toBool());
    wheel(*window, *view, -120);
    QTRY_COMPARE(preferences->index(199, 0).data(cact::ChatHistory::MessageRole).toString(), QStringLiteral("Guild 250"));
    QCOMPARE(preferences->rowCount(), 200);

    QVERIFY(live.appendOriginal({{}, QStringLiteral("Guild live message"), Guild, MessageKind::Chat, Server}));
    QCOMPARE(preferences->index(199, 0).data(cact::ChatHistory::MessageRole).toString(), QStringLiteral("Guild 250"));
    // "Latest" must leave the archived snapshot and resume live updates.
    auto *latest = window->findChild<QQuickItem *>(QStringLiteral("jumpToLatest"));
    QVERIFY(latest);
    click(*window, *latest);
    QTRY_VERIFY(!preferences->historyMode());
    QCOMPARE(preferences->sourceModel(), &live);
    QTRY_VERIFY(view->property("atYEnd").toBool());
    QVERIFY(preferences->autoFollow());
    QVERIFY(live.appendOriginal({{}, QStringLiteral("Guild after returning live"), Guild, MessageKind::Chat, Server}));
    QTRY_COMPARE(preferences->index(99, 0).data(cact::ChatHistory::MessageRole).toString(),
                 QStringLiteral("Guild after returning live"));
    QTRY_VERIFY(view->property("atYEnd").toBool());
    for (int row = 0; row <= cact::ChatHistory::MaxEntries; ++row) {
        QVERIFY(live.appendOriginal({{}, QStringLiteral("Synthetic world arrival"), World, MessageKind::Chat, Server}));
    }
    QCOMPARE(live.rowCount(), 2 * cact::ChatHistory::MaxEntries);
    QCOMPARE(preferences->rowCount(), 100);
    QCOMPARE(preferences->index(0, 0).data(cact::ChatHistory::MessageRole).toString(), QStringLiteral("Guild 153"));
    QCOMPARE(preferences->index(99, 0).data(cact::ChatHistory::MessageRole).toString(), QStringLiteral("Guild after returning live"));
    QTRY_VERIFY(view->property("atYEnd").toBool());
    QTRY_COMPARE(window->flags().testFlag(Qt::WindowTransparentForInput), !manager.hasInputRegions());
}

void OverlayTest::translatesEarlierArchiveRowsAcrossOverlays()
{
    using enum cact::ChatChannel;
    using enum cact::MessageOrigin;
    using cact::MessageKind;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    cact::ChatLog log(profile.path(), true);
    QVERIFY(log.isOpen());
    const auto original = QStringLiteral("북쪽 입구에서 깃발 두 개를 들고 기다려 주세요.");
    const auto translated = QStringLiteral("北口で旗を2本持って待っていてください。");
    const auto partyOriginal = QStringLiteral("請在東門集合。");
    const auto partyTranslated = QStringLiteral("東門に集合してください。");
    const auto worldOriginal = QStringLiteral("還有人要去南門嗎？");
    const auto worldTranslated = QStringLiteral("ほかに南門へ行く人はいますか？");
    const auto today = QDate::currentDate();
    const auto earlier = QDateTime(today.addDays(-1), QTime(12, 0));
    const auto entry = log.append({{}, original, World, MessageKind::Chat, Server}, {}, earlier);
    QVERIFY(entry.id > 0);
    QVERIFY(log.append({{}, QStringLiteral("합성 길드 모임입니다."), Guild, MessageKind::Chat, Server}, {}, earlier).id > 0);
    QVERIFY(log.append({{}, partyOriginal, Party, MessageKind::Chat, Server}, {}, earlier).id > 0);
    QVERIFY(log.append({{}, worldOriginal, World, MessageKind::Chat, Server}, {}, earlier).id > 0);
    for (int row = 0; row < cact::ChatHistory::MaxEntries + 5; ++row) {
        QVERIFY(log.append({{}, QStringLiteral("Synthetic chat %1").arg(row), World, MessageKind::Chat, Server},
                           QStringLiteral("合成チャット %1").arg(row), QDateTime(today, QTime(11, 0))).id > 0);
    }

    cact::ChatHistory live;
    live.restoreChatLog(log);
    ControlledTranslationBackend backend;
    cact::ChatTranslation translation(live, backend);
    QQmlEngine engine;
    cact::OverlayManager windows(engine, live);
    connect(&windows, &cact::OverlayManager::archiveRowsChanged, &translation, [&] {
        translation.retryViewedChat(windows.viewedArchiveRows());
    });
    auto *first = windows.openWindow();
    auto *second = windows.openWindow();
    QVERIFY(first && second);
    auto *firstPreferences = first->findChild<cact::OverlayPreferences *>();
    auto *secondPreferences = second->findChild<cact::OverlayPreferences *>();
    QVERIFY(firstPreferences && secondPreferences);
    for (const auto *window : {first, second}) {
        auto *preferences = window->findChild<cact::OverlayPreferences *>();
        preferences->setChannelVisible(static_cast<int>(World), true);
        preferences->setChannelVisible(static_cast<int>(Guild), true);
        preferences->setHistoryMode(true);
    }
    QCOMPARE(firstPreferences->rowCount(), cact::ChatHistory::MaxEntries);
    QVERIFY(windows.loadAdjacentHistory(first, true) >= 0);
    QVERIFY(windows.loadAdjacentHistory(second, true) >= 0);
    const auto firstRow = firstPreferences->index(0, 0);
    const auto secondRow = secondPreferences->index(0, 0);
    QCOMPARE(firstRow.data(cact::ChatHistory::MessageRole).toString(), original);
    QCOMPARE(secondRow.data(cact::ChatHistory::MessageRole).toString(), original);
    const QSignalSpy firstReset(firstPreferences, &QAbstractItemModel::modelReset);
    QTRY_COMPARE(backend.jobs.size(), 1);
    QCOMPARE(backend.jobs.first().request.text, worldOriginal);
    QCOMPARE(backend.jobs.first().request.source, cact::TranslationLanguage::Chinese);
    backend.complete(0, worldTranslated, true);
    QCOMPARE(firstPreferences->index(3, 0).data(cact::ChatHistory::TranslationRole).toString(), worldTranslated);
    QCOMPARE(secondPreferences->index(3, 0).data(cact::ChatHistory::TranslationRole).toString(), worldTranslated);
    QTRY_COMPARE(backend.jobs.size(), 2);
    QCOMPARE(backend.jobs.last().request.text, partyOriginal);
    QCOMPARE(backend.jobs.last().request.source, cact::TranslationLanguage::Chinese);
    backend.complete(1, partyTranslated, true);
    QCOMPARE(firstPreferences->index(2, 0).data(cact::ChatHistory::TranslationRole).toString(), partyTranslated);
    QCOMPARE(secondPreferences->index(2, 0).data(cact::ChatHistory::TranslationRole).toString(), partyTranslated);
    QTRY_COMPARE(backend.jobs.size(), 3);
    QCOMPARE(backend.jobs.last().request.text, original);
    backend.complete(2, QStringLiteral("No Japanese translation"), true);
    QTRY_COMPARE(backend.jobs.size(), 4);
    QCOMPARE(backend.jobs.last().request.kind, cact::TranslationRequest::Kind::KoreanChatRetry);
    backend.complete(3, translated, true);
    QCOMPARE(firstRow.data(cact::ChatHistory::TranslationRole).toString(), translated);
    QCOMPARE(secondRow.data(cact::ChatHistory::TranslationRole).toString(), translated);
    QVERIFY(firstPreferences->index(1, 0).data(cact::ChatHistory::TranslationRole).toString().isEmpty());
    QCOMPARE(firstReset.size(), 0);
    const auto stored = log.page({today, 1}, cact::ChatLog::Direction::Older, 5, ~quint32{0});
    QCOMPARE(stored.size(), 4);
    QVERIFY(stored.first().location == entry);
    QCOMPARE(stored.first().translation, translated);
    QVERIFY(stored.at(1).translation.isEmpty());
    QCOMPARE(stored.at(2).translation, partyTranslated);
    QCOMPARE(stored.last().translation, worldTranslated);
    QCOMPARE(live.rowCount(), cact::ChatHistory::MaxEntries + 2);
}

void OverlayTest::showsAndScrollsSyntheticChat()
{
    SyntheticReception demo;
    auto &history = demo.history;
    QList<QQmlError> warnings;
    QQmlEngine engine;
    connect(&engine, &QQmlEngine::warnings, this,
            [&warnings](const QList<QQmlError> &errors) { warnings.append(errors); });

    QVERIFY(cact::replaySyntheticChat(demo.translation));
    cact::OverlayManager manager(engine, history);
    auto *window = manager.openWindow();
    QVERIFY(window);
    QTRY_VERIFY(window->isExposed());
    QVERIFY(window->flags().testFlag(Qt::WindowStaysOnTopHint));
    QVERIFY(window->flags().testFlag(Qt::FramelessWindowHint));
    QCOMPARE(window->flags().testFlag(Qt::WindowTransparentForInput), !manager.hasInputRegions());
    QVERIFY(window->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
    QCOMPARE(window->color().alpha(), 0);

    auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(view);
    QCOMPARE(view->property("count").toInt(), 36);
    const auto first = history.index(0, 0);
    QCOMPARE(history.data(first, cact::ChatHistory::SenderRole).toString(), QStringLiteral("Synthetic EN 1"));
    QCOMPARE(history.data(first, cact::ChatHistory::MessageRole).toString(),
             QStringLiteral("The group is ready to leave at the next bell."));
    QTRY_COMPARE(history.data(first, cact::ChatHistory::TranslationRole).toString(),
                 QStringLiteral("次の鐘が鳴ったら出発できます。"));
    QTRY_COMPARE(history.index(1, 0).data(cact::ChatHistory::TranslationRole).toString(),
                 QStringLiteral("準備ができたら広場で会いましょう。"));
    QCOMPARE(history.data(first, cact::ChatHistory::OriginRole).toInt(),
             static_cast<int>(cact::MessageOrigin::Synthetic));

    QTRY_VERIFY(view->property("contentHeight").toReal() > view->height());
    QTRY_VERIFY(view->property("atYEnd").toBool());
    auto *settings = directWindows(*window).first();
    QCOMPARE(settings->visibility(), QWindow::Minimized);
    QVERIFY(!settings->transientParent());
    showSettings(manager, window, settings);
    auto *edit = settings->findChild<QQuickItem *>(QStringLiteral("editOverlay"));
    QVERIFY(edit);
    click(*settings, *edit);
    QTRY_VERIFY(!window->flags().testFlag(Qt::WindowTransparentForInput));
    QVERIFY(window->flags().testFlag(Qt::FramelessWindowHint));
    wheel(*window, *view, 120);
    QTRY_VERIFY_WITH_TIMEOUT(!view->property("atYEnd").toBool(), 2000);

    QVERIFY(QMetaObject::invokeMethod(view, "positionViewAtBeginning"));
    QTRY_VERIFY(view->property("atYBeginning").toBool());
    auto *scrollBar = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryScrollBar"));
    QVERIFY(scrollBar);
    QTRY_VERIFY(scrollBar->width() > 0 && scrollBar->height() > 0);
    const QPointF trackPoint(scrollBar->width() / 2, scrollBar->height() * 0.75);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, scrollBar->mapToScene(trackPoint).toPoint());
    QTRY_VERIFY_WITH_TIMEOUT(!view->property("atYBeginning").toBool(), 2000);

    const auto oldWidth = view->width();
    window->resize(330, 280);
    QTRY_COMPARE(window->size(), QSize(330, 280));
    QTRY_VERIFY(view->width() < oldWidth);

    if (QGuiApplication::platformName() == QStringLiteral("offscreen")) {
        window->setPosition({27, 35});
        QCOMPARE(window->position(), QPoint(27, 35));
    }
    QVERIFY2(warnings.isEmpty(), qPrintable(warnings.isEmpty() ? QString() : warnings.first().toString()));
}

void OverlayTest::sharesHistoryWithIndependentWindows()
{
    SyntheticReception demo;
    auto &history = demo.history;
    QVERIFY(cact::replaySyntheticChat(demo.translation));
    const int initialCount = history.rowCount();
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);
    auto *first = manager.openWindow();
    QVERIFY(first);
    QTRY_VERIFY(first->isExposed());
    auto *settings = directWindows(*first).first();
    showSettings(manager, first, settings);
    auto *button = settings->findChild<QQuickItem *>(QStringLiteral("openOverlayWindow"));
    QVERIFY(button);
    click(*settings, *button);

    const auto windows = directWindows(manager);
    QCOMPARE(windows.size(), 2);
    auto *second = windows.first() == first ? windows.last() : windows.first();
    QTRY_VERIFY(second->isExposed());

    const auto viewName = QStringLiteral("chatHistoryView");
    auto *firstView = first->findChild<QQuickItem *>(viewName);
    auto *secondView = second->findChild<QQuickItem *>(viewName);
    QVERIFY(firstView);
    QVERIFY(secondView);
    auto *firstModel = first->findChild<cact::OverlayPreferences *>();
    const auto *secondModel = second->findChild<cact::OverlayPreferences *>();
    QVERIFY(firstModel);
    QVERIFY(secondModel);
    QVERIFY(firstModel != secondModel);
    QCOMPARE(firstModel->sourceModel(), &history);
    QCOMPARE(secondModel->sourceModel(), &history);
    QCOMPARE(firstView->property("model").value<QObject *>(), firstModel);
    QCOMPARE(secondView->property("model").value<QObject *>(), secondModel);
    QCOMPARE(history.rowCount(), initialCount);

    const QString repeated = QStringLiteral("Synthetic identical content");
    QVERIFY(history.append({QStringLiteral("Synthetic sender"), repeated}, {}));
    QVERIFY(history.append({QStringLiteral("Synthetic sender"), repeated}, {}));
    QTRY_COMPARE(firstView->property("count").toInt(), initialCount + 2);
    QTRY_COMPARE(secondView->property("count").toInt(), initialCount + 2);

    QTRY_VERIFY(firstView->property("atYEnd").toBool());
    QTRY_VERIFY(secondView->property("atYEnd").toBool());
    firstModel->setEditing(true);
    wheel(*first, *firstView, 120);
    QTRY_VERIFY(!firstView->property("atYEnd").toBool());
    QVERIFY(secondView->property("atYEnd").toBool());

    const auto secondSize = second->size();
    first->resize(355, 300);
    QTRY_COMPARE(first->size(), QSize(355, 300));
    QCOMPARE(second->size(), secondSize);

    const QPointer<QQuickWindow> closed(first);
    QVERIFY(first->close());
    QTRY_VERIFY(closed.isNull());
    QVERIFY(second->isVisible());
    QCOMPARE(secondView->property("count").toInt(), initialCount + 2);

    auto *third = manager.openWindow();
    QVERIFY(third);
    QTRY_VERIFY(third->isExposed());
    const auto *thirdView = third->findChild<QQuickItem *>(viewName);
    QVERIFY(thirdView);
    QTRY_COMPARE(thirdView->property("count").toInt(), initialCount + 2);
    QTRY_VERIFY(thirdView->property("atYEnd").toBool());
    QCOMPARE(history.rowCount(), initialCount + 2);
}

void OverlayTest::appliesChannelPreferencesIndependently()
{
    using cact::ChatChannel;
    using cact::MessageKind;
    cact::ChatHistory history;
    QVERIFY(history.append({QStringLiteral("Synthetic"), QStringLiteral("Message"),
                            ChatChannel::Guild, MessageKind::Chat}, {}));
    QVERIFY(history.append({QStringLiteral("Synthetic"), QStringLiteral("Notification"),
                            ChatChannel::Guild, MessageKind::Notification}, {}));
    QVERIFY(history.append({QStringLiteral("Synthetic"), QStringLiteral("Unknown")}, {}));

    cact::OverlayPreferences first(cact::OverlaySettings{});
    cact::OverlayPreferences second(cact::OverlaySettings{});
    first.setSourceModel(&history);
    second.setSourceModel(&history);
    const QAbstractItemModelTester tester(&first, QAbstractItemModelTester::FailureReportingMode::QtTest);
    const std::array expectedColors{
        QColor("#888888"), QColor("#eeeeee"), QColor("#c83b40"), QColor("#ffcc33"),
        QColor("#5299cb"), QColor("#65dc65"), QColor("#eeeeee"), QColor("#eeeeee"),
        QColor("#eeeeee"), QColor("#ffef35"), QColor("#eeeeee"),
    };
    const auto channels = first.channels();
    QCOMPARE(channels.size(), static_cast<qsizetype>(expectedColors.size()));
    for (int index = 0; index < channels.size(); ++index) {
        QCOMPARE(channels.at(index).toMap().value(QStringLiteral("color")).value<QColor>(),
                 expectedColors[index]);
    }
    const int guild = static_cast<int>(ChatChannel::Guild);
    first.setChannelColor(guild, QColor("#abcdef"));
    first.setChannelVisible(static_cast<int>(ChatChannel::Unknown), false);
    second.setChannelVisible(guild, false);
    QCOMPARE(history.rowCount(), 3);
    QCOMPARE(first.rowCount(), 2);
    QCOMPARE(second.rowCount(), 1);
    QCOMPARE(first.settings().colors[guild], QColor("#abcdef"));
    QCOMPARE(second.settings().colors[guild], QColor("#65dc65"));
    QCOMPARE(first.index(0, 0).data(cact::ChatHistory::ChannelRole).toInt(), guild);
    QCOMPARE(first.index(1, 0).data(cact::ChatHistory::ChannelRole).toInt(), guild);
    QCOMPARE(first.index(0, 0).data(cact::ChatHistory::KindRole).toInt(), static_cast<int>(MessageKind::Chat));
    QCOMPARE(first.index(1, 0).data(cact::ChatHistory::KindRole).toInt(),
             static_cast<int>(MessageKind::Notification));
    QCOMPARE(second.index(0, 0).data(cact::ChatHistory::ChannelRole).toInt(),
             static_cast<int>(ChatChannel::Unknown));
}

void OverlayTest::followsNewMessagesUnlessBrowsingHistory()
{
    SyntheticReception demo;
    auto &history = demo.history;
    QVERIFY(cact::replaySyntheticChat(demo.translation));
    const int before = history.rowCount();
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);
    bool appended = false;
    connect(&manager, &cact::OverlayManager::sampleRequested, this,
            [&demo, &appended] { appended = cact::appendSyntheticSample(demo.translation, 0); });
    auto *first = manager.openWindow();
    auto *second = manager.openWindow();
    QVERIFY(first);
    QVERIFY(second);
    QTRY_VERIFY(first->isExposed());
    QTRY_VERIFY(second->isExposed());
    auto *left = first->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    auto *right = second->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(left);
    QVERIFY(right);
    QTRY_VERIFY(!history.index(before - 1, 0).data(cact::ChatHistory::TranslationPendingRole).toBool());
    QTRY_VERIFY(left->property("atYEnd").toBool());
    QTRY_VERIFY(right->property("atYEnd").toBool());
    auto *preferences = first->findChild<cact::OverlayPreferences *>();
    QVERIFY(preferences);
    auto *settings = directWindows(*first).first();
    showSettings(manager, first, settings);
    preferences->setEditing(true);
    const auto tailPosition = right->property("contentY").toReal();
    wheel(*first, *left, 120);
    QTRY_VERIFY(left->property("browsingHistory").toBool());
    const auto readingPosition = left->property("contentY").toReal();

    auto *sample = settings->findChild<QQuickItem *>(QStringLiteral("appendSyntheticSample"));
    QVERIFY(sample);
    click(*settings, *sample);
    QVERIFY(appended);
    QCOMPARE(history.rowCount(), before + 1);
    QTRY_COMPARE(left->property("count").toInt(), before + 1);
    QTRY_COMPARE(right->property("count").toInt(), before + 1);
    QTRY_VERIFY(right->property("atYEnd").toBool());
    QTRY_VERIFY(right->property("contentY").toReal() > tailPosition);
    QVERIFY(!left->property("atYEnd").toBool());
    QCOMPARE(left->property("contentY").toReal(), readingPosition);

    auto *latest = first->findChild<QQuickItem *>(QStringLiteral("jumpToLatest"));
    QVERIFY(latest);
    click(*first, *latest);
    QTRY_VERIFY(left->property("atYEnd").toBool());
    QVERIFY(!left->property("browsingHistory").toBool());

    // Scrolling back down in the live model also resumes follow.
    wheel(*first, *left, 120);
    QTRY_VERIFY(left->property("browsingHistory").toBool());
    wheel(*first, *left, -1200);
    QTRY_VERIFY(left->property("atYEnd").toBool());
    QTRY_VERIFY(!left->property("browsingHistory").toBool());
    QVERIFY(cact::appendSyntheticSample(demo.translation, 1));
    QTRY_VERIFY(left->property("atYEnd").toBool());

    preferences->setAutoFollow(false);
    QVERIFY(cact::appendSyntheticSample(demo.translation, 1));
    QTRY_VERIFY(!left->property("atYEnd").toBool());
    QTRY_VERIFY(right->property("atYEnd").toBool());
    preferences->setAutoFollow(true);
    QTRY_VERIFY(left->property("atYEnd").toBool());

    for (int row = 0; row < cact::ChatHistory::MaxEntries; ++row) {
        QVERIFY(cact::appendSyntheticSample(demo.translation, 2));
    }
    const int atCapacity = history.rowCount();
    const QPersistentModelIndex oldest(history.index(atCapacity - cact::ChatHistory::MaxEntries, 0));
    QTRY_VERIFY(left->property("atYEnd").toBool());
    QTRY_VERIFY(right->property("atYEnd").toBool());
    wheel(*first, *left, 120);
    QVERIFY(cact::appendSyntheticSample(demo.translation, 2));
    QCOMPARE(history.rowCount(), atCapacity);
    QVERIFY(!oldest.isValid());
    QTRY_VERIFY(right->property("atYEnd").toBool());
    QVERIFY(!left->property("atYEnd").toBool());
    QVERIFY(left->property("browsingHistory").toBool());
}

void OverlayTest::followsGuildChatInNormalDisplayAtCapacity()
{
    using cact::ChatChannel;
    using cact::ChatHistory;
    using cact::MessageKind;
    using cact::MessageOrigin;
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    cact::ChatLog log(profile.filePath(QStringLiteral("chat-history")), true);
    QVERIFY(log.isOpen());
    const auto guildChat = [](QString body) {
        return cact::ChatEvent{QStringLiteral("Synthetic"), std::move(body), ChatChannel::Guild,
                               MessageKind::Chat, MessageOrigin::Server};
    };
    for (int i = 0; i < ChatHistory::MaxEntries; ++i) {
        QVERIFY(log.append(guildChat(QStringLiteral("合成のギルドチャット %1").arg(i)), {}).id > 0);
    }

    cact::OverlaySettings settings;
    settings.visibleChannels = quint32{1} << static_cast<int>(ChatChannel::Guild);
    settings.showOriginal = false;
    settings.geometry.setSize(QSize(381, 419));
    const auto settingsPath = profile.filePath(QStringLiteral("overlays.json"));
    QVERIFY(cact::writeOverlaySettings(settingsPath, {settings}));
    ChatHistory live;
    live.restoreChatLog(log);
    QQmlEngine engine;
    cact::OverlayManager manager(engine, live, settingsPath);
    QVERIFY(manager.restoreWindows());
    const auto windows = directWindows(manager);
    QCOMPARE(windows.size(), 1);
    auto *window = windows.first();
    auto *preferences = window->findChild<cact::OverlayPreferences *>();
    auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(preferences && view);
    QTRY_VERIFY(window->isExposed());
    QTRY_COMPARE(view->property("count").toInt(), ChatHistory::MaxEntries);

    const auto tailIsVisible = [&](const QString &message) {
        QQuickItem *item = nullptr;
        if (!QMetaObject::invokeMethod(view, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, item),
                                      Q_ARG(int, ChatHistory::MaxEntries - 1)) || !item) {
            return false;
        }
        const auto *text = item->findChild<QQuickItem *>(QStringLiteral("primaryChatText"));
        const auto top = item->mapToItem(view, QPointF(0, 0)).y();
        return text && text->property("text").toString() == message &&
               top >= -1 && top + item->height() <= view->height() + 1;
    };
    const auto restoredTail = QStringLiteral("合成のギルドチャット %1").arg(ChatHistory::MaxEntries - 1);
    QTRY_VERIFY(tailIsVisible(restoredTail));
    const auto first = QStringLiteral("こんばんは。よろしくお願いします。");
    QVERIFY(live.appendOriginal(guildChat(first)));
    QCOMPARE(preferences->rowCount(), ChatHistory::MaxEntries);
    QTRY_VERIFY_WITH_TIMEOUT(tailIsVisible(first), 1000);

    preferences->setEditing(true);
    wheel(*window, *view, 120);
    QTRY_VERIFY(view->property("browsingHistory").toBool());
    QTRY_VERIFY(!tailIsVisible(first));
    preferences->setEditing(false);
    const auto second = QStringLiteral("案内ありがとうございます。");
    QVERIFY(live.appendOriginal(guildChat(second)));
    QCOMPARE(preferences->rowCount(), ChatHistory::MaxEntries);
    QTRY_VERIFY_WITH_TIMEOUT(tailIsVisible(second), 1000);
}

void OverlayTest::sharesTranslationAcrossWindows()
{
    cact::ChatHistory history;
    ControlledTranslationBackend backend;
    cact::ChatTranslation translation(history, backend);
    const cact::ChatEvent event{QStringLiteral("Synthetic sender"), QStringLiteral("Synthetic text")};
    QVERIFY(translation.append(event, cact::TranslationLanguage::English));
    QVERIFY(translation.append(event, cact::TranslationLanguage::English));
    QCOMPARE(backend.jobs.size(), 2);
    QVERIFY(backend.jobs.at(0).id != backend.jobs.at(1).id);
    QCOMPARE(backend.jobs.at(0).request.text, event.message);
    QCOMPARE(backend.jobs.at(1).request.target, cact::TranslationLanguage::Japanese);

    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);
    auto *first = manager.openWindow();
    auto *second = manager.openWindow();
    QVERIFY(first);
    QVERIFY(second);
    QTRY_VERIFY(first->isExposed());
    QTRY_VERIFY(second->isExposed());
    auto *left = first->findChild<cact::OverlayPreferences *>();
    auto *right = second->findChild<cact::OverlayPreferences *>();
    QVERIFY(left);
    QVERIFY(right);
    QCOMPARE(backend.jobs.size(), 2);
    QVERIFY(left->index(0, 0).data(cact::ChatHistory::TranslationPendingRole).toBool());
    QVERIFY(right->index(0, 0).data(cact::ChatHistory::TranslationPendingRole).toBool());

    const QString translated = QStringLiteral("合成の訳文");
    backend.complete(1, translated, true);
    backend.complete(0, {}, false);
    backend.complete(1, QStringLiteral("Duplicate result"), true);
    QVERIFY(left->index(0, 0).data(cact::ChatHistory::TranslationFailedRole).toBool());
    QVERIFY(right->index(0, 0).data(cact::ChatHistory::TranslationFailedRole).toBool());
    QCOMPARE(right->index(0, 0).data(cact::ChatHistory::MessageRole).toString(), event.message);
    QCOMPARE(left->index(1, 0).data(cact::ChatHistory::TranslationRole).toString(), translated);
    QCOMPARE(right->index(1, 0).data(cact::ChatHistory::TranslationRole).toString(), translated);
    QVERIFY(!right->index(1, 0).data(cact::ChatHistory::TranslationPendingRole).toBool());

    auto *third = manager.openWindow();
    QVERIFY(third);
    QTRY_VERIFY(third->isExposed());
    QCOMPARE(backend.jobs.size(), 2);
}

void OverlayTest::queuesOnlyCompleteSyntheticMessagesAcrossReconnect()
{
    cact::ChatHistory history;
    ControlledTranslationBackend backend;
    cact::ChatTranslation translation(history, backend);
    cact::ChatStream stream;
    QList<cact::ReceiveIssue> issues;
    const cact::ChatStream::IssueSink onIssue = [&](cact::ReceiveIssue issue) { issues.append(issue); };
    const cact::StreamDecoder::EventSink onEvent = [&](cact::ChatEvent event) {
        QVERIFY(translation.append(std::move(event), cact::TranslationLanguage::English));
    };
    const auto frame = cact::fixture::chatFrame("Synthetic sender", "Wait outside the workshop.");
    const QByteArrayView bytes(frame);
    constexpr cact::ConnectionId oldConnection = 1;
    constexpr cact::ConnectionId newConnection = 2;
    constexpr quint32 firstSequence = 100;
    constexpr cact::TcpReassembler::TimePoint now{};
    const auto feed = [&](cact::ConnectionId connection, quint32 offset, QByteArrayView data) {
        stream.feed({connection, firstSequence + offset, data}, now, onEvent, onIssue);
    };

    stream.start(oldConnection, firstSequence, now);
    feed(oldConnection, 0, bytes.first(3));
    feed(oldConnection, 4, bytes.sliced(4));
    stream.finish(oldConnection, onIssue);
    QCOMPARE(history.rowCount(), 0);
    QVERIFY(backend.jobs.isEmpty());

    stream.start(newConnection, firstSequence, now);
    feed(newConnection, 3, bytes.sliced(3));
    feed(oldConnection, 3, bytes.sliced(3));
    feed(newConnection, 3, bytes.sliced(3));
    QVERIFY(backend.jobs.isEmpty());
    feed(newConnection, 0, bytes.first(3));
    feed(newConnection, 0, bytes);
    QCOMPARE(history.rowCount(), 1);
    QCOMPARE(backend.jobs.size(), 1);

    feed(newConnection, static_cast<quint32>(bytes.size()), bytes);
    stream.finish(newConnection, onIssue);
    QCOMPARE(history.rowCount(), 2);
    QCOMPARE(backend.jobs.size(), 2);
    QVERIFY(backend.jobs.at(0).id != backend.jobs.at(1).id);
    QCOMPARE(backend.jobs.at(0).request.text, QStringLiteral("Wait outside the workshop."));
    QCOMPARE(backend.jobs.at(1).request.text, backend.jobs.at(0).request.text);
    const auto origin = history.index(0, 0).data(cact::ChatHistory::OriginRole).toInt();
    QCOMPARE(origin, static_cast<int>(cact::MessageOrigin::Unverified));
    const QList<cact::ReceiveIssue> expectedIssues{
        cact::TcpIssue::MissingBytes, cact::DecodeIssue::TruncatedFrame, cact::TcpIssue::WrongConnection};
    QCOMPARE(issues, expectedIssues);
}

void OverlayTest::displaysPipeChatInSharedHistory()
{
    cact::ChatHistory history;
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto configHome = qEnvironmentVariable("CACT_TEST_CONFIG_HOME", directory.path());
    const auto path = configHome + QStringLiteral("/CACT/overlays.json");
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history, path, false);
    const auto windows = {manager.openWindow(), manager.openWindow()};
    for (auto *window : windows) {
        QVERIFY(window);
        QTRY_VERIFY(window->isExposed());
        auto *preferences = window->findChild<cact::OverlayPreferences *>();
        QVERIFY(preferences);
        preferences->setShowOriginal(false);
        auto *sample = directWindows(*window).first()->findChild<QQuickItem *>(QStringLiteral("appendSyntheticSample"));
        QVERIFY(sample);
        QVERIFY(!sample->isVisible());
    }
    QSignalSpy requested(&manager, &cact::OverlayManager::sampleRequested);
    manager.addSample();
    QCOMPARE(requested.size(), 0);

    int descriptors[2];
    QCOMPARE(::pipe(descriptors), 0);
    const auto closeDescriptors = qScopeGuard([&descriptors] {
        for (const int fd : descriptors) {
            if (fd >= 0) {
                ::close(fd);
            }
        }
    });
    cact::ReceivePipe input([&history](cact::ChatEvent event) {
        QVERIFY(history.appendOriginal(std::move(event)));
    });
    QVERIFY(!input.start(descriptors[1]));
    QVERIFY(input.start(descriptors[0]));
    const int reader = std::exchange(descriptors[0], -1);
    QVERIFY(::fcntl(reader, F_GETFL) & O_NONBLOCK);
    QVERIFY(::fcntl(reader, F_GETFD) & FD_CLOEXEC);

    const QByteArray message("<b>CACT_SYNTHETIC_PRIVATE_PIPE</b>");
    const auto frame = cact::fixture::chatFrame("Synthetic pipe sender", message);
    const auto data = receiveRecord(ReceiveRecord::Segment, 1, 420, frame);
    const auto records = receiveRecord(ReceiveRecord::Start, 1, 420) + data + data +
        receiveRecord(ReceiveRecord::End, 1);
    QCOMPARE(::write(descriptors[1], records.constData(), static_cast<std::size_t>(records.size())), records.size());
    QCOMPARE(::close(std::exchange(descriptors[1], -1)), 0);
    QTRY_COMPARE(::fcntl(reader, F_GETFD), -1);

    QCOMPARE(history.rowCount(), 1);
    const auto entry = history.index(0, 0);
    QCOMPARE(entry.data(cact::ChatHistory::OriginRole).toInt(), static_cast<int>(cact::MessageOrigin::Unverified));
    QVERIFY(entry.data(cact::ChatHistory::OriginalOnlyRole).toBool());
    QVERIFY(!entry.data(cact::ChatHistory::TranslationPendingRole).toBool());
    QVERIFY(!entry.data(cact::ChatHistory::TranslationFailedRole).toBool());
    QVERIFY(entry.data(cact::ChatHistory::TranslationRole).toString().isEmpty());
    for (auto *window : windows) {
        auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
        QVERIFY(view);
        QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>());
        auto *item = view->property("currentItem").value<QQuickItem *>();
        auto *original = item->findChild<QQuickItem *>(QStringLiteral("primaryChatText"));
        auto *channel = item->findChild<QQuickItem *>(QStringLiteral("chatChannelText"));
        auto *sender = item->findChild<QQuickItem *>(QStringLiteral("chatSenderText"));
        QVERIFY(original);
        QVERIFY(channel);
        QVERIFY(sender);
        QVERIFY(original->isVisible());
        QCOMPARE(original->property("textFormat").toInt(), static_cast<int>(Qt::PlainText));
        QCOMPARE(original->property("text").toString(), QString::fromUtf8(message));
        QCOMPARE(channel->property("text").toString(), QStringLiteral("[未識別]"));
        QCOMPARE(sender->property("text").toString(), QStringLiteral("[Synthetic pipe sender]"));
        auto *translated = item->findChild<QQuickItem *>(QStringLiteral("translatedChatText"));
        QVERIFY(translated);
        QVERIFY(!translated->isVisible());
    }

    manager.saveSettings();
    QFile settings(path);
    QVERIFY(settings.open(QIODevice::ReadOnly));
    QVERIFY(!settings.readAll().contains("CACT_SYNTHETIC_PRIVATE_"));
}

static void addDirectChatRows()
{
    using namespace cact::fixture;
    QTest::addColumn<QByteArray>("ordinary");
    QTest::addColumn<QByteArray>("personal");
    QTest::addColumn<QString>("whisperName");
    QTest::addColumn<QString>("miniName");
    QTest::newRow("incoming")
        << incomingWhisperFrame("DemoA", "Wait at the west gate.")
        << incomingWhisperFrame("テストネコ", "Meet us by the bridge./Mini")
        << QStringLiteral("DemoA") << QStringLiteral("テストネコ");
    QTest::newRow("sent-echo")
        << sentWhisperFrame("DemoA", "Wait at the west gate.")
        << sentWhisperFrame("テストネコ", "Meet us by the bridge. /Mini")
        << QStringLiteral("自分 → DemoA") << QStringLiteral("自分 → テストネコ");
}

void OverlayTest::separatesMiniChatTranslationAndHistory_data()
{
    addDirectChatRows();
}

void OverlayTest::separatesMiniChatTranslationAndHistory()
{
    using namespace cact;
    QFETCH(QByteArray, ordinary);
    QFETCH(QByteArray, personal);
    QFETCH(QString, whisperName);
    QFETCH(QString, miniName);
    constexpr auto mini = 1u << static_cast<int>(ChatChannel::Private);
    constexpr auto whisper = 1u << static_cast<int>(ChatChannel::Whisper);
    const auto pair = ordinary + personal;
    for (bool save : {false, true}) {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        ChatLog log(directory.path(), save);
        QVERIFY(log.isOpen());
        ChatHistory history;
        history.restoreChatLog(log);
        ControlledTranslationBackend backend;
        ChatTranslation translation(history, backend);
        ReceivePipe input([&](ChatEvent event) {
            const bool isMini = history.rowCount() % 2 == 1;
            QCOMPARE(event.channel, isMini ? ChatChannel::Private : ChatChannel::Whisper);
            QCOMPARE(event.sender, isMini ? miniName : whisperName);
            QCOMPARE(event.isReceivedMiniChat(), isMini);
            QCOMPARE(event.origin, MessageOrigin::Server);
            QVERIFY(translation.appendReceivedChat(std::move(event)));
        }, ReceivePipe::Mode::PublicChatLines);
        QVERIFY(input.feedPublicChatLines(
            R"({"channel":"private","sender":"","message":"No source/Mini"})" "\n"
            R"({"channel":"private","sender":"","message":"Unmarked","source":"packet"})" "\n"
            R"({"channel":"private","sender":"","message":"Other","source":"packet","subtype":"other"})" "\n"
            R"({"channel":"private","sender":"","message":"Screen","source":"ocr","subtype":"mini"})" "\n"));
        QCOMPARE(history.rowCount(), 0);
        PacketChatStream stream(verifiedPacketChatProtocol());
        const auto receive = [&](QByteArrayView line) { QVERIFY(input.feedPublicChatLines(line)); };
        translation.setTranslationChannels(mini);
        stream.feed({1, pair, false, false, false}, {}, receive);
        QCOMPARE(history.rowCount(), 2);
        QCOMPARE(backend.jobs.size(), 1);
        QCOMPARE(backend.jobs.front().request.text, QStringLiteral("Meet us by the bridge."));
        backend.complete(0, QStringLiteral("橋で会おう。"), true);
        translation.setTranslationChannels(whisper);
        stream.feed({1u + quint32(pair.size()), pair, false, false, false}, {}, receive);
        QCOMPARE(history.rowCount(), 4);
        QCOMPARE(backend.jobs.size(), 2);
        QCOMPARE(backend.jobs.at(1).request.text, QStringLiteral("Wait at the west gate."));
        const auto stored = log.recent(10);
        QCOMPARE(stored.size(), save ? 4 : 0);
        for (int row = 0; row < 4; ++row) {
            const auto original = history.index(row, 0).data(ChatHistory::MessageRole).toString();
            QCOMPARE(original, backend.jobs.at(1 - row % 2).request.text);
            if (save) {
                QCOMPARE(stored.at(row).event.channel, row % 2 ? ChatChannel::Private : ChatChannel::Whisper);
                QCOMPARE(stored.at(row).event.sender, row % 2 ? miniName : whisperName);
                QCOMPARE(stored.at(row).event.message, original);
            }
        }
        const auto privateRows = log.page({}, ChatLog::Direction::Older, 10, mini);
        QCOMPARE(privateRows.size(), save ? 2 : 0);
        QCOMPARE(log.page({}, ChatLog::Direction::Older, 10, whisper).size(), save ? 2 : 0);
        if (save) {
            QCOMPARE(privateRows.front().translation, QStringLiteral("橋で会おう。"));
            QVERIFY(privateRows.front().event.isReceivedMiniChat());
        }
    }
}

void OverlayTest::displaysMiniChatOnlyOnSelectedOverlays_data()
{
    addDirectChatRows();
}

void OverlayTest::displaysMiniChatOnlyOnSelectedOverlays()
{
    using namespace cact;
    QFETCH(QByteArray, ordinary);
    QFETCH(QByteArray, personal);
    QFETCH(QString, whisperName);
    QFETCH(QString, miniName);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ChatHistory history;
    ControlledTranslationBackend backend;
    ChatTranslation translation(history, backend);
    QQmlEngine engine;
    const auto path = directory.filePath(QStringLiteral("overlays.json"));
    OverlayManager manager(engine, history, path, false);
    manager.bindTranslationFilters(translation);
    auto *a = manager.openWindow();
    auto *b = manager.openWindow();
    QVERIFY(a && b);
    auto *left = a->findChild<OverlayPreferences *>();
    auto *right = b->findChild<OverlayPreferences *>();
    auto *leftView = a->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    auto *rightView = b->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(left && right && leftView && rightView);
    constexpr int mini = static_cast<int>(ChatChannel::Private);
    constexpr int whisper = static_cast<int>(ChatChannel::Whisper);
    left->setShowOriginal(false);
    left->setChannelVisible(whisper, false);
    right->setChannelVisible(mini, false);
    ReceivePipe input([&](ChatEvent event) {
        QVERIFY(translation.appendReceivedChat(std::move(event)));
    }, ReceivePipe::Mode::PublicChatLines);
    PacketChatStream stream(verifiedPacketChatProtocol());
    const auto receive = [&](QByteArrayView line) { QVERIFY(input.feedPublicChatLines(line)); };
    const auto pair = ordinary + personal;
    stream.feed({1, pair, false, false, false}, {}, receive);
    QCOMPARE(backend.jobs.size(), 2);
    const auto expectOne = [](QQuickItem *view, const QString &label, const QString &sender, const QString &message) {
        QTRY_COMPARE(view->property("count").toInt(), 1);
        QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>());
        auto *row = view->property("currentItem").value<QQuickItem *>();
        auto *tag = row->findChild<QQuickItem *>(QStringLiteral("chatChannelText"));
        auto *body = row->findChild<QQuickItem *>(QStringLiteral("primaryChatText"));
        auto *name = row->findChild<QQuickItem *>(QStringLiteral("chatSenderText"));
        QVERIFY(tag && body && name);
        QTRY_VERIFY(tag->isVisible() && body->isVisible() && name->isVisible());
        QTRY_COMPARE(tag->property("text").toString(), label);
        QTRY_COMPARE(name->property("text").toString(), sender);
        QTRY_COMPARE(body->property("text").toString(), message);
    };
    QVERIFY(history.index(1, 0).data(ChatHistory::TranslationPendingRole).toBool());
    const auto leftName = QStringLiteral("[%1]").arg(miniName);
    const auto rightName = QStringLiteral("[%1]").arg(whisperName);
    expectOne(leftView, QStringLiteral("[個別]"), leftName, QStringLiteral("Meet us by the bridge."));
    expectOne(rightView, QStringLiteral("[ささやき]"), rightName, QStringLiteral("Wait at the west gate."));
    backend.complete(1, QStringLiteral("橋で会おう。"), true);
    expectOne(leftView, QStringLiteral("[個別]"), leftName, QStringLiteral("橋で会おう。"));
    expectOne(rightView, QStringLiteral("[ささやき]"), rightName, QStringLiteral("Wait at the west gate."));

    const auto dialogs = directWindows(*b);
    QCOMPARE(dialogs.size(), 1);
    auto *settings = dialogs.first();
    showSettings(manager, b, settings);
    auto *rows = settings->findChild<QQuickItem *>(QStringLiteral("channelRows"));
    QVERIFY(rows);
    QQuickItem *row = nullptr;
    QVERIFY(QMetaObject::invokeMethod(rows, "itemAt", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, mini)));
    QVERIFY(row);
    const auto controls = row->childItems();
    const auto box = std::ranges::find_if(controls, [](QQuickItem *item) {
        return item->property("text").toString() == QStringLiteral("個別チャット");
    });
    QVERIFY(box != controls.end());
    QCOMPARE((*box)->property("checked"), QVariant(false));
    click(*settings, **box);
    QTRY_COMPARE(rightView->property("count").toInt(), 2);
    const auto channelAt = [rightView](int index) {
        QQuickItem *item = nullptr;
        if (!QMetaObject::invokeMethod(rightView, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, item),
                                       Q_ARG(int, index)) || !item) {
            return QString{};
        }
        const auto *tag = item->findChild<QQuickItem *>(QStringLiteral("chatChannelText"));
        return tag ? tag->property("text").toString() : QString{};
    };
    QTRY_COMPARE(channelAt(0), QStringLiteral("[ささやき]"));
    QTRY_COMPARE(channelAt(1), QStringLiteral("[個別]"));
    manager.saveSettings();
    const auto saved = readOverlaySettings(path);
    QCOMPARE(saved.size(), 2);
    QVERIFY(saved.at(1).visibleChannels & (quint32{1} << mini));
    quint32 next = 1u + quint32(pair.size());
    stream.feed({next, personal, false, false, false}, {}, receive);
    QTRY_COMPARE(leftView->property("count").toInt(), 2);
    QTRY_COMPARE(rightView->property("count").toInt(), 3);
    QTRY_COMPARE(channelAt(2), QStringLiteral("[個別]"));
    QCOMPARE(backend.jobs.size(), 3); // One translation shared across both views.
    left->setChannelVisible(mini, false);
    right->setChannelVisible(mini, false);
    stream.feed({next + quint32(personal.size()), personal, false, false, false}, {}, receive);
    QTRY_COMPARE(leftView->property("count").toInt(), 0);
    QTRY_COMPARE(rightView->property("count").toInt(), 1);
    QCOMPARE(backend.jobs.size(), 3);
}

void OverlayTest::translatesVerifiedIncomingChat()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto configHome = qEnvironmentVariable("CACT_TEST_CONFIG_HOME", directory.path());
    const auto path = configHome + QStringLiteral("/CACT/overlays.json");
    cact::ChatHistory history;
    ControlledTranslationBackend backend;
    cact::ChatTranslation translation(history, backend);
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history, path, false);
    auto *first = manager.openWindow();
    auto *second = manager.openWindow();
    QVERIFY(first);
    QVERIFY(second);

    int descriptors[2];
    QCOMPARE(::pipe(descriptors), 0);
    const auto closeDescriptors = qScopeGuard([&descriptors] {
        for (const int fd : descriptors) {
            if (fd >= 0) {
                ::close(fd);
            }
        }
    });
    cact::ReceivePipe input([&translation](cact::ChatEvent event) {
        QVERIFY(translation.appendReceivedChat(std::move(event)));
    }, cact::ReceivePipe::Mode::PublicChatLines);
    QVERIFY(input.start(descriptors[0]));
    const int reader = std::exchange(descriptors[0], -1);
    const QByteArray prefix = R"({"channel":"normal","sender":"","message":"Bring)";
    QCOMPARE(::write(descriptors[1], prefix.constData(), prefix.size()), prefix.size());
    QCoreApplication::processEvents();
    QCOMPARE(history.rowCount(), 0);
    const QByteArray rows = " two flags.\"}\n"
        "{\"channel\":\"whisper\",\"sender\":\"\",\"message\":\"CACT_SYNTHETIC_PRIVATE_SCREEN\"}\n"
        "{\"channel\":\"unknown\",\"sender\":\"\",\"message\":\"Unknown\"}\n"
        "{\"channel\":\"normal\",\"sender\":\"\",\"message\":\"bad UTF-8 \xff\"}\n"
        "{\"channel\":\"normal\",\"sender\":\"\",\"message\":\"Bad \\u0001 body\"}\n"
        "{\"channel\":\"normal\",\"sender\":\"合成例\",\"message\":\"広場へ\"}\n"
        "{\"channel\":\"normal\",\"sender\":\"Synthetic\",\"message\":\"銀鈴広場에 깃발 두 개를 가져오세요.\"}\n";
    QCOMPARE(::write(descriptors[1], rows.constData(), rows.size()), rows.size());
    QTRY_COMPARE(history.rowCount(), 3);
    QCOMPARE(backend.jobs.size(), 2);
    QCOMPARE(backend.jobs.first().request.text, QStringLiteral("Bring two flags."));
    QCOMPARE(backend.jobs.first().request.source, cact::TranslationLanguage::English);
    QCOMPARE(backend.jobs.last().request.source, cact::TranslationLanguage::Korean);
    const auto firstRow = history.index(0, 0);
    QVERIFY(firstRow.data(cact::ChatHistory::SenderRole).toString().isEmpty());
    QCOMPARE(firstRow.data(cact::ChatHistory::ChannelRole).toInt(), static_cast<int>(cact::ChatChannel::Normal));
    QVERIFY(history.index(1, 0).data(cact::ChatHistory::OriginalOnlyRole).toBool());
    auto *secondPreferences = second->findChild<cact::OverlayPreferences *>();
    QVERIFY(secondPreferences);
    secondPreferences->setShowOriginal(false);
    auto *secondView = second->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(secondView);
    QTRY_COMPARE(secondView->property("count").toInt(), 3);
    QTRY_VERIFY(secondView->property("currentItem").value<QQuickItem *>());
    auto *pendingText = secondView->property("currentItem").value<QQuickItem *>()->findChild<QQuickItem *>(
        QStringLiteral("primaryChatText"));
    QVERIFY(pendingText);
    QVERIFY(firstRow.data(cact::ChatHistory::TranslationPendingRole).toBool());
    QCOMPARE(pendingText->property("text").toString(), QStringLiteral("Bring two flags."));
    secondPreferences->setShowOriginal(true);
    backend.complete(0, QStringLiteral("旗を2つ持ってきてください。"), true);
    backend.complete(1, QStringLiteral("No Japanese translation"), true);
    QCOMPARE(firstRow.data(cact::ChatHistory::TranslationRole).toString(), QStringLiteral("旗を2つ持ってきてください。"));
    QCOMPARE(backend.jobs.size(), 3);
    QCOMPARE(backend.jobs.last().request.kind, cact::TranslationRequest::Kind::KoreanChatRetry);
    QCOMPARE(backend.jobs.last().request.text, backend.jobs.at(1).request.text);
    QVERIFY(history.index(2, 0).data(cact::ChatHistory::TranslationPendingRole).toBool());
    backend.complete(2, QStringLiteral("No Japanese translation"), true);
    QVERIFY(history.index(2, 0).data(cact::ChatHistory::TranslationFailedRole).toBool());

    for (auto *window : {first, second}) {
        auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
        QVERIFY(view);
        QTRY_COMPARE(view->property("count").toInt(), 3);
        QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>());
        auto *item = view->property("currentItem").value<QQuickItem *>();
        auto *original = item->findChild<QQuickItem *>(QStringLiteral("primaryChatText"));
        auto *channel = item->findChild<QQuickItem *>(QStringLiteral("chatChannelText"));
        auto *sender = item->findChild<QQuickItem *>(QStringLiteral("chatSenderText"));
        auto *translated = item->findChild<QQuickItem *>(QStringLiteral("translatedChatText"));
        QVERIFY(original);
        QVERIFY(channel);
        QVERIFY(sender);
        QVERIFY(translated);
        QCOMPARE(channel->property("text").toString(), QStringLiteral("[一般]"));
        QCOMPARE(sender->property("text").toString(), QStringLiteral("[発言者不明]"));
        QCOMPARE(original->property("text").toString(), QStringLiteral("Bring two flags."));
        QTRY_VERIFY(channel->x() < sender->x() && sender->x() < original->x());
        QVERIFY(qAbs(channel->y() + channel->baselineOffset() - original->y() - original->baselineOffset()) <= 1);
        QVERIFY(qAbs(sender->y() + sender->baselineOffset() - original->y() - original->baselineOffset()) <= 1);
        QCOMPARE(original->property("font").value<QFont>().pixelSize(), 12);
        QCOMPARE(translated->property("font").value<QFont>().pixelSize(), 12);
        auto *background = item->findChild<QQuickItem *>(QStringLiteral("chatRowBackground"));
        QVERIFY(background);
        QVERIFY(!background->isVisible());
        QCOMPARE(translated->property("text").toString(), QStringLiteral("訳 · 旗を2つ持ってきてください。"));
    }

    auto *third = manager.openWindow();
    QVERIFY(third);
    auto *thirdPreferences = third->findChild<cact::OverlayPreferences *>();
    QVERIFY(thirdPreferences);
    const int guild = static_cast<int>(cact::ChatChannel::Guild);
    for (int channel = 0; channel < cact::OverlayChannelCount; ++channel) {
        thirdPreferences->setChannelVisible(channel, channel == guild);
    }
    thirdPreferences->setShowOriginal(false);
    auto *thirdView = third->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(thirdView);
    QTRY_COMPARE(thirdView->property("count").toInt(), 0);
    const QByteArray additional =
        "{\"channel\":\"world\",\"sender\":\"합성\",\"message\":\"The gate is open.\",\"source\":\"packet\"}\n"
        "{\"channel\":\"guild\",\"sender\":\"Synthetic\",\"message\":\"CACT_SYNTHETIC_PRIVATE_GUILD\"}\n"
        "{\"channel\":\"party\",\"sender\":\"Synthetic\",\"message\":\"CACT_SYNTHETIC_PRIVATE_PARTY\"}\n"
        "{\"channel\":\"whisper\",\"sender\":\"Synthetic\",\"message\":\"CACT_SYNTHETIC_PRIVATE_PACKET\",\"source\":\"packet\"}\n"
        "{\"channel\":\"shout\",\"sender\":\"Shout tester\",\"message\":\"Wait at the bridge.\"}\n"
        "{\"channel\":\"guild\",\"sender\":\"합성길드\",\"message\":\"CACT_SYNTHETIC_PRIVATE_GUILD_PACKET\",\"source\":\"packet\"}\n"
        "{\"channel\":\"party\",\"sender\":\"Synthetic\",\"message\":\"SET PARTY CMD ZONE:17 X:-48 Z:82 TYPE:4 NAME:Synthetic\",\"source\":\"packet\"}\n"
        "{\"channel\":\"party\",\"sender\":\"合成メンバー\",\"message\":\"SET PARTY CMD appeared again. CACT_SYNTHETIC_PRIVATE_PARTY_PACKET\",\"source\":\"packet\"}\n";
    QCOMPARE(::write(descriptors[1], additional.constData(), additional.size()), additional.size());
    QTRY_VERIFY(history.rowCount() >= 8);
    QCOMPARE(history.rowCount(), 8);
    QCOMPARE(backend.jobs.size(), 8);
    QCOMPARE(backend.jobs.at(3).request.text, QStringLiteral("The gate is open."));
    QCOMPARE(backend.jobs.at(5).request.text, QStringLiteral("Wait at the bridge."));
    QCOMPARE(backend.jobs.at(7).request.text, QStringLiteral("SET PARTY CMD appeared again. CACT_SYNTHETIC_PRIVATE_PARTY_PACKET"));
    QCOMPARE(backend.jobs.at(7).request.source, cact::TranslationLanguage::English);
    const auto partyRow = history.index(7, 0);
    QVERIFY(partyRow.data(cact::ChatHistory::TranslationPendingRole).toBool());
    const auto partyTranslation = QStringLiteral("合成のパーティーチャットの訳");
    backend.complete(4, QStringLiteral("ささやきの訳"), true);
    backend.complete(6, QStringLiteral("ギルドの訳"), true);
    backend.complete(7, partyTranslation, true);
    QCOMPARE(partyRow.data(cact::ChatHistory::TranslationRole).toString(), partyTranslation);
    QCOMPARE(history.index(3, 0).data(cact::ChatHistory::ChannelRole).toInt(),
             static_cast<int>(cact::ChatChannel::World));
    QCOMPARE(history.index(4, 0).data(cact::ChatHistory::ChannelRole).toInt(),
             static_cast<int>(cact::ChatChannel::Whisper));
    QCOMPARE(history.index(4, 0).data(cact::ChatHistory::TranslationRole).toString(), QStringLiteral("ささやきの訳"));
    QCOMPARE(history.index(4, 0).data(cact::ChatHistory::MessageRole).toString(),
             QStringLiteral("CACT_SYNTHETIC_PRIVATE_PACKET"));
    QCOMPARE(history.index(5, 0).data(cact::ChatHistory::ChannelRole).toInt(),
             static_cast<int>(cact::ChatChannel::Shout));
    QCOMPARE(history.index(3, 0).data(cact::ChatHistory::SenderRole).toString(), QStringLiteral("합성"));
    struct DisplayedChannel {
        cact::ChatChannel channel;
        int row;
        QString label;
        QString senderLabel;
        QString text;
        bool translated = false;
    };
    const DisplayedChannel displayedChannels[] = {
        {cact::ChatChannel::Guild, 6, QStringLiteral("[ギルド]"), QStringLiteral("[합성길드]"),
         QStringLiteral("ギルドの訳"), true},
        {cact::ChatChannel::Party, 7, QStringLiteral("[パーティー]"), QStringLiteral("[合成メンバー]"),
         partyTranslation, true},
        {cact::ChatChannel::Whisper, 4, QStringLiteral("[ささやき]"), QStringLiteral("[Synthetic]"),
         QStringLiteral("ささやきの訳"), true},
    };
    for (const auto &displayed : displayedChannels) {
        const auto row = history.index(displayed.row, 0);
        QCOMPARE(row.data(cact::ChatHistory::OriginalOnlyRole).toBool(), !displayed.translated);
        QCOMPARE(row.data(cact::ChatHistory::ChannelRole).toInt(), static_cast<int>(displayed.channel));
        for (int channel = 0; channel < cact::OverlayChannelCount; ++channel) {
            thirdPreferences->setChannelVisible(channel, channel == static_cast<int>(displayed.channel));
        }
        QTRY_COMPARE(thirdView->property("count").toInt(), 1);
        const auto currentChannelLabel = [thirdView] {
            const auto *entry = thirdView->property("currentItem").value<QQuickItem *>();
            const auto *label = entry ? entry->findChild<QQuickItem *>(QStringLiteral("chatChannelText")) : nullptr;
            return label ? label->property("text").toString() : QString{};
        };
        QTRY_COMPARE(currentChannelLabel(), displayed.label);
        auto *entry = thirdView->property("currentItem").value<QQuickItem *>();
        auto *sender = entry->findChild<QQuickItem *>(QStringLiteral("chatSenderText"));
        QVERIFY(sender);
        QCOMPARE(sender->property("text").toString(), displayed.senderLabel);
        auto *body = entry->findChild<QQuickItem *>(QStringLiteral("primaryChatText"));
        QVERIFY(body);
        QCOMPARE(body->property("text").toString(), displayed.text);
        QVERIFY(body->isVisible());
    }

    const QByteArray oversized(4097, ' ');
    QCOMPARE(::write(descriptors[1], oversized.constData(), oversized.size()), oversized.size());
    QTRY_COMPARE(::fcntl(reader, F_GETFD), -1);
    QCOMPARE(history.rowCount(), 8);
    manager.saveSettings();
    QFile settings(path);
    QVERIFY(settings.open(QIODevice::ReadOnly));
    const auto stored = settings.readAll();
    QVERIFY(!stored.contains("Bring two flags."));
    QVERIFY(!stored.contains("CACT_SYNTHETIC_PRIVATE_"));
    QVERIFY(!stored.contains(QStringLiteral("旗を2つ持ってきてください。").toUtf8()));
}

void OverlayTest::boundsPendingTranslationsAndDropsEvictedResults()
{
    cact::ChatHistory history;
    ControlledTranslationBackend backend;
    cact::ChatTranslation translation(history, backend);
    for (int number = 0; number < cact::ChatHistory::MaxEntries; ++number) {
        QVERIFY(translation.append(
            {QStringLiteral("Synthetic sender"), QString::number(number)}, cact::TranslationLanguage::Korean));
    }
    const QString overflow = QStringLiteral("Synthetic message while busy");
    QVERIFY(translation.append({QStringLiteral("Synthetic sender"), overflow}, cact::TranslationLanguage::Korean));
    QCOMPARE(history.rowCount(), cact::ChatHistory::MaxEntries);
    QCOMPARE(backend.jobs.size(), cact::ChatHistory::MaxEntries);
    const auto last = history.index(history.rowCount() - 1, 0);
    QVERIFY(last.data(cact::ChatHistory::TranslationFailedRole).toBool());
    QCOMPARE(last.data(cact::ChatHistory::MessageRole).toString(), overflow);

    backend.complete(0, QStringLiteral("Result for an evicted message"), true);
    const auto first = history.index(0, 0);
    QCOMPARE(first.data(cact::ChatHistory::MessageRole).toString(), QStringLiteral("1"));
    QVERIFY(first.data(cact::ChatHistory::TranslationPendingRole).toBool());
    QVERIFY(first.data(cact::ChatHistory::TranslationRole).toString().isEmpty());
    backend.complete(1, QString(cact::ChatHistory::MaxFieldUnits + 1, u'x'), true);
    QVERIFY(first.data(cact::ChatHistory::TranslationFailedRole).toBool());
    QVERIFY(first.data(cact::ChatHistory::TranslationRole).toString().isEmpty());
    QVERIFY(translation.append(
        {QStringLiteral("Synthetic sender"), QStringLiteral("New request")}, cact::TranslationLanguage::Korean));
    QCOMPARE(backend.jobs.size(), cact::ChatHistory::MaxEntries + 1);
}

void OverlayTest::startsAndEndsOneMove()
{
    cact::ChatHistory history;
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);
    QVERIFY(manager.restoreWindows(true));
    QCOMPARE(directWindows(manager).size(), 1);
    auto *first = directWindows(manager).first();
    auto *second = manager.openWindow();
    QVERIFY(second);
    QTRY_VERIFY(first->isExposed());

    auto *preferences = first->findChild<cact::OverlayPreferences *>();
    auto *handle = first->findChild<QQuickItem *>(QStringLiteral("overlayDragHandle"));
    auto *finish = first->findChild<QQuickItem *>(QStringLiteral("finishOverlayMove"));
    QVERIFY(preferences);
    QVERIFY(handle);
    QVERIFY(finish);
    QVERIFY(preferences->moving());
    QVERIFY(!preferences->editing());
    QVERIFY(handle->isVisible());
    QVERIFY(!first->flags().testFlag(Qt::WindowTransparentForInput));
    QCOMPARE(second->flags().testFlag(Qt::WindowTransparentForInput), !manager.hasInputRegions());

    click(*first, *finish);
    QTRY_VERIFY(!handle->isVisible());
    QCOMPARE(first->flags().testFlag(Qt::WindowTransparentForInput), !manager.hasInputRegions());

    auto *settings = directWindows(*first).first();
    showSettings(manager, first, settings);
    auto *move = settings->findChild<QQuickItem *>(QStringLiteral("moveOverlay"));
    QVERIFY(move);
    click(*settings, *move);
    QTRY_COMPARE(settings->visibility(), QWindow::Minimized);
    QVERIFY(preferences->moving());
    QVERIFY(handle->isVisible());
    QCOMPARE(second->flags().testFlag(Qt::WindowTransparentForInput), !manager.hasInputRegions());
}

void OverlayTest::movesFromTheForegroundGrip()
{
    cact::ChatHistory history;
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);
    if (!manager.hasInputRegions()) {
        QSKIP("The foreground grip uses X11 input regions.");
    }
    auto *overlay = manager.openWindow();
    QVERIFY(overlay);
    auto *grip = overlay->findChild<QQuickItem *>(QStringLiteral("directOverlayDrag"));
    QVERIFY(grip);
    QTRY_VERIFY(overlay->isExposed());
    QVERIFY(overlay->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
    QVERIFY(!overlay->property("controlsInputRect").toRectF().isEmpty());
    const auto position = overlay->position();
    const auto start = grip->mapToScene(QPointF(14, 7)).toPoint();
    const QPoint offset(34, 13);
    QTest::mousePress(overlay, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(overlay, start + offset);
    QTRY_COMPARE(overlay->position(), position + offset);
    QTest::mouseRelease(overlay, Qt::LeftButton, Qt::NoModifier, start);
    QVERIFY(!overlay->findChild<cact::OverlayPreferences *>()->moving());
}

void OverlayTest::previewsAndCopiesAnOutgoingDraft()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("overlays.json"));
    cact::ChatHistory history;
    ControlledTranslationBackend backend;
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history, path, false, &backend);
    auto *overlay = manager.openWindow();
    QVERIFY(overlay);
    QTRY_VERIFY(overlay->isExposed());
    auto *toggle = overlay->findChild<QQuickItem *>(QStringLiteral("openOutgoingComposer"));
    QVERIFY(toggle);
    const auto toggleComposer = [&] {
        if (manager.hasInputRegions()) {
            click(*overlay, *toggle);
        } else {
            manager.toggleComposer(1);
        }
    };
    if (manager.hasInputRegions()) {
        toggleComposer();
    } else {
        const auto settings = directWindows(*overlay);
        QCOMPARE(settings.size(), 1);
        showSettings(manager, overlay, settings.first());
        auto *openComposer = settings.first()->findChild<QQuickItem *>(QStringLiteral("openOutgoingFromSettings"));
        QVERIFY(openComposer && openComposer->isVisible());
        click(*settings.first(), *openComposer);
    }
    QTRY_VERIFY(overlay->property("composerOpen").toBool());
    QCOMPARE(directWindows(manager).size(), 1);
    auto *draft = overlay->findChild<QQuickItem *>(QStringLiteral("outgoingDraft"));
    auto *preview = overlay->findChild<QQuickItem *>(QStringLiteral("outgoingPreview"));
    auto *translate = overlay->findChild<QQuickItem *>(QStringLiteral("translateOutgoing"));
    auto *copy = overlay->findChild<QQuickItem *>(QStringLiteral("copyOutgoingTranslation"));
    QVERIFY(draft);
    QVERIFY(preview);
    QVERIFY(translate);
    QVERIFY(copy);
    QVERIFY(!translate->isEnabled());
    QVERIFY(!copy->isEnabled());

    const auto japanese = QStringLiteral("「橋」の前で待ってください。");
    const auto english = QStringLiteral("Please wait in front of “the bridge”.");
    QVERIFY(draft->setProperty("text", japanese));
    if (!manager.hasInputRegions()) {
        manager.showFirstComposer();
        QVERIFY(overlay->property("composerOpen").toBool());
        QCOMPARE(draft->property("text").toString(), japanese);
    }
    QVERIFY(backend.jobs.isEmpty());
    draft->forceActiveFocus();
    QTest::keyClick(overlay, Qt::Key_Return, Qt::ControlModifier);
    QCOMPARE(backend.jobs.size(), 1);
    QCOMPARE(backend.jobs.first().request.text, japanese);
    QCOMPARE(backend.jobs.first().request.source, cact::TranslationLanguage::Japanese);
    QCOMPARE(backend.jobs.first().request.target, cact::TranslationLanguage::English);
    QCOMPARE(backend.jobs.first().request.kind, cact::TranslationRequest::Kind::Outgoing);
    QVERIFY(!copy->isEnabled());
    backend.complete(0, english, true);
    QTRY_COMPARE(preview->property("text").toString(), english);
    if (manager.hasInputRegions()) {
        auto *grip = overlay->findChild<QQuickItem *>(QStringLiteral("directOverlayDrag"));
        QVERIFY(grip);
        const auto position = overlay->position();
        const QPoint start = grip->mapToScene(QPointF(14, 7)).toPoint();
        const QPoint offset(34, 13);
        QTest::mousePress(overlay, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(overlay, start + offset);
        QTRY_COMPARE(overlay->position(), position + offset);
        QTest::mouseRelease(overlay, Qt::LeftButton, Qt::NoModifier, start);
        QCOMPARE(preview->property("text").toString(), english);
    }
    const auto selected = QStringLiteral("“the bridge”");
    const int selectionStart = english.indexOf(selected);
    auto *clipboard = QGuiApplication::clipboard();
    preview->forceActiveFocus();
    QVERIFY(QMetaObject::invokeMethod(preview, "select", Q_ARG(int, selectionStart),
                                      Q_ARG(int, selectionStart + static_cast<int>(selected.size()))));
    QCOMPARE(preview->property("selectedText").toString(), selected);
    QTest::keyClick(overlay, Qt::Key_C, Qt::ControlModifier);
    QTRY_COMPARE(clipboard->text(), selected);
    QCOMPARE(clipboard->mimeData()->formats(), QStringList{QStringLiteral("text/plain")});
    QVERIFY(overlay->property("composerOpen").toBool());
    QVERIFY(copy->isEnabled());
    QTest::keyClick(overlay, Qt::Key_Return, Qt::ControlModifier);
    QTRY_VERIFY(!overlay->property("composerOpen").toBool());
    QVERIFY(overlay->isVisible());
    QCOMPARE(clipboard->text(), english);
    QCOMPARE(clipboard->mimeData()->formats(), QStringList{QStringLiteral("text/plain")});
    QCOMPARE(history.rowCount(), 0);

    toggleComposer();
    QTRY_VERIFY(overlay->property("composerOpen").toBool());
    draft = overlay->findChild<QQuickItem *>(QStringLiteral("outgoingDraft"));
    preview = overlay->findChild<QQuickItem *>(QStringLiteral("outgoingPreview"));
    translate = overlay->findChild<QQuickItem *>(QStringLiteral("translateOutgoing"));
    copy = overlay->findChild<QQuickItem *>(QStringLiteral("copyOutgoingTranslation"));
    QVERIFY(draft);
    QVERIFY(preview);
    QVERIFY(translate);
    QVERIFY(copy);
    QVERIFY(draft->property("text").toString().isEmpty());
    QVERIFY(preview->property("text").toString().isEmpty());
    QVERIFY(draft->setProperty("text", japanese));
    click(*overlay, *translate);
    QCOMPARE(backend.jobs.size(), 2);
    backend.complete(1, english, true);
    QTRY_VERIFY(copy->isEnabled());
    clipboard->setText(QStringLiteral("Previous clipboard text"));
    click(*overlay, *copy);
    QTRY_VERIFY(!overlay->property("composerOpen").toBool());
    QCOMPARE(clipboard->text(), english);
    QCOMPARE(clipboard->mimeData()->formats(), QStringList{QStringLiteral("text/plain")});

    toggleComposer();
    QTRY_VERIFY(overlay->property("composerOpen").toBool());
    draft = overlay->findChild<QQuickItem *>(QStringLiteral("outgoingDraft"));
    translate = overlay->findChild<QQuickItem *>(QStringLiteral("translateOutgoing"));
    QVERIFY(draft && translate);
    QVERIFY(draft->setProperty("text", japanese));
    click(*overlay, *translate);
    QCOMPARE(backend.jobs.size(), 3);
    toggleComposer();
    QTRY_VERIFY(!overlay->property("composerOpen").toBool());
    backend.complete(2, english, true);
    toggleComposer();
    QTRY_VERIFY(overlay->property("composerOpen").toBool());
    copy = overlay->findChild<QQuickItem *>(QStringLiteral("copyOutgoingTranslation"));
    QVERIFY(copy);
    QVERIFY(!copy->isEnabled());

    manager.saveSettings();
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto settings = file.readAll();
    QVERIFY(!settings.contains(japanese.toUtf8()));
    QVERIFY(!settings.contains(english.toUtf8()));
}

void OverlayTest::previewsWindowsGameDraftBeforePasting()
{
    cact::ChatHistory history;
    ControlledTranslationBackend backend;
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history, {}, false, &backend);
    if (manager.hasInputRegions()) {
        QSKIP("The Windows composer uses the layout without X11 input regions.");
    }
    auto *overlay = manager.openWindow();
    QVERIFY(overlay);
    QTRY_VERIFY(overlay->isExposed());
    manager.showFirstComposer();
    QVERIFY(overlay->setProperty("composerGameDraft", true));
    auto *composer = overlay->findChild<QQuickItem *>(QStringLiteral("outgoingComposer"));
    auto *draft = overlay->findChild<QQuickItem *>(QStringLiteral("outgoingDraft"));
    auto *preview = overlay->findChild<QQuickItem *>(QStringLiteral("outgoingPreview"));
    QVERIFY(composer && draft && preview);
    QSignalSpy insert(composer, SIGNAL(insertRequested()));
    QVERIFY(insert.isValid());
    const auto clipboardSentinel = QStringLiteral("Previous clipboard text");
    QGuiApplication::clipboard()->setText(clipboardSentinel);

    QVERIFY(draft->setProperty("text", QStringLiteral("門の前で待ってください。")));
    draft->forceActiveFocus();
    QTest::keyClick(overlay, Qt::Key_Return, Qt::ControlModifier);
    QCOMPARE(backend.jobs.size(), 1);
    const auto english = QStringLiteral("Please wait at the gate.");
    backend.complete(0, english, true);
    QTRY_COMPARE(preview->property("text").toString(), english);
    QVERIFY(insert.isEmpty());

    QTest::keyClick(overlay, Qt::Key_Return, Qt::ControlModifier);
    QCOMPARE(insert.size(), 1);
    QTest::keyClick(overlay, Qt::Key_Escape);
    QTRY_VERIFY(!overlay->property("composerOpen").toBool());
    QCOMPARE(insert.size(), 1);
    QCOMPARE(QGuiApplication::clipboard()->text(), clipboardSentinel);
}

void OverlayTest::removesOverlayBackgroundAtMinimumOpacity()
{
    cact::ChatHistory history;
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);
    auto *overlay = manager.openWindow();
    QVERIFY(overlay);
    QTRY_VERIFY(overlay->isExposed());
    auto *background = overlay->findChild<QQuickItem *>(QStringLiteral("overlayBackground"));
    QVERIFY(background);
    const auto settings = directWindows(*overlay);
    QCOMPARE(settings.size(), 1);
    showSettings(manager, overlay, settings.first());
    auto *slider = settings.first()->findChild<QQuickItem *>(QStringLiteral("overlayBackgroundOpacity"));
    QVERIFY(slider);
    QCOMPARE(overlay->color().alpha(), 0);

    QVERIFY(slider->setProperty("value", 0.65));
    QVERIFY(QMetaObject::invokeMethod(slider, "moved"));
    QTRY_VERIFY(background->isVisible());
    QVERIFY(qAbs(background->opacity() - 0.65) < 0.0001);
    QCOMPARE(overlay->color().alpha(), 0);

    QVERIFY(slider->setProperty("value", 0.0));
    QVERIFY(QMetaObject::invokeMethod(slider, "moved"));
    QTRY_VERIFY(!background->isVisible());
    QCOMPARE(background->opacity(), 0.0);
    QCOMPARE(overlay->color().alpha(), 0);
}

void OverlayTest::opensChatGptConnectionFromOverlaySettings()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto logPath = directory.filePath(QStringLiteral("cact.log"));
    cact::DiagnosticLog diagnostics(logPath);
    QVERIFY(diagnostics.isEnabled());
    const auto path = directory.filePath(QStringLiteral("cact-openai-test.py"));
    QFile helper(path);
    QVERIFY(helper.open(QIODevice::WriteOnly));
    const auto script = QByteArrayLiteral(R"PY(import json
from pathlib import Path
import sys
import time

if sys.argv[1] == 'sign-in':
    print(json.dumps({'browser': 'https://example.invalid/api/accounts/authorize?state=synthetic'}), flush=True)
    print(json.dumps({'browser': 'https://auth.openai.com/api/accounts/authorize?state=synthetic&id_token_hint=synthetic-hint&login_hint=simulated'}), flush=True)
    approved = Path(sys.argv[2]) / 'approved'
    deadline = time.monotonic() + 8
    while not approved.exists():
        if time.monotonic() >= deadline:
            sys.exit(1)
        time.sleep(0.02)
    print(json.dumps({'progress': 'callback_received'}), flush=True)
    if (Path(sys.argv[2]) / 'reject-models').exists():
        print(json.dumps({'error': 'http_error', 'stage': 'model_catalog', 'http_status': 403,
                          'diagnostic': {'error_code': 'access_denied', 'request_id': 'req_synthetic',
                                         'response_body': 'x' * 800 + ' end-of-response'}}), flush=True)
        sys.exit(1)
print(json.dumps({'provider': 'chatgpt', 'token': 'synthetic-plan-token',
                  'expires_at': int(time.time()) + 3600,
                  'models': [{'slug': 'gpt-6-luna', 'display_name': 'GPT-6 Luna'},
                             {'slug': 'gpt-6.2-sol', 'display_name': 'GPT-6.2 Sol'}]}), flush=True)
)PY");
    QCOMPARE(helper.write(script), script.size());
    helper.close();
    QDesktopServices::setUrlHandler(QStringLiteral("https"), this, "recordBrowserUrl");
    const auto unset = qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("https")); });
    browserUrl_.clear();

    cact::ChatHistory history;
    cact::OpenAiConnection connection(directory.path(), path);
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history, {}, false, nullptr, 0, &connection);
    auto *overlay = manager.openWindow();
    QVERIFY(overlay);
    const auto settings = directWindows(*overlay);
    QCOMPARE(settings.size(), 1);
    showSettings(manager, overlay, settings.first());
    auto *configure = settings.first()->findChild<QQuickItem *>(QStringLiteral("openAiConnectionSettings"));
    QVERIFY(configure && configure->isVisible());
    click(*settings.first(), *configure);

    auto *dialog = manager.findChild<QQuickWindow *>(QStringLiteral("openAiConnectionWindow"));
    QVERIFY(dialog);
    QTRY_VERIFY(dialog->isExposed());
    auto *signIn = dialog->findChild<QQuickItem *>(QStringLiteral("continueWithChatGpt"));
    auto *apiKey = dialog->findChild<QQuickItem *>(QStringLiteral("openAiApiKey"));
    auto *copyLink = dialog->findChild<QQuickItem *>(QStringLiteral("copyChatGptSignInLink"));
    auto *openLink = dialog->findChild<QQuickItem *>(QStringLiteral("openChatGptSignInLink"));
    QVERIFY(signIn && apiKey && copyLink && openLink);
    QVERIFY(apiKey->property("echoMode").toInt() != 0);
    if (!connection.canRemember()) {
        QVERIFY(!signIn->isEnabled());
        return;
    }
    QVERIFY(signIn->isEnabled());
    click(*dialog, *signIn);
    QTRY_VERIFY(copyLink->isVisible() && copyLink->isEnabled());
    QVERIFY(browserUrl_.isEmpty());
    QVERIFY(!connection.connected());
    const auto expectedUrl = QStringLiteral("https://auth.openai.com/api/accounts/authorize?state=synthetic");
    click(*dialog, *copyLink);
    QCOMPARE(QGuiApplication::clipboard()->text(), expectedUrl);
    QVERIFY(browserUrl_.isEmpty());
    click(*dialog, *openLink);
    QCOMPARE(browserUrl_, QUrl(expectedUrl + QStringLiteral("&id_token_hint=synthetic-hint&login_hint=simulated")));

    QFile approval(directory.filePath(QStringLiteral("approved")));
    QVERIFY(approval.open(QIODevice::WriteOnly));
    approval.close();
    QTRY_VERIFY(connection.connected());
    QVERIFY(!connection.signInLinkReady());
    QVERIFY(!copyLink->isVisible());
    QCOMPARE(connection.modelNames(), (QStringList{QStringLiteral("GPT-6 Luna"), QStringLiteral("GPT-6.2 Sol")}));
    QCOMPARE(connection.selectedModelIndex(), 0);
    auto *testConnection = dialog->findChild<QQuickItem *>(QStringLiteral("testChatGptTranslation"));
    QVERIFY(testConnection && testConnection->isVisible() && testConnection->isEnabled());
    connection.selectModel(1);
    QCOMPARE(connection.selectedModelIndex(), 1);
    QVERIFY(connection.status().contains(QStringLiteral("GPT-6.2 Sol")));
    const auto settingsPath = directory.filePath(QStringLiteral("openai.ini"));
    const QSettings openAiSettings(settingsPath, QSettings::IniFormat);
    QCOMPARE(openAiSettings.value(QStringLiteral("openai/provider")).toString(), QStringLiteral("chatgpt"));
    QVERIFY(openAiSettings.value(QStringLiteral("openai/enabled")).toBool());
    QFile preferences(settingsPath);
    QVERIFY(preferences.open(QIODevice::ReadOnly));
    QVERIFY(!preferences.readAll().contains("synthetic-plan-token"));

    browserUrl_.clear();
    cact::OpenAiConnection restored(directory.path(), path);
    restored.restore(false, {});
    QTRY_VERIFY(restored.connected());
    QCOMPARE(restored.selectedModelIndex(), 1);
    QCOMPARE(restored.status(), connection.status());
    QVERIFY(browserUrl_.isEmpty());

    QFile rejection(directory.filePath(QStringLiteral("reject-models")));
    QVERIFY(rejection.open(QIODevice::WriteOnly));
    rejection.close();
    connection.signIn();
    QTRY_VERIFY(!connection.busy());
    QVERIFY(connection.status().contains(QStringLiteral("モデル一覧")));
    QVERIFY(connection.status().contains(QStringLiteral("HTTP 403")));
    QVERIFY(!connection.signInLinkReady());
    QVERIFY(connection.connected());
    QVERIFY(browserUrl_.isEmpty());

    QFile log(logPath);
    QVERIFY(log.open(QIODevice::ReadOnly));
    const auto contents = log.readAll();
    QVERIFY(!contents.contains("synthetic-plan-token"));
    QVERIFY(!contents.contains("synthetic-hint"));
    const auto lines = contents.split('\n');
    const auto record = std::ranges::find_if(lines, [](const QByteArray &line) {
        return line.contains("\"request_id\":\"req_synthetic\"");
    });
    QVERIFY(record != lines.cend());
    QVERIFY(QDateTime::fromString(QString::fromUtf8(record->first(record->indexOf(' '))), Qt::ISODateWithMs).isValid());
    QVERIFY(record->contains("\"error_code\":\"access_denied\""));
    QVERIFY(record->contains("\"http_status\":403"));
    QVERIFY(record->contains("end-of-response"));
}

void OverlayTest::retriesRejectedChatGptCodeAndSeparatesAccounts()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto logPath = directory.filePath(QStringLiteral("cact.log"));
    cact::DiagnosticLog diagnostics(logPath);
    QVERIFY(diagnostics.isEnabled());
    const auto path = directory.filePath(QStringLiteral("cact-openai-test.py"));
    QFile helper(path);
    QVERIFY(helper.open(QIODevice::WriteOnly));
    const auto script = QByteArrayLiteral(R"PY(import json, sys, time
from pathlib import Path
root = Path(sys.argv[2])
slot = sys.argv[3] if len(sys.argv) > 3 else 'plan'
def emit(**fields):
    print(json.dumps(fields), flush=True)
if sys.argv[1] == 'sign-in' and slot != 'plan':
    if (root / 'saved').exists():
        assert (root / 'saved').read_text() == slot
    else:
        emit(browser='https://auth.openai.com/api/accounts/authorize?state=first', registration='new')
        emit(progress='callback_received')
        failure = dict(error='sign_in_again', stage='token_exchange', http_status=400,
                       diagnostic=dict(error_code='invalid_grant', response_body={'error': 'invalid_grant'},
                                       attempt=1, request_id='req_first'))
        emit(progress='authorization_retry', **failure)
        emit(browser='https://auth.openai.com/api/accounts/authorize?state=fresh', registration='retry')
        deadline = time.monotonic() + 8
        while not (root / 'approved').exists():
            if time.monotonic() >= deadline:
                sys.exit(1)
            time.sleep(0.02)
        emit(progress='callback_received')
        if not (root / 'allow').exists():
            failure['diagnostic'].update(request_id='req_second', attempt=2)
            emit(**failure)
            sys.exit(1)
        (root / 'saved').write_text(slot)
    emit(progress='registration_saved')
elif sys.argv[1] == 'load-plan':
    assert (root / 'saved').read_text() == slot
emit(provider='chatgpt', token='synthetic-plan-token', expires_at=int(time.time()) + 3600,
     models=[dict(slug='gpt-6-luna', display_name='First'), dict(slug='gpt-6.2-sol', display_name='Second')])
)PY");
    QCOMPARE(helper.write(script), script.size());
    helper.close();
    cact::OpenAiConnection connection(directory.path(), path, nullptr, true);
    if (!connection.canRemember()) {
        QSKIP("No credential helper available");
    }
    connection.signIn();
    QTRY_VERIFY(connection.connected());
    connection.selectModel(1);
    cact::ChatHistory history;
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history, {}, false, nullptr, 0, &connection);
    manager.showOpenAiConnection();
    auto *dialog = manager.findChild<QQuickWindow *>(QStringLiteral("openAiConnectionWindow"));
    QVERIFY(dialog);
    QTRY_VERIFY(dialog->isExposed());
    auto *add = dialog->findChild<QQuickItem *>(QStringLiteral("addChatGptAccount"));
    auto *picker = dialog->findChild<QQuickItem *>(QStringLiteral("chatGptAccountPicker"));
    QVERIFY(add && add->isVisible() && picker && !picker->isVisible());
    click(*dialog, *add);
    QTRY_VERIFY(connection.status().contains(QStringLiteral("新しいリンク")));
    QVERIFY(connection.signInLinkReady());
    connection.copySignInLink();
    QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("https://auth.openai.com/api/accounts/authorize?state=fresh"));
    QFile approval(directory.filePath(QStringLiteral("approved")));
    QVERIFY(approval.open(QIODevice::WriteOnly));
    approval.close();
    QTRY_VERIFY(!connection.busy());
    QVERIFY(connection.status().contains(QStringLiteral("invalid_grant")));
    QVERIFY(connection.status().contains(QStringLiteral("HTTP 400")));
    QVERIFY(connection.connected());
    QCOMPARE(connection.accountNames().size(), 1);
    QCOMPARE(connection.selectedModelIndex(), 1);
    QFile log(logPath);
    QVERIFY(log.open(QIODevice::ReadOnly));
    const auto body = log.readAll();
    QVERIFY(body.contains("req_first") && body.contains("req_second"));
    QVERIFY(body.contains("\"attempt\":1") && body.contains("\"attempt\":2"));
    QVERIFY(body.contains("\"response_body\":{\"error\":\"invalid_grant\"}"));
    QVERIFY(!body.contains("synthetic-plan-token") && !body.contains("state="));
    QFile allow(directory.filePath(QStringLiteral("allow")));
    QVERIFY(allow.open(QIODevice::WriteOnly));
    allow.close();
    connection.signInAnotherAccount();
    QTRY_VERIFY(!connection.busy());
    QCOMPARE(connection.activeAccountIndex(), 1);
    QVERIFY(picker->isVisible());
    QCOMPARE(connection.selectedModelIndex(), 0);
    cact::OpenAiConnection restored(directory.path(), path, nullptr, true);
    restored.restore(true, {});
    QTRY_VERIFY(restored.connected());
    QCOMPARE(restored.activeAccountIndex(), 1);
    restored.signInSavedAccount(0);
    QTRY_VERIFY(!restored.busy());
    QCOMPARE(restored.activeAccountIndex(), 0);
    QCOMPARE(restored.selectedModelIndex(), 1);
}

void OverlayTest::filtersTranslationAcrossOverlays()
{
    using namespace cact;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("overlays.json"));
    QQmlEngine engine;
    ChatHistory history;
    ControlledTranslationBackend backend;
    ChatTranslation translation(history, backend);
    OverlayManager manager(engine, history, path, false);
    manager.bindTranslationFilters(translation);
    auto *first = manager.openWindow();
    auto *second = manager.openWindow();
    QVERIFY(first && second);
    auto *a = first->findChild<OverlayPreferences *>();
    auto *b = second->findChild<OverlayPreferences *>();
    QVERIFY(a && b);
    QCOMPARE(a->settings().visibleChannels, AllOverlayChannels);
    const auto receive = [&](ChatChannel channel) {
        return translation.appendReceivedChat({QStringLiteral("Fixture"), QStringLiteral("Wait at the tower."),
            channel, MessageKind::Chat, MessageOrigin::Server});
    };
    for (auto channel : {ChatChannel::Party, ChatChannel::Guild, ChatChannel::Whisper, ChatChannel::World}) {
        const auto count = backend.jobs.size();
        QVERIFY(receive(channel));
        QCOMPARE(backend.jobs.size(), count + 1);
        a->setChannelVisible(static_cast<int>(channel), false);
        QVERIFY(receive(channel));
        QCOMPARE(backend.jobs.size(), count + 2);
        b->setChannelVisible(static_cast<int>(channel), false);
        QVERIFY(receive(channel));
        QCOMPARE(backend.jobs.size(), count + 2);
    }
    b->setChannelVisible(static_cast<int>(ChatChannel::Party), true);
    QVERIFY(receive(ChatChannel::Party));
    QCOMPARE(backend.jobs.size(), 9);
    second->close();
    QVERIFY(receive(ChatChannel::Party));
    QCOMPARE(backend.jobs.size(), 9);
    QVERIFY(translation.appendReceivedChat({{}, QStringLiteral("gracias"), ChatChannel::Party,
                                            MessageKind::Chat, MessageOrigin::Server}));
    QVERIFY(history.index(history.rowCount() - 1, 0).data(ChatHistory::OriginalOnlyRole).toBool());
    manager.saveSettings();
    ChatHistory restoredHistory;
    ChatTranslation restored(restoredHistory, backend);
    OverlayManager reopened(engine, restoredHistory, path, false);
    reopened.bindTranslationFilters(restored);
    QVERIFY(reopened.restoreWindows());
    QVERIFY(restored.appendReceivedChat({{}, QStringLiteral("Wait here."), ChatChannel::Party,
                                        MessageKind::Chat, MessageOrigin::Server}));
    QCOMPARE(backend.jobs.size(), 9);
}

void OverlayTest::restoresWindowPreferences()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("CACT/overlays.json"));
    const int world = static_cast<int>(cact::ChatChannel::World);
    const int guild = static_cast<int>(cact::ChatChannel::Guild);
    SyntheticReception demo;
    auto &history = demo.history;
    QVERIFY(cact::replaySyntheticChat(demo.translation));

    {
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history, path);
        QVERIFY(manager.restoreWindows());
        QCOMPARE(directWindows(manager).size(), 1);
        auto *first = directWindows(manager).first();
        auto *second = manager.openWindow();
        QVERIFY(second);
        auto *left = first->findChild<cact::OverlayPreferences *>();
        auto *right = second->findChild<cact::OverlayPreferences *>();
        QVERIFY(left);
        QVERIFY(right);
        left->setChannelVisible(world, false);
        left->setChannelColor(guild, QColor("#1fc6d4"));
        left->setShowOriginal(false);
        left->setAutoFollow(false);
        left->setBackgroundOpacity(0.55);
        left->setMessageBackground(true);
        left->setFontFamily(QStringLiteral("DejaVu Sans"));
        left->setOriginalFontSize(21);
        left->setTranslationFontSize(99);
        left->setOriginalColor(QColor("#eae3cd"));
        left->setTranslationColor(QColor("#a3e9e4"));
        left->setAlwaysOnTop(false);
        left->setEditing(true);
        right->setChannelVisible(guild, false);
        right->setOriginalFontSize(0);
        first->setGeometry(27, 35, 392, 346);
        second->setGeometry(100, 82, 500, 450);
        QTRY_COMPARE(first->size(), QSize(392, 346));
        QTRY_COMPARE(second->size(), QSize(500, 450));
        manager.saveSettings();
    }

    QQmlEngine engine;
    cact::OverlayManager manager(engine, history, path);
    QVERIFY(manager.restoreWindows());
    const auto windows = directWindows(manager);
    QCOMPARE(windows.size(), 2);
    auto *first = windows.at(0);
    auto *second = windows.at(1);
    const auto *left = first->findChild<cact::OverlayPreferences *>();
    const auto *right = second->findChild<cact::OverlayPreferences *>();
    QVERIFY(left);
    QVERIFY(right);
    QCOMPARE(left->settings().colors[guild], QColor("#1fc6d4"));
    QCOMPARE(right->settings().colors[guild], QColor("#65dc65"));
    QVERIFY(!(left->settings().visibleChannels & (quint32{1} << world)));
    QVERIFY(!(right->settings().visibleChannels & (quint32{1} << guild)));
    QVERIFY(!left->showOriginal());
    QVERIFY(right->showOriginal());
    QVERIFY(!left->autoFollow());
    QVERIFY(right->autoFollow());
    QCOMPARE(left->backgroundOpacity(), 0.55);
    QVERIFY(left->messageBackground());
    QVERIFY(!right->messageBackground());
    QCOMPARE(left->fontFamily(), QStringLiteral("DejaVu Sans"));
    QCOMPARE(left->originalFontSize(), 21);
    QCOMPARE(left->translationFontSize(), 32);
    QCOMPARE(right->originalFontSize(), 8);
    QCOMPARE(right->translationFontSize(), 12);
    QCOMPARE(left->originalColor(), QColor("#eae3cd"));
    QCOMPARE(left->translationColor(), QColor("#a3e9e4"));
    QVERIFY(!left->editing());
    QVERIFY(!first->flags().testFlag(Qt::WindowStaysOnTopHint));
    QVERIFY(first->flags().testFlag(Qt::FramelessWindowHint));
    QCOMPARE(first->flags().testFlag(Qt::WindowTransparentForInput), !manager.hasInputRegions());
    QVERIFY(second->flags().testFlag(Qt::WindowStaysOnTopHint));
    QTRY_COMPARE(first->size(), QSize(392, 346));
    QTRY_COMPARE(second->size(), QSize(500, 450));
    if (QGuiApplication::platformName() == QStringLiteral("offscreen")) {
        QCOMPARE(first->position(), QPoint(27, 35));
        QCOMPARE(second->position(), QPoint(100, 82));
    }
    const auto settingsWindows = directWindows(*first);
    QCOMPARE(settingsWindows.size(), 1);
    auto *settings = settingsWindows.first();
    QCOMPARE(settings->visibility(), QWindow::Minimized);
    showSettings(manager, first, settings);
    QTRY_COMPARE(settings->visibility(), QWindow::Windowed);
    auto *edit = settings->findChild<QQuickItem *>(QStringLiteral("editOverlay"));
    QVERIFY(edit);
    click(*settings, *edit);
    QTRY_VERIFY(!first->flags().testFlag(Qt::WindowTransparentForInput));
    QCOMPARE(second->flags().testFlag(Qt::WindowTransparentForInput), !manager.hasInputRegions());
    QVERIFY(!settings->close());
    QTRY_COMPARE(settings->visibility(), QWindow::Minimized);
    QTRY_COMPARE(first->flags().testFlag(Qt::WindowTransparentForInput), !manager.hasInputRegions());
    QCOMPARE(directWindows(*second).size(), 1);
}

void OverlayTest::migratesLegacyWindowPreferences()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("overlays.json"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray oldSettings = R"({"version":1,"windows":[{"fontSize":28,"backgroundOpacity":0.4,
        "clickThrough":true,"positionLocked":true}]})";
    QCOMPARE(file.write(oldSettings), oldSettings.size());
    file.close();
    const auto settings = cact::readOverlaySettings(path);
    QCOMPARE(settings.size(), 1);
    QCOMPARE(settings.first().originalFontSize, 28);
    QCOMPARE(settings.first().translationFontSize, 28);
    QCOMPARE(settings.first().backgroundOpacity, 0.4);
    QVERIFY(!settings.first().messageBackground);
    QVERIFY(!cact::OverlayPreferences(settings.first()).editing());
}

void OverlayTest::keepsPrivateContentInMemory()
{
    using cact::ChatChannel;
    using cact::MessageKind;
    using cact::MessageOrigin;
    constexpr std::array channels{ChatChannel::Whisper, ChatChannel::Private, ChatChannel::Mail};
    cact::ChatHistory history;
    for (const auto channel : channels) {
        const auto marker = QStringLiteral("CACT_SYNTHETIC_PRIVATE_%1").arg(static_cast<int>(channel));
        const auto message = QStringLiteral("<b>%1</b>").arg(marker);
        const auto kind = channel == ChatChannel::Mail ? MessageKind::Mail : MessageKind::Chat;
        QVERIFY(history.append({marker, message, channel, kind, MessageOrigin::Synthetic}, marker));
        const auto index = history.index(history.rowCount() - 1, 0);
        QCOMPARE(history.data(index, cact::ChatHistory::ChannelRole).toInt(), static_cast<int>(channel));
        QCOMPARE(history.data(index, cact::ChatHistory::KindRole).toInt(), static_cast<int>(kind));
        QVERIFY(history.data(index, cact::ChatHistory::MessageRole).toString() == message);
        QVERIFY(history.data(index, cact::ChatHistory::TranslationRole).toString() == marker);
    }

    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto configHome = qEnvironmentVariable("CACT_TEST_CONFIG_HOME", directory.path());
    const auto path = configHome + QStringLiteral("/CACT/overlays.json");
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history, path);
    auto *window = manager.openWindow();
    QVERIFY(window);
    QTRY_VERIFY(window->isExposed());
    auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(view);
    QCOMPARE(view->property("count").toInt(), 2);
    auto *content = view->property("contentItem").value<QQuickItem *>();
    QVERIFY(content);
    QTRY_VERIFY(!content->childItems().isEmpty());
    auto *textItem = content->childItems().first()->findChild<QQuickItem *>(
        QStringLiteral("primaryChatText"));
    QVERIFY(textItem);
    // Verify markup-shaped content reaches a plain-text delegate unchanged.
    QCOMPARE(textItem->property("textFormat").toInt(), static_cast<int>(Qt::PlainText));
    QVERIFY(textItem->property("text").toString().startsWith(QStringLiteral("<b>")));
    QVERIFY(window->close());
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto contents = file.readAll();
    QVERIFY(!contents.contains("CACT_SYNTHETIC_PRIVATE_"));
    QVERIFY(contents.contains("\"visible\":"));
}

void OverlayTest::savesAllOpenWindowsWhenQuitting()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath(QStringLiteral("overlays.json"));
    cact::ChatHistory history;
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history, path);
    auto *first = manager.openWindow();
    auto *second = manager.openWindow();
    QVERIFY(first);
    QVERIFY(second);
    first->resize(380, 330);
    second->resize(510, 405);
    QTRY_COMPARE(first->size(), QSize(380, 330));
    QTRY_COMPARE(second->size(), QSize(510, 405));

    QTimer deadline;
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, this, [] { QCoreApplication::exit(1); });
    deadline.start(3000);
    QTimer::singleShot(0, &manager, &cact::OverlayManager::quit);
    QCOMPARE(QCoreApplication::exec(), 0);

    const auto saved = cact::readOverlaySettings(path);
    QCOMPARE(saved.size(), 2);
    QCOMPARE(saved.at(0).geometry.size(), QSize(380, 330));
    QCOMPARE(saved.at(1).geometry.size(), QSize(510, 405));
}

} // namespace

QTEST_MAIN(OverlayTest)
#include "overlay_test.moc"
