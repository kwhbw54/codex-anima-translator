#include "chat_history.h"
#include "chat_translation.h"
#include "overlay.h"
#include "synthetic_replay.h"

#include <QGuiApplication>
#include <QQmlEngine>
#include <QStandardPaths>

#include <cstdio>
#include <unistd.h>

int main(int argc, char *argv[])
{
    if (geteuid() == 0) {
        std::fputs("Run the CACT overlay as an unprivileged user.\n", stderr);
        return 1;
    }

    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("CACT"));
    cact::ChatHistory history;
    cact::SyntheticTranslationBackend backend;
    cact::ChatTranslation translation(history, backend);
    if (!cact::replaySyntheticChat(translation)) {
        return 1;
    }
    QQmlEngine engine;
    const auto settingsDirectory = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    const auto path = settingsDirectory.isEmpty() ? QString{} : settingsDirectory + QStringLiteral("/overlays.json");
    cact::OverlayManager windows(engine, history, path);
    unsigned int nextSample = 0;
    QObject::connect(&windows, &cact::OverlayManager::sampleRequested, &app, [&translation, &nextSample] {
        if (cact::appendSyntheticSample(translation, nextSample)) {
            ++nextSample;
        }
    });
    if (!windows.restoreWindows()) {
        return 1;
    }
    return app.exec();
}
