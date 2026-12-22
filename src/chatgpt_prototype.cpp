#include "chat_history.h"
#include "chat_rules.h"
#include "chat_translation.h"
#include "diagnostic_log.h"
#include "openai_connection.h"
#include "overlay.h"
#include "receive_pipe.h"
#include "term_dictionary.h"

#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QProcess>
#include <QQmlEngine>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QWindow>

#ifdef Q_OS_WIN
#include "windows_game_window.h"

#include <QAbstractNativeEventFilter>
#endif

#include <array>
#include <optional>

namespace {

#ifdef Q_OS_WIN
class WindowsComposerShortcut final : public QAbstractNativeEventFilter {
public:
    explicit WindowsComposerShortcut(cact::OverlayManager &windows)
        : windows_(windows)
    {
        active_ = this;
        focusHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
                                    &foregroundChanged, 0, 0, WINEVENT_OUTOFCONTEXT);
        if (focusHook_) {
            QCoreApplication::instance()->installNativeEventFilter(this);
            updateRegistration();
        } else {
            qCWarning(cact::activityLog, "Could not watch the foreground window for CACT shortcuts (%lu)", GetLastError());
        }
    }

    ~WindowsComposerShortcut() override
    {
        if (focusHook_) {
            UnhookWinEvent(focusHook_);
        }
        QCoreApplication::instance()->removeNativeEventFilter(this);
        unregisterShortcuts();
        active_ = nullptr;
    }

private:
    static void CALLBACK foregroundChanged(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD)
    {
        if (active_) {
            active_->updateRegistration();
        }
    }

    void updateRegistration()
    {
        if (!cact::isCodexAnimaWindow(GetForegroundWindow())) {
            unregisterShortcuts();
            return;
        }
        for (auto &key : shortcuts_) {
            if (!key.registered) {
                key.registered = RegisterHotKey(nullptr, key.id, key.modifiers | MOD_NOREPEAT, key.virtualKey);
                if (!key.registered) {
                    qCWarning(cact::activityLog, "Could not register Windows %s (%lu)", key.name, GetLastError());
                }
            }
        }
    }

    void unregisterShortcuts()
    {
        for (auto &key : shortcuts_) {
            if (key.registered) {
                if (!UnregisterHotKey(nullptr, key.id)) {
                    qCWarning(cact::activityLog, "Could not unregister Windows %s (%lu)", key.name, GetLastError());
                }
                key.registered = false;
            }
        }
    }

    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override
    {
        // Qt's Win32 event loop uses the generic type for messages queued to the thread.
        if (eventType != "windows_generic_MSG" && eventType != "windows_dispatcher_MSG") {
            return false;
        }
        const auto &event = *static_cast<const MSG *>(message);
        if (event.hwnd || event.message != WM_HOTKEY) {
            return false;
        }
        for (const auto &key : shortcuts_) {
            if (!key.registered || event.wParam != static_cast<WPARAM>(key.id)) {
                continue;
            }
            unregisterShortcuts();
            if (const auto game = GetForegroundWindow(); cact::isCodexAnimaWindow(game)) {
                qCInfo(cact::activityLog, "Windows %s opened the outgoing composer", key.name);
                windows_.showFirstComposer(reinterpret_cast<WId>(game), key.gameDraft);
            }
            updateRegistration();
            if (result) {
                *result = 0;
            }
            return true;
        }
        return false;
    }

    struct Shortcut {
        int id;
        UINT modifiers;
        UINT virtualKey;
        const char *name;
        bool gameDraft;
        bool registered = false;
    };
    std::array<Shortcut, 2> shortcuts_{{
        {1, MOD_CONTROL, VK_RETURN, "Ctrl+Enter", true},
        {2, MOD_CONTROL | MOD_SHIFT, VK_F8, "Ctrl+Shift+F8", false},
    }};
    static inline WindowsComposerShortcut *active_ = nullptr;
    cact::OverlayManager &windows_;
    HWINEVENTHOOK focusHook_ = nullptr;
};
#endif

QString captureStatus(QByteArrayView status)
{
    if (status == "waiting_game") {
        return QObject::tr("Codex Animaのゲーム画面を待っています。");
    }
    if (status == "multiple_windows") {
        return QObject::tr("受信対象のCodex Animaを1つだけ開いてください。");
    }
    if (status == "waiting_connection") {
        return QObject::tr("ゲームの受信接続を待っています。");
    }
    if (status == "searching_frames") {
        return QObject::tr("受信を開始しました。ゲームのチャット形式を照合しています。");
    }
    if (status == "receiving") {
        return QObject::tr("ゲームのチャットを受信しています。");
    }
    if (status == "npcap_missing") {
        return QObject::tr("Npcapを公式サイトからインストールし、CACTを起動し直してください。");
    }
    if (status == "capture_error") {
        return QObject::tr("受信を開始できません。Npcapのアクセス権と、ゲームの接続を確認してください。");
    }
    return {};
}

} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
#ifdef Q_OS_WIN
    QQuickWindow::setDefaultAlphaBuffer(true);
