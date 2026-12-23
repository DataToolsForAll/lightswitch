// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "AudioPanel.hpp"

#include "AudioChoices.hpp"
#include "Lang.hpp"
#include "LangUse.hpp"
#include "Modal.hpp"
#include "NovaLiteProtocol.hpp"
#include "Settings.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

using audio::Device;
using audio::Flow;
using audio::Role;
using audio::State;

static constexpr float pad_x = 16.f;
static constexpr float thumb_outer = 10.f;
static constexpr float section_gap = 12.f;
/// A section's card: its padding above and below what it holds, and the space between two
static constexpr float card_pad = 6.f;
static constexpr float card_gap = 10.f;
static constexpr float heading_h = 34.f;
static constexpr float master_h = 36.f;
/// The most a master row gives the name of the device in use (longer ones are trimmed)
static constexpr float master_name_max = 150.f;
static constexpr float effect_h = 36.f;
static constexpr float chip_h = 24.f;
static constexpr float chip_radius = 6.f;
static constexpr float device_h = 44.f;
static constexpr float fold_h = 32.f;
static constexpr float app_h = 52.f;
static constexpr float button = 28.f;
static constexpr float foot_h = 24.f;
/// Where the text of a row and the rails of the sliders start: right of the glyph column
static constexpr float text_left = pad_x + 40.f;
/// What the buttons and values at the right keep from the edge
static constexpr float right_inset = 4.f;
/// How long a value just set here is shown in place of what Windows reports (it follows a moment later)
static constexpr ULONGLONG override_ms = 700;
/// A level below this is silence: no bar
static constexpr float level_floor = 0.01f;

// Glyphs in "Segoe Fluent Icons" / "Segoe MDL2 Assets"
static constexpr wchar_t glyph_speakers[] = L"";
static constexpr wchar_t glyph_headphones[] = L"";
static constexpr wchar_t glyph_microphone[] = L"";
static constexpr wchar_t glyph_microphone_off[] = L"";
static constexpr wchar_t glyph_display[] = L"";
static constexpr wchar_t glyph_mute[] = L"";
static constexpr wchar_t glyph_calls_on[] = L"\ue626"; // a filled phone: the default communications device
static constexpr wchar_t glyph_calls_off[] = L"\ue717"; // Phone (outline): not the default communications device
static constexpr wchar_t glyph_default_on[] = L"\ue735"; // FavoriteStarFill: the default device
static constexpr wchar_t glyph_default_off[] = L"\ue734"; // FavoriteStar (outline): not the default device
static constexpr wchar_t glyph_more[] = L"";
static constexpr wchar_t glyph_app[] = L"";
static constexpr wchar_t glyph_chevron_left[] = L"";
static constexpr wchar_t glyph_chevron_right[] = L"";
static constexpr wchar_t glyph_chevron_down[] = L"";
static constexpr wchar_t glyph_chevron_up[] = L"";
static constexpr wchar_t glyph_check[] = L"\ue73e"; // CheckMark

static const wchar_t* VolumeGlyph(int volume, bool muted)
{
    if (muted)
        return glyph_mute;
    if (volume <= 0)
        return L"";
    if (volume <= 33)
        return L"";
    if (volume <= 66)
        return L"";
    return L"";
}

static const wchar_t* KindGlyph(const Device& d)
{
    switch (d.kind) {
    case audio::Kind::Speakers:
        return glyph_speakers;
    case audio::Kind::Headphones:
        return glyph_headphones;
    case audio::Kind::Headset:
        // (the headset glyph is the calls button's: a headset device shows the headphones)
        return glyph_headphones;
    case audio::Kind::Microphone:
        return glyph_microphone;
    case audio::Kind::Display:
        return glyph_display;
    default:
        return d.flow == Flow::Output ? glyph_speakers : glyph_microphone;
    }
}

namespace {

/// Minimal COM pointer
template<typename T>
struct Com
{
    T* p = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    Com(Com&& o) noexcept : p(o.p) { o.p = nullptr; }
    Com& operator=(Com&& o) noexcept
    {
        if (this != &o) {
            Reset();
            p = o.p;
            o.p = nullptr;
        }
        return *this;
    }
    ~Com() { Reset(); }
    void Reset()
    {
        if (p) {
            p->Release();
            p = nullptr;
        }
    }
    T** Put()
    {
        Reset();
        return &p;
    }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

enum class Kind
{
    Heading,      ///< a section's name; interactive where it folds the section (the mixer; `on`: open)
    Message,      ///< a line of text (nothing to show, Windows Audio not running)
    MasterMute,   ///< the default device's mute button
    MasterSlider, ///< ... its volume
    MasterValue,
    MasterName,   ///< after the slider's value: the device it acts on (the one in use)
    Level,        ///< a device row's level bar
    Enhancements, ///< the default device's enhancements: a button that switches them on or off
    Spatial,      ///< ... its spatial sound: a button with a menu of the formats
    Device,       ///< a device row: a click makes it the default device
    DeviceMute,   ///< a device row's glyph, where it has a volume: mutes it (any device, in one click)
    Use,          ///< the default device, or not (a star)
    Phone,        ///< the default communications device, or not
    More,         ///< the device's menu
    Enable,       ///< a disabled device's "Enable"
    Fold,         ///< "Disabled (3)": shows or hides the devices that can't be used now
    ShowAll,      ///< under the devices: "2 more devices", or back to only the one in use (`on`: all shown)
    AppName,
    AppCaption,   ///< the device an app plays on, where that isn't the default output
    AppMute,      ///< the app's icon: a button
    AppSlider,
    AppValue,
    Card,         ///< a section's background: Output, Input, the mixer
    HeadsetInfo,  ///< Nova Lite's headset: a line of text (a row's name; "Headset off")
    Battery,      ///< ... a battery: its icon filled to `index` percent, then `text` ("Headset 88%"); `on` charging
    ChoiceWell,   ///< ... the track a choice's segments sit in
    Choice,       ///< ... one segment (`id` "anc" or "sidetone", `index` its value, `on` chosen)
    Foot,         ///< "Sound settings", and in the audio icon's flyout "Back into Lightswitch"
};

enum class Action
{
    None,
    SoundSettings,
    MoveBack,
};

struct Element
{
    Kind kind;
    D2D1_RECT_F rect;
    Flow flow = Flow::Output;
    std::wstring id; ///< the device's id, or the app's key
    std::wstring text;
    std::wstring line;   ///< a device row's adapter, after its name (from `split` on)
    std::wstring status; ///< ... and its second line: the device's state or roles
    float split = 0.f;
    const wchar_t* glyph = nullptr;
    Action action = Action::None;
    int index = 0;
    float edge = 0.f; ///< a device row: where its text column ends (its buttons begin)
    bool enabled = true;
    bool interactive = false;
    bool on = false;   ///< a device row: the default device (the selected row); a fold: open
    bool off = false;  ///< a device row: the device can't be used (disabled, or nothing plugged in)
    bool glyph_button = false; ///< a device row: its glyph is its mute button's (Kind::DeviceMute), drawn there
    bool lifted = false; ///< a device row: being dragged to another place, drawn over the others
    bool busy = false; ///< spatial sound: a change is under way (greyed, no input; keeps its focus)
};

/// A volume or mute just set here, shown until Windows reports it back
struct Override
{
    int volume = -1;
    int muted = -1;
    ULONGLONG until = 0;
};

/// A spatial sound change Windows refused, shown where spatial sound is set until the flyout
/// hides or another change starts. Kept here, not per page: the service hands it out once, and
/// both pages (the Lightswitch flyout's and the audio icon's) are told of every change, the one
/// on screen not necessarily first.
struct Refusal
{
    std::wstring id;
    std::wstring reason;
};
Refusal spatial_refusal;

/// Compares names the way the service sorts devices: case ignored, numbers by value
int CompareNames(const std::wstring& a, const std::wstring& b)
{
    int result = CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS, a.c_str(),
                                 int(a.size()), b.c_str(), int(b.size()), nullptr, nullptr, 0);
    if (result == 0)
        return _wcsicmp(a.c_str(), b.c_str());
    return result - CSTR_EQUAL;
}

/**
 * Whether a device's name only says what kind of device it is ("Speakers", "Headphones",
 * "Microphone"), which its glyph already shows: Windows' usual names for a jack, in English, and
 * any name another device in the same direction has too (Windows' names in another language).
 */
bool GenericName(const Device& d, const std::vector<Device>& same_flow)
{
    static const wchar_t* const generic[] = {
        L"Speakers", L"Speaker", L"Headphones", L"Headphone", L"Earphones", L"Headset", L"Headset Earphone",
        L"Headset Microphone", L"Microphone", L"Microphone Array", L"External Microphone", L"Line", L"Line In",
        L"Line Out", L"Hands-Free", L"Hands-Free AG Audio", L"Speakers/Headphones",
    };
    for (const wchar_t* name : generic)
        if (_wcsicmp(d.name.c_str(), name) == 0)
            return true;
    for (const auto& other : same_flow)
        if (other.id != d.id && CompareNames(other.name, d.name) == 0)
            return true;
    return false;
}

/// Whether a device is called by its hardware: its name says only its kind, and no other device
/// is on that hardware
bool NamedByHardware(const Device& d, const std::vector<Device>& same_flow)
{
    return !d.adapter.empty() && GenericName(d, same_flow) && audio::choices::AloneOnHardware(d, same_flow);
}

int Rank(State state)
{
    switch (state) {
    case State::Active:
        return 0;
    case State::Unplugged:
        return 1;
    case State::Disabled:
        return 2;
    }
    return 2;
}

} // namespace

struct AudioPanel::Impl
{
    audio::Service& service;
    Host host;
    Callbacks callbacks;
    std::vector<Element> elements;
    float width = 400.f;
    float height = 0.f;

    int hover = -1;
    /// Where the mouse was last seen over the page (page DIPs), while it is there: a new layout
    /// highlights what is under it then, not the control the highlight was on, which may have moved
    bool pointer_in = false;
    float pointer_x = 0.f, pointer_y = 0.f;
    int pressed = -1;
    int drag = -1;
    int wheel_accum = 0;
    int focus = -1;
    bool show_focus = false;
    /// The control SetFocus last gave focus to, found again by what it is after a new layout
    /// (rows re-sort when a default moves, apps come and go), and its index then
    std::optional<Element> focused;
    int focus_after = -1;
    /// Whether the devices that can't be used now are shown, per direction (output, input)
    bool unfolded[2] = {};
    /// Sections folded to their heading (the setting "AudioFolded", shared by both pages): output
    /// and input then show only the device in use, the mixer nothing
    unsigned folded_sections = settings::GetAudioFolded();
    /// Whether the page is currently on screen (Shown)
    bool shown = false;
    /// False while the page is off screen: the levels Windows reported last are stale
    bool levels_live = true;
    /// This page asked the service to listen to the inputs (while it is on screen)
    bool listening = false;
    /// Snapshot availability and Nova Lite headset state as last laid out
    bool last_available = false;
    bool last_nova_lite = false;
    std::optional<nova::Headset> last_headset;
    unsigned ticks = 0;
    std::map<std::wstring, Override> overrides;
    /// Devices enabled or disabled here while the page is on screen, and the place their row had
    /// then (in the list, or in the fold) and the state it was sorted by. They keep that place
    /// until the page goes: otherwise an enabled device leaves the fold and the one above it moves
    /// down under the mouse, Enable button and all, and a second click enables that one too.
    struct Held
    {
        bool folded = false;
        State was = State::Active;
    };
    std::map<std::wstring, Held> in_place;
    /// Just after Enable or the phone button, until then: presses on any Enable, and on the row
    /// and buttons of that device (an Enable becomes the phone and "…" buttons), do nothing. A
    /// double-click arrives as two clicks, and the second must not do something else or undo the
    /// first. Empty id (after the fold's line let held rows go and the rows moved): presses on
    /// every device's row and buttons, and on the fold's lines, do nothing.
    ULONGLONG enable_guard_until = 0;
    std::wstring enable_guard_id;
    /// The order the usable devices are shown in, per direction (output, input): the service's as it
    /// was when the page came on screen or was last arranged, so that a click on a device, which can
    /// put it first in the service's, doesn't move its row
    std::vector<std::wstring> arranged[2];
    /// A device's row being dragged: the rows of both directions as they are meanwhile
    struct Reorder
    {
        int flow = 0;
        std::wstring id;
        std::wstring half; ///< the other half of a device with both an output and a microphone
        float grab = 0.f;  ///< where in the row it is held
        std::vector<std::wstring> before[2], rows[2];
    };
    std::optional<Reorder> reorder;
    /// Where a press on a device's row was, to tell a drag from a click
    float pressed_y = 0.f;
    /// Where each direction's usable devices are on the page, and which, as last laid out
    float rows_top[2] = {};
    std::vector<std::wstring> rows_shown[2];

    // Text formats of the page's own: for measuring while laying out, and the trimmed small lines
    Com<IDWriteFactory> dwrite;
    Com<IDWriteInlineObject> ellipsis;
    Com<IDWriteTextFormat> fmt_heading; ///< 18px semibold, leading, trimmed: a section's name
    Com<IDWriteTextFormat> fmt_label;  ///< 14px, leading, trimmed
    Com<IDWriteTextFormat> fmt_line;   ///< 12px, leading, trimmed
    Com<IDWriteTextFormat> fmt_trail;  ///< 12px, trailing, trimmed
    Com<IDWriteTextFormat> fmt_center; ///< 12px, centred, trimmed
    Com<IDWriteTextFormat> fmt_badge;  ///< icon font 10px, centred

    // The apps' icons, as bitmaps of the render target they were made for
    Com<IWICImagingFactory> wic;
    Com<ID2D1RenderTarget> icon_rt; ///< (held, so another target can't come at the same address)
    float icon_scale = 0.f;
    std::map<std::wstring, Com<ID2D1Bitmap>> icons;

    Impl(audio::Service& service, Host host, Callbacks callbacks)
        : service(service), host(host), callbacks(std::move(callbacks))
    {
        CreateFormats();
    }

    ~Impl()
    {
        if (listening)
            service.Listen(false);
        DiscardResources();
    }

    void DiscardResources()
    {
        icons.clear();
        icon_rt.Reset();
        icon_scale = 0.f;
    }

    //-----------------------------------------------------------------------
    // Resources

