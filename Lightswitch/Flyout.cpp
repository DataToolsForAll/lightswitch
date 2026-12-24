// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "Flyout.hpp"
#include "FlyoutKeys.hpp"

#include "Access.hpp"
#include "AudioPanel.hpp"
#include "Availability.hpp"
#include "FlyoutUI.hpp"
#include "UiTheme.hpp"
#include "Lang.hpp"
#include "LangUse.hpp"
#include "LightingPanel.hpp"
#include "LightingSetup.hpp"
#include "Lang.hpp"
#include "InfoWindow.hpp"
#include "Modal.hpp"
#include "NightLight.hpp"

#include "UiText.h"
#include "ResourceIds.h"
#include "Theme.hpp"
#include "WinBuild.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <vector>

#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <wincodec.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <windowsx.h>

// Not in all SDK headers
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
static constexpr DWORD corner_round = 2;     // DWMWCP_ROUND
static constexpr DWORD backdrop_none = 1;    // DWMSBT_NONE
static constexpr DWORD backdrop_acrylic = 3; // DWMSBT_TRANSIENTWINDOW

using steady_clock = std::chrono::steady_clock;

static const wchar_t flyout_class_name[] = L"LightswitchFlyout";

static constexpr UINT_PTR TIMER_ANIMATE = 1;
/// The page on screen wants Tick about 30 times a second (the Audio page's level meters)
static constexpr UINT_PTR TIMER_PAGE = 2;
/// Runs once, a while after the flyout closed: what drawing holds is given back (see LetGoOfDrawing)
static constexpr UINT_PTR TIMER_LET_GO = 3;
static constexpr UINT let_go_ms = 10 * 60 * 1000;
static constexpr UINT page_tick_ms = 33;
/// The Night light state value changed (posted by nightlight::Watch while the flyout is open)
static constexpr UINT WM_NIGHT_LIGHT_CHANGED = WM_APP + 41;
/// A screen reader asked for something: done once its call has returned (see Access.hpp)
static constexpr UINT WM_ACCESS = WM_APP + 42;

// Layout constants, in DIPs
static constexpr float flyout_width = 400.f;
static constexpr float pad_x = 16.f;
static constexpr float pad_top = 14.f;
static constexpr float pad_bottom = 14.f;
static constexpr float header_height = 30.f;    // a display's name (as the Audio page's headings), its HDR tag and its role
// The Display and Screen tabs' cards, as the Audio page has them: a display, or the screen, on a
// card 8 DIPs in from the page's edges, its rows inside at their usual places
static constexpr float card_top = 8.f;
static constexpr float card_pad = 6.f;
static constexpr float card_gap = 10.f;
static constexpr float caption_height = 18.f;   // above each slider: what it sets (SDR content: its nits)
static constexpr float note_height = 22.f;      // a display none of whose sliders works now: why, on a caption line, in place of them
static constexpr float slider_row_height = 36.f;  // the Screen tab's backlight
static constexpr float display_row_height = 32.f; // a display's slider, under its caption line
static constexpr float item_gap = 10.f;
static constexpr float message_height = 56.f;
static constexpr float footer_height = 60.f;
static constexpr float thumb_outer_radius = 10.f;
static constexpr float rail_height = 4.f;
static constexpr float toggle_width = 40.f;
static constexpr float toggle_height = 20.f;
static constexpr float tag_height = 18.f;       // the HDR tag beside a display's name
static constexpr float slider_tag_height = 16.f; // linked, mixed HDR: the displays' tag beside a slider's name
static constexpr float slider_tag_gap = 4.f;     // ... and the room above the first, clear of the header's descenders
static constexpr float cell_caption_height = 16.f; // the bottom bar: a switch's name above it
static constexpr float button_size = 36.f;
static constexpr float screen_margin = 12.f;
static constexpr float slide_distance = 28.f;
static constexpr auto slide_duration = std::chrono::milliseconds(220);
// Ignore value updates from hardware for a while after the user changed a slider
static constexpr auto user_change_grace = std::chrono::milliseconds(1500);

// Glyphs in "Segoe Fluent Icons" / "Segoe MDL2 Assets"
static constexpr wchar_t glyph_brightness[] = L"";
static constexpr wchar_t glyph_settings[] = L"";
static constexpr wchar_t glyph_monitor[] = L"";
static constexpr wchar_t glyph_popout[] = L"\uE8A7"; // OpenInNewWindow
static constexpr wchar_t glyph_laptop[] = L"";
static constexpr wchar_t glyph_all_displays[] = L"";
static constexpr wchar_t glyph_display_settings[] = L""; // a monitor (TVMonitor)

template<typename T> static void SafeRelease(T*& p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

static D2D1_COLOR_F RGBColor(uint32_t rgb, float alpha = 1.f)
{
    return D2D1::ColorF(((rgb >> 16) & 0xff) / 255.f, ((rgb >> 8) & 0xff) / 255.f, (rgb & 0xff) / 255.f, alpha);
}

static D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float alpha)
{
    c.a *= alpha;
    return c;
}

static float EaseOutQuart(float t)
{
    t = std::clamp(t, 0.f, 1.f);
    float inv = 1.f - t;
    return 1.f - inv * inv * inv * inv;
}

namespace {

enum class Target
{
    None,
    Slider,
    Toggle,           // bottom bar: the HDR switch
    NightLight,       // bottom bar: the Night light switch
    Settings,
    OpenRGB,          // Lighting page, the row above the bottom bar: restart OpenRGB
    ScreenMode,       // screen page: Off / Picture / Stats (index = mode)
    ScreenPicture,    // screen page: "Picture…"
    ScreenBackground, // screen page: "Background…"
    ScreenStats,      // screen page: "Stats page…"
    ScreenRotation,   // screen page: the rotation (index -1 / 1 = the arrows, 0 = its name)
    ScreenBacklight,  // screen page: the LCD's backlight slider
    ScreenReconnect,  // screen page: restart the screen's USB hub (a frozen or lost LCD)
    Tab,              // the Display / Lighting / Audio / Screen tabs (index = the tab's place on the bar)
    PopOut,           // the pop-out button at the Lighting or Audio tab's right end (index = the tab's number): the page to its own notification icon
    Panel,            // a control on the Lighting or Audio page (index = its place in the page's focus order)
    LightingSwitch,   // bottom bar: the lighting master switch (the same as the Lighting page's)
    DisplaySettings,  // bottom bar: Windows' display settings
    Monitors,         // display page: the monitors off while a virtual display is used
    LinkDisplays,     // display page: the Link displays switch
    Redetect,         // display page: look for displays again
};

struct HitResult
{
    Target target = Target::None;
    int index = -1; // slider index

    bool operator==(const HitResult&) const = default;
};

struct Item
{
    std::wstring key; // empty: all displays
    std::wstring name;
    bool internal = false;
    bool all = false;
    /* A display has the sliders that change its brightness in its present HDR state: SDR
     * content with HDR on, the backlight with HDR off (with HDR on too where the user asked for
     * it and the monitor follows it). The first carries the display's header line (name, HDR
     * tag, role), and each has its own caption line above it. A display with none of them has
     * a note instead, a line saying why. */
    brightness::Kind kind = brightness::Kind::Backlight;
    bool first = true;   // the display's first (or only) slider
    bool note = false;   // no slider: the line in `note_text`, under the header
    std::wstring note_text;
    float note_line = caption_height; ///< its height: more where it takes a second line
    brightness::Method method = brightness::Method::None;
    hdrctl::State hdr_state = hdrctl::State::Unavailable;
    bool enabled = false;   // a slider (not a note): it can be dragged
    bool has_value = false;
    int value = 0;
    unsigned steps = 100; ///< how many the control has (see brightness::StepTo)
    /// Linked: the displays it moves are not all at `value` (it shows the first one's)
    bool values_differ = false;
    steady_clock::time_point last_user_change;
    std::wstring tag;  // the first slider: "HDR On", "HDR Off", "No HDR" (linked: all displays')
    std::wstring role; // the first slider: "Primary" / "Secondary" (none with one display, or linked)
    /// Linked, with mixed HDR states: which displays this slider moves and their state, in a tag
    /// beside its name ("Primary – HDR On"); the header then says only "All displays"
    std::wstring displays;

    // Animation state
    float thumb_radius = 6.f;
    float shown_value = 0.f;

    // Layout
    D2D1_RECT_F header {};  // the display's header line (first slider only)
    D2D1_RECT_F card {};    // the card of the display's sliders (first slider only)
    D2D1_RECT_F caption {}; // the slider's own caption line
    D2D1_RECT_F row {};
    float rail_x0 = 0, rail_x1 = 0;
};

using Colors = UiColors;

} // anonymous namespace

struct Flyout::Impl : reader::Host
{
    Flyout& owner;
    brightness::Service& service;
    Callbacks callbacks;

    // Graphics
    ID2D1Factory* d2d_factory = nullptr;
    IDWriteFactory* dwrite_factory = nullptr;
    ID2D1HwndRenderTarget* hwnd_target = nullptr;
    ID2D1RenderTarget* render_target = nullptr; // target currently drawn to
    ID2D1SolidColorBrush* brush = nullptr;
    IDWriteTextFormat* fmt_name = nullptr;
    IDWriteTextFormat* fmt_heading = nullptr; // a display's or the screen's name: 18px semibold, as the Audio page's headings
    IDWriteTextFormat* fmt_caption = nullptr;
    IDWriteTextFormat* fmt_status = nullptr; ///< fmt_caption with an ellipsis: the Screen tab's status
    IDWriteTextFormat* fmt_value = nullptr;
    IDWriteTextFormat* fmt_icon = nullptr;
    IDWriteTextFormat* fmt_icon_small = nullptr;
    IDWriteTextFormat* fmt_message = nullptr;
    IDWriteTextFormat* fmt_small = nullptr;
    IDWriteTextFormat* fmt_tag = nullptr; ///< 11px, centred: the HDR tags
    IDWriteTextFormat* fmt_menu = nullptr; ///< 12px, leading: design previews of the menus
    IDWriteTextFormat* fmt_menu_icon = nullptr; ///< ... their ticks and submenu arrows
    IDWriteInlineObject* ellipsis = nullptr;

    /// Lightswitch's flyout, or the audio or lighting notification icon's (that page alone)
    Kind kind = Kind::Main;

    // The Lighting and Audio pages, each a FlyoutPage in the scrolling viewport
    lighting::Engine* lighting = nullptr;
    std::unique_ptr<LightingPanel> panel;
    std::unique_ptr<AudioPanel> audio_panel;
    /// Kind::Main: the Audio tab is there (not while audio has its own notification icon)
    bool audio_tab_shown = true;
    /// Kind::Main: the Lighting tab is there (not while lighting has its own notification icon)
    bool lighting_tab_shown = true;
    int tab = kDisplayTab;       // the tab's number (kDisplayTab...); its place on the bar is worked out
    int tab_hover = -1;          // a place on the bar
    D2D1_RECT_F tab_rects[4] {}; // by place on the bar
    /// The pop-out buttons, by tab number (Lighting and Audio): inside the tab, at its right end;
    /// empty where there is none
    D2D1_RECT_F popout_rects[4] {};
    float tab_gap = 4.f;         // between a tab's icon and its name
    bool tab_icons_only = false; // the names don't fit: every tab shows its icon alone
    bool tab_words_only = false; ///< ... or the names alone
    float viewport_top = 0.f;
    float viewport_height = 0.f;
    float panel_height = 0.f;
    float scroll = 0.f;
    float max_height = 2000.f;   // available height on the monitor, DIPs
    /* The viewport's height kept while the page changed by itself (apps came or went on the Audio
     * page): the flyout, anchored at the taskbar, would otherwise move every row under the mouse.
     * -1: none; the page's own height counts again after a relayout the user caused (a fold) and
     * when another page or none is shown. */
    float held_viewport = -1.f;
    bool panel_capture = false;
    /// The page told it is on screen (FlyoutPage::Shown), and whether its tick timer runs
    FlyoutPage* shown_page = nullptr;
    bool page_timer = false;

    // Appearance
    Colors colors;
    bool dark = true;
    bool high_contrast = false;
    bool use_backdrop = false;
    bool is_win11 = false;
    UINT dpi = 96;

    // Content
    std::vector<Item> items;
    std::vector<UiCutText> cut_texts; ///< the last frame's texts that had too little room
    bool ready = false;
    bool linked = false;
    /// More displays than fit on the screen: shown linked, whatever the setting
    bool forced_linked = false;
    int display_count = 0;
    hdrctl::State hdr_state = hdrctl::State::Unavailable;
    bool hdr_switching = false;
    /// Design aid (--render-flyout): these displays instead of the service's
    std::optional<std::vector<brightness::DisplayState>> preview_displays;
    bool preview_night = false; // ... and Night light as staged, not as read

    // The Display page's last row: Link displays and Redetect
    D2D1_RECT_F link_row {};
    D2D1_RECT_F link_toggle_rect {};
    D2D1_RECT_F redetect_rect {};
    // The row above it, while a virtual display is used: the monitors
    bool monitors_shown = false, monitors_on = true, monitors_switching = false, monitors_out_of_reach = false;
    D2D1_RECT_F monitors_row {};
    D2D1_RECT_F monitors_toggle_rect {};
    steady_clock::time_point redetect_until {}; ///< looking for displays: until the answer, or this long

    // Night light (bottom bar); its switch is left out where the state can't be read
    bool night_supported = false;
    bool night_on = false;
    std::unique_ptr<nightlight::Watch> night_watch; // while the flyout is open
    D2D1_RECT_F night_toggle_rect {};

    // The bottom bar's switches, a cell each (a caption above the switch); the lighting master
    // switch is the Lighting page's, the engine's state shown twice
    D2D1_RECT_F hdr_cell {}, night_cell {}, lighting_cell {};
    D2D1_RECT_F lighting_toggle_rect {};
    D2D1_RECT_F display_settings_rect {};
    bool lighting_on = false;

    // The Universal Screen's tab, and the lighting buttons of the bottom bar
    bool show_screen = false;
    /// The flyout was on the Screen tab when the screen went: if it is back before the flyout
    /// opens again, the flyout opens on it
    bool screen_tab_lost = false;
    bool preview_screen = false; // sample state for the design preview
    int screen_mode = 0;
    int screen_rotation = 0;
    int screen_backlight = 0;
    std::wstring screen_status;
    std::wstring screen_title = L"Universal Screen"; ///< which screen the tab is for
    /// The screen's LCD is on USB. When its ring is and its LCD is not (the LCD dropped off), the
    /// tab stays, its controls are stored for when the LCD is back, and a note line says so.
    bool screen_on_usb = true;
    bool openrgb_installed = false;
    bool openrgb_service = false;
    /// OpenRGB has stopped answering and Lightswitch can restart it (its service, or a copy
    /// Lightswitch started), or such a restart is under way: only then does the bottom bar
    /// show "Restart OpenRGB". (Lighting setup has the button at all times.)
    bool openrgb_restartable = false;
    bool openrgb_restarting = false;
    D2D1_RECT_F screen_header {};
    D2D1_RECT_F screen_card {};
    D2D1_RECT_F screen_note {}; // the line under the header while the screen is not on USB
    D2D1_RECT_F screen_mode_rects[3] {};
    D2D1_RECT_F screen_picture_rect {};
    D2D1_RECT_F screen_background_rect {};
    D2D1_RECT_F screen_stats_rect {};
    D2D1_RECT_F screen_rotation_row {};
    D2D1_RECT_F screen_rotation_rects[3] {}; // left arrow, name, right arrow
    D2D1_RECT_F screen_backlight_row {};
    D2D1_RECT_F screen_reconnect_row {}, screen_reconnect_rect {};
    bool screen_can_reconnect = false, screen_reconnecting = false;
    int screen_port_reset = 0; ///< the sensor helper resets its USB port: 1 resets to come, 2 it gave up
    float backlight_x0 = 0, backlight_x1 = 0; // its rail
    bool backlight_drag = false;
    float backlight_thumb = 6.f;
    D2D1_RECT_F openrgb_rect {};

    // Layout
    float height = 200.f;
    float footer_top = 0.f;
    D2D1_RECT_F message_rect {};
    D2D1_RECT_F toggle_rect {};
    unsigned seen = availability::kEverything; ///< what this PC has ever had (see SetSeen)
    D2D1_RECT_F settings_rect {};

    // Interaction
    HitResult hover;
    HitResult pressed;
    int focus = -1; // index into focus order
    bool show_focus = false;
    int dragging = -1;
    bool tracking_mouse = false;
    HWND tip_window = nullptr; ///< the tooltip (one tool: the whole flyout)
    std::wstring tip_text;     ///< what it says for the place under the pointer
    int wheel_accum = 0;
    /* The wheel scrolled the page a moment ago, the pointer where it is now: the wheel goes on
     * scrolling rather than turning the slider that has come under the pointer */
    steady_clock::time_point wheel_scrolled_at {};
    /// Until then, left clicks are ignored (IgnoreClicksFor: the second click of a double-click on
    /// the other flyout's move button would land on this one, just opened under the pointer)
    steady_clock::time_point ignore_clicks_until {};
    POINT wheel_scrolled_pt { LONG_MIN, LONG_MIN };

    // Animation
    float toggle_pos = 0.f;    // 0 = off, 1 = on
    float toggle_knob = 12.f;  // knob diameter
    float night_pos = 0.f;     // the Night light switch, likewise
    float night_knob = 12.f;
    float lighting_pos = 0.f;  // the lighting master switch
    float lighting_knob = 12.f;
    float link_pos = 0.f;      // Link displays
    float link_knob = 12.f;
    float monitors_pos = 1.f;  // Monitors
    float monitors_knob = 12.f;
    float settings_hover = 0.f;
    bool sliding = false;
    steady_clock::time_point slide_start;
    POINT slide_from {}, slide_to {};
    bool timer_running = false;
    steady_clock::time_point last_frame;

    // Positioning
    RECT anchor {};
    bool positioning = false;

