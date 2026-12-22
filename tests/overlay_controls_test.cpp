#include "chat_history.h"
#include "overlay.h"
#include "translation_backend.h"

#include <QClipboard>
#include <QQmlEngine>
#include <QQuickItem>
#include <QtTest>

namespace {

class SyntheticBackend final : public cact::TranslationBackend {
public:
    void submit(quint64 id, cact::TranslationRequest request) override
    {
        QCOMPARE(request.kind, cact::TranslationRequest::Kind::Outgoing);
        ++requests;
        QTimer::singleShot(0, this, [this, id] { emit finished(id, QStringLiteral("Meet at the gate."), true); });
    }
    int requests = 0;
};

void click(QQuickItem *button)
{
    QVERIFY(button && button->window() && button->isVisible() && button->isEnabled());
    QTest::mouseClick(button->window(), Qt::LeftButton, Qt::NoModifier,
                      button->mapToScene(button->boundingRect().center()).toPoint());
}

class OverlayControlsTest final : public QObject {
    Q_OBJECT

private slots:
    void backgroundOpacity()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("overlays.json"));
        cact::ChatHistory history;
        QVERIFY(history.append({QStringLiteral("Test"), QStringLiteral("Meet here.")}, QStringLiteral("集合")));
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history, path);
        auto *window = manager.openWindow();
        QVERIFY(window);
        QTRY_VERIFY(window->isExposed());
        manager.showFirstSettings();
        auto *slider = window->findChild<QQuickItem *>(QStringLiteral("overlayBackgroundOpacity"));
        auto *rows = window->findChild<QQuickItem *>(QStringLiteral("messageBackgroundSetting"));
        auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
        auto *preferences = window->findChild<cact::OverlayPreferences *>();
        QVERIFY(slider && rows && view && preferences);
        QTRY_VERIFY(slider->window()->isExposed());
        QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>());
        auto *item = view->property("currentItem").value<QQuickItem *>();
        auto *row = item->findChild<QQuickItem *>(QStringLiteral("chatRowBackground"));
        QVERIFY(row);
        QVERIFY(window->requestedFormat().hasAlpha());
        QCOMPARE(window->color().alpha(), 0);
        preferences->setMessageBackground(true);
        preferences->setBackgroundOpacity(0.5);
        QTRY_VERIFY(row->isVisible() && rows->isEnabled());

        // Inspect the rendered pixels. A visible row backing or a solid
        // swapchain clear can be missed by checking the slider value alone.
        const auto frame = window->grabWindow();
        QVERIFY(!frame.isNull() && frame.hasAlphaChannel());
        const QPoint middle(frame.width() / 2, frame.height() / 2);
        const auto rowBounds = item->mapRectToScene(item->boundingRect());
        const auto scale = frame.devicePixelRatio();
        const QPoint rowEnd(qRound((rowBounds.right() - 12) * scale), qRound(rowBounds.center().y() * scale));
        QVERIFY(frame.rect().contains(rowEnd));
        QVERIFY(qAbs(frame.pixelColor(middle).alpha() - 128) <= 2);
        QVERIFY(frame.pixelColor(rowEnd).alpha() > frame.pixelColor(middle).alpha());

        slider->forceActiveFocus();
        for (int i = 0; i < 10; ++i)
            QTest::keyClick(slider->window(), Qt::Key_Left);
        QTRY_COMPARE(preferences->backgroundOpacity(), 0.0);
        QVERIFY(preferences->messageBackground());
        QVERIFY(!row->isVisible() && !rows->isEnabled());
        const auto clear = window->grabWindow();
        QCOMPARE(clear.size(), frame.size());
        QCOMPARE(clear.pixelColor(middle).alpha(), 0);
        QCOMPARE(clear.pixelColor(rowEnd).alpha(), 0);
        bool hasText = false;
        for (int y = qCeil(rowBounds.top() * scale); y < qFloor(rowBounds.bottom() * scale) && !hasText; ++y) {
            for (int x = qCeil(rowBounds.left() * scale); x < rowEnd.x(); ++x) {
                if (clear.pixelColor(x, y).alpha() > 0) {
                    hasText = true;
                    break;
                }
            }
        }
        QVERIFY(hasText);
        manager.saveSettings();
        const auto saved = cact::readOverlaySettings(path);
        QCOMPARE(saved.size(), 1);
        QCOMPARE(saved.first().backgroundOpacity, 0.0);
        QVERIFY(saved.first().messageBackground);
        QTest::keyClick(slider->window(), Qt::Key_Right);
        QTRY_VERIFY(row->isVisible() && rows->isEnabled());
    }

    void toolbarAndShortcuts()
    {
        cact::ChatHistory history;
        SyntheticBackend backend;
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history, {}, false, &backend);
        auto *window = manager.openWindow();
        QVERIFY(window);
        QTRY_VERIFY(window->isExposed());
        auto *grip = window->findChild<QQuickItem *>(QStringLiteral("directOverlayDrag"));
        auto *toggle = window->findChild<QQuickItem *>(QStringLiteral("toggleHistoryMode"));
        auto *open = window->findChild<QQuickItem *>(QStringLiteral("openOutgoingComposer"));
        auto *preferences = window->findChild<cact::OverlayPreferences *>();
        QVERIFY(grip && toggle && open && preferences);
        QTRY_VERIFY(grip->isVisible() && toggle->isVisible() && open->isVisible());
        auto *strip = grip->window();
        QVERIFY(strip && strip == open->window() && strip == toggle->window());
        QTRY_VERIFY(strip->isExposed());
        QVERIFY(strip->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QVERIFY(!strip->flags().testFlag(Qt::WindowTransparentForInput));
        QCOMPARE(toggle->property("text").toString(), QStringLiteral("履歴"));
        QCOMPARE(open->property("text").toString(), QStringLiteral("送信用翻訳"));
#ifdef Q_OS_WIN
        QVERIFY(strip != window);
        QCOMPARE(strip->transientParent(), window);
        QVERIFY(window->flags().testFlag(Qt::WindowTransparentForInput));
        QVERIFY(strip->width() >= open->x() + open->width());
#else
        QCOMPARE(strip, window);
        QVERIFY(manager.hasInputRegions());
#endif
        const auto initial = window->position();
        const auto start = grip->mapToScene(QPointF(8, 8)).toPoint();
        const QPoint delta(28, 12);
        QTest::mousePress(strip, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(strip, start + delta);
        QTRY_COMPARE(window->position(), initial + delta);
        QTest::mouseRelease(strip, Qt::LeftButton, Qt::NoModifier, start);
        QTRY_COMPARE(strip->position() + start, window->position() + QPoint(12, 10));

        click(toggle);
        QTRY_VERIFY(preferences->historyMode());
        QVERIFY(!window->flags().testFlag(Qt::WindowTransparentForInput));
        QTRY_COMPARE(toggle->property("text").toString(), QStringLiteral("通常表示"));
        click(toggle);
        QTRY_VERIFY(!preferences->historyMode());
        click(open);
        QTRY_VERIFY(window->property("composerOpen").toBool());
        auto *draft = window->findChild<QQuickItem *>(QStringLiteral("outgoingDraft"));
        auto *composer = window->findChild<QQuickItem *>(QStringLiteral("outgoingComposer"));
        QVERIFY(composer && draft && composer->property("canMoveOverlay").toBool());
        QTRY_VERIFY(draft->hasActiveFocus());
        const auto before = window->position();
        QTest::keyClick(window, Qt::Key_F2);
        QTRY_VERIFY(composer->property("positioning").toBool());
        QTest::keyClick(window, Qt::Key_Right);
        QTRY_COMPARE(window->position(), before + QPoint(16, 0));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(draft->hasActiveFocus());
        QVERIFY(!composer->property("positioning").toBool());
        QVERIFY(draft->setProperty("text", QStringLiteral("門で集合")));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(backend.requests, 1);
        auto *preview = window->findChild<QQuickItem *>(QStringLiteral("outgoingPreview"));
        QVERIFY(preview);
        QTRY_COMPARE(preview->property("text").toString(), QStringLiteral("Meet at the gate."));
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        QTRY_VERIFY(!window->property("composerOpen").toBool());
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("Meet at the gate."));

        for (auto key : {Qt::Key_Escape, Qt::Key_F8}) {
            click(open);
            QTRY_VERIFY(window->property("composerOpen").toBool());
            QTest::keyClick(window, key, key == Qt::Key_F8 ? Qt::ControlModifier | Qt::ShiftModifier : Qt::NoModifier);
            QTRY_VERIFY(!window->property("composerOpen").toBool());
            QCOMPARE(backend.requests, 1);
        }

        // Exercise the game shortcut in QML without acquiring a real game
        // window. The manager has no paste target, so no OS input is sent.
        click(open);
        QTRY_VERIFY(window->property("composerOpen").toBool());
        QVERIFY(window->setProperty("composerGameDraft", true));
        composer = window->findChild<QQuickItem *>(QStringLiteral("outgoingComposer"));
        draft = window->findChild<QQuickItem *>(QStringLiteral("outgoingDraft"));
        QVERIFY(composer && draft);
        QTRY_VERIFY(draft->hasActiveFocus());
        QSignalSpy insert(composer, SIGNAL(insertRequested()));
        QVERIFY(insert.isValid());
        QVERIFY(draft->setProperty("text", QStringLiteral("門で集合")));
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        QTRY_COMPARE(backend.requests, 2);
        QTRY_COMPARE(insert.size(), 1);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!window->property("composerOpen").toBool());
        QCOMPARE(insert.size(), 1);
#ifdef Q_OS_WIN
        QVERIFY(window->flags().testFlag(Qt::WindowTransparentForInput));
        window->hide();
        QTRY_VERIFY(!strip->isVisible());
#endif
    }
};

} // namespace

QTEST_MAIN(OverlayControlsTest)
#include "overlay_controls_test.moc"
