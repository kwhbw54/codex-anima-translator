#pragma once

#include <QQmlComponent>
#include <QQuickWindow>
#include <QTimer>

#include "overlay_preferences.h"
#include "overlay_x11.h"
#include "chat_log.h"

#ifdef Q_OS_WIN
#include "windows_game_focus.h"
#endif

class QQmlEngine;

namespace cact {

class ChatHistory;
class ChatTranslation;
class OpenAiConnection;
class OutgoingTranslation;
class RegionTranslation;
class TranslationBackend;

class OverlayManager final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool x11 READ x11 CONSTANT)
    Q_PROPERTY(bool hasInputRegions READ hasInputRegions CONSTANT)
    Q_PROPERTY(bool separateControlWindow READ separateControlWindow CONSTANT)
    Q_PROPERTY(bool hasOverlayControls READ hasOverlayControls CONSTANT)
    Q_PROPERTY(bool canTranslateOutgoing READ canTranslateOutgoing CONSTANT)
    Q_PROPERTY(bool canSelectRegion READ canSelectRegion CONSTANT)
    Q_PROPERTY(bool canConfigureOpenAi READ canConfigureOpenAi CONSTANT)
    Q_PROPERTY(QString receiveStatus READ receiveStatus NOTIFY receiveStatusChanged)
    Q_PROPERTY(QObject *screenReader READ screenReader CONSTANT)

public:
    OverlayManager(QQmlEngine &engine, ChatHistory &history, QString settingsPath = {},
                   bool syntheticInput = true, TranslationBackend *outgoingBackend = nullptr,
                   WId gameId = 0, OpenAiConnection *openAi = nullptr);
    ~OverlayManager() override;

    [[nodiscard]] bool restoreWindows(bool moveFirst = false);
    [[nodiscard]] bool x11() const;
    [[nodiscard]] bool hasInputRegions() const { return x11_.available(); }
    [[nodiscard]] bool separateControlWindow() const;
    [[nodiscard]] bool hasOverlayControls() const { return hasInputRegions() || separateControlWindow(); }
    [[nodiscard]] bool canTranslateOutgoing() const { return outgoing_ != nullptr; }
    [[nodiscard]] bool canSelectRegion() const;
    [[nodiscard]] bool canConfigureOpenAi() const { return openAi_ != nullptr; }
    [[nodiscard]] QString receiveStatus() const { return receiveStatus_; }
    [[nodiscard]] QObject *screenReader() const { return screenReader_; }
    void setScreenReader(QObject *reader) { screenReader_ = reader; }
    void setReceiveStatus(const QString &status);
    void showFirstSettings();
    void showFirstComposer(WId foregroundGame = 0, bool gameDraft = true);
    [[nodiscard]] QList<ChatLog::Message> viewedArchiveRows() const;
    void saveSettings();
    void bindTranslationFilters(ChatTranslation &translation);
    Q_INVOKABLE QQuickWindow *openWindow();
    Q_INVOKABLE void showSettings(QQuickWindow *window);
    Q_INVOKABLE void showOpenAiConnection();
    Q_INVOKABLE void toggleComposer(int number);
    Q_INVOKABLE void closeComposer();
    Q_INVOKABLE void insertGameDraft();
    Q_INVOKABLE void beginRegionSelection();
    Q_INVOKABLE void showFriendChat();
    Q_INVOKABLE void selectFriendArea();
    Q_INVOKABLE void cancelRegionSelection();
    Q_INVOKABLE void submitRegionSelection(const QRectF &logicalRegion);
    Q_INVOKABLE void closeRegionResult();
    Q_INVOKABLE void setComposerPositioning(QQuickWindow *window, bool positioning);
    Q_INVOKABLE void updateInputRegion(QQuickWindow *window);
    Q_INVOKABLE void showLatestHistory(QQuickWindow *window);
    Q_INVOKABLE int loadAdjacentHistory(QQuickWindow *window, bool older);
    Q_INVOKABLE void addOverlay();
    Q_INVOKABLE void closeWindow(int number);
    Q_INVOKABLE void beginMove(int number);
    Q_INVOKABLE bool moveWindow(QQuickWindow *window);
    Q_INVOKABLE void setWindowPosition(QQuickWindow *window, int x, int y);
    Q_INVOKABLE void resizeWindow(QQuickWindow *window);
    Q_INVOKABLE void setWindowSize(QQuickWindow *window, int width, int height);
    Q_INVOKABLE void addSample();
    Q_INVOKABLE void quit();

signals:
    void receiveStatusChanged();
    void sampleRequested();
    void historyReloaded(QQuickWindow *window);
    void archiveRowsChanged();
    void channelFiltersChanged();

private:
    QObject *screenReader_ = nullptr;
    struct WindowEntry {
        QQuickWindow *overlay;
        OverlayPreferences *preferences;
        QQuickWindow *settingsWindow;
        int number;
        ChatHistory *archive;
        QList<ChatLog::Message> archiveRows;
        quint32 archiveChannels = 0;
        bool hasOlder = false;
        bool hasNewer = false;
    };

    [[nodiscard]] QQuickWindow *createOverlay(const OverlaySettings &settings);
    [[nodiscard]] QQuickWindow *createSettingsWindow(QQuickWindow *window);
    [[nodiscard]] WindowEntry *findWindow(QQuickWindow *window);
    void closeOverlay(QQuickWindow *window);
    void toggleComposer(int number, bool gameDraft);
    void pasteGameDraftWhenReady();
#ifdef Q_OS_WIN
    void pasteWindowsDraftWhenFocused();
#endif
    void scheduleSave();
    void raisePinnedOverlays();
    void hideRegionSelector(bool resumeComposer);
    void beginSelection(bool forFriend);

    QQmlComponent windowComponent_;
    QQmlComponent settingsComponent_;
    QQmlComponent openAiComponent_;
    QQmlComponent regionSelectorComponent_;
    QQmlComponent regionResultComponent_;
    ChatHistory &history_;
    QString settingsPath_;
    QString receiveStatus_;
    const bool syntheticInput_;
    OpenAiConnection *const openAi_;
    QQuickWindow *openAiWindow_ = nullptr;
    OutgoingTranslation *const outgoing_;
    const WId gameWindow_;
    RegionTranslation *const regionTranslation_;
    RegionTranslation *const friendTranslation_;
    QQuickWindow *friendWindow_ = nullptr;
    bool selectingFriend_ = false;
    QQuickWindow *regionSelector_ = nullptr;
    QQuickWindow *regionResult_ = nullptr;
    QQuickWindow *regionResultOwner_ = nullptr;
    QRect nativeSelectionBounds_;
    bool selectorHasKeyboard_ = false;
    QQuickWindow *composerWindow_ = nullptr;
    bool composerHasKeyboard_ = false;
    bool composerHasPointer_ = false;
    bool composerGameDraft_ = false;
    quintptr composingOver_ = 0;
    QList<WindowEntry> windows_;
    OverlayX11 x11_;
    QTimer composerPointerTimer_;
    QTimer pasteTimer_;
    QDeadlineTimer pasteDeadline_;
    QString pendingPaste_;
#ifdef Q_OS_WIN
    WindowsGameFocus windowsComposerFocus_;
    WindowsGameFocus windowsPasteFocus_;
    WId windowsPasteEditor_ = 0;
#endif
    QTimer restackTimer_;
    QTimer saveTimer_;
    int nextWindowNumber_ = 1;
};

} // namespace cact
