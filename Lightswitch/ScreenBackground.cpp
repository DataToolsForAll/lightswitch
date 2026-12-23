// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "ScreenBackground.hpp"

#include "Lang.hpp"
#include "DarkWindow.hpp"
#include "Modal.hpp"
#include "WinSdk.h"
#include "WindowParts.hpp"

#include <commctrl.h>
#include <d2d1.h>
#include <shellscalingapi.h>
#include <wincodec.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace screen_background {

namespace {

const wchar_t class_name[] = L"LightswitchScreenBackground";
const wchar_t* DefaultHint()
{
    return T(L"Drag the picture to move it and scroll to zoom. The frame marks what the Universal Screen shows, "
             L"with the readings on top.");
}

enum
{
    ID_USE = 100,
    ID_REMOVE,
    ID_CANCEL,
    ID_HINT,
};

struct Picker
{
    HWND hwnd = nullptr;
    HINSTANCE hinst = nullptr;
    HFONT font = nullptr;
    bool horizontal = true;
    Result result = Result::Cancelled;
    screen::Crop crop;              // in picture pixels
    UINT img_w = 0, img_h = 0;
    bool too_large = false;         // more pixels than the screen takes
    bool preview_failed = false;    // picture could not be uploaded to Direct2D
    IWICImagingFactory* wic = nullptr;
    IWICBitmap* source = nullptr;   // decoded picture, 32bpp PBGRA
    ID2D1Factory* d2d = nullptr;
    ID2D1HwndRenderTarget* rt = nullptr;
    ID2D1Bitmap* bitmap = nullptr;
    // View: picture pixel (px, py) shows at (ox + px * scale, oy + py * scale)
    double scale = 1, ox = 0, oy = 0;
    bool dragging = false;
    /// The frame as it was at the last size the window had (a resize maps the view from it)
    D2D1_RECT_F last_frame {};
    POINT drag_start {};
    double drag_ox = 0, drag_oy = 0;
    int dpi = 96;
    int strip = 64;                 // the height of the buttons and the hint under the view (Layout)

    int S(int v) const { return MulDiv(v, dpi, 96); }

    RECT ViewArea() const
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        rc.bottom -= strip;
        return rc;
    }

    /// The frame: the screen's shape, as large as fits the view with a margin
    D2D1_RECT_F Frame() const
    {
        RECT v = ViewArea();
        float vw = float(v.right - v.left) - 2.f * S(24), vh = float(v.bottom - v.top) - 2.f * S(24);
        float aspect = horizontal ? 4.f : 0.25f;
        float fw = vw, fh = fw / aspect;
        if (fh > vh)
            fh = vh, fw = fh * aspect;
        float cx = (v.left + v.right) / 2.f, cy = (v.top + v.bottom) / 2.f;
        return D2D1::RectF(cx - fw / 2, cy - fh / 2, cx + fw / 2, cy + fh / 2);
    }

