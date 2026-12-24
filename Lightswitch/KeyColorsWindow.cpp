// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
//
// The window around the "Key colors" view (KeyColorsView.hpp): its handle, its drawing target, its
// menus and questions, and its line to the lighting engine.

#include "KeyColorsWindow.hpp"

#include "DarkWindow.hpp"
#include "KeyColorsView.hpp"
#include "InfoWindow.hpp"
#include "Modal.hpp"
#include "UiTheme.hpp"
#include "WindowParts.hpp"

#include <memory>

#include <commctrl.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <uxtheme.h>
#include <wincodec.h>
#include <windowsx.h>

namespace key_colors_window {

namespace {

constexpr wchar_t class_name[] = L"LightswitchKeyColors";
/// A screen reader asked for something: done once its call has returned (see Access.hpp)
constexpr UINT WM_ACCESS = WM_APP + 1;

const wchar_t* Title(bool keyboard) { return keyboard ? T(L"Lightswitch — Key colors") : T(L"Lightswitch — LED colors"); }

struct Window final : public Owner
{
    lighting::Engine& engine;
    std::string zone_key;  ///< the zone or part it was opened for
    std::string whole_key; ///< ... and what its colors are stored under
    bool keyboard;
    HWND hwnd = nullptr, tip = nullptr;
    UINT dpi = 96;
    ID2D1HwndRenderTarget* target = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    std::unique_ptr<View> view;
    std::unique_ptr<reader::Window> access;
    /// A menu or question of this window has its loop on the stack, and returns into it: until then
    /// the window can't close, nor ask a second time
    int loops = 0;
    struct Loop
    {
        Window& w;
        modal::Scope scope;
        explicit Loop(Window& window) : w(window) { w.loops++; }
        ~Loop() { w.loops--; }
        Loop(const Loop&) = delete;
        Loop& operator=(const Loop&) = delete;
    };

    Window(lighting::Engine& e, std::string key, const KeyZone& zone)
        : engine(e), zone_key(std::move(key)), whole_key(zone.key), keyboard(zone.keyboard), view(std::make_unique<View>(zone, this))
    {
    }
    ~Window() override
    {
        access.reset();
        DiscardTarget();
    }
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    float Scale() const { return float(dpi) / 96.f; }

    // Owner
    std::optional<KeyZone> Zone() override { return engine.GetKeyZone(zone_key); }
    lighting::CustomColors CustomColors() override { return engine.GetCustomColors(); }
    void SetCustomColor(int slot, std::optional<uint32_t> color) override { engine.SetCustomColor(slot, color); }
    int Palette() override { return engine.GetColorPalette(); }
    void SetPalette(int palette) override { engine.SetColorPalette(palette); }
    void Show(std::optional<lighting::keycolors::Colors> colors) override { engine.PreviewKeyColors(whole_key, std::move(colors)); }
    void Store(const lighting::keycolors::Colors& colors) override { engine.SetKeyColors(whole_key, colors); }
    void Redraw() override
    {
        if (hwnd)
            InvalidateRect(hwnd, nullptr, FALSE);
    }
    void Capture(bool on) override
    {
        if (on)
            SetCapture(hwnd);
        else if (GetCapture() == hwnd)
            ReleaseCapture();
    }
    void SetTimer(UINT_PTR id, UINT ms) override
    {
        if (!hwnd)
            return;
        if (ms)
            ::SetTimer(hwnd, id, ms, nullptr);
        else
            KillTimer(hwnd, id);
    }
    void HideTip() override
    {
        if (tip)
            SendMessageW(tip, TTM_POP, 0, 0);
    }
    int RowMenu(const D2D1_RECT_F& at, int palette) override
    {
        HMENU menu = CreatePopupMenu();
        if (!menu)
            return 0;
        for (int i = 0; i <= num_palettes; i++)
            AppendMenuW(menu, MF_STRING, UINT_PTR(i + 1), i ? lang::Text(palettes[i - 1].name) : T(L"My colors"));
        CheckMenuRadioItem(menu, 1, UINT(num_palettes + 1), UINT(palette + 1), MF_BYCOMMAND);
        return Menu(menu, at);
    }
    int SlotMenu(const D2D1_RECT_F& at, bool can_save, bool filled) override
    {
        HMENU menu = CreatePopupMenu();
        if (!menu)
            return 0;
        AppendMenuW(menu, MF_STRING | (can_save ? 0u : MF_GRAYED), 1,
                    filled ? T(L"&Replace with the selected color") : T(L"&Save the selected color here"));
        AppendMenuW(menu, MF_STRING | (filled ? 0u : MF_GRAYED), 2, T(L"R&emove"));
        return Menu(menu, at);
    }
    void Close(bool ask) override
    {
        if (!loops && (!ask || MayClose()))
            DestroyWindow(hwnd);
    }

