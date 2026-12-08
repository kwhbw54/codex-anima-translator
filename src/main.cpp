#include "chat_history.h"
#include "overlay.h"
#include "synthetic_replay.h"

#include <QGuiApplication>
#include <QQmlApplicationEngine>

#include <cstdio>
#include <unistd.h>

int main(int argc, char *argv[])
{
    if (geteuid() == 0) {
        std::fputs("Run the CACT overlay as an unprivileged user.\n", stderr);
        return 1;
    }

    QGuiApplication app(argc, argv);
    cact::ChatHistory history;
    if (!cact::replaySyntheticChat(history)) {
        return 1;
    }
    QQmlApplicationEngine engine;
    if (!cact::loadOverlay(engine, history)) {
        return 1;
    }
    return app.exec();
}
