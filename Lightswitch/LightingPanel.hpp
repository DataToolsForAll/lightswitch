// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#ifndef LIGHTINGPANEL_HPP_
#define LIGHTINGPANEL_HPP_

#include "ColorTools.hpp"
#include "FlyoutPage.hpp"
#include "FlyoutUI.hpp"
#include "lighting/Lighting.hpp"
#include "lighting/SameNames.hpp"

#include <array>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

/**
 * The "Lighting" page of the flyout: one master switch and the main look (color, effect,
 * brightness, speed); then the groups made from what was found, each with a switch and a color
 * swatch; a group opens to its devices and zones, each with its own switch.
 *
 * Keyboard: the flyout walks the page's controls with Tab / the arrow keys (FocusCount,
 * SetFocus); Space or Enter presses the focused control, Left / Right move a slider or step
 * through choices.
 */
class LightingPanel : public FlyoutPage
{
public:
    struct Callbacks
    {
        std::function<void()> relayout;   ///< Content height may have changed
        std::function<void()> invalidate; ///< Needs repaint
        std::function<void()> open_setup; ///< "Lighting setup..." clicked
        std::function<void()> open_smart_lights;
        /// The lighting icon's flyout: "Back into Lightswitch" at the foot (none where unset)
        std::function<void()> move_back;
        std::function<void()> install_openrgb; ///< "Install OpenRGB" clicked (asks the user first)
        /// "Close it"/"Close them" clicked on a program's notice (its place in
        /// vendor_programs::Table(); asks the user first)
        std::function<void(size_t program)> close_programs;
        /// "Scenes" clicked: show the scenes menu below this point (panel coordinates)
        std::function<void(float x, float y)> show_presets;
        /// A saved-color slot was right-clicked: show its menu below this point (panel
        /// coordinates) and return 1 (save the current color in it), 2 (empty it) or 0
        std::function<int(float x, float y, bool filled)> slot_menu;
        /// A zone's "more" button: show its menu below this point and return what was chosen:
        /// 1 identify, 2 the number of LEDs, 3 split into parts, 0 nothing. `actions` says
        /// which of them the zone has (bit 0, 1, 2). 4: the colors of its keys or LEDs (bit 3; with
        /// bit 4 they are keys, with bit 5 some have a color).
        std::function<int(float x, float y, unsigned actions)> zone_menu;
        /// Open the devices window at this zone (its LED count, or its Split dialog)
        std::function<void(const std::string& zone_key, bool split)> zone_setup;
        /// Open the Key colors window for this zone
        std::function<void(const std::string& zone_key)> key_colors;
    };

    LightingPanel(lighting::Engine& engine, Callbacks callbacks);
    ~LightingPanel() override;

    /// Lay out for the given width; returns the content height. Coordinates start at y = 0.
    float Layout(float width) override;
    void Draw(const UiContext& ui) override;

    void MouseMove(float x, float y) override;
    void MouseLeave() override;
    /// Returns true if the press started an interaction (capture the mouse)
    bool LButtonDown(float x, float y) override;
    void LButtonUp(float x, float y) override;
    /// Returns true if there was something to open a menu for (a saved-color slot)
    bool RButtonUp(float x, float y) override;
    /// A middle click on a saved-color slot: the current color goes into it, or, when it
    /// holds that color already, the slot is emptied. Returns true if a slot was hit
    bool MButtonUp(float x, float y) override;
    /// Returns true if the wheel was used (over a slider)
    bool Wheel(float x, float y, int delta) override;
    bool IsDragging() const { return drag >= 0; }
    /// A line of help for what is at this point (a tooltip); empty where none is needed
    std::wstring TipAt(float x, float y) const override;
    /// Engine status changed (devices appeared/disappeared)
    void OnStatusChanged();
    /// Whether this PC has, or has had, lighting (see Availability.hpp). One that never had is told
    /// so, without colors and effects that would do nothing.
    void SetLightsSeen(bool yes) { lights_seen = yes; }
    /// Design aid (--render-flyout): every group open
    void ExpandAll(bool on);

