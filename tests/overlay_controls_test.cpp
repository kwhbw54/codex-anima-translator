#include "chat_history.h"
#include "chat_log.h"
#include "chat_translation.h"
#include "local_translation_server.h"
#include "openai_connection.h"
#include "outgoing_translation.h"
#include "overlay.h"
#include "translation_backend.h"

#include <QClipboard>
#include <QQmlEngine>
#include <QQuickItem>
#include <QScreen>
#include <QTransform>
#include <QtTest>

#include <memory>

namespace {

class SyntheticBackend final : public cact::TranslationBackend {
public:
    bool available = true;
    bool isAvailable() const override { return available; }
    void submit(quint64 id, cact::TranslationRequest request) override
    {
        QCOMPARE(request.kind, cact::TranslationRequest::Kind::Outgoing);
        ++requests;
        QTimer::singleShot(0, this, [this, id] { emit finished(id, response, true); });
    }
    QString response = QStringLiteral("The user message is: 門で集合 Translation: \"Meet at the gate.\" / \"Gather at the gate.\"");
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
    void compactSlangAppearsOnceWithBothDisplaySettings()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        cact::ChatHistory history;
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history, profile.filePath(QStringLiteral("overlays.json")), false);
        auto *window = manager.openWindow();
        QVERIFY(window);
        auto *preferences = window->findChild<cact::OverlayPreferences *>();
        auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
        QVERIFY(preferences && view);
        const auto gloss = QStringLiteral("GG（おつ！）");
        QVERIFY(history.append({QStringLiteral("Synthetic"), QStringLiteral(" /ALL GG "), cact::ChatChannel::Normal,
                                cact::MessageKind::Chat, cact::MessageOrigin::Synthetic}, gloss));
        QTRY_COMPARE(view->property("count").toInt(), 1);
        QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>());
        auto *row = view->property("currentItem").value<QQuickItem *>();
        auto *primary = row->findChild<QQuickItem *>(QStringLiteral("primaryChatText"));
        auto *secondary = row->findChild<QQuickItem *>(QStringLiteral("translatedChatText"));
        QVERIFY(primary && secondary);
        for (bool show : {true, false}) {
            preferences->setShowOriginal(show);
            QTRY_COMPARE(primary->property("text").toString(), gloss);
            QVERIFY(!secondary->isVisible());
        }
    }

    void friendChatRequiresReviewAndClearsOnClose()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        cact::OpenAiConnection connection(profile.path(), {}, nullptr, true);
        cact::ChatHistory history;
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history, profile.filePath(QStringLiteral("overlays.json")),
                                     true, connection.backend(), 0, &connection);
        auto *overlay = manager.openWindow();
        QVERIFY(overlay);
        manager.showFirstSettings();
        auto *open = overlay->findChild<QQuickItem *>(QStringLiteral("openFriendChat"));
        QVERIFY(open);
        open->window()->resize(520, 670);
        QTRY_VERIFY(open->window()->isExposed());
        QTRY_VERIFY(open->window()->height() >= 600);
        click(open);
        auto *window = manager.findChild<QQuickWindow *>(QStringLiteral("friendChatWindow"));
        QVERIFY(window);
        window->resize(484, 482);
        QTRY_VERIFY(window->isExposed());
        QTRY_VERIFY(window->height() >= 410);
        auto *input = window->findChild<QQuickItem *>(QStringLiteral("friendOriginal"));
        auto *translate = window->findChild<QQuickItem *>(QStringLiteral("translateFriendMessage"));
        auto *review = window->findChild<QObject *>(QStringLiteral("friendCloudReview"));
        QVERIFY(input && translate && review);
        QVERIFY(!translate->isEnabled());
        input->setProperty("text", QStringLiteral("GGWP"));
        QTRY_COMPARE(translate->property("text").toString(), QStringLiteral("辞書で翻訳"));
        click(translate);
        auto *result = window->findChild<QQuickItem *>(QStringLiteral("friendResult"));
        QVERIFY(result);
        QTRY_COMPARE(result->property("text").toString(), QStringLiteral("GGWP（おつ、ナイス！）"));
        QVERIFY(!review->property("visible").toBool());
        window->setProperty("capturedText", QStringLiteral("Synthetic: Wait at the gate."));
        QVERIFY(result->property("text").toString().isEmpty());
        QCOMPARE(input->property("text").toString(), QStringLiteral("Synthetic: Wait at the gate."));
        input->setProperty("text", QStringLiteral("Wait at the gate."));
        QTRY_VERIFY(translate->isEnabled());
        click(translate);
        QTRY_VERIFY(review->property("visible").toBool());
        QCOMPARE(review->property("destination").toString(), QStringLiteral("ChatGPT"));
        QCOMPARE(review->property("body").toString(), QStringLiteral("Wait at the gate."));
        QVERIFY(QMetaObject::invokeMethod(review, "reject"));
        QTRY_VERIFY(review->property("body").toString().isEmpty());
        QCOMPARE(history.rowCount(), 0);
        window->close();
        QTRY_VERIFY(!manager.findChild<QQuickWindow *>(QStringLiteral("friendChatWindow")));
        manager.showFriendChat();
        window = manager.findChild<QQuickWindow *>(QStringLiteral("friendChatWindow"));
        QVERIFY(window);
        input = window->findChild<QQuickItem *>(QStringLiteral("friendOriginal"));
        QVERIFY(input && input->property("text").toString().isEmpty());
        window->close();
        QCOMPARE(history.rowCount(), 0);
    }

    void styleFollowsSelectedService()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        cact::OpenAiConnection connection(profile.path(), {}, nullptr, false);
        cact::ChatHistory history;
        QQmlEngine engine;
        SyntheticBackend legacy;
        legacy.available = false; // Linux --no-ollama
        cact::OverlayManager manager(engine, history, profile.filePath(QStringLiteral("overlays.json")),
                                     true, &legacy, 0, &connection);
        auto *outgoing = manager.findChild<cact::OutgoingTranslation *>();
        QVERIFY(outgoing);
        auto &style = outgoing->style();
        connection.useApiKey(QStringLiteral("sk-synthetic-key"), false);
        QCOMPARE(style.serviceName(), QStringLiteral("OpenAI API"));
        QVERIFY(style.save(2, 0, QStringLiteral("Only for OpenAI")).isEmpty());
        connection.useGeminiKey(QStringLiteral("synthetic-gemini-key"), false);
        QCOMPARE(style.serviceName(), QStringLiteral("Gemini API"));
        QCOMPARE(style.instructions(), cact::DefaultOutgoingTone.toString());
        QVERIFY(style.save(3, 0, QStringLiteral("Only for Gemini")).isEmpty());
        connection.localModel()->use(cact::LocalChatConfig::Ollama, QStringLiteral("test"), 47900);
        QCOMPARE(style.serviceName(), QStringLiteral("Ollama"));
        QVERIFY(style.notes().isEmpty());
        connection.localModel()->use(cact::LocalChatConfig::LlamaCpp, QStringLiteral("test"), 47900);
        QCOMPARE(style.serviceName(), QStringLiteral("llama.cpp"));
        QVERIFY(style.notes().isEmpty());
        connection.localModel()->disable();
        QCOMPARE(style.notes(), QStringLiteral("Only for Gemini"));
        connection.useApiKey(QStringLiteral("sk-synthetic-key"), false);
        QCOMPARE(style.notes(), QStringLiteral("Only for OpenAI"));
    }

    void outgoingStyleForm()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        cact::OpenAiConnection connection(profile.path(), {}, nullptr, true);
        cact::ChatHistory history;
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history, profile.filePath(QStringLiteral("overlays.json")),
                                     true, connection.backend(), 0, &connection);
        auto *window = manager.openWindow();
        QVERIFY(window);
        manager.showFirstSettings();
        auto *button = window->findChild<QQuickItem *>(QStringLiteral("editOutgoingStyle"));
        QVERIFY(button);
        button->window()->resize(520, 670);
        QTRY_VERIFY(button->window()->isExposed());
        QTRY_VERIFY(button->window()->height() >= 600);
        click(button);
        auto *tone = window->findChild<QQuickItem *>(QStringLiteral("outgoingTone"));
        auto *voice = window->findChild<QQuickItem *>(QStringLiteral("outgoingVoice"));
        auto *notes = window->findChild<QQuickItem *>(QStringLiteral("outgoingStyleNotes"));
        auto *apply = window->findChild<QQuickItem *>(QStringLiteral("applyOutgoingStyle"));
        auto *reset = window->findChild<QQuickItem *>(QStringLiteral("resetOutgoingStyle"));
        auto *outgoing = manager.findChild<cact::OutgoingTranslation *>();
        QVERIFY(tone && voice && notes && apply && reset && outgoing);
        auto &style = outgoing->style();
        QCOMPARE(style.serviceName(), QStringLiteral("ChatGPT"));
        QTRY_COMPARE(tone->property("currentText").toString(), QStringLiteral("ラフなゲーマー"));
        QCOMPARE(voice->property("currentIndex").toInt(), 0);
        tone->setProperty("currentIndex", 4);
        voice->setProperty("currentIndex", 4);
        notes->setProperty("text", QStringLiteral("Use they/them."));
        QTRY_VERIFY(apply->isVisible() && apply->height() > 0);
        click(apply);
        QTRY_COMPARE(style.tone(), 4);
        QCOMPARE(style.notes(), QStringLiteral("Use they/them."));
        QVERIFY(QFileInfo::exists(style.path()));
        connection.localModel()->use(cact::LocalChatConfig::Strata, QStringLiteral("strata"), 47900);
        QCOMPARE(style.serviceName(), QStringLiteral("Strata"));
        QCOMPARE(tone->property("currentIndex").toInt(), 0);
        QCOMPARE(voice->property("currentIndex").toInt(), 0);
        QVERIFY(notes->property("text").toString().isEmpty());
        connection.localModel()->disable();
        QCOMPARE(style.serviceName(), QStringLiteral("ChatGPT"));
        QCOMPARE(notes->property("text").toString(), QStringLiteral("Use they/them."));
        click(reset);
        QCOMPARE(style.tone(), 4);
        click(apply);
        QTRY_COMPARE(style.tone(), 0);
        QVERIFY(style.notes().isEmpty());
    }

    void localModelForm_data()
    {
        QTest::addColumn<bool>("cloudOnly");
        QTest::newRow("linux") << false;
        QTest::newRow("windows") << true;
    }

    void opensSavedStrataTab()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        {
            cact::LocalModel first(profile.path());
            first.use(cact::LocalChatConfig::Strata, QStringLiteral("strata"), 47831);
        }
        cact::OpenAiConnection connection(profile.path(), {}, nullptr, true);
        cact::ChatHistory history;
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history, {}, true, connection.backend(), 0, &connection);
        manager.showOpenAiConnection();
        auto *dialog = manager.findChild<QQuickWindow *>(QStringLiteral("openAiConnectionWindow"));
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->isExposed());
        auto *engines = dialog->findChild<QQuickItem *>(QStringLiteral("localEngine"));
        auto *port = dialog->findChild<QQuickItem *>(QStringLiteral("localPort"));
        auto *test = dialog->findChild<QQuickItem *>(QStringLiteral("testLocalModel"));
        QVERIFY(engines && port && test);
        QTRY_VERIFY(engines->isVisible() && test->isEnabled());
        QCOMPARE(engines->property("currentText").toString(), QStringLiteral("Strata"));
        QCOMPARE(port->property("text").toString(), QStringLiteral("47831"));
    }

    void localModelForm()
    {
        QFETCH(bool, cloudOnly);
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        cact::OpenAiConnection connection(profile.path(), {}, nullptr, cloudOnly);
        cact::ChatHistory history;
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history, {}, true, connection.backend(), 0, &connection);
        manager.showOpenAiConnection();
        auto *dialog = manager.findChild<QQuickWindow *>(QStringLiteral("openAiConnectionWindow"));
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->isExposed());
        click(dialog->findChild<QQuickItem *>(QStringLiteral("localModelTab")));
        auto *engines = dialog->findChild<QQuickItem *>(QStringLiteral("localEngine"));
        auto *apply = dialog->findChild<QQuickItem *>(QStringLiteral("applyLocalModel"));
        auto *test = dialog->findChild<QQuickItem *>(QStringLiteral("testLocalModel"));
        auto *disable = dialog->findChild<QQuickItem *>(QStringLiteral("disableLocalModel"));
        QVERIFY(engines && apply && test && disable);
        QTRY_VERIFY(engines->isVisible());
        QCOMPARE(engines->property("count").toInt(), 3);
        QVERIFY(!test->isEnabled() && !disable->isVisible());
        QSignalSpy frames(dialog, &QQuickWindow::frameSwapped);
        dialog->update();
        QTRY_VERIFY(!frames.isEmpty());
        click(apply);
        QTRY_VERIFY(connection.localModel()->active());
        QVERIFY(test->isEnabled() && disable->isVisible());
        QVERIFY(!dialog->findChild<QQuickItem *>(QStringLiteral("localPartyTranslationSetting")));
        QCOMPARE(connection.localModel()->port(), 18080);
        QCOMPARE(connection.localModel()->model(), QStringLiteral("hy-mt3"));
        auto *gemini = dialog->findChild<QQuickItem *>(QStringLiteral("geminiTab"));
        QVERIFY(gemini && !gemini->isEnabled());
        for (int index : {1, 2}) {
            QVERIFY(engines->setProperty("currentIndex", index));
            QVERIFY(QMetaObject::invokeMethod(engines, "activated", Q_ARG(int, index)));
            QTRY_VERIFY(apply->isEnabled() && !test->isEnabled());
            frames.clear();
            dialog->update();
            QTRY_VERIFY(!frames.isEmpty());
            click(apply);
            QTRY_COMPARE(connection.localModel()->engine(), index);
            QCOMPARE(connection.localModel()->port(), index == 1 ? 8080 : 11434);
            QCOMPARE(connection.localModel()->model(),
                     index == 1 ? QStringLiteral("strata") : QStringLiteral("qwen2.5:1.5b"));
            QVERIFY(test->isEnabled());
        }
        frames.clear();
        dialog->update();
        QTRY_VERIFY(!frames.isEmpty());
        click(disable);
        QTRY_VERIFY(!connection.localModel()->active());
        QTRY_VERIFY(!engines->isVisible());
    }

    void geminiKeyForm_data()
    {
        QTest::addColumn<bool>("cloudOnly");
        QTest::newRow("local and cloud") << false;
        QTest::newRow("cloud only") << true;
    }

    void geminiKeyForm()
    {
        QFETCH(bool, cloudOnly);
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        cact::test::LocalTranslationServer server;
        QVERIFY(server.server.listen(QHostAddress::LocalHost));
        const QUrl endpoint(QStringLiteral("http://127.0.0.1:%1").arg(server.server.serverPort()));
        cact::OpenAiConnection connection(profile.path(), {}, nullptr, cloudOnly, endpoint);
        cact::ChatHistory history;
        cact::ChatTranslation translation(history, connection, nullptr, nullptr, cact::ChatTranslation::Routing::ChatGptOnly);
        connection.bindTranslation(translation);
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history, {}, true, connection.backend(), 0, &connection);
        manager.showOpenAiConnection();
        auto *dialog = manager.findChild<QQuickWindow *>(QStringLiteral("openAiConnectionWindow"));
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->isExposed());
        click(dialog->findChild<QQuickItem *>(QStringLiteral("geminiTab")));
        auto *key = dialog->findChild<QQuickItem *>(QStringLiteral("geminiApiKey"));
        auto *apply = dialog->findChild<QQuickItem *>(QStringLiteral("applyGeminiKey"));
        auto *remember = dialog->findChild<QQuickItem *>(QStringLiteral("rememberTranslationKey"));
        QVERIFY(key && apply && remember);
        QTRY_VERIFY(key->isVisible());
        QVERIFY(key->property("echoMode").toInt() != 0);
        QVERIFY(!remember->property("checked").toBool());
        QVERIFY(!apply->isEnabled());
        QVERIFY(key->setProperty("text", QStringLiteral("synthetic-gemini-key")));
        QTRY_VERIFY(apply->isEnabled());
        // The key row is initially hidden in the cloud-only layout. Wait for its new hit area.
        QSignalSpy frames(dialog, &QQuickWindow::frameSwapped);
        dialog->update();
        QTRY_VERIFY(!frames.isEmpty());
        click(apply);
        QTRY_VERIFY(connection.geminiSelected() && connection.connected());
        QVERIFY(key->property("text").toString().isEmpty());
        auto *test = dialog->findChild<QQuickItem *>(QStringLiteral("testChatGptTranslation"));
        QVERIFY(test && test->isVisible() && test->isEnabled());
        QVERIFY(!dialog->findChild<QQuickItem *>(QStringLiteral("privateChatTranslationSetting")));
        QVERIFY(!dialog->findChild<QQuickItem *>(QStringLiteral("geminiPrivateChatTranslationSetting")));
        auto *fallback = dialog->findChild<QQuickItem *>(QStringLiteral("geminiFallbackSetting"));
        auto *models = dialog->findChild<QQuickItem *>(QStringLiteral("chatGptModelPicker"));
        auto *usage = dialog->findChild<QQuickItem *>(QStringLiteral("geminiUsage"));
        QVERIFY(models && models->isEnabled() && models->property("count").toInt() >= 2);
        QVERIFY(usage && usage->isVisible() && usage->isEnabled());
        QVERIFY(fallback && fallback->isVisible() == !cloudOnly);
        frames.clear();
        dialog->update();
        QTRY_VERIFY(!frames.isEmpty());
        if (cloudOnly) {
            const auto receive = [&] {
                return translation.appendReceivedChat({QStringLiteral("Synthetic"), QStringLiteral("Wait at the east gate."),
                    cact::ChatChannel::Party, cact::MessageKind::Chat, cact::MessageOrigin::Server});
            };
            QVERIFY(receive());
            QTRY_COMPARE(server.requests.size(), 1);
            server.respond(0, R"({"candidates":[{"finishReason":"STOP","content":{"role":"model","parts":[{"text":"東門で待って。"}]}}]})");
            QTRY_COMPARE(history.index(0, 0).data(cact::ChatHistory::TranslationRole).toString(), QStringLiteral("東門で待って。"));
            connection.useGeminiKey(QStringLiteral("synthetic-replacement"), false);
            translation.setTranslationChannels(0);
            QVERIFY(receive());
            QVERIFY(history.index(1, 0).data(cact::ChatHistory::OriginalOnlyRole).toBool());
            QCOMPARE(server.requests.size(), 1);
        } else {
            click(fallback);
            QTRY_VERIFY(connection.geminiFallback());
        }
        auto *remove = dialog->findChild<QQuickItem *>(QStringLiteral("removeGeminiKey"));
        QVERIFY(remove);
        QTRY_VERIFY(remove->isVisible());
        frames.clear();
        dialog->update();
        QTRY_VERIFY(!frames.isEmpty());
        click(remove);
        QTRY_VERIFY(!connection.geminiSelected() && !connection.connected());
    }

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
        // The software renderer may return a pixel-sized image tagged as 1x.
        const auto toPixels = QTransform::fromScale(qreal(frame.width()) / window->width(),
                                                    qreal(frame.height()) / window->height());
        const auto rowBounds = toPixels.mapRect(item->mapRectToScene(item->boundingRect())).toAlignedRect();
        QVERIFY(frame.rect().contains(rowBounds));
        const QPoint rowEnd(rowBounds.right() - rowBounds.width() / 10, rowBounds.center().y());
        QVERIFY(qAbs(frame.pixelColor(middle).alpha() - 128) <= 2);
        QVERIFY(frame.pixelColor(rowEnd).alpha() > frame.pixelColor(middle).alpha());

        slider->forceActiveFocus();
        for (int i = 0; i < 10; ++i) {
            QTest::keyClick(slider->window(), Qt::Key_Left);
        }
        QTRY_COMPARE(preferences->backgroundOpacity(), 0.0);
        QVERIFY(preferences->messageBackground());
        QVERIFY(!row->isVisible() && !rows->isEnabled());
        const auto clear = window->grabWindow();
        QCOMPARE(clear.size(), frame.size());
        QCOMPARE(clear.pixelColor(middle).alpha(), 0);
        QCOMPARE(clear.pixelColor(rowEnd).alpha(), 0);
        bool hasText = false;
        for (int y = rowBounds.top(); y < rowBounds.bottom() && !hasText; ++y) {
            for (int x = rowBounds.left(); x < rowEnd.x(); ++x) {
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

    void desktopComposition()
    {
        if (!qEnvironmentVariableIntValue("CACT_TEST_DESKTOP_COMPOSITION"))
            QSKIP("Requires an isolated desktop with a compositor");

        // A transparent Qt frame can still be displayed as black by the OS.
        // Read one pixel inside two synthetic windows on the isolated desktop.
        cact::ChatHistory history;
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history);
        auto *window = manager.openWindow();
        QVERIFY(window);
        QTRY_VERIFY(window->isExposed());
        auto *preferences = window->findChild<cact::OverlayPreferences *>();
        QVERIFY(preferences);
        const auto center = window->geometry().center();
        QQuickWindow backdrop;
        backdrop.setFlags(Qt::Tool | Qt::FramelessWindowHint);
        backdrop.setColor(Qt::cyan);
        backdrop.resize(128, 128);
        backdrop.setPosition(center - QPoint(64, 64));
        backdrop.show();
        QTRY_VERIFY(backdrop.isExposed());
        window->raise();
        QTRY_VERIFY(backdrop.geometry().contains(center));
        const auto sample = [window, center] {
            auto *screen = window->screen();
            const auto point = center - screen->geometry().topLeft();
            const auto frame = screen->grabWindow(0, point.x(), point.y(), 1, 1).toImage();
            return frame.isNull() ? QColor() : QColor::fromRgb(frame.pixel(0, 0));
        };
        preferences->setBackgroundOpacity(1.0);
        QTRY_COMPARE(sample(), QColor("#17212c"));
        preferences->setBackgroundOpacity(0.0);
        QTRY_COMPARE(sample(), QColor(Qt::cyan));
        backdrop.setColor(Qt::magenta);
        QTRY_COMPARE(sample(), QColor(Qt::magenta));
    }

    void regionBackgroundOpacity()
    {
        // Render only the result window, without capturing a screen or running OCR.
        cact::ChatHistory history;
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history);
        cact::OverlayPreferences preferences({});
        preferences.setMessageBackground(true);
        const QVariantMap task{
            {QStringLiteral("status"), QString{}},
            {QStringLiteral("original"), QStringLiteral("Gate")},
            {QStringLiteral("translation"), QStringLiteral("門")},
        };
        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/cact/RegionResult.qml")));
        std::unique_ptr<QObject> result(component.createWithInitialProperties({
            {QStringLiteral("windowManager"), QVariant::fromValue(&manager)},
            {QStringLiteral("preferences"), QVariant::fromValue(&preferences)},
            {QStringLiteral("task"), task},
            {QStringLiteral("width"), 480},
        }));
        auto *window = qobject_cast<QQuickWindow *>(result.get());
        QVERIFY2(window, qPrintable(component.errorString()));
        window->show();
        QTRY_VERIFY(window->isExposed());
        // The height depends on text layout. Sample the margin of each frame.
        const auto marginAlpha = [window] {
            const auto frame = window->grabWindow();
            if (frame.isNull() || !frame.hasAlphaChannel() || frame.height() < 2)
                return -1;
            return frame.pixelColor(frame.width() / 2, frame.height() - 2).alpha();
        };
        QTRY_COMPARE(marginAlpha(), 0);
        preferences.setBackgroundOpacity(0.5);
        // 50% base with a 50% × 191/255 message layer over it.
        QTRY_VERIFY(qAbs(marginAlpha() - 175) <= 3);
        preferences.setMessageBackground(false);
        QTRY_VERIFY(qAbs(marginAlpha() - 128) <= 2);
        preferences.setMessageBackground(true);
        preferences.setBackgroundOpacity(0.0);
        QTRY_COMPARE(marginAlpha(), 0);
    }

    void sharedColorPicker()
    {
        cact::ChatHistory history;
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history);
        auto *window = manager.openWindow();
        QVERIFY(window);
        manager.showFirstSettings();
        auto *picker = window->findChild<QObject *>(QStringLiteral("overlayColorPicker"));
        auto *preferences = window->findChild<cact::OverlayPreferences *>();
        auto *original = window->findChild<QQuickItem *>(QStringLiteral("originalColorButton"));
        auto *translation = window->findChild<QQuickItem *>(QStringLiteral("translationColorButton"));
        auto *rows = window->findChild<QQuickItem *>(QStringLiteral("channelRows"));
        QVERIFY(picker && preferences && original && translation && rows);
        QTRY_VERIFY(original->window()->isExposed());
        QQuickItem *row = nullptr;
        QVERIFY(QMetaObject::invokeMethod(rows, "itemAt", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, 0)));
        QVERIFY(row);
        auto *channel = row->findChild<QQuickItem *>(QStringLiteral("channelColorButton"));
        QVERIFY(channel);
        const auto initial = preferences->settings();
        const auto select = [picker](QQuickItem *button, QColor before, QColor after, bool accept) {
            QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
            QTRY_VERIFY(picker->property("visible").toBool());
            QCOMPARE(picker->property("selectedColor").value<QColor>(), before);
            QVERIFY(picker->setProperty("selectedColor", after));
            QVERIFY(QMetaObject::invokeMethod(picker, accept ? "accept" : "reject"));
            QTRY_VERIFY(!picker->property("visible").toBool());
        };
        select(original, initial.originalColor, QColor("#ffaa11"), true);
        select(translation, initial.translationColor, QColor("#112233"), false);
        QCOMPARE(preferences->translationColor(), initial.translationColor);
        select(translation, initial.translationColor, QColor("#aabbcc"), true);
        select(channel, initial.colors[0], QColor("#336699"), true);
        QCOMPARE(preferences->originalColor(), QColor("#ffaa11"));
        QCOMPARE(preferences->translationColor(), QColor("#aabbcc"));
        QCOMPARE(preferences->settings().colors[0], QColor("#336699"));
        QCOMPARE(preferences->settings().colors[1], initial.colors[1]);
    }

    void latestButtonResumesLiveChat()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        cact::ChatLog log(profile.filePath(QStringLiteral("history")));
        QVERIFY(log.isOpen());
        cact::ChatHistory history;
        history.restoreChatLog(log);
        const auto append = [&history](int index) {
            return history.appendOriginal({QStringLiteral("Synthetic"), QStringLiteral("Synthetic chat %1").arg(index),
                                           cact::ChatChannel::World, cact::MessageKind::Chat, cact::MessageOrigin::Server});
        };
        for (int i = 0; i < 40; ++i)
            QVERIFY(append(i));
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history, profile.filePath(QStringLiteral("overlays.json")));
        auto *window = manager.openWindow();
        QVERIFY(window);
        QTRY_VERIFY(window->isExposed());
        auto *preferences = window->findChild<cact::OverlayPreferences *>();
        auto *view = window->findChild<QQuickItem *>(QStringLiteral("chatHistoryView"));
        auto *latest = window->findChild<QQuickItem *>(QStringLiteral("jumpToLatest"));
        QVERIFY(preferences && view && latest);
        preferences->setChannelVisible(static_cast<int>(cact::ChatChannel::World), true);
        QTRY_VERIFY(view->property("atYEnd").toBool());
        preferences->setHistoryMode(true);
        QTRY_VERIFY(latest->isVisible() && latest->isEnabled());
        QVERIFY(preferences->sourceModel() != &history);
        QTRY_COMPARE(preferences->rowCount(), 40);
        QVERIFY(QMetaObject::invokeMethod(view, "positionViewAtBeginning"));
        QTRY_VERIFY(!view->property("atYEnd").toBool());
        QVERIFY(append(40));
        QCOMPARE(preferences->rowCount(), 40);
        click(latest);
        QTRY_VERIFY(!preferences->historyMode());
        QCOMPARE(preferences->sourceModel(), &history);
        QTRY_COMPARE(preferences->rowCount(), 41);
        QTRY_VERIFY(view->property("atYEnd").toBool());
        QVERIFY(append(41));
        QTRY_COMPARE(view->property("count").toInt(), 42);
        QTRY_VERIFY(view->property("atYEnd").toBool());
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
        auto *copy = window->findChild<QQuickItem *>(QStringLiteral("copyOutgoingTranslation"));
        preview = window->findChild<QQuickItem *>(QStringLiteral("outgoingPreview"));
        QVERIFY(copy && preview);
        backend.response = QStringLiteral("The user message is: 門で集合");
        QVERIFY(draft->setProperty("text", QStringLiteral("門で集合")));
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        QTRY_COMPARE(backend.requests, 2);
        QTRY_VERIFY(!draft->property("readOnly").toBool());
        QVERIFY(insert.isEmpty());
        QVERIFY(!copy->isEnabled());
        QVERIFY(preview->property("text").toString().isEmpty());
        QCOMPARE(draft->property("text").toString(), QStringLiteral("門で集合"));
        backend.response = QStringLiteral("\"Meet at the gate.\"");
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        QTRY_COMPARE(backend.requests, 3);
        QTRY_COMPARE(insert.size(), 1);
        QCOMPARE(preview->property("text").toString(), QStringLiteral("Meet at the gate."));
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
