// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "ScreenColors.hpp"

#include "WinSdk.h"

#include "Log.hpp"
#include "ScreenFlash.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <utility>

#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace screen_colors {

float ToLinear(uint8_t v)
{
    float c = v / 255.f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

uint8_t ToSrgb(float linear)
{
    if (!std::isfinite(linear) || linear <= 0.f)
        return 0;
    float c = std::min(linear, 1.f);
    float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.f / 2.4f) - 0.055f;
    return uint8_t(std::lround(std::clamp(s, 0.f, 1.f) * 255.f));
}

namespace {

/// How much a cell counts: its saturation and its light (grey and black parts count little, so a
/// film's dark bars or a grey toolbar do not wash out what the picture shows)
float Weight(const Linear& c)
{
    float hi = std::max({ c.r, c.g, c.b }), lo = std::min({ c.r, c.g, c.b });
    if (!std::isfinite(hi) || !std::isfinite(lo) || hi <= 0.f)
        return 0.04f;
    float sat = (hi - std::max(lo, 0.f)) / hi;
    return 0.04f + sat * std::sqrt(hi);
}

uint32_t Finish(Linear c)
{
    // A little more saturated: LEDs mixing light look paler than a screen does
    float luma = 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
    const float boost = 1.35f;
    c.r = luma + (c.r - luma) * boost;
    c.g = luma + (c.g - luma) * boost;
    c.b = luma + (c.b - luma) * boost;
    return uint32_t(ToSrgb(c.r)) << 16 | uint32_t(ToSrgb(c.g)) << 8 | ToSrgb(c.b);
}

struct Sum
{
    Linear c;
    float w = 0.f;
    void Add(const Linear& x)
    {
        Linear s { std::isfinite(x.r) && x.r > 0.f ? x.r : 0.f,
                   std::isfinite(x.g) && x.g > 0.f ? x.g : 0.f,
                   std::isfinite(x.b) && x.b > 0.f ? x.b : 0.f };
        float k = Weight(s);
        c.r += s.r * k;
        c.g += s.g * k;
        c.b += s.b * k;
        w += k;
    }
    Linear Mean() const
    {
        return w > 0.f ? Linear { c.r / w, c.g / w, c.b / w } : Linear {};
    }
};

float HalfToFloat(uint16_t h)
{
    uint32_t sign = uint32_t(h & 0x8000) << 16, exp = (h >> 10) & 0x1F, man = h & 0x3FF, bits;
    if (exp == 0) {
        if (man == 0)
            bits = sign;
        else {
            exp = 127 - 15 + 1;
            while (!(man & 0x400)) {
                man <<= 1;
                exp--;
            }
            man &= 0x3FF;
            bits = sign | exp << 23 | man << 13;
        }
    } else if (exp == 31) {
        return 0.f; // Inf / NaN: never let a corrupt fp16 pixel poison the grid
    } else {
        bits = sign | (exp + 127 - 15) << 23 | man << 13;
    }
    float f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

/// SDR white on that display, as a multiple of scRGB's 1.0 (80 nits); nothing where it can't be read
std::optional<float> SdrWhite(const wchar_t* gdi_name)
{
    UINT32 paths = 0, modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes) != ERROR_SUCCESS)
        return std::nullopt;
    std::vector<DISPLAYCONFIG_PATH_INFO> path(paths);
    std::vector<DISPLAYCONFIG_MODE_INFO> mode(modes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, path.data(), &modes, mode.data(), nullptr) != ERROR_SUCCESS)
        return std::nullopt;
    for (UINT32 i = 0; i < paths; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = path[i].sourceInfo.adapterId;
        source.header.id = path[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || wcscmp(source.viewGdiDeviceName, gdi_name) != 0)
            continue;
        DISPLAYCONFIG_SDR_WHITE_LEVEL white = {};
        white.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        white.header.size = sizeof(white);
        white.header.adapterId = path[i].targetInfo.adapterId;
        white.header.id = path[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&white.header) == ERROR_SUCCESS && white.SDRWhiteLevel > 0)
            return white.SDRWhiteLevel / 1000.f;
    }
    return std::nullopt;
}

