#include "chat_history.h"
#include "chat_translation.h"
#include "ollama_translation.h"
#include "overlay.h"
#include "receive_pipe.h"
#include "synthetic_replay.h"

#include <QCommandLineParser>
#include <QGuiApplication>
#include <QQmlEngine>
#include <QStandardPaths>

#include <chrono>
#include <cstdio>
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
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("CACT chat overlay"));
    parser.addHelpOption();
    const QCommandLineOption ollamaOption(QStringLiteral("ollama"),
                                          QStringLiteral("Translate synthetic samples through local Ollama."));
    const QCommandLineOption modelOption(
        QStringLiteral("ollama-model"), QStringLiteral("Use this model for synthetic samples or screen chat."),
        QStringLiteral("name"), QStringLiteral("qwen2.5:3b"));
    const QCommandLineOption portOption(QStringLiteral("ollama-port"),
                                        QStringLiteral("Ollama port on 127.0.0.1."), QStringLiteral("port"),
                                        QString::number(Ollama::DefaultPort));
    const QCommandLineOption timeoutOption(QStringLiteral("ollama-timeout-ms"),
                                           QStringLiteral("Total timeout for a translation, including queue time."),
                                           QStringLiteral("ms"), QString::number(Ollama::DefaultTimeout.count()));
    const QCommandLineOption dictionaryOption(QStringLiteral("dictionary"),
                                              QStringLiteral("Read terminology hints from this CACT SQLite dictionary."),
                                              QStringLiteral("file"));
    const QCommandLineOption receiveOption(QStringLiteral("receive-stdin"),
                                           QStringLiteral("Read CACT receive records from a pipe and display originals."));
    const QCommandLineOption publicChatOption({QStringLiteral("receive-public-chat-stdin"),
                                               QStringLiteral("receive-ocr-stdin")},
                                              QStringLiteral("Translate verified public chat from a local text pipe."));
    const QCommandLineOption moveOption(QStringLiteral("move-overlay"),
                                       QStringLiteral("Start with the first overlay ready to drag."));
    parser.addOptions({ollamaOption, modelOption, portOption, timeoutOption, dictionaryOption, receiveOption,
                       publicChatOption, moveOption});
    parser.process(app);

    const bool pipeInput = parser.isSet(receiveOption);
    const bool publicChatInput = parser.isSet(publicChatOption);
    const bool moveFirst = parser.isSet(moveOption);
    const bool useOllama = publicChatInput || parser.isSet(ollamaOption) || parser.isSet(modelOption);
    if (pipeInput && (useOllama || parser.isSet(portOption) || parser.isSet(timeoutOption) ||
                      parser.isSet(dictionaryOption))) {
        std::fputs("Use --receive-stdin alone for original-only TCP records.\n", stderr);
        return 1;
    }
    if (pipeInput || publicChatInput) {
        const struct rlimit noCore {0, 0};
        if (::setrlimit(RLIMIT_CORE, &noCore) != 0) {
            std::fputs("Could not disable receive process core dumps.\n", stderr);
            return 1;
        }
    }
    cact::ChatHistory history;
    QQmlEngine engine;
    const auto settingsDirectory = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    const auto path = settingsDirectory.isEmpty() ? QString{} : settingsDirectory + QStringLiteral("/overlays.json");
    cact::OverlayManager windows(engine, history, path, !pipeInput && !publicChatInput);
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

    std::unique_ptr<cact::TranslationBackend> backend;
    if (useOllama) {
        const auto model = parser.value(modelOption);
        const auto port = parser.value(portOption).toUShort();
        const auto timeout = std::chrono::milliseconds(parser.value(timeoutOption).toInt());
        if (!Ollama::isLocalModelName(model) || port == 0 || timeout.count() <= 0 || timeout > Ollama::MaxTimeout) {
            std::fputs("Specify a local Ollama model, a port from 1 to 65535 and a timeout from 1 to 60000 ms.\n",
                       stderr);
            return 1;
        }
        cact::TermDictionary dictionary;
        if (parser.isSet(dictionaryOption)) {
            if (auto loaded = cact::TermDictionary::load(parser.value(dictionaryOption))) {
                dictionary = std::move(*loaded);
            } else {
                std::fputs("CACT dictionary unavailable. Translating without terminology hints.\n", stderr);
            }
        }
        backend = std::make_unique<Ollama>(model, port, timeout, std::move(dictionary));
    } else {
        backend = std::make_unique<cact::SyntheticTranslationBackend>();
    }

    cact::ChatTranslation translation(history, *backend);
    if (publicChatInput) {
        cact::ReceivePipe input([&translation](cact::ChatEvent event) {
            static_cast<void>(translation.appendPublicChat(std::move(event)));
        }, cact::ReceivePipe::Mode::PublicChatLines);
        if (!input.start(STDIN_FILENO)) {
            std::fputs("CACT public chat requires a read-only pipe on standard input.\n", stderr);
            return 1;
        }
        return windows.restoreWindows(moveFirst) ? app.exec() : 1;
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