    IDWriteTextFormat* MakeFormat(const wchar_t* family, float size, DWRITE_TEXT_ALIGNMENT align, bool trim,
                                  DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL)
    {
        IDWriteTextFormat* fmt = nullptr;
        if (!dwrite
            || FAILED(dwrite->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                               DWRITE_FONT_STRETCH_NORMAL, size, lang::Locale(), &fmt)))
            return nullptr;
        fmt->SetTextAlignment(align);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (trim) {
            if (!ellipsis)
                dwrite->CreateEllipsisTrimmingSign(fmt, ellipsis.Put());
            DWRITE_TRIMMING trimming = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            fmt->SetTrimming(&trimming, ellipsis.p);
        }
        return fmt;
    }

    void CreateFormats()
    {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(dwrite.Put()))))
            return;
        const wchar_t* text_font = L"Segoe UI";
        const wchar_t* icon_font = L"Segoe MDL2 Assets";
        Com<IDWriteFontCollection> fonts;
        if (SUCCEEDED(dwrite->GetSystemFontCollection(fonts.Put(), FALSE)) && fonts) {
            UINT32 index = 0;
            BOOL exists = FALSE;
            fonts->FindFamilyName(L"Segoe UI Variable Text", &index, &exists);
            if (exists)
                text_font = L"Segoe UI Variable Text";
            exists = FALSE;
            fonts->FindFamilyName(L"Segoe Fluent Icons", &index, &exists);
            if (exists)
                icon_font = L"Segoe Fluent Icons";
        }
        fmt_heading.p = MakeFormat(text_font, 18.f, DWRITE_TEXT_ALIGNMENT_LEADING, true, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmt_label.p = MakeFormat(text_font, 14.f, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        fmt_line.p = MakeFormat(text_font, 12.f, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        fmt_trail.p = MakeFormat(text_font, 12.f, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
        fmt_center.p = MakeFormat(text_font, 12.f, DWRITE_TEXT_ALIGNMENT_CENTER, true);
        fmt_badge.p = MakeFormat(icon_font, 10.f, DWRITE_TEXT_ALIGNMENT_CENTER, false);
    }

    float Measure(const std::wstring& text, IDWriteTextFormat* fmt) const
    {
        if (!dwrite || !fmt || text.empty())
            return 0.f;
        Com<IDWriteTextLayout> layout;
        if (FAILED(dwrite->CreateTextLayout(text.c_str(), UINT32(text.size()), fmt, 1000.f, 100.f, layout.Put())))
            return 0.f;
        DWRITE_TEXT_METRICS m = {};
        layout->GetMetrics(&m);
        return m.widthIncludingTrailingWhitespace;
    }

    /// The app's icon as a bitmap of this render target; nullptr where it has none
    ID2D1Bitmap* AppBitmap(const UiContext& ui, const std::wstring& exe_path)
    {
        if (exe_path.empty() || !ui.rt)
            return nullptr;
        // Bitmaps belong to the target they were made on: the flyout also draws into WIC targets
        // for previews, and makes a new target when its device is lost
        if (ui.rt != icon_rt.p || ui.scale != icon_scale) {
            icons.clear();
            icon_rt.Reset();
            ui.rt->AddRef();
            icon_rt.p = ui.rt;
            icon_scale = ui.scale;
        }
        auto it = icons.find(exe_path);
        if (it != icons.end())
            return it->second.p;
        Com<ID2D1Bitmap>& slot = icons[exe_path]; // (an empty one too: not tried again every frame)
        int size = std::max(16, int(std::lround(20.f * ui.scale)));
        HICON icon = audio::AppIcon(exe_path, size);
        if (!icon)
            return nullptr;
        if (!wic
            && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                                       reinterpret_cast<void**>(wic.Put()))))
            return nullptr;
        Com<IWICBitmap> bitmap;
        Com<IWICFormatConverter> converter;
        if (FAILED(wic->CreateBitmapFromHICON(icon, bitmap.Put())) || FAILED(wic->CreateFormatConverter(converter.Put()))
            || FAILED(converter->Initialize(bitmap.p, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                            WICBitmapPaletteTypeMedianCut))
            || FAILED(ui.rt->CreateBitmapFromWicBitmap(converter.p, nullptr, slot.Put())))
            slot.Reset();
        return slot.p;
    }

    //-----------------------------------------------------------------------
    // What is shown: Windows' values, or the one just set here while Windows catches up

    static std::wstring DeviceKey(const std::wstring& id) { return L"d|" + id; }
    static std::wstring AppKey(const std::wstring& key) { return L"a|" + key; }

    const Override* LiveOverride(const std::wstring& key) const
    {
        auto it = overrides.find(key);
        return it != overrides.end() && GetTickCount64() < it->second.until ? &it->second : nullptr;
    }

    int ShownVolume(const std::wstring& key, int actual) const
    {
        const Override* o = LiveOverride(key);
        return o && o->volume >= 0 ? o->volume : actual;
    }

    bool ShownMuted(const std::wstring& key, bool actual) const
    {
        const Override* o = LiveOverride(key);
        return o && o->muted >= 0 ? o->muted != 0 : actual;
    }

    const audio::App* FindApp(const std::wstring& key) const
    {
        for (const auto& a : service.Get().apps)
            if (a.key == key)
                return &a;
        return nullptr;
    }

    /// What tells a device apart from others of the same name: "Speakers (Realtek(R) Audio)"
    static std::wstring Label(const Device& d) { return d.full_name.empty() ? d.name : d.full_name; }

    /// One sentence after another
    static std::wstring Sentences(const std::wstring& first, const std::wstring& next)
    {
        return lang::Fill(T(L"%1. %2"), { first, next }); // lang: two sentences, or a name and a sentence; neither has its full stop
    }

    /// A spatial format's name; the first is "off", which is ours to name
    static std::wstring SpatialName(const Device& d, size_t option)
    {
        return option == 0 ? std::wstring(TC(L"spatial sound", L"Off")) : d.spatial_options[option].name; // lang: in the menu of the formats
    }

    /// A name in a menu: its "&" isn't an access key
    static std::wstring ForMenu(const std::wstring& name)
    {
        std::wstring text;
        for (wchar_t ch : name)
            text += ch == L'&' ? std::wstring(L"&&") : std::wstring(1, ch);
        return text;
    }

    /// The device's Label by its id; empty where it is gone
    std::wstring LabelOf(const std::wstring& id) const
    {
        const Device* d = id.empty() ? nullptr : service.Find(id);
        return d ? Label(*d) : std::wstring();
    }

    /// An app's name; Windows' own sounds are ours to name
    static std::wstring AppName(const audio::App& a)
    {
        return a.system_sounds ? std::wstring(T(L"System sounds")) : a.name; // lang: Windows' own sounds, as the volume mixer calls them
    }

    /// An app and the device it plays on, whole: "Spotify on Speakers (Steam Streaming Speakers)"
    std::wstring AppOn(const std::wstring& key) const
    {
        const audio::App* a = FindApp(key);
        if (!a)
            return {};
        std::wstring device = LabelOf(a->device_id);
        return device.empty() ? AppName(*a) : lang::Fill(T(L"%1 on %2"), { AppName(*a), device }); // lang: an app and the sound device it plays on
    }

    /// Whether a device's volume is muted, as shown (false where it has none)
    bool DeviceMuted(const Device& d) const
    {
        return d.state == State::Active && d.has_volume && ShownMuted(DeviceKey(d.id), d.muted);
    }

    /// Whether a device row's glyph is its own mute button (Kind::DeviceMute)
    bool HasGlyphButton(const Device& d) const
    {
        return d.state == State::Active && d.has_volume && (d.default_audio || d.default_comms || DeviceMuted(d));
    }

    /// Whether any laid-out device row's mute-button eligibility changed since the last layout
    bool GlyphButtonsChanged() const
    {
        for (const auto& e : elements) {
            if (e.kind != Kind::Device)
                continue;
            const Device* d = service.Find(e.id);
            if (d && e.glyph_button != HasGlyphButton(*d))
                return true;
        }
        return false;
    }

    /// Whether Nova Lite's headset block or ownership changed since the last layout
    bool NovaChanged() const
    {
        const Device* def = service.Default(Flow::Output, Role::Audio);
        bool nova_lite = def && def->nova_lite;
        return nova_lite != last_nova_lite || (nova_lite && service.NovaHeadset() != last_headset);
    }

    /// Takes in a spatial change Windows refused, to show until the flyout hides
    void TakeRefusal()
    {
        std::wstring id, reason;
        if (service.TakeSpatialRefusal(id, reason))
            spatial_refusal = { std::move(id), std::move(reason) };
    }

    /// Why Windows refused the last spatial change on this device, while that is still shown;
    /// nullptr where there is nothing to say
    static const std::wstring* RefusalFor(const std::wstring& id)
    {
        if (id.empty() || spatial_refusal.id != id || spatial_refusal.reason.empty())
            return nullptr;
        return &spatial_refusal.reason;
    }

    /// Whether Windows is switching this device's spatial sound now (a change under way can be
    /// on any device: the default output's controls, or another one's menu)
    bool SwitchingSpatial(const std::wstring& id) const
    {
        return !id.empty() && service.SpatialPending() && service.SpatialPendingId() == id;
    }

    /// Before a device is enabled or disabled here: its row stays where it is (see `in_place`)
    void Hold(const std::wstring& id)
    {
        const Device* d = service.Find(id);
        if (!d || in_place.contains(id))
            return;
        in_place[id] = { d->state != State::Active, d->state };
    }

    /// Where a device's row goes: false in the list, true in the fold
    bool Folded(const Device& d) const
    {
        auto it = in_place.find(d.id);
        return it != in_place.end() ? it->second.folded : d.state != State::Active;
    }

    /// The state a device's row is sorted by: the one it had when it was enabled or disabled here
    State SortState(const Device& d) const
    {
        auto it = in_place.find(d.id);
        return it != in_place.end() ? it->second.was : d.state;
    }

    /// The level a device's meter shows, 0-1
    float ShownPeak(const Device* d) const
    {
        return levels_live && d && d->state == State::Active ? std::clamp(d->peak, 0.f, 1.f) : 0.f;
    }

    static bool IsApp(const Element& e)
    {
        return e.kind == Kind::AppSlider || e.kind == Kind::AppMute || e.kind == Kind::AppValue;
    }

    /// The volume and mute a slider, value or mute button shows; false where there is none
    bool Values(const Element& e, int& volume, bool& muted) const
    {
        if (IsApp(e)) {
            const audio::App* a = FindApp(e.id);
            if (!a)
                return false;
            volume = ShownVolume(AppKey(e.id), a->volume);
            muted = ShownMuted(AppKey(e.id), a->muted);
            return true;
        }
        const Device* d = e.id.empty() ? nullptr : service.Find(e.id);
        if (!d || d->state != State::Active || !d->has_volume)
            return false;
        volume = ShownVolume(DeviceKey(e.id), d->volume);
        muted = ShownMuted(DeviceKey(e.id), d->muted);
        return true;
    }

    void SetVolume(const Element& e, int volume)
    {
        int current = 0;
        bool muted = false;
        if (!Values(e, current, muted))
            return;
        volume = std::clamp(volume, 0, 100);
        bool app = IsApp(e);
        ULONGLONG now = GetTickCount64();
        Override& o = overrides[app ? AppKey(e.id) : DeviceKey(e.id)];
        if (now >= o.until)
            o = Override {};
        o.until = now + override_ms;
        if (volume != current) {
            o.volume = volume;
            if (app)
                service.SetAppVolume(e.id, volume);
            else
                service.SetVolume(e.id, volume);
        }
        // Moving the volume up unmutes, as Windows' own volume slider does
        if (muted && volume > 0 && volume != current) {
            o.muted = 0;
            if (app)
                service.SetAppMute(e.id, false);
            else
                service.SetMute(e.id, false);
        }
        Invalidate();
    }

    void ToggleMute(const Element& e)
    {
        int volume = 0;
        bool muted = false;
        if (!Values(e, volume, muted))
            return;
        bool app = IsApp(e);
        ULONGLONG now = GetTickCount64();
        Override& o = overrides[app ? AppKey(e.id) : DeviceKey(e.id)];
        if (now >= o.until)
            o = Override {};
        o.muted = muted ? 0 : 1;
        o.until = now + override_ms;
        if (app)
            service.SetAppMute(e.id, !muted);
        else
            service.SetMute(e.id, !muted);
        if (!app && GlyphButtonsChanged())
            RelayoutInPlace();
        else
            Invalidate();
    }

    void Invalidate()
    {
        if (callbacks.invalidate)
            callbacks.invalidate();
    }

    void Relayout()
    {
        if (callbacks.relayout)
            callbacks.relayout();
    }

    void RelayoutInPlace()
    {
        if (callbacks.relayout_in_place)
            callbacks.relayout_in_place();
        else
            Relayout();
    }

    /// After a change to devices, defaults or effects: read them back, so the page shows the
    /// result at once
    void Reread()
    {
        service.Refresh();
        Relayout();
    }

    /// Starts a change of spatial sound. Windows takes a moment; the service says when it is done
    /// (the page is laid out anew then), and meanwhile the controls show it is under way.
    void SetSpatial(const std::wstring& id, int option)
    {
        if (service.SetSpatial(id, option)) {
            // (a refusal said earlier is about the change before this one)
            spatial_refusal = {};
            Relayout();
        }
    }

    //-----------------------------------------------------------------------
    // Layout

    /// (the reference lasts until the next Add)
    Element& Add(Kind kind, const D2D1_RECT_F& rect)
    {
        Element e {};
        e.kind = kind;
        e.rect = rect;
        elements.push_back(std::move(e));
        return elements.back();
    }

    void AddMessage(float& y, const std::wstring& text)
    {
        Add(Kind::Message, D2D1::RectF(pad_x, y, width - pad_x, y + 28.f)).text = text;
        y += 28.f;
    }

    /// The default device's mute button, volume, value and level
    /// What a master row calls the device in use: its hardware ("Arctis Nova Pro Wireless"), the
    /// one thing that tells two "Speakers" apart; its name where it has none
    /// (or shares it with another device: "Headphones" beside "Speakers" on one sound chip)
    std::wstring MasterNameOf(const Device* def) const
    {
        if (!def)
            return T(L"No device");
        const auto& same_flow = def->flow == Flow::Output ? service.Get().outputs : service.Get().inputs;
        return !def->adapter.empty() && audio::choices::AloneOnHardware(*def, same_flow) ? def->adapter
            : !def->name.empty()                                                         ? def->name
                                                                                         : Label(*def);
    }

    /**
     * The default device's mute, volume and value, then after a dot its glyph and name in the
     * slider's color: "🔊 ━━━━━● 100 · 🎧 Arctis Nova Pro Wireless". The name's room is the
     * longer of the two sections' names (up to master_name_max), so both sliders end in line.
     */
    void AddMaster(float& y, Flow flow, const Device* def)
    {
        float right = width - pad_x;
        float cy = y + master_h / 2;
        std::wstring id = def ? def->id : std::wstring();
        bool usable = def && def->state == State::Active && def->has_volume;
        float name_w = 0.f;
        for (Flow f : { Flow::Output, Flow::Input })
            name_w = std::max(name_w, Measure(MasterNameOf(service.Default(f, Role::Audio)), fmt_line.p) + 1.f);
        name_w = std::min(name_w, master_name_max);
        // (the dot, then the glyph, then the name)
        float name_left = right - right_inset - name_w - 22.f - 14.f;
        float value_right = name_left;
        float value_left = value_right - 30.f;
        auto& mute = Add(Kind::MasterMute, D2D1::RectF(pad_x + 4.f, cy - 16.f, pad_x + 36.f, cy + 16.f));
        mute.flow = flow;
        mute.id = id;
        mute.interactive = true;
        mute.enabled = usable;
        float x0 = text_left + 8.f, x1 = value_left - 16.f;
        auto& slider = Add(Kind::MasterSlider, D2D1::RectF(x0, y, x1, y + master_h));
        slider.flow = flow;
        slider.id = id;
        slider.interactive = true;
        slider.enabled = usable;
        auto& value = Add(Kind::MasterValue, D2D1::RectF(value_left, y, value_right, y + master_h));
        value.flow = flow;
        value.id = id;
        value.enabled = usable;
        auto& name = Add(Kind::MasterName, D2D1::RectF(name_left, y, right - right_inset, y + master_h));
        name.flow = flow;
        name.id = id;
        name.text = MasterNameOf(def);
        name.glyph = def ? KindGlyph(*def) : nullptr;
        name.enabled = def != nullptr;
        y += master_h;
    }

    /// Enhancements and spatial sound of the default device, in its section's heading row (`y`:
    /// the row's top), from `left`: two buttons, Enhancements (on or off) and Spatial (a menu of
    /// the formats; outputs only). A button stays (greyed) where the device has no such setting,
    /// so nothing moves when another device becomes the default.
    void AddEffects(float y, float left, Flow flow, const Device& def)
    {
        float right = width - pad_x;
        float top = y + (effect_h - chip_h) / 2, bottom = top + chip_h;
        std::wstring enh = T(L"Enhancements"); // lang: a button: Windows' audio enhancements, on or off; max 14
        float enh_w = 10.f + 16.f + 6.f + Measure(enh, fmt_line.p) + 14.f;
        // (in a language with a long word for it, "Spatial" beside it keeps room for a few letters)
        if (float both = right - right_inset - left - 8.f; flow == Flow::Output)
            enh_w = std::min(enh_w, std::max(both - 150.f, both / 2));
        auto& e = Add(Kind::Enhancements, D2D1::RectF(left, top, left + enh_w, bottom));
        e.flow = flow;
        e.id = def.id;
        e.text = enh;
        e.on = def.has_enhancements && def.enhancements;
        e.interactive = true; // (greyed, still for its tooltip)
        e.enabled = def.has_enhancements;
        if (flow == Flow::Output) {
            int n = int(def.spatial_options.size());
            // While Windows restarts the device's audio for a change, or after it said no (the
            // format's app isn't installed or licensed): said in place, the reason in the tooltip
            std::wstring name = n <= 1                    ? std::wstring(T(L"none"))          // lang: after "Spatial: ": no spatial sound exists for this device; max 14
                : SwitchingSpatial(def.id)                ? std::wstring(T(L"switching…"))    // lang: after "Spatial: "; max 14
                : RefusalFor(def.id)                      ? std::wstring(T(L"not allowed"))   // lang: after "Spatial: "; max 14
                : def.spatial == 0                        ? std::wstring(T(L"off"))           // lang: after "Spatial: "; max 14
                : def.spatial > 0 && def.spatial < n      ? ShortSpatialName(def.spatial_options[def.spatial].name)
                                                          : std::wstring(T(L"unknown")); // lang: after "Spatial: "; max 14
            auto& sp = Add(Kind::Spatial, D2D1::RectF(e.rect.right + 8.f, top, right - right_inset, bottom));
            sp.flow = flow;
            sp.id = def.id;
            sp.text = lang::Fill(T(L"Spatial: %1"), { name }); // lang: a button: Windows' spatial sound; %1 is "off" or a format's name; max 14
            sp.interactive = true;
            sp.enabled = n > 1;
            sp.busy = service.SpatialPending();
        }
    }

    /// A spatial format's name as the button has room for it: "Windows Sonic" for "Windows Sonic
    /// for Headphones" (the menu and the tooltip have it whole)
    static std::wstring ShortSpatialName(const std::wstring& name)
    {
        const std::wstring tail = L" for Headphones";
        if (name.size() > tail.size() && name.compare(name.size() - tail.size(), tail.size(), tail) == 0)
            return name.substr(0, name.size() - tail.size());
        return name;
    }

    /// What a device row says after its adapter: why it can't be used, or the roles it has
    static std::wstring Status(const Device& d)
    {
        switch (d.state) {
        case State::Disabled:
            return T(L"Disabled"); // lang: a sound device
        case State::Unplugged:
            return T(L"Not plugged in"); // lang: a sound device
        case State::Active:
            break;
        }
        if (d.default_audio && d.default_comms)
            return T(L"Default, and for calls"); // lang: a sound device: the default one, also for calls
        if (d.default_audio)
            return T(L"Default"); // lang: a sound device: the default one
        if (d.default_comms)
            return T(L"Default for calls"); // lang: a sound device: the default one for calls
        return {};
    }

    void AddDevice(float& y, const Device& d)
    {
        float right = width - pad_x;
        float cy = y + device_h / 2;
        bool active = d.state == State::Active;
        bool disabled = d.state == State::Disabled;
        float more_left = right - right_inset - button;
        float phone_left = more_left - 4.f - button;
        float use_left = phone_left - 4.f - button;
        float enable_w = Measure(T(L"Enable"), fmt_center.p) + 24.f; // lang: a button: switches a sound device on in Windows; max 14
        float enable_left = right - right_inset - enable_w;
        // (a disabled device has Enable; one with nothing plugged in only its "…": it can't take calls)
        float text_right = (disabled ? enable_left : active ? use_left : more_left) - 6.f;

        auto& row = Add(Kind::Device, D2D1::RectF(pad_x, y, right, y + device_h));
        row.flow = d.flow;
        row.id = d.id;
        row.text = d.name.empty() ? d.full_name : d.name;
        row.glyph = KindGlyph(d);
        row.edge = text_right;
        row.interactive = true;
        row.on = active && d.default_audio;
        row.off = !active;
        /* The glyph is a mute button only where muting is what it's needed for: the devices in
         * use (the default, the one for calls: often a headset's microphone that isn't the default
         * the section's mute button acts on) and a muted one, to unmute it in place. On the
         * others a click on the glyph, as on the rest of the row, makes the device the one used;
         * they mute from their menu. */
        row.glyph_button = HasGlyphButton(d);
        /* First line: what the device is. Where its name only says the kind ("Speakers",
         * "Headphones": the glyph says that), the hardware it is on ("Arctis Nova Pro Wireless");
         * else, and where several devices are on that hardware, the name, then the hardware in
         * smaller text, trimmed where both don't fit, not the name. Second line: the state or
         * roles. (The tooltip has the full name.) */
        const auto& snap = service.Get();
        if (NamedByHardware(d, d.flow == Flow::Output ? snap.outputs : snap.inputs))
            row.text = d.adapter;
        std::wstring status = Status(d);
        // A spatial sound change (from its menu) on a device that isn't the default output, whose
        // controls aren't on the page: said here while Windows switches it, and where Windows
        // refused it until the flyout hides (the reason in the row's tooltip). After its roles,
        // not in their place: "Default for calls" stays.
        auto append = [&](const wchar_t* first, const wchar_t* after) {
            status = status.empty() ? std::wstring(first) : lang::Fill(after, { status });
        };
        if (active && !d.default_audio && SwitchingSpatial(d.id))
            append(T(L"Switching spatial sound"), T(L"%1 · switching spatial sound")); // lang: %1 is "Default for calls"
        if (active && !d.default_audio && RefusalFor(d.id))
            append(T(L"Spatial sound refused"), T(L"%1 · spatial sound refused")); // lang: %1 is "Default for calls"
        row.status = status;
        row.split = std::min(text_left + Measure(row.text, fmt_label.p) + 1.f, text_right);
        if (!d.adapter.empty() && row.text != d.adapter)
            row.line = L" · " + d.adapter;
        if (row.glyph_button) {
            // (After the row: it is hit first, so a click on it doesn't also make the device the
            // default.)
            auto& mute = Add(Kind::DeviceMute, D2D1::RectF(pad_x + 4.f, y, pad_x + 36.f, y + device_h));
            mute.flow = d.flow;
            mute.id = d.id;
            mute.glyph = KindGlyph(d);
            mute.on = active && d.default_audio;
            mute.interactive = true;
        }

        if (disabled) {
            auto& enable = Add(Kind::Enable, D2D1::RectF(enable_left, cy - button / 2, right - right_inset, cy + button / 2));
            enable.flow = d.flow;
            enable.id = d.id;
            enable.text = T(L"Enable");
            enable.interactive = true;
        } else {
            if (active) {
                auto& use = Add(Kind::Use, D2D1::RectF(use_left, cy - button / 2, use_left + button, cy + button / 2));
                use.flow = d.flow;
                use.id = d.id;
                use.on = d.default_audio;
                use.interactive = true;
                auto& phone = Add(Kind::Phone, D2D1::RectF(phone_left, cy - button / 2, phone_left + button, cy + button / 2));
                phone.flow = d.flow;
                phone.id = d.id;
                phone.on = d.default_comms;
                phone.interactive = true;
            }
            // (an unplugged device's menu: to disable it, its properties)
            auto& more = Add(Kind::More, D2D1::RectF(more_left, cy - button / 2, more_left + button, cy + button / 2));
            more.flow = d.flow;
            more.id = d.id;
            more.interactive = true;
            if (active) {
                // The level along the row's bottom edge, the width of the text column, while sound
                // goes through it (right under the adapter it read as the name's underline)
                auto& level = Add(Kind::Level, D2D1::RectF(text_left, y + device_h - 3.f, text_right, y + device_h - 1.f));
                level.flow = d.flow;
                level.id = d.id;
            }
        }
        y += device_h;
    }

    /// The bit of `folded_sections` for a section: output, input, the mixer
    static unsigned FoldBit(const std::wstring& section)
    {
        return section == L"output" ? 1u : section == L"input" ? 2u : 4u;
    }
    bool SectionOpen(const wchar_t* section) const { return (folded_sections & FoldBit(section)) == 0; }

    /// A section's heading: a button that folds the section (its arrow at the right end). The
    /// highlight reaches 8 to the left of the text, so the text stays in line with the page.
    void AddHeading(float& y, Flow flow, const wchar_t* section, const std::wstring& text, float row_h = heading_h)
    {
        auto& h = Add(Kind::Heading, D2D1::RectF(pad_x - 8.f, y, width - pad_x + 4.f, y + row_h));
        h.flow = flow;
        h.id = section;
        h.text = text;
        h.on = SectionOpen(section);
        h.interactive = std::wstring_view(section) == L"mixer"; // (Output and Input fold under their devices)
        y += row_h;
    }

    /// A section on a card of its own (8 DIPs in from the page's edges, the section's rows inside
    /// it at their usual places): the card first, so it is drawn under them
    template<typename F> void Carded(float& y, F add)
    {
        size_t card = elements.size();
        Add(Kind::Card, D2D1::RectF(pad_x - 8.f, y, width - pad_x + 8.f, y));
        float top = y;
        y += card_pad;
        add();
        y += card_pad;
        elements[card].rect = D2D1::RectF(pad_x - 8.f, top, width - pad_x + 8.f, y);
    }

    void AddSection(float& y, Flow flow, const std::vector<Device>& devices)
    {
        float right = width - pad_x;
        const Device* def = service.Default(flow, Role::Audio);
        const wchar_t* section = flow == Flow::Output ? L"output" : L"input";
        /* The heading, with the default device's effect buttons beside it (the device in use is
         * the one marked in the list below). The buttons start in one column for both sections,
         * past the longer of the two words. */
        float effects_left = pad_x + std::max(Measure(T(L"Output"), fmt_heading.p), Measure(T(L"Input"), fmt_heading.p)) + 14.f;
        float heading_top = y;
        AddHeading(y, flow, section, flow == Flow::Output ? T(L"Output") : T(L"Input"), effect_h); // lang: a heading: sound out (speakers), sound in (microphones); max 10
        if (def && def->state == State::Active)
            AddEffects(heading_top, effects_left, flow, *def);
        AddMaster(y, flow, def);
        if (flow == Flow::Output && def && def->nova_lite)
            AddHeadset(y);
        y += 4.f;
        if (devices.empty())
            AddMessage(y, flow == Flow::Output ? T(L"No output devices") : T(L"No input devices")); // lang: for sound
        /* Folded: only the device in use, with its calls button and menu, and under it a line
         * that shows the others. Open, the same line ends the list of usable devices. (Nothing to
         * fold where no other device can be used.) */
        int others = 0;
        for (const auto& d : devices)
            if (!Folded(d) && !(def && d.id == def->id))
                others++;
        auto add_show_all = [&](bool open) {
            auto& row = Add(Kind::ShowAll, D2D1::RectF(pad_x, y, right, y + fold_h));
            row.flow = flow;
            row.id = section;
            row.on = open;
            row.text = open ? std::wstring(T(L"Show only the device in use")) : TN(L"%1 more device|%1 more devices", others);
            row.interactive = true;
            y += fold_h;
        };
        // The service's order, except that a device enabled or disabled here keeps its place
        // and that the usable ones come in the order they were chosen or dragged to, then by name
        const int f = flow == Flow::Output ? 0 : 1;
        const auto& order = reorder ? reorder->rows[f] : arranged[f];
        std::vector<const Device*> rows;
        for (const auto& d : devices)
            rows.push_back(&d);
        std::stable_sort(rows.begin(), rows.end(), [&](const Device* a, const Device* b) {
            int ra = Rank(SortState(*a)), rb = Rank(SortState(*b));
            if (ra != rb)
                return ra < rb;
            if (ra == 0)
                if (size_t oa = audio::choices::RankOf(order, a->id), ob = audio::choices::RankOf(order, b->id); oa != ob)
                    return oa < ob;
            if (int c = CompareNames(a->name, b->name))
                return c < 0;
            if (int c = CompareNames(a->full_name, b->full_name))
                return c < 0;
            return a->id < b->id;
        });
        rows_shown[f].clear();
        for (const Device* d : rows)
            if (!Folded(*d))
                rows_shown[f].push_back(d->id);
        rows_top[f] = -1.f; // (folded: nothing to drag)
        if (others > 0 && !SectionOpen(section)) {
            if (def && def->state == State::Active)
                AddDevice(y, *def);
            add_show_all(false);
            return;
        }
        rows_top[f] = y;
        const Device* lifted = nullptr;
        float lifted_y = 0.f;
        // The devices that can't be used now (switched off, or nothing in their jack) fold into one
        // line, so the ones in use stay together under the volume; opened, each is one click from
        // Enable or its menu
        // (counted by what the devices are now: one just enabled here keeps its place under the
        // line until the line is next clicked, but isn't counted as disabled)
        int folded = 0, disabled = 0, unplugged = 0;
        for (const Device* d : rows) {
            if (!Folded(*d)) {
                if (reorder && reorder->flow == f && reorder->id == d->id) {
                    lifted = d; // (its place stays open under it)
                    y += device_h;
                } else {
                    AddDevice(y, *d);
                }
                continue;
            }
            folded++;
            if (d->state == State::Unplugged)
                unplugged++;
            else if (d->state == State::Disabled)
                disabled++;
        }
        if (lifted) { // (last, so over the others)
            lifted_y = std::clamp(pointer_y - reorder->grab, rows_top[f], rows_top[f] + device_h * float(rows_shown[f].size() - 1));
            size_t first = elements.size();
            AddDevice(lifted_y, *lifted);
            elements[first].lifted = true;
        }
        if (others > 0)
            add_show_all(true);
        if (folded == 0)
            return;
        bool open = unfolded[flow == Flow::Output ? 0 : 1];
        // (only devices just enabled left under it: say so rather than "Disabled (0)")
        // lang: a line that shows such sound devices; %1 is how many
        const wchar_t* text = disabled + unplugged == 0 ? T(L"Just enabled (%1)")
                              : unplugged == 0          ? T(L"Disabled (%1)")       // lang: sound devices; %1 is how many
                              : disabled == 0           ? T(L"Not plugged in (%1)") // lang: sound devices; %1 is how many
                                                        : T(L"Disabled or not plugged in (%1)");
        int count = disabled + unplugged == 0 ? folded : disabled + unplugged;
        auto& fold = Add(Kind::Fold, D2D1::RectF(pad_x, y, right, y + fold_h));
        fold.flow = flow;
        fold.text = lang::Fill(text, { std::to_wstring(count) });
        fold.on = open;
        fold.interactive = true;
        y += fold_h;
        if (open)
            for (const Device* d : rows)
                if (Folded(*d))
                    AddDevice(y, *d);
    }

    /// Nova Lite's headset under the output's volume, while Nova Lite reports it: the battery,
    /// and the noise control and sidetone to choose from
    void AddHeadset(float& y)
    {
        std::optional<nova::Headset> h = service.NovaHeadset();
        if (!h || !h->station)
            return;
        // The headset's rows, centred on the card: the span the volume's slider row has, moved
        // to the middle
        float right = width - pad_x - right_inset;
        float block_w = right - (text_left + 8.f);
        float left = (width - block_w) / 2;
        right = left + block_w;
        /* The batteries: each an icon filled to its charge and its name with the percentage,
         * side by side, centred over the noise control and sidetone below (the same span) */
        struct Cell
        {
            std::wstring text;
            int percent = -1; ///< -1: no icon (a line of text only)
            bool charging = false;
        };
        std::vector<Cell> cells;
        if (h->on == false)
            cells.push_back({ T(L"Headset off") });
        else if (h->battery)
            cells.push_back({ lang::Fill(T(L"Headset %1"), { lang::Percent(*h->battery) }), *h->battery, h->charging == true }); // lang: its battery: "Headset 80%"; max 14
        // The spare battery sits in the base station, which charges it
        if (h->spare)
            cells.push_back({ lang::Fill(T(L"Base Station %1"), { lang::Percent(*h->spare) }), *h->spare, true }); // lang: SteelSeries' name for the headset's box; %1 is the spare battery's charge, "80%"; max 20
        else if (h->spare_empty)
            cells.push_back({ T(L"No spare battery") }); // lang: max 22
        if (!cells.empty()) {
            constexpr float icon_w = 26.f, icon_gap = 8.f, cell_gap = 28.f, row = 30.f;
            std::vector<float> widths;
            float total = 0.f;
            for (const auto& cell : cells) {
                float w = Measure(cell.text, fmt_label.p) + 2.f + (cell.percent >= 0 ? icon_w + icon_gap : 0.f);
                widths.push_back(w);
                total += w;
            }
            total += cell_gap * float(cells.size() - 1);
            float span_left = left;
            float x = std::max(span_left, (span_left + right - total) / 2);
            for (size_t i = 0; i < cells.size(); i++) {
                auto& e = Add(cells[i].percent >= 0 ? Kind::Battery : Kind::HeadsetInfo, D2D1::RectF(x, y, x + widths[i], y + row));
                e.text = cells[i].text;
                e.index = cells[i].percent;
                e.on = cells[i].charging;
                x += widths[i] + cell_gap;
            }
            y += row;
        }
        if (h->on == false)
            return;
        // lang: how much of the surroundings a headset lets through; a row's name; max 16
        const wchar_t* noise = T(L"Noise control");
        const wchar_t* sidetone = T(L"Sidetone"); // lang: one's own voice in the headset; a row's name; max 16
        // (as wide as the longer name where a language needs more, but never half the row)
        float label_w = 92.f;
        for (const wchar_t* label : { h->anc ? noise : L"", h->sidetone ? sidetone : L"" })
            label_w = std::max(label_w, std::min(Measure(label, fmt_line.p) + 8.f, block_w * 0.42f));
        auto choice = [&](const char* id, const wchar_t* label, std::vector<std::wstring> options, int chosen) {
            auto& name = Add(Kind::HeadsetInfo, D2D1::RectF(left, y, left + label_w, y + 30.f));
            name.text = label;
            float x0 = left + label_w, x1 = right;
            Add(Kind::ChoiceWell, D2D1::RectF(x0, y + 3.f, x1, y + 27.f));
            // Each segment as wide as its word, the room left shared out evenly, so every word has
            // the same space around it ("Transparency" isn't squeezed beside a wide "Off")
            std::vector<float> text_w;
            float total = 0.f;
            for (const auto& o : options)
                total += text_w.emplace_back(Measure(o, fmt_center.p));
            float extra = std::max(0.f, (x1 - x0 - 4.f - total) / float(options.size()));
            float at = x0 + 2.f;
            for (size_t i = 0; i < options.size(); i++) {
                float w = text_w[i] + extra;
                auto& seg = Add(Kind::Choice, D2D1::RectF(at, y + 5.f, at + w, y + 25.f));
                at += w;
                seg.id = std::wstring(id, id + strlen(id));
                seg.index = int(i);
                seg.text = options[i];
                seg.on = int(i) == chosen;
                seg.interactive = true;
            }
            y += 30.f;
        };
        if (h->anc) {
            int chosen = *h->anc == "off" ? 0 : *h->anc == "transparency" ? 1 : 2;
            choice("anc", noise,
                   { TC(L"headset", L"Off"), // lang: noise control or sidetone; max 8
                     T(L"Transparency"),     // lang: the headset lets the surroundings through; max 14
                     T(L"ANC") },            // lang: active noise cancelling; max 6
                   chosen);
        }
        if (h->sidetone)
            choice("sidetone", sidetone,
                   { TC(L"headset", L"Off"), TC(L"sidetone", L"Low"), // lang: how loud; max 8
                     TC(L"sidetone", L"Medium"), TC(L"sidetone", L"High") }, // lang: how loud; max 8
                   *h->sidetone);
    }

    void AddMixer(float& y)
    {
        const auto& snap = service.Get();
        float right = width - pad_x;
        bool open = SectionOpen(L"mixer");
        std::wstring heading = T(L"Volume mixer");
        // (folded: how many apps it holds)
        if (!open && !snap.apps.empty())
            heading += L" · " + TN(L"%1 app|%1 apps", static_cast<long long>(snap.apps.size()));
        AddHeading(y, Flow::Output, L"mixer", heading);
        if (!open)
            return;
        if (snap.apps.empty()) {
            AddMessage(y, T(L"No apps are playing sound"));
            return;
        }
        const Device* def = service.Default(Flow::Output, Role::Audio);
        for (const auto& a : snap.apps) {
            // First line: the name, and the device where that isn't the default output (its full
            // name: several are called "Speakers"; trimmed where it is long)
            float caption_left = right - right_inset;
            if (!def || a.device_id != def->id) {
                const Device* on = service.Find(a.device_id);
                std::wstring caption = on ? Label(*on) : std::wstring();
                if (!caption.empty()) {
                    float w = std::min(Measure(caption, fmt_trail.p) + 2.f, (right - text_left) * 0.5f);
                    caption_left = right - right_inset - w;
                    auto& cap = Add(Kind::AppCaption, D2D1::RectF(caption_left, y + 4.f, right - right_inset, y + 22.f));
                    cap.id = a.key;
                    cap.text = caption;
                }
            }
            auto& name = Add(Kind::AppName, D2D1::RectF(text_left, y + 4.f, caption_left - 8.f, y + 22.f));
            name.id = a.key;
            name.text = AppName(a);
            // Second line: the icon (a mute button), the slider and the value
            float top = y + 22.f, cy = top + (app_h - 22.f) / 2;
            auto& mute = Add(Kind::AppMute, D2D1::RectF(pad_x + 6.f, cy - button / 2, pad_x + 6.f + button, cy + button / 2));
            mute.id = a.key;
            mute.text = a.exe_path;
            mute.glyph = a.system_sounds ? glyph_speakers : nullptr;
            mute.interactive = true;
            auto& slider = Add(Kind::AppSlider, D2D1::RectF(text_left + 8.f, top, right - 56.f, y + app_h));
            slider.id = a.key;
            slider.interactive = true;
            Add(Kind::AppValue, D2D1::RectF(right - 40.f, top, right - right_inset, y + app_h)).id = a.key;
            y += app_h;
        }
    }

    void AddFoot(float& y)
    {
        float right = width - pad_x;
        // Links in the accent color, as at the foot of the Lighting page
        auto measure = [&](const std::wstring& text) { return Measure(text, fmt_label.p) + 2.f; };
        std::wstring settings = T(L"Sound settings"); // lang: a link to Windows' own page
        float w1 = measure(settings);
        auto& s = Add(Kind::Foot, D2D1::RectF(pad_x, y, pad_x + w1, y + foot_h));
        s.text = settings;
        s.action = Action::SoundSettings;
        s.interactive = true;
        // (as a tab, the pop-out button on the Audio tab moves it to its own icon)
        if (host == Host::Tab) {
            y += foot_h;
            return;
        }
        std::wstring move = T(L"Back into Lightswitch"); // lang: a link: the audio page goes back into the main window
        float w2 = measure(move);
        // Side by side where they fit, else one under the other
        if (w1 + 8.f + w2 > right - pad_x)
            y += foot_h + 6.f;
        float left = std::max(pad_x, right - w2);
        auto& m = Add(Kind::Foot, D2D1::RectF(left, y, left + w2, y + foot_h));
        m.text = move;
        m.action = Action::MoveBack;
        m.interactive = true;
        y += foot_h;
    }

    static bool Same(const Element& a, const Element& b)
    {
        return a.kind == b.kind && a.flow == b.flow && a.id == b.id && a.action == b.action && a.index == b.index;
    }

    float Layout(float new_width)
    {
        width = new_width;
        // What is held, dragged or under the mouse stays so across a new layout (apps come and go
        // while the page is open)
        auto keep = [&](int index) -> std::optional<Element> {
            if (index >= 0 && index < int(elements.size()))
                return elements[index];
            return std::nullopt;
        };
        auto held = keep(pressed), dragged = keep(drag), hovered = keep(hover);
        elements.clear();

        const auto& snap = service.Get();
        // (the device being dragged has left)
        if (const Device* d = reorder ? service.Find(reorder->id) : nullptr; reorder && (!d || Folded(*d)))
            reorder.reset();
        last_available = snap.available;
        const Device* out = service.Default(Flow::Output, Role::Audio);
        last_nova_lite = out && out->nova_lite;
        last_headset = last_nova_lite ? service.NovaHeadset() : std::nullopt;
        float y = 8.f;
        if (!snap.available) {
            AddMessage(y, T(L"Windows Audio isn't running")); // lang: "Windows Audio" is the name of a Windows service
        } else {
            Carded(y, [&] { AddSection(y, Flow::Output, snap.outputs); });
            y += card_gap;
            Carded(y, [&] { AddSection(y, Flow::Input, snap.inputs); });
            y += card_gap;
            Carded(y, [&] { AddMixer(y); });
        }
        y += section_gap;
        AddFoot(y);
        height = y + 10.f;

        auto find = [&](const std::optional<Element>& was) -> int {
            if (!was)
                return -1;
            for (int i = 0; i < int(elements.size()); i++)
                if (elements[i].interactive && elements[i].enabled && Same(elements[i], *was))
                    return i;
            return -1;
        };
        pressed = find(held);
        drag = find(dragged);
        // The highlight goes to what is under the mouse now: a click can move rows (a device
        // enabled, another default), and the highlight would otherwise follow its control away
        // from the mouse until the mouse moves. (While a slider is dragged, it stays on that.)
        if (drag >= 0 || !pointer_in)
            hover = find(hovered);
        else
            hover = HoverAt(pointer_x, pointer_y);

        // The focused control is found again by what it is, so Space or Enter next time presses
        // the same thing and not whatever took its place. A device just enabled here loses its
        // Enable: the focus goes to its row; one just disabled goes to its Enable where that
        // shows, else to the fold's line it went under.
        focus_after = -1;
        if (focused) {
            auto list = Focusable();
            auto find_focus = [&](const Element& was) {
                for (int i = 0; i < int(list.size()); i++)
                    if (Same(elements[list[i]], was))
                        return i;
                return -1;
            };
            focus_after = find_focus(*focused);
            if (focus_after < 0 && focused->kind == Kind::Enable) {
                Element row = *focused;
                row.kind = Kind::Device;
                focus_after = find_focus(row);
            }
            if (focus_after < 0
                && (focused->kind == Kind::More || focused->kind == Kind::Phone || focused->kind == Kind::Use
                    || focused->kind == Kind::DeviceMute)) {
                Element enable = *focused;
                enable.kind = Kind::Enable;
                focus_after = find_focus(enable);
                if (focus_after < 0 && focused->kind == Kind::DeviceMute) {
                    Element row = *focused;
                    row.kind = Kind::Device;
                    focus_after = find_focus(row);
                }
                if (focus_after < 0) {
                    Element fold {};
                    fold.kind = Kind::Fold;
                    fold.flow = focused->flow;
                    focus_after = find_focus(fold);
                }
            }
        }
        int count = FocusCount();
        if (focus_after >= 0)
            focus = focus_after;
        else if (focus >= count)
            focus = count - 1;
        return height;
    }

    void SetFocus(int index, bool show)
    {
        focus = index;
        show_focus = show;
        const Element* e = Focused(index);
        focused = e ? std::optional<Element>(*e) : std::nullopt;
    }

    //-----------------------------------------------------------------------
    // Drawing

    /// A standard button: "Enable", the foot's buttons
    void DrawButtonFace(const UiContext& ui, const D2D1_RECT_F& r, bool hot, bool down) const
    {
        const auto& c = *ui.c;
        ui.Button(r, hot, down);
    }

    void DrawLevel(const UiContext& ui, const Element& e) const
    {
        const auto& c = *ui.c;
        const Device* d = e.id.empty() ? nullptr : service.Find(e.id);
        float peak = ShownPeak(d);
        // In grey, on a faint track the width of the row's text, so a short one reads as a meter
        // and not as a line under the text
        if (peak <= level_floor)
            return;
        bool muted = d && ShownMuted(DeviceKey(d->id), d->muted);
        float w = e.rect.right - e.rect.left;
        ui.FillRound(e.rect, 1.f, UiAlpha(c.text_secondary, 0.2f));
        auto fill = D2D1::RectF(e.rect.left, e.rect.top, e.rect.left + std::max(2.f, w * peak), e.rect.bottom);
        ui.FillRound(fill, 1.f, muted ? c.text_disabled : c.text_secondary);
    }

    /// A device row's glyph (`left`: the row's left edge). A muted device (any of them: its glyph
    /// and its "…" menu mute it without making it the default): in grey, with the mute glyph small
    /// at its corner.
    void DrawDeviceGlyph(const UiContext& ui, const Element& e, float left, float cy) const
    {
        const auto& c = *ui.c;
        const Device* d = e.off ? nullptr : service.Find(e.id);
        bool muted = d && DeviceMuted(*d);
        ui.Text(e.glyph, ui.fmt_icon, D2D1::RectF(left + 8.f, e.rect.top, left + 32.f, e.rect.bottom),
                e.off ? c.text_disabled : muted ? c.text_secondary : (e.on ? c.accent : c.text));
        if (muted) {
            float bx = left + 27.f, by = cy + 7.f;
            ui.FillCircle(bx, by, 6.5f, e.on ? c.card : c.background);
            ui.Text(d->flow == Flow::Output ? glyph_mute : glyph_microphone_off, fmt_badge.p,
                    D2D1::RectF(bx - 7.f, by - 7.f, bx + 7.f, by + 7.f), c.text);
        }
    }

    void Draw(const UiContext& ui)
    {
        const auto& c = *ui.c;
        auto focusable = Focusable();
        int focused = show_focus && focus >= 0 && focus < int(focusable.size()) ? focusable[focus] : -1;

        for (size_t i = 0; i < elements.size(); i++) {
            const auto& e = elements[i];
            if (!ui.InSight(e.rect))
                continue;
            bool hot = int(i) == hover && e.enabled && !e.busy;
            bool down = int(i) == pressed && e.enabled && !e.busy;
            float cy = (e.rect.top + e.rect.bottom) / 2;
            switch (e.kind) {
            case Kind::Heading:
                if (e.interactive) {
                    ui.ButtonBack(e.rect, hot, down);
                    ui.Text(e.on ? glyph_chevron_up : glyph_chevron_down, ui.fmt_icon_small,
                            D2D1::RectF(e.rect.right - 28.f, e.rect.top, e.rect.right - 4.f, e.rect.bottom), c.text_secondary);
                }
                ui.Text(e.text, fmt_heading.p, D2D1::RectF(e.rect.left + 8.f, e.rect.top, e.rect.right - 32.f, e.rect.bottom), c.text);
                break;
            case Kind::Card:
                ui.Card(e.rect);
                break;
            case Kind::HeadsetInfo:
                if (e.glyph) {
                    ui.Text(e.glyph, ui.fmt_icon_small, D2D1::RectF(e.rect.left, e.rect.top, e.rect.left + 18.f, e.rect.bottom), c.text_secondary);
                    ui.Text(e.text, fmt_line.p, D2D1::RectF(e.rect.left + 24.f, e.rect.top, e.rect.right, e.rect.bottom), c.text_secondary);
                } else {
                    ui.Text(e.text, fmt_line.p, e.rect, c.text);
                }
                break;
            case Kind::Battery:
                {
                    // A battery: a rounded body with a nub, filled from the left to the charge, in
                    // the toggles' green (amber at 20% and under, red at 10% and under)
                    float h = ui.Hair() * 1.5f;
                    auto body = D2D1::RectF(e.rect.left, cy - 6.5f, e.rect.left + 23.f, cy + 6.5f);
                    ui.StrokeRound(D2D1::RectF(body.left + h / 2, body.top + h / 2, body.right - h / 2, body.bottom - h / 2), 3.5f,
                                   c.text_secondary, h);
                    ui.FillRound(D2D1::RectF(body.right + 1.f, cy - 2.5f, body.right + 3.f, cy + 2.5f), 1.f, c.text_secondary);
                    float charge = std::clamp(e.index, 0, 100) / 100.f;
                    D2D1_COLOR_F fill = e.index <= 10 ? D2D1::ColorF(0xE5484D) : e.index <= 20 ? D2D1::ColorF(0xE8A33D) : c.toggle_on;
                    float inner_w = (body.right - body.left) - 5.f;
                    if (charge > 0.f)
                        ui.FillRound(D2D1::RectF(body.left + 2.5f, body.top + 2.5f, body.left + 2.5f + std::max(2.f, inner_w * charge),
                                                 body.bottom - 2.5f),
                                     1.5f, fill);
                    // Charging: a bolt over the body, outlined in the card's color so it reads over
                    // both the fill and the empty part
                    if (e.on) {
                        ID2D1Factory* factory = nullptr;
                        ui.rt->GetFactory(&factory);
                        ID2D1PathGeometry* bolt = nullptr;
                        if (factory && SUCCEEDED(factory->CreatePathGeometry(&bolt))) {
                            ID2D1GeometrySink* sink = nullptr;
                            if (SUCCEEDED(bolt->Open(&sink))) {
                                float bx = (body.left + body.right) / 2, by = cy;
                                const D2D1_POINT_2F pts[] = {
                                    { bx + 1.5f, by - 7.5f }, { bx - 4.f, by + 1.f }, { bx - 0.3f, by + 1.f },
                                    { bx - 1.5f, by + 7.5f }, { bx + 4.f, by - 1.f }, { bx + 0.3f, by - 1.f },
                                };
                                sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
                                sink->AddLines(pts + 1, 5);
                                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                                sink->Close();
                                sink->Release();
                                ID2D1SolidColorBrush* brush = nullptr;
                                if (SUCCEEDED(ui.rt->CreateSolidColorBrush(c.card, &brush))) {
                                    ui.rt->DrawGeometry(bolt, brush, 2.f);
                                    brush->SetColor(c.text);
                                    ui.rt->FillGeometry(bolt, brush);
                                    brush->Release();
                                }
                            }
                            bolt->Release();
                        }
                        if (factory)
                            factory->Release();
                    }
                    ui.Text(e.text, fmt_label.p, D2D1::RectF(e.rect.left + 34.f, e.rect.top, e.rect.right + 2.f, e.rect.bottom), c.text);
                }
                break;
            case Kind::ChoiceWell:
                ui.Well(e.rect, 6.f);
                break;
            case Kind::Choice:
                ui.Segment(e.rect, e.on, hot && !e.on, 4.f);
                ui.Text(e.text, fmt_center.p, e.rect, e.on ? c.text : c.text_secondary);
                break;
            case Kind::Message:
                ui.Text(e.text, fmt_label.p, e.rect, c.text_secondary);
                break;
            case Kind::MasterMute:
                {
                    int volume = 0;
                    bool muted = false;
                    bool known = Values(e, volume, muted);
                    ui.ButtonBack(e.rect, hot, down);
                    // (no device, or no volume to read: the muted glyph, greyed)
                    bool silent = muted || !known;
                    const wchar_t* glyph = e.flow == Flow::Output ? VolumeGlyph(volume, silent)
                                                                  : (silent ? glyph_microphone_off : glyph_microphone);
                    ui.Text(glyph, ui.fmt_icon, e.rect, e.enabled ? c.text : c.text_disabled);
                }
                break;
            case Kind::MasterSlider:
            case Kind::AppSlider:
                {
                    int volume = 0;
                    bool muted = false;
                    bool known = Values(e, volume, muted);
                    float r = int(i) == drag ? 5.f : (hot ? 7.f : 6.f);
                    // Muted: the filled part in grey (the volume comes back as it was)
                    D2D1_COLOR_F fill = muted ? c.text_secondary : c.accent;
                    ui.Slider(e.rect.left, e.rect.right, cy, known ? volume / 100.f : 0.f, e.enabled && known, r, &fill);
                }
                break;
            case Kind::MasterValue:
            case Kind::AppValue:
                {
                    int volume = 0;
                    bool muted = false;
                    if (Values(e, volume, muted))
                        ui.Text(std::to_wstring(volume), ui.fmt_value, e.rect, muted ? c.text_secondary : c.text);
                    else
                        ui.Text(L"—", ui.fmt_value, e.rect, c.text_disabled);
                }
                break;
            case Kind::Level:
                DrawLevel(ui, e);
                break;
            case Kind::Enhancements:
            case Kind::Spatial:
                {
                    // Buttons: Enhancements tinted with the accent and a tick while on, its edge in
                    // the accent; Spatial a plain button with the headphones glyph, the format and
                    // a menu's arrow
                    bool live = e.enabled && !e.busy;
                    if (e.on) {
                        ui.FillRound(e.rect, chip_radius, UiAlpha(c.accent, down ? 0.34f : hot ? 0.28f : 0.2f));
                        float h = ui.Hair();
                        ui.StrokeRound(D2D1::RectF(e.rect.left + h / 2, e.rect.top + h / 2, e.rect.right - h / 2, e.rect.bottom - h / 2),
                                       chip_radius - h / 2, UiAlpha(c.accent, 0.5f), h);
                    } else {
                        ui.Button(e.rect, live && hot, live && down, live, chip_radius);
                    }
                    D2D1_COLOR_F ink = live ? c.text : c.text_disabled;
                    float x = e.rect.left + 10.f;
                    // (the tick only while on; off, the name sits in the middle of the same width)
                    const wchar_t* glyph = e.kind == Kind::Spatial ? glyph_headphones : e.on ? glyph_check : nullptr;
                    if (glyph)
                        ui.Text(glyph, ui.fmt_icon_small, D2D1::RectF(x, e.rect.top, x + 16.f, e.rect.bottom), e.on ? c.accent : ink);
                    float text_right = e.kind == Kind::Spatial ? e.rect.right - 30.f : e.rect.right - 8.f;
                    if (glyph) {
                        x += 22.f;
                    } else {
                        float w = Measure(e.text, fmt_line.p);
                        x = (e.rect.left + e.rect.right - w) / 2;
                        text_right = x + w + 2.f;
                    }
                    ui.Text(e.text, fmt_line.p, D2D1::RectF(x, e.rect.top, text_right, e.rect.bottom), ink);
                    if (e.kind == Kind::Spatial)
                        ui.Text(glyph_chevron_down, ui.fmt_icon_small, D2D1::RectF(e.rect.right - 28.f, e.rect.top, e.rect.right - 8.f, e.rect.bottom),
                                live ? c.text_secondary : c.text_disabled);
                }
                break;
            case Kind::Device:
                {
                    if (e.lifted) {
                        ui.FillRound(e.rect, 6.f, c.background);
                        ui.FillRound(e.rect, 6.f, c.card);
                    }
                    if (e.on || e.lifted)
                        ui.FillRound(e.rect, 6.f, c.card);
                    if (!e.off)
                        ui.ButtonBack(e.rect, hot, down);
                    if (e.on) {
                        // Windows' mark of the selected item: a short accent bar at the left edge
                        auto bar = D2D1::RectF(e.rect.left, cy - 9.f, e.rect.left + 3.f, cy + 9.f);
                        ui.FillRound(bar, 1.5f, c.accent);
                    }
                    // (where the glyph is the mute button, that draws it, over its own highlight)
                    if (!e.glyph_button)
                        DrawDeviceGlyph(ui, e, e.rect.left, cy);
                    // The name and the adapter, a little above the middle (the level runs along the
                    // row's bottom edge), the state under them; with no state, the one line in the
                    // middle. (The adapter's smaller text 1 DIP lower: their baselines meet.)
                    float top = e.status.empty() ? cy - 10.f : e.rect.top + 3.f;
                    D2D1_COLOR_F line = e.off ? c.text_disabled : c.text_secondary;
                    ui.Text(e.text, ui.fmt_message, D2D1::RectF(text_left, top, e.split, top + 19.f),
                            e.off ? c.text_disabled : c.text);
                    if (e.split < e.edge)
                        ui.Text(e.line, fmt_line.p, D2D1::RectF(e.split, top + 1.f, e.edge, top + 20.f), line);
                    ui.Text(e.status, fmt_line.p, D2D1::RectF(text_left, e.rect.top + 21.f, e.edge, e.rect.top + 37.f), line);
                }
                break;
            case Kind::DeviceMute:
                // (highlighted as the mixer's app icons are: a button the size of the glyph's)
                ui.ButtonBack(D2D1::RectF(e.rect.left, cy - 16.f, e.rect.right, cy + 16.f), hot, down);
                DrawDeviceGlyph(ui, e, e.rect.left - 4.f, cy);
                break;
            case Kind::ShowAll:
                ui.ButtonBack(e.rect, hot, down);
                ui.Text(e.on ? glyph_chevron_up : glyph_chevron_down, ui.fmt_icon_small,
                        D2D1::RectF(e.rect.left + 8.f, e.rect.top, e.rect.left + 32.f, e.rect.bottom), c.text_secondary);
                ui.Text(e.text, fmt_label.p, D2D1::RectF(text_left, e.rect.top, e.rect.right - 4.f, e.rect.bottom), c.text_secondary);
                break;
            case Kind::Fold:
                ui.ButtonBack(e.rect, hot, down);
                ui.Text(e.on ? glyph_chevron_down : glyph_chevron_right, ui.fmt_icon_small,
                        D2D1::RectF(e.rect.left + 8.f, e.rect.top, e.rect.left + 32.f, e.rect.bottom), c.text_secondary);
                ui.Text(e.text, fmt_label.p, D2D1::RectF(text_left, e.rect.top, e.rect.right - 4.f, e.rect.bottom), c.text_secondary);
                break;
            case Kind::Use:
                {
                    const Device* d = service.Find(e.id);
                    bool is_default = d ? d->default_audio : e.on;
                    ui.ButtonBack(e.rect, hot, down);
                    // (green, as a toggle that is on)
                    ui.Text(is_default ? glyph_default_on : glyph_default_off, ui.fmt_icon_small, e.rect,
                            is_default ? c.toggle_on : c.text_secondary);
                }
                break;
            case Kind::Phone:
                {
                    const Device* d = service.Find(e.id);
                    bool comms = d ? d->default_comms : e.on;
                    ui.ButtonBack(e.rect, hot, down);
                    ui.Text(comms ? glyph_calls_on : glyph_calls_off, ui.fmt_icon_small, e.rect, comms ? c.toggle_on : c.text_secondary);
                }
                break;
            case Kind::More:
                ui.ButtonBack(e.rect, hot, down);
                ui.Text(glyph_more, ui.fmt_icon_small, e.rect, c.text_secondary);
                break;
            case Kind::Enable:
                DrawButtonFace(ui, e.rect, hot, down);
                ui.Text(e.text, fmt_center.p, e.rect, c.text);
                break;
            case Kind::Foot:
                ui.Text(e.text, fmt_label.p, e.rect, hot ? UiAlpha(c.accent, 0.8f) : c.accent);
                break;
            case Kind::AppName:
                ui.Text(e.text, ui.fmt_message, e.rect, c.text);
                break;
            case Kind::AppCaption:
                ui.Text(e.text, fmt_trail.p, e.rect, c.text_secondary);
                break;
            case Kind::MasterName:
                {
                    D2D1_COLOR_F ink = e.enabled ? c.accent : c.text_disabled;
                    float x = e.rect.left;
                    ui.Text(L"·", fmt_center.p, D2D1::RectF(x, e.rect.top, x + 14.f, e.rect.bottom), c.text_secondary);
                    x += 14.f;
                    if (e.glyph) {
                        ui.Text(e.glyph, ui.fmt_icon_small, D2D1::RectF(x, e.rect.top, x + 16.f, e.rect.bottom), ink);
                        x += 22.f;
                    }
                    ui.Text(e.text, fmt_line.p, D2D1::RectF(x, e.rect.top, e.rect.right, e.rect.bottom), ink);
                }
                break;
            case Kind::AppMute:
                {
                    int volume = 0;
                    bool muted = false;
                    Values(e, volume, muted);
                    ui.ButtonBack(e.rect, hot, down);
                    float cx = (e.rect.left + e.rect.right) / 2;
                    auto icon_rect = D2D1::RectF(cx - 10.f, cy - 10.f, cx + 10.f, cy + 10.f);
                    float opacity = muted ? 0.4f : 1.f;
                    ID2D1Bitmap* bitmap = e.glyph ? nullptr : AppBitmap(ui, e.text);
                    if (bitmap)
                        ui.rt->DrawBitmap(bitmap, &icon_rect, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
                    else
                        ui.Text(e.glyph ? e.glyph : glyph_app, ui.fmt_icon, icon_rect, UiAlpha(c.text, opacity));
                    if (muted) {
                        // The mute glyph small over the icon's corner, on a disc so it reads on any icon
                        float bx = icon_rect.right - 1.f, by = icon_rect.bottom - 1.f;
                        ui.FillCircle(bx, by, 6.5f, c.background);
                        ui.Text(glyph_mute, fmt_badge.p, D2D1::RectF(bx - 7.f, by - 7.f, bx + 7.f, by + 7.f), c.text);
                    }
                }
                break;
            }
            if (int(i) == focused) {
                auto r = e.rect;
                float radius = 4.f;
                if (e.kind == Kind::MasterSlider || e.kind == Kind::AppSlider) {
                    r.left -= thumb_outer;
                    r.right += thumb_outer;
                    r.top = cy - 12.f;
                    r.bottom = cy + 12.f;
                } else if (e.kind == Kind::Enhancements || e.kind == Kind::Spatial) {
                    radius = chip_radius;
                } else if (e.kind == Kind::DeviceMute) {
                    r.top = cy - 16.f;
                    r.bottom = cy + 16.f;
                }
                ui.FocusRect(r, radius);
            }
        }
    }

    //-----------------------------------------------------------------------
    // Input

    int HitTest(float x, float y) const
    {
        for (int i = int(elements.size()) - 1; i >= 0; i--) {
            const auto& e = elements[i];
            if (!e.interactive)
                continue;
            auto r = e.rect;
            if (e.kind == Kind::MasterSlider || e.kind == Kind::AppSlider) {
                r.left -= thumb_outer + 4.f;
                r.right += thumb_outer + 4.f;
                float mid = (r.top + r.bottom) / 2;
                r.top = std::min(r.top, mid - 14.f);
                r.bottom = std::max(r.bottom, mid + 14.f);
            }
            if (UiContains(r, x, y))
                return i;
        }
        return -1;
    }

    /// The level line or bar at this point, where one shows
    int LevelAt(float x, float y) const
    {
        for (int i = 0; i < int(elements.size()); i++) {
            const auto& e = elements[i];
            if (e.kind != Kind::Level)
                continue;
            auto r = D2D1::RectF(e.rect.left, e.rect.top - 3.f, e.rect.right, e.rect.bottom + 3.f);
            if (!UiContains(r, x, y))
                continue;
            // (only where a level shows)
            if (ShownPeak(service.Find(e.id)) <= level_floor)
                continue;
            return i;
        }
        return -1;
    }

    std::wstring TipAt(float x, float y) const
    {
        if (drag >= 0)
            return {};
        if (int level = LevelAt(x, y); level >= 0) {
            const auto& e = elements[level];
            if (e.flow == Flow::Output)
                return T(L"Sound is going through this device now");
            return service.Listening(e.id) ? T(L"Microphone input level. Lightswitch listens only while this page is open, and records nothing")
                                           : T(L"An app is recording from this microphone");
        }
        // The device in use, whole; for a microphone whose level only an app's recording shows,
        // why
        for (const auto& e : elements) {
            if (e.kind != Kind::MasterName || e.id.empty() || !UiContains(e.rect, x, y))
                continue;
            // lang: %1 is a sound device
            std::wstring tip = lang::Fill(e.flow == Flow::Output ? T(L"Sound plays through %1") : T(L"Apps record from %1"), { LabelOf(e.id) });
            if (const Device* d = service.Find(e.id); d && d->flow == Flow::Input && d->state == State::Active && !service.Listening(e.id))
                tip = Sentences(tip, d->bluetooth ? T(L"The level shows only while an app uses it. Measuring it here would switch the headset to "
                                                      L"call quality") // lang: a microphone's input level
                                                  : T(L"The level shows only while an app uses it")); // lang: a microphone's input level
            return tip;
        }
        int hit = HitTest(x, y);
        if (hit < 0) {
            // An app's name and the device it plays on are trimmed where long (two Steam outputs
            // trim to the same "Speakers (Steam Strea…"): the tooltip has them whole
            for (const auto& e : elements)
                if ((e.kind == Kind::AppName || e.kind == Kind::AppCaption) && UiContains(e.rect, x, y))
                    return service.AppDevicesSupported() ? Sentences(AppOn(e.id), T(L"Right-click to choose its devices")) : AppOn(e.id); // lang: an app's sound devices
            return {};
        }
        const auto& e = elements[hit];
        switch (e.kind) {
        case Kind::MasterMute:
        case Kind::DeviceMute:
        case Kind::AppMute:
            {
                int volume = 0;
                bool muted = false;
                if (!e.enabled || !Values(e, volume, muted))
                    return {};
                // (the master button acts on the default device, which may not be the row under
                // it: named; an app by its name and its device's)
                // lang: %1 is an app or a sound device
                return lang::Fill(muted ? T(L"Unmute %1") : T(L"Mute %1"), { e.kind == Kind::AppMute ? AppOn(e.id) : LabelOf(e.id) });
            }
        case Kind::MasterSlider:
            if (!e.enabled)
                return {};
            return lang::Fill(T(L"Volume of %1"), { LabelOf(e.id) }); // lang: %1 is an app or a sound device
        case Kind::AppSlider:
            return lang::Fill(T(L"Volume of %1"), { AppOn(e.id) });
        case Kind::Use:
            {
                const Device* d = service.Find(e.id);
                if (!d)
                    return {};
                bool out = d->flow == Flow::Output;
                if (!d->default_audio)
                    return out ? T(L"Set as the default output device")
                               : T(L"Set as the default input device");
                if (const Device* target = service.UnsetTarget(e.id, Role::Audio))
                    return lang::Fill(out ? T(L"Default device. Click to unset and move sound to %1") // lang: %1 is another sound device
                                          : T(L"Default device. Click to unset and move recording to %1"), // lang: %1 is another microphone
                                      { Label(*target) });
                return T(L"Default device"); // lang: for sound
            }
        case Kind::Phone:
            {
                const Device* d = service.Find(e.id);
                if (!d)
                    return {};
                if (!d->default_comms)
                    return T(L"Set as the default device for calls");
                // Windows always has one: a click gives the role to another device, named here as
                // it may not be the one expected; with no other device to take it, it stays
                if (const Device* target = service.UnsetTarget(e.id, Role::Communications))
                    return lang::Fill(T(L"Default device for calls. Click to unset and move calls to %1"), { Label(*target) }); // lang: %1 is another sound device
                return T(L"Default device for calls");
            }
        case Kind::More:
            {
                const Device* d = service.Find(e.id);
                if (d && d->state == State::Unplugged)
                    return T(L"More options: disable, properties");
                return T(L"More options: defaults, mute, enhancements, spatial sound, disable, properties");
            }
        case Kind::Device:
            {
                // The full name first: the row shows Windows' short one, which several devices share
                const Device* d = service.Find(e.id);
                if (!d)
                    return {};
                std::wstring name = Label(*d);
                switch (d->state) {
                case State::Disabled:
                    return Sentences(name, T(L"Disabled in Windows"));
                case State::Unplugged:
                    return Sentences(name, T(L"Not plugged in"));
                case State::Active:
                    break;
                }
                if (DeviceMuted(*d))
                    name = Sentences(name, T(L"Muted")); // lang: a sound device
                // (a spatial change Windows refused on a device that isn't the default output,
                // whose controls aren't on the page: said here)
                const std::wstring* why = d->default_audio ? nullptr : RefusalFor(d->id);
                if (why)
                    name = Sentences(name, Sentences(T(L"Windows didn't change its spatial sound"), T(why->c_str())));
                else if (!d->default_audio && SwitchingSpatial(d->id))
                    name = Sentences(name, T(L"Windows is switching its spatial sound"));
                if (d->default_audio)
                    name = Sentences(name, d->flow == Flow::Output ? T(L"Sound plays through this device") : T(L"Apps record from this device"));
                else
                    name = Sentences(name, d->flow == Flow::Output ? T(L"Click to play sound through this device")
                                                                   : T(L"Click to record from this device"));
                return rows_shown[d->flow == Flow::Output ? 0 : 1].size() > 1 ? Sentences(name, T(L"Drag to change the order")) : name;
            }
        case Kind::Choice:
            if (e.id == L"anc")
                return e.index == 0 ? T(L"Noise control off")
                    : e.index == 1  ? T(L"Transparency: hear your surroundings")
                                    : T(L"Active noise cancelling");
            return e.index == 0 ? T(L"Sidetone off: you don't hear your own voice")
                                : T(L"Sidetone: how loudly you hear your own voice");
        case Kind::Fold:
            return e.on ? T(L"Hide disabled and unplugged devices")
                        : T(L"Show disabled and unplugged devices");
        case Kind::Enable:
            return T(L"Enable this device in Windows");
        case Kind::Heading:
            return e.on ? T(L"Hide the volume mixer") : T(L"Show the volume mixer");
        case Kind::ShowAll:
            if (e.on)
                return T(L"Hide the other devices");
            return e.flow == Flow::Output ? T(L"Show every output device") : T(L"Show every input device");
        case Kind::Enhancements:
            if (!e.enabled)
                return lang::Fill(T(L"%1 has no audio enhancements"), { LabelOf(e.id) }); // lang: %1 is a sound device
            return lang::Fill(e.on ? T(L"Audio enhancements are on for %1. Click to switch them off")
                                   : T(L"Audio enhancements are off for %1. Click to switch them on"),
                              { LabelOf(e.id) });
        case Kind::Spatial:
            {
                const Device* d = service.Find(e.id);
                if (!e.enabled)
                    return lang::Fill(T(L"%1 has no spatial sound"), { LabelOf(e.id) }); // lang: %1 is a sound device
                bool known = d && d->spatial >= 0 && d->spatial < int(d->spatial_options.size());
                if (const std::wstring* why = RefusalFor(e.id))
                    return Sentences(T(L"Windows didn't change spatial sound"), T(why->c_str()));
                if (SwitchingSpatial(e.id))
                    return lang::Fill(T(L"Windows is switching spatial sound on %1"), { LabelOf(e.id) }); // lang: %1 is a sound device
                // lang: %1 is a sound device, %2 "Off" or the format's name
                std::wstring tip = known ? lang::Fill(T(L"Spatial sound for %1: %2"), { LabelOf(e.id), SpatialName(*d, size_t(d->spatial)) })
                                         : lang::Fill(T(L"Spatial sound for %1"), { LabelOf(e.id) });
                if (service.SpatialPending())
                    return Sentences(tip, lang::Fill(T(L"Waiting for Windows to finish switching spatial sound on %1"), // lang: %1 is a sound device
                                                     { LabelOf(service.SpatialPendingId()) }));
                return tip;
            }
        case Kind::Foot:
            if (e.action == Action::MoveBack)
                return T(L"Put audio back into the Lightswitch flyout"); // lang: the flyout is the program's main window
            return {};
        default:
            return {};
        }
    }

    /// The control the mouse highlights at this point: one that does something now
    int HoverAt(float x, float y) const
    {
        int hit = HitTest(x, y);
        if (hit >= 0 && (!elements[hit].enabled || elements[hit].busy || (elements[hit].kind == Kind::Device && elements[hit].off)))
            return -1;
        return hit;
    }

    void MouseMove(float x, float y)
    {
        pointer_in = true;
        pointer_x = x;
        pointer_y = y;
        if (drag >= 0 && drag < int(elements.size())) {
            DragTo(elements[drag], x);
            return;
        }
        if (Reordering(y))
            return;
        int hit = HoverAt(x, y);
        if (hit != hover) {
            hover = hit;
            Invalidate();
        }
    }

    void MouseLeave()
    {
        pointer_in = false;
        if (hover != -1 && drag < 0) {
            hover = -1;
            Invalidate();
        }
    }

    /// The mouse moved to `y` with a device's row held: past a few DIPs the row goes with it, and the
    /// device's other half (see choices::HalfMoved) in the other list. False where it isn't that.
    bool Reordering(float y)
    {
        if (!reorder) {
            if (pressed < 0 || pressed >= int(elements.size()) || std::abs(y - pressed_y) < 6.f)
                return false;
            const Element& e = elements[pressed];
            const int f = e.flow == Flow::Output ? 0 : 1;
            if ((e.kind != Kind::Device && e.kind != Kind::DeviceMute) || rows_top[f] < 0.f || rows_shown[f].size() < 2
                || audio::choices::RankOf(rows_shown[f], e.id) == rows_shown[f].size())
                return false;
            reorder = Reorder { f, e.id, HalfOf(f, e.id, rows_shown[1 - f]), pressed_y - e.rect.top,
                                { rows_shown[0], rows_shown[1] }, { rows_shown[0], rows_shown[1] } };
            pressed = -1;
            hover = -1;
        }
        auto& rows = reorder->rows[reorder->flow];
        size_t was = audio::choices::RankOf(rows, reorder->id);
        int to = int(std::lround((y - reorder->grab - rows_top[reorder->flow]) / device_h));
        size_t place = size_t(std::clamp(to, 0, int(rows.size()) - 1));
        if (was < rows.size() && place != was) {
            rows.erase(rows.begin() + ptrdiff_t(was));
            rows.insert(rows.begin() + ptrdiff_t(place), reorder->id);
            // (from where the other list was, so dragging back puts it back)
            const auto& other = reorder->before[1 - reorder->flow];
            reorder->rows[1 - reorder->flow] = rows == reorder->before[reorder->flow] ? other : WithHalf(reorder->flow, rows, reorder->id, other);
        }
        Layout(width); // (its height stays)
        Invalidate();
        return true;
    }

    /// The other half of a device of direction `f` among the other direction's rows; empty for none
    std::wstring HalfOf(int f, const std::wstring& id, const std::vector<std::wstring>& other) const
    {
        std::vector<Device> others;
        for (const auto& o : other)
            if (const Device* d = service.Find(o))
                others.push_back(*d);
        const auto& snap = service.Get();
        const Device* d = service.Find(id);
        return d ? audio::choices::OtherHalf(*d, f == 0 ? snap.outputs : snap.inputs, others) : std::wstring();
    }

    /// The other direction's rows after a device moved in `rows`: its other half goes along
    std::vector<std::wstring> WithHalf(int f, const std::vector<std::wstring>& rows, const std::wstring& moved, const std::vector<std::wstring>& other) const
    {
        return audio::choices::HalfMoved(rows, moved, other, [&](const std::wstring& id) { return HalfOf(f, id, other); });
    }

    /// After Move up, Move down or Forget in a device's menu: the page shows that order, and a move
    /// takes the device's other half along
    void OrderChanged(const Device& d, bool moved)
    {
        const int f = d.flow == Flow::Output ? 0 : 1;
        arranged[f] = service.Choices(d.flow, Role::Audio);
        const std::wstring half = moved ? HalfOf(f, d.id, rows_shown[1 - f]) : std::wstring();
        if (half.empty())
            return;
        auto rows = rows_shown[f];
        std::stable_sort(rows.begin(), rows.end(), [&](const std::wstring& a, const std::wstring& b) {
            return audio::choices::RankOf(arranged[f], a) < audio::choices::RankOf(arranged[f], b);
        });
        auto other = WithHalf(f, rows, d.id, rows_shown[1 - f]);
        if (rows == rows_shown[f] || other == rows_shown[1 - f])
            return;
        service.Arrange(f == 0 ? Flow::Input : Flow::Output, other, half);
        arranged[1 - f] = other;
    }

    /// The dragged row was let go: the order it shows is the order from now on
    void EndReorder(bool keep)
    {
        Reorder done = std::move(*reorder);
        reorder.reset();
        const Flow flows[2] = { Flow::Output, Flow::Input };
        for (int f = 0; keep && f < 2; f++) {
            if (done.rows[f] == done.before[f])
                continue;
            service.Arrange(flows[f], done.rows[f], f == done.flow ? done.id : done.half);
            arranged[f] = done.rows[f];
        }
        Layout(width);
        Invalidate();
    }

    void DragTo(const Element& held, float x)
    {
        Element e = held;
        float t = std::clamp((x - e.rect.left) / std::max(1.f, e.rect.right - e.rect.left), 0.f, 1.f);
        SetVolume(e, int(std::lround(t * 100.f)));
    }

    bool LButtonDown(float x, float y)
    {
        pointer_in = true;
        pointer_x = x;
        pointer_y = y;
        int hit = HitTest(x, y);
        if (hit < 0 || !elements[hit].enabled || elements[hit].busy)
            return false;
        const Element& e = elements[hit];
        if (GetTickCount64() < enable_guard_until) {
            // (an empty id: a fold's line or heading just opened or closed, the page grew or shrank,
            // and the flyout, anchored at the taskbar, moved everything under the mouse: no press
            // counts, not even on a slider or mute button that has come to where the line was)
            bool any = enable_guard_id.empty();
            if (any || (OpensMenu(e) && (e.kind == Kind::Enable || e.id == enable_guard_id)))
                return false;
        }
        pressed = hit;
        pressed_y = y;
        show_focus = false;
        if (elements[hit].kind == Kind::MasterSlider || elements[hit].kind == Kind::AppSlider) {
            drag = hit;
            DragTo(elements[hit], x);
        }
        Invalidate();
        return true;
    }

    void LButtonUp(float x, float y)
    {
        if (reorder) {
            // (far off the page: the mouse was taken away, and the row goes back)
            EndReorder(x > -900.f);
            return;
        }
        int was_pressed = pressed;
        bool was_drag = drag >= 0;
        pressed = -1;
        drag = -1;
        if (!was_drag && was_pressed >= 0 && was_pressed < int(elements.size()) && HitTest(x, y) == was_pressed)
            Activate(elements[was_pressed]);
        else
            Invalidate();
    }

    /// A device's row and its buttons have the device's menu
    static bool OpensMenu(const Element& e)
    {
        return e.kind == Kind::Device || e.kind == Kind::DeviceMute || e.kind == Kind::Phone || e.kind == Kind::Use
            || e.kind == Kind::More
            || e.kind == Kind::Enable;
    }

    bool RButtonUp(float x, float y)
    {
        int hit = HitTest(x, y);
        if (hit < 0 && drag < 0)
            for (size_t i = 0; i < elements.size(); i++)
                if ((elements[i].kind == Kind::AppName || elements[i].kind == Kind::AppCaption) && UiContains(elements[i].rect, x, y))
                    hit = int(i);
        if (hit < 0 || drag >= 0)
            return false;
        const Element& e = elements[hit];
        if (e.kind == Kind::AppName || e.kind == Kind::AppCaption || e.kind == Kind::AppMute || e.kind == Kind::AppSlider
            || e.kind == Kind::AppValue) {
            AppMenu(e, x, y);
            return true;
        }
        if (!OpensMenu(e))
            return false;
        DeviceMenu(e, x, y, false);
        return true;
    }

    /// An app's menu in the mixer: the device it plays through and the one it records from
    void AppMenu(const Element& held, float x, float y)
    {
        std::wstring key = held.id;
        HWND owner = callbacks.owner ? callbacks.owner() : nullptr;
        const auto& snap = service.Get();
        auto app = std::find_if(snap.apps.begin(), snap.apps.end(), [&](const audio::App& a) { return a.key == key; });
        if (app == snap.apps.end() || !owner || !callbacks.to_screen)
            return;
        bool system = app->system_sounds;
        std::wstring app_name = app->name;
        HMENU menu = CreatePopupMenu();
        if (!menu)
            return;
        enum : UINT
        {
            cmd_output = 1,  ///< + 0 the default, + 1 + index into the outputs
            cmd_input = 500, ///< the same for the inputs
        };
        std::vector<std::wstring> outputs, inputs;
        bool supported = service.AppDevicesSupported() && !system;
        // lang: an app's menu; behind each is the list of devices; menu app
        for (auto [flow, ids, base, title] : { std::tuple { Flow::Output, &outputs, UINT(cmd_output), T(L"&Play through") },
                                               std::tuple { Flow::Input, &inputs, UINT(cmd_input), T(L"&Record from") } }) { // lang: menu app
            HMENU sub = CreatePopupMenu();
            std::wstring chosen = supported ? service.AppDevice(key, flow) : std::wstring();
            AppendMenuW(sub, MF_STRING | (chosen.empty() ? MF_CHECKED : 0u), base, T(L"&Default device")); // lang: for sound
            AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
            const auto& list = flow == Flow::Output ? snap.outputs : snap.inputs;
            for (const auto& d : list) {
                if (d.state != State::Active)
                    continue;
                ids->push_back(d.id);
                std::wstring text = Label(d);
                for (size_t at = 0; (at = text.find(L'&', at)) != std::wstring::npos; at += 2)
                    text.insert(at, 1, L'&');
                AppendMenuW(sub, MF_STRING | (_wcsicmp(chosen.c_str(), d.id.c_str()) == 0 ? MF_CHECKED : 0u),
                            base + UINT(ids->size()), text.c_str());
            }
            AppendMenuW(menu, MF_POPUP | (supported ? 0u : MF_GRAYED), reinterpret_cast<UINT_PTR>(sub), title);
        }
        POINT pt = callbacks.to_screen(x, y);
        UINT chosen;
        {
            modal::Scope menu_loop;
            chosen = UINT(TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x,
                                           pt.y, owner, nullptr));
        }
        DestroyMenu(menu);
        pressed = -1;
        if (chosen >= cmd_input && chosen <= cmd_input + inputs.size())
            service.SetAppDevice(key, Flow::Input, chosen == cmd_input ? std::wstring() : inputs[chosen - cmd_input - 1]);
        else if (chosen >= cmd_output && chosen <= cmd_output + outputs.size())
            service.SetAppDevice(key, Flow::Output, chosen == cmd_output ? std::wstring() : outputs[chosen - cmd_output - 1]);
        Reread();
    }

    bool MButtonUp(float x, float y)
    {
        int hit = HitTest(x, y);
        if (hit < 0 || !elements[hit].enabled)
            return false;
        Kind k = elements[hit].kind;
        if (k != Kind::MasterSlider && k != Kind::AppSlider && k != Kind::MasterMute && k != Kind::AppMute
            && k != Kind::DeviceMute)
            return false;
        Element e = elements[hit];
        ToggleMute(e);
        return true;
    }

    bool Wheel(float x, float y, int delta)
    {
        int hit = HitTest(x, y);
        if (hit < 0 || !elements[hit].enabled
            || (elements[hit].kind != Kind::MasterSlider && elements[hit].kind != Kind::AppSlider))
            return false;
        wheel_accum += delta;
        int steps = wheel_accum / WHEEL_DELTA;
        if (steps == 0)
            return true;
        wheel_accum -= steps * WHEEL_DELTA;
        Step(elements[hit], steps * 2);
        return true;
    }

    void Step(const Element& held, int delta)
    {
        Element e = held; // (a change lays the page out anew)
        switch (e.kind) {
        case Kind::MasterSlider:
        case Kind::AppSlider:
            {
                int volume = 0;
                bool muted = false;
                if (Values(e, volume, muted))
                    SetVolume(e, volume + delta);
            }
            break;
        default:
            break;
        }
    }

    /// Whether the page has Nova Lite's headset block (battery, noise control, sidetone), which
    /// is there while the default output is that headset
    bool HeadsetShown() const
    {
        const Device* d = service.Default(Flow::Output);
        return d && d->nova_lite;
    }

    /// The block came or went, and every row under it moved: the second click of a double-click
    /// would land on another control, so for that long no press counts
    void GuardRowsMoved(bool headset_before)
    {
        if (HeadsetShown() == headset_before)
            return;
        enable_guard_until = GetTickCount64() + GetDoubleClickTime();
        enable_guard_id.clear();
    }

    void Activate(const Element& held)
    {
        Element e = held; // (an action lays the page out anew)
        if (!e.enabled || e.busy)
            return;
        switch (e.kind) {
        case Kind::MasterMute:
        case Kind::DeviceMute:
        case Kind::AppMute:
            ToggleMute(e);
            break;
        case Kind::Device:
            {
                // The device sound goes through (or comes from): Windows' default device
                const Device* d = service.Find(e.id);
                if (!d || d->state != State::Active || d->default_audio) {
                    Invalidate();
                    break;
                }
                bool headset_before = HeadsetShown();
                service.SetDefault(e.id, Role::Audio);
                GuardRowsMoved(headset_before);
                Reread();
            }
            break;
        case Kind::Use:
            {
                const Device* d = service.Find(e.id);
                // (as its tooltip says: with no device to move the role to, it stays)
                if (!d || d->state != State::Active || (d->default_audio && !service.UnsetTarget(e.id, Role::Audio))) {
                    Invalidate();
                    break;
                }
                // (a toggle: the second click of a double-click must not undo the first)
                enable_guard_until = GetTickCount64() + GetDoubleClickTime();
                enable_guard_id = e.id;
                bool headset_before = HeadsetShown();
                if (d->default_audio)
                    service.UnsetDefault(e.id, Role::Audio);
                else
                    service.SetDefault(e.id, Role::Audio);
                GuardRowsMoved(headset_before);
                Reread();
            }
            break;
        case Kind::Phone:
            {
                const Device* d = service.Find(e.id);
                // (as its tooltip says: with no device to move calls to, it stays)
                if (!d || d->state != State::Active || (d->default_comms && !service.UnsetTarget(e.id, Role::Communications))) {
                    Invalidate();
                    break;
                }
                // The button toggles, and a double-click arrives as two clicks: the second would
                // take the role away again, and Windows gives it to the default device, not back
                // to the one that had it
                enable_guard_until = GetTickCount64() + GetDoubleClickTime();
                enable_guard_id = e.id;
                if (d->default_comms)
                    service.UnsetDefault(e.id, Role::Communications);
                else
                    service.SetDefault(e.id, Role::Communications);
                Reread();
            }
            break;
        case Kind::More:
            DeviceMenu(e, 0.f, 0.f, true);
            break;
        case Kind::Enable:
            Hold(e.id);
            enable_guard_until = GetTickCount64() + GetDoubleClickTime();
            enable_guard_id = e.id;
            service.SetEnabled(e.id, true);
            Reread();
            break;
        case Kind::Enhancements:
            if (const Device* d = service.Find(e.id)) {
                service.SetEnhancements(e.id, !d->enhancements);
                Reread();
            }
            break;
        case Kind::Spatial:
            SpatialMenu(e);
            break;
        case Kind::Choice:
            if (e.id == L"anc")
                service.SetNovaAnc(e.index == 0 ? "off" : e.index == 1 ? "transparency" : "anc");
            else
                service.SetNovaSidetone(e.index);
            Relayout();
            break;
        case Kind::Heading:
        case Kind::ShowAll:
            {
                // Folding moves every row under it: the second click of a double-click must not
                // land on whatever moved there
                folded_sections ^= FoldBit(e.id);
                settings::SetAudioFolded(folded_sections);
                enable_guard_until = GetTickCount64() + GetDoubleClickTime();
                enable_guard_id.clear();
                Relayout();
            }
            break;
        case Kind::Fold:
            {
                // Closing: the devices of this direction enabled or disabled here take their usual
                // places now (see `in_place`), so the line doesn't hide a device just switched on,
                // nor leave one just switched off outside. Opening keeps them where they are: the
                // line then stays under the mouse, and those under it show anyway.
                bool& open = unfolded[e.flow == Flow::Output ? 0 : 1];
                if (open)
                    std::erase_if(in_place, [&](const auto& item) {
                        const Device* d = service.Find(item.first);
                        return !d || d->flow == e.flow;
                    });
                /* Either way rows may move under the mouse: released ones above the line, the
                 * scroll pulled back when a scrolled page gets shorter, the rows revealed when it
                 * opens. The second click of a double-click, or a quick one on the line again,
                 * must not land on whatever moved there and make it the default. */
                enable_guard_until = GetTickCount64() + GetDoubleClickTime();
                enable_guard_id.clear();
                open = !open;
                Relayout();
            }
            break;
        case Kind::Foot:
            if (e.action == Action::SoundSettings) {
                if (callbacks.hide)
                    callbacks.hide();
                audio::OpenSoundSettings();
            } else if (e.action == Action::MoveBack && callbacks.move_back) {
                callbacks.move_back();
            }
            break;
        default:
            Invalidate();
            break;
        }
    }

    /// The Spatial button's menu: the spatial sound formats Windows offers, the one in use ticked
    void SpatialMenu(const Element& held)
    {
        Element e = held; // (the menu runs a message loop: the page may be laid out anew meanwhile)
        const Device* found = service.Find(e.id);
        HWND owner = callbacks.owner ? callbacks.owner() : nullptr;
        if (!found || !owner || !callbacks.to_screen || service.SpatialPending())
            return;
        Device d = *found;
        UINT n = UINT(d.spatial_options.size());
        if (n <= 1)
            return;
        HMENU menu = CreatePopupMenu();
        if (!menu)
            return;
        constexpr UINT cmd_spatial = 100;
        for (UINT i = 0; i < n; i++)
            AppendMenuW(menu, MF_STRING, cmd_spatial + i, SpatialName(d, i).c_str());
        if (d.spatial >= 0 && UINT(d.spatial) < n)
            CheckMenuRadioItem(menu, cmd_spatial, cmd_spatial + n - 1, cmd_spatial + UINT(d.spatial), MF_BYCOMMAND);
        POINT pt = callbacks.to_screen(e.rect.left, e.rect.bottom + 2.f);
        UINT chosen;
        {
            modal::Scope menu_loop;
            chosen = UINT(TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN,
                                           pt.x, pt.y, owner, nullptr));
        }
        DestroyMenu(menu);
        pressed = -1;
        if (chosen >= cmd_spatial && chosen < cmd_spatial + n && int(chosen - cmd_spatial) != d.spatial)
            SetSpatial(d.id, int(chosen - cmd_spatial));
        Invalidate();
    }

    /// The device's menu: its defaults, mute, enhancements and spatial sound, disable or enable,
    /// and its Windows properties. From its "…" button (below the button) or a right-click (at the
    /// point).
    void DeviceMenu(const Element& held, float x, float y, bool from_button)
    {
        Element e = held; // (the menu runs a message loop: the page may be laid out anew meanwhile)
        const Device* found = service.Find(e.id);
        HWND owner = callbacks.owner ? callbacks.owner() : nullptr;
        if (!found || !owner || !callbacks.to_screen)
            return;
        Device d = *found;
        HMENU menu = CreatePopupMenu();
        if (!menu)
            return;
        enum : UINT
        {
            cmd_default = 1,
            cmd_comms,
            cmd_enhancements,
            cmd_enable,
            cmd_properties,
            cmd_mute,
            cmd_spatial = 100,
            cmd_order = 200, ///< + role * 10 + 0 sooner, 1 later, 2 forget
        };
        bool active = d.state == State::Active;
        bool enabled = d.state != State::Disabled; // (unplugged too: it can be disabled)
        // While it has the role, the item takes it away; Windows always has a default, so the role
        // goes to another device, which the item names (it may not be the one expected). Greyed
        // where there is no other.
        auto role_item = [&](UINT cmd, bool is_default, Role role, const wchar_t* set, const wchar_t* unset, const wchar_t* unset_to) {
            if (!is_default) {
                AppendMenuW(menu, MF_STRING, cmd, set);
                return;
            }
            const Device* target = service.UnsetTarget(d.id, role);
            std::wstring text = target ? lang::Fill(unset_to, { ForMenu(Label(*target)) }) : std::wstring(unset);
            AppendMenuW(menu, MF_STRING | (target ? 0u : MF_GRAYED), cmd, text.c_str());
        };
        if (active) {
            role_item(cmd_default, d.default_audio, Role::Audio, T(L"Use as the &default device"), // lang: menu device; place default
                      T(L"Stop using as &default"),                                                // lang: a sound device; menu device; place default
                      T(L"Stop using as &default (moves to %1)")); // lang: a sound device; menu device; place default; %1 is the one that takes its place
            role_item(cmd_comms, d.default_comms, Role::Communications, T(L"Use as the default &communications device"), // lang: menu device; place calls
                      T(L"Stop using for &calls"),                                                                       // lang: a sound device; menu device; place calls
                      T(L"Stop using for &calls (moves to %1)")); // lang: a sound device; menu device; place calls; %1 is the one that takes its place
        }
        // Mute for any device, not only the default one the page's mute button acts on: the
        // headset's microphone used for calls can be muted without making it the default
        bool can_mute = active && d.has_volume;
        if (active && (can_mute || d.has_enhancements || !d.spatial_options.empty()))
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        if (can_mute)
            AppendMenuW(menu, MF_STRING, cmd_mute, DeviceMuted(d) ? T(L"Un&mute") : T(L"&Mute")); // lang: menu device; place mute
        if (active && d.has_enhancements)
            AppendMenuW(menu, MF_STRING | (d.enhancements ? MF_CHECKED : 0u), cmd_enhancements, T(L"Audio &enhancements")); // lang: menu device
        if (active && !d.spatial_options.empty()) {
            if (HMENU spatial = CreatePopupMenu()) {
                UINT n = UINT(d.spatial_options.size());
                for (UINT i = 0; i < n; i++)
                    AppendMenuW(spatial, MF_STRING, cmd_spatial + i, SpatialName(d, i).c_str());
                if (d.spatial >= 0 && UINT(d.spatial) < n)
                    CheckMenuRadioItem(spatial, cmd_spatial, cmd_spatial + n - 1, cmd_spatial + UINT(d.spatial), MF_BYCOMMAND);
                // (greyed while a change is under way: it would step from the old setting)
                AppendMenuW(menu, MF_POPUP | (service.SpatialPending() ? MF_GRAYED : 0u), reinterpret_cast<UINT_PTR>(spatial),
                            T(L"&Spatial sound")); // lang: menu device
            }
        }
        // The order the roles come back in (Remember): the list, this device ticked in it, and
        // moving or forgetting it
        bool order_items = false;
        if (service.Remembering()) {
            const Role roles[2] = { Role::Audio, Role::Communications };
            // lang: which device takes over when one is unplugged; menu device; menu disabled device
            const wchar_t* titles[2] = { T(L"Default device &order"), T(L"Device orde&r for calls") };
            for (int r = 0; r < 2; r++) {
                std::vector<std::wstring> order = service.Choices(d.flow, roles[r]);
                if (order.empty())
                    continue;
                HMENU sub = CreatePopupMenu();
                if (!sub)
                    continue;
                auto at = std::find(order.begin(), order.end(), d.id);
                for (size_t i = 0; i < order.size(); i++) {
                    const Device* other = service.Find(order[i]);
                    // (named as its row is: the hardware where Windows' own name is a generic one)
                    const auto& same = d.flow == Flow::Output ? service.Get().outputs : service.Get().inputs;
                    std::wstring name = other ? DeviceRowName(*other, same) : service.NameOf(order[i]);
                    if (name.empty())
                        name = T(L"Unknown device");
                    std::wstring text = std::to_wstring(i + 1) + L".  " + ForMenu(name);
                    // lang: %1 is a sound device
                    if (other && other->state != State::Active)
                        text = lang::Fill(other->state == State::Disabled ? T(L"%1 (disabled)") : T(L"%1 (not plugged in)"), { text });
                    else if (!other)
                        text = lang::Fill(T(L"%1 (not connected)"), { text }); // lang: %1 is a device
                    bool self = order[i] == d.id;
                    AppendMenuW(sub, MF_STRING | (self ? MF_CHECKED : MF_GRAYED), 0, text.c_str());
                }
                AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
                bool in = at != order.end();
                UINT base = cmd_order + UINT(r) * 10;
                AppendMenuW(sub, MF_STRING | (in && at != order.begin() ? 0u : MF_GRAYED), base + 0, T(L"Move &up")); // lang: in the order; menu order
                AppendMenuW(sub, MF_STRING | (in && at + 1 != order.end() ? 0u : MF_GRAYED), base + 1, T(L"Move &down")); // lang: in the order; menu order
                AppendMenuW(sub, MF_STRING | (in ? 0u : MF_GRAYED), base + 2, T(L"&Forget this device")); // lang: menu order
                if (!order_items && active)
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), titles[r]);
                order_items = true;
            }
        }
        if (active || order_items)
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, cmd_enable, enabled ? T(L"D&isable")   // lang: a sound device, in Windows; menu device
                                                             : T(L"&Enable")); // lang: a sound device, in Windows; menu disabled device
        AppendMenuW(menu, MF_STRING, cmd_properties, T(L"&Properties…")); // lang: Windows' own window about a device; menu device; menu disabled device

        POINT pt = from_button ? callbacks.to_screen(e.rect.right, e.rect.bottom + 2.f) : callbacks.to_screen(x, y);
        UINT align = from_button ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
        UINT chosen;
        {
            modal::Scope menu_loop;
            chosen = UINT(TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY | align | TPM_TOPALIGN, pt.x,
                                           pt.y, owner, nullptr));
        }
        DestroyMenu(menu); // (and the submenu with it)
        pressed = -1;

        switch (chosen) {
        case 0:
            Invalidate();
            return;
        case cmd_default:
            if (d.default_audio)
                service.UnsetDefault(d.id, Role::Audio);
            else
                service.SetDefault(d.id, Role::Audio);
            break;
        case cmd_comms:
            if (d.default_comms)
                service.UnsetDefault(d.id, Role::Communications);
            else
                service.SetDefault(d.id, Role::Communications);
            break;
        case cmd_enhancements:
            service.SetEnhancements(d.id, !d.enhancements);
            break;
        case cmd_mute:
            {
                // (as the mute buttons do: shown at once, Windows' own value a moment later)
                Element m {};
                m.kind = Kind::Device;
                m.id = d.id;
                ToggleMute(m);
            }
            return;
        case cmd_enable:
            Hold(d.id);
            service.SetEnabled(d.id, !enabled);
            break;
        case cmd_properties:
            if (callbacks.hide)
                callbacks.hide();
            audio::OpenProperties(d);
            return;
        default:
            if (chosen >= cmd_order && chosen < cmd_order + 20) {
                Role role = (chosen - cmd_order) / 10 ? Role::Communications : Role::Audio;
                UINT what = (chosen - cmd_order) % 10;
                bool changed = what == 2 ? service.ForgetChoice(d.flow, role, d.id) : service.MoveChoice(d.flow, role, d.id, what == 0 ? -1 : 1);
                if (changed && role == Role::Audio)
                    OrderChanged(d, what != 2);
                break;
            }
            if (chosen >= cmd_spatial && chosen < cmd_spatial + d.spatial_options.size()) {
                SetSpatial(d.id, int(chosen - cmd_spatial));
                Invalidate();
                return;
            }
            break;
        }
        Reread();
    }

    //-----------------------------------------------------------------------
    // Keyboard

    std::vector<int> Focusable() const
    {
        std::vector<int> list;
        for (int i = 0; i < int(elements.size()); i++) {
            const auto& e = elements[i];
            // (the row of a device that can't be used does nothing, its Enable or its "…" is the stop)
            if (e.interactive && e.enabled && !(e.kind == Kind::Device && e.off))
                list.push_back(i);
        }
        return list;
    }

    int FocusCount() const { return int(Focusable().size()); }

    const Element* Focused(int index) const
    {
        auto list = Focusable();
        if (index < 0 || index >= int(list.size()))
            return nullptr;
        return &elements[list[index]];
    }

    D2D1_RECT_F FocusRect(int index) const
    {
        const Element* e = Focused(index);
        return e ? e->rect : D2D1_RECT_F {};
    }

    void KeyActivate(int index)
    {
        const Element* e = Focused(index);
        if (!e || e->kind == Kind::MasterSlider || e->kind == Kind::AppSlider)
            return;
        Activate(*e);
    }

    bool KeyMenu(int index)
    {
        const Element* e = Focused(index);
        if (e && e->kind == Kind::Spatial) {
            SpatialMenu(*e);
            return true;
        }
        if (e && (e->kind == Kind::AppMute || e->kind == Kind::AppSlider)) {
            Element app = *e;
            AppMenu(app, app.rect.left, app.rect.bottom + 2.f);
            return true;
        }
        if (!e || !OpensMenu(*e))
            return false;
        // (below the row's "…" where it has one, else below the control)
        for (const auto& m : elements)
            if (m.kind == Kind::More && m.id == e->id && m.flow == e->flow) {
                DeviceMenu(m, 0.f, 0.f, true);
                return true;
            }
        DeviceMenu(*e, 0.f, 0.f, true);
        return true;
    }

    bool KeyStep(int index, int delta)
    {
        const Element* e = Focused(index);
        if (!e)
            return false;
        switch (e->kind) {
        case Kind::MasterSlider:
        case Kind::AppSlider:
            {
                const Device* d = e->kind == Kind::MasterSlider ? service.Find(e->id) : nullptr;
                Step(*e, nova::KeyStep(d && d->nova_lite, delta));
            }
            return true;
        default:
            return false;
        }
    }

    /// For screen readers: every stop, and the lines that only say something
    std::vector<reader::Item> Describe() const
    {
        using reader::Role;
        std::vector<reader::Item> items;
        const auto stops = Focusable();
        for (int i = 0; i < int(elements.size()); i++) {
            const Element& e = elements[i];
            auto at = std::find(stops.begin(), stops.end(), i);
            bool line = e.kind == Kind::Message || e.kind == Kind::HeadsetInfo || e.kind == Kind::Battery;
            if (at == stops.end() && !line)
                continue;
            reader::Item item;
            item.rect = e.rect;
            item.enabled = e.enabled && !e.busy;
            item.stop = at == stops.end() ? -1 : int(at - stops.begin());
            item.id = L"a" + std::to_wstring(int(e.kind)) + L"." + std::to_wstring(int(e.flow)) + L"." + std::to_wstring(int(e.action))
                + L"." + std::to_wstring(e.kind == Kind::Battery ? 0 : e.index) + L"." + e.id;
            const Device* d = e.id.empty() || IsApp(e) ? nullptr : service.Find(e.id);
            const std::wstring device = d ? Label(*d) : std::wstring();
            int volume = 0;
            bool muted = false;
            Values(e, volume, muted);
            item.on = e.on;
            switch (e.kind) {
            case Kind::Heading:
            case Kind::Fold:
                item.role = Role::Fold;
                item.name = e.text;
                break;
            case Kind::ShowAll:
                item.role = Role::Fold;
                item.name = e.flow == Flow::Output ? T(L"All output devices") : T(L"All input devices"); // lang: for a screen reader; sound devices
                break;
            case Kind::MasterMute:
            case Kind::DeviceMute:
            case Kind::AppMute:
                item.role = Role::Switch;
                item.name = lang::Fill(T(L"Mute %1"), { e.kind == Kind::AppMute ? AppOn(e.id) : device });
                item.on = muted;
                break;
            case Kind::MasterSlider:
            case Kind::AppSlider:
                item.role = Role::Slider;
                item.name = e.kind == Kind::AppSlider ? lang::Fill(T(L"Volume of %1"), { AppOn(e.id) })
                    : e.flow == Flow::Output          ? lang::Fill(T(L"Output volume, %1"), { device }) // lang: for a screen reader; %1 is a sound device
                                                      : lang::Fill(T(L"Input volume, %1"), { device }); // lang: for a screen reader; %1 is a microphone
                item.number = volume;
                break;
            case Kind::Enhancements:
                item.role = Role::Switch;
                item.name = lang::Fill(T(L"Audio enhancements, %1"), { device }); // lang: for a screen reader; %1 is a sound device
                break;
            case Kind::Spatial:
                item.role = Role::Button;
                item.name = lang::List({ e.text, device });
                break;
            case Kind::Device:
                item.role = Role::Choice;
                item.name = device;
                if (!e.status.empty())
                    item.name = lang::List({ item.name, e.status });
                if (muted)
                    item.name = lang::List({ item.name, T(L"muted") }); // lang: a sound device; after its name and a comma
                break;
            case Kind::Use:
                item.role = Role::Switch;
                item.name = lang::Fill(T(L"Default device, %1"), { device }); // lang: for a screen reader: a switch; %1 is a sound device
                break;
            case Kind::Phone:
                item.role = Role::Switch;
                item.name = lang::Fill(T(L"Default device for calls, %1"), { device }); // lang: for a screen reader: a switch; %1 is a sound device
                break;
            case Kind::More:
                item.role = Role::Button;
                item.name = lang::Fill(T(L"More options, %1"), { device }); // lang: for a screen reader: a button; %1 is a sound device
                break;
            case Kind::Enable:
                item.role = Role::Button;
                item.name = lang::Fill(T(L"Enable %1"), { device }); // lang: for a screen reader: a button; %1 is a sound device
                break;
            case Kind::Choice:
                item.role = Role::Choice;
                // lang: for a screen reader; %1 is "Off", "Low"...
                item.name = lang::Fill(e.id == L"anc" ? T(L"Noise control %1") : T(L"Sidetone %1"), { e.text });
                break;
            case Kind::Message:
            case Kind::HeadsetInfo:
            case Kind::Battery:
                item.role = Role::Text;
                item.id += e.kind == Kind::Battery ? std::to_wstring(i) : e.text;
                item.name = e.kind == Kind::Battery && e.on ? lang::List({ e.text, T(L"charging") }) : e.text; // lang: a battery; after "Headset 80%" and a comma
                item.on = false;
                break;
            default:
                item.role = Role::Button;
                item.name = e.text;
                break;
            }
            items.push_back(std::move(item));
        }
        return items;
    }

    //-----------------------------------------------------------------------
    // Ticks

    bool Tick()
    {
        bool with_apps = ticks++ % 30 == 0;
        bool relayout = false;
        bool changed = service.Poll(with_apps, relayout);
        // A value set here gives way to Windows' own once its time is up
        ULONGLONG now = GetTickCount64();
        bool expired = false;
        for (auto it = overrides.begin(); it != overrides.end();) {
            if (now >= it->second.until) {
                it = overrides.erase(it);
                expired = true;
            } else {
                ++it;
            }
        }
        // (apps came or went, Nova Lite headset changed, or a non-default device muted/unmuted:
        // nothing the user did, so nothing moves under the mouse)
        if (!relayout && (GlyphButtonsChanged() || NovaChanged()))
            relayout = true;
        if (relayout)
            RelayoutInPlace();
        return changed || expired || relayout;
    }

    void Shown(bool visible)
    {
        shown = visible;
        reorder.reset();
        for (int f = 0; f < 2; f++)
            arranged[f] = service.Choices(f == 0 ? Flow::Output : Flow::Input, Role::Audio);
        drag = -1;
        pressed = -1;
        wheel_accum = 0;
        pointer_in = false;
        if (!visible) {
            hover = -1;
            overrides.clear();
            // (a refused spatial change was said until now)
            spatial_refusal = {};
            // (the levels stop being read: what was read last doesn't stay up, frozen)
            levels_live = false;
            // (nor are the microphones listened to)
            if (listening) {
                service.Listen(false);
                listening = false;
            }
            // Devices enabled or disabled while it was open take their usual places next time
            in_place.clear();
            enable_guard_until = 0;
            return;
        }
        // (the other page, the tab's or the audio icon's, may have folded a section since)
        folded_sections = settings::GetAudioFolded();
        // Read everything again now (devices, defaults, volumes, effects, apps, then the levels),
        // so the flyout opens laid out and drawn with what changed while the page was away, not
        // with what was there when it last closed and then a jump. All of it, not only the
        // levels: after Windows Audio restarted, what was read before no longer answers, and
        // Windows may not have said anything.
        service.Refresh();
        TakeRefusal();
        // The microphones' levels show what they hear while the page is on screen, not only
        // while an app records (after the read, so the streams open on the devices just found)
        if (!listening) {
            service.Listen(true);
            listening = true;
        }
        bool relayout = false;
        service.Poll(true, relayout);
        levels_live = true;
        ticks = 1; // (the apps were just looked for)
        Relayout();
    }
};

