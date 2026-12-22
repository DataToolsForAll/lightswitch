// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef MODAL_HPP_
#define MODAL_HPP_

#include "WinSdk.h"

/**
 * Menus, dialogs, message boxes and file pickers run their own message loops. If the program
 * quit inside one of them, the window and objects that loop returns into would be gone. So every
 * such loop is wrapped in a modal::Scope, and a quit that arrives meanwhile is held back until
 * the last of them has returned. UI thread only.
 */
namespace modal {

namespace detail {
inline int depth = 0;
inline bool quit_pending = false;
inline HWND quit_target = nullptr;
inline UINT quit_message = 0;
inline WPARAM quit_wparam = 0;
inline bool (*takes_dialog_keys)(HWND) = nullptr;
} // namespace detail

/// Which windows without a loop of their own (Lighting setup, say) have Tab, Escape and Enter work as in a dialog
inline void SetDialogKeys(bool (*takes)(HWND window))
{
    detail::takes_dialog_keys = takes;
}

/// For every message loop those windows may be open beside: true when the message was such a key, and is dealt with
inline bool DialogKey(MSG& msg)
{
    if (msg.message < WM_KEYFIRST || msg.message > WM_KEYLAST || !msg.hwnd || !detail::takes_dialog_keys)
        return false;
    HWND root = GetAncestor(msg.hwnd, GA_ROOT);
    return root && detail::takes_dialog_keys(root) && IsDialogMessageW(root, &msg);
}

/// Where the held-back quit goes once no modal loop runs any more (WM_COMMAND CMD_QUIT, say)
inline void SetQuitTarget(HWND hwnd, UINT message, WPARAM wparam)
{
    detail::quit_target = hwnd;
    detail::quit_message = message;
    detail::quit_wparam = wparam;
}

inline bool Active()
{
    return detail::depth > 0;
}

/// Asks whatever holds a modal loop to give it up: an open menu, and the dialog, message box or
/// file picker on top (each closes as if cancelled; one below it is disabled until then)
inline void CloseTopmost()
{
    EndMenu();
    EnumThreadWindows(
        GetCurrentThreadId(),
        [](HWND hwnd, LPARAM) -> BOOL {
            wchar_t class_name[16] = {};
            if (IsWindowVisible(hwnd) && IsWindowEnabled(hwnd) && GetClassNameW(hwnd, class_name, 16)
                && lstrcmpW(class_name, L"#32770") == 0)
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return TRUE;
        },
        0);
}

/// Remembers the quit for when the last modal loop has returned, and asks the loops to end: a
/// welcome dialog left open must not keep an installer or the user waiting for the program to go
inline void RequestQuit()
{
    detail::quit_pending = true;
    CloseTopmost();
    // (a quit that was sent, not posted, wakes no loop by itself: Windows' own way to close programs)
    if (detail::quit_target)
        PostMessageW(detail::quit_target, WM_NULL, 0, 0);
}

/// A quit is held back: a loop of a window of our own (which CloseTopmost doesn't know) checks
/// this and ends itself
inline bool QuitRequested()
{
    return detail::quit_pending;
}

inline void Enter()
{
    detail::depth++;
}

inline void Leave()
{
    detail::depth--;
    if (!detail::quit_pending)
        return;
    if (detail::depth > 0) {
        CloseTopmost(); // the loop underneath is next
        return;
    }
    detail::quit_pending = false;
    if (detail::quit_target)
        PostMessageW(detail::quit_target, detail::quit_message, detail::quit_wparam, 0);
}

struct Scope
{
    Scope() { Enter(); }
    ~Scope() { Leave(); }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

} // namespace modal

#endif // MODAL_HPP_