    Impl(Flyout& owner, brightness::Service& service, Callbacks callbacks, Kind kind)
        : owner(owner), service(service), callbacks(std::move(callbacks)), kind(kind)
    {
        if (kind == Kind::Audio)
            tab = kAudioTab;
        else if (kind == Kind::Lighting)
            tab = kLightingTab;
        MakeFactory();
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(&dwrite_factory));
        is_win11 = winbuild::Current() >= winbuild::Win11_21H2;
        CreateTextFormats();
        UpdateColors();
    }

    ~Impl()
    {
        DiscardDeviceResources();
        SafeRelease(ellipsis);
        SafeRelease(fmt_name);
        SafeRelease(fmt_heading);
        SafeRelease(fmt_caption);
        SafeRelease(fmt_status);
        SafeRelease(fmt_value);
        SafeRelease(fmt_icon);
        SafeRelease(fmt_icon_small);
        SafeRelease(fmt_message);
        SafeRelease(fmt_small);
        SafeRelease(fmt_tag);
        SafeRelease(fmt_menu);
        SafeRelease(fmt_menu_icon);
        SafeRelease(dwrite_factory);
        SafeRelease(d2d_factory);
    }

    HWND hwnd() const { return owner.hwnd; }
    float Scale() const { return dpi / 96.f; }

    //-----------------------------------------------------------------------
    // Resources

    bool HasFontFamily(const wchar_t* name)
    {
        IDWriteFontCollection* collection = nullptr;
        if (!dwrite_factory || FAILED(dwrite_factory->GetSystemFontCollection(&collection, FALSE)))
            return false;
        UINT32 index = 0;
        BOOL exists = FALSE;
        collection->FindFamilyName(name, &index, &exists);
        collection->Release();
        return exists != FALSE;
    }

    IDWriteTextFormat* MakeFormat(const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight,
                                  DWRITE_TEXT_ALIGNMENT align, bool trim)
    {
        IDWriteTextFormat* fmt = nullptr;
        if (!dwrite_factory
            || FAILED(dwrite_factory->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                                       DWRITE_FONT_STRETCH_NORMAL, size, lang::Locale(), &fmt)))
            return nullptr;
        fmt->SetTextAlignment(align);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (trim) {
            if (!ellipsis)
                dwrite_factory->CreateEllipsisTrimmingSign(fmt, &ellipsis);
            DWRITE_TRIMMING trimming = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            fmt->SetTrimming(&trimming, ellipsis);
        }
        return fmt;
    }

    void CreateTextFormats()
    {
        const wchar_t* text_font = L"Segoe UI";
        if (HasFontFamily(L"Segoe UI Variable Text"))
            text_font = L"Segoe UI Variable Text";
        const wchar_t* icon_font = HasFontFamily(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";

        fmt_name = MakeFormat(text_font, 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        fmt_heading = MakeFormat(text_font, 18.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        fmt_caption = MakeFormat(text_font, 12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, false);
        fmt_status = MakeFormat(text_font, 12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
        fmt_value = MakeFormat(text_font, 14.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, false);
        fmt_icon = MakeFormat(icon_font, 16.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        fmt_icon_small = MakeFormat(icon_font, 14.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        fmt_message = MakeFormat(text_font, 14.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        fmt_small = MakeFormat(text_font, 12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        fmt_tag = MakeFormat(text_font, 11.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, false);
        fmt_menu = MakeFormat(L"Segoe UI", 12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        fmt_menu_icon = MakeFormat(icon_font, 10.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, false);
    }

    bool MakeFactory()
    {
        if (!d2d_factory)
            D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr,
                              reinterpret_cast<void**>(&d2d_factory));
        return d2d_factory != nullptr;
    }

    void CreateDeviceResources()
    {
        if (hwnd_target || !hwnd() || !MakeFactory())
            return;
        RECT rc;
        GetClientRect(hwnd(), &rc);
        auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), static_cast<float>(dpi),
            static_cast<float>(dpi));
        auto hwnd_props = D2D1::HwndRenderTargetProperties(
            hwnd(), D2D1::SizeU(std::max<LONG>(1, rc.right - rc.left), std::max<LONG>(1, rc.bottom - rc.top)));
        if (FAILED(d2d_factory->CreateHwndRenderTarget(&props, &hwnd_props, &hwnd_target)))
            return;
        render_target = hwnd_target;
        render_target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        D2D1_COLOR_F black = D2D1::ColorF(0, 0, 0, 1);
        render_target->CreateSolidColorBrush(&black, nullptr, &brush);
        // Without its brush the target is let go too, so the next paint makes both again
        if (!brush)
            DiscardDeviceResources();
    }

    void DiscardPageResources()
    {
        if (panel)
            panel->DiscardResources();
        if (audio_panel)
            audio_panel->DiscardResources();
    }

    void DiscardDeviceResources()
    {
        DiscardPageResources();
        SafeRelease(brush);
        SafeRelease(hwnd_target);
        render_target = nullptr;
    }

    /** Drawing on the graphics card takes about 40 MB, nearly all of it the graphics driver's, and
     * the factory keeps it (it holds the device), not the target alone. Somebody who opens the
     * flyout once a day shouldn't pay for it all day: a while after it closed both go, and the next
     * opening makes them again, as the first one after a start does. */
    void LetGoOfDrawing()
    {
        DiscardDeviceResources();
        SafeRelease(d2d_factory);
    }

    //-----------------------------------------------------------------------
    // Theme

    void UpdateColors(std::optional<bool> force_dark = std::nullopt, bool force_high_contrast = false)
    {
        dark = force_dark.value_or(theme::IsSystemDark());
        high_contrast = force_high_contrast || (!force_dark && theme::IsHighContrast());
        use_backdrop = !force_dark && winbuild::Current() >= winbuild::Win11_22H2 && theme::TransparencyEnabled() && !high_contrast;
        colors = ui_theme::MakeColors(dark, high_contrast, use_backdrop);
        ApplyWindowAttributes();
    }

    /* Tooltips. Some controls are icons or dots and say nothing about themselves; a right-click
     * or a middle-click can't be seen at all. One tooltip tool covers the window and asks for
     * its text when it is about to show; moving to something else takes it down, so it comes
     * up again with the new text. */
    void CreateTip()
    {
        INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };
        InitCommonControlsEx(&icc);
        tip_window = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, CW_USEDEFAULT,
                                     CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hwnd(), nullptr, g_module, nullptr);
        if (!tip_window)
            return;
        TOOLINFOW tool = {};
        tool.cbSize = TTTOOLINFOW_V1_SIZE;
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.hwnd = hwnd();
        tool.uId = reinterpret_cast<UINT_PTR>(hwnd());
        tool.lpszText = LPSTR_TEXTCALLBACKW;
        SendMessageW(tip_window, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        SendMessageW(tip_window, TTM_SETMAXTIPWIDTH, 0, 420);
        SendMessageW(tip_window, TTM_SETDELAYTIME, TTDT_AUTOPOP, 12000);
    }

    /// What the tooltip says at this point: a text that is drawn shortened there, whole, and what
    /// the control has to say of itself
    std::wstring TipAt(float x, float y) const
    {
        if (dragging >= 0 || backlight_drag || panel_capture)
            return {};
        std::wstring tip = ControlTip(x, y);
        for (const UiCutText& cut : cut_texts)
            if (Contains(cut.rect, x, y) && tip.find(cut.text) == std::wstring::npos)
                return tip.empty() ? cut.text : cut.text + L"\n" + tip;
        return tip;
    }

    std::wstring ControlTip(float x, float y) const
    {
        if (FlyoutPage* page = CurrentPage(); page && InViewport(y))
            return page->TipAt(x, PanelY(y));
        if (int t = PopOutAt(x, y); t >= 0)
            return t == kAudioTab ? T(L"Pop out audio to its own tray icon") : T(L"Pop out lighting to its own tray icon");
        // Tabs that show their icons alone say their names here
        if (int at = TabAt(x, y); at >= 0 && tab_icons_only)
            return TabText(Tabs()[at]);
        switch (HitTest(x, y).target) {
        case Target::Settings:
            return T(L"Settings and help");
        case Target::Toggle:
            // (the bar has no room for the state in words: "Switching…" and "not supported" are said here)
            if (hdr_switching)
                return lang::Fill(T(L"HDR: %1"), { ui_text::Get(TXT_STATE_SWITCHING) });
            if (hdr_state == hdrctl::State::Unavailable)
                return T(L"The HDR display is off or not connected");
            return T(L"Turn HDR on or off. You can also middle-click the tray icon.");
        case Target::NightLight:
            return T(L"Turn Windows Night light on or off for warmer colors");
        case Target::LightingSwitch:
            return T(L"Turn all lighting on or off");
        case Target::DisplaySettings:
            return T(L"Windows display settings");
        case Target::Monitors:
            if (monitors_out_of_reach)
                return T(L"The monitors are off at their own buttons, or not connected. Only their buttons can turn them on.");
            return monitors_on ? T(L"Turn the PC's monitors off and go on with the virtual display alone") : T(L"Turn the PC's monitors on again");
        case Target::LinkDisplays:
            if (forced_linked)
                return T(L"Linked because there are too many displays to list separately");
            if (display_count < 2)
                return T(L"There is only one display");
            return T(L"Use one set of sliders for all displays");
        case Target::Redetect:
            return T(L"Look for displays again");
        case Target::None:
            // A monitor that doesn't answer: what its note asks for, for who has never heard of it
            for (const Item& item : items)
                if (tab == kDisplayTab && item.note && Contains(item.caption, x, y)
                    && (item.note_text.ends_with(ui_text::Get(TXT_DDC_OFF)) || item.note_text.ends_with(ui_text::Get(TXT_DDC_OFF_ALL))))
                    // lang: DDC/CI is what the setting is called in monitors' own menus; Redetect: the button
                    return T(L"DDC/CI lets the PC set a monitor's brightness. Open the monitor's own menu with its buttons, switch DDC/CI on, "
                             L"then click Redetect. Some docks and adapters don't pass it on.");
            return {};
        case Target::ScreenReconnect:
            return T(L"Restart the screen's USB connection, like unplugging and replugging its cable. "
                     L"Needs administrator rights."); // lang: the small USB screen in the PC (Universal Screen)
        default:
            return {};
        }
    }

    void UpdateTip(float x, float y)
    {
        if (!tip_window)
            return;
        std::wstring text = TipAt(x, y);
        if (text == tip_text)
            return;
        tip_text = std::move(text);
        SendMessageW(tip_window, TTM_POP, 0, 0);
    }

    void ApplyWindowAttributes()
    {
        if (!hwnd())
            return;
        if (tip_window)
            SetWindowTheme(tip_window, dark ? L"DarkMode_Explorer" : nullptr, nullptr);
        BOOL dark_mode = dark ? TRUE : FALSE;
        DwmSetWindowAttribute(hwnd(), DWMWA_USE_IMMERSIVE_DARK_MODE, &dark_mode, sizeof(dark_mode));
        if (is_win11) {
            DWORD corner = corner_round;
            DwmSetWindowAttribute(hwnd(), DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        }
        if (winbuild::Current() >= winbuild::Win11_22H2) {
            DWORD backdrop = use_backdrop ? backdrop_acrylic : backdrop_none;
            DwmSetWindowAttribute(hwnd(), DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
        }
        MARGINS margins = { use_backdrop ? -1 : 0, use_backdrop ? -1 : 0, use_backdrop ? -1 : 0, use_backdrop ? -1 : 0 };
        DwmExtendFrameIntoClientArea(hwnd(), &margins);
    }

    //-----------------------------------------------------------------------
    // Content

    /// The left of a slider's caption line: what it sets
    static std::wstring LabelFor(const Item& item)
    {
        if (item.kind == brightness::Kind::SdrContent)
            return ui_text::Get(TXT_SDR_CONTENT);
        if (item.internal || item.method == brightness::Method::WMI)
            return ui_text::Get(TXT_BRIGHTNESS);
        return ui_text::Get(TXT_MONITOR_BACKLIGHT);
    }

    /// The right of it: SDR content's level in nits, or nothing
    static std::wstring NoteFor(const Item& item)
    {
        if (item.kind == brightness::Kind::SdrContent && item.has_value) {
            int nits = static_cast<int>(std::lround(hdrctl::kSdrWhiteMinNits
                                                    + item.value * (hdrctl::kSdrWhiteMaxNits - hdrctl::kSdrWhiteMinNits) / 100.f));
            return ui_text::WithNumber(TXT_SDR_NITS, nits);
        }
        return {};
    }

    /// Whether a control changes the display's brightness now (in its present HDR state)
    static bool Usable(const brightness::Control& c) { return c.method != brightness::Method::None && c.applies; }

    /* Why displays have no slider at all: with HDR on, SDR content is all there is (Windows
     * refused it, or the monitor's backlight is not written in HDR); with it off, a monitor has
     * its backlight once DDC/CI is on in its own menu, while a virtual display (a streaming or
     * remote one) has no backlight at all; a built-in panel without Windows' brightness can't
     * be set. `all`: the linked view's line, for every display. */
    static std::wstring NoControlNote(const std::vector<brightness::DisplayState>& displays, bool all)
    {
        // A virtual display with HDR on is still not adjustable because it is virtual
        bool hdr_on = std::any_of(displays.begin(), displays.end(), [](const brightness::DisplayState& s) {
            return s.hdr_state == hdrctl::State::On && !s.internal && !s.virtual_display;
        });
        bool monitor = std::any_of(displays.begin(), displays.end(),
                                   [](const brightness::DisplayState& s) { return !s.internal && !s.virtual_display; });
        bool virtual_only = std::all_of(displays.begin(), displays.end(), [](const brightness::DisplayState& s) { return s.virtual_display; });
        if (hdr_on)
            return ui_text::Get(TXT_FIXED_HDR_ON);
        // (all of the monitors: where one of them only lacks DDC/CI, that hint is the useful one)
        if (monitor && std::all_of(displays.begin(), displays.end(),
                                   [](const brightness::DisplayState& s) { return s.internal || s.virtual_display || s.duplicated; }))
            return ui_text::Get(TXT_DUPLICATED);
        if (monitor)
            return ui_text::Get(all ? TXT_DDC_OFF_ALL : TXT_DDC_OFF);
        if (virtual_only && !displays.empty())
            return ui_text::Get(all ? TXT_VIRTUAL_ALL : TXT_VIRTUAL);
        return ui_text::Get(TXT_FIXED);
    }

    /// Height of an item on the Display page: its header line (the display's first), then its
    /// caption line and slider, or its note
    static float ItemHeight(const Item& item, bool after_another)
    {
        float h = 0.f;
        if (item.first)
            h += (after_another ? card_gap : 0.f) + 2 * card_pad + header_height + (item.displays.empty() ? 0.f : slider_tag_gap);
        return h + (item.note ? note_height - caption_height + item.note_line : caption_height + display_row_height);
    }

    /// (a PC that never had an HDR display isn't told of each one that it has none)
    std::wstring HdrTag(hdrctl::State state) const
    {
        switch (state) {
        case hdrctl::State::On: return ui_text::Get(TXT_TAG_HDR_ON);
        case hdrctl::State::Off: return ui_text::Get(TXT_TAG_HDR_OFF);
        default: return (seen & availability::Hdr) ? ui_text::Get(TXT_TAG_NO_HDR) : std::wstring();
        }
    }

    /// Whether the displays with HDR differ in their HDR state (displays without HDR don't count)
    static bool MixedHdr(const std::vector<brightness::DisplayState>& state)
    {
        std::optional<hdrctl::State> shared;
        for (const auto& s : state) {
            if (s.hdr_state == hdrctl::State::Unavailable)
                continue;
            if (shared && *shared != s.hdr_state)
                return true;
            shared = s.hdr_state;
        }
        return false;
    }

    /* The displays a linked slider moves, and their HDR state: "Primary – HDR On", "Secondary –
     * HDR Off". A display is called by its role, as the header called it; where several are
     * secondaries (or Windows names none primary) the secondaries go by their own names. Several
     * in one state are joined with commas ("Primary, AW2725QF – HDR On"); several states, each
     * with its displays, likewise. The primary first. */
    std::wstring LinkedDisplays(const std::vector<brightness::DisplayState>& state, brightness::Kind kind) const
    {
        bool any_primary = std::any_of(state.begin(), state.end(), [](const brightness::DisplayState& s) { return s.primary; });
        auto secondaries = std::count_if(state.begin(), state.end(), [](const brightness::DisplayState& s) { return !s.primary; });
        auto name_of = [&](const brightness::DisplayState& s) {
            if (any_primary && s.primary)
                return ui_text::Get(TXT_PRIMARY);
            if (any_primary && secondaries == 1)
                return ui_text::Get(TXT_SECONDARY);
            return brightness::ShownName(s.name);
        };
        std::vector<const brightness::DisplayState*> moved;
        for (const auto& s : state)
            if (Usable(s.Of(kind)))
                moved.push_back(&s);
        std::stable_partition(moved.begin(), moved.end(), [](const brightness::DisplayState* s) { return s->primary; });
        std::vector<std::pair<hdrctl::State, std::wstring>> groups;
        for (const auto* s : moved) {
            auto g = std::find_if(groups.begin(), groups.end(), [&](const auto& p) { return p.first == s->hdr_state; });
            if (g == groups.end())
                groups.push_back({ s->hdr_state, name_of(*s) });
            else
                g->second += T(L", ") + name_of(*s);
        }
        std::wstring text;
        for (const auto& [hdr, names] : groups)
            text += (text.empty() ? L"" : T(L", ")) + names + L" – " + HdrTag(hdr);
        return text;
    }

    /* The linked view's tag: the state all displays share, or, when they differ, spelled out:
     * "Primary – HDR On, Secondary – HDR Off" (secondaries that differ among themselves:
     * "Secondary – mixed"). Displays without HDR don't count towards a shared state. */
    std::wstring LinkedTag(const std::vector<brightness::DisplayState>& state) const
    {
        std::optional<hdrctl::State> shared;
        bool same = true;
        for (const auto& s : state) {
            if (s.hdr_state == hdrctl::State::Unavailable)
                continue;
            if (!shared)
                shared = s.hdr_state;
            else if (s.hdr_state != *shared)
                same = false;
        }
        if (!shared)
            return HdrTag(hdrctl::State::Unavailable);
        if (same)
            return HdrTag(*shared);
        // (should Windows name no display primary, the first one stands for it)
        auto primary = std::find_if(state.begin(), state.end(), [](const brightness::DisplayState& s) { return s.primary; });
        if (primary == state.end())
            primary = state.begin();
        std::optional<hdrctl::State> others;
        bool others_same = true;
        for (auto it = state.begin(); it != state.end(); ++it) {
            if (it == primary)
                continue;
            if (!others)
                others = it->hdr_state;
            else if (it->hdr_state != *others)
                others_same = false;
        }
        std::wstring dash = L" – ";
        return ui_text::Get(TXT_PRIMARY) + dash + HdrTag(primary->hdr_state) + T(L", ") + ui_text::Get(TXT_SECONDARY) + dash
            + (others_same && others ? HdrTag(*others) : ui_text::Get(TXT_MIXED));
    }

    /// What the lighting engine knows that the Screen tab and the bottom bar show; true
    /// when the layout changes (the Screen tab comes or goes, a button's text changes)
    bool ReadLightingState()
    {
        if (!lighting)
            return false;
        auto st = lighting->GetStatus();
        ReadLightingSwitch(&st);
        bool restartable = st.OpenRgbRowShown();
        bool changed = restartable != openrgb_restartable || st.openrgb_restarting != openrgb_restarting;
        openrgb_restartable = restartable;
        openrgb_restarting = st.openrgb_restarting;
        if (preview_screen)
            return changed; // (--render-flyout: the Screen tab is staged)
        auto scr = lighting->GetScreen();
        /* The tab is there while a Universal Screen is on USB (its ring or its LCD), switched
         * off or not: Off is a state on the tab. Unplugged or not found, the tab goes; it comes
         * back when the screen does, with its settings as they were. While Lightswitch brings it
         * back after a short drop (Reconnect restarting its hub, the sensor helper resetting its
         * port) the screen is away for a moment only, and the tab stays. */
        bool new_show = st.ScreenShown();
        // (its ring there and its LCD not: the LCD dropped off, said on a note line under the header)
        bool on_usb = st.screen_lcd || st.screen_reconnecting;
        changed |= new_show != show_screen || on_usb != screen_on_usb;
        screen_on_usb = on_usb;
        if (new_show != show_screen) {
            // The tabs after it move along the bar: the keyboard stays on the control it was on
            FocusMark was = MarkFocus();
            show_screen = new_show;
            if (!show_screen && tab == kScreenTab) {
                // The screen has gone: back to the displays, and back to it if it is back by the
                // next time the flyout opens
                tab = kDisplayTab;
                hover = {};
                backlight_drag = false;
                screen_tab_lost = true;
            } else if (show_screen && screen_tab_lost) {
                if (!owner.IsVisible() && tab == kDisplayTab) {
                    tab = kScreenTab;
                    hover = {};
                }
                screen_tab_lost = false;
            }
            Refocus(was);
        }
        screen_mode = int(scr.mode);
        screen_rotation = int(scr.rotation);
        screen_backlight = lighting->GetScreenBacklight();
        // (the engine's words are English: its log has them too)
        screen_status = T(st.screen_status.c_str());
        screen_title = T(st.screen_name.c_str());
        changed |= screen_reconnecting != st.screen_reconnecting || screen_can_reconnect != st.screen_can_reconnect
            || screen_port_reset != st.screen_port_reset;
        screen_can_reconnect = st.screen_can_reconnect;
        screen_port_reset = st.screen_port_reset;
        screen_reconnecting = st.screen_reconnecting;
        openrgb_installed = st.openrgb_installed;
        openrgb_service = st.openrgb_service;
        return changed;
    }

    /* The bottom bar's lighting switch shows the engine's master switch, as the Lighting page's
     * does: the engine's own flag, which a click on either, a hotkey, the tray menu or a scene
     * sets at once (the status the page reads follows a moment later). A design preview shows
     * the staged status instead. */
    void ReadLightingSwitch(const lighting::Status* st = nullptr)
    {
        if (!lighting)
            return;
        if (preview_screen)
            lighting_on = st ? st->master : lighting->GetStatus().master;
        else
            lighting_on = lighting->GetMaster();
    }

    void ToggleLighting()
    {
        if (!lighting)
            return;
        lighting->SetMaster(!lighting->GetMaster());
        ReadLightingSwitch();
        // The Lighting page's switch, and what it shows below it
        if (panel)
            panel->OnStatusChanged();
        StartAnimation();
        Invalidate();
    }

    std::wstring OpenRgbButtonText() const { return openrgb_restarting ? T(L"Restarting OpenRGB…") : T(L"Restart OpenRGB"); }

    /// Reads the Night light state; true when its switch comes or goes
    bool ReadNightLight()
    {
        if (preview_night)
            return false;
        auto state = nightlight::Read();
        bool supported = state.has_value();
        bool changed = supported != night_supported;
        night_supported = supported;
        night_on = state.value_or(false);
        return changed;
    }

    /// Night light was changed outside (Quick Settings, the schedule, Settings)
    void OnNightLightChanged()
    {
        if (night_watch)
            night_watch->Rearm();
        FocusMark was = MarkFocus();
        if (ReadNightLight()) {
            Refocus(was);
            Relayout();
        } else {
            Invalidate();
        }
        StartAnimation();
    }

    void ToggleNightLight()
    {
        if (!night_supported)
            return;
        bool want = !night_on;
        FocusMark was = MarkFocus();
        if (nightlight::Set(want)) {
            night_on = want;
        } else if (ReadNightLight()) {
            Refocus(was);
            Relayout();
        }
        StartAnimation();
        Invalidate();
    }

    void UpdateItems()
    {
        /* The audio and lighting icons' flyouts have no Display page: no displays to read, and
         * no Screen tab or bottom bar */
        if (kind != Kind::Main) {
            ready = true;
            items.clear();
            display_count = 0;
            dragging = -1;
            int focus_count = FocusCount();
            if (focus >= focus_count)
                focus = focus_count - 1;
            Layout();
            Invalidate();
            return;
        }
        ready = preview_displays ? true : service.IsReady();
        auto state = preview_displays ? *preview_displays : service.GetState();
        auto now = steady_clock::now();
        display_count = static_cast<int>(state.size());

        /* A display's sliders: those that change its brightness now, SDR content brightness
         * first, then the backlight. With HDR on that is SDR content (and the backlight where
         * the user has it written in HDR and the monitor follows it), with HDR off the
         * backlight. One that does nothing in the present state isn't shown; when HDR switches
         * the page changes with it. A display with none gets a line saying why. */
        constexpr brightness::Kind kinds[] = { brightness::Kind::SdrContent, brightness::Kind::Backlight };
        bool any_primary = std::any_of(state.begin(), state.end(), [](const brightness::DisplayState& s) { return s.primary; });
        std::vector<Item> new_items;
        for (const auto& s : state) {
            size_t from = new_items.size();
            auto start = [&](Item& item) {
                item.key = s.key;
                item.name = brightness::ShownName(s.name);
                item.internal = s.internal;
                item.hdr_state = s.hdr_state;
                item.first = new_items.size() == from;
                if (item.first) {
                    item.tag = HdrTag(s.hdr_state);
                    // (one display has no role to name, nor have they when Windows names none primary)
                    if (state.size() > 1 && any_primary)
                        item.role = ui_text::Get(s.primary ? TXT_PRIMARY : TXT_SECONDARY);
                }
            };
            for (auto kind : kinds) {
                const auto& c = s.Of(kind);
                if (!Usable(c))
                    continue;
                Item item;
                start(item);
                item.kind = kind;
                item.method = c.method;
                item.enabled = true;
                item.has_value = c.percent.has_value();
                item.value = c.percent.value_or(0);
                item.steps = c.steps;
                new_items.push_back(std::move(item));
            }
            if (new_items.size() == from) {
                Item item;
                start(item);
                item.note = true;
                item.note_text = NoControlNote({ s }, false);
                item.note_line = NoteHeight(item.note_text);
                new_items.push_back(std::move(item));
            }
        }

        /* With more displays than the screen has room for (docks, capture cards, virtual
         * displays), the page would push the HDR switch and the menu button off screen: then
         * the linked view is shown instead, one "All displays" slider per kind. */
        float needed = pad_top + pad_bottom + (TabBarShown() ? tab_bar_height : 0.f) + footer_height + item_gap + control_height;
        for (size_t i = 0; i < new_items.size(); i++)
            needed += ItemHeight(new_items[i], i > 0);
        forced_linked = !linked && state.size() > 1 && needed > max_height;
        if ((linked || forced_linked) && state.size() > 1) {
            /* One slider per kind that changes some display's brightness now, setting it on
             * every display where it does (with mixed HDR states: SDR content for those with HDR
             * on, the backlight for those with it off) */
            new_items.clear();
            for (auto kind : kinds) {
                Item item;
                item.all = true;
                item.name = ui_text::Get(TXT_ALL_DISPLAYS);
                item.kind = kind;
                item.first = new_items.empty();
                /* Its method and value: the first display's for which it works now. Where the
                 * others are elsewhere (set apart with a monitor's own buttons), the first move
                 * sets them all to the slider's value. */
                for (const auto& s : state) {
                    const auto& c = s.Of(kind);
                    if (!Usable(c))
                        continue;
                    if (!item.enabled) {
                        item.method = c.method;
                        item.enabled = true;
                    }
                    if (c.percent && !item.has_value) {
                        item.has_value = true;
                        item.value = *c.percent;
                        item.steps = c.steps;
                    } else if (c.percent && *c.percent != item.value) {
                        item.values_differ = true;
                    }
                }
                if (!item.enabled)
                    continue;
                if (item.first)
                    item.tag = LinkedTag(state);
                new_items.push_back(std::move(item));
            }
            /* Displays that neither slider moves are named, with the reason: linked, they would
             * seem to be set with the others */
            std::vector<brightness::DisplayState> left_out;
            for (const auto& s : state)
                if (!Usable(s.backlight) && !Usable(s.sdr) && !s.virtual_display)
                    left_out.push_back(s);
            if (linked && !new_items.empty() && !left_out.empty()) {
                Item item;
                item.all = true;
                item.key = L"left out";
                item.first = false; // (in the slider's card)
                item.name = ui_text::Get(TXT_ALL_DISPLAYS);
                item.note = true;
                for (const auto& s : left_out)
                    item.note_text += (item.note_text.empty() ? L"" : T(L", ")) + brightness::ShownName(s.name);
                item.note_text += L" – " + NoControlNote(left_out, left_out.size() > 1);
                item.note_line = NoteHeight(item.note_text);
                new_items.push_back(std::move(item));
            }
            /* Mixed HDR states with a slider for each: each says which displays it moves and
             * their state, beside its name; the header is just "All displays" */
            if (std::count_if(new_items.begin(), new_items.end(), [](const Item& i) { return !i.note; }) > 1 && MixedHdr(state)) {
                new_items.front().tag.clear();
                for (auto& item : new_items)
                    if (!item.note)
                        item.displays = LinkedDisplays(state, item.kind);
            }
            if (new_items.empty()) {
                Item item;
                item.all = true;
                item.name = ui_text::Get(TXT_ALL_DISPLAYS);
                item.tag = LinkedTag(state);
                item.note = true;
                item.note_text = NoControlNote(state, true);
                item.note_line = NoteHeight(item.note_text);
                new_items.push_back(std::move(item));
            }
        }

        // Carry over interaction & animation state
        for (auto& item : new_items) {
            for (size_t i = 0; i < items.size(); i++) {
                const auto& old = items[i];
                if (old.key != item.key || old.all != item.all || old.kind != item.kind || old.note != item.note)
                    continue;
                item.thumb_radius = old.thumb_radius;
                item.shown_value = old.shown_value;
                item.last_user_change = old.last_user_change;
                bool busy = dragging == static_cast<int>(i) || (now - old.last_user_change) < user_change_grace;
                /* A slider the person is moving keeps its value and its "values differ" mark: a
                 * state published halfway through a linked round has one display new and another
                 * still old, and marking the slider from it would make the next mouse move on the
                 * same value write every display again, with a real new value waiting behind it */
                if (busy && old.has_value) {
                    item.value = old.value;
                    item.has_value = true;
                    item.values_differ = old.values_differ;
                }
                if (!old.has_value && item.has_value)
                    item.shown_value = static_cast<float>(item.value);
                break;
            }
        }
        for (auto& item : new_items) {
            if (item.shown_value == 0.f && item.has_value && item.value != 0)
                item.shown_value = static_cast<float>(item.value);
        }

        // (the gaps between displays count too, not only the number of sliders, and a note is shorter than a
        // slider; the displays' tags beside linked sliders have room above them)
        bool layout_changed = !std::equal(new_items.begin(), new_items.end(), items.begin(), items.end(), [](const Item& a, const Item& b) {
            return a.first == b.first && a.note == b.note && a.note_line == b.note_line && a.displays.empty() == b.displays.empty();
        });
        // A drag follows its display, not its position in the list (displays come and go); a
        // slider that has become a note (no usable control left) ends it
        bool had_drag = dragging >= 0 && dragging < static_cast<int>(items.size());
        std::wstring drag_key = had_drag ? items[dragging].key : std::wstring();
        bool drag_all = had_drag && items[dragging].all;
        auto drag_kind = had_drag ? items[dragging].kind : brightness::Kind::Backlight;
        FocusMark was = MarkFocus();
        items = std::move(new_items);
        layout_changed |= ReadLightingState();
        if (had_drag) {
            dragging = -1;
            for (size_t i = 0; i < items.size(); i++)
                if (items[i].key == drag_key && items[i].all == drag_all && items[i].kind == drag_kind && !items[i].note)
                    dragging = static_cast<int>(i);
            if (dragging < 0) {
                pressed = {};
                if (GetCapture() == hwnd())
                    ReleaseCapture();
            }
        } else if (dragging >= static_cast<int>(items.size())) {
            dragging = -1;
        }
        int over_tab = tab_hover;
        Refocus(was);
        tab_hover = over_tab;

        if (layout_changed && owner.IsVisible())
            Reposition(false);
        else
            Layout();
        StartAnimation();
        Invalidate();
    }

    //-----------------------------------------------------------------------
    // Layout

    // The Display / Lighting tabs sit just above the bottom bar, where the mouse already is
    static constexpr float tab_bar_height = 42.f;
    static constexpr float control_height = 30.f;
    static constexpr float openrgb_row_height = 42.f; // the Lighting page's "Restart OpenRGB" row

    void Layout()
    {
        ReadLightingSwitch();
        float right = flyout_width - pad_x;
        float y = pad_top;
        bool tab_bar = TabBarShown();
        float below = (tab_bar ? tab_bar_height : 0.f) + FooterHeight(); // under the content
        if (OpenRgbRowShown())
            below += openrgb_row_height;
        openrgb_rect = {};
        link_row = link_toggle_rect = redetect_rect = monitors_row = monitors_toggle_rect = {};
        if (ScreenTabShown()) {
            LayoutScreenTab(y, right);
        } else if (FlyoutPage* page = CurrentPage()) {
            // The Lighting or Audio page, in a viewport that scrolls when the page is taller
            y = 0.f;
            LayoutPage(page);
            viewport_top = 0.f;
            viewport_height = std::max(80.f, std::min(held_viewport >= 0.f ? held_viewport : panel_height, max_height - below));
            float max_scroll = std::max(0.f, panel_height - viewport_height);
            scroll = std::clamp(scroll, 0.f, max_scroll);
            y += viewport_height;
            /* "Restart OpenRGB", while OpenRGB has stopped answering or restarts: a row of its
             * own at the foot of the Lighting page (the bottom bar has no room for it) */
            if (OpenRgbRowShown()) {
                float top = y + (openrgb_row_height - control_height) / 2;
                openrgb_rect = D2D1::RectF(pad_x, top, right, top + control_height);
                y += openrgb_row_height;
            }
        } else if (kind == Kind::Main) {
            if (items.empty()) {
                message_rect = D2D1::RectF(pad_x, y, right, y + message_height);
                y += message_height;
            } else {
                y = card_top;
            }
            Item* card_of = nullptr; // the first item of the card being laid out
            auto close_card = [&] {
                if (!card_of)
                    return;
                y += card_pad;
                card_of->card.bottom = y;
                card_of = nullptr;
            };
            for (size_t i = 0; i < items.size(); i++) {
                auto& item = items[i];
                item.card = {};
                // A display's card: its header line, then each slider's caption line and the slider
                if (item.first) {
                    if (card_of) {
                        close_card();
                        y += card_gap;
                    }
                    card_of = &item;
                    item.card = D2D1::RectF(pad_x - 8.f, y, right + 8.f, y);
                    y += card_pad;
                    item.header = D2D1::RectF(pad_x, y, right, y + header_height);
                    y += header_height;
                    if (!item.displays.empty())
                        y += slider_tag_gap;
                } else {
                    item.header = {};
                }
                if (item.note) {
                    // The line saying why, where the sliders would be; nothing to drag
                    item.caption = D2D1::RectF(pad_x, y, right, y + item.note_line);
                    item.row = {};
                    item.rail_x0 = item.rail_x1 = 0.f;
                    y += note_height - caption_height + item.note_line;
                    continue;
                }
                item.caption = D2D1::RectF(pad_x, y, right, y + caption_height);
                y += caption_height;
                item.row = D2D1::RectF(pad_x, y, right, y + display_row_height);
                float slider_left = pad_x + 30.f;
                float slider_right = right - 44.f;
                item.rail_x0 = slider_left + thumb_outer_radius;
                item.rail_x1 = slider_right - thumb_outer_radius;
                y += display_row_height;
            }
            close_card();
            y += item_gap;
            if (monitors_shown) {
                monitors_row = D2D1::RectF(pad_x, y, right, y + control_height);
                const float middle = y + control_height / 2;
                const float name_w = std::min(MeasureText(T(L"Monitors"), fmt_message, 1000.f), right - pad_x - toggle_width - 24.f);
                monitors_toggle_rect = D2D1::RectF(pad_x + name_w + 12.f, middle - toggle_height / 2, pad_x + name_w + 12.f + toggle_width, middle + toggle_height / 2);
                y += control_height + 4.f;
            }
            // Link displays (its name, then its switch) and Redetect at the right edge
            link_row = D2D1::RectF(pad_x, y, right, y + control_height);
            float cy = y + control_height / 2;
            // (names too long for the row: Redetect has at most two fifths of it, Link displays what is left)
            float redetect_w = std::min(MeasureText(ui_text::Get(TXT_REDETECT), fmt_small, 1000.f) + 32.f, (right - pad_x) * 0.4f);
            float label_w = std::min(MeasureText(ui_text::Get(TXT_LINK_DISPLAYS), fmt_message, 1000.f),
                                     right - pad_x - redetect_w - toggle_width - 24.f);
            float toggle_left = pad_x + label_w + 12.f;
            if (LinkShown())
                link_toggle_rect = D2D1::RectF(toggle_left, cy - toggle_height / 2, toggle_left + toggle_width, cy + toggle_height / 2);
            redetect_rect = D2D1::RectF(right - redetect_w, y, right, y + control_height);
            y += control_height;
        }
        // (a page has its own room at its foot)
        if (!CurrentPage())
            y += pad_bottom;
        for (auto& r : tab_rects)
            r = {};
        for (auto& r : popout_rects)
            r = {};
        if (tab_bar) {
            int tabs = int(Tabs().size());
            float tab_w = (flyout_width - 2 * pad_x) / tabs;
            float ty = y + (tab_bar_height - control_height) / 2;
            for (int i = 0; i < tabs && i < int(std::size(tab_rects)); i++)
                tab_rects[i] = D2D1::RectF(pad_x + i * tab_w, ty, pad_x + (i + 1) * tab_w, ty + control_height);
            // The Lighting and Audio tabs of the Lightswitch flyout have a pop-out button at their right end
            for (int t : { kLightingTab, kAudioTab }) {
                int place = TabPlace(t);
                if (kind != Kind::Main || place < 0 || place >= int(std::size(tab_rects)))
                    continue;
                const auto& r = tab_rects[place];
                // (a small square inside the tab's right end, as far from it as from the tab's top)
                const float size = 22.f, inset = (r.bottom - r.top - size) / 2;
                popout_rects[t] = D2D1::RectF(r.right - inset - size, r.top + inset, r.right - inset, r.bottom - inset);
            }
            LayoutTabLabels(tab_w - 4.f);
            y += tab_bar_height;
        }
        footer_top = y;
        height = footer_top + FooterHeight();

        // The audio icon's flyout has no bottom bar: nothing there to hit, draw or focus
        if (!HasBottomBar()) {
            settings_rect = display_settings_rect = {};
            hdr_cell = night_cell = lighting_cell = {};
            toggle_rect = night_toggle_rect = lighting_toggle_rect = {};
            return;
        }

        /* Bottom bar: the switches at the left, HDR (on a PC that has had an HDR display), Night
         * light (where Windows' state can be read) and Lighting (where there was ever a lighting
         * device), each a cell with its name above it,
         * spread evenly; at the right Windows' display settings and the menu button. */
        float button_left = flyout_width - 12.f - button_size;
        float footer_center = footer_top + footer_height / 2;
        settings_rect = D2D1::RectF(button_left, footer_center - button_size / 2, button_left + button_size,
                                    footer_center + button_size / 2);
        display_settings_rect = D2D1::RectF(button_left - 4.f - button_size, settings_rect.top, button_left - 4.f, settings_rect.bottom);
        D2D1_RECT_F* cells[3] = { &hdr_cell, &night_cell, &lighting_cell };
        D2D1_RECT_F* toggles[3] = { &toggle_rect, &night_toggle_rect, &lighting_toggle_rect };
        bool shown[3] = { HdrSwitchShown(), night_supported, LightingSwitchShown() };
        int count = int(shown[0]) + int(shown[1]) + int(shown[2]);
        float cells_left = pad_x - 8.f, cells_right = display_settings_rect.left - 8.f;
        // (one switch alone stands where the first of three would, not in the middle of nowhere)
        float cell_w = (cells_right - cells_left) / float(std::max(count, count == 1 ? 3 : 1));
        float cell_h = cell_caption_height + 4.f + toggle_height;
        float cell_top = footer_center - cell_h / 2;
        for (int i = 0, at = 0; i < 3; i++) {
            if (!shown[i]) {
                *cells[i] = *toggles[i] = {};
                continue;
            }
            float left = cells_left + at++ * cell_w;
            float cx = left + cell_w / 2;
            *cells[i] = D2D1::RectF(left, cell_top - 4.f, left + cell_w, cell_top + cell_h + 4.f);
            float ty = cell_top + cell_caption_height + 4.f;
            *toggles[i] = D2D1::RectF(cx - toggle_width / 2, ty, cx + toggle_width / 2, ty + toggle_height);
        }
    }

    /* The page laid out again, and the keyboard kept on the control it was on: the page is told
     * which that is first (the focus may have moved since it was last drawn), and says where
     * the control has gone (a re-sorted or re-built page moves it). Gone, nothing has the focus,
     * rather than the control that has come to its place or one past the page's end. */
    void LayoutPage(FlyoutPage* page)
    {
        // Where the page's stops start in FocusOrder: after the tabs and their pop-out buttons
        int start = 0;
        if (TabBarShown()) {
            for (int t : Tabs())
                start += HasPopOut(t) ? 2 : 1;
        }
        int count = page->FocusCount();
        bool in_page = focus >= start && focus < start + count;
        page->SetFocus(in_page ? focus - start : -1, show_focus);
        panel_height = page->Layout(flyout_width);
        if (!in_page) {
            // Past the page (the bottom bar): moved along by the stops the page gained or lost
            if (focus >= start + count)
                focus += page->FocusCount() - count;
            return;
        }
        int after = page->FocusAfterLayout();
        if (after == FlyoutPage::kFocusUntracked)
            return; // (the place is kept; the callers clamp it)
        focus = after >= 0 && after < page->FocusCount() ? start + after : -1;
        page->SetFocus(focus >= 0 ? after : -1, show_focus);
    }

    /// The Screen tab's line while the screen isn't on USB: while the sensor helper resets its port, that;
    /// after it gave up, or without it, what he can do
    std::wstring ScreenNote() const
    {
        // lang: it: the small USB screen in the PC; "Reconnect" is the button below
        return screen_port_reset == 1 ? T(L"Not on USB: resetting its port. Changes apply when it's back.")
            : screen_can_reconnect    ? T(L"Not on USB: try Reconnect. Changes apply when it's back.")
            : screen_port_reset == 2  ? T(L"Not on USB: turn the power supply off for a minute")
                                      : T(L"Not on USB: replug its cable. Changes apply when it's back.");
    }

    /* The Screen tab: the header like a display's, Off / Picture / Stats, the three pickers in one
     * row, then rotation and backlight, each with its name at the left like "Built-in mode" on the
     * Lighting page */
    void LayoutScreenTab(float& y, float right)
    {
        // Where the rotation and the backlight start: further right where the language in use has longer names for them
        float label_w = 90.f;
        for (const wchar_t* label : { T(L"Rotation"), T(L"Backlight") })
            label_w = std::clamp(MeasureText(label, fmt_caption, flyout_width) + 8.f, label_w, 140.f);
        // All of it on one card, as a display's
        y = card_top;
        screen_card = D2D1::RectF(pad_x - 8.f, y, right + 8.f, y);
        y += card_pad;
        screen_header = D2D1::RectF(pad_x, y, right, y + header_height);
        y += header_height;
        screen_note = {};
        if (!screen_on_usb) {
            screen_note = D2D1::RectF(pad_x, y, right, y + NoteHeight(ScreenNote()));
            y = screen_note.bottom;
        }
        y += 6.f;
        float seg_w = (right - pad_x) / 3;
        for (int i = 0; i < 3; i++)
            screen_mode_rects[i] = D2D1::RectF(pad_x + i * seg_w, y, pad_x + (i + 1) * seg_w, y + control_height);
        y += control_height + item_gap;
        float button_w = (right - pad_x - 2 * 8.f) / 3;
        screen_picture_rect = D2D1::RectF(pad_x, y, pad_x + button_w, y + control_height);
        screen_background_rect = D2D1::RectF(screen_picture_rect.right + 8.f, y, screen_picture_rect.right + 8.f + button_w, y + control_height);
        screen_stats_rect = D2D1::RectF(right - button_w, y, right, y + control_height);
        y += control_height + item_gap;
        screen_rotation_row = D2D1::RectF(pad_x, y, right, y + control_height);
        float cy = y + control_height / 2;
        screen_rotation_rects[0] = D2D1::RectF(pad_x + label_w, cy - 12.f, pad_x + label_w + 24.f, cy + 12.f);
        screen_rotation_rects[1] = D2D1::RectF(pad_x + label_w + 26.f, y, right - 28.f, y + control_height);
        screen_rotation_rects[2] = D2D1::RectF(right - 24.f, cy - 12.f, right, cy + 12.f);
        y += control_height + item_gap;
        screen_backlight_row = D2D1::RectF(pad_x, y, right, y + slider_row_height);
        backlight_x0 = pad_x + label_w + thumb_outer_radius;
        backlight_x1 = right - 44.f - thumb_outer_radius;
        y += slider_row_height;
        // For a frozen picture: the software's way of unplugging the cable
        y += 4.f;
        screen_reconnect_row = D2D1::RectF(pad_x, y, right, y + control_height);
        float reconnect_w = 120.f;
        for (const wchar_t* text : { T(L"Reconnect"), T(L"Reconnecting…") })
            reconnect_w = std::clamp(MeasureText(text, fmt_small, flyout_width) + 16.f, reconnect_w, 200.f);
        screen_reconnect_rect = D2D1::RectF(right - reconnect_w, y, right, y + control_height);
        y += control_height + card_pad;
        screen_card.bottom = y;
    }

    /// The page changed by itself (FlyoutPage callbacks' relayout_in_place): laid out again in a
    /// viewport of the same height, so nothing on screen moves; what no longer fits scrolls
    void RelayoutInPlace()
    {
        if (!owner.IsVisible() || !CurrentPage()) {
            Relayout();
            return;
        }
        if (held_viewport < 0.f)
            held_viewport = viewport_height;
        Reposition(false);
        Invalidate();
    }

    void Relayout()
    {
        held_viewport = -1.f;
        if (owner.IsVisible())
            Reposition(false);
        else
            Layout();
        StartAnimation(); // (the bottom bar's lighting switch may have been switched on the Lighting page)
        Invalidate();
    }

    UiContext MakeUiContext()
    {
        UiContext ui;
        ui.rt = render_target;
        ui.brush = brush;
        ui.dwrite = dwrite_factory;
        ui.fmt_name = fmt_name;
        ui.fmt_caption = fmt_caption;
        ui.fmt_value = fmt_value;
        ui.fmt_icon = fmt_icon;
        ui.fmt_icon_small = fmt_icon_small;
        ui.fmt_message = fmt_message;
        ui.fmt_small = fmt_small;
        ui.c = &colors;
        ui.scale = Scale();
        ui.cut = &cut_texts;
        return ui;
    }

    /// A tab's icon and its name, by the tab's number
    static const wchar_t* TabIcon(int t)
    {
        switch (t) {
        case kLightingTab: return L"\uEA80";
        case kScreenTab: return glyph_monitor;
        case kAudioTab: return L"\uE767";
        default: return L"\uE706";
        }
    }
    static const wchar_t* TabText(int t)
    {
        switch (t) {
        case kLightingTab: return T(L"Lighting"); // lang: a tab; max 14
        case kScreenTab: return T(L"Screen"); // lang: a tab: the small Universal Screen with stats or a picture; max 14
        case kAudioTab: return T(L"Audio"); // lang: a tab; max 14
        default: return T(L"Display"); // lang: a tab: the monitors' brightness; max 14
        }
    }

    /* Each tab has its icon and its name side by side, centred. With four tabs on the bar a tab
     * is narrow: where the widest name would not fit, the gap between icon and name narrows, and
     * failing that every tab shows its icon alone (its name is then in its tooltip), so that no
     * tab looks different from the others. `inner_w`: a tab's width inside its margins. */
    void LayoutTabLabels(float inner_w)
    {
        float widest = 0.f;
        for (int t : Tabs())
            widest = std::max(widest, MeasureText(TabText(t), fmt_small, 1000.f));
        // The icon (18), the gap, the name and its 2 to spare, and 4 clear of each rounded end
        // (a tab with a pop-out button has its name left of it)
        float popout_w = 0.f;
        for (int t : { kLightingTab, kAudioTab })
            if (HasPopOut(t))
                popout_w = std::max(popout_w, MeasureText(TabText(t), fmt_small, 1000.f) + PopOutRoom(t));
        auto fits = [&](float gap) {
            return 18.f + gap + std::max(widest, popout_w) + 2.f + 8.f <= inner_w;
        };
        tab_icons_only = tab_words_only = false;
        if (fits(4.f))
            tab_gap = 4.f;
        else if (fits(1.f))
            tab_gap = 1.f;
        else if (std::max(widest, popout_w) + 6.f <= inner_w)
            tab_words_only = true; // (a word says more than a picture)
        else
            tab_icons_only = true;
    }

    bool HasPopOut(int t) const
    {
        return t >= 0 && t < int(std::size(popout_rects)) && popout_rects[t].right > popout_rects[t].left;
    }
    /// The width the pop-out button takes from its tab's name
    float PopOutRoom(int t) const { return HasPopOut(t) ? popout_rects[t].right - popout_rects[t].left + 4.f : 0.f; }
    /// The tab whose pop-out button is at this point; -1: none
    int PopOutAt(float x, float y) const
    {
        for (int t : { kLightingTab, kAudioTab })
            if (HasPopOut(t) && Contains(popout_rects[t], x, y))
                return t;
        return -1;
    }

    void DrawTabs()
    {
        if (!TabBarShown())
            return;
        UiContext ui = MakeUiContext();
        auto tabs = Tabs();
        int count = std::min(int(tabs.size()), int(std::size(tab_rects)));
        auto track = D2D1::RectF(tab_rects[0].left, tab_rects[0].top, tab_rects[count - 1].right, tab_rects[count - 1].bottom);
        ui.Well(track);
        for (int i = 0; i < count; i++) {
            int t = tabs[i];
            auto r = D2D1::RectF(tab_rects[i].left + 2.f, tab_rects[i].top + 2.f, tab_rects[i].right - 2.f, tab_rects[i].bottom - 2.f);
            ui.Segment(r, tab == t, tab_hover == i);
            D2D1_COLOR_F col = tab == t ? colors.text : colors.text_secondary;
            // (a tab's icon and name are centred in what its pop-out button leaves)
            float content_right = HasPopOut(t) ? popout_rects[t].left : r.right;
            float cx = (r.left + content_right) / 2;
            if (tab_icons_only) {
                ui.Text(TabIcon(t), fmt_icon_small, D2D1::RectF(cx - 9.f, r.top, cx + 9.f, r.bottom), tab == t ? colors.accent : col);
            } else if (tab_words_only) {
                const float half = ui.Measure(TabText(t), fmt_small) / 2 + 1.f;
                ui.Text(TabText(t), fmt_small, D2D1::RectF(cx - half, r.top, cx + half + 1.f, r.bottom), col);
            } else {
                float text_w = ui.Measure(TabText(t), fmt_small) + 20.f + tab_gap;
                auto icon_r = D2D1::RectF(cx - text_w / 2, r.top, cx - text_w / 2 + 18.f, r.bottom);
                auto text_r = D2D1::RectF(icon_r.right + tab_gap, r.top, cx + text_w / 2 + 2.f, r.bottom);
                ui.Text(TabIcon(t), fmt_icon_small, icon_r, tab == t ? colors.accent : col);
                ui.Text(TabText(t), fmt_small, text_r, col);
            }
            if (show_focus && FocusTarget() == HitResult { Target::Tab, i })
                DrawFocusRect(r, 5.f);
        }
        for (int t : { kLightingTab, kAudioTab }) {
            if (!HasPopOut(t))
                continue;
            HitResult self { Target::PopOut, t };
            bool hot = hover == self, down = pressed == self;
            const auto& a = popout_rects[t];
            // A quiet little picture, no box around it: it lights up as a button under the mouse
            ui.ButtonBack(a, hot, down, 4.f);
            const bool strong = hot || down || high_contrast;
            const auto ink = strong ? colors.text : WithAlpha(colors.text, tab == t ? 0.6f : 0.4f);
            const auto middle = D2D1::Point2F((a.left + a.right) / 2, (a.top + a.bottom) / 2);
            D2D1_MATRIX_3X2_F before;
            render_target->GetTransform(&before);
            render_target->SetTransform(D2D1::Matrix3x2F::Scale(0.8f, 0.8f, middle) * *D2D1::Matrix3x2F::ReinterpretBaseType(&before));
            ui.Text(glyph_popout, fmt_icon_small, a, ink);
            render_target->SetTransform(before);
            if (show_focus && FocusTarget() == self)
                DrawFocusRect(a, 4.f);
        }
    }

    /// The focused control on the Lighting or Audio page into view
    void ScrollToFocus()
    {
        auto ft = FocusTarget();
        FlyoutPage* page = CurrentPage();
        if (ft.target != Target::Panel || !page)
            return;
        auto r = page->FocusRect(ft.index);
        float max_scroll = std::max(0.f, panel_height - viewport_height);
        if (r.top - 8.f < scroll)
            scroll = std::max(0.f, r.top - 8.f);
        else if (r.bottom + 8.f > scroll + viewport_height)
            scroll = std::min(max_scroll, r.bottom + 8.f - viewport_height);
    }

    void DrawPage(FlyoutPage* page)
    {
        UiContext ui = MakeUiContext();
        {
            auto ft = FocusTarget();
            page->SetFocus(ft.target == Target::Panel ? ft.index : -1, show_focus);
        }
        auto clip = D2D1::RectF(0, viewport_top, flyout_width, viewport_top + viewport_height);
        render_target->PushAxisAlignedClip(&clip, D2D1_ANTIALIAS_MODE_ALIASED);
        render_target->SetTransform(D2D1::Matrix3x2F::Translation(0, viewport_top - scroll));
        ui.sight_top = scroll;
        ui.sight_bottom = scroll + viewport_height;
        size_t cut_before = cut_texts.size();
        page->Draw(ui);
        // (what is scrolled out of the viewport isn't there for the pointer)
        for (size_t i = cut_before; i < cut_texts.size(); i++) {
            cut_texts[i].rect.top = std::max(cut_texts[i].rect.top, clip.top);
            cut_texts[i].rect.bottom = std::min(cut_texts[i].rect.bottom, clip.bottom);
        }
        render_target->SetTransform(D2D1::Matrix3x2F::Identity());
        render_target->PopAxisAlignedClip();
        // Scroll indicator
        if (panel_height > viewport_height + 1.f) {
            float track_h = viewport_height - 8.f;
            float thumb_h = std::max(24.f, track_h * viewport_height / panel_height);
            float t = scroll / (panel_height - viewport_height);
            float y0 = viewport_top + 4.f + (track_h - thumb_h) * t;
            ui.FillRound(D2D1::RectF(flyout_width - 6.f, y0, flyout_width - 3.f, y0 + thumb_h), 1.5f, colors.text_disabled);
        }
    }

    /// The page in the viewport: the Lighting page or the Audio page, on their tabs (none on the others)
    FlyoutPage* CurrentPage() const
    {
        if (tab == kLightingTab && panel && (kind == Kind::Lighting || lighting_tab_shown))
            return panel.get();
        if (tab == kAudioTab && audio_panel && (kind == Kind::Audio || audio_tab_shown))
            return audio_panel.get();
        return nullptr;
    }

    bool InViewport(float y) const { return CurrentPage() && y >= viewport_top && y < viewport_top + viewport_height; }
    float PanelY(float y) const { return y - viewport_top + scroll; }

    /// A press on the page in the viewport ends (the tab changes under it): it is let go off the page
    void EndPageCapture()
    {
        if (!panel_capture)
            return;
        panel_capture = false;
        if (FlyoutPage* page = CurrentPage())
            page->LButtonUp(-1000.f, -1000.f);
        if (GetCapture() == hwnd())
            ReleaseCapture();
    }

    /* The page on screen is told so (FlyoutPage::Shown), and the one that went; `page` is
     * nullptr when none is (the flyout hid, or a tab without a page) */
    void ShowPage(FlyoutPage* page)
    {
        if (page == shown_page)
            return;
        FlyoutPage* gone = shown_page;
        shown_page = page;
        held_viewport = -1.f;
        if (gone)
            gone->Shown(false);
        if (page)
            page->Shown(true);
    }

    /// The page's tick timer runs while the flyout shows a page that wants it (the level meters)
    void UpdatePageTimer()
    {
        bool want = hwnd() && owner.IsVisible() && shown_page && shown_page == CurrentPage() && shown_page->WantsTicks();
        if (want == page_timer)
            return;
        page_timer = want;
        if (want)
            SetTimer(hwnd(), TIMER_PAGE, page_tick_ms, nullptr);
        else if (hwnd())
            KillTimer(hwnd(), TIMER_PAGE);
    }

    void OnPageTick()
    {
        FlyoutPage* page = CurrentPage();
        if (!page || page != shown_page) {
            UpdatePageTimer();
            return;
        }
        if (page->Tick())
            Invalidate();
    }

    /// The tab changed: the page that went and the one that came are told, and the timer follows
    void OnPageChanged()
    {
        if (owner.IsVisible())
            ShowPage(CurrentPage());
        UpdatePageTimer();
    }

    void SetTab(int new_tab)
    {
        if (new_tab == tab || TabPlace(new_tab) < 0)
            return;
        screen_tab_lost = false; // (a tab chosen: the flyout no longer goes back to the Screen tab)
        EndPageCapture();
        if (FlyoutPage* page = CurrentPage())
            page->MouseLeave();
        tab = new_tab;
        scroll = 0.f;
        hover = {};
        focus = -1;
        OnPageChanged();
        Relayout();
    }

    D2D1_RECT_F SliderHitRect(const Item& item) const
    {
        return D2D1::RectF(item.rail_x0 - thumb_outer_radius - 4.f, item.row.top, item.rail_x1 + thumb_outer_radius + 4.f,
                           item.row.bottom);
    }

    static bool Contains(const D2D1_RECT_F& r, float x, float y)
    {
        return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
    }

    /* The tabs there are, by number, in their order on the bar: Display; Lighting where there is
     * lighting; Audio where there is audio and it hasn't its own notification icon; Screen while
     * there is a screen (and so a lighting engine). The audio icon's flyout is its Audio page alone. */
    std::vector<int> Tabs() const
    {
        if (kind == Kind::Audio)
            return { kAudioTab };
        if (kind == Kind::Lighting)
            return { kLightingTab };
        std::vector<int> tabs = { kDisplayTab };
        if (panel && lighting_tab_shown)
            tabs.push_back(kLightingTab);
        if (audio_panel && audio_tab_shown)
            tabs.push_back(kAudioTab);
        if (show_screen && panel)
            tabs.push_back(kScreenTab);
        return tabs;
    }
    /// A tab's place on the bar; -1 when it isn't there
    int TabPlace(int t) const
    {
        auto tabs = Tabs();
        auto it = std::find(tabs.begin(), tabs.end(), t);
        return it == tabs.end() ? -1 : int(it - tabs.begin());
    }
    /// The place on the bar of the tab under a point; -1: none
    int TabAt(float x, float y) const
    {
        if (!TabBarShown())
            return -1;
        // (a tab's pop-out button is a control of its own)
        if (PopOutAt(x, y) >= 0)
            return -1;
        int count = std::min(int(Tabs().size()), int(std::size(tab_rects)));
        for (int i = 0; i < count; i++)
            if (UiContains(tab_rects[i], x, y))
                return i;
        return -1;
    }
    bool HdrSwitchShown() const { return hdr_state != hdrctl::State::Unavailable || (seen & availability::Hdr); }
    /// Link displays: on a PC that has, or has had, more than one
    bool LinkShown() const { return display_count > 1 || (seen & availability::SeveralDisplays); }
    bool LightingSwitchShown() const { return lighting != nullptr && (seen & availability::Lights); }
    /// The bar is there when there is more than one tab to choose from
    bool TabBarShown() const { return Tabs().size() >= 2; }
    /// The audio and lighting icons' flyouts have no bottom bar
    bool HasBottomBar() const { return kind == Kind::Main; }
    float FooterHeight() const { return HasBottomBar() ? footer_height : 0.f; }
    bool ScreenTabShown() const { return tab == kScreenTab && panel && show_screen; }
    bool OpenRgbRowShown() const { return tab == kLightingTab && panel && lighting && openrgb_restartable; }

    static D2D1_RECT_F ToggleHitRect(D2D1_RECT_F r)
    {
        r.left -= 6;
        r.right += 6;
        r.top -= 8;
        r.bottom += 8;
        return r;
    }

    HitResult HitTest(float x, float y) const
    {
        if (int t = PopOutAt(x, y); t >= 0)
            return { Target::PopOut, t };
        for (size_t i = 0; tab == kDisplayTab && i < items.size(); i++) {
            if (Contains(SliderHitRect(items[i]), x, y))
                return { Target::Slider, static_cast<int>(i) };
        }
        if (ScreenTabShown()) {
            for (int i = 0; i < 3; i++)
                if (Contains(screen_mode_rects[i], x, y))
                    return { Target::ScreenMode, i };
            if (Contains(screen_picture_rect, x, y))
                return { Target::ScreenPicture, -1 };
            if (Contains(screen_background_rect, x, y))
                return { Target::ScreenBackground, -1 };
            if (Contains(screen_stats_rect, x, y))
                return { Target::ScreenStats, -1 };
            for (int i = 0; i < 3; i++)
                if (Contains(screen_rotation_rects[i], x, y))
                    return { Target::ScreenRotation, i - 1 };
            if (Contains(D2D1::RectF(backlight_x0 - thumb_outer_radius - 4.f, screen_backlight_row.top,
                                     backlight_x1 + thumb_outer_radius + 4.f, screen_backlight_row.bottom), x, y))
                return { Target::ScreenBacklight, -1 };
            if (Contains(screen_reconnect_rect, x, y))
                return { Target::ScreenReconnect, -1 };
        }
        if (tab == kDisplayTab) {
            // (the switch's name is part of it)
            auto link_hit = D2D1::RectF(link_row.left, link_toggle_rect.top, link_toggle_rect.right, link_toggle_rect.bottom);
            if (LinkShown() && Contains(ToggleHitRect(link_hit), x, y))
                return { Target::LinkDisplays, -1 };
            if (monitors_shown && Contains(ToggleHitRect(D2D1::RectF(monitors_row.left, monitors_toggle_rect.top, monitors_toggle_rect.right, monitors_toggle_rect.bottom)), x, y))
                return { Target::Monitors, -1 };
            if (Contains(redetect_rect, x, y))
                return { Target::Redetect, -1 };
        }
        if (OpenRgbRowShown() && Contains(openrgb_rect, x, y))
            return { Target::OpenRGB, -1 };
        if (!HasBottomBar())
            return {};
        // The bottom bar: a switch's whole cell, its name too
        if (HdrSwitchShown() && Contains(hdr_cell, x, y))
            return { Target::Toggle, -1 };
        if (night_supported && Contains(night_cell, x, y))
            return { Target::NightLight, -1 };
        if (LightingSwitchShown() && Contains(lighting_cell, x, y))
            return { Target::LightingSwitch, -1 };
        if (Contains(display_settings_rect, x, y))
            return { Target::DisplaySettings, -1 };
        if (Contains(settings_rect, x, y))
            return { Target::Settings, -1 };
        return {};
    }

    // Focus order: the tabs, the page's controls, then the bottom bar's switches and buttons
    std::vector<HitResult> FocusOrder() const
    {
        std::vector<HitResult> order;
        if (TabBarShown()) {
            auto tabs = Tabs();
            for (int i = 0, n = int(tabs.size()); i < n; i++) {
                order.push_back({ Target::Tab, i });
                if (HasPopOut(tabs[i]))
                    order.push_back({ Target::PopOut, tabs[i] });
            }
        }
        // The Lighting or Audio page's own controls, in the order they are on the page
        if (FlyoutPage* page = CurrentPage()) {
            for (int i = 0, n = page->FocusCount(); i < n; i++)
                order.push_back({ Target::Panel, i });
        }
        if (OpenRgbRowShown() && Enabled({ Target::OpenRGB, -1 }))
            order.push_back({ Target::OpenRGB, -1 });
        // (a note has nothing to focus, and Link displays where it can't be changed is skipped)
        for (size_t i = 0; tab == kDisplayTab && i < items.size(); i++) {
            if (items[i].enabled)
                order.push_back({ Target::Slider, static_cast<int>(i) });
        }
        if (tab == kDisplayTab) {
            if (Enabled({ Target::Monitors, -1 }))
                order.push_back({ Target::Monitors, -1 });
            if (Enabled({ Target::LinkDisplays, -1 }))
                order.push_back({ Target::LinkDisplays, -1 });
            order.push_back({ Target::Redetect, -1 });
        }
        if (ScreenTabShown()) {
            for (int i = 0; i < 3; i++)
                order.push_back({ Target::ScreenMode, i });
            // (a greyed picker is skipped)
            for (Target t : { Target::ScreenPicture, Target::ScreenBackground, Target::ScreenStats })
                if (Enabled({ t, -1 }))
                    order.push_back({ t, -1 });
            order.push_back({ Target::ScreenRotation, 0 }); // (the arrows are the same stop: Left and Right)
            order.push_back({ Target::ScreenBacklight, -1 });
            if (Enabled({ Target::ScreenReconnect, -1 }))
                order.push_back({ Target::ScreenReconnect, -1 });
        }
        if (!HasBottomBar())
            return order;
        if (hdr_state != hdrctl::State::Unavailable)
            order.push_back({ Target::Toggle, -1 });
        if (night_supported)
            order.push_back({ Target::NightLight, -1 });
        if (LightingSwitchShown())
            order.push_back({ Target::LightingSwitch, -1 });
        order.push_back({ Target::DisplaySettings, -1 });
        order.push_back({ Target::Settings, -1 });
        return order;
    }

    /// Whether a press on this target does anything right now
    bool Enabled(HitResult hit) const
    {
        switch (hit.target) {
        case Target::Slider: return hit.index >= 0 && hit.index < int(items.size()) && items[hit.index].enabled;
        case Target::Toggle: return hdr_state != hdrctl::State::Unavailable && !hdr_switching;
        case Target::NightLight: return night_supported;
        case Target::LightingSwitch: return lighting != nullptr;
        // One display has nothing to link; more than fit on the screen are linked anyway
        case Target::LinkDisplays: return display_count > 1 && !forced_linked;
        case Target::Monitors: return monitors_shown && !monitors_switching && !monitors_out_of_reach;
        // (greyed until the displays have answered, which can take seconds)
        case Target::Redetect: return steady_clock::now() >= redetect_until;
        case Target::OpenRGB: return OpenRgbRowShown() && !openrgb_restarting;
        // The pickers for the other modes are greyed
        case Target::ScreenPicture: return screen_mode == int(screen::Mode::Picture);
        case Target::ScreenBackground:
        case Target::ScreenStats: return screen_mode == int(screen::Mode::Stats);
        case Target::ScreenReconnect: return lighting && screen_can_reconnect && !screen_reconnecting;
        case Target::None: return false;
        default: return true;
        }
    }

    void SetScreenMode(int mode)
    {
        if (!lighting || mode < 0 || mode > int(screen::Mode::Stats))
            return;
        auto scr = lighting->GetScreen();
        if (screen::Mode(mode) == screen::Mode::Picture && scr.picture.empty()) {
            if (callbacks.pick_screen_picture)
                callbacks.pick_screen_picture();
            return;
        }
        scr.mode = screen::Mode(mode);
        lighting->SetScreen(scr);
        screen_mode = mode;
        // The pickers in the focus order change with the mode; the mode buttons stay where they are
        int focus_count = FocusCount();
        if (focus >= focus_count)
            focus = focus_count - 1;
        Invalidate();
    }

    /// One step through the four rotations, round and round
    void StepScreenRotation(int delta)
    {
        if (!lighting)
            return;
        constexpr int count = int(screen::Rotation::UpsideDown) + 1;
        auto scr = lighting->GetScreen();
        scr.rotation = screen::Rotation(((int(scr.rotation) + (delta < 0 ? -1 : 1)) % count + count) % count);
        lighting->SetScreen(scr);
        screen_rotation = int(scr.rotation);
        Invalidate();
    }

    void SetScreenBacklight(int value)
    {
        value = std::clamp(value, 0, 100);
        if (!lighting || value == screen_backlight)
            return;
        screen_backlight = value;
        lighting->SetScreenBacklight(value);
        Invalidate();
    }

    int BacklightFromX(float x) const
    {
        float t = (x - backlight_x0) / std::max(1.f, backlight_x1 - backlight_x0);
        return static_cast<int>(std::lround(std::clamp(t, 0.f, 1.f) * 100.f));
    }

    /// A click or Enter on a control
    void Activate(HitResult hit)
    {
        if (!Enabled(hit))
            return;
        switch (hit.target) {
        case Target::Toggle:
            ActivateToggle();
            break;
        case Target::NightLight:
            ToggleNightLight();
            break;
        case Target::LightingSwitch:
            ToggleLighting();
            break;
        case Target::Monitors:
            if (callbacks.toggle_monitors)
                callbacks.toggle_monitors();
            break;
        case Target::LinkDisplays:
            // (the setting changes through the menu's command, which then calls SetLinked)
            if (callbacks.toggle_link_displays)
                callbacks.toggle_link_displays();
            break;
        case Target::Redetect:
            if (callbacks.redetect_displays) {
                redetect_until = steady_clock::now() + std::chrono::seconds(15);
                callbacks.redetect_displays();
                Invalidate();
            }
            break;
        case Target::DisplaySettings:
            if (callbacks.open_display_settings)
                callbacks.open_display_settings();
            break;
        case Target::PopOut:
            if (hit.index == kAudioTab && callbacks.audio_to_tray)
                callbacks.audio_to_tray();
            else if (hit.index == kLightingTab && callbacks.lighting_to_tray)
                callbacks.lighting_to_tray();
            break;
        case Target::Settings:
            ShowMenu();
            break;
        case Target::OpenRGB:
            lighting->StartOpenRGB();
            break;
        case Target::ScreenMode:
            SetScreenMode(hit.index);
            break;
        case Target::ScreenPicture:
            if (callbacks.pick_screen_picture)
                callbacks.pick_screen_picture();
            break;
        case Target::ScreenBackground:
            if (callbacks.pick_screen_background)
                callbacks.pick_screen_background();
            break;
        case Target::ScreenStats:
            if (callbacks.open_screen_stats)
                callbacks.open_screen_stats();
            break;
        case Target::ScreenReconnect:
            // (Windows asks for administrator rights: the prompt takes the focus and the flyout goes)
            lighting->ReconnectScreen();
            break;
        case Target::ScreenRotation:
            // The name steps forwards, like the built-in modes on the Lighting page
            StepScreenRotation(hit.index < 0 ? -1 : 1);
            break;
        case Target::Panel:
            if (FlyoutPage* page = CurrentPage()) {
                page->KeyActivate(hit.index);
            }
            break;
        case Target::Tab:
            {
                auto tabs = Tabs();
                if (hit.index < 0 || hit.index >= int(tabs.size()))
                    break;
                bool had_focus = show_focus;
                SetTab(tabs[hit.index]);
                // Keep the keyboard on the tab just chosen (the tabs stay where they are)
                show_focus = had_focus;
                auto order = FocusOrder();
                for (size_t i = 0; i < order.size(); i++)
                    if (order[i] == hit)
                        focus = static_cast<int>(i);
                Invalidate();
            }
            break;
        default:
            break;
        }
    }

    //-----------------------------------------------------------------------
    // Screen readers (see Access.hpp)

    std::unique_ptr<reader::Window> access_window;

    std::wstring AccessName() const
    {
        return kind == Kind::Audio ? T(L"Lightswitch audio") : kind == Kind::Lighting ? T(L"Lightswitch lighting") : L"Lightswitch";
    }

    /// One of the flyout's own controls (not a page's)
    reader::Item Describe(HitResult hit) const
    {
        using reader::Role;
        reader::Item item;
        item.id = L"f" + std::to_wstring(int(hit.target)) + L"." + std::to_wstring(hit.index);
        item.role = Role::Button;
        item.enabled = Enabled(hit);
        auto is_switch = [&](const std::wstring& name, bool on, const D2D1_RECT_F& rect) {
            item.role = Role::Switch;
            item.name = name;
            item.on = on;
            item.rect = rect;
        };
        auto button = [&](const wchar_t* name, const D2D1_RECT_F& rect) {
            item.name = name;
            item.rect = rect;
        };
        switch (hit.target) {
        case Target::Tab: {
            auto tabs = Tabs();
            if (hit.index < 0 || hit.index >= int(tabs.size()))
                break;
            item.role = Role::Tab;
            item.id = L"tab" + std::to_wstring(tabs[hit.index]);
            item.name = TabText(tabs[hit.index]);
            item.on = tabs[hit.index] == tab;
            item.rect = tab_rects[hit.index];
            break;
        }
        case Target::PopOut:
            button(hit.index == kAudioTab ? T(L"Give audio its own tray icon") : T(L"Give lighting its own tray icon"), popout_rects[hit.index]);
            break;
        case Target::Slider: {
            const Item& s = items[hit.index];
            item.role = Role::Slider;
            item.id = L"display" + s.key + (s.all ? L"*" : L"") + (s.kind == brightness::Kind::SdrContent ? L"s" : L"b");
            item.name = LabelFor(s) + T(L", ") + s.name + CardHead(s) + (s.displays.empty() ? L"" : T(L", ") + s.displays);
            item.number = s.value;
            if (!s.has_value)
                item.value = T(L"unknown"); // lang: a brightness, as a screen reader says it
            else if (std::wstring note = NoteFor(s); !note.empty())
                item.value = std::to_wstring(s.value) + T(L", ") + note;
            item.rect = s.row;
            break;
        }
        case Target::Monitors: is_switch(T(L"Monitors"), monitors_on, monitors_toggle_rect); break;
        case Target::LinkDisplays: is_switch(ui_text::Get(TXT_LINK_DISPLAYS), linked, link_toggle_rect); break;
        case Target::Redetect: button(T(L"Redetect displays"), redetect_rect); break;
        case Target::Toggle:
            is_switch(hdr_switching ? T(L"HDR, switching") : L"HDR", hdr_state == hdrctl::State::On, toggle_rect);
            break;
        case Target::NightLight: is_switch(ui_text::Get(TXT_NIGHT_LIGHT), night_on, night_toggle_rect); break;
        case Target::LightingSwitch: is_switch(T(L"All lighting"), lighting_on, lighting_toggle_rect); break;
        case Target::DisplaySettings: button(T(L"Windows display settings"), display_settings_rect); break;
        case Target::Settings: button(T(L"Settings and help"), settings_rect); break;
        case Target::OpenRGB: button(T(L"Restart OpenRGB"), openrgb_rect); break;
        case Target::ScreenMode: {
            // lang: for a screen reader: what the small USB screen in the PC shows
            const wchar_t* const modes[3] = { T(L"Screen off"), T(L"Screen shows a picture"), T(L"Screen shows stats") };
            if (hit.index >= 0 && hit.index < 3) {
                item.role = Role::Choice;
                item.name = modes[hit.index];
                item.on = screen_mode == hit.index;
                item.rect = screen_mode_rects[hit.index];
            }
            break;
        }
        case Target::ScreenPicture: button(T(L"Choose picture"), screen_picture_rect); break;
        case Target::ScreenBackground: button(T(L"Choose background"), screen_background_rect); break;
        case Target::ScreenStats: button(T(L"Stats page options"), screen_stats_rect); break;
        case Target::ScreenRotation:
            button(T(L"Rotation"), screen_rotation_rects[1]);
            item.value = T(screen::RotationName(screen::Rotation(screen_rotation)));
            break;
        case Target::ScreenBacklight:
            item.role = Role::Slider;
            item.name = T(L"Screen backlight");
            item.number = screen_backlight;
            item.rect = D2D1::RectF(backlight_x0, screen_backlight_row.top, backlight_x1, screen_backlight_row.bottom);
            break;
        case Target::ScreenReconnect:
            button(screen_reconnecting ? T(L"Reconnecting the screen") : T(L"Reconnect the screen, asks for administrator rights"), screen_reconnect_rect);
            break;
        default: break;
        }
        return item;
    }

    /// What tells two monitors of one model apart: the head of the display's card says it
    std::wstring CardHead(const Item& item) const
    {
        for (const Item& first : items)
            if (first.first && first.key == item.key && first.all == item.all)
                return (first.role.empty() ? L"" : T(L", ") + first.role) + (first.tag.empty() ? L"" : T(L", ") + first.tag);
        return {};
    }

    std::vector<reader::Item> AccessItems() const override
    {
        std::vector<reader::Item> all, of_page;
        FlyoutPage* page = CurrentPage();
        auto text = [&](const std::wstring& id, const std::wstring& name, const D2D1_RECT_F& rect) {
            reader::Item line;
            line.id = id;
            line.name = name;
            line.rect = rect;
            all.push_back(std::move(line));
        };
        auto order = FocusOrder();
        bool said = false;
        // Before the page's first control (the tabs come first): its lines of text
        auto say = [&] {
            if (std::exchange(said, true))
                return;
            if (page) {
                int first = int(std::find_if(order.begin(), order.end(), [](const HitResult& h) { return h.target == Target::Panel; })
                                - order.begin());
                for (reader::Item& i : page->Describe()) {
                    if (i.stop >= 0)
                        i.stop += first;
                    i.rect.top += viewport_top - scroll;
                    i.rect.bottom += viewport_top - scroll;
                    i.in_view = i.rect.bottom > viewport_top && i.rect.top < viewport_top + viewport_height;
                    // (what is scrolled under the tabs isn't there for a finger or the pointer)
                    if (i.in_view) {
                        i.rect.top = std::max(i.rect.top, viewport_top);
                        i.rect.bottom = std::min(i.rect.bottom, viewport_top + viewport_height);
                    }
                    all.push_back(std::move(i));
                }
            } else if (tab == kDisplayTab && kind == Kind::Main) {
                if (items.empty())
                    text(L"message", ui_text::Get(ready ? TXT_NO_DISPLAYS : TXT_DETECTING), message_rect);
                for (size_t i = 0; i < items.size(); i++)
                    if (items[i].note)
                        text(L"note" + std::to_wstring(i), items[i].name + CardHead(items[i]) + T(L", ") + items[i].note_text, items[i].caption);
            } else if (ScreenTabShown() && !screen_on_usb) {
                text(L"screen", lang::Fill(T(L"%1 is not on USB"), { screen_title }), screen_note); // lang: %1 is "Universal Screen"
            } else if (ScreenTabShown()) {
                text(L"screen", lang::Fill(T(L"%1: %2"), { screen_title, screen_status }), screen_header);
            }
        };
        for (size_t i = 0; i < order.size(); i++) {
            if (order[i].target != Target::Tab && order[i].target != Target::PopOut)
                say();
            if (order[i].target == Target::Panel)
                continue;
            all.push_back(Describe(order[i]));
            all.back().stop = int(i);
        }
        say();
        // (the greyed HDR switch is no stop for the keyboard: said as a line)
        if (HasBottomBar() && hdr_state == hdrctl::State::Unavailable && HdrSwitchShown())
            text(L"hdr", T(L"HDR: the HDR display is off or not connected"), hdr_cell);
        reader::MakeUnique(all);
        return all;
    }
    std::wstring AccessFocus() const override
    {
        if (focus >= 0)
            for (const auto& i : AccessItems())
                if (i.stop == focus)
                    return i.id;
        return {};
    }
    /// The keyboard goes where the screen reader is; false: the control is gone, or only text
    bool FocusOn(const std::wstring& id)
    {
        const auto all = AccessItems();
        const reader::Item* item = reader::Find(all, id);
        if (!item || item->stop < 0 || !owner.IsVisible())
            return false;
        focus = item->stop;
        show_focus = true;
        // (at once, as a key press finds it: the page keeps the place of a button that goes when pressed)
        if (FlyoutPage* page = CurrentPage(); page && FocusTarget().target == Target::Panel)
            page->SetFocus(FocusTarget().index, true);
        ScrollToFocus();
        Invalidate();
        return true;
    }
    void AccessSetFocus(const std::wstring& id) override { FocusOn(id); }
    void AccessPress(const std::wstring& id) override
    {
        if (FocusOn(id))
            Activate(FocusTarget());
    }
    void AccessSet(const std::wstring& id, int number) override
    {
        const auto all = AccessItems();
        const reader::Item* item = reader::Find(all, id);
        if (!item || item->role != reader::Role::Slider || !FocusOn(id))
            return;
        number = std::clamp(number, item->low, item->high);
        HitResult hit = FocusTarget();
        if (hit.target == Target::Slider)
            SetValue(hit.index, number);
        else if (hit.target == Target::ScreenBacklight)
            SetScreenBacklight(number);
        else if (FlyoutPage* page = CurrentPage(); hit.target == Target::Panel && page && number != item->number)
            page->KeyStep(hit.index, number - item->number);
        Invalidate();
    }
    float AccessScale() const override { return Scale(); }

    int FocusCount() const { return static_cast<int>(FocusOrder().size()); }
    HitResult FocusTarget() const
    {
        auto order = FocusOrder();
        if (focus < 0 || focus >= static_cast<int>(order.size()))
            return {};
        return order[focus];
    }

    /* The focus is a place in the focus order, which starts with the tabs: when a tab comes or
     * goes, every later place moves. What has the focus is noted first and found again after
     * (a tab by its number, as its place on the bar may change); gone, nothing has the focus. */
    struct FocusMark
    {
        HitResult hit;
        int tab = -1;
        // A slider: which (its place moves when another comes or goes)
        std::wstring key;
        bool all = false;
        brightness::Kind kind = brightness::Kind::Backlight;
    };
    FocusMark MarkFocus() const
    {
        FocusMark mark { FocusTarget() };
        if (mark.hit.target == Target::Tab) {
            auto tabs = Tabs();
            if (mark.hit.index >= 0 && mark.hit.index < int(tabs.size()))
                mark.tab = tabs[mark.hit.index];
        }
        if (mark.hit.target == Target::Slider && mark.hit.index >= 0 && mark.hit.index < int(items.size())) {
            const Item& item = items[mark.hit.index];
            mark.key = item.key;
            mark.all = item.all;
            mark.kind = item.kind;
        }
        return mark;
    }
    void Refocus(const FocusMark& mark)
    {
        HitResult want = mark.hit;
        if (want.target == Target::Tab)
            want.index = TabPlace(mark.tab);
        if (want.target == Target::Slider) {
            want.index = -1;
            for (size_t i = 0; i < items.size(); i++)
                if (items[i].key == mark.key && items[i].all == mark.all && items[i].kind == mark.kind)
                    want.index = int(i);
            // (HDR switched: the same display's brightness is another kind of slider now)
            for (size_t i = 0; want.index < 0 && i < items.size(); i++)
                if (items[i].key == mark.key && items[i].all == mark.all && items[i].enabled)
                    want.index = int(i);
        }
        focus = -1;
        tab_hover = -1; // (a place on the bar: the pointer finds it again when it moves)
        if (want.target == Target::None)
            return;
        auto order = FocusOrder();
        for (size_t i = 0; i < order.size(); i++)
            if (order[i] == want)
                focus = static_cast<int>(i);
    }

    //-----------------------------------------------------------------------
    // Positioning

    void Reposition(bool animate, int depth = 0)
    {
        positioning = true;
        HMONITOR monitor = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(monitor, &mi);
        // On a DPI retry (depth > 0), keep the window's effective DPI set before recursing
        if (depth == 0) {
            UINT dpi_x = 96, dpi_y = 96;
            if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y)))
                dpi_x = GetDpiForSystem();
            SetDpi(dpi_x);
        }

        const RECT& work = mi.rcWork;
        const RECT& full = mi.rcMonitor;

        // Find taskbar edge
        enum { Bottom, Top, Left, Right } edge = Bottom;
        if (work.bottom < full.bottom)
            edge = Bottom;
        else if (work.top > full.top)
            edge = Top;
        else if (work.left > full.left)
            edge = Left;
        else if (work.right < full.right)
            edge = Right;

        // The usable area; excludes an (auto-hide) taskbar on this monitor
        RECT area = work;
        bool auto_hide = false;
        APPBARDATA abd = { sizeof(abd) };
        if (SHAppBarMessage(ABM_GETTASKBARPOS, &abd)) {
            RECT intersection;
            if (IntersectRect(&intersection, &abd.rc, &full)) {
                auto_hide = work.left == full.left && work.right == full.right && work.top == full.top && work.bottom == full.bottom;
                /* The taskbar's own edge: for an auto-hide one (the work area says nothing), and
                 * for one on this monitor, as another bar docked at the side of the screen
                 * shrinks the work area too, and the guess above may have found that one */
                if (auto_hide || MonitorFromRect(&abd.rc, MONITOR_DEFAULTTONEAREST) == monitor) {
                    switch (abd.uEdge) {
                    case ABE_TOP:
                        edge = Top;
                        break;
                    case ABE_LEFT:
                        edge = Left;
                        break;
                    case ABE_RIGHT:
                        edge = Right;
                        break;
                    default:
                        edge = Bottom;
                        break;
                    }
                }
                switch (edge) {
                case Bottom:
                    area.bottom = std::min(area.bottom, abd.rc.top);
                    break;
                case Top:
                    area.top = std::max(area.top, abd.rc.bottom);
                    break;
                case Left:
                    area.left = std::max(area.left, abd.rc.right);
                    break;
                case Right:
                    area.right = std::min(area.right, abd.rc.left);
                    break;
                }
            }
        }

        // As tall as the work area allows; with an auto-hide taskbar, the area that leaves free
        const RECT& tall = auto_hide ? area : work;
        max_height = (tall.bottom - tall.top) / Scale() - 2 * screen_margin;
        Layout();

        float scale = Scale();
        int w = static_cast<int>(std::ceil(flyout_width * scale));
        int h = static_cast<int>(std::ceil(height * scale));
        int margin = static_cast<int>(std::lround(screen_margin * scale));
        int slide = static_cast<int>(std::lround(slide_distance * scale));

        // Anchor horizontally (or vertically) at the icon, but always place next to the taskbar
        int anchor_cx = (anchor.left + anchor.right) / 2;
        int anchor_cy = (anchor.top + anchor.bottom) / 2;
        int x = 0, y = 0;
        POINT from_offset = {};
        switch (edge) {
        case Bottom:
            x = anchor_cx - w / 2;
            y = area.bottom - margin - h;
            from_offset = { 0, slide };
            break;
        case Top:
            x = anchor_cx - w / 2;
            y = area.top + margin;
            from_offset = { 0, -slide };
            break;
        case Left:
            x = area.left + margin;
            y = anchor_cy - h / 2;
            from_offset = { -slide, 0 };
            break;
        case Right:
            x = area.right - margin - w;
            y = anchor_cy - h / 2;
            from_offset = { slide, 0 };
            break;
        }
        x = std::clamp(x, static_cast<int>(area.left + margin), std::max(static_cast<int>(area.left + margin), static_cast<int>(area.right - margin - w)));
        y = std::clamp(y, static_cast<int>(area.top + margin), std::max(static_cast<int>(area.top + margin), static_cast<int>(area.bottom - margin - h)));

        slide_to = { x, y };
        if (animate) {
            slide_from = { x + from_offset.x, y + from_offset.y };
            sliding = true;
            slide_start = steady_clock::now();
        } else {
            slide_from = slide_to;
            sliding = false;
        }
        SetWindowPos(hwnd(), HWND_TOPMOST, slide_from.x, slide_from.y, w, h, SWP_NOACTIVATE);

        // Window might've moved to a monitor with a different DPI
        UINT window_dpi = GetDpiForWindow(hwnd());
        // (once only: a window that straddles two monitors could otherwise go back and forth for ever)
        if (window_dpi && window_dpi != dpi && depth == 0) {
            SetDpi(window_dpi);
            positioning = false;
            Reposition(animate, 1);
            return;
        }

        if (hwnd_target) {
            RECT rc;
            GetClientRect(hwnd(), &rc);
            hwnd_target->Resize(D2D1::SizeU(rc.right - rc.left, rc.bottom - rc.top));
        }
        positioning = false;
        if (animate)
            StartAnimation();
    }

    void SetDpi(UINT new_dpi)
    {
        dpi = new_dpi ? new_dpi : 96;
        if (render_target)
            render_target->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
    }

    //-----------------------------------------------------------------------
    // Animation

    bool UpdateAnimations()
    {
        auto now = steady_clock::now();
        float dt = std::chrono::duration<float>(now - last_frame).count();
        last_frame = now;
        dt = std::clamp(dt, 0.f, 0.1f);
        float k = 1.f - std::exp(-dt * 22.f);
        bool active = false;

        auto approach = [&](float& value, float target, float epsilon = 0.01f) {
            if (std::abs(value - target) < epsilon) {
                value = target;
                return;
            }
            value += (target - value) * k;
            active = true;
        };

        for (size_t i = 0; i < items.size(); i++) {
            auto& item = items[i];
            float target_radius = 6.f;
            if (!item.enabled)
                target_radius = 5.f;
            else if (dragging == static_cast<int>(i))
                target_radius = 5.f;
            else if (hover.target == Target::Slider && hover.index == static_cast<int>(i))
                target_radius = 7.f;
            approach(item.thumb_radius, target_radius);
            // Value changes from outside glide; direct manipulation is immediate
            if (dragging == static_cast<int>(i))
                item.shown_value = static_cast<float>(item.value);
            else
                approach(item.shown_value, static_cast<float>(item.value), 0.05f);
        }

        approach(backlight_thumb, backlight_drag ? 5.f : hover.target == Target::ScreenBacklight ? 7.f : 6.f);
        approach(toggle_pos, hdr_state == hdrctl::State::On ? 1.f : 0.f, 0.002f);
        float knob_target = 12.f;
        if (pressed.target == Target::Toggle)
            knob_target = 14.f;
        else if (hover.target == Target::Toggle && hdr_state != hdrctl::State::Unavailable && !hdr_switching)
            knob_target = 14.f;
        approach(toggle_knob, knob_target);
        approach(night_pos, night_on ? 1.f : 0.f, 0.002f);
        float night_knob_target = 12.f;
        if (pressed.target == Target::NightLight || (hover.target == Target::NightLight && night_supported))
            night_knob_target = 14.f;
        approach(night_knob, night_knob_target);
        approach(lighting_pos, lighting_on ? 1.f : 0.f, 0.002f);
        approach(lighting_knob, pressed.target == Target::LightingSwitch || hover.target == Target::LightingSwitch ? 14.f : 12.f);
        approach(link_pos, LinkShownOn() ? 1.f : 0.f, 0.002f);
        bool link_hot = Enabled({ Target::LinkDisplays, -1 })
            && (pressed.target == Target::LinkDisplays || hover.target == Target::LinkDisplays);
        approach(link_knob, link_hot ? 14.f : 12.f);
        approach(monitors_pos, monitors_on ? 1.f : 0.f, 0.002f);
        approach(monitors_knob, pressed.target == Target::Monitors || (hover.target == Target::Monitors && !monitors_switching) ? 14.f : 12.f);
        approach(settings_hover, hover.target == Target::Settings ? 1.f : 0.f);

        if (sliding) {
            float t = std::chrono::duration<float>(now - slide_start) / std::chrono::duration<float>(slide_duration);
            float e = EaseOutQuart(t);
            int x = static_cast<int>(std::lround(slide_from.x + (slide_to.x - slide_from.x) * e));
            int y = static_cast<int>(std::lround(slide_from.y + (slide_to.y - slide_from.y) * e));
            SetWindowPos(hwnd(), nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            if (t >= 1.f)
                sliding = false;
            else
                active = true;
        }
        return active;
    }

    void StartAnimation()
    {
        if (timer_running || !hwnd())
            return;
        last_frame = steady_clock::now();
        timer_running = true;
        SetTimer(hwnd(), TIMER_ANIMATE, 10, nullptr);
    }

    void OnTimer()
    {
        bool active = UpdateAnimations();
        Invalidate();
        if (!active) {
            KillTimer(hwnd(), TIMER_ANIMATE);
            timer_running = false;
        }
    }

    void Invalidate()
    {
        if (hwnd())
            InvalidateRect(hwnd(), nullptr, FALSE);
    }

    //-----------------------------------------------------------------------
    // Rendering

    void SetColor(const D2D1_COLOR_F& c) { brush->SetColor(&c); }

    void DrawTextIn(const std::wstring& text, IDWriteTextFormat* fmt, const D2D1_RECT_F& rect, const D2D1_COLOR_F& color)
    {
        MakeUiContext().Text(text, fmt, rect, color);
    }

    float MeasureText(const std::wstring& text, IDWriteTextFormat* fmt, float max_width)
    {
        if (!fmt || text.empty() || !dwrite_factory)
            return 0.f;
        IDWriteTextLayout* layout = nullptr;
        if (FAILED(dwrite_factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt, max_width,
                                                    100.f, &layout)))
            return 0.f;
        DWRITE_TEXT_METRICS metrics = {};
        layout->GetMetrics(&metrics);
        layout->Release();
        return metrics.widthIncludingTrailingWhitespace;
    }

    /// A display's note wrapped to its card, for one too long for a line (null: no text drawing)
    IDWriteTextLayout* NoteLayout(const std::wstring& text)
    {
        IDWriteTextLayout* layout = nullptr;
        if (!fmt_caption || !dwrite_factory
            || FAILED(dwrite_factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt_caption,
                                                       flyout_width - 2 * pad_x, 200.f, &layout)))
            return nullptr;
        layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        return layout;
    }

    /// The height a display's note takes: a caption line's, or that of its lines
    float NoteHeight(const std::wstring& text)
    {
        if (MeasureText(text, fmt_caption, 2000.f) + 1.f <= flyout_width - 2 * pad_x)
            return caption_height;
        IDWriteTextLayout* layout = NoteLayout(text);
        if (!layout)
            return caption_height;
        DWRITE_TEXT_METRICS m = {};
        layout->GetMetrics(&m);
        layout->Release();
        return std::max(caption_height, std::ceil(m.height));
    }

    void DrawFocusRect(const D2D1_RECT_F& rect, float radius)
    {
        SetColor(colors.focus);
        auto rr = D2D1::RoundedRect(D2D1::RectF(rect.left - 3, rect.top - 3, rect.right + 3, rect.bottom + 3),
                                    radius + 3, radius + 3);
        render_target->DrawRoundedRectangle(&rr, brush, 2.f, nullptr);
    }

    /// The color of a tag: a little lighter than the page in the dark theme, a little darker
    /// in the light one (there is nothing lighter than its near-white)
    D2D1_COLOR_F TagFill() const
    {
        if (high_contrast)
            return colors.background;
        return dark ? RGBColor(0xFFFFFF, 0.10f) : RGBColor(0x000000, 0.06f);
    }

    /// A small pill with a few words in it ("HDR On")
    void DrawTag(const std::wstring& text, const D2D1_RECT_F& r)
    {
        float radius = (r.bottom - r.top) / 2;
        auto rr = D2D1::RoundedRect(r, radius, radius);
        SetColor(TagFill());
        render_target->FillRoundedRectangle(&rr, brush);
        if (high_contrast) {
            SetColor(colors.border);
            render_target->DrawRoundedRectangle(&rr, brush, 1.f, nullptr);
        }
        DrawTextIn(text, fmt_tag, r, colors.text_secondary);
    }

    float TagWidth(const std::wstring& text) { return MeasureText(text, fmt_tag, flyout_width) + 14.f; }

    /// A tag's text, shortened with an ellipsis where the whole would be wider than max_w; the
    /// names give way, the HDR state at its end stays ("Primary, AW27… – HDR On")
    std::wstring FitTag(const std::wstring& text, float max_w)
    {
        if (TagWidth(text) <= max_w)
            return text;
        size_t dash = text.rfind(L" – ");
        std::wstring suffix = dash == std::wstring::npos ? L"" : text.substr(dash);
        std::wstring cut = text.substr(0, dash == std::wstring::npos ? text.size() : dash);
        while (!cut.empty()) {
            cut.pop_back();
            while (!cut.empty() && (cut.back() == L' ' || cut.back() == L','))
                cut.pop_back();
            if (TagWidth(cut + L"…" + suffix) <= max_w)
                break;
        }
        return cut + L"…" + suffix;
    }

    void DrawItem(size_t index)
    {
        auto& item = items[index];
        const auto& c = colors;

        // The display's header line: icon, name and its HDR tag; at the right its role, quietly
        if (item.first) {
            const auto& h = item.header;
            float hy = (h.top + h.bottom) / 2;
            auto icon_rect = D2D1::RectF(h.left, h.top, h.left + 20.f, h.bottom);
            const wchar_t* glyph = item.all ? glyph_all_displays : (item.internal ? glyph_laptop : glyph_monitor);
            DrawTextIn(glyph, fmt_icon_small, icon_rect, c.text_secondary);
            float role_w = item.role.empty() ? 0.f : MeasureText(item.role, fmt_caption, flyout_width) + 1.f;
            DrawTextIn(item.role, fmt_caption, D2D1::RectF(h.right - role_w, h.top, h.right, h.bottom), c.text_secondary);
            float tag_w = item.tag.empty() ? 0.f : TagWidth(item.tag);
            float name_left = h.left + 26.f;
            float name_max = h.right - (role_w > 0 ? role_w + 12.f : 0.f) - (tag_w > 0 ? tag_w + 8.f : 0.f);
            float name_w = std::min(MeasureText(item.name, fmt_heading, flyout_width) + 1.f, std::max(0.f, name_max - name_left));
            DrawTextIn(item.name, fmt_heading, D2D1::RectF(name_left, h.top, name_left + name_w, h.bottom), c.text);
            if (tag_w > 0) {
                float tag_left = name_left + name_w + 8.f;
                DrawTag(item.tag, D2D1::RectF(tag_left, hy - tag_height / 2, tag_left + tag_w, hy + tag_height / 2));
            }
        }

        // A display with no slider that works now: why, in the caption's words and color
        const auto& cap = item.caption;
        if (item.note) {
            if (item.note_line > caption_height) {
                if (IDWriteTextLayout* lines = NoteLayout(item.note_text)) {
                    SetColor(c.text_secondary);
                    render_target->DrawTextLayout(D2D1::Point2F(cap.left, cap.top), lines, brush);
                    lines->Release();
                }
                return;
            }
            float w = std::min(MeasureText(item.note_text, fmt_caption, flyout_width) + 1.f, cap.right - cap.left);
            DrawTextIn(item.note_text, fmt_caption, D2D1::RectF(cap.left, cap.top, cap.left + w, cap.bottom), c.text_secondary);
            return;
        }

        /* The slider's caption line: what it sets; linked with mixed HDR states, the displays it
         * moves in a tag beside it (shortened to the room there is); SDR content's nits */
        float label_w = MeasureText(LabelFor(item), fmt_caption, flyout_width) + 1.f;
        DrawTextIn(LabelFor(item), fmt_caption, D2D1::RectF(cap.left, cap.top, cap.left + label_w, cap.bottom), c.text_secondary);
        float note_left = cap.left + label_w + 8.f;
        if (!item.displays.empty()) {
            std::wstring note = NoteFor(item);
            float note_w = note.empty() ? 0.f : MeasureText(note, fmt_caption, flyout_width) + 1.f + 8.f;
            std::wstring text = FitTag(item.displays, cap.right - note_w - note_left);
            float tag_w = TagWidth(text);
            float cy = (cap.top + cap.bottom) / 2;
            DrawTag(text, D2D1::RectF(note_left, cy - slider_tag_height / 2, note_left + tag_w, cy + slider_tag_height / 2));
            note_left += tag_w + 8.f;
        }
        DrawTextIn(NoteFor(item), fmt_caption, D2D1::RectF(note_left, cap.top, cap.right, cap.bottom), c.text_secondary);

        // Slider row
        auto sun_rect = D2D1::RectF(item.row.left, item.row.top, item.row.left + 20.f, item.row.bottom);
        DrawTextIn(glyph_brightness, fmt_icon, sun_rect, item.enabled ? c.text : c.text_disabled);

        float cy = (item.row.top + item.row.bottom) / 2;
        float fraction = std::clamp(item.shown_value / 100.f, 0.f, 1.f);
        if (!item.has_value)
            fraction = 0.f;
        float thumb_x = item.rail_x0 + (item.rail_x1 - item.rail_x0) * fraction;

        // Rail (full width, then filled part)
        auto rail = D2D1::RoundedRect(D2D1::RectF(item.rail_x0 - thumb_outer_radius + 2.f, cy - rail_height / 2,
                                                  item.rail_x1 + thumb_outer_radius - 2.f, cy + rail_height / 2),
                                      rail_height / 2, rail_height / 2);
        SetColor(item.enabled ? c.rail : WithAlpha(c.text_disabled, 0.5f));
        render_target->FillRoundedRectangle(&rail, brush);
        if (item.has_value) {
            auto filled = rail;
            filled.rect.right = thumb_x;
            if (filled.rect.right > filled.rect.left) {
                SetColor(item.enabled ? c.accent : c.text_disabled);
                render_target->FillRoundedRectangle(&filled, brush);
            }
        }

        // Thumb
        if (item.has_value || !item.enabled)
            MakeUiContext().SliderThumb(thumb_x, cy, item.thumb_radius, item.enabled);

        // Value
        auto value_rect = D2D1::RectF(item.row.right - 36.f, item.row.top, item.row.right, item.row.bottom);
        std::wstring value_text = item.has_value ? std::to_wstring(item.value) : L"–";
        DrawTextIn(value_text, fmt_value, value_rect, item.enabled ? c.text : c.text_disabled);

        if (show_focus) {
            auto ft = FocusTarget();
            if (ft.target == Target::Slider && ft.index == static_cast<int>(index))
                DrawFocusRect(D2D1::RectF(item.rail_x0 - thumb_outer_radius, cy - thumb_outer_radius - 4.f,
                                          item.rail_x1 + thumb_outer_radius, cy + thumb_outer_radius + 4.f),
                              6.f);
        }
    }

    void DrawFooter()
    {
        const auto& c = colors;
        auto footer = D2D1::RectF(0, footer_top, flyout_width, height + 1.f);
        SetColor(c.footer);
        render_target->FillRectangle(&footer, brush);
        SetColor(c.separator);
        auto line = D2D1::RectF(0, footer_top, flyout_width, footer_top + 1.f / Scale());
        render_target->FillRectangle(&line, brush);

        // The switches, each with its name above it (what HDR is doing is in its tooltip)
        auto cell = [&](const D2D1_RECT_F& r, const D2D1_RECT_F& toggle, const std::wstring& name, float pos, float knob,
                        bool enabled, Target self) {
            auto name_rect = D2D1::RectF(r.left, toggle.top - 4.f - cell_caption_height, r.right, toggle.top - 4.f);
            DrawTextIn(name, fmt_small, name_rect, enabled ? c.text_secondary : c.text_disabled);
            DrawSwitch(toggle, pos, knob, enabled, self);
        };
        if (HdrSwitchShown())
            cell(hdr_cell, toggle_rect, ui_text::Get(TXT_HDR_LABEL), toggle_pos, toggle_knob, Enabled({ Target::Toggle, -1 }),
                 Target::Toggle);
        if (night_supported)
            cell(night_cell, night_toggle_rect, ui_text::Get(TXT_NIGHT_LIGHT), night_pos, night_knob, true, Target::NightLight);
        if (LightingSwitchShown())
            cell(lighting_cell, lighting_toggle_rect, ui_text::Get(TXT_LIGHTING), lighting_pos, lighting_knob, true,
                 Target::LightingSwitch);

        // Windows' display settings
        {
            HitResult self { Target::DisplaySettings, -1 };
            UiContext ui = MakeUiContext();
            ui.ButtonBack(display_settings_rect, hover == self, pressed == self);
            D2D1_COLOR_F ink = pressed == self ? c.text_secondary : c.text;
            DrawTextIn(glyph_display_settings, fmt_icon, display_settings_rect, ink);
            DrawWindowsLogo(display_settings_rect, ink);
        }

        // Settings button
        if (settings_hover > 0.001f || pressed.target == Target::Settings) {
            auto bg = D2D1::RoundedRect(settings_rect, 4.f, 4.f);
            SetColor(pressed.target == Target::Settings ? c.pressed_fill : WithAlpha(c.hover_fill, settings_hover));
            render_target->FillRoundedRectangle(&bg, brush);
        }
        DrawTextIn(glyph_settings, fmt_icon, settings_rect,
                   pressed.target == Target::Settings ? c.text_secondary : c.text);

        if (show_focus) {
            auto ft = FocusTarget();
            if (ft.target == Target::Toggle)
                DrawFocusRect(toggle_rect, toggle_height / 2);
            else if (ft.target == Target::NightLight)
                DrawFocusRect(night_toggle_rect, toggle_height / 2);
            else if (ft.target == Target::LightingSwitch)
                DrawFocusRect(lighting_toggle_rect, toggle_height / 2);
            else if (ft.target == Target::DisplaySettings)
                DrawFocusRect(display_settings_rect, 4.f);
            else if (ft.target == Target::Settings)
                DrawFocusRect(settings_rect, 4.f);
        }
    }

    /* A small Windows logo, four panes, in the screen of the monitor glyph of a button centred in
     * `r` (fmt_icon's 16 px TVMonitor): the button opens Windows' own settings. The glyph's
     * screen sits a little above its centre; the logo is snapped to whole pixels so its gaps stay
     * sharp at every scale. */
    void DrawWindowsLogo(const D2D1_RECT_F& r, const D2D1_COLOR_F& ink)
    {
        float s = Scale();
        auto snap = [s](float v) { return std::round(v * s) / s; };
        float pane = std::max(2.f, std::round(2.5f * s)) / s;  // each of the four squares
        float gap = std::max(1.f, std::round(0.75f * s)) / s;
        float size = 2 * pane + gap;
        float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2 - 1.5f;
        float x0 = snap(cx - size / 2), y0 = snap(cy - size / 2);
        SetColor(ink);
        for (int row = 0; row < 2; row++)
            for (int col = 0; col < 2; col++) {
                float x = x0 + col * (pane + gap), y = y0 + row * (pane + gap);
                auto sq = D2D1::RectF(x, y, x + pane, y + pane);
                render_target->FillRectangle(&sq, brush);
            }
    }

    /// A toggle switch (UiContext::Toggle); pos animates 0 (off) to 1 (on), knob is its size. The
    /// knob stretches while pressed, like WinUI's.
    void DrawSwitch(const D2D1_RECT_F& tr, float pos, float knob_d, bool enabled, Target self)
    {
        UiContext ui = MakeUiContext();
        ui.Toggle(tr, pos, enabled, hover.target == self && enabled, knob_d, pressed.target == self ? 3.f : 0.f);
    }

    /// Link displays shows on while linked, and while the displays are linked because they don't fit
    bool LinkShownOn() const { return linked || forced_linked; }

    /// The Display page's last row: Link displays and its switch, Redetect at the right
    void DrawLinkRow()
    {
        const auto& c = colors;
        if (monitors_shown) {
            const bool enabled = Enabled({ Target::Monitors, -1 });
            DrawTextIn(T(L"Monitors"), fmt_message, D2D1::RectF(monitors_row.left, monitors_row.top, monitors_toggle_rect.left - 4.f, monitors_row.bottom), // lang: beside a switch: the PC's screens on or off; max 24
                       enabled ? c.text : c.text_disabled);
            DrawSwitch(monitors_toggle_rect, monitors_pos, monitors_knob, enabled, Target::Monitors);
            if (monitors_out_of_reach)
                DrawTextIn(T(L"Off at their own buttons"), fmt_message, // lang: beside the greyed switch "Monitors": why it can't turn them on; max 34
                           D2D1::RectF(monitors_toggle_rect.right + 12.f, monitors_row.top, monitors_row.right, monitors_row.bottom), c.text_secondary);
            if (show_focus && FocusTarget() == HitResult { Target::Monitors, -1 })
                DrawFocusRect(monitors_toggle_rect, toggle_height / 2);
        }
        if (LinkShown()) {
            bool enabled = Enabled({ Target::LinkDisplays, -1 });
            auto label_rect = D2D1::RectF(link_row.left, link_row.top, link_toggle_rect.left - 4.f, link_row.bottom);
            DrawTextIn(ui_text::Get(TXT_LINK_DISPLAYS), fmt_message, label_rect, enabled ? c.text : c.text_disabled);
            DrawSwitch(link_toggle_rect, link_pos, link_knob, enabled, Target::LinkDisplays);
            if (show_focus && FocusTarget() == HitResult { Target::LinkDisplays, -1 })
                DrawFocusRect(link_toggle_rect, toggle_height / 2);
        }
        DrawButton(redetect_rect, ui_text::Get(TXT_REDETECT), { Target::Redetect, -1 });
    }

    /// A Windows 11 style push button; its text in fmt_small
    void DrawButton(const D2D1_RECT_F& r, const std::wstring& text, HitResult self)
    {
        const auto& c = colors;
        bool enabled = Enabled(self);
        bool hot = enabled && hover == self, down = enabled && pressed == self;
        MakeUiContext().Button(r, hot, down, enabled);
        DrawTextIn(text, fmt_small, D2D1::RectF(r.left + 4.f, r.top, r.right - 4.f, r.bottom), !enabled ? c.text_disabled : down ? c.text_secondary : c.text);
        if (show_focus && FocusTarget() == self)
            DrawFocusRect(r, 4.f);
    }

    /// The Screen tab
    void DrawScreenTab()
    {
        const auto& c = colors;
        MakeUiContext().Card(screen_card);
        auto icon_rect = D2D1::RectF(screen_header.left, screen_header.top, screen_header.left + 20.f, screen_header.bottom);
        DrawTextIn(glyph_monitor, fmt_icon_small, icon_rect, c.text_secondary);
        /* Off USB: what it is set to show, and the line under the header saying where it is
         * (with its hub running, the LCD dropped off it, and Reconnect is what brings it back) */
        // lang: a switch: what the small USB screen in the PC shows; max 14
        const wchar_t* modes[3] = { TC(L"screen", L"Off"), T(L"Picture"), T(L"Stats") };
        std::wstring status = screen_on_usb ? screen_status : modes[std::clamp(screen_mode, 0, 2)];
        // A long picture name ends in an ellipsis before it reaches the title
        float caption_width = MeasureText(status, fmt_caption, flyout_width);
        float room = screen_header.right - screen_header.left - 26.f - MeasureText(screen_title, fmt_heading, flyout_width) - 11.f;
        caption_width = std::max(0.f, std::min(caption_width, room));
        auto caption_rect = D2D1::RectF(screen_header.right - caption_width - 1.f, screen_header.top, screen_header.right,
                                        screen_header.bottom);
        DrawTextIn(status, fmt_status, caption_rect, c.text_secondary);
        if (!screen_on_usb) {
            const std::wstring note = ScreenNote();
            IDWriteTextLayout* lines = screen_note.bottom - screen_note.top > caption_height ? NoteLayout(note) : nullptr;
            if (lines) {
                SetColor(c.text_secondary);
                render_target->DrawTextLayout(D2D1::Point2F(screen_note.left, screen_note.top), lines, brush);
                lines->Release();
            } else {
                float w = std::min(MeasureText(note, fmt_caption, flyout_width) + 1.f, screen_note.right - screen_note.left);
                DrawTextIn(note, fmt_caption, D2D1::RectF(screen_note.left, screen_note.top, screen_note.left + w, screen_note.bottom),
                           c.text_secondary);
            }
        }
        auto name_rect = D2D1::RectF(screen_header.left + 26.f, screen_header.top, caption_rect.left - 10.f, screen_header.bottom);
        DrawTextIn(screen_title, fmt_heading, name_rect, c.text);

        // Off / Picture / Stats as a segmented switch, like the tabs
        UiContext ui = MakeUiContext();
        auto track = D2D1::RectF(screen_mode_rects[0].left, screen_mode_rects[0].top, screen_mode_rects[2].right,
                                 screen_mode_rects[2].bottom);
        ui.Well(track);
        for (int i = 0; i < 3; i++) {
            HitResult self { Target::ScreenMode, i };
            auto r = D2D1::RectF(screen_mode_rects[i].left + 2.f, screen_mode_rects[i].top + 2.f, screen_mode_rects[i].right - 2.f,
                                 screen_mode_rects[i].bottom - 2.f);
            ui.Segment(r, screen_mode == i, hover == self);
            DrawTextIn(modes[i], fmt_small, r, screen_mode == i ? c.text : c.text_secondary);
            if (show_focus && FocusTarget() == self)
                DrawFocusRect(r, 5.f);
        }
        DrawButton(screen_picture_rect, T(L"Picture…"), { Target::ScreenPicture, -1 }); // lang: a button: chooses the picture; max 16
        DrawButton(screen_background_rect, T(L"Background…"), { Target::ScreenBackground, -1 }); // lang: a button: what is behind the stats; max 16
        DrawButton(screen_stats_rect, T(L"Stats page…"), { Target::ScreenStats, -1 }); // lang: a button: what the stats page shows; max 16

        // Rotation: its name between two arrows
        DrawRowLabel(T(L"Rotation"), screen_rotation_row, screen_rotation_rects[0].left - 6.f); // lang: which way up the picture is; max 18
        for (int i = 0; i < 3; i++) {
            HitResult self { Target::ScreenRotation, i - 1 };
            ui.ButtonBack(screen_rotation_rects[i], hover == self, pressed == self);
        }
        DrawTextIn(L"", fmt_icon_small, screen_rotation_rects[0], c.text_secondary);
        DrawTextIn(L"", fmt_icon_small, screen_rotation_rects[2], c.text_secondary);
        DrawTextIn(T(screen::RotationName(screen::Rotation(screen_rotation))), fmt_small, screen_rotation_rects[1], c.text);
        if (show_focus && FocusTarget() == HitResult { Target::ScreenRotation, 0 })
            DrawFocusRect(screen_rotation_rects[1], 4.f);

        // Backlight: a slider and its value, like a display's brightness
        DrawRowLabel(T(L"Backlight"), screen_backlight_row, backlight_x0 - thumb_outer_radius - 6.f); // lang: the small screen's brightness; max 18
        float cy = (screen_backlight_row.top + screen_backlight_row.bottom) / 2;
        ui.Slider(backlight_x0, backlight_x1, cy, screen_backlight / 100.f, true, backlight_thumb);
        auto value_rect = D2D1::RectF(screen_backlight_row.right - 36.f, screen_backlight_row.top, screen_backlight_row.right,
                                      screen_backlight_row.bottom);
        DrawTextIn(std::to_wstring(screen_backlight), fmt_value, value_rect, c.text);
        if (show_focus && FocusTarget() == HitResult { Target::ScreenBacklight, -1 })
            DrawFocusRect(D2D1::RectF(backlight_x0 - thumb_outer_radius, cy - thumb_outer_radius - 4.f,
                                      backlight_x1 + thumb_outer_radius, cy + thumb_outer_radius + 4.f),
                          6.f);

        // Reconnect: what to press when the picture has frozen
        DrawRowLabel(T(L"Frozen or missing?"), screen_reconnect_row, screen_reconnect_rect.left - 6.f); // lang: the picture on the small screen: then "Reconnect" helps
        DrawButton(screen_reconnect_rect, screen_reconnecting ? T(L"Reconnecting…") : T(L"Reconnect"), { Target::ScreenReconnect, -1 }); // lang: a button; max 22
    }

    /// A row's name at its left, in the caption's size (fmt_caption is right aligned: measured and placed)
    void DrawRowLabel(const std::wstring& text, const D2D1_RECT_F& row, float right)
    {
        float w = std::min(MeasureText(text, fmt_caption, flyout_width) + 1.f, right - row.left);
        DrawTextIn(text, fmt_caption, D2D1::RectF(row.left, row.top, row.left + w, row.bottom), colors.text_secondary);
    }

    void Draw()
    {
        render_target->SetTransform(D2D1::Matrix3x2F::Identity());
        cut_texts.clear();
        if (colors.fill_background)
            render_target->Clear(&colors.background);
        else {
            D2D1_COLOR_F transparent = D2D1::ColorF(0, 0, 0, 0);
            render_target->Clear(&transparent);
        }

        DrawTabs();
        if (ScreenTabShown()) {
            DrawScreenTab();
        } else if (FlyoutPage* page = CurrentPage()) {
            DrawPage(page);
            if (OpenRgbRowShown())
                DrawButton(openrgb_rect, OpenRgbButtonText(), { Target::OpenRGB, -1 });
        } else if (kind == Kind::Main) {
            if (items.empty())
                DrawTextIn(ui_text::Get(ready ? TXT_NO_DISPLAYS : TXT_DETECTING), fmt_message, message_rect, colors.text_secondary);
            {
                UiContext ui = MakeUiContext();
                for (const auto& item : items)
                    if (item.first && item.card.bottom > item.card.top)
                        ui.Card(item.card);
            }
            for (size_t i = 0; i < items.size(); i++)
                DrawItem(i);
            DrawLinkRow();
        }
        if (HasBottomBar())
            DrawFooter();

        if (!is_win11 && colors.fill_background) {
            // Windows 10: no DWM border on popups, draw one
            SetColor(colors.border);
            float px = 1.f / Scale();
            auto border = D2D1::RectF(px / 2, px / 2, flyout_width - px / 2, height - px / 2);
            render_target->DrawRectangle(&border, brush, px, nullptr);
        }
    }

    /// `again`: the second try, after the target was lost (see the end)
    void Render(bool again = false)
    {
        CreateDeviceResources();
        if (!render_target || !brush)
            return;

        render_target->BeginDraw();
        Draw();
        HRESULT hr = render_target->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            DiscardDeviceResources();
            // Made again and drawn at once, so the flyout is not left blank; once only, so a
            // device that stays lost cannot keep it drawing
            if (!again)
                Render(true);
        }
    }

    /// Draws into a new bitmap of w x h pixels at the preview's DPI (testing/screenshots); null
    /// when it fails
    IWICBitmap* DrawToBitmap(IWICImagingFactory* wic, UINT w, UINT h, UINT preview_dpi, const std::function<void()>& draw)
    {
        IWICBitmap* bitmap = nullptr;
        if (FAILED(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap)))
            return nullptr;
        bool success = false;
        ID2D1RenderTarget* wic_target = nullptr;
        ID2D1SolidColorBrush* wic_brush = nullptr;
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                                  D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                                  static_cast<float>(preview_dpi), static_cast<float>(preview_dpi));
        if (SUCCEEDED(d2d_factory->CreateWicBitmapRenderTarget(bitmap, &props, &wic_target))) {
            wic_target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            D2D1_COLOR_F black = D2D1::ColorF(0, 0, 0, 1);
            wic_target->CreateSolidColorBrush(&black, nullptr, &wic_brush);
            auto* saved_target = render_target;
            auto* saved_brush = brush;
            render_target = wic_target;
            brush = wic_brush;
            wic_target->BeginDraw();
            draw();
            success = SUCCEEDED(wic_target->EndDraw());
            render_target = saved_target;
            brush = saved_brush;
            DiscardPageResources();
        }
        SafeRelease(wic_brush);
        SafeRelease(wic_target);
        if (!success)
            SafeRelease(bitmap);
        return bitmap;
    }

    static bool SavePng(IWICImagingFactory* wic, IWICBitmap* bitmap, const wchar_t* path)
    {
        bool success = false;
        IWICStream* stream = nullptr;
        IWICBitmapEncoder* encoder = nullptr;
        IWICBitmapFrameEncode* frame = nullptr;
        if (SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path, GENERIC_WRITE))
            && SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))
            && SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache))
            && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr))
            && SUCCEEDED(frame->WriteSource(bitmap, nullptr)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit()))
            success = true;
        SafeRelease(frame);
        SafeRelease(encoder);
        SafeRelease(stream);
        return success;
    }

    /* Design previews of the menus. Windows draws its menus itself and a diagnostic run puts
     * nothing on screen, so a preview draws the menu's own items (read from the HMENU: text,
     * ticks, greyed items, separators, submenus) the way Windows 11 lays a menu out. */
    struct MenuRow
    {
        std::wstring text;
        bool separator = false, checked = false, disabled = false;
        HMENU sub = nullptr;
        HBITMAP picture = nullptr; ///< in the tick's column (a 32-bit section, premultiplied)
    };
    static constexpr float menu_pad = 4.f;       // above the first row and below the last
    static constexpr float menu_row = 30.f;
    static constexpr float menu_separator = 9.f;
    static constexpr float menu_text_left = 40.f; // the tick's column before it
    static constexpr float menu_text_right = 48.f; // room for a submenu's arrow after it

    static std::vector<MenuRow> ReadMenu(HMENU menu)
    {
        std::vector<MenuRow> rows;
        for (int i = 0, n = GetMenuItemCount(menu); i < n; i++) {
            wchar_t text[256] = {};
            MENUITEMINFOW info {};
            info.cbSize = sizeof(info);
            info.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_STRING | MIIM_SUBMENU | MIIM_BITMAP;
            info.dwTypeData = text;
            info.cch = UINT(std::size(text));
            if (!GetMenuItemInfoW(menu, UINT(i), TRUE, &info))
                continue;
            MenuRow row;
            row.picture = info.hbmpItem;
            row.separator = (info.fType & MFT_SEPARATOR) != 0;
            row.checked = (info.fState & MFS_CHECKED) != 0;
            row.disabled = (info.fState & MFS_DISABLED) != 0;
            row.sub = info.hSubMenu;
            // The mnemonics' ampersands go (Windows underlines them only for the keyboard)
            for (const wchar_t* p = text; *p && *p != L'\t'; p++) {
                if (*p == L'&' && p[1] != L'&')
                    continue;
                row.text += *p;
                if (*p == L'&')
                    p++;
            }
            rows.push_back(std::move(row));
        }
        return rows;
    }

    D2D1_SIZE_F MenuSize(const std::vector<MenuRow>& rows)
    {
        float w = 0.f, h = 2 * menu_pad;
        for (const auto& row : rows) {
            h += row.separator ? menu_separator : menu_row;
            if (!row.separator)
                w = std::max(w, MeasureText(row.text, fmt_menu, 1000.f));
        }
        return D2D1::SizeF(std::ceil(menu_text_left + w + menu_text_right), h);
    }

    /// The top of each row of a menu drawn at y
    static std::vector<float> MenuRowTops(const std::vector<MenuRow>& rows, float y)
    {
        std::vector<float> tops;
        y += menu_pad;
        for (const auto& row : rows) {
            tops.push_back(y);
            y += row.separator ? menu_separator : menu_row;
        }
        return tops;
    }

    /// A menu as Windows 11 draws it, at x, y; `highlight`: the row under the pointer (-1: none)
    void DrawMenu(const std::vector<MenuRow>& rows, float x, float y, D2D1_SIZE_F size, int highlight)
    {
        D2D1_COLOR_F back = dark ? RGBColor(0x2C2C2C) : RGBColor(0xF9F9F9);
        D2D1_COLOR_F edge = dark ? RGBColor(0x454545) : RGBColor(0xE0E0E0);
        D2D1_COLOR_F text = dark ? RGBColor(0xFFFFFF) : RGBColor(0x000000, 0.896f);
        D2D1_COLOR_F grey = dark ? RGBColor(0xFFFFFF, 0.363f) : RGBColor(0x000000, 0.361f);
        D2D1_COLOR_F line = dark ? RGBColor(0xFFFFFF, 0.10f) : RGBColor(0x000000, 0.08f);
        D2D1_COLOR_F hot = dark ? RGBColor(0xFFFFFF, 0.084f) : RGBColor(0x000000, 0.05f);
        auto box = D2D1::RectF(x, y, x + size.width, y + size.height);
        // A soft shadow under it
        for (int i = 1; i <= 6; i++) {
            float g = float(i) * 1.5f;
            SetColor(RGBColor(0x000000, dark ? 0.05f : 0.025f));
            auto rr = D2D1::RoundedRect(D2D1::RectF(box.left - g + 2.f, box.top - g + 4.f, box.right + g - 2.f, box.bottom + g + 4.f),
                                        8.f + g, 8.f + g);
            render_target->FillRoundedRectangle(&rr, brush);
        }
        auto rr = D2D1::RoundedRect(box, 8.f, 8.f);
        SetColor(back);
        render_target->FillRoundedRectangle(&rr, brush);
        auto border = D2D1::RoundedRect(D2D1::RectF(box.left + 0.5f, box.top + 0.5f, box.right - 0.5f, box.bottom - 0.5f), 7.5f, 7.5f);
        SetColor(edge);
        render_target->DrawRoundedRectangle(&border, brush, 1.f, nullptr);

        auto tops = MenuRowTops(rows, y);
        for (size_t i = 0; i < rows.size(); i++) {
            const auto& row = rows[i];
            float top = tops[i];
            if (row.separator) {
                float cy = top + menu_separator / 2;
                SetColor(line);
                auto r = D2D1::RectF(x + 1.f, cy - 0.5f, x + size.width - 1.f, cy + 0.5f);
                render_target->FillRectangle(&r, brush);
                continue;
            }
            auto r = D2D1::RectF(x + 4.f, top + 1.f, x + size.width - 4.f, top + menu_row - 1.f);
            if (int(i) == highlight) {
                auto hr = D2D1::RoundedRect(r, 4.f, 4.f);
                SetColor(hot);
                render_target->FillRoundedRectangle(&hr, brush);
            }
            D2D1_COLOR_F ink = row.disabled ? grey : text;
            if (row.checked)
                DrawTextIn(L"", fmt_menu_icon, D2D1::RectF(x + 8.f, top, x + menu_text_left - 8.f, top + menu_row), ink);
            if (DIBSECTION dib {}; row.picture && GetObjectW(row.picture, sizeof(dib), &dib) == sizeof(dib) && dib.dsBm.bmBits) {
                ID2D1Bitmap* b = nullptr;
                auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                if (SUCCEEDED(render_target->CreateBitmap(D2D1::SizeU(UINT32(dib.dsBm.bmWidth), UINT32(dib.dsBm.bmHeight)), dib.dsBm.bmBits,
                                                          UINT32(dib.dsBm.bmWidthBytes), &props, &b))) {
                    auto at = D2D1::RectF(x + 12.f, top + menu_row / 2 - 8.f, x + 28.f, top + menu_row / 2 + 8.f);
                    render_target->DrawBitmap(b, &at, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
                    b->Release();
                }
            }
            DrawTextIn(row.text, fmt_menu, D2D1::RectF(x + menu_text_left, top, x + size.width - menu_text_right + 8.f, top + menu_row),
                       ink);
            if (row.sub)
                DrawTextIn(L"", fmt_menu_icon, D2D1::RectF(x + size.width - 30.f, top, x + size.width - 10.f, top + menu_row), ink);
        }
    }

    /// The color behind a preview's menu: something like a desktop, darker or lighter than the menu
    D2D1_COLOR_F PreviewBackdrop() const { return dark ? RGBColor(0x101820) : RGBColor(0xC9D3DD); }

    /// Render to an image file (for testing/screenshots). With `menu`: that menu open from the
    /// settings button, as Windows places it (its bottom right at the button's top right), the
    /// button pressed, and the picture grown upwards to hold it.
    bool RenderToFile(const wchar_t* path, UINT preview_dpi, HMENU menu = nullptr)
    {
        if (!MakeFactory())
            return false;
        IWICImagingFactory* wic = nullptr;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                                    reinterpret_cast<void**>(&wic))))
            return false;

        SetDpi(preview_dpi);
        Layout();
        float scale = Scale();
        UINT w = static_cast<UINT>(std::ceil(flyout_width * scale));
        UINT h = static_cast<UINT>(std::ceil(height * scale));
        if (menu)
            pressed = { Target::Settings, -1 };
        IWICBitmap* picture = DrawToBitmap(wic, w, h, preview_dpi, [this] { Draw(); });
        pressed = {};
        if (menu && picture) {
            auto rows = ReadMenu(menu);
            auto size = MenuSize(rows);
            constexpr float margin = 16.f;
            float mx = settings_rect.right - size.width, my = settings_rect.top - size.height;
            // The flyout moves right and down by whole pixels to make room
            float ox = std::ceil(std::max(0.f, margin - mx) * scale) / scale;
            float oy = std::ceil(std::max(0.f, margin - my) * scale) / scale;
            UINT cw = w + UINT(std::lround(ox * scale)), ch = h + UINT(std::lround(oy * scale));
            IWICBitmap* flyout_picture = picture;
            picture = DrawToBitmap(wic, cw, ch, preview_dpi, [&] {
                D2D1_COLOR_F backdrop = PreviewBackdrop();
                render_target->Clear(&backdrop);
                ID2D1Bitmap* b = nullptr;
                auto bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                                 float(preview_dpi), float(preview_dpi));
                if (SUCCEEDED(render_target->CreateBitmapFromWicBitmap(flyout_picture, &bp, &b))) {
                    auto dest = D2D1::RectF(ox, oy, ox + w / scale, oy + h / scale);
                    render_target->DrawBitmap(b, &dest, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, nullptr);
                    b->Release();
                }
                DrawMenu(rows, ox + mx, oy + my, size, -1);
            });
            SafeRelease(flyout_picture);
        }
        bool success = picture && SavePng(wic, picture, path);
        SafeRelease(picture);
        SafeRelease(wic);
        return success;
    }

    /// Render a menu alone to an image file, with its submenu at `open` (-1: none) open beside it
    bool RenderMenuToFile(const wchar_t* path, UINT preview_dpi, HMENU menu, int open)
    {
        if (!menu || !MakeFactory())
            return false;
        IWICImagingFactory* wic = nullptr;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                                    reinterpret_cast<void**>(&wic))))
            return false;
        SetDpi(preview_dpi);
        float scale = Scale();
        constexpr float margin = 16.f;
        auto rows = ReadMenu(menu);
        auto size = MenuSize(rows);
        std::vector<MenuRow> sub_rows;
        D2D1_SIZE_F sub_size {};
        float sub_x = 0.f, sub_y = margin;
        bool has_sub = open >= 0 && open < int(rows.size()) && rows[open].sub;
        if (has_sub) {
            sub_rows = ReadMenu(rows[open].sub);
            sub_size = MenuSize(sub_rows);
            // Beside its item, its first row level with it
            sub_x = margin + size.width - 2.f;
            sub_y = MenuRowTops(rows, margin)[open] - menu_pad;
        }
        float right = has_sub ? sub_x + sub_size.width : margin + size.width;
        float bottom = std::max(margin + size.height, has_sub ? sub_y + sub_size.height : 0.f);
        UINT cw = UINT(std::ceil((right + margin) * scale)), ch = UINT(std::ceil((bottom + margin) * scale));
        IWICBitmap* picture = DrawToBitmap(wic, cw, ch, preview_dpi, [&] {
            D2D1_COLOR_F backdrop = PreviewBackdrop();
            render_target->Clear(&backdrop);
            DrawMenu(rows, margin, margin, size, has_sub ? open : -1);
            if (has_sub)
                DrawMenu(sub_rows, sub_x, sub_y, sub_size, -1);
        });
        bool success = picture && SavePng(wic, picture, path);
        SafeRelease(picture);
        SafeRelease(wic);
        return success;
    }

    //-----------------------------------------------------------------------
    // Interaction

    void SetValue(size_t index, int value)
    {
        auto& item = items[index];
        value = std::clamp(value, 0, 100);
        item.last_user_change = steady_clock::now();
        /* The slider being dragged has its thumb and fill where the mouse is in the very paint
         * that follows, as its number has: the animation timer that would move them comes only
         * when no mouse move and no paint is waiting, so under a real mouse they trailed the
         * number and stood still during a quick flick. The wheel and the arrow keys still glide. */
        bool dragged = dragging == static_cast<int>(index);
        // (linked displays at different values: a click on the value the slider shows still sets them all)
        if (item.value == value && item.has_value && !item.values_differ) {
            if (dragged && item.shown_value != static_cast<float>(value)) {
                item.shown_value = static_cast<float>(value);
                Invalidate();
            }
            return;
        }
        item.value = value;
        item.has_value = true;
        item.values_differ = false;
        if (dragged)
            item.shown_value = static_cast<float>(value);
        if (item.all)
            service.SetBrightnessAll(item.kind, value);
        else
            service.SetBrightness(item.key, item.kind, value);
        StartAnimation();
        Invalidate();
    }

    int ValueFromX(const Item& item, float x) const
    {
        float t = (x - item.rail_x0) / std::max(1.f, item.rail_x1 - item.rail_x0);
        return static_cast<int>(std::lround(std::clamp(t, 0.f, 1.f) * 100.f));
    }

    D2D1_POINT_2F ToDips(LPARAM lParam) const
    {
        float scale = Scale();
        return D2D1::Point2F(GET_X_LPARAM(lParam) / scale, GET_Y_LPARAM(lParam) / scale);
    }

    void SetHover(HitResult new_hover)
    {
        if (new_hover == hover)
            return;
        hover = new_hover;
        StartAnimation();
        Invalidate();
    }

    void OnMouseMove(LPARAM lParam)
    {
        auto pt = ToDips(lParam);
        UpdateTip(pt.x, pt.y);
        if (!tracking_mouse) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd(), 0 };
            tracking_mouse = TrackMouseEvent(&tme);
        }
        if (dragging >= 0) {
            SetValue(dragging, ValueFromX(items[dragging], pt.x));
            return;
        }
        if (backlight_drag) {
            SetScreenBacklight(BacklightFromX(pt.x));
            return;
        }
        // Tabs
        int new_tab_hover = TabAt(pt.x, pt.y);
        if (new_tab_hover != tab_hover) {
            tab_hover = new_tab_hover;
            Invalidate();
        }
        // The Lighting or Audio page
        if (FlyoutPage* page = CurrentPage()) {
            if (panel_capture || InViewport(pt.y))
                page->MouseMove(pt.x, PanelY(pt.y));
            else
                page->MouseLeave();
            if (panel_capture)
                return;
        }
        auto hit = HitTest(pt.x, pt.y);
        if (!Enabled(hit))
            hit = {};
        SetHover(hit);
    }

    void OnMouseLeave()
    {
        tracking_mouse = false;
        if (tab_hover != -1) {
            tab_hover = -1;
            Invalidate();
        }
        if (FlyoutPage* page = CurrentPage(); page && !panel_capture)
            page->MouseLeave();
        if (dragging < 0 && !backlight_drag)
            SetHover({});
    }

    void OnLButtonDown(LPARAM lParam)
    {
        auto pt = ToDips(lParam);
        if (int at = TabAt(pt.x, pt.y); at >= 0) {
            SetTab(Tabs()[at]);
            return;
        }
        if (InViewport(pt.y)) {
            if (CurrentPage()->LButtonDown(pt.x, PanelY(pt.y))) {
                panel_capture = true;
                SetCapture(hwnd());
            }
            return;
        }
        auto hit = HitTest(pt.x, pt.y);
        show_focus = false;
        if (hit.target == Target::Slider) {
            if (!items[hit.index].enabled)
                return;
            dragging = hit.index;
            pressed = hit;
            SetCapture(hwnd());
            SetValue(hit.index, ValueFromX(items[hit.index], pt.x));
            // Move keyboard focus to this slider
            auto order = FocusOrder();
            for (size_t i = 0; i < order.size(); i++)
                if (order[i] == hit)
                    focus = static_cast<int>(i);
        } else if (hit.target == Target::ScreenBacklight) {
            backlight_drag = true;
            pressed = hit;
            SetCapture(hwnd());
            SetScreenBacklight(BacklightFromX(pt.x));
            auto order = FocusOrder();
            for (size_t i = 0; i < order.size(); i++)
                if (order[i] == hit)
                    focus = static_cast<int>(i);
        } else if (hit.target != Target::None) {
            if (!Enabled(hit))
                return;
            pressed = hit;
            SetCapture(hwnd());
        }
        StartAnimation();
        Invalidate();
    }

    /// The Lighting page's saved-color slots have a menu, and the Audio page's devices
    void OnRButtonUp(LPARAM lParam)
    {
        auto pt = ToDips(lParam);
        if (FlyoutPage* page = CurrentPage(); page && !panel_capture && InViewport(pt.y))
            page->RButtonUp(pt.x, PanelY(pt.y));
    }

    /// ...and take the current color, or let go of it, on a middle click (the Audio page: mute)
    void OnMButtonUp(LPARAM lParam)
    {
        auto pt = ToDips(lParam);
        if (FlyoutPage* page = CurrentPage(); page && !panel_capture && InViewport(pt.y) && page->MButtonUp(pt.x, PanelY(pt.y)))
            Invalidate();
    }

    void OnLButtonUp(LPARAM lParam)
    {
        auto pt = ToDips(lParam);
        if (panel_capture) {
            panel_capture = false;
            if (GetCapture() == hwnd())
                ReleaseCapture();
            if (FlyoutPage* page = CurrentPage()) {
                page->LButtonUp(pt.x, PanelY(pt.y));
            }
            return;
        }
        auto released = pressed;
        pressed = {};
        bool was_dragging = dragging >= 0 || backlight_drag;
        dragging = -1;
        backlight_drag = false;
        if (GetCapture() == hwnd())
            ReleaseCapture();
        if (!was_dragging) {
            auto hit = HitTest(pt.x, pt.y);
            if (hit == released && released.target != Target::Slider && released.target != Target::ScreenBacklight)
                Activate(released);
        }
        OnMouseMove(lParam);
        StartAnimation();
        Invalidate();
    }

    void ActivateToggle()
    {
        if (hdr_state == hdrctl::State::Unavailable || hdr_switching)
            return;
        if (callbacks.toggle_hdr)
            callbacks.toggle_hdr();
    }

    void ShowMenu()
    {
        if (!callbacks.show_menu)
            return;
        float scale = Scale();
        POINT pt = { static_cast<LONG>(std::lround(settings_rect.right * scale)),
                     static_cast<LONG>(std::lround(settings_rect.top * scale)) };
        ClientToScreen(hwnd(), &pt);
        callbacks.show_menu(hwnd(), pt);
    }

    void OnMouseWheel(WPARAM wParam, LPARAM lParam)
    {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        const POINT screen_pt = pt;
        ScreenToClient(hwnd(), &pt);
        float scale = Scale();
        if (FlyoutPage* page = CurrentPage()) {
            float px = pt.x / scale, py = pt.y / scale;
            /* A scroll under way goes on: the page moves under a pointer that stays put, and a
             * slider coming under it would otherwise take the next notches (the volume) */
            auto now = steady_clock::now();
            bool scrolling = screen_pt.x == wheel_scrolled_pt.x && screen_pt.y == wheel_scrolled_pt.y
                && now - wheel_scrolled_at < std::chrono::milliseconds(400);
            if (!scrolling && InViewport(py) && page->Wheel(px, PanelY(py), GET_WHEEL_DELTA_WPARAM(wParam)))
                return;
            float max_scroll = std::max(0.f, panel_height - viewport_height);
            float new_scroll = std::clamp(scroll - GET_WHEEL_DELTA_WPARAM(wParam) / float(WHEEL_DELTA) * 56.f, 0.f, max_scroll);
            // (at the end of the page it still counts as scrolling: the notches past it move nothing)
            if (scrolling || new_scroll != scroll) {
                wheel_scrolled_at = now;
                wheel_scrolled_pt = screen_pt;
            }
            if (new_scroll != scroll) {
                scroll = new_scroll;
                page->MouseMove(px, PanelY(py));
                Invalidate();
            }
            return;
        }
        if (ScreenTabShown()) {
            // The wheel sets the backlight, the page's one slider, in steps of 2
            wheel_accum += GET_WHEEL_DELTA_WPARAM(wParam);
            int steps = wheel_accum / WHEEL_DELTA;
            wheel_accum -= steps * WHEEL_DELTA;
            if (steps == 0)
                return;
            int value = (screen_backlight + steps * 2) / 2 * 2;
            if (steps < 0 && screen_backlight % 2 != 0)
                value = screen_backlight / 2 * 2 + (steps + 1) * 2;
            SetScreenBacklight(value);
            return;
        }
        int index = -1;
        for (size_t i = 0; i < items.size(); i++) {
            // Whole item area (header, caption and row) reacts to the wheel, and half the gap between displays
            const auto& item = items[i];
            bool next_follows = i + 1 < items.size() && !items[i + 1].first;
            float top = item.first ? item.header.top - item_gap / 2 : item.caption.top;
            // (a note has no row: its line ends the item, so the wheel over it moves nothing)
            float bottom = (item.note ? item.caption.bottom + note_height - caption_height : item.row.bottom) + (next_follows ? 0.f : item_gap / 2);
            if (pt.y / scale >= top && pt.y / scale < bottom) {
                index = static_cast<int>(i);
                break;
            }
        }
        if (index < 0) {
            auto ft = FocusTarget();
            if (ft.target == Target::Slider)
                index = ft.index;
        }
        if (index < 0) {
            for (size_t i = 0; i < items.size(); i++) {
                if (items[i].enabled) {
                    index = static_cast<int>(i);
                    break;
                }
            }
        }
        if (index < 0 || !items[index].enabled)
            return;
        if (!items[index].has_value)
            return; // no reading yet ("–"): there is nothing to step from

        wheel_accum += GET_WHEEL_DELTA_WPARAM(wParam);
        int steps = wheel_accum / WHEEL_DELTA;
        if (steps == 0)
            return;
        wheel_accum -= steps * WHEEL_DELTA;
        auto& item = items[index];
        // Snap to multiples of 2
        int value = item.value + steps * 2;
        value = (value / 2) * 2;
        if (steps < 0 && item.value % 2 != 0)
            value = (item.value / 2) * 2 + (steps + 1) * 2;
        if (item.steps < 50) // (its own steps are larger)
            value = brightness::StepTo(item.value, steps * 2, item.steps);
        SetValue(index, value);
    }

    /// `held`: the key was down already (its repeats while it is held)
    bool OnKeyDown(WPARAM key, bool held)
    {
        int count = FocusCount();
        auto ft = FocusTarget();
        switch (key) {
        case VK_ESCAPE:
            owner.Hide();
            if (callbacks.return_focus)
                callbacks.return_focus();
            return true;
        case VK_TAB:
            if (GetKeyState(VK_CONTROL) < 0) {
                auto tabs = Tabs();
                int next = flyout_keys::NextTab(TabPlace(tab), int(tabs.size()), GetKeyState(VK_SHIFT) < 0);
                if (next >= 0 && tabs[next] != tab) {
                    SetTab(tabs[next]);
                    // (the keyboard on the new tab, as a click there leaves it)
                    auto order = FocusOrder();
                    for (size_t i = 0; i < order.size(); i++)
                        if (order[i].target == Target::Tab && order[i].index == next)
                            focus = int(i);
                }
                show_focus = true;
                Invalidate();
                return true;
            }
            show_focus = true;
            if (count > 0) {
                bool back = GetKeyState(VK_SHIFT) < 0;
                if (focus < 0)
                    focus = back ? count - 1 : 0;
                else
                    focus = (focus + (back ? count - 1 : 1)) % count;
            }
            ScrollToFocus();
            Invalidate();
            return true;
        case VK_LEFT:
        case VK_DOWN:
        case VK_RIGHT:
        case VK_UP:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_HOME:
        case VK_END:
            show_focus = true;
            if (FlyoutPage* page = CurrentPage(); ft.target == Target::Panel && page && key != VK_UP && key != VK_DOWN) {
                // Sliders, the effect choice and built-in modes step; other controls ignore it
                int delta = key == VK_LEFT ? -1 : key == VK_RIGHT ? 1 : key == VK_PRIOR ? 10 : key == VK_NEXT ? -10
                    : key == VK_HOME ? -1000 : 1000;
                page->KeyStep(ft.index, delta);
                Invalidate();
                return true;
            }
            if (ft.target == Target::ScreenRotation && (key == VK_LEFT || key == VK_RIGHT)) {
                StepScreenRotation(key == VK_LEFT ? -1 : 1);
                return true;
            }
            if (ft.target != Target::Slider && ft.target != Target::ScreenBacklight) {
                if ((key == VK_UP || key == VK_DOWN) && count > 0) {
                    // Move focus between controls
                    focus = focus < 0 ? 0 : (focus + (key == VK_UP ? count - 1 : 1)) % count;
                    ScrollToFocus();
                    Invalidate();
                }
                return true;
            }
            {
                // A display's brightness or the screen's backlight
                bool backlight = ft.target == Target::ScreenBacklight;
                if (!backlight && !items[ft.index].has_value && key != VK_HOME && key != VK_END)
                    return true; // no reading yet ("–"): there is nothing to step from
                int value = backlight ? screen_backlight : items[ft.index].value;
                const unsigned steps = backlight ? 100 : items[ft.index].steps;
                switch (key) {
                case VK_LEFT:
                case VK_DOWN:
                    value = brightness::StepTo(value, -1, steps);
                    break;
                case VK_RIGHT:
                case VK_UP:
                    value = brightness::StepTo(value, 1, steps);
                    break;
                case VK_PRIOR:
                    value = brightness::StepTo(value, 10, steps);
                    break;
                case VK_NEXT:
                    value = brightness::StepTo(value, -10, steps);
                    break;
                case VK_HOME:
                    value = 0;
                    break;
                case VK_END:
                    value = 100;
                    break;
                }
                if (backlight)
                    SetScreenBacklight(value);
                else
                    SetValue(ft.index, value);
            }
            return true;
        case VK_APPS:
        case VK_DELETE:
            // A saved-color slot: its menu, or empty it (an audio device: its menu)
            if (FlyoutPage* page = CurrentPage();
                ft.target == Target::Panel && page && (key == VK_APPS ? page->KeyMenu(ft.index) : page->KeyDelete(ft.index))) {
                show_focus = true;
                return true;
            }
            return false;
        case VK_SPACE:
        case VK_RETURN:
            show_focus = true;
            // (once a press: held down, a switch would flip at the keyboard's repeat rate)
            if (!held && ft.target != Target::Slider && ft.target != Target::ScreenBacklight)
                Activate(ft);
            return true;
        }
        return false;
    }
};

