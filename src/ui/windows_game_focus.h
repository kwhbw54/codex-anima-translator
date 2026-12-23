#pragma once

#include <QWindow>
#include <qt_windows.h>

namespace cact {

class WindowsGameFocus {
public:
    enum class PasteResult { Waiting, Sent, Skipped };

    [[nodiscard]] static WindowsGameFocus capture(WId gameWindow);
    [[nodiscard]] explicit operator bool() const { return window_ != nullptr; }
    [[nodiscard]] bool restoreFrom(WId editorWindow) const;
    [[nodiscard]] PasteResult pasteWhenFocused(WId editorWindow) const;
    [[nodiscard]] static bool pasteKeysReleased();

private:
    [[nodiscard]] DWORD liveThread() const;

    HWND window_ = nullptr;
    HWND originalFocus_ = nullptr;
    DWORD process_ = 0;
};

} // namespace cact
