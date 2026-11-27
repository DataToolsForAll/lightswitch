#ifndef LIGHTINGPANEL_HPP_
#define LIGHTINGPANEL_HPP_

#include "FlyoutUI.hpp"
#include "lighting/Lighting.hpp"

#include <array>
#include <functional>
#include <map>
#include <string>
#include <vector>

/**
 * The "Lighting" page of the flyout: one master switch and the main look (colour, effect,
 * brightness, speed); then the groups made from what was found, each with a switch and a colour
 * swatch; a group opens to its devices and zones, each with its own switch.
 *
 * Keyboard: the flyout walks the page's controls with Tab / the arrow keys (FocusCount,
 * SetFocus); Space or Enter presses the focused control, Left / Right move a slider or step
 * through choices.
 */
class LightingPanel
{
public:
    struct Callbacks
    {
        std::function<void()> relayout;   ///< Content height may have changed
        std::function<void()> invalidate; ///< Needs repaint
        std::function<void()> open_setup; ///< "Lighting setup..." clicked
        std::function<void()> install_openrgb; ///< "Install OpenRGB" clicked (asks the user first)
        /// "Presets" clicked: show the presets menu below this point (panel coordinates)
        std::function<void(float x, float y)> show_presets;
    };

    LightingPanel(lighting::Engine& engine, Callbacks callbacks);
    ~LightingPanel();

    /// Lay out for the given width; returns the content height. Coordinates start at y = 0.
    float Layout(float width);
    void Draw(const UiContext& ui);

    void MouseMove(float x, float y);
    void MouseLeave();
    /// Returns true if the press started an interaction (capture the mouse)
    bool LButtonDown(float x, float y);
    void LButtonUp(float x, float y);
    /// Returns true if the wheel was used (over a slider)
    bool Wheel(float x, float y, int delta);
    bool IsDragging() const { return drag >= 0; }
    /// Engine status changed (devices appeared/disappeared)
    void OnStatusChanged();
    /// Design aid (--render-flyout): every group open
    void ExpandAll(bool on);

    // Keyboard
    int FocusCount() const;
    /// -1: none
    void SetFocus(int index, bool show);
    /// Where the focused control is (to scroll it into view)
    D2D1_RECT_F FocusRect(int index) const;
    /// Space / Enter on the focused control
    void KeyActivate(int index);
    /// Left / Right (+-1), Page Up / Down (+-10), Home / End (-1000 / +1000) on the focused
    /// control; false when it isn't something that steps
    bool KeyStep(int index, int delta);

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
        Hue,
        Shade, ///< the colour from dark through its pure form to white
        Effect,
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
        Rescan,
        UseParent,
        StartOpenRGB,
        InstallOpenRGB,
        DynamicLightingSettings,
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
        bool secondary = false; ///< captions in a quieter colour, notices as warnings
    };

    lighting::Engine& engine;
    Callbacks callbacks;
    std::vector<Element> elements;
    lighting::Status status;
    lighting::Look main_look;
    std::array<std::optional<lighting::Look>, lighting::GroupCount> group_looks;
    std::array<bool, lighting::GroupCount> expanded {};
    Scope editor_scope = Scope::None;   ///< a group's or zone's colour editor is open
    lighting::Group editor_group = lighting::Group::Other;
    std::string editor_key;
    int backlight = 80;
    float width = 360.f;
    float height = 0.f;

    int hover = -1;
    int pressed = -1;
    int drag = -1;
    int wheel_accum = 0;
    /* A colour made very dark or very light no longer says which hue it came from. The hue
     * and saturation a colour was made with are kept per editor (while its colour is still
     * that one), so the shade slider comes back from white or near black to the same colour. */
    struct ShadeBase
    {
        uint32_t color;
        float hue, saturation;
    };
    std::map<std::string, ShadeBase> shade_base;
    int focus = -1;
    bool show_focus = false;

    // For laying out wrapped notices: a text format of the panel's own
    IDWriteFactory* dwrite = nullptr;
    IDWriteTextFormat* fmt_wrap = nullptr;

    void Refresh();
    float NoticeHeight(const std::wstring& text, float w);
    void AddNotice(float& y, const std::wstring& text, bool warning, Action action = Action::None,
                   const std::wstring& button = {});
    void AddEditor(float& y, Scope scope, lighting::Group group, const std::string& key, float left, float right,
                   bool with_brightness);
    void AddGroup(float& y, lighting::Group group);
    int HitTest(float x, float y) const;
    std::vector<int> Focusable() const;

    lighting::Look LookOf(Scope scope, lighting::Group group, const std::string& key) const;
    void ApplyLook(Scope scope, lighting::Group group, const std::string& key, const lighting::Look& look);
    const lighting::DeviceView* FindDevice(const std::string& key) const;
    const lighting::ZoneView* FindZone(const std::string& key) const;
    void DragTo(const Element& e, float x);
    /// Hue (-1: a grey), saturation and lightness of an editor's colour
    void ColorParts(const Element& e, uint32_t color, float& hue, float& saturation, float& lightness) const;
    /// The editor's colour with another hue (kept as light or dark as it is) or another shade (0..1)
    uint32_t WithHue(const Element& e, uint32_t color, float hue);
    uint32_t WithShade(const Element& e, uint32_t color, float position);
    void Activate(const Element& e);
    void Step(const Element& e, int delta);
    void Changed(bool relayout);
};

#endif // LIGHTINGPANEL_HPP_