//---------------------------------------------------------------------------

Flyout::Flyout(brightness::Service& service, lighting::Engine* lighting, audio::Service* audio, Callbacks callbacks,
               Kind kind)
{
    impl = std::make_unique<Impl>(*this, service, std::move(callbacks), kind);
    impl->lighting = lighting;
    if (lighting) {
        LightingPanel::Callbacks panel_callbacks;
        // (while another page shows, that page isn't moved for this one's news)
        panel_callbacks.relayout = [this]() {
            if (impl->CurrentPage() == impl->panel.get())
                impl->Relayout();
            else
                impl->Invalidate();
        };
        panel_callbacks.invalidate = [this]() {
            impl->Invalidate();
            if (impl->callbacks.lighting_redrawn)
                impl->callbacks.lighting_redrawn();
        };
        panel_callbacks.open_setup = [this]() {
            if (impl->callbacks.open_lighting_setup)
                impl->callbacks.open_lighting_setup();
        };
        panel_callbacks.open_smart_lights = [this]() {
            if (impl->callbacks.open_smart_lights)
                impl->callbacks.open_smart_lights();
        };
        panel_callbacks.show_presets = [this](float panel_x, float panel_y) {
            if (!impl->callbacks.show_presets)
                return;
            // Panel coordinates to the screen: the panel scrolls inside its viewport
            float scale = impl->Scale();
            POINT pt = { LONG(std::lround(panel_x * scale)), LONG(std::lround((panel_y - impl->scroll + impl->viewport_top) * scale)) };
            ClientToScreen(impl->hwnd(), &pt);
            impl->callbacks.show_presets(impl->hwnd(), pt);
        };
        panel_callbacks.slot_menu = [this](float panel_x, float panel_y, bool filled) -> int {
            float scale = impl->Scale();
            POINT pt = { LONG(std::lround(panel_x * scale)), LONG(std::lround((panel_y - impl->scroll + impl->viewport_top) * scale)) };
            ClientToScreen(impl->hwnd(), &pt);
            HMENU menu = CreatePopupMenu();
            if (!menu)
                return 0;
            AppendMenuW(menu, MF_STRING, 1, filled ? T(L"&Replace with the current color") : T(L"&Save the current color here")); // lang: a place for a color of one's own; menu color
            AppendMenuW(menu, MF_STRING | (filled ? 0u : MF_GRAYED), 2, T(L"R&emove")); // lang: menu color
            int chosen;
            {
                modal::Scope menu_loop;
                chosen = int(TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x,
                                              pt.y, impl->hwnd(), nullptr));
            }
            DestroyMenu(menu);
            return chosen;
        };
        panel_callbacks.zone_menu = [this](float panel_x, float panel_y, unsigned actions) -> int {
            float scale = impl->Scale();
            POINT pt = { LONG(std::lround(panel_x * scale)), LONG(std::lround((panel_y - impl->scroll + impl->viewport_top) * scale)) };
            ClientToScreen(impl->hwnd(), &pt);
            HMENU menu = CreatePopupMenu();
            if (!menu)
                return 0;
            if (actions & 1)
                AppendMenuW(menu, MF_STRING, 1, T(L"&Identify (flash for 10 seconds)")); // lang: menu lighting device
            if (actions & 8)
                AppendMenuW(menu, MF_STRING | (actions & 32 ? MF_CHECKED : 0u), 4,
                            actions & 16 ? T(L"&Key colors…") : T(L"LED &colors…")); // lang: menu lighting device
            if (actions & 64)
                AppendMenuW(menu, MF_STRING, 5, actions & 16 ? T(L"C&lear all key colors…") : T(L"Cl&ear all LED colors…")); // lang: menu lighting device
            if (actions & 2)
                AppendMenuW(menu, MF_STRING, 2, T(L"&Number of LEDs…")); // lang: menu lighting device
            if (actions & 4)
                AppendMenuW(menu, MF_STRING, 3, T(L"&Split into parts…")); // lang: menu lighting device
            int chosen;
            {
                modal::Scope menu_loop;
                chosen = int(TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x,
                                              pt.y, impl->hwnd(), nullptr));
            }
            DestroyMenu(menu);
            if (chosen == 5) {
                Hide();
                if (info_window::Ask(nullptr, actions & 16 ? T(L"Lightswitch — Key colors") : T(L"Lightswitch — LED colors"),
                                     actions & 16 ? T(L"Clear the colors of all single keys on this device?\n\nThey show its normal look again. Saved scenes keep their colors.")
                                                  : T(L"Clear the colors of all single LEDs on this device?\n\nThey show its normal look again. Saved scenes keep their colors."),
                                     { { IDOK, T(L"C&lear") }, { IDCANCEL, T(L"Cancel") } }, IDCANCEL, IDCANCEL) // lang: a button: the colors are gone
                    != IDOK)
                    return 0;
            }
            return chosen;
        };
        panel_callbacks.zone_setup = [this](const std::string& zone_key, bool split) {
            if (impl->callbacks.zone_setup)
                impl->callbacks.zone_setup(zone_key, split);
        };
        panel_callbacks.key_colors = [this](const std::string& zone_key) {
            if (impl->callbacks.key_colors)
                impl->callbacks.key_colors(zone_key);
        };
        panel_callbacks.install_openrgb = [this]() {
            Hide();
            const int answer = info_window::Ask(
                nullptr, T(L"Lightswitch — Install OpenRGB"),
                T(L"Install OpenRGB now?\n\nLightswitch will run \"winget install OpenRGB.OpenRGB\". winget "
                  L"opens its own window and may ask you to accept its source terms and for administrator "
                  L"rights. If winget isn't available, the OpenRGB website opens instead.\n\nOpenRGB is a "
                  L"separate free program with its own licence."), // lang: winget is Windows' own installer; the command in quotes stays
                { { IDOK, T(L"&Install") }, { IDCANCEL, T(L"Cancel") } }, IDOK, IDCANCEL); // lang: a button: OpenRGB is installed
            if (answer == IDOK && impl->lighting)
                impl->lighting->InstallOpenRGB();
        };
        panel_callbacks.close_programs = [this](size_t program) {
            Hide();
            if (impl->lighting)
                lighting_setup::AskClosePrograms(nullptr, *impl->lighting, program);
        };
        // The lighting icon's flyout: "Back into Lightswitch" at the page's foot
        if (kind == Kind::Lighting)
            panel_callbacks.move_back = [this]() {
                if (impl->callbacks.lighting_to_flyout)
                    impl->callbacks.lighting_to_flyout();
            };
        impl->panel = std::make_unique<LightingPanel>(*lighting, std::move(panel_callbacks));
    }
    if (audio) {
        AudioPanel::Callbacks audio_callbacks;
        audio_callbacks.relayout = [this]() { impl->Relayout(); };
        audio_callbacks.relayout_in_place = [this]() { impl->RelayoutInPlace(); };
        audio_callbacks.invalidate = [this]() { impl->Invalidate(); };
        audio_callbacks.to_screen = [this](float page_x, float page_y) {
            // Page coordinates to the screen: the page scrolls inside its viewport
            float scale = impl->Scale();
            POINT pt = { LONG(std::lround(page_x * scale)), LONG(std::lround((page_y - impl->scroll + impl->viewport_top) * scale)) };
            ClientToScreen(impl->hwnd(), &pt);
            return pt;
        };
        audio_callbacks.owner = [this]() { return impl->hwnd(); };
        audio_callbacks.hide = [this]() { Hide(); };
        audio_callbacks.move_back = [this]() {
            if (impl->callbacks.audio_to_flyout)
                impl->callbacks.audio_to_flyout();
        };
        auto host = kind == Kind::Audio ? AudioPanel::Host::Tray : AudioPanel::Host::Tab;
        impl->audio_panel = std::make_unique<AudioPanel>(*audio, host, std::move(audio_callbacks));
    }

    static bool class_registered = false;
    if (!class_registered) {
        WNDCLASSEXW cls = { sizeof(cls) };
        cls.style = CS_DROPSHADOW;
        cls.lpfnWndProc = StaticWndProc;
        cls.hInstance = g_module;
        cls.hCursor = LoadCursor(nullptr, IDC_ARROW);
        cls.hbrBackground = nullptr;
        cls.lpszClassName = flyout_class_name;
        RegisterClassExW(&cls);
        class_registered = true;
    }

    auto title = kind == Kind::Audio      ? std::wstring(T(L"Audio"))
                 : kind == Kind::Lighting ? std::wstring(T(L"Lighting"))
                                          : std::wstring(ui_text::View(TXT_BRIGHTNESS));
    CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, flyout_class_name, title.c_str(), WS_POPUP, 0, 0, int(flyout_width), 200,
                    nullptr, nullptr, g_module, this);
    if (hwnd) {
        impl->CreateTip();
        impl->ApplyWindowAttributes();
        impl->UpdateItems();
    }
}

