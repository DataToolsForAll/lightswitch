// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef HOTKEYS_HPP_
#define HOTKEYS_HPP_

#include "Availability.hpp"

#include "WinSdk.h"

#include <optional>

#include <string>

namespace lighting {
class Engine;
enum class SceneResult;
}

/**
 * Global keyboard shortcuts for a few actions, assigned by the user in the Hotkeys window (none
 * at first). Each is stored as a DWORD under the settings key, in the hotkey control's form: the
 * virtual key in the low byte, the HOTKEYF_ modifiers in the next; none stored, or 0, is no
 * shortcut. They are registered on the main window, whose WM_HOTKEY carries out the action.
 */
namespace hotkeys {

enum class Action
{
    LightingOnOff,
    HdrOnOff,
    NextScene,
    PreviousScene,
    Brighter,
    Dimmer,
    MicMute,
    Count,
};

/// Registers every stored shortcut on `window` (and logs what could not be)
void RegisterAll(HWND window);
void UnregisterAll(HWND window);
/// The action of a WM_HOTKEY's wParam, if it is one of ours
std::optional<Action> FromId(WPARAM id);
/// For the log
const char* LogName(Action action);

/// A scene has another name: the next step goes on from it
void SceneRenamed(const std::wstring& from, const std::wstring& to);

/// Applies the saved preset after (+1) or before (-1) the one the last call applied, in the
/// order the scenes menu lists them. With none saved it goes through the ready-made ones.
lighting::SceneResult StepScene(lighting::Engine& engine, int direction);

/// Whether two hotkey-control values register the same shortcut (RegisterHotKey ignores HOTKEYF_EXT)
inline bool SameShortcut(WORD a, WORD b)
{
    constexpr BYTE kModifiers = 0x07; // HOTKEYF_SHIFT | HOTKEYF_CONTROL | HOTKEYF_ALT
    return LOBYTE(a) != 0 && LOBYTE(a) == LOBYTE(b) && (HIBYTE(a) & kModifiers) == (HIBYTE(b) & kModifiers);
}

/// Whether the Hotkeys window has a row for an action on a PC that has had `seen`
/// (availability::Feature bits)
constexpr bool RowApplies(Action action, unsigned seen)
{
    return action == Action::MicMute || (seen & (action == Action::HdrOnOff ? availability::Hdr : availability::Lights));
}

/// Opens the Hotkeys window (`seen`: see RowApplies) and returns when it closes. The shortcuts are off on `window` while
/// it is open (so pressing one assigns it instead of carrying it out) and registered again after.
void Show(HWND window, unsigned seen);

} // namespace hotkeys

#endif // HOTKEYS_HPP_
