#include "overlay.h"

#include "chat_history.h"

#include <QGuiApplication>
#include <QQmlEngine>
#include <QScreen>
#include <QSurfaceFormat>
#include <QUrl>

#include <algorithm>
#include <memory>
#include <utility>

namespace cact {
namespace {

bool canPositionWindows()
{
    return !QGuiApplication::platformName().startsWith(QStringLiteral("wayland"));
}

void applyGeometry(QQuickWindow &window, const OverlaySettings &settings, int number)
{
    const bool restorePosition = settings.hasPosition && canPositionWindows();
    const auto *screen = restorePosition ? QGuiApplication::screenAt(settings.geometry.center()) : window.screen();
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (!screen) {
        window.resize(settings.geometry.size());
        return;
    }
    const auto available = screen->availableGeometry();
    const auto usable = available.size().expandedTo(
        QSize(OverlaySettings::MinimumWidth, OverlaySettings::MinimumHeight));
    window.resize(settings.geometry.size().boundedTo(usable));
    if (!canPositionWindows()) {
        return;
    }
    const int offset = (number - 1) % 8 * 24;
    const auto requestedPosition = restorePosition ? settings.geometry.topLeft()
        : available.topLeft() + QPoint(16 + offset, 64 + offset);
    const int maxX = std::max(available.left(), available.right() + 1 - window.width());
    const int maxY = std::max(available.top(), available.bottom() + 1 - window.height());
    window.setPosition(std::clamp(requestedPosition.x(), available.left(), maxX),
                       std::clamp(requestedPosition.y(), available.top(), maxY));
}

QQuickWindow *createWindow(QQmlComponent &component, const QVariantMap &properties, QObject *owner)
{
    std::unique_ptr<QObject> object(component.createWithInitialProperties(properties));
    auto *window = qobject_cast<QQuickWindow *>(object.get());
    if (!window) {
        qWarning("Could not create a CACT window");
        return nullptr;
    }
    QQmlEngine::setObjectOwnership(window, QQmlEngine::CppOwnership);
    window->QObject::setParent(owner);
    object.release();
    return window;
}

} // namespace

OverlayManager::OverlayManager(QQmlEngine &engine, ChatHistory &history, QString settingsPath,
                               bool syntheticInput)
    : windowComponent_(&engine, QUrl(QStringLiteral("qrc:/cact/Overlay.qml")))
    , settingsComponent_(&engine, QUrl(QStringLiteral("qrc:/cact/OverlaySettingsWindow.qml")))
    , history_(history)
    , settingsPath_(std::move(settingsPath))
    , syntheticInput_(syntheticInput)
{
    saveTimer_.setSingleShot(true);
    saveTimer_.setInterval(250);
    connect(&saveTimer_, &QTimer::timeout, this, &OverlayManager::saveSettings);
    connect(qApp, &QCoreApplication::aboutToQuit, this, &OverlayManager::saveSettings);
}

bool OverlayManager::restoreWindows(bool moveFirst)
{
    const auto settings = readOverlaySettings(settingsPath_);
    for (const auto &window : settings) {
        static_cast<void>(createOverlay(window));
    }
    if (windows_.isEmpty() && !openWindow()) {
        return false;
    }
    if (moveFirst) {
        beginMove(windows_.first().number);
    }
    return true;
}

bool OverlayManager::x11() const
{
    return QGuiApplication::platformName() == QStringLiteral("xcb");
}

QQuickWindow *OverlayManager::openWindow()
{
    return createOverlay(OverlaySettings{});
}

QQuickWindow *OverlayManager::createOverlay(const OverlaySettings &settings)
{
    auto preferences = std::make_unique<OverlayPreferences>(settings);
    preferences->setSourceModel(&history_);
    const QVariantMap properties{
        {QStringLiteral("preferences"), QVariant::fromValue(preferences.get())},
        {QStringLiteral("windowManager"), QVariant::fromValue(this)},
        {QStringLiteral("windowNumber"), nextWindowNumber_},
        {QStringLiteral("syntheticInput"), syntheticInput_},
    };
    auto *window = createWindow(windowComponent_, properties, this);
    if (!window) {
        return nullptr;
    }
    auto *view = preferences.release();
    view->setParent(window);
    windows_.append(WindowEntry{window, view, nullptr, nextWindowNumber_++});
    auto *settingsWindow = createSettingsWindow(window);
    if (!settingsWindow) {
        windows_.removeLast();
        delete window;
        return nullptr;
    }
    auto format = window->requestedFormat();
    format.setAlphaBufferSize(8);
    window->setFormat(format);
    applyGeometry(*window, settings, windows_.last().number);
    connect(window, &QQuickWindow::closing, this, [this, window] { closeOverlay(window); });
    connect(window, &QWindow::xChanged, this, &OverlayManager::scheduleSave);
    connect(window, &QWindow::yChanged, this, &OverlayManager::scheduleSave);
    connect(window, &QWindow::widthChanged, this, &OverlayManager::scheduleSave);
    connect(window, &QWindow::heightChanged, this, &OverlayManager::scheduleSave);
    connect(view, &OverlayPreferences::channelsChanged, this, &OverlayManager::scheduleSave);
    connect(view, &OverlayPreferences::displayChanged, this, &OverlayManager::scheduleSave);
    connect(view, &OverlayPreferences::autoFollowChanged, this, &OverlayManager::scheduleSave);
    connect(view, &OverlayPreferences::flagsChanged, this, &OverlayManager::scheduleSave);
    window->show();
    if (x11()) {
        const auto restack = [window, view] {
            if (view->alwaysOnTop() || view->editing() || view->moving()) {
                window->raise();
            } else {
                window->lower();
            }
        };
        connect(view, &OverlayPreferences::flagsChanged, window, restack);
        connect(view, &OverlayPreferences::editingChanged, window, restack);
        connect(view, &OverlayPreferences::movingChanged, window, restack);
        restack();
    }
    settingsWindow->showMinimized();
    scheduleSave();
    return window;
}

void OverlayManager::showSettings(QQuickWindow *window)
{
    if (const auto *entry = findWindow(window)) {
        auto *settings = entry->settingsWindow;
        settings->showNormal();
        settings->requestActivate();
    }
}

QQuickWindow *OverlayManager::createSettingsWindow(QQuickWindow *window)
{
    auto *entry = findWindow(window);
    const QVariantMap properties{
        {QStringLiteral("preferences"), QVariant::fromValue(entry->preferences)},
        {QStringLiteral("windowManager"), QVariant::fromValue(this)},
        {QStringLiteral("windowNumber"), entry->number},
        {QStringLiteral("syntheticInput"), syntheticInput_},
    };
    auto *settings = createWindow(settingsComponent_, properties, window);
    if (!settings) {
        return nullptr;
    }
    entry->settingsWindow = settings;
    auto *preferences = entry->preferences;
    connect(settings, &QWindow::visibilityChanged, preferences, [preferences](QWindow::Visibility visibility) {
        if (visibility == QWindow::Minimized || visibility == QWindow::Hidden) {
            preferences->setEditing(false);
        }
    });
    return settings;
}

void OverlayManager::addOverlay()
{
    if (auto *window = openWindow()) {
        showSettings(window);
    }
}

void OverlayManager::closeWindow(int number)
{
    const auto entry = std::find_if(windows_.cbegin(), windows_.cend(),
                                    [number](const WindowEntry &item) { return item.number == number; });
    if (entry != windows_.cend()) {
        entry->overlay->close();
    }
}

void OverlayManager::beginMove(int number)
{
    const auto entry = std::find_if(windows_.cbegin(), windows_.cend(),
                                    [number](const WindowEntry &item) { return item.number == number; });
    if (entry != windows_.cend()) {
        entry->preferences->setMoving(true);
        entry->settingsWindow->showMinimized();
    }
}

bool OverlayManager::moveWindow(QQuickWindow *window)
{
    const auto *entry = findWindow(window);
    return entry && (entry->preferences->editing() || entry->preferences->moving()) && window->startSystemMove();
}

void OverlayManager::resizeWindow(QQuickWindow *window)
{
    if (const auto *entry = findWindow(window); entry && entry->preferences->editing()) {
        window->startSystemResize(Qt::BottomEdge | Qt::RightEdge);
    }
}

void OverlayManager::setWindowSize(QQuickWindow *window, int width, int height)
{
    if (const auto *entry = findWindow(window); entry && entry->preferences->editing()) {
        window->resize(QSize(width, height).expandedTo(window->minimumSize()).boundedTo(window->maximumSize()));
    }
}

void OverlayManager::addSample()
{
    if (syntheticInput_) {
        emit sampleRequested();
    }
}

void OverlayManager::quit()
{
    // Exiting the event loop keeps the open window set intact for aboutToQuit.
    // Qt's quit request closes each window first, as individual close actions do.
    QCoreApplication::exit(0);
}

void OverlayManager::saveSettings()
{
    if (settingsPath_.isEmpty() || windows_.isEmpty()) {
        return;
    }
    QList<OverlaySettings> settings;
    settings.reserve(windows_.size());
    for (const auto &entry : std::as_const(windows_)) {
        auto profile = entry.preferences->settings();
        profile.geometry.setSize(entry.overlay->size());
        if (canPositionWindows()) {
            profile.geometry.moveTopLeft(entry.overlay->position());
            profile.hasPosition = true;
        }
        settings.append(profile);
    }
    if (!writeOverlaySettings(settingsPath_, settings)) {
        qWarning("Could not save CACT window settings");
    }
}

OverlayManager::WindowEntry *OverlayManager::findWindow(QQuickWindow *window)
{
    const auto entry = std::find_if(windows_.begin(), windows_.end(),
                                    [window](const WindowEntry &item) { return item.overlay == window; });
    return entry == windows_.end() ? nullptr : &*entry;
}

void OverlayManager::closeOverlay(QQuickWindow *window)
{
    const auto *entry = findWindow(window);
    if (!entry) {
        return;
    }
    if (entry->settingsWindow) {
        entry->settingsWindow->hide();
    }
    if (windows_.size() == 1) {
        saveSettings();
    }
    windows_.removeIf([window](const WindowEntry &item) { return item.overlay == window; });
    window->deleteLater();
    if (windows_.isEmpty()) {
        QTimer::singleShot(0, this, [this] {
            if (windows_.isEmpty()) {
                quit();
            }
        });
    } else {
        scheduleSave();
    }
}

void OverlayManager::scheduleSave()
{
    if (!settingsPath_.isEmpty() && !windows_.isEmpty()) {
        saveTimer_.start();
    }
}

} // namespace cact
