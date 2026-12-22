#include "overlay_x11.h"

#include <QGuiApplication>
#include <QWindow>
#include <QtMath>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <memory>
#include <utility>

#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
#include <xcb/xcb.h>
#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/extensions/shape.h>
#endif

namespace cact {
namespace {

#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
constexpr auto composerModifiers = ControlMask | ShiftMask;

quint16 numLockModifier(Display *display)
{
    const auto key = XKeysymToKeycode(display, XK_Num_Lock);
    auto *mapping = XGetModifierMapping(display);
    if (!mapping) {
        return 0;
    }
    quint16 mask = 0;
    if (key != 0 && mapping->max_keypermod > 0) {
        for (int modifier = 0; modifier < 8; ++modifier) {
            const auto *first = mapping->modifiermap + modifier * mapping->max_keypermod;
            if (std::find(first, first + mapping->max_keypermod, key) != first + mapping->max_keypermod) {
                mask |= static_cast<quint16>(1 << modifier);
            }
        }
    }
    XFreeModifiermap(mapping);
    return mask;
}
#endif

} // namespace

OverlayX11::OverlayX11()
{
#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
    if (QGuiApplication::platformName() != QStringLiteral("xcb")) {
        return;
    }
    auto *native = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    auto *display = native ? native->display() : nullptr;
    int major = 0;
    int minor = 0;
    if (!display || !XShapeQueryVersion(display, &major, &minor) || (major == 1 && minor == 0)) {
        return;
    }
    display_ = display;
    connection_ = native->connection();
    root_ = DefaultRootWindow(display_);
    activeAtom_ = XInternAtom(display_, "_NET_ACTIVE_WINDOW", False);
    stackingAtom_ = XInternAtom(display_, "_NET_CLIENT_LIST_STACKING", False);
    XWindowAttributes attributes{};
    if (XGetWindowAttributes(display_, root_, &attributes)) {
        XSelectInput(display_, root_, attributes.your_event_mask | PropertyChangeMask);
    }
    qApp->installNativeEventFilter(this);
    shortcutTimer_.setInterval(20);
    connect(&shortcutTimer_, &QTimer::timeout, this, [this] {
        XkbStateRec keyboard{};
        if (shortcutDeadline_.hasExpired() ||
            XkbGetState(display_, XkbUseCoreKbd, &keyboard) != Success) {
            shortcutTimer_.stop();
        } else if (shortcutOpensGameDraft_ ? pasteKeysReleased()
                                           : !(keyboard.base_mods & composerModifiers)) {
            shortcutTimer_.stop();
            emit composerShortcutPressed(shortcutOpensGameDraft_);
        }
    });
#endif
}

OverlayX11::~OverlayX11()
{
    if (display_) {
        unregisterComposerShortcut();
        qApp->removeNativeEventFilter(this);
    }
}

quintptr OverlayX11::activeWindow() const
{
#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
    if (display_) {
        Atom type = None;
        int format = 0;
        unsigned long count = 0;
        unsigned long remaining = 0;
        unsigned char *value = nullptr;
        const auto status = XGetWindowProperty(display_, root_, activeAtom_, 0, 1, False,
                                               XA_WINDOW, &type, &format, &count, &remaining, &value);
        const auto window = status == Success && type == XA_WINDOW && format == 32 && count == 1 && value
            ? *reinterpret_cast<unsigned long *>(value) : 0;
        if (value) {
            XFree(value);
        }
        return window;
    }
#endif
    return 0;
}

quintptr OverlayX11::keyboardFocus() const
{
#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
    if (display_) {
        Window focus = None;
        int revert = 0;
        XGetInputFocus(display_, &focus, &revert);
        return focus;
    }
#endif
    return 0;
}

QRect OverlayX11::windowGeometry(quintptr window) const
{
#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
    if (!connection_ || !window) {
        return {};
    }
    const auto target = static_cast<xcb_window_t>(window);
    const auto attributes = std::unique_ptr<xcb_get_window_attributes_reply_t, decltype(&std::free)>(
        xcb_get_window_attributes_reply(connection_, xcb_get_window_attributes(connection_, target), nullptr),
        &std::free);
    if (!attributes || attributes->map_state != XCB_MAP_STATE_VIEWABLE) {
        return {};
    }
    const auto geometry = std::unique_ptr<xcb_get_geometry_reply_t, decltype(&std::free)>(
        xcb_get_geometry_reply(connection_, xcb_get_geometry(connection_, target), nullptr), &std::free);
    const auto origin = std::unique_ptr<xcb_translate_coordinates_reply_t, decltype(&std::free)>(
        xcb_translate_coordinates_reply(connection_, xcb_translate_coordinates(connection_, target, root_, 0, 0),
                                        nullptr), &std::free);
    if (geometry && origin && origin->same_screen) {
        return {origin->dst_x, origin->dst_y, geometry->width, geometry->height};
    }
#else
    Q_UNUSED(window)
#endif
    return {};
}

bool OverlayX11::loadPasteKeycodes()
{
#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
    controlKey_ = XKeysymToKeycode(display_, XK_Control_L);
    pasteKey_ = XKeysymToKeycode(display_, XK_v);
    returnKey_ = XKeysymToKeycode(display_, XK_Return);
    keypadEnterKey_ = XKeysymToKeycode(display_, XK_KP_Enter);
    return controlKey_ && pasteKey_ && returnKey_;
#else
    return false;
#endif
}

bool OverlayX11::pasteKeysReleased() const
{
#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
    XkbStateRec keyboard{};
    if (!display_ || !returnKey_ || XkbGetState(display_, XkbUseCoreKbd, &keyboard) != Success ||
        keyboard.base_mods) {
        return false;
    }
    std::array<char, 32> keys{};
    XQueryKeymap(display_, keys.data());
    const auto held = [&keys](quint8 key) {
        return key && (static_cast<unsigned char>(keys[key / 8]) & (1 << (key % 8)));
    };
    return !held(returnKey_) && !held(keypadEnterKey_) && !held(pasteKey_);
#else
    return false;
#endif
}

bool OverlayX11::pasteToGame(quintptr gameWindow)
{
#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
    if (!controlKey_ || !pasteKey_ || !gameWindow || gameWindow != shortcutWindow_) {
        return false;
    }
    if (activeWindow() != gameWindow || keyboardFocus() != gameWindow || !pasteKeysReleased()) {
        return false;
    }
    const auto target = static_cast<xcb_window_t>(gameWindow);
    const auto sendKey = [this, target](quint8 type, quint8 key, quint16 state) {
        xcb_key_press_event_t event{};
        event.response_type = type;
        event.detail = key;
        event.root = static_cast<xcb_window_t>(root_);
        event.event = target;
        event.state = state;
        event.same_screen = true;
        // A zero event mask addresses the owner of this window directly.
        return xcb_send_event_checked(connection_, false, target, XCB_EVENT_MASK_NO_EVENT,
                                      reinterpret_cast<const char *>(&event));
    };
    const std::array requests{
        sendKey(XCB_KEY_PRESS, controlKey_, 0),
        sendKey(XCB_KEY_PRESS, pasteKey_, XCB_MOD_MASK_CONTROL),
        sendKey(XCB_KEY_RELEASE, pasteKey_, XCB_MOD_MASK_CONTROL),
        sendKey(XCB_KEY_RELEASE, controlKey_, XCB_MOD_MASK_CONTROL),
    };
    bool delivered = true;
    for (const auto request : requests) {
        if (auto *error = xcb_request_check(connection_, request)) {
            std::free(error);
            delivered = false;
        }
    }
    return delivered;
#else
    Q_UNUSED(gameWindow)
    return false;
#endif
}

bool OverlayX11::registerShortcut(quint8 key, quint16 base, bool gameDraft)
{
#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
    if (!key) {
        return false;
    }
    const auto numLock = numLockModifier(display_);
    const std::array modifiers{
        base, static_cast<quint16>(base | LockMask),
        static_cast<quint16>(base | numLock), static_cast<quint16>(base | LockMask | numLock),
    };
    const auto first = shortcuts_.size();
    for (const auto mask : modifiers) {
        if (std::any_of(shortcuts_.cbegin() + first, shortcuts_.cend(), [mask](const Shortcut &shortcut) {
                return shortcut.modifiers == mask;
            })) {
            continue;
        }
        const auto request = xcb_grab_key_checked(connection_, false, shortcutWindow_, mask, key,
                                                   XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
        if (auto *error = xcb_request_check(connection_, request)) {
            std::free(error);
            while (shortcuts_.size() > first) {
                const auto shortcut = shortcuts_.takeLast();
                xcb_ungrab_key(connection_, shortcut.key, shortcutWindow_, shortcut.modifiers);
            }
            xcb_flush(connection_);
            return false;
        }
        shortcuts_.append(Shortcut{key, mask, gameDraft});
    }
    return true;
#else
    Q_UNUSED(key)
    Q_UNUSED(base)
    Q_UNUSED(gameDraft)
    return false;
#endif
}

bool OverlayX11::registerComposerShortcut(quintptr gameWindow)
{
#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
    if (!connection_ || !gameWindow) {
        return false;
    }
    shortcutWindow_ = gameWindow;
    const auto composerRegistered = registerShortcut(XKeysymToKeycode(display_, XK_F8), composerModifiers, false);
    if (loadPasteKeycodes() && registerShortcut(returnKey_, ControlMask, true)) {
        if (keypadEnterKey_ && keypadEnterKey_ != returnKey_) {
            static_cast<void>(registerShortcut(keypadEnterKey_, ControlMask, true));
        }
        return true;
    }
    qWarning("CACT could not register the game-draft shortcut");
    return composerRegistered;
#else
    Q_UNUSED(gameWindow)
    return false;
#endif
}

void OverlayX11::unregisterComposerShortcut()
{
#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
    for (const auto &shortcut : std::as_const(shortcuts_)) {
        const auto request = xcb_ungrab_key_checked(connection_, shortcut.key, shortcutWindow_, shortcut.modifiers);
        std::free(xcb_request_check(connection_, request));
    }
    shortcuts_.clear();
    shortcutWindow_ = 0;
    shortcutTimer_.stop();
#endif
}

void OverlayX11::setInputRegion(QWindow &window, const QRegion &region)
{
#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
    if (display_ && window.handle()) {
        QList<XRectangle> rectangles;
        rectangles.reserve(region.rectCount());
        const auto scale = window.devicePixelRatio();
        for (const auto &rect : region) {
            const auto x = qFloor(rect.x() * scale);
            const auto y = qFloor(rect.y() * scale);
            const auto right = qCeil((rect.x() + rect.width()) * scale);
            const auto bottom = qCeil((rect.y() + rect.height()) * scale);
            rectangles.append(XRectangle{static_cast<short>(x), static_cast<short>(y),
                                        static_cast<unsigned short>(right - x),
                                        static_cast<unsigned short>(bottom - y)});
        }
        XShapeCombineRectangles(display_, window.winId(), ShapeInput, 0, 0, rectangles.data(),
                                static_cast<int>(rectangles.size()), ShapeSet, Unsorted);
        XFlush(display_);
    }
#else
    Q_UNUSED(window)
    Q_UNUSED(region)
#endif
}

bool OverlayX11::nativeEventFilter(const QByteArray &type, void *message, qintptr *)
{
#if defined(CACT_HAS_X11_SHAPE) && QT_CONFIG(xcb)
    if (type == "xcb_generic_event_t") {
        const auto *event = static_cast<const xcb_generic_event_t *>(message);
        const auto eventType = event->response_type & 0x7f;
        if (shortcutWindow_ && (eventType == XCB_KEY_PRESS || eventType == XCB_KEY_RELEASE)) {
            const auto *key = static_cast<const xcb_key_press_event_t *>(message);
            if (key->event == shortcutWindow_) {
                if (eventType == XCB_KEY_RELEASE && returnHeld_ == key->detail) {
                    returnHeld_ = 0;
                    shortcutDeadline_ = QDeadlineTimer(2000);
                    shortcutTimer_.start();
                    return true;
                }
                if (eventType == XCB_KEY_PRESS) {
                    const auto shortcut = std::find_if(shortcuts_.cbegin(), shortcuts_.cend(), [key](const Shortcut &entry) {
                        return entry.key == key->detail && entry.modifiers == (key->state & 0xff);
                    });
                    if (shortcut != shortcuts_.cend()) {
                        shortcutOpensGameDraft_ = shortcut->gameDraft;
                        if (shortcut->gameDraft) {
                            // Let the passive grab consume both halves of Enter before opening the composer.
                            returnHeld_ = key->detail;
                            shortcutTimer_.stop();
                        } else {
                            xcb_ungrab_keyboard(connection_, XCB_CURRENT_TIME);
                            xcb_flush(connection_);
                            shortcutDeadline_ = QDeadlineTimer(2000);
                            shortcutTimer_.start();
                        }
                        return true;
                    }
                }
            }
        }
        if (eventType == XCB_PROPERTY_NOTIFY) {
            const auto *property = static_cast<const xcb_property_notify_event_t *>(message);
            if (property->window == root_) {
                if (property->atom == activeAtom_) {
                    shortcutTimer_.stop();
                    emit activeWindowChanged();
                } else if (property->atom == stackingAtom_) {
                    emit stackingChanged();
                }
            }
        }
    }
#else
    Q_UNUSED(type)
    Q_UNUSED(message)
#endif
    return false;
}

} // namespace cact