    // Keyboard
    int FocusCount() const override;
    /// -1: none
    void SetFocus(int index, bool show) override;
    int FocusAfterLayout() const override { return focus_after; }
    /// Where the focused control is (to scroll it into view)
    D2D1_RECT_F FocusRect(int index) const override;
    /// Space / Enter on the focused control
    void KeyActivate(int index) override;
    /// The menu key and Delete on the focused control; false when it has no use for them
    bool KeyMenu(int index) override;
    bool KeyDelete(int index) override;
    /// Left / Right (+-1), Page Up / Down (+-10), Home / End (-1000 / +1000) on the focused
    /// control; false when it isn't something that steps
    bool KeyStep(int index, int delta) override;
    std::vector<reader::Item> Describe() const override;

private:
    enum class Kind
    {
        Card,
        Notice,
        Button,
        Name,
        Caption,
        Chevron,
        Toggle,
        Slider,
        Value,
        Icon,
        ColorDot,
        Swatch,
        CustomSlot, ///< a color the user saved, or an empty slot for one
        PaletteColor, ///< a color of the ready-made palette that is shown in place of the saved colors
        PalettePrev,  ///< the row under the base colors: the saved colors, or one of the palettes
        PaletteNext,
        PaletteName,
        Follow,     ///< on a line that shows something else than the main look: back to that
        Lights,     ///< the colors of a zone's single keys or LEDs (index 1: keys; on: some have one)
        More,       ///< a zone's "…": identify, LED count, split (index: which it has)
        ColorPick,  ///< which of a look's two colors the editor works on (index 0: first, 1: second)
        Hue,
        Saturation, ///< the color from white to its full form
        Effect,
        HeatSource, ///< Heat follows the graphics card (index 0) or the CPU (1)
        Link,
        Separator,
        ModePrev,
        ModeNext,
        ModeName,
    };
    enum class Field
    {
        None,
        Brightness,
        Speed,
        Backlight,
        HeatCool, ///< Heat: the first color at this temperature and below
        HeatHot,  ///< ... the second color at this one and above
    };
    enum class Scope
    {
        None,
        Master,  ///< the master switch / the main look
        Group,
        Device,
        Zone,
    };
    enum class Action
    {
        None,
        Setup,
        Presets,
        Rescan,     ///< look for every lighting device again (a notice's button)
        UseParent,
        MoveBack, ///< "Back into Lightswitch"
        SmartLights, ///< the window with the lights on the home network
        StartOpenRGB,
        InstallOpenRGB,
        DynamicLightingSettings,
        MatchAll,  ///< every group and zone shows the main look again
        UndoMatch, ///< ... and back, right after it
        SwitchOnAll,   ///< every device that can be driven (offered while none is on)
        ClosePrograms, ///< "Close them" (asks the user first)
    };

    struct Element
    {
        Kind kind;
        D2D1_RECT_F rect;
        Scope scope = Scope::None;
        lighting::Group group = lighting::Group::Other;
        std::string key;     ///< device or zone key
        Field field = Field::None;
        int index = 0;       ///< swatch / effect index
        Action action = Action::None;
        std::wstring text;
        bool enabled = true;
        bool interactive = false;
        bool on = false;     ///< toggles
        bool secondary = false; ///< captions in a quieter color, notices as warnings
    };

    lighting::Engine& engine;
    Callbacks callbacks;
    std::vector<Element> elements;
    lighting::Status status;
    bool lights_seen = true;
    lighting::Look main_look;
    std::array<std::optional<lighting::Look>, lighting::GroupCount> group_looks;
    std::array<bool, lighting::GroupCount> expanded {};
    /// The devices with several zones that were opened or closed by hand (FoldId). The others are
    /// open with a few zones and closed with many.
    std::map<std::string, bool> zones_shown;
    void ClearKeyColors(const std::string& zone_key);
    static std::string FoldId(lighting::Group group, const std::string& device);
    bool ZonesShown(lighting::Group group, const lighting::DeviceView& device) const;
    Scope editor_scope = Scope::None;   ///< a group's or zone's color editor is open
    lighting::Group editor_group = lighting::Group::Other;
    std::string editor_key;
    int backlight = 80;
    float width = 360.f;
    float height = 0.f;