Flyout::~Flyout()
{
    if (impl) {
        impl->access_window.reset();
        impl->ShowPage(nullptr);
        impl->DiscardDeviceResources();
    }
    if (hwnd)
        DestroyWindow(hwnd);
}

void Flyout::Show(const RECT& anchor)
{
    if (!hwnd)
        return;
    impl->anchor = anchor;
    KillTimer(hwnd, TIMER_LET_GO);
    // (opened, or opened again: sized to its page, not to a height kept while it was open)
    impl->held_viewport = -1.f;
    // The Audio page opens at its top, where the volumes are
    if (impl->CurrentPage() && impl->CurrentPage() == impl->audio_panel.get())
        impl->scroll = 0.f;
    // Night light may have changed while the flyout was closed; watch it while it is open (its
    // switch is on the bottom bar, which the audio icon's flyout hasn't)
    if (impl->HasBottomBar()) {
        impl->ReadNightLight();
        impl->night_pos = impl->night_on ? 1.f : 0.f;
        impl->night_watch = std::make_unique<nightlight::Watch>(hwnd, WM_NIGHT_LIGHT_CHANGED);
    }
    // A page on screen reads its state now, so the first frame and the layout have it
    impl->ShowPage(impl->CurrentPage());
    impl->Reposition(false); // the monitor's height first: it decides whether the displays fit
    impl->UpdateItems();
    // Opened without the Screen tab: it isn't gone back to when the screen returns later
    if (!impl->show_screen)
        impl->screen_tab_lost = false;
    // The switches show their state at once, without sliding there
    impl->ReadLightingSwitch();
    impl->lighting_pos = impl->lighting_on ? 1.f : 0.f;
    impl->link_pos = impl->LinkShownOn() ? 1.f : 0.f;
    impl->monitors_pos = impl->monitors_on ? 1.f : 0.f;
    impl->hover = {};
    impl->pressed = {};
    impl->show_focus = false;
    impl->focus = -1;
    impl->wheel_accum = 0;
    // Skip value glide animation on open
    for (auto& item : impl->items)
        item.shown_value = static_cast<float>(item.value);
    impl->toggle_pos = impl->hdr_state == hdrctl::State::On ? 1.f : 0.f;

    // Cloak while showing, avoids a flash of unpainted content
    BOOL cloak = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    impl->Reposition(true);
    ShowWindow(hwnd, SW_SHOW);
    impl->Render();
    ValidateRect(hwnd, nullptr);
    cloak = FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    impl->UpdatePageTimer();
    last_show_time = GetTickCount64();
}