/// The main display's output and the adapter it is on
bool FindMainOutput(ComPtr<IDXGIAdapter1>& adapter_out, ComPtr<IDXGIOutput>& output_out)
{
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
        return false;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; a++) {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; o++) {
            DXGI_OUTPUT_DESC desc;
            MONITORINFO mi = { sizeof(mi) };
            if (SUCCEEDED(output->GetDesc(&desc)) && desc.AttachedToDesktop && GetMonitorInfoW(desc.Monitor, &mi)
                && (mi.dwFlags & MONITORINFOF_PRIMARY)) {
                adapter_out = adapter;
                output_out = output;
                return true;
            }
        }
    }
    return false;
}

/// One duplication of the main display, made again whenever it is lost (a mode change, a full
/// screen game taking over, the secure desktop)
class Capture
{
public:
    bool Open()
    {
        // (while the slow way works, the quick one is tried again now and then: a laptop's display
        // can change over to the other card)
        slow = false;
        Close();
        if (GetTickCount64() < slow_again_at)
            return false; // (the slow way was refused a moment ago)
        ComPtr<IDXGIAdapter1> adapter;
        ComPtr<IDXGIOutput> output;
        if (!FindMainOutput(adapter, output))
            return CantCopy(DXGI_ERROR_NOT_FOUND);
        D3D_FEATURE_LEVEL level;
        if (HRESULT made = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                             nullptr, 0, D3D11_SDK_VERSION, &device, &level, &context);
            FAILED(made))
            return CantCopy(made);
        DXGI_OUTPUT_DESC desc;
        output->GetDesc(&desc);
        display = desc.DeviceName;
        ReadWhite();
        HRESULT hr = E_FAIL;
        ComPtr<IDXGIOutput5> output5;
        if (SUCCEEDED(output.As(&output5))) {
            const DXGI_FORMAT formats[] = { DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_B8G8R8A8_UNORM };
            hr = output5->DuplicateOutput1(device.Get(), 0, UINT(std::size(formats)), formats, &dup);
        }
        if (FAILED(hr)) {
            ComPtr<IDXGIOutput1> output1;
            if (SUCCEEDED(output.As(&output1)))
                hr = output1->DuplicateOutput(device.Get(), &dup);
        }
        if (hr == DXGI_ERROR_UNSUPPORTED || hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE) {
            /* The display is on the other graphics card, or as many programs copy it as Windows
             * lets. That doesn't pass by itself. */
            Close();
            slow = true;
            slow_since = GetTickCount64();
            if (!std::exchange(said_slow, true))
                hdrlog::Write("Lighting: the Screen effect can't duplicate the main display (0x%08lX); its picture is taken "
                              "through GDI, %u times a second", static_cast<unsigned long>(hr), unsigned(1000 / kSlowMs));
            said_failed = false;
            return true;
        }
        if (FAILED(hr))
            return CantCopy(hr);
        said_failed = said_slow = false;
        DXGI_OUTDUPL_DESC dd = {};
        dup->GetDesc(&dd);
        turn = dd.Rotation == DXGI_MODE_ROTATION_ROTATE90 ? Turn::Quarter
            : dd.Rotation == DXGI_MODE_ROTATION_ROTATE180 ? Turn::Half
            : dd.Rotation == DXGI_MODE_ROTATION_ROTATE270 ? Turn::ThreeQuarters
                                                          : Turn::None;
        return true;
    }

    /// False, with a line in the log the first time in a row
    bool CantCopy(HRESULT hr)
    {
        if (!said_failed)
            hdrlog::Write("Lighting: the Screen effect can't copy the main display (0x%08lX)", static_cast<unsigned long>(hr));
        said_failed = true;
        Close();
        return false;
    }

    void ReadWhite()
    {
        // (not read this once, while the displays change say: the last one read stays)
        white = SdrWhite(display.c_str()).value_or(white);
        white_at = GetTickCount64();
    }

    void Close()
    {
        staging.Reset();
        srv.Reset();
        mips.Reset();
        dup.Reset();
        context.Reset();
        device.Reset();
        mip_level = 0;
    }

    bool IsOpen() const { return dup != nullptr || slow; }

    enum class Got { Picture, Same, Lost };

    /// The next picture, as linear light, `columns` x `rows`
    Got Next(std::vector<Linear>& cells, unsigned& columns, unsigned& rows)
    {
        if (slow)
            return NextSlow(cells, columns, rows);
        DXGI_OUTDUPL_FRAME_INFO info;
        ComPtr<IDXGIResource> resource;
        HRESULT hr = dup->AcquireNextFrame(50, &info, &resource);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT)
            return Got::Same;
        if (FAILED(hr))
            return Got::Lost;
        Got got = Got::Same;
        ComPtr<ID3D11Texture2D> frame;
        if (info.LastPresentTime.QuadPart != 0 && SUCCEEDED(resource.As(&frame)))
            got = Shrink(frame.Get(), cells, columns, rows) ? Got::Picture : Got::Lost;
        dup->ReleaseFrame();
        return got;
    }

