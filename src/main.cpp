#include "settings_migration.h"
#include "chat_history.h"
#include "chat_rules.h"
#include "chat_translation.h"
#include "diagnostic_log.h"
#include "ollama_translation.h"
#include "openai_connection.h"
#include "overlay.h"
#include "receive_pipe.h"
#include "synthetic_replay.h"

#include <QCommandLineParser>
#include <QDir>
#include <QGuiApplication>
#include <QQmlEngine>
#include <QSettings>
#include <QStandardPaths>

#include <chrono>
#include <cstdio>
#include <limits>
#include <memory>
#include <sys/resource.h>
#include <utility>
#include <unistd.h>

int main(int argc, char *argv[])
{
    if (geteuid() == 0) {
        std::fputs("Run the CACT overlay as an unprivileged user.\n", stderr);
        return 1;
    }

    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("CACT"));

    using Ollama = cact::OllamaTranslationBackend;
    QCoreApplication::setApplicationVersion(cact::DiagnosticLog::version());
    QCommandLineParser parser;
    parser.addVersionOption();
    parser.setApplicationDescription(QStringLiteral("CACT chat overlay"));
    parser.addHelpOption();
    const QCommandLineOption ollamaOption(QStringLiteral("ollama"),
                                          QStringLiteral("Translate synthetic samples through local Ollama."));
    const QCommandLineOption noOllamaOption(QStringLiteral("no-ollama"),
        QStringLiteral("Skip unavailable local inference for live chat. Keep rules and the configured fallback."));
    const QCommandLineOption modelOption(
        QStringLiteral("ollama-model"), QStringLiteral("Use this local Ollama model for translation."),
        QStringLiteral("name"), QStringLiteral("qwen2.5:3b"));
    const QCommandLineOption portOption(QStringLiteral("ollama-port"),
                                        QStringLiteral("Ollama port on 127.0.0.1."), QStringLiteral("port"),
                                        QString::number(Ollama::DefaultPort));
    const QCommandLineOption timeoutOption(QStringLiteral("ollama-timeout-ms"),
                                           QStringLiteral("Total timeout for a translation, including queue time."),
                                           QStringLiteral("ms"), QString::number(Ollama::DefaultTimeout.count()));
    const QCommandLineOption keepLoadedOption(QStringLiteral("ollama-keep-loaded"),
                                              QStringLiteral("Keep the local Ollama model loaded after requests."));
    const QCommandLineOption dictionaryOption(QStringLiteral("dictionary"),
                                              QStringLiteral("Read terminology hints from this CACT SQLite dictionary."),
                                              QStringLiteral("file"));
    const QCommandLineOption chatRulesOption(QStringLiteral("chat-rules"),
                                             QStringLiteral("Read editable chat terminology and rules from this JSON file."),
                                             QStringLiteral("file"));
    const QCommandLineOption fallbackOption(
        QStringLiteral("openai-fallback"),
        QStringLiteral("Allow the configured OpenAI fallback for filtered live chat."));
    const QCommandLineOption receiveOption(QStringLiteral("receive-stdin"),
                                           QStringLiteral("Read CACT receive records from a pipe and display originals."));
    const QCommandLineOption publicChatOption(QStringLiteral("receive-public-chat-stdin"),
                                              QStringLiteral("Translate filtered chat from a local text pipe."));
    const QCommandLineOption screenOption(QStringLiteral("receive-ocr-stdin"),
                                          QStringLiteral("Translate public chat read from the game screen."));
    const QCommandLineOption chatLogOption(QStringLiteral("chat-log"),
                                           QStringLiteral("Keep 365 days of public chat locally and restore recent messages."));
    const QCommandLineOption moveOption(QStringLiteral("move-overlay"),
                                       QStringLiteral("Start with the first overlay ready to drag."));
    const QCommandLineOption gameWindowOption(QStringLiteral("game-window"),
                                             QStringLiteral("X11 game window for the composer and draft-paste shortcuts."),
                                             QStringLiteral("id"));
    parser.addOptions({ollamaOption, noOllamaOption, modelOption, portOption, timeoutOption, keepLoadedOption, dictionaryOption, chatRulesOption,
                       fallbackOption, receiveOption, publicChatOption, screenOption, chatLogOption, moveOption, gameWindowOption});
    parser.process(app);

    const bool pipeInput = parser.isSet(receiveOption);
    const bool screenInput = parser.isSet(screenOption);
    const bool translatedChatInput = screenInput || parser.isSet(publicChatOption);
    const bool moveFirst = parser.isSet(moveOption);
    const bool useOllama = translatedChatInput || parser.isSet(ollamaOption) || parser.isSet(modelOption) ||
        parser.isSet(keepLoadedOption);
    const bool useOpenAiFallback = parser.isSet(fallbackOption);
    const bool noOllama = parser.isSet(noOllamaOption);
    if (noOllama && (!translatedChatInput || parser.isSet(ollamaOption) || parser.isSet(portOption) ||
                     parser.isSet(modelOption) || parser.isSet(keepLoadedOption) || parser.isSet(timeoutOption))) {
        std::fputs("Use --no-ollama only for live chat without Ollama options.\n", stderr);
        return 1;
    }
    if (useOpenAiFallback && !translatedChatInput) {
        std::fputs("OpenAI fallback requires --receive-public-chat-stdin or --receive-ocr-stdin.\n", stderr);
        return 1;
    }
    WId gameWindow = 0;
    if (parser.isSet(gameWindowOption)) {
        bool valid = false;
        const auto id = parser.value(gameWindowOption).toULongLong(&valid, 0);
        if (!valid || id == 0 || id > std::numeric_limits<quint32>::max()) {
            std::fputs("Specify a valid X11 game window ID.\n", stderr);
            return 1;
        }
        gameWindow = static_cast<WId>(id);
    }
    if (pipeInput && (useOllama || parser.isSet(portOption) || parser.isSet(timeoutOption) ||
                      parser.isSet(dictionaryOption))) {
        std::fputs("Use --receive-stdin alone for original-only TCP records.\n", stderr);
        return 1;
    }
    if (pipeInput || useOllama) {
        const struct rlimit noCore {0, 0};
        if (::setrlimit(RLIMIT_CORE, &noCore) != 0) {
            std::fputs("Could not disable receive process core dumps.\n", stderr);
            return 1;
        }
    }
    cact::DiagnosticLog diagnostics(cact::DiagnosticLog::defaultPath());
    if (!diagnostics.isEnabled()) {
        std::fputs("CACT could not open its diagnostic log.\n", stderr);
    }
    qCInfo(cact::activityLog, "CACT started (input: %s, translation: %s)",
           screenInput ? "screen OCR" : translatedChatInput ? "packet chat pipe" : pipeInput ? "receive pipe" : "synthetic",
           noOllama ? "rules and configured fallback" : useOllama ? "Ollama" : pipeInput ? "none" : "synthetic");
    QObject::connect(&app, &QCoreApplication::aboutToQuit, [] {
        qCInfo(cact::activityLog, "CACT stopped");
    });

    const auto settingsDirectory = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QQmlEngine engine;
    if (!cact::prepareSettings(engine, settingsDirectory))
        return 1;
    std::unique_ptr<cact::TranslationBackend> backend;
    auto openAiKey = qgetenv("OPENAI_API_KEY");
    qunsetenv("OPENAI_API_KEY");
    std::unique_ptr<cact::OpenAiConnection> openAi;
    if (translatedChatInput) {
        openAi = std::make_unique<cact::OpenAiConnection>(settingsDirectory,
            QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("cact-openai-connection.py")));
    }
    if (useOllama) {
        const bool explicitRules = parser.isSet(chatRulesOption);
        auto rulesFile = parser.value(chatRulesOption);
        if (!explicitRules && !settingsDirectory.isEmpty()) {
            rulesFile = QDir(settingsDirectory).filePath(QStringLiteral("chat-translation.json"));
        }
        const auto error = cact::initializeChatRules(rulesFile, !explicitRules);
        if (!error.isEmpty()) {
            qCWarning(cact::activityLog, "Using bundled chat rules: %s", qPrintable(error));
        } else if (!rulesFile.isEmpty()) {
            qCInfo(cact::activityLog, "Editable chat rules loaded");
        }
    }
    std::unique_ptr<cact::ChatLog> chatLog;
    cact::ChatHistory history;
    if (pipeInput || translatedChatInput) {
        const auto historySettingsPath = QDir(settingsDirectory).filePath(QStringLiteral("chat-history.ini"));
        const QSettings historySettings(historySettingsPath, QSettings::IniFormat);
        const bool saveChat = parser.isSet(chatLogOption) ||
            (!settingsDirectory.isEmpty() && historySettings.value(QStringLiteral("enabled"), false).toBool());
        if (saveChat) {
            const auto dataDirectory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
            if (!dataDirectory.isEmpty()) {
                chatLog = std::make_unique<cact::ChatLog>(
                    QDir(dataDirectory).filePath(QStringLiteral("chat-history")),
                    !settingsDirectory.isEmpty() &&
                        historySettings.value(QStringLiteral("includePartyGuildWhisper"), false).toBool());
            }
        }
    }
    const auto path = settingsDirectory.isEmpty() ? QString{} : settingsDirectory + QStringLiteral("/overlays.json");
    cact::TermDictionary *chatTerms = nullptr;
    if (useOllama) {
        const auto model = parser.value(modelOption);
        const auto port = parser.value(portOption).toUShort();
        const auto timeout = std::chrono::milliseconds(parser.value(timeoutOption).toInt());
        if (!Ollama::isLocalModelName(model) || port == 0 || timeout.count() <= 0 || timeout > Ollama::MaxTimeout) {
            std::fputs("Specify a local Ollama model, a port from 1 to 65535 and a timeout from 1 to 60000 ms.\n",
                       stderr);
            return 1;
        }
        if (!noOllama) {
            qCInfo(cact::activityLog, "Ollama model selected (%s)", qPrintable(model));
        }
        cact::TermDictionary dictionary;
        if (parser.isSet(dictionaryOption)) {
            if (auto loaded = cact::TermDictionary::load(parser.value(dictionaryOption))) {
                dictionary = std::move(*loaded);
            } else {
                qCWarning(cact::activityLog, "CACT dictionary unavailable. Translating without terminology hints.");
            }
        }
        if (translatedChatInput && !settingsDirectory.isEmpty()) {
            dictionary.loadLearnedDungeonAliases(QDir(settingsDirectory).filePath(QStringLiteral("learned-dungeon-aliases.json")));
        }
        auto ollama = std::make_unique<Ollama>(model, noOllama ? quint16{0} : port, timeout, std::move(dictionary),
                                               parser.isSet(keepLoadedOption));
        if (useOpenAiFallback && !openAi->localModel()->active() && !openAi->geminiSelected()) {
            ollama->preload();
        }
        chatTerms = &ollama->dictionary();
        backend = std::move(ollama);
    } else if (!pipeInput) {
        backend = std::make_unique<cact::SyntheticTranslationBackend>();
    }
    if (openAi && chatTerms) {
        openAi->setDictionary(*chatTerms);
    }
    if (chatLog && chatLog->isOpen()) {
        if (translatedChatInput) {
            history.restoreChatLog(*chatLog, cact::formatArchivedChat);
        } else {
            history.restoreChatLog(*chatLog);
        }
        qCInfo(cact::activityLog, "Local chat history restored (%d entries)", history.rowCount());
    }

    cact::OverlayManager windows(engine, history, path, !pipeInput && !translatedChatInput,
                                 useOllama ? backend.get() : nullptr, gameWindow, openAi.get());
    if (pipeInput) {
        cact::ReceivePipe input([&history](cact::ChatEvent event) {
            static_cast<void>(history.appendOriginal(std::move(event)));
        });
        if (!input.start(STDIN_FILENO)) {
            std::fputs("CACT receive input requires a read-only pipe on standard input.\n", stderr);
            return 1;
        }
        return windows.restoreWindows(moveFirst) ? app.exec() : 1;
    }

    cact::ChatTranslation translation(history, *backend, chatTerms, openAi ? openAi->backend() : nullptr);
    if (translatedChatInput) {
        windows.bindTranslationFilters(translation);
        openAi->bindTranslation(translation);
        QObject::connect(&windows, &cact::OverlayManager::archiveRowsChanged, &translation, [&windows, &translation] {
            translation.retryViewedChat(windows.viewedArchiveRows());
        });
        cact::ReceivePipe input([&translation](cact::ChatEvent event) {
            static_cast<void>(translation.appendReceivedChat(std::move(event)));
        }, cact::ReceivePipe::Mode::PublicChatLines);
        if (!input.start(STDIN_FILENO)) {
            std::fputs("CACT live chat requires a read-only pipe on standard input.\n", stderr);
            return 1;
        }
        if (!windows.restoreWindows(moveFirst)) {
            return 1;
        }
        openAi->restore(useOpenAiFallback, openAiKey);
        openAiKey.clear();
        if (chatLog && chatLog->isOpen()) {
            translation.retryRestoredChat();
        }
        return app.exec();
    }

    unsigned int nextSample = 0;
    if (useOllama) {
        // Start with one English and one Korean sample to avoid a burst of requests on startup.
        if (!cact::appendSyntheticSample(translation, nextSample++) ||
            !cact::appendSyntheticSample(translation, nextSample++)) {
            return 1;
        }
    } else if (!cact::replaySyntheticChat(translation)) {
        return 1;
    }
    QObject::connect(&windows, &cact::OverlayManager::sampleRequested, &translation, [&translation, &nextSample] {
        if (cact::appendSyntheticSample(translation, nextSample)) {
            ++nextSample;
        }
    });
    if (!windows.restoreWindows(moveFirst)) {
        return 1;
    }
    return app.exec();
}
