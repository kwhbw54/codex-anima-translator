#include "overlay.h"

#include "chat_history.h"

#include <QQmlApplicationEngine>
#include <QUrl>

namespace cact {

bool loadOverlay(QQmlApplicationEngine &engine, ChatHistory &history)
{
    engine.setInitialProperties({{QStringLiteral("chatHistory"), QVariant::fromValue(&history)}});
    engine.load(QUrl(QStringLiteral("qrc:/cact/Overlay.qml")));
    return !engine.rootObjects().isEmpty();
}

} // namespace cact