private:
    /// The slow way: how often, and how often the quick one is tried again
    static constexpr unsigned kSlowMs = 200;
    static constexpr uint64_t kTryQuickMs = 60000;

    Got NextSlow(std::vector<Linear>& cells, unsigned& columns, unsigned& rows)
    {
        uint64_t now = GetTickCount64();
        if (now - slow_since >= kTryQuickMs)
            return Open() ? Got::Same : Got::Lost;
        if (now - slow_at < kSlowMs)
            return Got::Same;
        slow_at = now;
        // The main display is the one at the desktop's origin
        const RECT area = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        HDC desktop = GetDC(nullptr);
        bool ok = desktop && ShrinkFrom(desktop, area, 64, cells, columns, rows);
        if (desktop)
            ReleaseDC(nullptr, desktop);
        if (ok)
            return Got::Picture;
        slow = false; // (refused, at the lock screen say)
        slow_again_at = now + 2000;
        return Got::Lost;
    }

    bool Shrink(ID3D11Texture2D* frame, std::vector<Linear>& cells, unsigned& columns, unsigned& rows)
    {
        D3D11_TEXTURE2D_DESC fd;
        frame->GetDesc(&fd);
        // (the SDR brightness slider moves white without the duplication being lost)
        if (fd.Format == DXGI_FORMAT_R16G16B16A16_FLOAT && GetTickCount64() - white_at >= 1000)
            ReadWhite();
        if (!mips || fd.Width != width || fd.Height != height || fd.Format != format) {
            width = fd.Width;
            height = fd.Height;
            format = fd.Format;
            staging.Reset();
            srv.Reset();
            mips.Reset();
            D3D11_TEXTURE2D_DESC md = {};
            md.Width = width;
            md.Height = height;
            md.MipLevels = 0;
            md.ArraySize = 1;
            md.Format = format;
            md.SampleDesc.Count = 1;
            md.Usage = D3D11_USAGE_DEFAULT;
            md.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            md.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
            if (FAILED(device->CreateTexture2D(&md, nullptr, &mips)) || FAILED(device->CreateShaderResourceView(mips.Get(), nullptr, &srv)))
                return false;
            // The level about 64 pixels across
            mip_level = 0;
            while ((width >> (mip_level + 1)) >= 48 && (height >> (mip_level + 1)) >= 8)
                mip_level++;
            D3D11_TEXTURE2D_DESC sd = {};
            sd.Width = std::max(1u, width >> mip_level);
            sd.Height = std::max(1u, height >> mip_level);
            sd.MipLevels = 1;
            sd.ArraySize = 1;
            sd.Format = format;
            sd.SampleDesc.Count = 1;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&sd, nullptr, &staging)))
                return false;
        }
        context->CopySubresourceRegion(mips.Get(), 0, 0, 0, 0, frame, 0, nullptr);
        context->GenerateMips(srv.Get());
        context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, mips.Get(), mip_level, nullptr);
        D3D11_MAPPED_SUBRESOURCE map;
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)))
            return false;
        columns = std::max(1u, width >> mip_level);
        rows = std::max(1u, height >> mip_level);
        cells.resize(size_t(columns) * rows);
        bool hdr = format == DXGI_FORMAT_R16G16B16A16_FLOAT;
        for (unsigned y = 0; y < rows; y++) {
            const uint8_t* line = static_cast<const uint8_t*>(map.pData) + size_t(y) * map.RowPitch;
            for (unsigned x = 0; x < columns; x++) {
                Linear& c = cells[size_t(y) * columns + x];
                if (hdr) {
                    const uint16_t* p = reinterpret_cast<const uint16_t*>(line) + x * 4;
                    // scRGB: 1.0 is 80 nits; SDR white is where the lights' full color is
                    // (wide-gamut HDR pixels can go negative; non-finite values are dropped)
                    auto ch = [&](uint16_t h) {
                        float v = HalfToFloat(h) / white;
                        return std::isfinite(v) && v > 0.f ? v : 0.f;
                    };
                    c = { ch(p[0]), ch(p[1]), ch(p[2]) };
                } else {
                    const uint8_t* p = line + x * 4; // B, G, R, A
                    c = { ToLinear(p[2]), ToLinear(p[1]), ToLinear(p[0]) };
                }
            }
        }
        context->Unmap(staging.Get(), 0);
        Upright(turn, cells, columns, rows);
        return true;
    }

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGIOutputDuplication> dup;
    ComPtr<ID3D11Texture2D> mips, staging;
    ComPtr<ID3D11ShaderResourceView> srv;
    UINT width = 0, height = 0, mip_level = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    std::wstring display;
    float white = 1.f;
    uint64_t white_at = 0;
    Turn turn = Turn::None;
    bool said_failed = false;
    bool slow = false, said_slow = false; ///< taken through GDI
    uint64_t slow_since = 0, slow_at = 0; ///< since when, and the last picture's time
    uint64_t slow_again_at = 0;           ///< refused that way too: not before then
};

} // namespace

