#include "chat_history.h"
#include "overlay.h"
#include "synthetic_replay.h"

#include <QAbstractItemModelTester>
#include <QFile>
#include <QPointer>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest>

#include <array>

namespace {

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
    void restoresWindowPreferences();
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
    cact::ChatHistory history;
    QList<QQmlError> warnings;
    QQmlEngine engine;
    connect(&engine, &QQmlEngine::warnings, this,
            [&warnings](const QList<QQmlError> &errors) { warnings.append(errors); });

    QVERIFY(cact::replaySyntheticChat(history));
    cact::OverlayManager manager(engine, history);
    auto *window = manager.openWindow();
    QVERIFY(window);
    QTRY_VERIFY(window->isExposed());
    QVERIFY(window->flags().testFlag(Qt::WindowStaysOnTopHint));
    QVERIFY(!window->flags().testFlag(Qt::FramelessWindowHint));

    auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(view);
    QCOMPARE(view->property("count").toInt(), 36);
    const auto first = history.index(0, 0);
    QCOMPARE(history.data(first, cact::ChatHistory::SenderRole).toString(), QStringLiteral("Synthetic EN 1"));
    QCOMPARE(history.data(first, cact::ChatHistory::MessageRole).toString(),
             QStringLiteral("The group is ready to leave at the next bell."));
    QCOMPARE(history.data(first, cact::ChatHistory::TranslationRole).toString(),
             QStringLiteral("次の鐘が鳴ったら出発できます。"));
    QCOMPARE(history.data(first, cact::ChatHistory::OriginRole).toInt(),
             static_cast<int>(cact::MessageOrigin::Synthetic));

    QTRY_VERIFY(view->property("contentHeight").toReal() > view->height());
    QTRY_VERIFY(view->property("atYEnd").toBool());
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
    cact::ChatHistory history;
    QVERIFY(cact::replaySyntheticChat(history));
    const int initialCount = history.rowCount();
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);
    auto *first = manager.openWindow();
    QVERIFY(first);
    QTRY_VERIFY(first->isExposed());
    auto *button = first->findChild<QQuickItem *>(QStringLiteral("openOverlayWindow"));
    QVERIFY(button);
    click(*first, *button);

    const auto windows = directWindows(manager);
    QCOMPARE(windows.size(), 2);
    auto *second = windows.first() == first ? windows.last() : windows.first();
    QTRY_VERIFY(second->isExposed());

    const auto viewName = QStringLiteral("chatHistoryView");
    auto *firstView = first->findChild<QQuickItem *>(viewName);
    auto *secondView = second->findChild<QQuickItem *>(viewName);
    QVERIFY(firstView);
    QVERIFY(secondView);
    const auto *firstModel = first->findChild<cact::OverlayPreferences *>();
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
    cact::ChatHistory history;
    QVERIFY(cact::replaySyntheticChat(history));
    const int before = history.rowCount();
    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);
    bool appended = false;
    connect(&manager, &cact::OverlayManager::sampleRequested, this,
            [&history, &appended] { appended = cact::appendSyntheticSample(history, 0); });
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
    QTRY_VERIFY(left->property("atYEnd").toBool());
    QTRY_VERIFY(right->property("atYEnd").toBool());
    const auto tailPosition = right->property("contentY").toReal();
    wheel(*first, *left, 120);
    QTRY_VERIFY(left->property("browsingHistory").toBool());
    const auto readingPosition = left->property("contentY").toReal();

    auto *sample = first->findChild<QQuickItem *>(QStringLiteral("appendSyntheticSample"));
    QVERIFY(sample);
    click(*first, *sample);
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
    auto *preferences = first->findChild<cact::OverlayPreferences *>();
    QVERIFY(preferences);
    preferences->setAutoFollow(false);
    QVERIFY(cact::appendSyntheticSample(history, 1));
    QTRY_VERIFY(!left->property("atYEnd").toBool());
    QTRY_VERIFY(right->property("atYEnd").toBool());
    preferences->setAutoFollow(true);
    QTRY_VERIFY(left->property("atYEnd").toBool());

    for (int row = history.rowCount(); row < cact::ChatHistory::MaxEntries; ++row) {
        QVERIFY(cact::appendSyntheticSample(history, static_cast<unsigned int>(row)));
    }
    QTRY_VERIFY(left->property("atYEnd").toBool());
    QTRY_VERIFY(right->property("atYEnd").toBool());
    wheel(*first, *left, 120);
    QVERIFY(cact::appendSyntheticSample(history, 2));
    QCOMPARE(history.rowCount(), cact::ChatHistory::MaxEntries);
    QTRY_VERIFY(right->property("atYEnd").toBool());
    QVERIFY(!left->property("atYEnd").toBool());
    QVERIFY(left->property("browsingHistory").toBool());
}

void OverlayTest::restoresWindowPreferences()
{
    const QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("CACT/overlays.json"));
    const int world = static_cast<int>(cact::ChatChannel::World);
    const int guild = static_cast<int>(cact::ChatChannel::Guild);
    cact::ChatHistory history;
    QVERIFY(cact::replaySyntheticChat(history));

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
        left->setFontFamily(QStringLiteral("DejaVu Sans"));
        left->setFontSize(21);
        left->setAlwaysOnTop(false);
        left->setPositionLocked(true);
        left->setClickThrough(true);
        right->setChannelVisible(guild, false);
        right->setFontSize(15);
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
    QCOMPARE(left->fontFamily(), QStringLiteral("DejaVu Sans"));
    QCOMPARE(left->fontSize(), 21);
    QCOMPARE(right->fontSize(), 15);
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
    QVERIFY(settingsWindows.first()->isVisible());
    QVERIFY(settingsWindows.first()->close());
    QTRY_VERIFY(!first->flags().testFlag(Qt::WindowTransparentForInput));
    QVERIFY(directWindows(*second).isEmpty());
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
