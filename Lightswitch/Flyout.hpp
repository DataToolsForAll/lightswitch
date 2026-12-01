// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef FLYOUT_HPP_
#define FLYOUT_HPP_

#include "WinSdk.h"
#include "Brightness.hpp"
#include "DisplayHdr.h"
#include "lighting/Lighting.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

/**
 * Brightness flyout: a Windows 11 style popup above the notification area
 * with a brightness slider per display and an HDR toggle.
 */
class Flyout
{
public:
    struct Callbacks
    {
        /// HDR toggle switch was clicked
        std::function<void()> toggle_hdr;
        /// Settings button was clicked; show options menu at given screen position
        std::function<void(HWND owner, POINT pos)> show_menu;
        /// The Lighting page's "Presets" was clicked; show the presets menu at this screen position
        std::function<void(HWND owner, POINT pos)> show_presets;
        /// "Lighting setup..." clicked
        std::function<void()> open_lighting_setup;
        /// A zone's "number of LEDs" or "split" was chosen: the devices window, at that zone
        std::function<void(const std::string& zone_key, bool split)> zone_setup;
        /// "Picture…" / "Background…" / "Stats page…" for the Universal Screen clicked (the flyout hides first)
        std::function<void()> pick_screen_picture;
        std::function<void()> pick_screen_background;
        std::function<void()> open_screen_stats;
        /// Esc closed the flyout: give the keyboard focus back to the notification area
        std::function<void()> return_focus;
        /// The Display page's "Link displays" switch: link or unlink (the setting, then SetLinked)
        std::function<void()> toggle_link_displays;
        /// The Display page's "Redetect": look for displays again
        std::function<void()> redetect_displays;
        /// The bottom bar's monitor button: Windows' display settings (the flyout hides first)
        std::function<void()> open_display_settings;
    };

    Flyout(brightness::Service& service, lighting::Engine* lighting, Callbacks callbacks);
    ~Flyout();
    Flyout(const Flyout&) = delete;
    Flyout& operator=(const Flyout&) = delete;

    /// Show flyout, anchored to the given rectangle (notification icon area)
    void Show(const RECT& anchor);
    void Hide();
    bool IsVisible() const;
    /// Tick count when the flyout was hidden the last time
    uint64_t GetLastHideTime() const { return last_hide_time; }
    /// Tick count when the flyout was shown the last time
    uint64_t GetLastShowTime() const { return last_show_time; }

    /// Brightness service reports new state
    void OnBrightnessChanged();
    /// HDR status was changed
    void SetHdrState(hdrctl::State status, bool switching);
    /// Linked displays setting was changed
    void SetLinked(bool linked);
    /// System theme or accent color changed
    void OnThemeChanged();
    /// Lighting engine reports changed devices/status
    void OnLightingChanged();
    /// Design aid: open every group on the Lighting page
    void PreviewLightingExpanded(bool expanded);
    /// Design aid: show the Screen tab with a sample state, whatever the engine says (Absent: a PC
    /// without a Universal Screen, no Screen tab)
    enum class PreviewScreen { On, Off, NotOnUsb, LcdDropped, NotOnUsbResetting, NotOnUsbGaveUp, Absent };
    void PreviewScreenSection(PreviewScreen state = PreviewScreen::On);
    /// Design aid: these displays instead of the brightness service's, and Night light as given
    /// (nothing: not supported on this PC)
    void PreviewDisplays(std::vector<brightness::DisplayState> displays, std::optional<bool> night_light);
    /// 0 = displays page, 1 = lighting page, 2 = Universal Screen page (only while there is one)
    void SetTab(int tab);
    int GetTab() const;

    HWND GetHwnd() const { return hwnd; }

    /// Render flyout contents to a PNG file (testing aid); with `menu`, that menu drawn open from
    /// the settings button (the menu's own items, laid out as Windows 11 draws a menu)
    bool RenderPreview(const wchar_t* path, UINT dpi, bool dark, HMENU menu = nullptr);
    /// Render a menu alone to a PNG file, with the submenu at item `open` (-1: none) open beside it
    bool RenderMenuPreview(const wchar_t* path, UINT dpi, bool dark, HMENU menu, int open);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    HWND hwnd = nullptr;
    uint64_t last_hide_time = 0;
    uint64_t last_show_time = 0;

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT WndProc(UINT message, WPARAM wParam, LPARAM lParam);
};

#endif // FLYOUT_HPP_