#endif
    QCoreApplication::setApplicationName(QStringLiteral("CACT-Windows-Prototype"));
    qunsetenv("OPENAI_API_KEY");

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("CACT Windows ChatGPT prototype"));
    parser.addHelpOption();
    const QCommandLineOption demoOption(QStringLiteral("demo"), QStringLiteral("Show synthetic chat without packet capture."));
    const QCommandLineOption connectionTestOption(QStringLiteral("chatgpt-test"),
        QStringLiteral("Test ChatGPT sign-in and translation with a separate profile."));
    const QCommandLineOption smokeOption(QStringLiteral("self-test"), QStringLiteral("Check startup with a built-in synthetic message."));
    const QCommandLineOption historyOption(QStringLiteral("chat-log"), QStringLiteral("Save and restore public chat locally."));
    parser.addOptions({demoOption, connectionTestOption, smokeOption, historyOption});
    parser.process(app);
    const bool selfTest = parser.isSet(smokeOption);
    const bool connectionTest = !selfTest && parser.isSet(connectionTestOption);
    const bool demo = selfTest || connectionTest || parser.isSet(demoOption);
    std::optional<QTemporaryDir> testDirectory;
    if (selfTest) {
        testDirectory.emplace();
        if (!testDirectory->isValid()) {
            return 1;
        }
    }
    const auto profilePath = selfTest ? testDirectory->path()
        : QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    const auto dataPath = selfTest ? testDirectory->path()
        : QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (profilePath.isEmpty() || dataPath.isEmpty()) {
        return 1;
    }

    const auto testProfileName = QStringLiteral("chatgpt-test");
    const QDir profile(connectionTest ? QDir(profilePath).filePath(testProfileName) : profilePath);
    const QDir data(connectionTest ? QDir(dataPath).filePath(testProfileName) : dataPath);
    cact::DiagnosticLog diagnostics(data.filePath(QStringLiteral("cact.log")));
    if (connectionTest) {
        qCInfo(cact::activityLog, "CACT ChatGPT connection test profile started");
    }
    qCInfo(cact::activityLog, "CACT ChatGPT prototype started (input: %s, OAuth: 2)", demo ? "synthetic" : "Npcap");
    const auto error = cact::initializeChatRules(profile.filePath(QStringLiteral("chat-translation.json")), true);
    if (!error.isEmpty()) {
        qCWarning(cact::activityLog, "Using bundled chat rules");
    }

    const QDir applicationDirectory(QCoreApplication::applicationDirPath());
    const auto dictionaryName = QStringLiteral("local-terms.sqlite");
    const auto profileDictionary = profile.filePath(dictionaryName);
    std::optional<cact::TermDictionary> dictionary;
    if (QFileInfo::exists(profileDictionary)) {
        dictionary = cact::TermDictionary::load(profileDictionary);
        if (!dictionary) {
            qCWarning(cact::activityLog, "Could not load the user's terminology dictionary. Trying the bundled dictionary.");
        }
    }
    if (!dictionary) {
        dictionary = cact::TermDictionary::load(applicationDirectory.filePath(dictionaryName));
    }
    if (dictionary) {
        qCInfo(cact::activityLog, "Loaded the CACT SQLite terminology dictionary");
    } else {
        qCWarning(cact::activityLog, "SQLite terminology dictionary unavailable. Using the chat rules.");
        dictionary.emplace();
    }
    cact::OpenAiConnection connection(profile.path(), applicationDirectory.filePath(QStringLiteral("cact-openai-connection.py")),
                                     nullptr, true);
    connection.backend()->setDictionary(*dictionary);
    cact::ChatHistory history;
    std::optional<cact::ChatLog> savedChat;
    const QSettings historySettings(profile.filePath(QStringLiteral("chat-history.ini")), QSettings::IniFormat);
    if (!demo && (parser.isSet(historyOption) || historySettings.value(QStringLiteral("enabled"), false).toBool())) {
        savedChat.emplace(data.filePath(QStringLiteral("chat-history")));
        if (savedChat->isOpen()) {
            history.restoreChatLog(*savedChat, [&dictionary](QStringView original, QStringView translated) {
                const auto local = cact::translateGameChat(original, &*dictionary);
                return local.isEmpty() ? cact::localizeDungeonAbbreviations(translated, original) : local;
            });
        }
    }
    cact::ChatTranslation translation(history, *connection.backend(), &*dictionary, nullptr,
                                      cact::ChatTranslation::Routing::ChatGptOnly);
    translation.setPrivateChatTranslationEnabled(connection.privateChatTranslationEnabled());
    QObject::connect(&connection, &cact::OpenAiConnection::privateChatTranslationChanged, &translation,
                     &cact::ChatTranslation::setPrivateChatTranslationEnabled);
    QQmlEngine engine;
    cact::OverlayManager windows(engine, history, profile.filePath(QStringLiteral("overlays.json")),
                                 demo, connection.backend(), 0, &connection);
    if (connectionTest) {
        windows.showOpenAiConnection();
        auto *dialog = windows.findChild<QWindow *>(QStringLiteral("openAiConnectionWindow"));
        if (!dialog) {
            qCWarning(cact::activityLog, "Could not open the ChatGPT connection test dialog");
            return 1;
        }
        dialog->setTitle(QObject::tr("CACT · ChatGPT接続テスト"));
        connection.restore(true, {});
        return app.exec();
    }
    if (!windows.restoreWindows()) {
        return 1;
    }
    windows.showFirstSettings();

    if (selfTest) {
        windows.showFirstComposer();
        if (!windows.findChild<QObject *>(QStringLiteral("outgoingDraft"))) {
            return 3;
        }
        windows.closeComposer();
        if (!translation.appendReceivedChat({QStringLiteral("Synthetic"), QStringLiteral("gracias"),
                                             cact::ChatChannel::World, cact::MessageKind::Chat, cact::MessageOrigin::Synthetic}) ||
            history.index(0, 0).data(cact::ChatHistory::TranslationRole).toString() != QStringLiteral("ありがとう")) {
            return 2;
        }
        if (!translation.appendReceivedChat({QStringLiteral("Synthetic"), QStringLiteral("/all 해오름 칼바람 필미 하실 분"),
                                             cact::ChatChannel::World, cact::MessageKind::Chat, cact::MessageOrigin::Synthetic}) ||
            history.index(1, 0).data(cact::ChatHistory::TranslationRole).toString() !=
                QStringLiteral("日の出の山・烈風の谷のフィールドミッションに行く方募集")) {
            return 4;
        }
        QTimer::singleShot(100, &app, &QCoreApplication::quit);
        return app.exec();
    }

    connection.restore(true, {});
    if (demo) {
        windows.setReceiveStatus(QObject::tr("設定画面の「合成メッセージを追加」で翻訳を試せます。"));
        QObject::connect(&windows, &cact::OverlayManager::sampleRequested, &app, [&translation] {
            static_cast<void>(translation.appendReceivedChat({QStringLiteral("Synthetic"),
                QStringLiteral("The north gate is open. Bring two blue flags."),
                cact::ChatChannel::World, cact::MessageKind::Chat, cact::MessageOrigin::Synthetic}));
        });
        return app.exec();
    }