    int Menu(HMENU menu, const D2D1_RECT_F& at)
    {
        POINT p = { LONG(std::lround(at.left * Scale())), LONG(std::lround((at.bottom + 2.f) * Scale())) };
        ClientToScreen(hwnd, &p);
        int chosen;
        {
            Loop loop(*this);
            chosen = int(TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, p.x, p.y,
                                          hwnd, nullptr));
        }
        DestroyMenu(menu);
        return chosen;
    }

    /// Asks about changes; false: the window stays
    bool MayClose()
    {
        if (loops)
            return false;
        if (!view->Changed())
            return true;
        int answer;
        {
            Loop loop(*this);
            answer = info_window::Ask(hwnd, Title(keyboard), T(L"Save your changes?"), { { IDYES, T(L"&Save") }, { IDNO, T(L"Do&n't save") }, { IDCANCEL, T(L"Cancel") } }, IDYES, IDCANCEL); // lang: a button: the changes are dropped
        }
        if (answer == IDYES)
            view->Store();
        return answer == IDYES || answer == IDNO;
    }

    void Resized()
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        if (target && FAILED(target->Resize(D2D1::SizeU(UINT32(std::max<LONG>(1, rc.right)), UINT32(std::max<LONG>(1, rc.bottom))))))
            DiscardTarget();
        view->SetSize(float(rc.right) / Scale(), float(rc.bottom) / Scale(), dpi);
    }

    void UpdateTheme()
    {
        bool contrast = theme::IsHighContrast(), dark = theme::AreAppsDark(); // (as the other settings windows)
        view->SetColors(ui_theme::MakeColors(dark, contrast, false), contrast);
        const bool dark_frame = dark && !contrast;
        dark_window::TitleBar(hwnd, dark_frame);
        if (tip)
            SetWindowTheme(tip, dark_frame ? L"DarkMode_Explorer" : nullptr, nullptr);
    }

    bool CreateTarget()
    {
        if (!view->Factory())
            return false;
        RECT rc;
        GetClientRect(hwnd, &rc);
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                                  D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), float(dpi),
                                                  float(dpi));
        auto window = D2D1::HwndRenderTargetProperties(
            hwnd, D2D1::SizeU(UINT32(std::max<LONG>(1, rc.right)), UINT32(std::max<LONG>(1, rc.bottom))));
        if (FAILED(view->Factory()->CreateHwndRenderTarget(&props, &window, &target)))
            return false;
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        D2D1_COLOR_F black = D2D1::ColorF(0, 0, 0, 1);
        if (FAILED(target->CreateSolidColorBrush(&black, nullptr, &brush)))
            DiscardTarget();
        return target != nullptr;
    }

    void DiscardTarget()
    {
        Release(brush);
        Release(target);
    }

    void Paint(bool again = false)
    {
        if (!target && !CreateTarget())
            return;
        target->BeginDraw();
        view->Draw(target, brush);
        if (target->EndDraw() == D2DERR_RECREATE_TARGET) {
            DiscardTarget();
            // Made again and drawn at once, once only: a device that stays lost can't keep it drawing
            if (!again)
                Paint(true);
        }
    }
};

Window* instance = nullptr;

LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    Window* w = instance && instance->hwnd == hwnd ? instance : nullptr;
    if (!w)
        return DefWindowProcW(hwnd, message, wParam, lParam);
    View& view = *w->view;
    bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    auto x = [&] { return float(GET_X_LPARAM(lParam)) / w->Scale(); };
    auto y = [&] { return float(GET_Y_LPARAM(lParam)) / w->Scale(); };
    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        w->Paint();
        EndPaint(hwnd, &ps);
        if (w->access)
            w->access->Changed();
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_GETOBJECT: {
        LRESULT result = 0;
        if (!w->access)
            w->access = std::make_unique<reader::Window>(hwnd, view, Title(w->keyboard), WM_ACCESS);
        if (w->access->GetObject(wParam, lParam, result))
            return result;
        break;
    }
    case WM_ACCESS:
        if (w->access)
            w->access->Do(); // (last: it may close the window)
        return 0;
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED)
            w->Resized();
        return 0;
    case WM_GETMINMAXINFO: {
        RECT frame = { 0, 0, LONG(least_w * w->Scale()), LONG(least_h * w->Scale()) };
        AdjustWindowRectExForDpi(&frame, DWORD(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE, DWORD(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)),
                                 w->dpi);
        reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize =
            window_parts::LeastSize(hwnd, { frame.right - frame.left, frame.bottom - frame.top });
        return 0;
    }
    case WM_DPICHANGED: {
        w->dpi = HIWORD(wParam);
        w->DiscardTarget();
        const RECT* to = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd, nullptr, to->left, to->top, to->right - to->left, to->bottom - to->top, SWP_NOZORDER | SWP_NOACTIVATE);
        w->Resized(); // (also when the size stayed the same)
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
    case WM_DWMCOLORIZATIONCOLORCHANGED:
    case WM_SYSCOLORCHANGE: w->UpdateTheme(); break;
    case WM_INPUTLANGCHANGE: view.LanguageChanged(); break;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE)
            view.Deactivated();
        break;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&track);
        view.MouseMove(x(), y());
        return 0;
    }
    case WM_MOUSELEAVE: view.MouseLeave(); return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: view.MouseDown(x(), y(), ctrl, shift); return 0;
    case WM_LBUTTONUP: view.MouseUp(x(), y(), ctrl || shift); return 0;
    case WM_RBUTTONUP: view.RightClick(x(), y()); return 0;
    case WM_CAPTURECHANGED:
        if (HWND(lParam) != hwnd)
            view.LetGo();
        return 0;
    case WM_MOUSEWHEEL: view.Wheel(GET_WHEEL_DELTA_WPARAM(wParam), (wParam & MK_SHIFT) != 0); return 0;
    case WM_MOUSEHWHEEL: view.Wheel(-GET_WHEEL_DELTA_WPARAM(wParam), true); return 0;
    case WM_KEYDOWN:
        if (view.PressedForSelection(wParam, lParam) || view.KeyDown(wParam, ctrl, shift))
            return 0;
        break;
    case WM_SYSKEYDOWN: // (Alt, F10 and what is pressed with them)
        if (view.PressedForSelection(wParam, lParam))
            return 0;
        if (wParam == VK_F10 && view.KeyDown(wParam, ctrl, shift))
            return 0;
        break;
    case WM_SYSCHAR: // (nor does what is pressed with Alt look for a menu, and beep)
        if (view.Pressing())
            return 0;
        break;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        // Print Screen is only ever let go of; and while keys are selected, Alt opens no menu
        if (wParam == VK_SNAPSHOT && view.PressedForSelection(wParam, lParam))
            return 0;
        if (message == WM_SYSKEYUP && view.PressedForSelection(0, 0))
            return 0;
        break;
    case WM_TIMER: {
        POINT p {};
        GetCursorPos(&p);
        ScreenToClient(hwnd, &p);
        view.Tick(wParam, float(p.x) / w->Scale(), float(p.y) / w->Scale());
        return 0;
    }
    case WM_NOTIFY: {
        auto* header = reinterpret_cast<NMHDR*>(lParam);
        if (header && w->tip && header->hwndFrom == w->tip && header->code == TTN_GETDISPINFOW) {
            reinterpret_cast<NMTTDISPINFOW*>(lParam)->lpszText = const_cast<wchar_t*>(view.TipText());
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        if (w->MayClose())
            DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        // What was only shown goes; what was stored shows again
        w->Show(std::nullopt);
        instance = nullptr;
        delete w;
        return 0;
    default: break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void CreateTip(Window& w)
{
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);
    w.tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT,
                            CW_USEDEFAULT, CW_USEDEFAULT, w.hwnd, nullptr, g_module, nullptr);
    if (!w.tip)
        return;
    TOOLINFOW tool = { sizeof(tool) };
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.hwnd = w.hwnd;
    tool.uId = reinterpret_cast<UINT_PTR>(w.hwnd);
    tool.lpszText = LPSTR_TEXTCALLBACKW;
    SendMessageW(w.tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    SendMessageW(w.tip, TTM_SETMAXTIPWIDTH, 0, 420);
}

bool SavePng(IWICImagingFactory* wic, IWICBitmap* bitmap, const wchar_t* path)
{
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    bool ok = SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path, GENERIC_WRITE))
        && SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))
        && SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr))
        && SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->WriteSource(bitmap, nullptr)) && SUCCEEDED(frame->Commit())
        && SUCCEEDED(encoder->Commit());
    Release(frame);
    Release(encoder);
    Release(stream);
    return ok;
}