    bool Load(const std::wstring& path)
    {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                                    reinterpret_cast<void**>(&wic))))
            return false;
        IWICBitmapDecoder* decoder = nullptr;
        if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)))
            return false;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICFormatConverter* conv = nullptr;
        bool ok = SUCCEEDED(decoder->GetFrame(0, &frame));
        // The screen takes a picture of at most 256 MB at 4 bytes a pixel (see Graphics::Decode):
        // a larger one is refused here, before it is decoded, instead of being dropped there
        UINT fw = 0, fh = 0;
        if (ok && SUCCEEDED(frame->GetSize(&fw, &fh)) && uint64_t(fw) * fh * 4 > (256ull << 20)) {
            too_large = true;
            ok = false;
        }
        ok = ok && SUCCEEDED(wic->CreateFormatConverter(&conv))
            && SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                          WICBitmapPaletteTypeCustom))
            && SUCCEEDED(wic->CreateBitmapFromSource(conv, WICBitmapCacheOnLoad, &source));
        if (conv)
            conv->Release();
        if (frame)
            frame->Release();
        decoder->Release();
        if (ok)
            source->GetSize(&img_w, &img_h);
        return ok && img_w && img_h;
    }

    /// Start with the current crop, or the picture filling the frame
    void InitialView()
    {
        D2D1_RECT_F f = Frame();
        float fw = f.right - f.left, fh = f.bottom - f.top;
        if (crop.w > 0 && crop.h > 0) {
            scale = fw / crop.w;
            ox = f.left - crop.x * scale;
            oy = f.top - crop.y * scale;
        } else {
            scale = std::max(fw / img_w, fh / img_h);
            ox = (f.left + f.right) / 2 - img_w * scale / 2;
            oy = (f.top + f.bottom) / 2 - img_h * scale / 2;
        }
    }

    void Accept()
    {
        if (!bitmap)
            EnsureTarget();
        if (!bitmap)
            return;
        D2D1_RECT_F f = Frame();
        crop.x = (f.left - ox) / scale;
        crop.y = (f.top - oy) / scale;
        crop.w = (f.right - f.left) / scale;
        crop.h = (f.bottom - f.top) / scale;
        result = Result::Chosen;
        DestroyWindow(hwnd);
    }

    void SetPreviewFailed(bool failed)
    {
        if (failed == preview_failed)
            return;
        preview_failed = failed;
        EnableWindow(GetDlgItem(hwnd, ID_USE), !failed);
        SetDlgItemTextW(hwnd, ID_HINT, failed ? T(L"That picture couldn't be shown here.") : DefaultHint());
    }

    void EnsureTarget()
    {
        if (rt)
            return;
        if (!d2d) {
            SetPreviewFailed(true);
            return;
        }
        RECT rc;
        GetClientRect(hwnd, &rc);
        // Everything here is computed in client pixels (GetClientRect, mouse positions), so the
        // target must map one DIP to one pixel. Left at the default it took the desktop's DPI,
        // and at 125-150 % scaling the picture and the frame were drawn that much too large,
        // with the frame running off the window (and the saved crop didn't match what was shown).
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), 96.f, 96.f);
        if (FAILED(d2d->CreateHwndRenderTarget(props, D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(rc.right, rc.bottom)),
                                               &rt))) {
            SetPreviewFailed(true);
            return;
        }
        if (source) {
            // A picture under 64 MP can still be wider or taller than the GPU's maximum bitmap
            // size (e.g. a wide panorama): downscale a preview to fit while keeping img_w/img_h
            // in original picture pixels so the crop stays exact.
            IWICBitmapSource* preview = source;
            IWICBitmapScaler* scaler = nullptr;
            UINT32 max_dim = rt->GetMaximumBitmapSize();
            if (max_dim && (img_w > max_dim || img_h > max_dim)) {
                preview = nullptr;
                if (wic) {
                    double k = std::min(double(max_dim) / img_w, double(max_dim) / img_h);
                    UINT pw = std::max<UINT>(1u, UINT(std::min(std::floor(img_w * k + 0.5), double(max_dim))));
                    UINT ph = std::max<UINT>(1u, UINT(std::min(std::floor(img_h * k + 0.5), double(max_dim))));
                    if (SUCCEEDED(wic->CreateBitmapScaler(&scaler))
                        && SUCCEEDED(scaler->Initialize(source, pw, ph, WICBitmapInterpolationModeFant)))
                        preview = scaler;
                }
            }
            if (preview && FAILED(rt->CreateBitmapFromWicBitmap(preview, nullptr, &bitmap)))
                bitmap = nullptr;
            if (scaler)
                scaler->Release();
        }
        SetPreviewFailed(!bitmap);
    }

    /// `again`: the second try, after the target was lost (see the end)
    void Paint(bool again = false)
    {
        EnsureTarget();
        if (!rt)
            return;
        RECT v = ViewArea();
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0.09f, 0.1f, 0.12f));
        if (v.right > 0 && v.bottom > 0) {
            rt->PushAxisAlignedClip(D2D1::RectF(0, 0, float(v.right), float(v.bottom)), D2D1_ANTIALIAS_MODE_ALIASED);
            if (bitmap) {
                D2D1_RECT_F dst = D2D1::RectF(float(ox), float(oy), float(ox + img_w * scale), float(oy + img_h * scale));
                rt->DrawBitmap(bitmap, dst, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
            // Everything outside the frame darkened
            D2D1_RECT_F f = Frame();
            ID2D1SolidColorBrush* shade = nullptr;
            rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.6f), &shade);
            float W = float(v.right), H = float(v.bottom);
            if (shade) {
                rt->FillRectangle(D2D1::RectF(0, 0, W, f.top), shade);
                rt->FillRectangle(D2D1::RectF(0, f.bottom, W, H), shade);
                rt->FillRectangle(D2D1::RectF(0, f.top, f.left, f.bottom), shade);
                rt->FillRectangle(D2D1::RectF(f.right, f.top, W, f.bottom), shade);
                shade->Release();
            }
            ID2D1SolidColorBrush* line = nullptr;
            rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.9f), &line);
            if (line) {
                rt->DrawRectangle(f, line, 2.f);
                line->Release();
            }
            rt->PopAxisAlignedClip();
        }
        // The strip with the buttons
        ID2D1SolidColorBrush* bar = nullptr;
        const COLORREF face = dark_window::Color(COLOR_BTNFACE); // (as the label on it has it, in a contrast theme too)
        rt->CreateSolidColorBrush(D2D1::ColorF(GetRValue(face) / 255.f, GetGValue(face) / 255.f, GetBValue(face) / 255.f), &bar);
        RECT rc;
        GetClientRect(hwnd, &rc);
        if (bar) {
            rt->FillRectangle(D2D1::RectF(0, float(v.bottom), float(rc.right), float(rc.bottom)), bar);
            bar->Release();
        }
        if (rt->EndDraw() == D2DERR_RECREATE_TARGET) {
            if (bitmap)
                bitmap->Release();
            bitmap = nullptr;
            rt->Release();
            rt = nullptr;
            // Made again and drawn at once, so the window is not left blank; once only, so a
            // device that stays lost cannot keep it drawing
            if (!again)
                Paint(true);
            else
                SetPreviewFailed(true);
        }
    }

    void Layout()
    {
        RECT rc;
        GetClientRect(hwnd, &rc);
        if (rt)
            rt->Resize(D2D1::SizeU(rc.right, rc.bottom));
        int y = rc.bottom - S(52), bw = S(110), gap = S(8), m = S(12);
        // (as high as in the other settings windows)
        int bh = window_parts::Measure(hwnd, font).height;
        if (!bh)
            bh = S(26);
        int by = y + S(21) - bh / 2;
        for (int id : { ID_USE, ID_REMOVE, ID_CANCEL })
            bw = window_parts::WidthFor(hwnd, id, bw);
        // The hint beside the buttons, as tall as its text needs, or over them where that leaves too little room
        int hint_w = rc.right - 3 * (bw + gap) - 2 * m;
        const bool over = hint_w < S(200);
        if (over)
            hint_w = std::max(int(rc.right) - 2 * m, 1);
        const int hint_h = window_parts::HeightFor(hwnd, ID_HINT, hint_w, over ? 0 : S(44));
        strip = hint_h + S(over ? 66 : 20);
        MoveWindow(GetDlgItem(hwnd, ID_HINT), m, rc.bottom - strip + S(12), hint_w, hint_h, TRUE);
        int x = rc.right - m - bw;
        MoveWindow(GetDlgItem(hwnd, ID_CANCEL), x, by, bw, bh, TRUE);
        x -= bw + gap;
        MoveWindow(GetDlgItem(hwnd, ID_REMOVE), x, by, bw, bh, TRUE);
        x -= bw + gap;
        MoveWindow(GetDlgItem(hwnd, ID_USE), x, by, bw, bh, TRUE);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void Create()
    {
        dpi = GetDpiForWindow(hwnd);
        NONCLIENTMETRICSW ncm = { sizeof(ncm) };
        SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
        font = lang::UiFont(ncm.lfMessageFont);
        auto child = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id) {
            HWND h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinst, nullptr);
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            return h;
        };
        child(L"STATIC", DefaultHint(), 0, ID_HINT);
        child(WC_BUTTONW, T(L"Use"), BS_DEFPUSHBUTTON | WS_TABSTOP, ID_USE); // lang: a button: use this picture
        child(WC_BUTTONW, T(L"No background"), BS_PUSHBUTTON | WS_TABSTOP, ID_REMOVE);
        child(WC_BUTTONW, T(L"Cancel"), BS_PUSHBUTTON | WS_TABSTOP, ID_CANCEL);
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d);
        Layout(); // (the view is what the buttons and the hint leave)
        InitialView();
    }

    void Release()
    {
        if (bitmap)
            bitmap->Release();
        if (rt)
            rt->Release();
        if (d2d)
            d2d->Release();
        if (source)
            source->Release();
        if (wic)
            wic->Release();
        if (font)
            DeleteObject(font);
        bitmap = nullptr, rt = nullptr, d2d = nullptr, source = nullptr, wic = nullptr, font = nullptr;
    }
};