#ifdef Q_OS_WIN
    WindowsComposerShortcut outgoingShortcut(windows);
#endif
    QProcess capture;
    cact::ReceivePipe receiver([&translation](cact::ChatEvent event) {
        static_cast<void>(translation.appendReceivedChat(std::move(event)));
    }, cact::ReceivePipe::Mode::PublicChatLines);
    QByteArray pendingStatus;
    bool stoppedWithStatus = false;
    const auto readStatus = [&] {
        pendingStatus += capture.readAllStandardError();
        if (pendingStatus.size() > 4096) {
            pendingStatus.clear();
            return;
        }
        for (auto end = pendingStatus.indexOf('\n'); end >= 0; end = pendingStatus.indexOf('\n')) {
            const auto line = pendingStatus.first(end).trimmed();
            pendingStatus.remove(0, end + 1);
            if (const auto status = captureStatus(line); !status.isEmpty()) {
                windows.setReceiveStatus(status);
                qCInfo(cact::activityLog, "Windows receive status (%s)", line.constData());
                stoppedWithStatus = line == "npcap_missing";
            }
        }
    };
    QObject::connect(&capture, &QProcess::readyReadStandardError, &app, readStatus);
    QObject::connect(&capture, &QProcess::readyReadStandardOutput, &app, [&] {
        if (!receiver.feedPublicChatLines(capture.readAllStandardOutput())) {
            stoppedWithStatus = true;
            windows.setReceiveStatus(QObject::tr("受信データの形式を確認できず、受信を終了しました。"));
            capture.kill();
        }
    });
    QObject::connect(&capture, &QProcess::finished, &app, [&](int, QProcess::ExitStatus) {
        readStatus();
        if (!stoppedWithStatus) {
            windows.setReceiveStatus(QObject::tr("受信が停止しました。CACTを起動し直してください。"));
        }
    });
    QObject::connect(&capture, &QProcess::errorOccurred, &app, [&](QProcess::ProcessError status) {
        if (status == QProcess::FailedToStart) {
            windows.setReceiveStatus(QObject::tr("同じフォルダーのゲーム受信プログラムを起動できませんでした。"));
        }
    });
    capture.start(applicationDirectory.filePath(QStringLiteral("cact-windows-chat-capture.exe")), QStringList{});
    const auto result = app.exec();
    capture.disconnect(&app);
    if (capture.state() != QProcess::NotRunning) {
        capture.kill();
        capture.waitForFinished(1000);
    }
    return result;
}
