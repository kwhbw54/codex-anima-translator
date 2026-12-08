#include "chat_history.h"
#include "overlay.h"
#include "synthetic_replay.h"

#include <QAbstractItemModelTester>
#include <QQmlApplicationEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QWheelEvent>
#include <QtTest>

#include <array>

namespace {

class OverlayTest final : public QObject {
    Q_OBJECT

private slots:
    void retainsNewestHistory();
    void showsAndScrollsSyntheticChat();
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
    QQmlApplicationEngine engine;
    connect(&engine, &QQmlApplicationEngine::warnings, this,
            [&warnings](const QList<QQmlError> &errors) { warnings.append(errors); });

    QVERIFY(cact::replaySyntheticChat(history));
    QVERIFY(cact::loadOverlay(engine, history));
    QCOMPARE(engine.rootObjects().size(), 1);

    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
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
    const auto wheelPoint = view->mapToScene(QPointF(36, 40));
    QWheelEvent wheel(wheelPoint, window->mapToGlobal(wheelPoint.toPoint()), {}, {0, -120},
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    wheel.setTimestamp(1000);
    QCoreApplication::sendEvent(window, &wheel);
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

    QQmlApplicationEngine engine;
    QVERIFY(cact::loadOverlay(engine, history));
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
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
