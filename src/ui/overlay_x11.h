#pragma once

#include <QAbstractNativeEventFilter>
#include <QDeadlineTimer>
#include <QList>
#include <QObject>
#include <QRect>
#include <QRegion>
#include <QTimer>

class QWindow;
struct _XDisplay;
struct xcb_connection_t;

namespace cact {

class OverlayX11 final : public QObject, private QAbstractNativeEventFilter {
    Q_OBJECT

public:
    OverlayX11();
    ~OverlayX11() override;

    [[nodiscard]] bool available() const { return display_ != nullptr; }
    [[nodiscard]] quintptr activeWindow() const;
    [[nodiscard]] quintptr keyboardFocus() const;
    [[nodiscard]] QRect windowGeometry(quintptr window) const;
    [[nodiscard]] bool pasteKeysReleased() const;
    [[nodiscard]] bool pasteToGame(quintptr gameWindow);
    void setInputRegion(QWindow &window, const QRegion &region);
    [[nodiscard]] bool registerComposerShortcut(quintptr gameWindow);

signals:
    void activeWindowChanged();
    void stackingChanged();
    void composerShortcutPressed(bool gameDraft);

private:
    struct Shortcut {
        quint8 key;
        quint16 modifiers;
        bool gameDraft;
    };

    bool nativeEventFilter(const QByteArray &type, void *message, qintptr *result) override;
    [[nodiscard]] bool registerShortcut(quint8 key, quint16 modifiers, bool gameDraft);
    [[nodiscard]] bool loadPasteKeycodes();
    void unregisterComposerShortcut();

    _XDisplay *display_ = nullptr;
    xcb_connection_t *connection_ = nullptr;
    unsigned long root_ = 0;
    unsigned long activeAtom_ = 0;
    unsigned long stackingAtom_ = 0;
    quintptr shortcutWindow_ = 0;
    QList<Shortcut> shortcuts_;
    quint8 returnHeld_ = 0;
    bool shortcutOpensGameDraft_ = false;
    QTimer shortcutTimer_;
    QDeadlineTimer shortcutDeadline_;
    quint8 controlKey_ = 0;
    quint8 pasteKey_ = 0;
    quint8 returnKey_ = 0;
    quint8 keypadEnterKey_ = 0;
};

} // namespace cact