//---------------------------------------------------------------------------

AudioPanel::AudioPanel(audio::Service& service, Host host, Callbacks callbacks)
    : impl(std::make_unique<Impl>(service, host, std::move(callbacks)))
{
}

AudioPanel::~AudioPanel() = default;

void AudioPanel::OnAudioChanged()
{
    impl->TakeRefusal();
    if (!impl->shown)
        return;
    if (impl->service.Get().available != impl->last_available)
        impl->Relayout();
    else
        impl->RelayoutInPlace();
}

float AudioPanel::Layout(float width)
{
    return impl->Layout(width);
}

void AudioPanel::Draw(const UiContext& ui)
{
    impl->Draw(ui);
}

void AudioPanel::MouseMove(float x, float y)
{
    impl->MouseMove(x, y);
}

void AudioPanel::MouseLeave()
{
    impl->MouseLeave();
}

bool AudioPanel::LButtonDown(float x, float y)
{
    return impl->LButtonDown(x, y);
}

void AudioPanel::LButtonUp(float x, float y)
{
    impl->LButtonUp(x, y);
}

bool AudioPanel::RButtonUp(float x, float y)
{
    return impl->RButtonUp(x, y);
}

bool AudioPanel::MButtonUp(float x, float y)
{
    return impl->MButtonUp(x, y);
}