void Upright(Turn turn, std::vector<Linear>& cells, unsigned& columns, unsigned& rows)
{
    if (turn == Turn::None || cells.size() != size_t(columns) * rows)
        return;
    const unsigned w = columns, h = rows; // the panel's
    if (turn != Turn::Half)
        std::swap(columns, rows);
    std::vector<Linear> out(cells.size());
    for (unsigned y = 0; y < rows; y++)
        for (unsigned x = 0; x < columns; x++) {
            unsigned from_x = turn == Turn::Quarter ? y : turn == Turn::Half ? w - 1 - x : w - 1 - y;
            unsigned from_y = turn == Turn::Quarter ? h - 1 - x : turn == Turn::Half ? h - 1 - y : x;
            out[size_t(y) * columns + x] = cells[size_t(from_y) * w + from_x];
        }
    cells = std::move(out);
}

bool ShrinkFrom(HDC from, const RECT& area, unsigned columns, std::vector<Linear>& cells, unsigned& across, unsigned& down)
{
    const int w = area.right - area.left, h = area.bottom - area.top;
    if (w <= 0 || h <= 0 || !columns)
        return false;
    across = std::min(columns, unsigned(w));
    down = std::max(1u, unsigned(MulDiv(h, int(across), w)));
    /* Only every so many of the display's lines are read (a color average doesn't need them all),
     * scaled by GDI in two steps: to a few samples per cell without averaging, then averaged here */
    constexpr unsigned kSamples = 4;
    const int sw = int(across * kSamples), sh = int(down * kSamples);
    HDC mem = CreateCompatibleDC(from);
    if (!mem)
        return false;
    BITMAPINFO info {};
    info.bmiHeader = { sizeof(BITMAPINFOHEADER), sw, -sh, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(mem, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (bitmap) {
        HGDIOBJ old = SelectObject(mem, bitmap);
        SetStretchBltMode(mem, COLORONCOLOR);
        ok = StretchBlt(mem, 0, 0, sw, sh, from, area.left, area.top, w, h, SRCCOPY) != FALSE;
        GdiFlush();
        if (ok) {
            static const std::array<float, 256> linear = [] {
                std::array<float, 256> t;
                for (int i = 0; i < 256; i++)
                    t[size_t(i)] = ToLinear(uint8_t(i));
                return t;
            }();
            const uint8_t* p = static_cast<const uint8_t*>(bits); // B, G, R, unused
            cells.assign(size_t(across) * down, {});
            for (int y = 0; y < sh; y++)
                for (int x = 0; x < sw; x++, p += 4) {
                    Linear& c = cells[size_t(unsigned(y) / kSamples) * across + unsigned(x) / kSamples];
                    c.r += linear[p[2]] / (kSamples * kSamples);
                    c.g += linear[p[1]] / (kSamples * kSamples);
                    c.b += linear[p[0]] / (kSamples * kSamples);
                }
        }
        SelectObject(mem, old);
        DeleteObject(bitmap);
    }
    DeleteDC(mem);
    return ok;
}

uint32_t Grid::At(float x) const
{
    if (columns == 0 || cells.empty())
        return overall;
    unsigned c = std::min(columns - 1, unsigned(std::clamp(x, 0.f, 1.f) * columns));
    return cells[c];
}

Grid Summarize(unsigned columns, unsigned rows, const std::vector<Linear>& cells)
{
    Grid grid;
    // At most 24 columns: finer than that, neighbouring LEDs only flicker against each other
    unsigned out = std::min(columns, 24u);
    grid.columns = out;
    grid.rows = 1;
    Sum all;
    std::vector<Sum> sums(out);
    for (unsigned y = 0; y < rows; y++)
        for (unsigned x = 0; x < columns; x++) {
            const Linear& c = cells[size_t(y) * columns + x];
            sums[size_t(x) * out / columns].Add(c);
            all.Add(c);
        }
    for (const Sum& s : sums)
        grid.cells.push_back(Finish(s.Mean()));
    grid.overall = Finish(all.Mean());
    return grid;
}

Sampler::~Sampler()
{
    Run(false);
}

void Sampler::Run(bool on)
{
    if (on == thread.joinable())
        return;
    if (on) {
        quit = false;
        failed = false;
        thread = std::thread([this] { Loop(); });
    } else {
        quit = true;
        thread.join();
        std::lock_guard lock(mutex);
        latest.reset();
    }
}

std::shared_ptr<const Grid> Sampler::Latest() const
{
    std::lock_guard lock(mutex);
    return latest;
}

void Sampler::Loop()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Capture capture;
    std::vector<Linear> cells, eased;
    FlashHold flashes;
    unsigned columns = 0, rows = 0;
    auto last = std::chrono::steady_clock::now(), picture_at = last;
    while (!quit) {
        if (!capture.IsOpen() && !capture.Open()) {
            if (!failed.exchange(true))
                generation++; // (the lights waited for a picture; they show the look's color now)
            for (int i = 0; i < 20 && !quit; i++)
                Sleep(100); // (tried again in two seconds)
            continue;
        }
        auto got = capture.Next(cells, columns, rows);
        if (got == Capture::Got::Lost) {
            capture.Close();
            continue;
        }
        auto now = std::chrono::steady_clock::now();
        float dt = std::max(0.f, std::chrono::duration<float>(now - last).count());
        last = now;
        if (got == Capture::Got::Picture) {
            picture_at = now;
            failed = false;
        }
        // (two seconds after the last picture the easing has long arrived: nothing to work out)
        if (got == Capture::Got::Picture || (!eased.empty() && now - picture_at < std::chrono::seconds(2))) {
            if (eased.size() != cells.size())
                eased = cells;
            // Eased toward the picture over about a tenth of a second
            float k = 1.f - std::exp(-dt / 0.1f);
            if (!std::isfinite(k))
                k = 1.f;
            auto step = [k](float& e, float c) {
                if (!std::isfinite(c) || c < 0.f)
                    c = 0.f;
                e = std::isfinite(e) ? e + (c - e) * k : c;
            };
            for (size_t i = 0; i < cells.size(); i++) {
                step(eased[i].r, cells[i].r);
                step(eased[i].g, cells[i].g);
                step(eased[i].b, cells[i].b);
            }
            auto grid = std::make_shared<const Grid>(flashes.Pass(Summarize(columns, rows, eased), uint32_t(GetTickCount64())));
            std::lock_guard lock(mutex);
            // Only what looks different counts as new, so a still picture sends nothing to the lights
            if (!latest || !(*latest == *grid)) {
                latest = std::move(grid);
                generation++;
            }
        }
        // About 30 pictures a second at most
        auto spent = std::chrono::steady_clock::now() - now;
        auto rest = std::chrono::milliseconds(33) - std::chrono::duration_cast<std::chrono::milliseconds>(spent);
        if (rest.count() > 0)
            Sleep(DWORD(rest.count()));
    }
    capture.Close();
    CoUninitialize();
}

} // namespace screen_colors
