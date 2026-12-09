#include "chat_history.h"
#include "chat_stream.h"
#include "chat_translation.h"
#include "overlay.h"
#include "receive_pipe.h"
#include "receive_records.h"
#include "synthetic_chat.h"
#include "synthetic_replay.h"

#include <QAbstractItemModelTester>
#include <QFile>
#include <QPointer>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest>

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
    void sharesTranslationAcrossWindows();
    void queuesOnlyCompleteSyntheticMessagesAcrossReconnect();
    void displaysPipeChatInSharedHistory();
    void translatesOnlyPublicChat();
    void boundsPendingTranslationsAndDropsEvictedResults();
    void startsAndEndsOneMove();
    void restoresWindowPreferences();
    void migratesLegacyWindowPreferences();
    void keepsPrivateContentInMemory();
    void savesAllOpenWindowsWhenQuitting();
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
    QVERIFY(window->flags().testFlag(Qt::WindowTransparentForInput));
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
    preferences->setAutoFollow(false);
    QVERIFY(cact::appendSyntheticSample(demo.translation, 1));
    QTRY_VERIFY(!left->property("atYEnd").toBool());
    QTRY_VERIFY(right->property("atYEnd").toBool());
    preferences->setAutoFollow(true);
    QTRY_VERIFY(left->property("atYEnd").toBool());

    for (int row = history.rowCount(); row < cact::ChatHistory::MaxEntries; ++row) {
        QVERIFY(cact::appendSyntheticSample(demo.translation, static_cast<unsigned int>(row)));
    }
    QTRY_VERIFY(left->property("atYEnd").toBool());
    QTRY_VERIFY(right->property("atYEnd").toBool());
    wheel(*first, *left, 120);
    QVERIFY(cact::appendSyntheticSample(demo.translation, 2));
    QCOMPARE(history.rowCount(), cact::ChatHistory::MaxEntries);
    QTRY_VERIFY(right->property("atYEnd").toBool());
    QVERIFY(!left->property("atYEnd").toBool());
    QVERIFY(left->property("browsingHistory").toBool());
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
        auto *original = item->findChild<QQuickItem *>(QStringLiteral("originalChatText"));
        QVERIFY(original);
        QVERIFY(original->isVisible());
        QCOMPARE(original->property("textFormat").toInt(), static_cast<int>(Qt::PlainText));
        QVERIFY(original->property("text").toString() == QString::fromUtf8(message));
    }

    manager.saveSettings();
    QFile settings(path);
    QVERIFY(settings.open(QIODevice::ReadOnly));
    QVERIFY(!settings.readAll().contains("CACT_SYNTHETIC_PRIVATE_"));
}

void OverlayTest::translatesOnlyPublicChat()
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
        QVERIFY(translation.appendPublicChat(std::move(event)));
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
        "{\"channel\":\"normal\",\"sender\":\"Synthetic\",\"message\":\"깃발 두 개를 가져오세요.\"}\n";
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
    backend.complete(0, QStringLiteral("旗を2つ持ってきてください。"), true);
    backend.complete(1, QStringLiteral("旗を3つ持ってきてください。"), true);
    QCOMPARE(firstRow.data(cact::ChatHistory::TranslationRole).toString(), QStringLiteral("旗を2つ持ってきてください。"));
    QVERIFY(history.index(2, 0).data(cact::ChatHistory::TranslationFailedRole).toBool());

    for (auto *window : {first, second}) {
        auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
        QVERIFY(view);
        QTRY_COMPARE(view->property("count").toInt(), 3);
        QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>());
        auto *item = view->property("currentItem").value<QQuickItem *>();
        auto *original = item->findChild<QQuickItem *>(QStringLiteral("originalChatText"));
        auto *translated = item->findChild<QQuickItem *>(QStringLiteral("translatedChatText"));
        QVERIFY(original);
        QVERIFY(translated);
        QCOMPARE(original->property("font").value<QFont>().pixelSize(), 12);
        QCOMPARE(translated->property("font").value<QFont>().pixelSize(), 12);
        auto *background = item->findChild<QQuickItem *>(QStringLiteral("chatRowBackground"));
        QVERIFY(background);
        QVERIFY(!background->isVisible());
        QCOMPARE(translated->property("text").toString(), QStringLiteral("訳 · 旗を2つ持ってきてください。"));
    }

    const QByteArray oversized(4097, ' ');
    QCOMPARE(::write(descriptors[1], oversized.constData(), oversized.size()), oversized.size());
    QTRY_COMPARE(::fcntl(reader, F_GETFD), -1);
    QCOMPARE(history.rowCount(), 3);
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
    QVERIFY(second->flags().testFlag(Qt::WindowTransparentForInput));

    click(*first, *finish);
    QTRY_VERIFY(!handle->isVisible());
    QVERIFY(first->flags().testFlag(Qt::WindowTransparentForInput));

    auto *settings = directWindows(*first).first();
    showSettings(manager, first, settings);
    auto *move = settings->findChild<QQuickItem *>(QStringLiteral("moveOverlay"));
    QVERIFY(move);
    click(*settings, *move);
    QTRY_COMPARE(settings->visibility(), QWindow::Minimized);
    QVERIFY(preferences->moving());
    QVERIFY(handle->isVisible());
    QVERIFY(second->flags().testFlag(Qt::WindowTransparentForInput));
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
    QVERIFY(first->flags().testFlag(Qt::WindowTransparentForInput));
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
    QVERIFY(second->flags().testFlag(Qt::WindowTransparentForInput));
    QVERIFY(!settings->close());
    QTRY_COMPARE(settings->visibility(), QWindow::Minimized);
    QTRY_VERIFY(first->flags().testFlag(Qt::WindowTransparentForInput));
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
        QStringLiteral("originalChatText"));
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
