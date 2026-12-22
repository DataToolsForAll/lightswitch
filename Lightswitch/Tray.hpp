// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// The program's presence in the notification area: an icon, its tooltip and balloons, the
// menu it pops up (and the flyout's settings menu made from it), and keeping all of that in
// step with Explorer and the taskbar's look. The program has its own icon (number 1) and, while
// audio has an icon of its own, the audio icon (number 2), each a Tray.

#ifndef TRAY_HPP_
#define TRAY_HPP_

#include "Settings.hpp"
#include "WinSdk.h"

#include <functional>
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

    /// Makes the icon's glyph at run time: for the taskbar's DPI, exactly `width` by `height`
    /// pixels, light (for a dark or colored taskbar) or dark. The tray destroys what it returns.
    using GlyphMaker = std::function<HICON(UINT dpi, int width, int height, bool light_glyph)>;

    /// `number`: the icon's number within the window (each icon of a window has its own).
    /// `glyph_maker`: draws the glyph; without one the icon is the HDR sun of the resources.
    explicit Tray(const Wiring& wiring, UINT number = 1, GlyphMaker glyph_maker = {});
    ~Tray();
    Tray(const Tray&) = delete;
    Tray& operator=(const Tray&) = delete;

    /// Puts the icon in the notification area. When there is no notification area yet (an
    /// early start at sign-in, Explorer restarting) it keeps trying every few seconds.
    void Show(std::wstring_view tooltip);
    /// Takes the icon away (at quit and at sign-out)
    void Hide();
    bool Visible() const { return shown; }

    /// New tooltip text; nothing is sent to the shell when it is unchanged (or while held)
    void SetTooltip(std::wstring_view tooltip);
    /// The tooltip text, as last set
    const std::wstring& Tooltip() const { return tip; }
    /**
     * While held, the shell shows no tooltip for the icon (one up now goes) and new texts are
     * only kept: for the wheel turning over it, while a TrayTip of the program's own shows the
     * value. Let go, the shell has the latest text again.
     */
    void HoldTooltip(bool hold);
    /// Whether the taskbar is dark (or colored): the glyph is drawn light
    bool DarkTaskbar() const { return light_glyph; }
    /// A balloon notification (NIIF_INFO, NIIF_WARNING or NIIF_ERROR). One that can't be shown
    /// now is dropped; with `queue`, Windows keeps it for when it can.
    void Notify(std::wstring_view title, std::wstring_view text, DWORD kind, bool queue = false);
    /// Where the icon is on screen, when the shell says
    std::optional<RECT> Bounds() const;
    /// Gives the keyboard focus back to the icon (after a keyboard user closed the flyout)
    void ReturnFocus();

    /// The icon says whether HDR is on (the yellow sun) or not (the same sun in grey)
    void SetHdrOn(bool on);
    /// How bright the sun is drawn, 0-100 (a level it stands for: dim at 0, full at 100); -1 full
    void SetLevel(int percent);
    /// With a glyph maker: makes the glyph again (what it shows has changed) and, while the icon
    /// is shown, gives it to the shell
    void RefreshGlyph();
    /// The taskbar's colors or settings changed: picks the matching glyph and menu colors
    void FollowTaskbarLook();
    /// The display layout changed: loads the glyph again if the taskbar's DPI is new
    void FollowTaskbarDpi();

    /**
     * Messages the tray looks after on the window's behalf: "TaskbarCreated" (Explorer started
     * again: the icon has to be added again) and its retry timer. True when it was one of those.
     * Every icon of the window has to see "TaskbarCreated": the caller asks each of them, not
     * only up to the first that says true.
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
    UINT number = 1;
    GlyphMaker make_glyph;
    UINT taskbar_created = 0;
    HMENU menu_resource = nullptr;
    HMENU menu = nullptr;

    bool shown = false;
    bool tip_held = false;
    bool want_shown = false;
    std::wstring tip;
    HICON glyph = nullptr;
    bool light_glyph = true;
    bool hdr_on = false;
    int level = -1;
    UINT glyph_dpi = 0;

    void LoadGlyph();
    /// Gives the glyph to the shell while the icon is shown
    void SendGlyph();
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
/// The fans' submenu, below the sensor helper's item, while fan control is unlocked (FillSettings does it)
void FillFans(HMENU menu, const settings::FanControl& fans, bool sensors_on, bool helper_busy);
/// "Stats page…" (the Universal Screen's stats page options) before "HDR for programs…", in
/// either menu; RemoveStatsPage takes it out again (the icon's menu is kept between uses)
void AddStatsPage(HMENU menu);
void RemoveStatsPage(HMENU menu);
} // namespace tray_menu

/* Notification icon glyphs drawn from Windows' own icon font, so that an icon made at run time
 * (the audio icon's volume, by level) looks like Windows' own icons beside it. */
namespace tray_glyph {
/// The glyph of Segoe Fluent Icons (Segoe MDL2 Assets where that is missing) as a 32-bit icon
/// of exactly `width` by `height` pixels: white for `light` (a dark taskbar), else black, its
/// edges in the alpha channel. It is as large as fits and centred, judged by `frame` (0: the
/// glyph itself): glyphs of a set drawn with the same frame keep the same size and place.
/// nullptr when it could not be made. The caller destroys it. `bar` 0-100: a level bar at the
/// right edge, filled from the bottom by that much (the glyph made narrower for it); -1 none.
/// `alpha`: the glyph's opacity, 0-255 (a state that is off, drawn faint).
/// `badge`: a dot of that color (0xRRGGBB) in the lower left corner, for a state that wants
/// noticing (a muted microphone); 0 for none
HICON FromFont(wchar_t glyph, int width, int height, bool light, wchar_t frame = 0, int bar = -1, int alpha = 255,
               uint32_t badge = 0);
/// An icon of the resources (`resource`) at exactly `width` by `height` pixels, its opacity
/// scaled by `alpha` (0-255). The caller destroys it.
HICON Dimmed(int resource, int width, int height, int alpha);
/// The opacity a level of 0-100 is drawn with: faint at 0, full at 100
int LevelAlpha(int percent);
} // namespace tray_glyph

#endif // TRAY_HPP_