/// What a picture for the design previews shows
struct Preview
{
    KeyZone zone;                  ///< made up; no engine is asked
    std::optional<Pick> selected;
    int width = 904, height = 541; ///< in DIPs
    UINT dpi = 144;
    bool dark = true, high_contrast = false, connected = true;
    int focus = -1;                ///< the cell the keyboard is on, -1: none shown
    bool pressing = false;         ///< "Press a key" is on
};

void Set(View& view, const Preview& p)
{
    view.SetColors(ui_theme::MakeColors(p.dark, p.high_contrast, false), p.high_contrast);
    view.SetConnected(p.connected);
    view.SetSize(float(p.width), float(p.height), p.dpi);
    if (p.selected)
        view.Select(*p.selected);
    if (p.pressing)
        view.SetPressing(true);
    if (p.focus >= 0)
        view.ShowFocus(p.focus);
}

bool Render(const std::wstring& path, const Preview& preview)
{
    View view(preview.zone, nullptr);
    Set(view, preview);
    IWICImagingFactory* wic = nullptr;
    IWICBitmap* bitmap = nullptr;
    ID2D1RenderTarget* target = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    bool ok = false;
    auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                              D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                              float(preview.dpi), float(preview.dpi));
    D2D1_COLOR_F black = D2D1::ColorF(0, 0, 0, 1);
    if (view.Factory()
        && SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))
        && SUCCEEDED(wic->CreateBitmap(UINT(MulDiv(preview.width, int(preview.dpi), 96)), UINT(MulDiv(preview.height, int(preview.dpi), 96)),
                                       GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap))
        && SUCCEEDED(view.Factory()->CreateWicBitmapRenderTarget(bitmap, &props, &target))
        && SUCCEEDED(target->CreateSolidColorBrush(&black, nullptr, &brush))) {
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        target->BeginDraw();
        view.Draw(target, brush);
        ok = SUCCEEDED(target->EndDraw()) && SavePng(wic, bitmap, path.c_str());
    }
    Release(brush);
    Release(target);
    Release(bitmap);
    Release(wic);
    return ok;
}

std::string ReadOut(const Preview& preview)
{
    View view(preview.zone, nullptr);
    Set(view, preview);
    std::wstring text;
    for (const auto& i : view.AccessItems())
        text += reader::ReadOut(i) + L"\n";
    int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size_t(std::max(length, 0)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), length, nullptr, nullptr);
    return out;
}

} // namespace

void Show(lighting::Engine& engine, std::string zone_key)
{
    if (instance) {
        HWND open = instance->hwnd;
        if (instance->zone_key == zone_key || !instance->MayClose()) {
            if (IsIconic(open))
                ShowWindow(open, SW_RESTORE);
            SetForegroundWindow(GetLastActivePopup(open)); // (its question, while it asks one)
            return;
        }
        DestroyWindow(open);
    }
    auto zone = engine.GetKeyZone(zone_key);
    if (!zone)
        return; // (the device went while the menu was open)
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = WndProc;
        wc.hInstance = g_module;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hIcon = LoadIcon(g_module, MAKEINTRESOURCE(ICO_PROGRAM));
        wc.lpszClassName = class_name;
        registered = RegisterClassExW(&wc) != 0;
    }
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(monitor, &mi);
    UINT dpi = 96, same;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &same);
    int width = MulDiv(920, int(dpi), 96), height = MulDiv(580, int(dpi), 96);
    RECT at = window_parts::FitInto(mi.rcWork, (mi.rcWork.left + mi.rcWork.right - width) / 2,
                                    (mi.rcWork.top + mi.rcWork.bottom - height) / 2, width, height);
    instance = new Window(engine, zone_key, *zone);
    HWND hwnd = CreateWindowExW(0, class_name, Title(zone->keyboard), WS_OVERLAPPEDWINDOW, at.left, at.top, at.right - at.left,
                                at.bottom - at.top, nullptr, nullptr, g_module, nullptr);
    if (!hwnd) {
        delete instance;
        instance = nullptr;
        return;
    }
    // (the procedure knows its window from here on)
    instance->hwnd = hwnd;
    instance->dpi = GetDpiForWindow(hwnd);
    CreateTip(*instance);
    instance->UpdateTheme();
    instance->view->Update();
    instance->Resized();
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);
}

