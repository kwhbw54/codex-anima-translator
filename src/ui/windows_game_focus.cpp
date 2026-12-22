#include "windows_game_focus.h"

#include "windows_game_window.h"

#include <algorithm>
#include <array>

namespace cact {
namespace {

HWND keyboardFocus(DWORD thread, HWND game)
{
    GUITHREADINFO info{};
    info.cbSize = sizeof(info);
    constexpr DWORD menuFlags = GUI_INMENUMODE | GUI_SYSTEMMENUMODE | GUI_POPUPMENUMODE;
    if (!GetGUIThreadInfo(thread, &info) || info.hwndActive != game || (info.flags & menuFlags)) {
        return nullptr;
    }
    return info.hwndFocus == game || IsChild(game, info.hwndFocus) ? info.hwndFocus : nullptr;
}

INPUT keyInput(WORD key, bool release = false)
{
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = key;
    input.ki.dwFlags = release ? KEYEVENTF_KEYUP : 0;
    return input;
}

bool keyDown(int key)
{
    return GetAsyncKeyState(key) & 0x8000;
}

} // namespace

WindowsGameFocus WindowsGameFocus::capture(WId gameWindow)
{
    const auto window = reinterpret_cast<HWND>(gameWindow);
    if (!window || GetForegroundWindow() != window || !isCodexAnimaWindow(window)) {
        return {};
    }
    WindowsGameFocus game;
    const auto thread = GetWindowThreadProcessId(window, &game.process_);
    if (!thread) {
        return {};
    }
    game.window_ = window;
    game.originalFocus_ = keyboardFocus(thread, window);
    return game;
}

DWORD WindowsGameFocus::liveThread() const
{
    DWORD process = 0;
    const auto thread = GetWindowThreadProcessId(window_, &process);
    return process == process_ && isCodexAnimaWindow(window_) ? thread : 0;
}

bool WindowsGameFocus::restoreFrom(WId editorWindow) const
{
    if (!liveThread()) {
        return false;
    }
    const auto foreground = GetForegroundWindow();
    return foreground == window_ ||
        (foreground == reinterpret_cast<HWND>(editorWindow) && SetForegroundWindow(window_));
}

bool WindowsGameFocus::pasteKeysReleased()
{
    constexpr std::array keys{VK_RETURN, VK_CONTROL, VK_SHIFT, VK_MENU, VK_LWIN, VK_RWIN, int('V')};
    return std::ranges::none_of(keys, keyDown);
}

WindowsGameFocus::PasteResult WindowsGameFocus::pasteWhenFocused(WId editorWindow) const
{
    const auto thread = liveThread();
    const auto foreground = GetForegroundWindow();
    if (!thread || (foreground && foreground != window_ && foreground != reinterpret_cast<HWND>(editorWindow))) {
        return PasteResult::Skipped;
    }
    if (keyDown(VK_ESCAPE) || keyDown(VK_RETURN) || keyDown('V')) {
        return PasteResult::Skipped;
    }
    if (foreground != window_) {
        return PasteResult::Waiting;
    }
    const auto focused = keyboardFocus(thread, window_);
    if (!focused || (originalFocus_ && focused != originalFocus_) || !pasteKeysReleased()) {
        return PasteResult::Waiting;
    }
    auto input = std::array{keyInput(VK_LCONTROL), keyInput('V'), keyInput('V', true), keyInput(VK_LCONTROL, true)};
    if (GetForegroundWindow() != window_) {
        return PasteResult::Skipped;
    }
    const auto inserted = SendInput(static_cast<UINT>(input.size()), input.data(), sizeof(INPUT));
    if (inserted == input.size()) {
        return PasteResult::Sent;
    }
    if (inserted > 0) {
        // Release any key that was queued before the partial failure.
        const auto firstRelease = inserted == 2 ? 2u : 3u;
        SendInput(static_cast<UINT>(input.size()) - firstRelease, input.data() + firstRelease, sizeof(INPUT));
    }
    return PasteResult::Skipped;
}

} // namespace cact
