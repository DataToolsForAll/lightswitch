// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef AUDIOPANEL_HPP_
#define AUDIOPANEL_HPP_

#include "Audio.hpp"
#include "FlyoutPage.hpp"

#include <functional>
#include <memory>
#include <string>

/**
 * The "Audio" page: everything about sound one click from the notification area.
 *
 *  - Output: the volume of the default output device (named in the heading) and its mute
 *    button, its level, its enhancements and spatial sound; then every output device. A click on
 *    a device makes it the one sound plays through (Windows' default device). Each row says which
 *    device is the default for audio and which for communications, shows its level while sound
 *    goes through it and marks it muted; its glyph mutes it (any device, in one click); its phone button makes it (or no longer) the default
 *    communications device; its "…" menu sets or unsets either default, mutes it, switches
 *    enhancements and spatial sound, disables it and opens its Windows properties. The second line of a row is the device's adapter (what tells two
 *    "Speakers" apart) and what it is doing. Devices that can't be used now (disabled, or
 *    nothing plugged into their jack) fold into one line under the others; opened, a disabled one
 *    has Enable, an unplugged one its menu (to disable it).
 *  - Input: the same for microphones (mute button: the microphone).
 *  - Volume mixer: each app playing sound, its volume and its mute.
 *  - At the foot: Windows' Sound settings, and moving the page to its own notification icon (in
 *    the Lightswitch flyout) or back into Lightswitch (in the audio icon's flyout).
 *
 * It lives either as a tab of the Lightswitch flyout (Host::Tab) or as the whole flyout of the
 * audio notification icon (Host::Tray).
 */
/// A device's name as its row on the Audio page shows it: the hardware ("Arctis Nova Pro
/// Wireless") where Windows' own name only says what kind of device it is ("Headphones")
std::wstring DeviceRowName(const audio::Device& d, const std::vector<audio::Device>& same_flow);

class AudioPanel : public FlyoutPage
{
public:
    enum class Host
    {
        Tab,  ///< a tab of the Lightswitch flyout (its pop-out button is on the tab itself)
        Tray, ///< the audio icon's own flyout: the foot offers "Back into Lightswitch"
    };

    struct Callbacks
    {
        std::function<void()> relayout;   ///< Content height may have changed
        /// Content height may have changed by itself (apps came or went), not by the user: the
        /// host keeps what is on screen in place (where unset: relayout)
        std::function<void()> relayout_in_place;
        std::function<void()> invalidate; ///< Needs repaint
        /// Page coordinates (DIPs) to a screen point (pixels), for menus
        std::function<POINT(float x, float y)> to_screen;
        /// The window menus and dialogs belong to (the flyout)
        std::function<HWND()> owner;
        /// The flyout hides (before a Windows window opens)
        std::function<void()> hide;
        /// Host::Tray: move it back into the Lightswitch flyout
        std::function<void()> move_back;
    };

    AudioPanel(audio::Service& service, Host host, Callbacks callbacks);
    ~AudioPanel() override;
    AudioPanel(const AudioPanel&) = delete;
    AudioPanel& operator=(const AudioPanel&) = delete;

    /// The service has new state (after Service::Update or Refresh)
    void OnAudioChanged();

    // FlyoutPage
    float Layout(float width) override;
    void Draw(const UiContext& ui) override;
    void MouseMove(float x, float y) override;
    void MouseLeave() override;
    bool LButtonDown(float x, float y) override;
    void LButtonUp(float x, float y) override;
    bool RButtonUp(float x, float y) override;
    bool MButtonUp(float x, float y) override;
    bool Wheel(float x, float y, int delta) override;
    std::wstring TipAt(float x, float y) const override;
    int FocusCount() const override;
    void SetFocus(int index, bool show) override;
    int FocusAfterLayout() const override;
    D2D1_RECT_F FocusRect(int index) const override;
    void KeyActivate(int index) override;
    bool KeyMenu(int index) override;
    bool KeyDelete(int index) override;
    bool KeyStep(int index, int delta) override;
    std::vector<reader::Item> Describe() const override;
    bool WantsTicks() const override { return true; }
    bool Tick() override;
    void Shown(bool visible) override;
    void DiscardResources() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

#endif // AUDIOPANEL_HPP_
