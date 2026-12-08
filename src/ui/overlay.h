#pragma once

#include <QQmlComponent>
#include <QQuickWindow>

class QQmlEngine;

namespace cact {

class ChatHistory;

class OverlayManager final : public QObject {
    Q_OBJECT

public:
    OverlayManager(QQmlEngine &engine, ChatHistory &history);

    Q_INVOKABLE QQuickWindow *openWindow();

private:
    QQmlComponent windowComponent_;
    ChatHistory &history_;
};

} // namespace cact
