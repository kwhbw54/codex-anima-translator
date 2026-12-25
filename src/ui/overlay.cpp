#include "overlay.h"

#include "chat_history.h"
#include "chat_translation.h"
#include "openai_connection.h"
#include "outgoing_translation.h"
#include "region_translation.h"

#include <QClipboard>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlEngine>
#include <QScreen>
#include <QSurfaceFormat>
#include <QUrl>
#include <QtMath>

#include <algorithm>
#include <memory>
#include <utility>

namespace cact {
namespace {

bool canPositionWindows()
{
    return !QGuiApplication::platformName().startsWith(QStringLiteral("wayland"));
}

void placeOnScreen(QQuickWindow &window, const QPoint &position, const QRect &available)
{
    const int maxX = std::max(available.left(), available.right() + 1 - window.width());
    const int maxY = std::max(available.top(), available.bottom() + 1 - window.height());
    window.setPosition(std::clamp(position.x(), available.left(), maxX),
                       std::clamp(position.y(), available.top(), maxY));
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
    placeOnScreen(window, requestedPosition, available);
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
                               bool syntheticInput, TranslationBackend *outgoingBackend, WId gameId, OpenAiConnection *openAi)
    : windowComponent_(&engine, QUrl(QStringLiteral("qrc:/cact/Overlay.qml")))
    , settingsComponent_(&engine, QUrl(QStringLiteral("qrc:/cact/OverlaySettingsWindow.qml")))
    , openAiComponent_(&engine, QUrl(QStringLiteral("qrc:/cact/OpenAiConnectionWindow.qml")))
    , regionSelectorComponent_(&engine, QUrl(QStringLiteral("qrc:/cact/RegionSelector.qml")))
    , regionResultComponent_(&engine, QUrl(QStringLiteral("qrc:/cact/RegionResult.qml")))
    , history_(history)
    , settingsPath_(std::move(settingsPath))
    , syntheticInput_(syntheticInput)
    , openAi_(openAi)
    , outgoing_(outgoingBackend ? new OutgoingTranslation(*outgoingBackend, this) : nullptr)
    , gameWindow_(gameId)
    , regionTranslation_(outgoingBackend && gameId ? new RegionTranslation(*outgoingBackend, this) : nullptr)
    , friendTranslation_(outgoingBackend ? new RegionTranslation(*outgoingBackend, this,
                            RegionTranslation::Mode::ReviewFirst) : nullptr)
{
    // Request alpha before QML creates either the overlay or its control window.
    QQuickWindow::setDefaultAlphaBuffer(true);
    const auto profile = settingsPath_.isEmpty() ? QString{} : QFileInfo(settingsPath_).absolutePath();
    if (outgoing_ && !openAi_) {
        outgoing_->style().select(profile, OutgoingStyle::Service::Ollama);
        friendTranslation_->setReviewDestination(*outgoingBackend, outgoing_->style().serviceName(), false);
    }
    if (openAi_) {
        connect(openAi_, &OpenAiConnection::connectionRequested, this, &OverlayManager::showOpenAiConnection);
        if (outgoing_) {
            // The style must follow the actual destination, including Linux with --no-ollama.
            const auto selectOutgoing = [this, outgoingBackend, profile] {
                using Service = OutgoingStyle::Service;
                const auto *local = openAi_->localModel();
                auto *destination = outgoingBackend;
                auto service = Service::Ollama;
                if (local->active()) {
                    destination = local->backend();
                    if (local->engine() == LocalChatConfig::LlamaCpp) {
                        service = Service::LlamaCpp;
                    } else if (local->engine() == LocalChatConfig::Strata) {
                        service = Service::Strata;
                    }
                } else if (openAi_->geminiSelected()) {
                    destination = openAi_->backend();
                    service = Service::Gemini;
                } else if (outgoingBackend == openAi_->backend() || !outgoingBackend->isAvailable()) {
                    destination = openAi_->backend();
                    service = openAi_->usesOpenAiApiKey() ? Service::OpenAiApi : Service::ChatGpt;
                }
                outgoing_->setBackend(*destination);
                outgoing_->style().select(profile, service);
                friendTranslation_->setReviewDestination(*destination, outgoing_->style().serviceName(),
                                                         destination == openAi_->backend());
            };
            const auto selectBackends = [this, outgoingBackend, selectOutgoing] {
                selectOutgoing();
                if (regionTranslation_) {
                    auto *local = openAi_->localModel()->backend();
                    regionTranslation_->setBackend(local ? *local : *outgoingBackend);
                }
            };
            selectBackends();
            connect(openAi_, &OpenAiConnection::geminiSelectedChanged, this, selectBackends);
            connect(openAi_, &OpenAiConnection::changed, this, selectOutgoing);
            connect(openAi_->localModel(), &LocalModel::backendChanged, this, selectBackends);
        }
    }
    saveTimer_.setSingleShot(true);
    saveTimer_.setInterval(250);
    connect(&saveTimer_, &QTimer::timeout, this, &OverlayManager::saveSettings);
    connect(qApp, &QCoreApplication::aboutToQuit, this, &OverlayManager::saveSettings);
    connect(&history_, &ChatHistory::archiveTranslationSaved, this,
            [this](const ChatLog::Location &location, const QString &translation) {
                for (auto &entry : windows_) {
                    const auto row = std::ranges::find(entry.archiveRows, location, &ChatLog::Message::location);
                    if (row != entry.archiveRows.end() && row->translation.isEmpty()) {
                        row->translation = translation;
                        entry.archive->applyArchiveTranslation(location, translation);
                    }
                }
            });
    composerPointerTimer_.setSingleShot(true);
    composerPointerTimer_.setInterval(5000);
    connect(&composerPointerTimer_, &QTimer::timeout, this,
            [this] { setComposerPositioning(composerWindow_, false); });
    pasteTimer_.setInterval(20);
    connect(&pasteTimer_, &QTimer::timeout, this, &OverlayManager::pasteGameDraftWhenReady);
    restackTimer_.setSingleShot(true);
    restackTimer_.setInterval(40);
    connect(&restackTimer_, &QTimer::timeout, this, &OverlayManager::raisePinnedOverlays);
    connect(&x11_, &OverlayX11::stackingChanged, this, [this] { restackTimer_.start(); });
    connect(&x11_, &OverlayX11::activeWindowChanged, this, [this] {
        const auto active = x11_.activeWindow();
        if (composerWindow_ && active != composingOver_) {
            closeComposer();
        }
        if (regionResultOwner_ && active != gameWindow_) {
            closeRegionResult();
        }
        restackTimer_.start();
    });
    if (gameId && outgoing_ && hasInputRegions()) {
        if (x11_.registerComposerShortcut(gameId)) {
            connect(&x11_, &OverlayX11::composerShortcutPressed, this, [this](bool gameDraft) {
                if (!windows_.isEmpty() && x11_.activeWindow() == gameWindow_) {
                    toggleComposer(windows_.first().number, gameDraft);
                }
            });
        } else {
            qWarning("Could not register the CACT game-window shortcut");
        }
    }
}

void OverlayManager::showOpenAiConnection()
{
    if (!openAi_) {
        return;
    }
    if (!openAiWindow_) {
        openAiWindow_ = createWindow(openAiComponent_, {
            {QStringLiteral("connection"), QVariant::fromValue(openAi_)},
        }, this);
    }
    if (openAiWindow_) {
        openAiWindow_->showNormal();
        openAiWindow_->raise();
        openAiWindow_->requestActivate();
    }
}

OverlayManager::~OverlayManager()
{
    if (friendTranslation_) {
        friendTranslation_->clear();
    }
    closeComposer();
    closeRegionResult();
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

bool OverlayManager::separateControlWindow() const
{
    // Qt's Windows input transparency flag applies to the whole window.
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

bool OverlayManager::canSelectRegion() const
{
    return hasInputRegions() && regionTranslation_ && regionTranslation_->available();
}

void OverlayManager::bindTranslationFilters(ChatTranslation &translation)
{
    const auto update = [this, &translation] {
        quint32 channels = 0;
        for (const auto &entry : windows_) {
            channels |= entry.preferences->settings().visibleChannels;
        }
        translation.setTranslationChannels(channels);
    };
    connect(this, &OverlayManager::channelFiltersChanged, &translation, update);
    update();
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
        {QStringLiteral("outgoing"), QVariant::fromValue(outgoing_)},
    };
    auto *window = createWindow(windowComponent_, properties, this);
    if (!window) {
        return nullptr;
    }
    auto *view = preferences.release();
    view->setParent(window);
    windows_.append(WindowEntry{window, view, nullptr, nextWindowNumber_++, new ChatHistory(window), {}});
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
    if (hasInputRegions()) {
        window->create();
        updateInputRegion(window);
    }
    connect(window, &QQuickWindow::closing, this, [this, window] { closeOverlay(window); });
    connect(window, &QWindow::visibleChanged, this, [this, window](bool visible) {
        if (!visible && composerWindow_ == window) {
            closeComposer();
        }
    });
    connect(window, &QWindow::screenChanged, window, [this, window] { updateInputRegion(window); });
    connect(window, &QWindow::xChanged, this, &OverlayManager::scheduleSave);
    connect(window, &QWindow::yChanged, this, &OverlayManager::scheduleSave);
    connect(window, &QWindow::widthChanged, this, &OverlayManager::scheduleSave);
    connect(window, &QWindow::heightChanged, this, &OverlayManager::scheduleSave);
    connect(view, &OverlayPreferences::channelsChanged, this, &OverlayManager::scheduleSave);
    connect(view, &OverlayPreferences::channelsChanged, this, &OverlayManager::channelFiltersChanged);
    emit channelFiltersChanged();
    connect(view, &OverlayPreferences::displayChanged, this, &OverlayManager::scheduleSave);
    connect(view, &OverlayPreferences::autoFollowChanged, this, &OverlayManager::scheduleSave);
    connect(view, &OverlayPreferences::flagsChanged, this, &OverlayManager::scheduleSave);
    connect(view, &OverlayPreferences::historyModeChanged, window, [this, window, view] {
        if (view->historyMode()) {
            showLatestHistory(window);
        } else if (auto *entry = findWindow(window)) {
            view->setSourceModel(&history_);
            entry->archiveRows.clear();
            entry->archive->showArchivePage({});
            emit archiveRowsChanged();
        }
    });
    connect(view, &OverlayPreferences::channelsChanged, window, [this, window, view] {
        if (const auto *entry = findWindow(window); view->historyMode() && entry &&
            entry->archiveChannels != view->settings().visibleChannels) {
            showLatestHistory(window);
        }
    });
    window->show();
    if (x11()) {
        const auto restack = [this, window, view] {
            if (view->alwaysOnTop() || view->editing() || view->moving() || view->historyMode() ||
                composerWindow_ == window) {
                window->raise();
            } else {
                window->lower();
            }
            updateInputRegion(window);
        };
        connect(view, &OverlayPreferences::flagsChanged, window, restack);
        connect(view, &OverlayPreferences::editingChanged, window, restack);
        connect(view, &OverlayPreferences::movingChanged, window, restack);
        connect(view, &OverlayPreferences::historyModeChanged, window, restack);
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

void OverlayManager::showFirstSettings()
{
    if (!windows_.isEmpty()) {
        showSettings(windows_.first().overlay);
    }
}

void OverlayManager::showFirstComposer(WId foregroundGame, bool gameDraft)
{
#ifdef Q_OS_WIN
    const auto game = WindowsGameFocus::capture(foregroundGame);
#else
    Q_UNUSED(foregroundGame);
    Q_UNUSED(gameDraft);
#endif
    if (composerWindow_) {
        composerWindow_->raise();
        composerWindow_->requestActivate();
    } else if (!windows_.isEmpty()) {
        toggleComposer(windows_.first().number);
    }
#ifdef Q_OS_WIN
    if (game && composerWindow_) {
        windowsComposerFocus_ = game;
        composerGameDraft_ = gameDraft;
        composerWindow_->setProperty("composerGameDraft", gameDraft);
    }
#endif
}

void OverlayManager::setReceiveStatus(const QString &status)
{
    if (receiveStatus_ != status) {
        receiveStatus_ = status;
        emit receiveStatusChanged();
    }
}

void OverlayManager::toggleComposer(int number)
{
    toggleComposer(number, false);
}

void OverlayManager::toggleComposer(int number, bool gameDraft)
{
    const auto entry = std::find_if(windows_.cbegin(), windows_.cend(),
                                    [number](const WindowEntry &item) { return item.number == number; });
    if (!outgoing_ || entry == windows_.cend()) {
        return;
    }
    auto *window = entry->overlay;
    const bool closing = composerWindow_ == window;
    closeComposer();
    if (closing) {
        return;
    }
    composerWindow_ = window;
    if (hasInputRegions()) {
        composingOver_ = x11_.activeWindow();
        window->raise();
        // Route keys to the editor while keeping the fullscreen client active in the window manager.
        composerHasKeyboard_ = window->setKeyboardGrabEnabled(true);
        composerGameDraft_ = gameDraft && composerHasKeyboard_ && composingOver_ == gameWindow_ &&
                            x11_.keyboardFocus() == gameWindow_;
        window->setProperty("composerInputReady", composerHasKeyboard_);
    } else {
        entry->settingsWindow->showMinimized();
        window->setProperty("composerInputReady", true);
    }
    window->setProperty("composerGameDraft", composerGameDraft_);
    window->setProperty("composerStatus", QString{});
    window->setProperty("composerOpen", true);
    updateInputRegion(window);
    if (!hasInputRegions()) {
        window->raise();
        window->requestActivate();
    }
}

void OverlayManager::closeComposer()
{
    if (!selectingFriend_) {
        hideRegionSelector(false);
    }
    pasteTimer_.stop();
    pendingPaste_.clear();
#ifdef Q_OS_WIN
    windowsPasteFocus_ = {};
    windowsPasteEditor_ = 0;
#endif
    setComposerPositioning(composerWindow_, false);
    if (auto *window = std::exchange(composerWindow_, nullptr)) {
#ifdef Q_OS_WIN
        if (const auto game = std::exchange(windowsComposerFocus_, {}); game) {
            static_cast<void>(game.restoreFrom(window->winId()));
        }
#endif
        if (std::exchange(composerHasKeyboard_, false)) {
            window->setKeyboardGrabEnabled(false);
        }
        composingOver_ = 0;
        composerGameDraft_ = false;
        outgoing_->clear();
        window->setProperty("composerOpen", false);
        updateInputRegion(window);
    }
}

void OverlayManager::beginRegionSelection()
{
    beginSelection(false);
}

void OverlayManager::showFriendChat()
{
    if (!friendTranslation_) {
        return;
    }
    if (!friendWindow_) {
        QQmlComponent component(windowComponent_.engine(), QUrl(QStringLiteral("qrc:/cact/FriendChatWindow.qml")));
        friendWindow_ = createWindow(component, {
            {QStringLiteral("windowManager"), QVariant::fromValue(this)},
            {QStringLiteral("task"), QVariant::fromValue(friendTranslation_)},
        }, this);
        if (!friendWindow_) {
            return;
        }
        connect(friendWindow_, &QQuickWindow::closing, this, [this, window = friendWindow_] {
            if (friendWindow_ != window) {
                return;
            }
            if (selectingFriend_) {
                selectingFriend_ = false;
                hideRegionSelector(false);
            }
            friendTranslation_->clear();
            friendWindow_ = nullptr;
            window->deleteLater();
        });
    }
    friendWindow_->showNormal();
    friendWindow_->raise();
    friendWindow_->requestActivate();
}

void OverlayManager::selectFriendArea()
{
    if (friendWindow_) {
        beginSelection(true);
    }
}

void OverlayManager::beginSelection(bool forFriend)
{
    if (!canSelectRegion() || !(forFriend ? friendWindow_ : composerWindow_) || pasteTimer_.isActive() ||
        (regionSelector_ && regionSelector_->isVisible())) {
        return;
    }
    auto *window = forFriend ? friendWindow_ : composerWindow_;
    if (!forFriend && x11_.activeWindow() != gameWindow_) {
        window->setProperty("composerStatus", tr("ゲーム画面を前面にしてから範囲を選択してください。"));
        return;
    }
    const auto bounds = x11_.windowGeometry(gameWindow_);
    const auto screens = QGuiApplication::screens();
    // X11 screen origins are native coordinates, while Qt reports device-independent sizes.
    const auto screen = std::find_if(screens.cbegin(), screens.cend(), [&bounds](const QScreen *candidate) {
        const auto geometry = candidate->geometry();
        return !bounds.isEmpty() &&
            QRect(geometry.topLeft(), geometry.size() * candidate->devicePixelRatio()).contains(bounds);
    });
    if (screen == screens.cend()) {
        window->setProperty("composerStatus", tr("ゲームウィンドウを画面内に表示してから選択してください。"));
        return;
    }
    if (!regionSelector_) {
        regionSelector_ = createWindow(regionSelectorComponent_, {{QStringLiteral("windowManager"),
                                                                    QVariant::fromValue(this)}}, this);
        if (!regionSelector_) {
            return;
        }
        connect(regionSelector_, &QQuickWindow::closing, this, [this] { cancelRegionSelection(); });
    }

    closeRegionResult();
    selectingFriend_ = forFriend;
    if (forFriend) {
        window->hide();
    } else {
        setComposerPositioning(window, false);
        if (std::exchange(composerHasKeyboard_, false)) {
            window->setKeyboardGrabEnabled(false);
        }
        window->setProperty("composerInputReady", false);
    }
    window->setProperty("composerStatus", QString{});
    nativeSelectionBounds_ = bounds;
    auto *target = *screen;
    const auto screenOrigin = target->geometry().topLeft();
    const auto ratio = target->devicePixelRatio();
    regionSelector_->setScreen(target);
    regionSelector_->setGeometry(QRect(screenOrigin + (bounds.topLeft() - screenOrigin) / ratio,
                                       bounds.size() / ratio));
    regionSelector_->show();
    regionSelector_->raise();
    selectorHasKeyboard_ = regionSelector_->setKeyboardGrabEnabled(true);
}

void OverlayManager::cancelRegionSelection()
{
    const bool review = std::exchange(selectingFriend_, false);
    hideRegionSelector(!review);
    if (review && friendWindow_) {
        showFriendChat();
    }
}

void OverlayManager::hideRegionSelector(bool resumeComposer)
{
    if (!regionSelector_ || !regionSelector_->isVisible()) {
        return;
    }
    if (std::exchange(selectorHasKeyboard_, false)) {
        regionSelector_->setKeyboardGrabEnabled(false);
    }
    regionSelector_->hide();
    if (resumeComposer && composerWindow_ && x11_.activeWindow() == gameWindow_) {
        composerWindow_->raise();
        composerHasKeyboard_ = composerWindow_->setKeyboardGrabEnabled(true);
        composerWindow_->setProperty("composerInputReady", composerHasKeyboard_);
    }
}

void OverlayManager::submitRegionSelection(const QRectF &logicalRegion)
{
    if (!regionSelector_ || !regionSelector_->isVisible() || !(selectingFriend_ ? friendWindow_ : composerWindow_)) {
        return;
    }
    const bool review = std::exchange(selectingFriend_, false);
    auto *owner = review ? friendWindow_ : composerWindow_;
    auto *screen = regionSelector_->screen();
    const auto region = logicalRegion.normalized().intersected(QRectF(QPointF{}, regionSelector_->size()));
    const auto anchor = regionSelector_->position() + region.topLeft().toPoint();
    const auto ratio = regionSelector_->devicePixelRatio();
    const auto offset = QRectF(region.topLeft() * ratio, region.size() * ratio).toAlignedRect()
        .intersected(QRect(QPoint{}, nativeSelectionBounds_.size()));
    hideRegionSelector(!review);
    if (review) {
        showFriendChat();
    }
    if ((!review && x11_.activeWindow() != gameWindow_) || x11_.windowGeometry(gameWindow_) != nativeSelectionBounds_) {
        owner->setProperty("composerStatus", tr("ゲーム画面が移動したため、範囲を選び直してください。"));
        return;
    }
    if (offset.width() < 4 || offset.height() < 4) {
        return;
    }
    if (offset.width() > 4096 || offset.height() > 2304) {
        owner->setProperty("composerStatus", tr("範囲を4096 × 2304ピクセル以内に狭めてください。"));
        return;
    }
    if (review) {
        friendTranslation_->start(gameWindow_, offset);
        return;
    }
    const auto *entry = findWindow(owner);
    if (!entry || !screen) {
        return;
    }
    if (!regionResult_) {
        regionResult_ = createWindow(regionResultComponent_, {
            {QStringLiteral("windowManager"), QVariant::fromValue(this)},
            {QStringLiteral("preferences"), QVariant::fromValue(entry->preferences)},
            {QStringLiteral("task"), QVariant::fromValue(regionTranslation_)},
        }, this);
        if (!regionResult_) {
            return;
        }
        connect(regionResult_, &QQuickWindow::closing, this, [this] { closeRegionResult(); });
        connect(regionResult_, &QWindow::heightChanged, this, [this] {
            if (regionResult_->isVisible() && regionResult_->screen()) {
                placeOnScreen(*regionResult_, regionResult_->position(), regionResult_->screen()->availableGeometry());
            }
        });
    } else {
        regionResult_->setProperty("preferences", QVariant::fromValue(entry->preferences));
    }
    regionResultOwner_ = owner;
    regionResult_->setScreen(screen);
    regionResult_->setWidth(std::min(480, screen->availableGeometry().width()));
    placeOnScreen(*regionResult_, anchor + QPoint(12, 12), screen->availableGeometry());
    regionTranslation_->start(gameWindow_, offset);
    regionResult_->show();
    regionResult_->raise();
}

void OverlayManager::closeRegionResult()
{
    if (std::exchange(regionResultOwner_, nullptr)) {
        regionResult_->hide();
        regionTranslation_->clear();
    }
}

void OverlayManager::insertGameDraft()
{
    if (!composerGameDraft_ || pasteTimer_.isActive() || outgoing_->translation().isEmpty()) {
        return;
    }
    composerWindow_->setProperty("composerStatus", QString{});
    pendingPaste_ = outgoing_->translation();
    pasteDeadline_ = QDeadlineTimer(2000);
    pasteTimer_.start();
}

void OverlayManager::pasteGameDraftWhenReady()
{
#ifdef Q_OS_WIN
    if (windowsPasteFocus_) {
        pasteWindowsDraftWhenFocused();
        return;
    }
#endif
    if (!composerGameDraft_ || pendingPaste_ != outgoing_->translation()) {
        pasteTimer_.stop();
        pendingPaste_.clear();
        return;
    }
#ifdef Q_OS_WIN
    const bool keysReleased = windowsComposerFocus_ && WindowsGameFocus::pasteKeysReleased();
#else
    const bool keysReleased = x11_.pasteKeysReleased();
#endif
    if (!keysReleased) {
        if (pasteDeadline_.hasExpired()) {
            pasteTimer_.stop();
            pendingPaste_.clear();
            composerWindow_->setProperty("composerStatus", tr("キーを離してから、もう一度 Ctrl+Enter を押してください。"));
        }
        return;
    }
    auto *clipboard = QGuiApplication::clipboard();
    clipboard->setText(pendingPaste_);
#ifdef Q_OS_WIN
    const auto target = std::exchange(windowsComposerFocus_, {});
    const auto editor = composerWindow_->winId();
    const auto text = pendingPaste_;
    // Request the focus transfer while the editor still has foreground permission.
    const auto restoreRequested = target.restoreFrom(editor);
    closeComposer();
    if (restoreRequested) {
        windowsPasteFocus_ = target;
        windowsPasteEditor_ = editor;
        pendingPaste_ = text;
        pasteDeadline_ = QDeadlineTimer(750);
        pasteTimer_.start();
    }
#else
    closeComposer();
    if (!clipboard->ownsClipboard() || !x11_.pasteToGame(gameWindow_)) {
        qWarning("CACT skipped the game-draft paste because clipboard ownership, focus, or keyboard state changed.");
    }
#endif
}

#ifdef Q_OS_WIN
void OverlayManager::pasteWindowsDraftWhenFocused()
{
    const auto *clipboard = QGuiApplication::clipboard();
    if (!pasteDeadline_.hasExpired() && clipboard->ownsClipboard() && clipboard->text() == pendingPaste_ &&
        windowsPasteFocus_.pasteWhenFocused(windowsPasteEditor_) == WindowsGameFocus::PasteResult::Waiting) {
        return;
    }
    pasteTimer_.stop();
    pendingPaste_.clear();
    windowsPasteFocus_ = {};
    windowsPasteEditor_ = 0;
}
#endif

void OverlayManager::setComposerPositioning(QQuickWindow *window, bool positioning)
{
    if (!window || window != composerWindow_ || !composerHasKeyboard_) {
        return;
    }
    if (positioning) {
        composerHasPointer_ = window->setMouseGrabEnabled(true);
        if (composerHasPointer_) {
            composerPointerTimer_.start();
        }
    } else {
        composerPointerTimer_.stop();
        if (std::exchange(composerHasPointer_, false)) {
            window->setMouseGrabEnabled(false);
        }
    }
}

void OverlayManager::updateInputRegion(QQuickWindow *window)
{
    if (const auto *entry = findWindow(window); hasInputRegions() && entry) {
        const QRect bounds(QPoint{}, window->size());
        const auto regions = window->property("canDrag").toBool() || entry->preferences->historyMode() ? QRegion(bounds)
            : QRegion(window->property("controlsInputRect").toRectF().toAlignedRect())
                + window->property("composerInputRect").toRectF().toAlignedRect();
        x11_.setInputRegion(*window, regions.intersected(bounds));
    }
}

QList<ChatLog::Message> OverlayManager::viewedArchiveRows() const
{
    QList<ChatLog::Message> messages;
    for (const auto &entry : windows_) {
        for (auto row = entry.archiveRows.crbegin(); row != entry.archiveRows.crend(); ++row) {
            if (row->translation.isEmpty() && isLocalArchiveTranslationChannel(row->event.channel, row->event.origin)) {
                messages.append(*row);
            }
        }
    }
    return messages;
}

void OverlayManager::showLatestHistory(QQuickWindow *window)
{
    auto *entry = findWindow(window);
    if (!entry || !entry->preferences->historyMode()) {
        return;
    }
    entry->archiveChannels = entry->preferences->settings().visibleChannels;
    entry->archiveRows = history_.archivePage({}, ChatLog::Direction::Older, ChatHistory::MaxEntries,
                                               entry->archiveChannels);
    entry->hasOlder = entry->archiveRows.size() == ChatHistory::MaxEntries;
    entry->hasNewer = false;
    entry->archive->showArchivePage(entry->archiveRows);
    entry->preferences->setSourceModel(entry->archiveRows.isEmpty() ? &history_ : entry->archive);
    emit historyReloaded(window);
    emit archiveRowsChanged();
}

int OverlayManager::loadAdjacentHistory(QQuickWindow *window, bool older)
{
    auto *entry = findWindow(window);
    if (!entry || !entry->preferences->historyMode() || entry->archiveRows.isEmpty()) {
        return -1;
    }
    auto &hasMore = older ? entry->hasOlder : entry->hasNewer;
    if (!hasMore) {
        return -1;
    }
    auto &rows = entry->archiveRows;
    const auto cursor = older ? rows.front().location : rows.back().location;
    const auto direction = older ? ChatLog::Direction::Older : ChatLog::Direction::Newer;
    auto page = history_.archivePage(cursor, direction, ChatHistory::MaxEntries, entry->archiveChannels);
    hasMore = page.size() == ChatHistory::MaxEntries;
    if (page.isEmpty()) {
        return -1;
    }
    // Keep the boundary row on screen and discard the far end when browsing a long archive.
    constexpr auto maxRows = 2 * ChatHistory::MaxEntries;
    const auto keep = maxRows - page.size();
    qsizetype anchor;
    if (older) {
        if (rows.size() > keep) {
            rows.resize(keep);
            entry->hasNewer = true;
        }
        anchor = page.size();
        page.append(std::move(rows));
        rows = std::move(page);
    } else {
        if (rows.size() > keep) {
            rows.remove(0, rows.size() - keep);
            entry->hasOlder = true;
        }
        anchor = rows.size() - 1;
        rows.append(std::move(page));
    }
    entry->archive->showArchivePage(rows);
    emit archiveRowsChanged();
    return static_cast<int>(anchor);
}

void OverlayManager::raisePinnedOverlays()
{
    for (const auto &entry : std::as_const(windows_)) {
        if (entry.overlay->isVisible() && (entry.preferences->alwaysOnTop() ||
            entry.preferences->editing() || entry.preferences->moving() || entry.preferences->historyMode() ||
            composerWindow_ == entry.overlay)) {
            entry.overlay->raise();
        }
    }
    if (regionResultOwner_ && regionResult_->isVisible() && regionResult_->property("alwaysOnTop").toBool()) {
        regionResult_->raise();
    }
    if (regionSelector_ && regionSelector_->isVisible()) {
        regionSelector_->raise();
    }
}

QQuickWindow *OverlayManager::createSettingsWindow(QQuickWindow *window)
{
    auto *entry = findWindow(window);
    const QVariantMap properties{
        {QStringLiteral("preferences"), QVariant::fromValue(entry->preferences)},
        {QStringLiteral("outgoingStyle"), QVariant::fromValue(outgoing_ ? &outgoing_->style() : nullptr)},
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

void OverlayManager::setWindowPosition(QQuickWindow *window, int x, int y)
{
    if (!canPositionWindows() || !findWindow(window)) {
        return;
    }
    const QPoint position(x, y);
    const auto *screen = QGuiApplication::screenAt(position);
    if (!screen) {
        screen = window->screen();
    }
    if (screen) {
        placeOnScreen(*window, position, screen->availableGeometry());
    }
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
    if (composerWindow_ == window) {
        closeComposer();
    }
    if (regionResultOwner_ == window) {
        closeRegionResult();
    }
    if (entry->settingsWindow) {
        entry->settingsWindow->hide();
    }
    if (windows_.size() == 1) {
        saveSettings();
    }
    windows_.removeIf([window](const WindowEntry &item) { return item.overlay == window; });
    emit channelFiltersChanged();
    emit archiveRowsChanged();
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