void Flyout::Hide()
{
    if (!hwnd || !IsWindowVisible(hwnd))
        return;
    impl->dragging = -1;
    impl->backlight_drag = false;
    impl->pressed = {};
    impl->sliding = false;
    if (impl->tip_window)
        SendMessageW(impl->tip_window, TTM_POP, 0, 0);
    if (GetCapture() == hwnd)
        ReleaseCapture();
    ShowWindow(hwnd, SW_HIDE);
    // Nothing to animate while hidden; showing starts the timer again
    KillTimer(hwnd, TIMER_ANIMATE);
    impl->timer_running = false;
    impl->night_watch.reset();
    // The page is off screen: its ticks stop, and it is told
    impl->ShowPage(nullptr);
    impl->UpdatePageTimer();
    last_hide_time = GetTickCount64();
    // (to the minute is near enough: Windows may let it go off together with something else)
    if (impl->hwnd_target)
        SetCoalescableTimer(hwnd, TIMER_LET_GO, let_go_ms, nullptr, 60 * 1000);
}

bool Flyout::IsVisible() const
{
    return hwnd && IsWindowVisible(hwnd);
}

void Flyout::OnBrightnessChanged()
{
    impl->redetect_until = {};
    impl->UpdateItems();
}

void Flyout::SetHdrState(hdrctl::State status, bool switching)
{
    if (impl->hdr_state == status && impl->hdr_switching == switching)
        return;
    // (the HDR switch comes or goes with a display that has it: the keyboard stays where it was)
    Impl::FocusMark was = impl->MarkFocus();
    impl->hdr_state = status;
    impl->hdr_switching = switching;
    impl->Refocus(was);
    impl->Layout();
    impl->StartAnimation();
    impl->Invalidate();
}

