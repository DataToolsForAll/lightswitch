// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef FLYOUT_HPP_
#define FLYOUT_HPP_

#include "WinSdk.h"
#include "Audio.hpp"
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
 * with a brightness slider per display and an HDR toggle, and tabs for the Lighting, Audio and
 * Universal Screen pages.
 *
 * Kind::Audio is the flyout of the separate audio notification icon: the Audio page alone, no
 * tabs and no bottom bar. Kind::Lighting is the same for the lighting notification icon.
 */
class Flyout
{
public:
    enum class Kind
    {
        Main,  ///< Lightswitch's flyout
        Audio, ///< the audio notification icon's flyout
        Lighting, ///< the lighting notification icon's flyout
    };

    /// The tabs, by number (the order on screen is Display, Lighting, Audio, Screen)
    static constexpr int kDisplayTab = 0;
    static constexpr int kLightingTab = 1;
    static constexpr int kScreenTab = 2;
    static constexpr int kAudioTab = 3;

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
        std::function<void()> open_smart_lights; ///< the window that finds the lights on the home network
        /// A zone's "number of LEDs" or "split" was chosen: the devices window, at that zone
        std::function<void(const std::string& zone_key, bool split)> zone_setup;
        /// A zone's "Key colors" was chosen: that window, for that zone
        std::function<void(const std::string& zone_key)> key_colors;
        /// "Picture…" / "Background…" / "Stats page…" for the Universal Screen clicked (the flyout hides first)
        std::function<void()> pick_screen_picture;
        std::function<void()> pick_screen_background;
        std::function<void()> open_screen_stats;
        /// Esc closed the flyout: give the keyboard focus back to the notification area
        std::function<void()> return_focus;
        /// The Display page's "Link displays" switch: link or unlink (the setting, then SetLinked)
        std::function<void()> toggle_link_displays;
        /// The Display page's "Monitors" switch (then SetMonitors)
        std::function<void()> toggle_monitors;
        /// The Display page's "Redetect": look for displays again
        std::function<void()> redetect_displays;
        /// The bottom bar's monitor button: Windows' display settings (the flyout hides first)
        std::function<void()> open_display_settings;
        /// The Audio page's "Own icon": audio moves to its own notification icon
        std::function<void()> audio_to_tray;
        /// The audio icon's flyout: "Back into Lightswitch"
        std::function<void()> audio_to_flyout;
        /// The Lighting tab's pop-out button: lighting moves to its own notification icon
        std::function<void()> lighting_to_tray;
        /// The lighting icon's flyout: "Back into Lightswitch"
        std::function<void()> lighting_to_flyout;
        /// The Lighting page was drawn anew (its look may have changed: the lighting icon follows)
        std::function<void()> lighting_redrawn;
    };

    /// `audio`: nullptr for no Audio page
    Flyout(brightness::Service& service, lighting::Engine* lighting, audio::Service* audio, Callbacks callbacks,
           Kind kind = Kind::Main);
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
    /// The "Monitors" switch: shown while they can be switched (a virtual display is used), on or off
    /// `out_of_reach`: off at their own buttons, which the row then says beside the greyed switch
    void SetMonitors(bool shown, bool on, bool switching, bool out_of_reach = false);
    /// System theme or accent color changed
    void OnThemeChanged();
    /// Lighting engine reports changed devices/status
    void OnLightingChanged();
    /// The audio service has new state (Service::Update or Refresh ran)
    void OnAudioChanged();
    /// A volume or mute changed elsewhere (keys, a headset's dial, another mixer): the service
    /// already holds the new values, so the Audio page, when on screen, is drawn again
    void OnAudioLevels();
    /// Left clicks do nothing for that long: a flyout opened under the pointer by a click on the
    /// other one would otherwise take the second click of a double-click
    void IgnoreClicksFor(unsigned ms);
    /// Kind::Main: whether the Audio tab is there (not while audio has its own notification icon)
    void SetAudioTab(bool shown);
    /// What this PC has ever had (availability::Feature bits): the bottom bar leaves out the HDR and
    /// Lighting switches of a PC that never had either
    void SetSeen(unsigned seen);
    /// Kind::Main: whether the Lighting tab is there (not while lighting has its own notification icon)
    void SetLightingTab(bool shown);
    /// Design aid: open every group on the Lighting page
    void PreviewLightingExpanded(bool expanded);
    /// Design aid: show the Screen tab with a sample state, whatever the engine says (Absent: a PC
    /// without a Universal Screen, no Screen tab)
    enum class PreviewScreen { On, Off, NotOnUsb, LcdDropped, NotOnUsbResetting, NotOnUsbGaveUp, Absent };
    void PreviewScreenSection(PreviewScreen state = PreviewScreen::On);
    /// Design aid: these displays instead of the brightness service's, and Night light as given
    /// (nothing: not supported on this PC)
    void PreviewDisplays(std::vector<brightness::DisplayState> displays, std::optional<bool> night_light);
    /// kDisplayTab, kLightingTab, kScreenTab (only while there is a screen), kAudioTab (only while
    /// the Audio tab is there); a tab that isn't there is ignored
    void SetTab(int tab);
    int GetTab() const;

    HWND GetHwnd() const { return hwnd; }

    /// Render flyout contents to a PNG file (testing aid); with `menu`, that menu drawn open from
    /// the settings button (the menu's own items, laid out as Windows 11 draws a menu)
    /// (`high_contrast`: in the high-contrast colors, with this PC's system colors)
    bool RenderPreview(const wchar_t* path, UINT dpi, bool dark, HMENU menu = nullptr, bool high_contrast = false);
    /// What a screen reader is told of the page that shows, a line for each control, in UTF-8 (testing aid)
    std::string ReadOut() const;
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
