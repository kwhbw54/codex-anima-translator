#include "overlay.h"

#include "chat_history.h"

#include <QQmlEngine>
#include <QUrl>

#include <memory>

namespace cact {

OverlayManager::OverlayManager(QQmlEngine &engine, ChatHistory &history)
    : windowComponent_(&engine, QUrl(QStringLiteral("qrc:/cact/Overlay.qml")))
    , history_(history)
{
}

QQuickWindow *OverlayManager::openWindow()
{
    const QVariantMap properties{
        {QStringLiteral("chatHistory"), QVariant::fromValue(&history_)},
        {QStringLiteral("windowManager"), QVariant::fromValue(this)},
    };
    std::unique_ptr<QObject> object(windowComponent_.createWithInitialProperties(properties));
    auto *window = qobject_cast<QQuickWindow *>(object.get());
    if (!window) {
        qWarning("Could not create the CACT overlay window");
        return nullptr;
    }

    QQmlEngine::setObjectOwnership(window, QQmlEngine::CppOwnership);
    window->QObject::setParent(this);
    connect(window, &QQuickWindow::closing, window, [window] { window->deleteLater(); });
    object.release();
    window->show();
    return window;
}

} // namespace cact