void Flyout::SetMonitors(bool shown, bool on, bool switching, bool out_of_reach)
{
    if (impl->monitors_shown == shown && impl->monitors_on == on && impl->monitors_switching == switching
        && impl->monitors_out_of_reach == out_of_reach)
        return;
    impl->monitors_out_of_reach = out_of_reach;
    const bool relayout = impl->monitors_shown != shown;
    impl->monitors_shown = shown;
    impl->monitors_on = on;
    impl->monitors_switching = switching;
    if (relayout)
        impl->Relayout();
    impl->StartAnimation();
    impl->Invalidate();
}

void Flyout::SetLinked(bool linked)
{
    impl->linked = linked;
    impl->UpdateItems();
}

bool Flyout::RenderMenuPreview(const wchar_t* path, UINT dpi, bool dark, HMENU menu, int open)
{
    impl->UpdateColors(dark);
    bool result = impl->RenderMenuToFile(path, dpi, menu, open);
    impl->UpdateColors();
    return result;
}

bool Flyout::RenderPreview(const wchar_t* path, UINT dpi, bool dark, HMENU menu, bool high_contrast)
{
    impl->UpdateColors(dark, high_contrast);
    impl->UpdateItems();
    for (auto& item : impl->items)
        item.shown_value = static_cast<float>(item.value);
    impl->toggle_pos = impl->hdr_state == hdrctl::State::On ? 1.f : 0.f;
    impl->ReadNightLight();
    impl->night_pos = impl->night_on ? 1.f : 0.f;
    impl->ReadLightingSwitch();
    impl->lighting_pos = impl->lighting_on ? 1.f : 0.f;
    impl->link_pos = impl->LinkShownOn() ? 1.f : 0.f;
    impl->monitors_pos = impl->monitors_on ? 1.f : 0.f;
    // A page drawn while the flyout is hidden is told it is on screen for the picture, so it has data
    bool told = !IsVisible() && impl->CurrentPage() && impl->shown_page != impl->CurrentPage();
    if (told)
        impl->ShowPage(impl->CurrentPage());
    bool result = impl->RenderToFile(path, dpi, menu);
    if (told)
        impl->ShowPage(nullptr);
    impl->UpdateColors();
    return result;
}