    int hover = -1;
    int pressed = -1;
    int drag = -1;
    int wheel_accum = 0;
    /* A color is a base color mixed with white. Which base, a color alone doesn't always
     * say (white says nothing at all): what an editor made its color from is kept while its
     * color is still that one, so the saturation slider comes back from white to the same
     * color. */
    using Tint = color_tools::Tint;
    struct TintMemo
    {
        uint32_t color;
        Tint tint;
    };
    std::map<std::string, TintMemo> tint_memo;
    lighting::CustomColors custom_colors; ///< the same in every editor
    lighting::HeatSource heat_source = lighting::HeatSource::Gpu;
    lighting::HeatRange heat_range;
    static float HeatT(int celsius);
    void SetHeat(Field field, int celsius);
    int palette = 0;                      ///< what the row under the base colors shows: 0 the saved colors
    /// The editors that work on their look's second color (Gradient and Heat have two)
    std::set<std::string> on_second;
    int focus = -1;
    int focus_after = kFocusUntracked; ///< see FocusAfterLayout
    bool key_press = false;            ///< the change under way is what a key on this page asked for
    int pressed_stop = -1;             ///< the button the keyboard pressed last, while the focus is still on it
    bool show_focus = false;

    // For laying out wrapped notices: a text format of the panel's own
    IDWriteFactory* dwrite = nullptr;
    IDWriteTextFormat* fmt_wrap = nullptr;

    void Refresh();
    float LineWidth(const std::wstring& text);
    float NoticeHeight(const std::wstring& text, float w);
    void AddNotice(float& y, const std::wstring& text, bool warning, Action action = Action::None,
                   const std::wstring& button = {});
    void AddEditor(float& y, Scope scope, lighting::Group group, const std::string& key, float left, float right,
                   bool with_brightness);
    void AddGroup(float& y, lighting::Group group);
    int HitTest(float x, float y) const;
    std::vector<int> Focusable() const;
    std::wstring WhoFor(const Element& e) const;

    lighting::Look LookOf(Scope scope, lighting::Group group, const std::string& key) const;
    void ApplyLook(Scope scope, lighting::Group group, const std::string& key, const lighting::Look& look);
    /// The brightness alone: a group or zone goes on following its parent's colors
    void ApplyLevel(Scope scope, lighting::Group group, const std::string& key, int percent);
    /// The only zone there is to color in a group (one keyboard, say): the group and it are the same
    /// lights, so their two editors work on one look, the group's. Null with none or several.
    const lighting::ZoneView* SoleZone(lighting::Group group) const;
    /// The scope an editor works on: the group for its sole zone
    void Unite(Scope& scope, lighting::Group& group, std::string& key) const;
    std::string IdOf(const Element& e) const;
    /// Whether a line shows something else than what it follows. A group's: also when only a light in it does.
    bool Differs(Scope scope, lighting::Group group, const std::string& key) const;
    /// Whether anything in a group, not only the group itself, has colors of its own
    bool ColorsInside(lighting::Group group) const;
    /// Every line that differs, to tell when their buttons come or go
    std::string Differing() const;
    /// A line gives up its own look, and a group or device those of its lights
    void FollowMain(Scope scope, lighting::Group group, const std::string& key);
    /// A sole zone's own look goes: its group's shows it from now on
    void DropSoleZoneLook(lighting::Group group);
    /// Whether an editor's group or zone has a look of its own to give up
    bool HasOwnLook(Scope scope, lighting::Group group, const std::string& key) const;
    /// Whether an editor's group or zone has colors of its own, not only a brightness
    bool HasOwnColors(Scope scope, lighting::Group group, const std::string& key) const;
    const lighting::DeviceView* FindDevice(const std::string& key) const;
    const lighting::ZoneView* FindZone(const std::string& key) const;
    void DragTo(const Element& e, float x);
    /// Which of the look's colors this editor's swatches and bars work on, and its memo key
    bool OnSecond(const Element& e, const lighting::Look& look) const;
    uint32_t Edited(const Element& e, const lighting::Look& look) const { return OnSecond(e, look) ? look.color2 : look.color; }
    void SetEdited(const Element& e, lighting::Look& look, uint32_t color) const;
    std::string MemoId(const Element& e) const;
    /// The base an editor's color is made from, and how much of it
    Tint TintOf(const Element& e, uint32_t color) const;
    /// The editor's color on another base from the color bar, or with another amount (0..1)
    uint32_t WithHue(const Element& e, uint32_t color, float hue);
    uint32_t WithAmount(const Element& e, uint32_t color, float amount);
    /// A swatch or a saved color was chosen: it is the base, at 100%
    void UseBase(const Element& e, uint32_t color);
    void SetSlot(int slot, std::optional<uint32_t> color);
    void StepPalette(int delta);
    void SlotMenu(const Element& e);
    void ZoneMenu(const Element& e);
    void Activate(const Element& e);
    void Step(const Element& e, int delta);
    void Changed(bool relayout);
};

#endif // LIGHTINGPANEL_HPP_