Picker* current = nullptr;

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    Picker* p = current;
    switch (msg) {
    case WM_CREATE:
        p->hwnd = hwnd;
        dark_window::Follow(hwnd);
        p->Create();
        p->Layout();
        p->last_frame = p->Frame();
        return 0;
    case WM_SIZE:
        if (p && wParam != SIZE_MINIMIZED) { // (minimised, the frame has no size to keep)
            // The window has its new size already: the frame before it is the one kept
            D2D1_RECT_F before = p->last_frame;
            p->Layout();
            D2D1_RECT_F after = p->Frame();
            // Keep the same part of the picture in the frame
            float k = (after.right - after.left) / std::max(1.f, before.right - before.left);
            p->ox = after.left + (p->ox - before.left) * k;
            p->oy = after.top + (p->oy - before.top) * k;
            p->scale *= k;
            p->last_frame = after;
        }
        return 0;
    case WM_DPICHANGED:
        // Moved to a monitor with another scale: the font and the buttons at that scale, the
        // window where Windows puts it; the same part of the picture stays in the frame
        if (p) {
            p->dpi = HIWORD(wParam);
            p->font = window_parts::Refont(hwnd, p->font, UINT(p->dpi));
            const RECT* r = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            // (laid out again also where the size stayed: maximised on a monitor as large;
            // minimised, there is no size to lay out: the restore lays it out)
            if (!IsIconic(hwnd)) {
                RECT rc;
                GetClientRect(hwnd, &rc);
                SendMessageW(hwnd, WM_SIZE, IsZoomed(hwnd) ? SIZE_MAXIMIZED : SIZE_RESTORED, MAKELPARAM(rc.right, rc.bottom));
            }
        }
        return 0;
    case WM_GETMINMAXINFO:
        {
            UINT dpi = GetDpiForWindow(hwnd);
            if (!dpi)
                dpi = 96;
            reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = { MulDiv(520, dpi, 96), MulDiv(320, dpi, 96) };
        }
        return 0;
    case WM_PAINT:
        {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            if (p)
                p->Paint();
            EndPaint(hwnd, &ps);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_LBUTTONDOWN:
        if (p) {
            p->dragging = true;
            p->drag_start = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            p->drag_ox = p->ox, p->drag_oy = p->oy;
            SetCapture(hwnd);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (p && p->dragging) {
            p->ox = p->drag_ox + (GET_X_LPARAM(lParam) - p->drag_start.x);
            p->oy = p->drag_oy + (GET_Y_LPARAM(lParam) - p->drag_start.y);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (p && p->dragging) {
            p->dragging = false;
            ReleaseCapture();
        }
        return 0;
    case WM_CAPTURECHANGED:
        // The mouse was taken away mid-drag (another window came up): the drag ends there
        if (p)
            p->dragging = false;
        return 0;
    case WM_MOUSEWHEEL:
        if (p) {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(hwnd, &pt);
            double k = std::pow(1.1, GET_WHEEL_DELTA_WPARAM(wParam) / 120.0);
            double new_scale = std::clamp(p->scale * k, 0.02, 40.0);
            k = new_scale / p->scale;
            p->ox = pt.x - (pt.x - p->ox) * k;
            p->oy = pt.y - (pt.y - p->oy) * k;
            p->scale = new_scale;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_COMMAND:
        if (p) {
            switch (LOWORD(wParam)) {
            case ID_USE:
                p->Accept();
                break;
            case ID_REMOVE:
                p->result = Result::Removed;
                DestroyWindow(hwnd);
                break;
            case ID_CANCEL:
            case IDCANCEL:
                DestroyWindow(hwnd);
                break;
            }
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (p)
            p->Release();
        return 0; // ends Pick's loop (no WM_QUIT: that one belongs to the application)
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

Result Pick(HWND owner, const std::wstring& path, bool horizontal, screen::Crop& crop)
{
    // One at a time: asked again meanwhile (from the flyout), the open one comes to the front
    if (current) {
        SetForegroundWindow(current->hwnd);
        return Result::Cancelled;
    }
    Picker picker;
    picker.hinst = GetModuleHandleW(nullptr);
    picker.horizontal = horizontal;
    picker.crop = crop;
    if (!picker.Load(path)) {
        MessageBoxW(owner,
                    picker.too_large ? T(L"That picture is too large. The maximum is 64 megapixels.")
                                     : T(L"That picture can't be opened."),
                    T(L"Lightswitch — Screen background"), MB_ICONINFORMATION);
        picker.Release();
        return Result::Cancelled;
    }
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = WndProc;
        wc.hInstance = picker.hinst;
        wc.hCursor = LoadCursor(nullptr, IDC_SIZEALL);
        wc.hIcon = LoadIcon(picker.hinst, MAKEINTRESOURCE(ICO_PROGRAM));
        wc.lpszClassName = class_name;
        registered = RegisterClassExW(&wc) != 0;
    }
    current = &picker;
    // On the monitor the pointer is on, as the other settings windows, at that monitor's scale
    POINT pt {};
    GetCursorPos(&pt);
    HMONITOR monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    UINT dpi = 96, dummy;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &dummy);
    int w = MulDiv(horizontal ? 1000 : 640, dpi, 96), h = MulDiv(horizontal ? 420 : 760, dpi, 96);
    MONITORINFO mi {};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(monitor, &mi);
    const RECT area = mi.rcWork;
    // No larger than the work area, and its title bar on it (a small or high-scale display)
    w = std::min(w, int(area.right - area.left)), h = std::min(h, int(area.bottom - area.top));
    int x = std::max(int(area.left + area.right - w) / 2, int(area.left));
    int y = std::max(int(area.top + area.bottom - h) / 2, int(area.top));
    HWND hwnd = CreateWindowExW(0, class_name, T(L"Lightswitch — Screen background"), WS_OVERLAPPEDWINDOW, x, y, w, h,
                                owner, nullptr, picker.hinst, nullptr);
    if (!hwnd) {
        current = nullptr;
        picker.Release();
        return Result::Cancelled;
    }
    ShowWindow(hwnd, SW_SHOW);
    if (owner)
        EnableWindow(owner, FALSE);
    MSG msg;
    while (IsWindow(hwnd)) {
        BOOL r = GetMessageW(&msg, nullptr, 0, 0);
        if (r <= 0) {
            // The application is quitting: hand its WM_QUIT back to the main loop
            if (r == 0)
                PostQuitMessage(static_cast<int>(msg.wParam));
            if (IsWindow(hwnd))
                DestroyWindow(hwnd);
            break;
        }
        if (!IsDialogMessageW(hwnd, &msg) && !modal::DialogKey(msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        // A quit asked for meanwhile waits for this loop: it closes as if Cancel was pressed
        if (modal::QuitRequested() && IsWindow(hwnd))
            DestroyWindow(hwnd);
    }
    if (owner && IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    current = nullptr;
    if (picker.result == Result::Chosen)
        crop = picker.crop;
    return picker.result;
}

} // namespace screen_background