void Refresh()
{
    if (instance)
        instance->view->Update();
}

void LanguageChanged()
{
    if (!instance)
        return;
    instance->view->Update();
    instance->view->LanguageChanged();
    SetWindowTextW(instance->hwnd, Title(instance->keyboard));
    if (instance->access)
        instance->access->Rename(Title(instance->keyboard));
}

void Close()
{
    if (instance && !instance->loops) // (never with one of its loops on the stack: see Controller::Stop)
        DestroyWindow(instance->hwnd);
}

bool RenderPreviews(const std::wstring& dir, std::string& read_out)
{
    namespace keylayout = lighting::keylayout;
    KeyZone keyboard;
    keyboard.key = "demo-keyboard";
    keyboard.device = L"Gaming keyboard";
    keyboard.name = L"Keys";
    keyboard.keyboard = keyboard.shown = true;
    keyboard.layout = keylayout::FromRazer(true, 0, 6, 22);
    KeyEditor paint(keyboard.layout, {});
    for (auto [pick, color] : { std::pair(Pick::Wasd, 0xFF0000u), std::pair(Pick::Arrows, 0x00D8FFu), std::pair(Pick::FunctionKeys, 0x8A2BE2u),
                                std::pair(Pick::Numbers, 0xFFD000u), std::pair(Pick::Modifiers, 0x000000u) }) {
        paint.SelectPick(pick, false);
        paint.Paint(color);
    }
    keyboard.colors = paint.Colors();
    KeyZone strip;
    strip.key = "demo-strip";
    strip.device = L"LED controller";
    strip.name = L"Channel 1";
    strip.shown = true;
    strip.layout = keylayout::FromChain(60);
    for (int i = 0; i < 60; i++)
        strip.colors.push_back(i % 10 < 3 ? HueColor(float(i) / 60.f) : none);
    KeyZone fan = strip;
    fan.name = L"Fan";
    fan.layout = keylayout::FromChain(8);
    fan.colors.clear();
    fan.shown = false;
    KeyZone long_strip = strip;
    long_strip.layout = keylayout::FromChain(1200);

    bool ok = true;
    auto picture = [&](const wchar_t* name, const Preview& p) { ok &= Render(dir + L"\\key-colors-" + name + L".png", p); };
    auto read = [&](const char* name, const Preview& p) { read_out += std::string("== Key colors, ") + name + "\n" + ReadOut(p) + "\n"; };
    Preview p { keyboard, Pick::Wasd };
    p.focus = 0;
    picture(L"keyboard-dark", p);
    read("a keyboard", p);
    p.dark = false;
    picture(L"keyboard-light", p);
    p.high_contrast = true;
    picture(L"keyboard-contrast", p);
    p = { keyboard, std::nullopt };
    p.pressing = true;
    picture(L"keyboard-pressing", p);
    // A small display at 200%, and the smallest the window gets
    p = { keyboard, Pick::Arrows };
    p.width = 667, p.height = 352, p.dpi = 192;
    picture(L"keyboard-small", p);
    p.width = 533, p.height = 330;
    p.zone.shown = false;
    picture(L"keyboard-narrow", p);
    p = { strip, Pick::FirstHalf };
    p.dpi = 96;
    picture(L"strip", p);
    read("a strip", p);
    p = { fan, std::nullopt };
    p.dark = false;
    picture(L"fan-off", p);
    p = { long_strip, Pick::EveryOther };
    p.focus = 900;
    picture(L"long-strip", p);
    p = { keyboard, std::nullopt };
    p.connected = false;
    picture(L"keyboard-gone", p);
    return ok;
}

} // namespace key_colors_window
