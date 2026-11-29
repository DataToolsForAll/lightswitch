// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// The program's presence in the notification area: one icon, its tooltip and balloons, the
// menu it pops up (and the flyout's settings menu made from it), and keeping all of that in
// step with Explorer and the taskbar's look.

#ifndef TRAY_HPP_
#define TRAY_HPP_

#include "WinSdk.h"

#include <optional>
#include <string>
#include <string_view>

#include <shellapi.h>

class Tray
{
public:
    /// Where the icon's notifications go: a window, the message it receives them as, and a
    /// timer id on that window the tray may use for retrying
    struct Wiring
    {
        HWND window = nullptr;
        UINT callback_message = 0;
        UINT_PTR retry_timer = 0;
    };

    explicit Tray(const Wiring& wiring);
    ~Tray();
    Tray(const Tray&) = delete;
    Tray& operator=(const Tray&) = delete;

    /// Puts the icon in the notification area. When there is no notification area yet (an
    /// early start at sign-in, Explorer restarting) it keeps trying every few seconds.
    void Show(std::wstring_view tooltip);
    /// Takes the icon away (at quit and at sign-out)
    void Hide();
    bool Visible() const { return shown; }

    /// New tooltip text; nothing is sent to the shell when it is unchanged
    void SetTooltip(std::wstring_view tooltip);
    /// A balloon notification (NIIF_INFO, NIIF_WARNING or NIIF_ERROR)
    void Notify(std::wstring_view title, std::wstring_view text, DWORD kind);
    /// Where the icon is on screen, when the shell says
    std::optional<RECT> Bounds() const;
    /// Gives the keyboard focus back to the icon (after a keyboard user closed the flyout)
    void ReturnFocus();

    /// The icon says whether HDR is on (the yellow sun) or not (the same sun in grey)
    void SetHdrOn(bool on);
    /// The taskbar's colours or settings changed: picks the matching glyph and menu colours
    void FollowTaskbarLook();
    /// The display layout changed: loads the glyph again if the taskbar's DPI is new
    void FollowTaskbarDpi();

    /**
     * Messages the tray looks after on the window's behalf: "TaskbarCreated" (Explorer started
     * again: the icon has to be added again) and its retry timer. True when it was one of those.
     */
    bool Handles(UINT message, WPARAM wparam);

    /// The first popup of the MENU_TRAY resource, for the caller to fill in before Track
    HMENU Menu() const { return menu; }

    enum class Anchor
    {
        AtPoint,    ///< opens from the point, towards the reading direction (a right-click)
        AbovePoint, ///< ends above and left of the point (a button at the bottom of the flyout)
        BelowPoint, ///< opens below and right of the point (a button inside the flyout)
    };
    /// Runs a popup menu modally and returns the chosen command, 0 for none
    static UINT Track(HMENU popup, HWND owner, POINT at, Anchor anchor);

private:
    Wiring wiring;
    UINT taskbar_created = 0;
    HMENU menu_resource = nullptr;
    HMENU menu = nullptr;

    bool shown = false;
    bool want_shown = false;
    std::wstring tip;
    HICON glyph = nullptr;
    bool light_glyph = true;
    bool hdr_on = false;
    UINT glyph_dpi = 0;

    void LoadGlyph();
    bool AddToShell();
    void ArmRetry();
    bool Send(DWORD message, NOTIFYICONDATAW& data) const;
    NOTIFYICONDATAW Base() const;
};

/* The two menus share their items: the icon's right-click menu (quick actions, then the
 * Settings and Help submenus, then Quit) and the flyout's settings button, which shows the
 * same Settings and Help items as one list, so that every settings window and switch is one
 * click after the button. */
namespace tray_menu {
/// The settings button's menu, made from the icon's menu (Tray::Menu or the MENU_TRAY
/// resource's first popup): the Settings items, the Help items, Quit. The caller destroys it.
HMENU BuildSettings(HMENU tray_menu);
/// The settings items' ticks and texts as the stored settings have them, in either menu.
/// `helper_busy`: the sensor helper is being installed or removed.
void FillSettings(HMENU menu, bool helper_busy);
/// "Stats page…" (the Universal Screen's stats page options) before "HDR for programs…", in
/// either menu; RemoveStatsPage takes it out again (the icon's menu is kept between uses)
void AddStatsPage(HMENU menu);
void RemoveStatsPage(HMENU menu);
} // namespace tray_menu

#endif // TRAY_HPP_