bool AudioPanel::Wheel(float x, float y, int delta)
{
    return impl->Wheel(x, y, delta);
}

std::wstring AudioPanel::TipAt(float x, float y) const
{
    return impl->TipAt(x, y);
}

int AudioPanel::FocusCount() const
{
    return impl->FocusCount();
}

void AudioPanel::SetFocus(int index, bool show)
{
    impl->SetFocus(index, show);
}

int AudioPanel::FocusAfterLayout() const
{
    return impl->focus_after;
}

D2D1_RECT_F AudioPanel::FocusRect(int index) const
{
    return impl->FocusRect(index);
}

void AudioPanel::KeyActivate(int index)
{
    impl->KeyActivate(index);
}

bool AudioPanel::KeyMenu(int index)
{
    return impl->KeyMenu(index);
}

bool AudioPanel::KeyDelete(int /*index*/)
{
    return false;
}

bool AudioPanel::KeyStep(int index, int delta)
{
    return impl->KeyStep(index, delta);
}

std::vector<reader::Item> AudioPanel::Describe() const
{
    return impl->Describe();
}

bool AudioPanel::Tick()
{
    return impl->Tick();
}

void AudioPanel::Shown(bool visible)
{
    impl->Shown(visible);
}

void AudioPanel::DiscardResources()
{
    impl->DiscardResources();
}

std::wstring DeviceRowName(const audio::Device& d, const std::vector<audio::Device>& same_flow)
{
    if (NamedByHardware(d, same_flow))
        return d.adapter;
    return d.full_name.empty() ? d.name : d.full_name;
}
