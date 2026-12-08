#include "chat_history.h"
#include "overlay.h"
#include "synthetic_replay.h"

#include <QAbstractItemModelTester>
#include <QPointer>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QWheelEvent>
#include <QtTest>

#include <array>

namespace {

void scrollDown(QQuickWindow &window, QQuickItem &view)
{
    const auto point = view.mapToScene(QPointF(36, 40));
    QWheelEvent wheel(point, window.mapToGlobal(point.toPoint()), {}, {0, -120},
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    wheel.setTimestamp(1000);
    QCoreApplication::sendEvent(&window, &wheel);
}

class OverlayTest final : public QObject {
    Q_OBJECT

private slots:
    void retainsNewestHistory();
    void showsAndScrollsSyntheticChat();
    void sharesHistoryWithIndependentWindows();
    void keepsPrivateContentInMemory();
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
    QVERIFY(view->property("atYBeginning").toBool());
    scrollDown(*window, *view);
    QTRY_VERIFY_WITH_TIMEOUT(!view->property("atYBeginning").toBool(), 2000);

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
    const auto buttonCenter = button->mapToScene(QPointF(button->width() / 2, button->height() / 2));
    QTest::mouseClick(first, Qt::LeftButton, Qt::NoModifier, buttonCenter.toPoint());

    const auto windows = manager.findChildren<QQuickWindow *>(QString(), Qt::FindDirectChildrenOnly);
    QCOMPARE(windows.size(), 2);
    auto *second = windows.first() == first ? windows.last() : windows.first();
    QTRY_VERIFY(second->isExposed());

    const auto viewName = QStringLiteral("chatHistoryView");
    auto *firstView = first->findChild<QQuickItem *>(viewName);
    auto *secondView = second->findChild<QQuickItem *>(viewName);
    QVERIFY(firstView);
    QVERIFY(secondView);
    QCOMPARE(firstView->property("model").value<QObject *>(), &history);
    QCOMPARE(secondView->property("model").value<QObject *>(), &history);
    QCOMPARE(history.rowCount(), initialCount);

    const QString repeated = QStringLiteral("Synthetic identical content");
    QVERIFY(history.append({QStringLiteral("Synthetic sender"), repeated}, {}));
    QVERIFY(history.append({QStringLiteral("Synthetic sender"), repeated}, {}));
    QTRY_COMPARE(firstView->property("count").toInt(), initialCount + 2);
    QTRY_COMPARE(secondView->property("count").toInt(), initialCount + 2);

    QTRY_VERIFY(firstView->property("atYBeginning").toBool());
    QTRY_VERIFY(secondView->property("atYBeginning").toBool());
    scrollDown(*first, *firstView);
    QTRY_VERIFY(!firstView->property("atYBeginning").toBool());
    QVERIFY(secondView->property("atYBeginning").toBool());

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
    QVERIFY(thirdView->property("atYBeginning").toBool());
    QCOMPARE(history.rowCount(), initialCount + 2);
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

    QQmlEngine engine;
    cact::OverlayManager manager(engine, history);
    auto *window = manager.openWindow();
    QVERIFY(window);
    QTRY_VERIFY(window->isExposed());
    auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
    QVERIFY(view);
    QCOMPARE(view->property("count").toInt(), 3);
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
}

} // namespace

QTEST_MAIN(OverlayTest)
#include "overlay_test.moc"