void Flyout::PreviewScreenSection(PreviewScreen state)
{
    impl->preview_screen = true;
    impl->show_screen = state != PreviewScreen::Absent;
    if (!impl->show_screen && impl->tab == kScreenTab)
        impl->tab = kDisplayTab;
    impl->screen_on_usb = state == PreviewScreen::On || state == PreviewScreen::Off;
    // (Reconnect has the screen's hub to restart whenever that hub is there: on USB, or its LCD dropped off it)
    impl->screen_can_reconnect = impl->screen_on_usb || state == PreviewScreen::LcdDropped;
    impl->screen_port_reset = state == PreviewScreen::NotOnUsbResetting ? 1 : state == PreviewScreen::NotOnUsbGaveUp ? 2 : 0;
    bool shows = state == PreviewScreen::On || state == PreviewScreen::LcdDropped;
    impl->screen_mode = int(shows ? screen::Mode::Stats : screen::Mode::Off);
    impl->screen_rotation = int(screen::Rotation::Right);
    impl->screen_backlight = 80;
    impl->screen_status = shows ? T(L"Stats on a picture") : TC(L"screen", L"Off"); // lang: what the small USB screen in the PC shows
    impl->openrgb_installed = true;
    impl->openrgb_service = true;
    impl->Relayout();
}

