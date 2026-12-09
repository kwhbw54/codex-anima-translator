#pragma once

#include <QQmlComponent>
#include <QQuickWindow>
#include <QTimer>

#include "overlay_preferences.h"

class QQmlEngine;

namespace cact {

class ChatHistory;

class OverlayManager final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool x11 READ x11 CONSTANT)

public:
    OverlayManager(QQmlEngine &engine, ChatHistory &history, QString settingsPath = {},
                   bool syntheticInput = true);

    [[nodiscard]] bool restoreWindows(bool moveFirst = false);
    [[nodiscard]] bool x11() const;
    void saveSettings();
    Q_INVOKABLE QQuickWindow *openWindow();
    Q_INVOKABLE void showSettings(QQuickWindow *window);
    Q_INVOKABLE void addOverlay();
    Q_INVOKABLE void closeWindow(int number);
    Q_INVOKABLE void beginMove(int number);
    Q_INVOKABLE bool moveWindow(QQuickWindow *window);
    Q_INVOKABLE void resizeWindow(QQuickWindow *window);
    Q_INVOKABLE void setWindowSize(QQuickWindow *window, int width, int height);
    Q_INVOKABLE void addSample();
    Q_INVOKABLE void quit();

signals:
    void sampleRequested();

private:
    struct WindowEntry {
        QQuickWindow *overlay;
        OverlayPreferences *preferences;
        QQuickWindow *settingsWindow;
        int number;
    };

    [[nodiscard]] QQuickWindow *createOverlay(const OverlaySettings &settings);
    [[nodiscard]] QQuickWindow *createSettingsWindow(QQuickWindow *window);
    [[nodiscard]] WindowEntry *findWindow(QQuickWindow *window);
    void closeOverlay(QQuickWindow *window);
    void scheduleSave();

    QQmlComponent windowComponent_;
    QQmlComponent settingsComponent_;
    ChatHistory &history_;
    QString settingsPath_;
    const bool syntheticInput_;
    QList<WindowEntry> windows_;
    QTimer saveTimer_;
    int nextWindowNumber_ = 1;
};

} // namespace cact
