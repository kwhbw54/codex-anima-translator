#include "chat_history.h"
#include "overlay.h"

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
    QQmlApplicationEngine engine;
    if (!cact::loadSyntheticOverlay(engine, history)) {
        return 1;
    }
    return app.exec();
}
