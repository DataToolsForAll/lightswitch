// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef HOTKEYS_HPP_
#define HOTKEYS_HPP_

#include "Availability.hpp"

#include "WinSdk.h"

#include <optional>

#include <string>
#include <vector>

namespace lighting {
class Engine;
enum class SceneResult;
}

/**
 * Global keyboard shortcuts for a few actions, assigned by the user in the Hotkeys window (none
 * at first). Each is stored as a DWORD under the settings key, in the hotkey control's form: the
 * virtual key in the low byte, the HOTKEYF_ modifiers in the next; none stored, or 0, is no
 * shortcut. They are registered on the main window, whose WM_HOTKEY carries out the action.
 * Up to eight scenes can have a shortcut of their own too (SceneHotkeys.hpp).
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
    MonitorsOnOff,
    Count,
};

/// Registers every stored shortcut on `window` (and logs what could not be)
void RegisterAll(HWND window);
void UnregisterAll(HWND window);
/// What is stored, or which of it applies, was changed: Windows has the same ones as they. (Not while the
/// Hotkeys window is open: it registers them as it closes.)
void RegisterAgain();
/// The action of a WM_HOTKEY's wParam, if it is one of ours
std::optional<Action> FromId(WPARAM id);
/// The scene of a WM_HOTKEY's wParam (as Engine::ApplyPreset takes it), if it is a scene's
std::optional<std::wstring> SceneFromId(WPARAM id);
/// For the log
const char* LogName(Action action);

/// A scene was given another name (its shortcut goes with it), or was deleted (its shortcut is free)
void SceneRenamed(const std::wstring& from, const std::wstring& to);
void SceneDeleted(const std::wstring& scene);

/// Applies the saved preset after (+1) or before (-1) the one that came on last (by a hotkey, the menu,
/// a rule or lsw), in the order the scenes menu lists them. With none saved it goes through the
/// ready-made ones.
lighting::SceneResult StepScene(lighting::Engine& engine, int direction);

/// Whether two hotkey-control values register the same shortcut (RegisterHotKey ignores HOTKEYF_EXT)
inline bool SameShortcut(WORD a, WORD b)
{
    constexpr BYTE kModifiers = 0x07; // HOTKEYF_SHIFT | HOTKEYF_CONTROL | HOTKEYF_ALT
    return LOBYTE(a) != 0 && LOBYTE(a) == LOBYTE(b) && (HIBYTE(a) & kModifiers) == (HIBYTE(b) & kModifiers);
}

/// Whether the Hotkeys window has a row for an action on a PC that has had `seen`
/// (availability::Feature bits); the monitors' with the experimental option for them
constexpr bool RowApplies(Action action, unsigned seen, bool monitors)
{
    return action == Action::MicMute
        || (action == Action::MonitorsOnOff ? monitors
                                            : (seen & (action == Action::HdrOnOff ? availability::Hdr : availability::Lights)) != 0);
}

/// Opens the Hotkeys window (`seen`: see RowApplies) and returns when it closes. The shortcuts are off on `window` while
/// it is open (so pressing one assigns it instead of carrying it out) and registered again after.
/// `saved`: the user's own scenes, to give shortcuts to besides the ready-made ones; null: no rows for scenes.
void Show(HWND window, unsigned seen, const std::vector<std::wstring>* saved = nullptr);

} // namespace hotkeys

#endif // HOTKEYS_HPP_