void Flyout::PreviewDisplays(std::vector<brightness::DisplayState> displays, std::optional<bool> night_light)
{
    impl->preview_displays = std::move(displays);
    impl->preview_night = true;
    impl->night_supported = night_light.has_value();
    impl->night_on = night_light.value_or(false);
    impl->UpdateItems();
}

void Flyout::PreviewLightingExpanded(bool expanded)
{
    if (impl->panel)
        impl->panel->ExpandAll(expanded);
}

void Flyout::OnLightingChanged()
{
    if (impl->panel)
        impl->panel->OnStatusChanged();
    if (impl->ReadLightingState())
        impl->Relayout();
    else
        impl->Invalidate();
    impl->StartAnimation(); // the bottom bar's lighting switch follows a hotkey, the menu, a scene
}

void Flyout::OnAudioChanged()
{
    // (the page lays itself out again through its relayout callback where it needs to)
    if (impl->audio_panel)
        impl->audio_panel->OnAudioChanged();
}

void Flyout::IgnoreClicksFor(unsigned ms)
{
    impl->ignore_clicks_until = steady_clock::now() + std::chrono::milliseconds(ms);
}

void Flyout::OnAudioLevels()
{
    /* Windows' notification has already been read into the service's snapshot, so the page's own
     * reads (Tick) see no change and would not redraw: it is drawn from the snapshot here */
    if (IsVisible() && impl->CurrentPage() && impl->CurrentPage() == impl->audio_panel.get())
        impl->Invalidate();
}

void Flyout::SetSeen(unsigned seen)
{
    if (impl->seen == seen)
        return;
    // (a switch joins the bar: the keyboard stays on the control it was on)
    Impl::FocusMark was = impl->MarkFocus();
    impl->seen = seen;
    if (impl->panel)
        impl->panel->SetLightsSeen((seen & availability::Lights) != 0);
    impl->hover = {};
    impl->Refocus(was);
    impl->UpdateItems(); // (whether a display without HDR is marked so)
    impl->Relayout();
}

void Flyout::SetAudioTab(bool shown)
{
    if (impl->kind != Kind::Main || impl->audio_tab_shown == shown)
        return;
    // (the Screen tab after it moves along the bar: the keyboard stays on the control it was on)
    Impl::FocusMark was = impl->MarkFocus();
    if (!shown && impl->tab == kAudioTab) {
        // Audio has gone to its own notification icon: back to the displays
        impl->EndPageCapture();
        if (impl->audio_panel)
            impl->audio_panel->MouseLeave();
        impl->tab = kDisplayTab;
        impl->scroll = 0.f;
    }
    impl->audio_tab_shown = shown;
    impl->hover = {};
    impl->Refocus(was);
    impl->OnPageChanged();
    impl->Relayout();
}

void Flyout::SetLightingTab(bool shown)
{
    if (impl->kind != Kind::Main || impl->lighting_tab_shown == shown)
        return;
    Impl::FocusMark was = impl->MarkFocus();
    if (!shown && impl->tab == kLightingTab) {
        // Lighting has gone to its own notification icon: back to the displays
        impl->EndPageCapture();
        if (impl->panel)
            impl->panel->MouseLeave();
        impl->tab = kDisplayTab;
        impl->scroll = 0.f;
    }
    impl->lighting_tab_shown = shown;
    impl->hover = {};
    impl->Refocus(was);
    impl->OnPageChanged();
    impl->Relayout();
}

void Flyout::SetTab(int tab)
{
    impl->SetTab(tab);
}

int Flyout::GetTab() const
{
    return impl->tab;
}

void Flyout::OnThemeChanged()
{
    impl->UpdateColors();
    impl->Invalidate();
}

std::string Flyout::ReadOut() const
{
    std::wstring text;
    for (const auto& item : impl->AccessItems())
        text += reader::ReadOut(item) + L"\n";
    int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size_t(std::max(n, 0)), 0);
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

LRESULT CALLBACK Flyout::StaticWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    Flyout* self = nullptr;
    if (message == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<Flyout*>(cs->lpCreateParams);
        self->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<Flyout*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self)
        return DefWindowProcW(hwnd, message, wParam, lParam);
    if (message == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        self->hwnd = nullptr;
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    return self->WndProc(message, wParam, lParam);
}

LRESULT Flyout::WndProc(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_PAINT:
        {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            impl->Render();
            EndPaint(hwnd, &ps);
        }
        if (impl->access_window)
            impl->access_window->Changed();
        return 0;
    case WM_GETOBJECT: {
        // A screen reader (or another assistive program) asks what is in here
        LRESULT result = 0;
        if (!impl->access_window)
            impl->access_window = std::make_unique<reader::Window>(hwnd, *impl, impl->AccessName(), WM_ACCESS);
        if (impl->access_window->GetObject(wParam, lParam, result))
            return result;
        break;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        if (impl->hwnd_target)
            impl->hwnd_target->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam)));
        return 0;
    case WM_DPICHANGED:
        // Positioning code handles DPI changes itself
        if (!impl->positioning && IsWindowVisible(hwnd))
            impl->Reposition(false);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE)
            Hide();
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_ACTIVATE;
    case WM_MOUSEMOVE:
        impl->OnMouseMove(lParam);
        return 0;
    case WM_MOUSELEAVE:
        impl->OnMouseLeave();
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        if (steady_clock::now() >= impl->ignore_clicks_until)
            impl->OnLButtonDown(lParam);
        return 0;
    case WM_LBUTTONUP:
        if (steady_clock::now() >= impl->ignore_clicks_until)
            impl->OnLButtonUp(lParam);
        return 0;
    case WM_RBUTTONUP:
        impl->OnRButtonUp(lParam);
        return 0;
    case WM_MBUTTONUP:
        impl->OnMButtonUp(lParam);
        return 0;
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lParam) != hwnd) {
            if (impl->panel_capture) {
                impl->panel_capture = false;
                if (FlyoutPage* page = impl->CurrentPage())
                    page->LButtonUp(-1000.f, -1000.f);
            }
            impl->dragging = -1;
            impl->backlight_drag = false;
            impl->pressed = {};
            impl->StartAnimation();
        }
        return 0;
    case WM_MOUSEWHEEL:
        impl->OnMouseWheel(wParam, lParam);
        return 0;
    case WM_KEYDOWN:
        if (impl->OnKeyDown(wParam, (lParam & (1 << 30)) != 0))
            return 0;
        break;
    case WM_SYSKEYDOWN: // (F10 arrives as one)
        if (flyout_keys::IsMenuKey(wParam, GetKeyState(VK_SHIFT) < 0)) {
            impl->OnKeyDown(VK_APPS, (lParam & (1 << 30)) != 0);
            return 0;
        }
        break;
    case WM_ACCESS:
        if (impl->access_window)
            impl->access_window->Do();
        return 0;
    case WM_NOTIFY: {
        auto* header = reinterpret_cast<NMHDR*>(lParam);
        if (header && impl->tip_window && header->hwndFrom == impl->tip_window && header->code == TTN_GETDISPINFOW) {
            // (the text lives in the flyout: the pointer stays good while the tooltip shows it)
            reinterpret_cast<NMTTDISPINFOW*>(lParam)->lpszText = impl->tip_text.data();
            return 0;
        }
        break;
    }
    case WM_TIMER:
        if (wParam == TIMER_ANIMATE) {
            impl->OnTimer();
            return 0;
        }
        if (wParam == TIMER_LET_GO) {
            KillTimer(hwnd, TIMER_LET_GO);
            if (!IsVisible())
                impl->LetGoOfDrawing();
            return 0;
        }
        if (wParam == TIMER_PAGE) {
            impl->OnPageTick();
            return 0;
        }
        break;
    case WM_NIGHT_LIGHT_CHANGED:
        if (impl->night_watch)
            impl->OnNightLightChanged();
        return 0;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
    case WM_DWMCOLORIZATIONCOLORCHANGED:
    case WM_SYSCOLORCHANGE:
        OnThemeChanged();
        break;
    case WM_CLOSE:
        Hide();
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}
