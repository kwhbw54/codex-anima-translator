#pragma once

#include <qt_windows.h>

#include <array>
#include <string_view>

namespace cact {

[[nodiscard]] inline bool isCodexAnimaWindow(HWND window)
{
    std::array<wchar_t, 64> title{};
    return IsWindowVisible(window) &&
        GetWindowTextW(window, title.data(), static_cast<int>(title.size())) != 0 &&
        std::wstring_view(title.data()) == L"Codex Anima";
}

} // namespace cact
