// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "ScreenPanel.hpp"

#include "WinSdk.h"
#include "LianLi.hpp"
#include "Log.hpp"
#include "NvidiaDdc.hpp"
#include "AmdGpu.hpp"
#include "GpuCounters.hpp"
#include "Sensors.hpp"
#include "MemorySensors.h"
#include "../Lang.hpp"
#include "../Settings.hpp"

#include <d2d1.h>
#include <dxgi1_4.h>
#include <dwrite.h>
#include <wincodec.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <wbemidl.h>
#include <aclapi.h>
#include <cmath>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace screen {

namespace {

constexpr UINT panel_w = 480, panel_h = 1920; // the LCD's own orientation
constexpr size_t max_jpeg = 512000;           // the firmware rejects bigger frames
constexpr size_t max_frames = 400;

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
        if (this != std::addressof(o)) {
            Reset();
            p = o.p;
            o.p = nullptr;
        }
        return *this;
    }
    ~Com()
    {
        if (p)
            p->Release();
    }
    T** operator&() { return &p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
    void Reset()
    {
        if (p)
            p->Release();
        p = nullptr;
    }
};

/// 32-bit premultiplied BGRA pixels
struct Canvas
{
    UINT w = 0, h = 0;
    std::vector<uint8_t> px;
    Canvas() = default;
    /// Refuses (bad_alloc, caught where pictures are prepared) a size whose bytes would overflow
    /// or pass 1 GB: no picture this program makes or keeps is near that
    Canvas(UINT width, UINT height, uint32_t fill = 0) : w(width), h(height), px(Bytes(width, height))
    {
        if (fill)
            for (size_t i = 0; i < px.size(); i += 4)
                memcpy(&px[i], &fill, 4);
    }
    static size_t Bytes(UINT width, UINT height)
    {
        uint64_t n = uint64_t(width) * height;
        if (n > (uint64_t(1) << 28))
            throw std::bad_alloc();
        return size_t(n) * 4;
    }
    uint8_t* At(UINT x, UINT y) { return &px[(size_t(y) * w + x) * 4]; }
    const uint8_t* At(UINT x, UINT y) const { return &px[(size_t(y) * w + x) * 4]; }
};

constexpr uint32_t opaque_black = 0xFF000000;

/// Composite src (premultiplied) over dst at (left, top), clipped
void Over(Canvas& dst, const Canvas& src, int left, int top)
{
    for (UINT y = 0; y < src.h; y++) {
        int dy = top + int(y);
        if (dy < 0 || dy >= int(dst.h))
            continue;
        for (UINT x = 0; x < src.w; x++) {
            int dx = left + int(x);
            if (dx < 0 || dx >= int(dst.w))
                continue;
            const uint8_t* s = src.At(x, y);
            uint8_t* d = dst.At(UINT(dx), UINT(dy));
            unsigned ia = 255 - s[3];
            for (int c = 0; c < 4; c++)
                d[c] = uint8_t(s[c] + (d[c] * ia + 127) / 255);
        }
    }
}

struct Frame
{
    std::shared_ptr<const std::vector<uint8_t>> jpeg;
    unsigned delay_ms = 100;
};

/// Everything WIC/Direct2D, created on the worker thread
struct Graphics
{
    Com<IWICImagingFactory> wic;
    Com<ID2D1Factory> d2d;
    Com<IDWriteFactory> dwrite;

    bool Init()
    {
        if (!wic && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory,
                                           reinterpret_cast<void**>(&wic))))
            return false;
        if (!d2d && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d)))
            return false;
        if (!dwrite
            && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                          reinterpret_cast<IUnknown**>(&dwrite))))
            return false;
        return true;
    }

    /// Scale src to fit (tw, th) keeping its shape, centered on black
    bool Fit(const Canvas& src, UINT tw, UINT th, Canvas& out)
    {
        out = Canvas(tw, th, opaque_black);
        if (!src.w || !src.h)
            return false;
        double scale = std::min(double(tw) / src.w, double(th) / src.h);
        UINT sw = std::max<UINT>(1, UINT(std::lround(src.w * scale)));
        UINT sh = std::max<UINT>(1, UINT(std::lround(src.h * scale)));
        Com<IWICBitmap> bitmap;
        if (FAILED(wic->CreateBitmapFromMemory(src.w, src.h, GUID_WICPixelFormat32bppPBGRA, src.w * 4, UINT(src.px.size()),
                                               const_cast<BYTE*>(src.px.data()), &bitmap)))
            return false;
        Com<IWICBitmapScaler> scaler;
        if (FAILED(wic->CreateBitmapScaler(&scaler))
            || FAILED(scaler->Initialize(bitmap.p, sw, sh, WICBitmapInterpolationModeFant)))
            return false;
        Canvas scaled(sw, sh);
        if (FAILED(scaler->CopyPixels(nullptr, sw * 4, UINT(scaled.px.size()), scaled.px.data())))
            return false;
        Over(out, scaled, int(tw - sw) / 2, int(th - sh) / 2);
        return true;
    }

    /// Turn content into the panel's 480 x 1920 orientation
    static Canvas ToPanel(const Canvas& c, Rotation r)
    {
        Canvas p(panel_w, panel_h, opaque_black);
        if (r == Rotation::Right || r == Rotation::Left) {
            if (c.w != panel_h || c.h != panel_w)
                return p;
            for (UINT ny = 0; ny < panel_h; ny++)
                for (UINT nx = 0; nx < panel_w; nx++) {
                    const uint8_t* s = r == Rotation::Right ? c.At(ny, c.h - 1 - nx) : c.At(c.w - 1 - ny, nx);
                    memcpy(p.At(nx, ny), s, 4);
                }
        } else {
            if (c.w != panel_w || c.h != panel_h)
                return p;
            if (r == Rotation::Upright)
                return c;
            for (UINT ny = 0; ny < panel_h; ny++)
                for (UINT nx = 0; nx < panel_w; nx++)
                    memcpy(p.At(nx, ny), c.At(c.w - 1 - nx, c.h - 1 - ny), 4);
        }
        return p;
    }

    std::shared_ptr<const std::vector<uint8_t>> EncodeJpeg(const Canvas& c, float quality)
    {
        // The panel wants 24-bit baseline JPEG; drop the alpha
        std::vector<uint8_t> bgr(size_t(c.w) * c.h * 3);
        for (size_t i = 0, n = size_t(c.w) * c.h; i < n; i++) {
            bgr[i * 3] = c.px[i * 4];
            bgr[i * 3 + 1] = c.px[i * 4 + 1];
            bgr[i * 3 + 2] = c.px[i * 4 + 2];
        }
        for (int attempt = 0; attempt < 4; attempt++, quality *= 0.75f) {
            Com<IStream> stream;
            if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)))
                return nullptr;
            Com<IWICBitmapEncoder> enc;
            Com<IWICBitmapFrameEncode> frame;
            Com<IPropertyBag2> props;
            if (FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc))
                || FAILED(enc->Initialize(stream.p, WICBitmapEncoderNoCache)) || FAILED(enc->CreateNewFrame(&frame, &props)))
                return nullptr;
            if (props) {
                PROPBAG2 opt = {};
                opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
                VARIANT v;
                VariantInit(&v);
                v.vt = VT_R4;
                v.fltVal = quality;
                props->Write(1, &opt, &v);
                PROPBAG2 opt2 = {};
                opt2.pstrName = const_cast<LPOLESTR>(L"JpegYCrCbSubsampling");
                VARIANT v2;
                VariantInit(&v2);
                v2.vt = VT_UI1;
                v2.bVal = WICJpegYCrCbSubsampling420;
                props->Write(1, &opt2, &v2);
            }
            WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
            if (FAILED(frame->Initialize(props.p)) || FAILED(frame->SetSize(c.w, c.h)) || FAILED(frame->SetPixelFormat(&fmt))
                || FAILED(frame->WritePixels(c.h, c.w * 3, UINT(bgr.size()), bgr.data())) || FAILED(frame->Commit())
                || FAILED(enc->Commit()))
                return nullptr;
            STATSTG st {};
            stream->Stat(&st, STATFLAG_NONAME);
            auto out = std::make_shared<std::vector<uint8_t>>(size_t(st.cbSize.QuadPart));
            LARGE_INTEGER zero = {};
            stream->Seek(zero, STREAM_SEEK_SET, nullptr);
            ULONG read = 0;
            if (FAILED(stream->Read(out->data(), ULONG(out->size()), &read)) || read != out->size())
                return nullptr;
            if (out->size() <= max_jpeg)
                return out;
        }
        return nullptr;
    }

    /// Decode an image file; GIF frames are composited the way a viewer shows them. At most
    /// `wanted` frames are kept, and fewer when keeping them would take too much memory. When
    /// `cancel` turns true (the panel is closing) decoding stops between frames with "stopped".
    /// (`error` is in English, for the log: T() where it is shown)
    bool Decode(const std::wstring& path, std::vector<Canvas>& frames, std::vector<unsigned>& delays, std::wstring& error,
                size_t wanted = max_frames, const std::atomic<bool>* cancel = nullptr)
    {
        Com<IWICBitmapDecoder> decoder;
        HRESULT hr = wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
        if (FAILED(hr)) {
            error = hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND)
                ? TLater(L"file not found") // lang: these follow "Picture: "
                : TLater(L"not an image Windows can decode");
            return false;
        }
        UINT count = 0;
        decoder->GetFrameCount(&count);
        if (!count) {
            error = TLater(L"no frames"); // lang: follows "Picture: "; an animation without a picture in it
            return false;
        }
        GUID container {};
        decoder->GetContainerFormat(&container);
        bool gif = container == GUID_ContainerFormatGif;
        UINT logical_w = 0, logical_h = 0;
        if (gif) {
            Com<IWICMetadataQueryReader> meta;
            if (SUCCEEDED(decoder->GetMetadataQueryReader(&meta))) {
                PROPVARIANT v;
                PropVariantInit(&v);
                if (SUCCEEDED(meta->GetMetadataByName(L"/logscrdesc/Width", &v)) && v.vt == VT_UI2)
                    logical_w = v.uiVal;
                PropVariantClear(&v);
                if (SUCCEEDED(meta->GetMetadataByName(L"/logscrdesc/Height", &v)) && v.vt == VT_UI2)
                    logical_h = v.uiVal;
                PropVariantClear(&v);
            }
        }
        // Every kept frame is a whole 32-bit canvas until it is fitted and encoded: cap the
        // picture's size, and keep fewer frames of a big animation (a failed allocation would
        // end the whole program)
        constexpr uint64_t max_frame_bytes = 256ull << 20, max_total_bytes = 768ull << 20;
        UINT first_w = 0, first_h = 0;
        {
            Com<IWICBitmapFrameDecode> f0;
            if (SUCCEEDED(decoder->GetFrame(0, &f0)))
                f0->GetSize(&first_w, &first_h);
        }
        UINT canvas_w = gif && logical_w ? logical_w : first_w, canvas_h = gif && logical_h ? logical_h : first_h;
        uint64_t frame_bytes = uint64_t(std::max(canvas_w, 1u)) * std::max(canvas_h, 1u) * 4;
        if (frame_bytes > max_frame_bytes || uint64_t(std::max(first_w, 1u)) * std::max(first_h, 1u) * 4 > max_frame_bytes) {
            error = TLater(L"picture too large"); // lang: follows "Picture: "
            return false;
        }
        wanted = std::max<size_t>(1, std::min(wanted, max_frames));
        UINT step = std::max<UINT>({ 1u, (count + UINT(wanted) - 1) / UINT(wanted),
                                     UINT((frame_bytes * count) / max_total_bytes + 1) });
        /* However the frames are thinned, each is still decoded and composited: limits on the work
         * as well, so a crafted GIF (hundreds of thousands of tiny frames on a huge canvas) can't
         * keep a core busy for hours. The frames decoded so far are kept. */
        constexpr UINT max_decoded_frames = 2000;
        constexpr uint64_t max_work_pixels = uint64_t(2) << 30; // pixels decoded, cleared and copied, all frames
        auto work_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        uint64_t work = 0;
        /* `step` is worked out from the first frame alone, and the frames of a picture that is not a
         * GIF can each have a size of their own (a TIFF with a 1x1 first page and huge pages after
         * it): the bytes really kept are counted against the same total as well */
        uint64_t kept_bytes = 0;
        Canvas canvas, previous;
        unsigned disposal = 0;
        int last_left = 0, last_top = 0;
        UINT last_w = 0, last_h = 0;
        for (UINT i = 0; i < count; i++) {
            if (cancel && cancel->load()) {
                error = L"stopped";
                return false;
            }
            if (i >= max_decoded_frames || work > max_work_pixels || std::chrono::steady_clock::now() > work_deadline) {
                hdrlog::Write("Screen: the picture has more frames than are prepared (%u of %u used)", i, count);
                break;
            }
            Com<IWICBitmapFrameDecode> frame;
            if (FAILED(decoder->GetFrame(i, &frame)))
                break;
            UINT fw = 0, fh = 0;
            frame->GetSize(&fw, &fh);
            if (uint64_t(fw) * fh * 4 > max_frame_bytes)
                break; // a frame bigger than the picture said it would be
            unsigned delay = 100;
            int left = 0, top = 0;
            unsigned next_disposal = 0;
            if (gif) {
                Com<IWICMetadataQueryReader> meta;
                if (SUCCEEDED(frame->GetMetadataQueryReader(&meta))) {
                    PROPVARIANT v;
                    PropVariantInit(&v);
                    if (SUCCEEDED(meta->GetMetadataByName(L"/grctlext/Delay", &v)) && v.vt == VT_UI2)
                        delay = v.uiVal * 10;
                    PropVariantClear(&v);
                    if (SUCCEEDED(meta->GetMetadataByName(L"/grctlext/Disposal", &v)) && v.vt == VT_UI1)
                        next_disposal = v.bVal;
                    PropVariantClear(&v);
                    if (SUCCEEDED(meta->GetMetadataByName(L"/imgdesc/Left", &v)) && v.vt == VT_UI2)
                        left = v.uiVal;
                    PropVariantClear(&v);
                    if (SUCCEEDED(meta->GetMetadataByName(L"/imgdesc/Top", &v)) && v.vt == VT_UI2)
                        top = v.uiVal;
                    PropVariantClear(&v);
                }
            }
            if (delay < 20)
                delay = 100; // browsers treat 0/1 as "fast": 10 fps is the usual reading
            delay = std::min(delay, 60000u); // a minute at most per frame
            Com<IWICFormatConverter> conv;
            if (FAILED(wic->CreateFormatConverter(&conv))
                || FAILED(conv->Initialize(frame.p, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                           WICBitmapPaletteTypeCustom)))
                break;
            Canvas pixels(fw, fh);
            if (FAILED(conv->CopyPixels(nullptr, fw * 4, UINT(pixels.px.size()), pixels.px.data())))
                break;
            work += uint64_t(fw) * fh;
            if (!canvas.w) {
                UINT cw = gif && logical_w ? logical_w : fw, ch = gif && logical_h ? logical_h : fh;
                canvas = Canvas(cw, ch);
            }
            // Apply the previous frame's disposal before drawing this one
            if (disposal == 2) {
                for (UINT y = 0; y < last_h; y++)
                    for (UINT x = 0; x < last_w; x++) {
                        int cx = last_left + int(x), cy = last_top + int(y);
                        if (cx >= 0 && cy >= 0 && cx < int(canvas.w) && cy < int(canvas.h))
                            memset(canvas.At(UINT(cx), UINT(cy)), 0, 4);
                    }
            } else if (disposal == 3 && previous.w) {
                canvas = previous;
                work += uint64_t(canvas.w) * canvas.h;
            }
            if (next_disposal == 3) {
                previous = canvas;
                work += uint64_t(canvas.w) * canvas.h;
            }
            if (gif)
                Over(canvas, pixels, left, top);
            else
                canvas = std::move(pixels);
            disposal = next_disposal;
            last_left = left, last_top = top, last_w = fw, last_h = fh;
            /* A thinned animation keeps its timing: each frame left out adds its time to the kept
             * frame before it (at most max_decoded_frames minutes in all, so the sum can't overflow).
             * The frames after the last kept one are decoded for their times too; a single
             * picture has no timing, so it stops at its first frame. */
            if (i % step == 0) {
                if (frames.size() >= wanted)
                    break;
                // (The first frame always fits: it passed max_frame_bytes)
                if (!frames.empty() && kept_bytes + canvas.px.size() > max_total_bytes) {
                    hdrlog::Write("Screen: the picture's frames would take too much memory (%u of %u used)", i, count);
                    break;
                }
                kept_bytes += canvas.px.size();
                frames.push_back(canvas);
                delays.push_back(delay);
                if (wanted == 1)
                    break;
            } else if (!delays.empty()) {
                delays.back() += delay;
            }
        }
        if (frames.empty()) {
            error = TLater(L"couldn't decode the picture"); // lang: follows "Picture: "
            return false;
        }
        return true;
    }
};

/// CPU load overall and per logical processor (NtQuerySystemInformation, like Task Manager)
struct CpuMeter
{
    struct Proc
    {
        uint64_t idle = 0, total = 0;
        int percent = 0;
    };
    struct PerfInfo // SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION
    {
        LARGE_INTEGER idle, kernel, user, dpc, interrupt;
        ULONG interrupt_count;
    };
    typedef LONG(WINAPI* QueryFn)(ULONG, PVOID, ULONG, PULONG);
    typedef LONG(WINAPI* QueryExFn)(ULONG, PVOID, ULONG, PVOID, ULONG, PULONG);
    QueryFn query = nullptr;
    QueryExFn query_ex = nullptr; // the same, for one processor group (a PC with more than 64 has several)
    std::vector<Proc> procs;
    uint64_t idle = 0, total = 0;
    int percent = -1, threads = 0, threads_busy = 0;

    CpuMeter()
    {
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        query = reinterpret_cast<QueryFn>(GetProcAddress(ntdll, "NtQuerySystemInformation"));
        query_ex = reinterpret_cast<QueryExFn>(GetProcAddress(ntdll, "NtQuerySystemInformationEx"));
    }

    void Tick()
    {
        FILETIME i, k, u;
        if (GetSystemTimes(&i, &k, &u)) {
            auto ft = [](const FILETIME& f) { return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
            uint64_t ni = ft(i), nt = ft(k) + ft(u);
            if (total && nt > total)
                percent = int(std::clamp(100.0 * (1.0 - double(ni - idle) / double(nt - total)), 0.0, 100.0));
            idle = ni;
            total = nt;
        }
        // Every processor group's logical processors, group by group (the plain query gives only
        // the calling thread's group); without the per-group query, that one group
        std::vector<PerfInfo> info;
        bool every_group = query_ex != nullptr;
        for (WORD g = 0, groups = GetActiveProcessorGroupCount(); every_group && g < groups; g++) {
            DWORD group_n = GetActiveProcessorCount(g);
            std::vector<PerfInfo> part(group_n);
            USHORT group = g;
            ULONG ret = 0;
            if (!group_n
                || query_ex(8 /* SystemProcessorPerformanceInformation */, &group, sizeof(group), part.data(),
                            ULONG(group_n * sizeof(PerfInfo)), &ret) != 0)
                every_group = false;
            else
                info.insert(info.end(), part.begin(), part.end());
        }
        if (!every_group || info.empty()) {
            SYSTEM_INFO si;
            GetSystemInfo(&si);
            unsigned n = std::min<unsigned>(si.dwNumberOfProcessors, 64);
            threads = int(n);
            info.assign(n, PerfInfo {});
            ULONG ret = 0;
            if (!query || query(8 /* SystemProcessorPerformanceInformation */, info.data(), ULONG(n * sizeof(PerfInfo)), &ret) != 0)
                return;
        }
        unsigned n = unsigned(info.size());
        threads = int(n);
        procs.resize(n);
        threads_busy = 0;
        for (unsigned p = 0; p < n; p++) {
            uint64_t id = uint64_t(info[p].idle.QuadPart), tot = uint64_t(info[p].kernel.QuadPart + info[p].user.QuadPart);
            auto& pr = procs[p];
            if (pr.total && tot > pr.total)
                pr.percent = int(std::clamp(100.0 * (1.0 - double(id - pr.idle) / double(tot - pr.total)), 0.0, 100.0));
            pr.idle = id;
            pr.total = tot;
            if (pr.percent >= 25)
                threads_busy++;
        }
    }
};

/// Readings from MSI Afterburner's shared memory, when it runs: a fallback for the CPU's
/// temperature, clocks and the card's fan, after this program's own sources. NaN while it isn't running.
struct AfterburnerReader
{
    HANDLE mapping = nullptr;
    const uint8_t* view = nullptr;
    uint64_t next_try = 0;

    ~AfterburnerReader() { Close(); }

    void Close()
    {
        if (view)
            UnmapViewOfFile(view);
        if (mapping)
            CloseHandle(mapping);
        view = nullptr;
        mapping = nullptr;
    }

    /// A sensor by its source name ("CPU temperature", "CPU clock")
    float Value(const char* name)
    {
        uint64_t now = GetTickCount64();
        if (!view) {
            if (now < next_try)
                return NAN;
            next_try = now + 10000;
            mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, L"MAHMSharedMemory");
            if (!mapping)
                return NAN;
            view = static_cast<const uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
            if (!view) {
                Close();
                return NAN;
            }
        }
        // MAHM_SHARED_MEMORY_HEADER: signature 'MAHM', version, header size, entry count, entry size.
        // Any process can create this mapping (it isn't in the Global namespace), so every
        // offset is checked against what is really mapped.
        // Only a committed, readable view: a section made with SEC_RESERVE and nothing committed
        // would fault on the first read
        MEMORY_BASIC_INFORMATION mbi {};
        size_t size = VirtualQuery(view, &mbi, sizeof(mbi)) && mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))
            ? mbi.RegionSize
            : 0;
        if (size < 24) {
            Close();
            return NAN;
        }
        uint32_t sig, header_size, count, entry_size;
        memcpy(&sig, view, 4);
        memcpy(&header_size, view + 8, 4);
        memcpy(&count, view + 12, 4);
        memcpy(&entry_size, view + 16, 4);
        if (sig != 0x4D41484D || header_size > size || entry_size < 1304 || entry_size > 65536 || count > 1024
            || size_t(header_size) + size_t(count) * entry_size > size) {
            Close(); // Afterburner quit and the mapping is stale, or not what we expect
            return NAN;
        }
        /* The header's time of the last reading (after the entry size): an Afterburner that was
         * ended without closing (killed, crashed, hung) leaves the signature in place, and its
         * last readings would be shown as live for good. It reads every second unless set
         * slower: a minute leaves room for that. */
        int32_t polled;
        memcpy(&polled, view + 20, 4);
        if (int64_t(time(nullptr)) - polled > 60) {
            Close();
            return NAN;
        }
        for (uint32_t i = 0; i < count; i++) {
            const uint8_t* e = view + header_size + size_t(i) * entry_size;
            // szSrcName[260], szSrcUnits[260], szLocalizedSrcName[260], szLocalizedSrcUnits[260],
            // szRecommendedFormat[260], float data
            if (strncmp(reinterpret_cast<const char*>(e), name, 260) == 0) {
                float value;
                memcpy(&value, e + 1300, 4);
                return value;
            }
        }
        return NAN;
    }

    int CpuTemperature()
    {
        float v = Value("CPU temperature");
        return std::isnan(v) || v < -100.f || v > 200.f ? -1 : int(std::lround(v));
    }

    /// A clock in MHz, or -1 for none: Afterburner writes FLT_MAX for a source with no data
    static int ClockMhz(float v) { return std::isfinite(v) && v > 0.f && v <= 20000.f ? int(std::lround(v)) : -1; }

    int CpuClockMhz()
    {
        return ClockMhz(Value("CPU clock"));
    }

    /// The graphics card's fan, turns a minute (for cards whose driver library has no reading)
    int GpuFanRpm()
    {
        float v = Value("Fan tachometer");
        return std::isnan(v) || v < 0.f || v > 20000.f ? -1 : int(std::lround(v));
    }

    /// The graphics card's fan control value, percent ("Fan speed", for cards whose driver
    /// library has none)
    int GpuFanPercent()
    {
        float v = Value("Fan speed");
        return std::isnan(v) || v < 0.f || v > 100.f ? -1 : int(std::lround(v));
    }

    /// The fastest core right now ("CPU1 clock" ... "CPU64 clock")
    int CpuMaxClockMhz()
    {
        int best = -1;
        for (int i = 1; i <= 64; i++) {
            char name[32];
            snprintf(name, sizeof(name), "CPU%d clock", i);
            float v = Value(name);
            if (std::isnan(v))
                break; // no such name: the list ends
            best = std::max(best, ClockMhz(v));
        }
        return best;
    }
};

/// How much memory holds cached data that Windows gives away the moment a program asks for it
/// (the standby list: what Task Manager counts in "Cached" and in "Available"), from Windows'
/// own performance counters, which need no rights
struct StandbyMeter
{
    HQUERY query = nullptr;
    HCOUNTER counters[3] = {};

    StandbyMeter()
    {
        static const wchar_t* const names[3] = { L"\\Memory\\Standby Cache Normal Priority Bytes", L"\\Memory\\Standby Cache Reserve Bytes",
                                                 L"\\Memory\\Standby Cache Core Bytes" };
        if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS) {
            query = nullptr;
            return;
        }
        for (int i = 0; i < 3; i++)
            if (PdhAddEnglishCounterW(query, names[i], 0, &counters[i]) != ERROR_SUCCESS)
                counters[i] = nullptr;
    }

    ~StandbyMeter()
    {
        if (query)
            PdhCloseQuery(query);
    }

    /// Bytes, or below zero when Windows gives no reading
    double Bytes()
    {
        if (!query || PdhCollectQueryData(query) != ERROR_SUCCESS)
            return -1;
        double sum = 0;
        bool any = false;
        for (HCOUNTER c : counters) {
            PDH_FMT_COUNTERVALUE v {};
            if (c && PdhGetFormattedCounterValue(c, PDH_FMT_LARGE, nullptr, &v) == ERROR_SUCCESS) {
                sum += double(v.largeValue);
                any = true;
            }
        }
        return any ? sum : -1;
    }
};

/* CPU clocks without Afterburner and without administrator rights: the base clock times the
 * "% Processor Performance" counter, for all processors (the average) and for each logical
 * processor (the fastest is "Max"). Windows works that counter out from the processor's own
 * performance counters over the interval since the last sample (here about a second), so a
 * value is that processor's effective clock averaged over the last second while it ran, not an
 * instantaneous reading; it can stand above the base clock (boost). One query, sampled once,
 * holds both counters. */
struct CpuClockMeter
{
    HQUERY query = nullptr;
    HCOUNTER counter = nullptr, per_core = nullptr;
    int base_mhz = 0;
    int avg_mhz = -1, max_mhz = -1; // from the last Mhz() call
    std::vector<BYTE> items;    // the per-processor array's buffer, kept between calls

    CpuClockMeter()
    {
        DWORD mhz = 0, size = sizeof(mhz);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz", RRF_RT_REG_DWORD,
                         nullptr, &mhz, &size)
            == ERROR_SUCCESS)
            base_mhz = int(mhz);
        if (PdhOpenQueryW(nullptr, 0, &query) == ERROR_SUCCESS) {
            if (PdhAddEnglishCounterW(query, L"\\Processor Information(_Total)\\% Processor Performance", 0, &counter) != ERROR_SUCCESS)
                counter = nullptr;
            if (PdhAddEnglishCounterW(query, L"\\Processor Information(*)\\% Processor Performance", 0, &per_core) != ERROR_SUCCESS)
                per_core = nullptr;
            PdhCollectQueryData(query);
        }
    }

    ~CpuClockMeter()
    {
        if (query)
            PdhCloseQuery(query);
    }

    /// The average over all processors in MHz, or -1; also takes the fastest one for MaxMhz()
    int Mhz()
    {
        avg_mhz = max_mhz = -1;
        if (!query || !base_mhz)
            return -1;
        if (PdhCollectQueryData(query) != ERROR_SUCCESS)
            return -1;
        if (per_core) {
            // Instances are "group,processor" ("0,7"), plus the totals "0,_Total" and "_Total"
            DWORD bytes = 0, count = 0;
            PDH_STATUS st = PdhGetFormattedCounterArrayW(per_core, PDH_FMT_DOUBLE, &bytes, &count, nullptr);
            if ((st == PDH_STATUS(PDH_MORE_DATA) || st == ERROR_SUCCESS) && bytes) {
                if (items.size() < bytes)
                    items.resize(bytes);
                auto* list = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(items.data());
                if (PdhGetFormattedCounterArrayW(per_core, PDH_FMT_DOUBLE, &bytes, &count, list) == ERROR_SUCCESS) {
                    double best = -1;
                    for (DWORD i = 0; i < count; i++) {
                        if (!list[i].szName || wcsstr(list[i].szName, L"_Total"))
                            continue;
                        if ((list[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || list[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA)
                            && list[i].FmtValue.doubleValue > best)
                            best = list[i].FmtValue.doubleValue;
                    }
                    if (best > 0)
                        max_mhz = int(std::lround(base_mhz * best / 100.0));
                }
            }
        }
        PDH_FMT_COUNTERVALUE v {};
        if (!counter || PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE, nullptr, &v) != ERROR_SUCCESS)
            return -1;
        avg_mhz = int(std::lround(base_mhz * v.doubleValue / 100.0));
        return avg_mhz;
    }

    /// The average and the fastest logical processor at the last Mhz() call, in MHz, or -1
    int LastMhz() const { return avg_mhz; }
    int MaxMhz() const { return max_mhz; }
};

/* The CPU's temperature, from the first source that has one: the sensor helper's reading of the
 * mainboard's sensor chip (this program's own source), MSI Afterburner, then LibreHardwareMonitor
 * or Open Hardware Monitor. The source taken is logged once, and again when it changes. The other
 * sources are callables, asked only when every source before them has no value. */
struct CpuTemperatureSource
{
    int last = -1; // 0 helper, 1 Afterburner, 2 monitoring program, 3 none
    int lines = 0; // source changes logged (a source that comes and goes can't fill the log)
    int helper_value = -1;
    uint64_t helper_tick = 0;

    template <class Afterburner, class External, class ExternalName>
    int Pick(int helper, Afterburner afterburner_reading, External external_reading, ExternalName external_name)
    {
        // One missed helper reading doesn't switch the source: its last good value stands for as
        // long as the helper's own block would (memsensors::stale_ms)
        uint64_t now = GetTickCount64();
        if (helper > 0) {
            helper_value = helper;
            helper_tick = now;
        } else if (helper_value > 0 && now - helper_tick <= memsensors::stale_ms) {
            helper = helper_value;
        } else {
            helper_value = -1;
        }
        int afterburner_value = helper > 0 ? -1 : afterburner_reading();
        int external_value = helper > 0 || afterburner_value >= 0 ? -1 : external_reading();
        int which = helper > 0 ? 0 : afterburner_value >= 0 ? 1 : external_value >= 0 ? 2 : 3;
        int t = which == 0 ? helper : which == 1 ? afterburner_value : which == 2 ? external_value : -1;
        if (which != last) {
            last = which;
            if (++lines > 20)
                return t;
            if (which == 0)
                hdrlog::Write("Screen: CPU temperature from the sensor helper (the mainboard's sensor chip; %d degrees)", t);
            else if (which == 1)
                hdrlog::Write("Screen: CPU temperature from MSI Afterburner (%d degrees)", t);
            else if (which == 2) {
                const wchar_t* name = external_name();
                hdrlog::Write("Screen: CPU temperature from %ls (%d degrees)", name && name[0] ? name : L"a monitoring program", t);
            }
            else
                hdrlog::Write("Screen: CPU temperature: no source has one");
        }
        return t;
    }
};

/* The names on the stats page are what this PC's hardware reports, shortened to what fits
 * beside a tile's label. The rules below know the common ways makers write their names;
 * what they do not know is shown as it is reported, and what says nothing ("To Be Filled By
 * O.E.M.") is left out. */

/// Removes every `junk`, whatever its case, and tidies the spaces that leaves
static std::wstring Without(std::wstring s, std::initializer_list<const wchar_t*> junk)
{
    std::wstring lower = s;
    for (auto& c : lower)
        c = towlower(c);
    for (const wchar_t* j : junk) {
        std::wstring lj = j;
        for (auto& c : lj)
            c = towlower(c);
        for (size_t p; (p = lower.find(lj)) != std::wstring::npos;) {
            s.erase(p, lj.size());
            lower.erase(p, lj.size());
        }
    }
    std::wstring out;
    for (wchar_t c : s)
        if (!(c == L' ' && (out.empty() || out.back() == L' ')))
            out += c;
    while (!out.empty() && out.back() == L' ')
        out.pop_back();
    return out;
}

/// "AMD Ryzen 7 9800X3D 8-Core Processor" -> "Ryzen 7 9800X3D",
/// "13th Gen Intel(R) Core(TM) i7-13700K" -> "Core i7-13700K"
static std::wstring TidyCpuName(std::wstring s)
{
    // What follows the model: its clock ("@ 3.70GHz"), its graphics ("w/ Radeon 780M Graphics")
    for (const wchar_t* tail : { L" @", L" w/", L" with " }) {
        size_t p = s.find(tail);
        if (p != std::wstring::npos)
            s.erase(p);
    }
    s = Without(s, { L"(R)", L"(TM)", L"AMD ", L"Intel ", L" Processor", L" CPU" });
    // "13th Gen "
    size_t gen = s.find(L" Gen ");
    if (gen != std::wstring::npos && gen <= 4 && iswdigit(s[0]))
        s.erase(0, gen + 5);
    // "8-Core", "Eight-Core" and what follows
    size_t core = s.find(L"-Core");
    if (core != std::wstring::npos) {
        size_t sp = s.rfind(L' ', core);
        s.erase(sp == std::wstring::npos ? 0 : sp, std::wstring::npos);
    }
    return Without(s, {});
}

/// "NVIDIA GeForce RTX 5080" -> "NVIDIA RTX 5080", "Intel(R) Arc(TM) A770 Graphics" -> "Intel Arc A770"
static std::wstring TidyGpuName(std::wstring s)
{
    s = Without(s, { L"(R)", L"(TM)" });
    for (const wchar_t* junk : { L"NVIDIA GeForce ", L"NVIDIA " })
        if (s.rfind(junk, 0) == 0) {
            s = L"NVIDIA " + s.substr(wcslen(junk));
            break;
        }
    // A closing "Graphics" says nothing, unless too little is left without it ("AMD Radeon Graphics")
    const std::wstring tail = L" Graphics";
    if (s.size() > tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0) {
        std::wstring rest = s.substr(0, s.size() - tail.size());
        if (std::count(rest.begin(), rest.end(), L' ') >= 2)
            s = rest;
    }
    return s;
}

/// The network tile's name: the adapter's maker and what kind of link it is ("Realtek 2.5GbE",
/// "Intel Wi-Fi"), the adapter's full name when the speed is unknown
static std::wstring TidyNetName(const std::wstring& adapter, uint64_t link_bps, bool wifi)
{
    std::wstring maker = adapter.substr(0, adapter.find(L' '));
    if (wifi)
        return maker.empty() ? L"Wi-Fi" : maker + L" Wi-Fi";
    if (link_bps < 1000000)
        return adapter;
    wchar_t lb[32];
    if (link_bps >= 1000000000) {
        double g = link_bps / 1e9;
        swprintf(lb, 32, g == std::floor(g) ? L"%.0fGbE" : L"%.1fGbE", g);
    } else {
        swprintf(lb, 32, L"%.0f Mb/s", link_bps / 1e6);
    }
    return maker.empty() ? std::wstring(lb) : maker + L" " + lb;
}

/// Memory speed, from Windows' SMBIOS data (one WMI query)
struct RamInfo
{
    /// Written by the sensor thread, read by the panel thread: under the lock
    mutable std::mutex m;
    int clock_mhz = -1;
    std::wstring name;   ///< "Corsair 32GB DDR5": maker, total size and type of the installed modules

    void Get(std::wstring& n, int& clock) const
    {
        std::lock_guard g(m);
        n = name;
        clock = clock_mhz;
    }

    /// Tidy a module maker's name as Windows reports it ("G.Skill Intl" -> "G.SKILL"). Many PCs
    /// report the maker's JEDEC code instead of a name ("80CE000080CE": Samsung), and some
    /// boards a text that was never filled in: empty then, and the tile shows size and type
    static std::wstring Maker(std::wstring m)
    {
        while (!m.empty() && iswspace(m.back()))
            m.pop_back();
        while (!m.empty() && iswspace(m.front()))
            m.erase(0, 1);
        std::wstring lower = m;
        for (auto& c : lower)
            c = towlower(c);
        static constexpr struct
        {
            const wchar_t* part;
            const wchar_t* name;
        } brands[] = {
            { L"skill", L"G.SKILL" },     { L"hynix", L"SK Hynix" },   { L"samsung", L"Samsung" },  { L"micron", L"Micron" },
            { L"crucial", L"Crucial" },   { L"kingston", L"Kingston" }, { L"corsair", L"Corsair" },  { L"team", L"TeamGroup" },
            { L"adata", L"ADATA" },       { L"a-data", L"ADATA" },     { L"patriot", L"Patriot" },  { L"nanya", L"Nanya" },
            { L"ramaxel", L"Ramaxel" },   { L"apacer", L"Apacer" },    { L"transcend", L"Transcend" }, { L"pny", L"PNY" },
        };
        for (const auto& b : brands)
            if (lower.find(b.part) != std::wstring::npos)
                return b.name;
        // A JEDEC maker code: four hex digits or more, with or without "0x"
        std::wstring code = lower.rfind(L"0x", 0) == 0 ? lower.substr(2) : lower;
        if (code.size() >= 4 && std::all_of(code.begin(), code.end(), [](wchar_t c) { return iswxdigit(c) != 0; })) {
            static constexpr struct
            {
                const wchar_t* code;
                const wchar_t* name;
            } makers[] = {
                { L"80ce", L"Samsung" }, { L"80ad", L"SK Hynix" }, { L"802c", L"Micron" },  { L"859b", L"Crucial" },
                { L"0198", L"Kingston" }, { L"029e", L"Corsair" }, { L"04cd", L"G.SKILL" }, { L"04cb", L"ADATA" },
                { L"830b", L"Nanya" },   { L"04ef", L"TeamGroup" }, { L"0443", L"Ramaxel" },
            };
            for (const auto& k : makers)
                if (code.rfind(k.code, 0) == 0)
                    return k.name;
            return L"";
        }
        for (const wchar_t* nothing : { L"unknown", L"undefined", L"manufacturer", L"filled", L"o.e.m", L"not specified", L"default",
                                        L"none", L"n/a" })
            if (lower.find(nothing) != std::wstring::npos)
                return L"";
        if (lower.empty())
            return L"";
        // The first word is the brand ("Lexar Co Limited" -> "Lexar")
        size_t space = m.find(L' ');
        return space == std::wstring::npos ? m : m.substr(0, space);
    }

    void Query()
    {
        IWbemLocator* locator = nullptr;
        if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator,
                                    reinterpret_cast<void**>(&locator))))
            return;
        IWbemServices* wmi = nullptr;
        BSTR ns = SysAllocString(L"ROOT\\CIMV2");
        HRESULT hr = locator->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &wmi);
        SysFreeString(ns);
        locator->Release();
        if (FAILED(hr))
            return;
        CoSetProxyBlanket(wmi, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE,
                          nullptr, EOAC_NONE);
        BSTR wql = SysAllocString(L"WQL");
        BSTR q = SysAllocString(L"SELECT ConfiguredClockSpeed, Speed, Manufacturer, Capacity, SMBIOSMemoryType FROM Win32_PhysicalMemory");
        IEnumWbemClassObject* e = nullptr;
        hr = wmi->ExecQuery(wql, q, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &e);
        SysFreeString(wql);
        SysFreeString(q);
        std::wstring maker;
        unsigned long long total_bytes = 0;
        int type = 0, clk = -1;
        if (SUCCEEDED(hr) && e) {
            IWbemClassObject* obj = nullptr;
            ULONG got = 0;
            while (e->Next(5000, 1, &obj, &got) == WBEM_S_NO_ERROR && got) {
                for (const wchar_t* prop : { L"ConfiguredClockSpeed", L"Speed" }) {
                    VARIANT v;
                    VariantInit(&v);
                    if (SUCCEEDED(obj->Get(prop, 0, &v, nullptr, nullptr)) && (v.vt == VT_I4 || v.vt == VT_UI4) && v.lVal > 0) {
                        clk = std::max(clk, int(v.lVal));
                        VariantClear(&v);
                        break;
                    }
                    VariantClear(&v);
                }
                VARIANT v;
                VariantInit(&v);
                if (SUCCEEDED(obj->Get(L"Manufacturer", 0, &v, nullptr, nullptr)) && v.vt == VT_BSTR && v.bstrVal && maker.empty())
                    maker = Maker(v.bstrVal);
                VariantClear(&v);
                VariantInit(&v);
                // Capacity is a uint64, which WMI hands over as a string
                if (SUCCEEDED(obj->Get(L"Capacity", 0, &v, nullptr, nullptr)) && v.vt == VT_BSTR && v.bstrVal)
                    total_bytes += wcstoull(v.bstrVal, nullptr, 10);
                VariantClear(&v);
                VariantInit(&v);
                if (SUCCEEDED(obj->Get(L"SMBIOSMemoryType", 0, &v, nullptr, nullptr)) && (v.vt == VT_I4 || v.vt == VT_UI4) && type == 0)
                    type = int(v.lVal);
                VariantClear(&v);
                obj->Release();
            }
            e->Release();
        }
        wmi->Release();
        std::wstring built;
        if (!maker.empty())
            built = maker;
        if (total_bytes) {
            wchar_t gb[16];
            swprintf(gb, 16, L"%lluGB", (total_bytes + (1ull << 29)) >> 30);
            built += (built.empty() ? L"" : L" ") + std::wstring(gb);
        }
        const wchar_t* type_name = type == 34 ? L"DDR5" : type == 26 ? L"DDR4" : type == 24 ? L"DDR3" : type == 21 ? L"DDR2"
                                 : type == 20 ? L"DDR" : type == 35 ? L"LPDDR5" : type == 30 ? L"LPDDR4" : nullptr;
        if (type_name)
            built += (built.empty() ? L"" : L" ") + std::wstring(type_name);
        std::lock_guard g(m);
        name = built;
        clock_mhz = clk;
    }
};

/// The graphics card the stats page reads: the adapter with the most memory of its own (a
/// discrete card over an iGPU's carve-out), not a software one. Null when there is none.
static IDXGIAdapter3* PickMainGpu(IDXGIFactory1* factory, DXGI_ADAPTER_DESC1& chosen)
{
    IDXGIAdapter3* adapter = nullptr;
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, &a)); i++) {
        DXGI_ADAPTER_DESC1 desc {};
        a->GetDesc1(&desc);
        bool software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || desc.VendorId == 0x1414; // Microsoft Basic Render Driver
        IDXGIAdapter3* a3 = nullptr;
        if (!software && (!adapter || desc.DedicatedVideoMemory > chosen.DedicatedVideoMemory)
            && SUCCEEDED(a->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&a3)))) {
            if (adapter)
                adapter->Release();
            adapter = a3;
            chosen = desc;
        }
        a->Release();
    }
    return adapter;
}

/// GPU readings for any vendor, used where NVAPI isn't there: DXGI names the adapter and
/// counts its memory, the "GPU Engine" performance counters give the 3D load. No temperature
/// or clocks: those need the vendor's own interface.
struct GenericGpuMeter
{
    IDXGIFactory1* factory = nullptr;
    IDXGIAdapter3* adapter = nullptr;
    std::wstring name;
    int total_mb = -1;
    LUID luid {};                 // the adapter's (its load counters carry it in their names)
    unsigned vendor = 0, device = 0; // its PCI ids (AMD's library is asked for this one)
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER counter = nullptr, memory = nullptr;
    uint64_t next_try = 0;
    bool logged = false;

    ~GenericGpuMeter() { Close(); }

    void Close()
    {
        if (adapter)
            adapter->Release();
        if (factory)
            factory->Release();
        if (query)
            PdhCloseQuery(query);
        adapter = nullptr;
        factory = nullptr;
        query = nullptr;
        counter = memory = nullptr;
    }

    /// The displays or the graphics cards changed. After a driver update the card is another one to
    /// Windows, and its counters have another name; most often it is the same one still.
    void Renew()
    {
        IDXGIFactory1* fresh = nullptr;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&fresh))))
            return;
        DXGI_ADAPTER_DESC1 desc {};
        IDXGIAdapter3* found = PickMainGpu(fresh, desc);
        factory->Release();
        factory = fresh;
        if (!found)
            return; // (none for the moment: asked again at the next change)
        adapter->Release();
        adapter = found;
        Describe(desc);
    }

    void Describe(const DXGI_ADAPTER_DESC1& desc)
    {
        name = desc.Description;
        total_mb = int(desc.DedicatedVideoMemory / (1024 * 1024));
        luid = desc.AdapterLuid;
        vendor = desc.VendorId, device = desc.DeviceId;
    }

    /// The instances of a counter with a reading
    static std::vector<std::pair<std::wstring, double>> Instances(PDH_HCOUNTER from)
    {
        std::vector<std::pair<std::wstring, double>> out;
        DWORD size = 0, count = 0;
        PDH_STATUS st = from ? PdhGetFormattedCounterArrayW(from, PDH_FMT_DOUBLE, &size, &count, nullptr) : ERROR_NOT_FOUND;
        if ((st != PDH_STATUS(PDH_MORE_DATA) && st != ERROR_SUCCESS) || !size)
            return out;
        std::vector<BYTE> buf(size);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
        if (PdhGetFormattedCounterArrayW(from, PDH_FMT_DOUBLE, &size, &count, items) != ERROR_SUCCESS)
            return out;
        for (DWORD i = 0; i < count; i++)
            if (items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA)
                out.push_back({ items[i].szName ? items[i].szName : L"", items[i].FmtValue.doubleValue });
        return out;
    }

    bool Init()
    {
        if (adapter)
            return true;
        uint64_t now = GetTickCount64();
        if (now < next_try)
            return false;
        next_try = now + 10000;
        if (!factory && FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))))
            return false;
        DXGI_ADAPTER_DESC1 desc {};
        adapter = PickMainGpu(factory, desc);
        if (!adapter)
            return false;
        Describe(desc);
        if (PdhOpenQueryW(nullptr, 0, &query) == ERROR_SUCCESS) {
            // What every program uses of the card's own memory (DXGI only tells a program its own)
            if (PdhAddEnglishCounterW(query, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0, &memory) != ERROR_SUCCESS)
                memory = nullptr;
            if (PdhAddEnglishCounterW(query, L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0, &counter) == ERROR_SUCCESS)
                PdhCollectQueryData(query);
            else {
                PdhCloseQuery(query);
                query = nullptr;
                counter = memory = nullptr;
            }
        }
        if (!logged)
            hdrlog::Write("Screen: GPU readings through DXGI and the GPU Engine counters (%ls, %d MB%s)", name.c_str(), total_mb,
                          query ? "" : "; no load counter");
        logged = true;
        return true;
    }

    void Read(nvddc::GpuStats& out)
    {
        if (!Init())
            return;
        if (!factory->IsCurrent())
            Renew();
        out.name = name;
        out.memory_total_mb = total_mb;
        if (!query || PdhCollectQueryData(query) != ERROR_SUCCESS)
            return;
        // Only this adapter's instances ("pid_1234_luid_0x..._0x..._phys_0_eng_0_engtype_3D"): another
        // card's or an iGPU's work isn't its load
        const std::wstring tag = gpu_counters::LuidTag(luid.HighPart, luid.LowPart);
        if (auto used = gpu_counters::SumOf(Instances(memory), tag))
            out.memory_used_mb = int(*used / (1024 * 1024));
        // One instance per process and engine; the 3D engines of all of them add up (all of them if
        // the names carry no LUID)
        if (auto engines = Instances(counter); !engines.empty()) {
            bool named = gpu_counters::SumOf(engines, L"luid_0x").has_value();
            double load = gpu_counters::SumOf(engines, named ? tag : std::wstring()).value_or(0);
            out.utilization = int(std::lround(std::min(load, 100.0)));
        }
    }
};

/* The memory modules' temperatures and the CPU fan's speed, as the helper lsw-sensors.exe
 * publishes them (it runs as SYSTEM, from a scheduled task the user installed with "Memory
 * temperatures and CPU fan"; this program never has the rights to read the SMBus or the Super I/O
 * chip itself). The section is untrusted input: its owner must be SYSTEM or Administrators, the
 * view must be committed and as big as mapped, and every field is checked by memsensors::Validate
 * and memsensors::ValidateFans. A helper from before the fan reading made a 64-byte section with
 * no fan block: then only those 64 bytes are mapped, and there is no fan speed. */
struct MemorySensorReader
{
    HANDLE mapping = nullptr;
    const uint8_t* view = nullptr;
    size_t view_size = 0;
    uint64_t next_try = 0;
    bool logged_open = false, logged_refused = false;
    std::string fan_kind;   // what the last fan line in the log was about
    int fan_lines = 0;      // ...and how many there were (a bus fought over can't fill the log)

    ~MemorySensorReader() { Close(); }

    void Close()
    {
        if (view)
            UnmapViewOfFile(view);
        if (mapping)
            CloseHandle(mapping);
        view = nullptr;
        view_size = 0;
        mapping = nullptr;
    }

    static bool OwnedByAdministrators(HANDLE h)
    {
        PSID owner = nullptr;
        PSECURITY_DESCRIPTOR sd = nullptr;
        if (GetSecurityInfo(h, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &sd) != ERROR_SUCCESS)
            return false;
        bool ok = owner && IsValidSid(owner)
            && (IsWellKnownSid(owner, WinLocalSystemSid) || IsWellKnownSid(owner, WinBuiltinAdministratorsSid));
        LocalFree(sd);
        return ok;
    }

    bool Open()
    {
        if (view)
            return true;
        uint64_t now = GetTickCount64();
        if (now < next_try)
            return false;
        next_try = now + 10000;
        // In the helper's private namespace, which only SYSTEM can create (see MemorySensors.h)
        mapping = settings::OpenSensorSection(FILE_MAP_READ | READ_CONTROL);
        if (!mapping)
            return false; // the helper isn't running (not installed, or not started yet)
        if (!OwnedByAdministrators(mapping)) {
            if (!std::exchange(logged_refused, true))
                hdrlog::Write("Screen: the memory sensor block isn't owned by SYSTEM or Administrators; not read");
            Close();
            return false;
        }
        // The whole section; an older helper's is only the memory block, which can't be mapped bigger
        view_size = sizeof(memsensors::Section);
        view = static_cast<const uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, view_size));
        if (!view) {
            view_size = sizeof(memsensors::Block);
            view = static_cast<const uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, view_size));
        }
        MEMORY_BASIC_INFORMATION mbi {};
        if (!view || !VirtualQuery(view, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))
            || mbi.RegionSize < view_size) {
            Close();
            return false;
        }
        if (!std::exchange(logged_open, true))
            hdrlog::Write("Screen: reading the memory temperatures%s from the sensor helper",
                          view_size >= sizeof(memsensors::Section) ? " and fan speeds" : "");
        return true;
    }

    /// A consistent copy of the view (the helper makes the sequence odd while it writes); the fan
    /// block stays zero when the view has none. False when the sequence stayed odd.
    bool Copy(memsensors::Section& s)
    {
        for (int attempt = 0; attempt < 4; attempt++) {
            s = {};
            uint32_t before = 0, after = 0;
            memcpy(&before, view + offsetof(memsensors::Block, sequence), 4);
            MemoryBarrier();
            memcpy(&s, view, std::min(view_size, sizeof(s)));
            MemoryBarrier();
            memcpy(&after, view + offsetof(memsensors::Block, sequence), 4);
            if (before == after && !(before & 1))
                return true;
            Sleep(1);
        }
        return false;
    }

    /* Lets go of a helper that has stopped (uninstalled, or ended), so that a new helper's section
     * is found and the old one is not kept alive by this program: when neither its memory time
     * nor its fan time has moved for stale_ms. Also when the sequence stays odd: the task's Stop
     * can end the helper in the middle of a write, and the block will never be whole again. */
    void CloseIfStale(const memsensors::Section& s, uint64_t now)
    {
        auto stale = [now](uint64_t tick) { return tick <= now && now - tick > memsensors::stale_ms; };
        bool fans_there = s.memory.fan_layout == memsensors::fan_layout && s.fans.magic == memsensors::fan_magic;
        if (stale(s.memory.tick) && (!fans_there || stale(s.fans.tick)))
            Close();
    }

    /// The hottest module in degrees C, or -1
    int HottestDegrees()
    {
        if (!Open())
            return -1;
        memsensors::Section s;
        bool whole = Copy(s);
        uint64_t now = GetTickCount64();
        memsensors::Reading r = whole ? memsensors::Validate(s.memory, now) : memsensors::Reading {};
        if (!r.valid) {
            CloseIfStale(s, now);
            return -1;
        }
        return r.HottestDegrees();
    }

    /// Each module's temperature in whole degrees, in slot order, the modules without a reading
    /// left out; none when the block is missing, malformed or stale (as for HottestDegrees)
    std::vector<int> ModuleDegrees()
    {
        std::vector<int> out;
        if (!Open())
            return out;
        memsensors::Section s;
        bool whole = Copy(s);
        uint64_t now = GetTickCount64();
        memsensors::Reading r = whole ? memsensors::Validate(s.memory, now) : memsensors::Reading {};
        if (!r.valid) {
            CloseIfStale(s, now);
            return out;
        }
        for (uint32_t i = 0; i < r.count; i++)
            if (int t = r.tenths[i]; t != memsensors::no_reading)
                out.push_back(t >= 0 ? (t + 5) / 10 : -((-t + 5) / 10));
        return out;
    }

    /* The helper's mainboard reading (fans, fan controls, temperature inputs), copied and judged
     * at most twice a second and logged when it changes kind; `valid` is false when there is none.
     * The values below take it only when it is fresh, and else their `fallback`. */
    memsensors::FanReading fans_now;
    uint64_t fans_at = 0;

    const memsensors::FanReading& Fans()
    {
        uint64_t now = GetTickCount64();
        if (fans_at && now - fans_at < 500)
            return fans_now;
        fans_at = now;
        fans_now = {};
        if (!Open()) {
            LogFans("none", [&] { return std::string("Screen: CPU fan: no sensor helper running"); });
            return fans_now;
        }
        memsensors::Section s;
        bool whole = Copy(s);
        uint64_t judged = GetTickCount64(); // after the copy, as the other readers: a write it waited for is not "from the future"
        if (!whole) {
            CloseIfStale(s, judged);
            return fans_now;
        }
        fans_now = memsensors::ValidateFans(s, judged);
        if (!fans_now.valid)
            CloseIfStale(s, judged);
        LogFans(fans_now);
        return fans_now;
    }

    /* The CPU fan's speed: the helper's, when it is fresh and says something; else `fallback`
     * (the monitoring program's). A CPU fan header that reads 0 while the monitoring program has
     * a speed gives way to it too: the cooler may be wired to another header. `fallback` is a
     * callable, asked only when the helper's speed is not above 0 (as are those below, only when
     * the helper has no value). */
    template <class Fallback> int CpuFanRpm(Fallback fallback)
    {
        int rpm = Fans().CpuRpm();
        if (rpm > 0)
            return rpm;
        int other = fallback();
        if (rpm < 0 || other > 0)
            return other;
        return rpm;
    }

    /// The CPU fan header's and the CPU's second header's (the pump's) control value in percent,
    /// the helper's when known, else `fallback`'s
    template <class Fallback> int CpuFanPercent(Fallback fallback)
    {
        int p = Fans().CpuPercent();
        return p >= 0 ? p : fallback();
    }
    template <class Fallback> int PumpPercent(Fallback fallback)
    {
        int p = Fans().PumpPercent();
        return p >= 0 ? p : fallback();
    }

    /* The case fans: the mainboard's other fan headers, neither the CPU fan's nor the pump's (the
     * CPU's second header), that have a reading and turn. Where several turn, the one whose
     * control value is highest stands for them all (case fans usually share one curve, often one
     * hub on one header; the busiest is what is heard); headers without a known control value
     * count only when none has one. Its control value in percent, -1 when no such header has
     * one; its turns a minute (0 never: a stopped header is not taken), -1 when none turns.
     * -1 both when the helper has no fresh reading: no other program is asked. Only on a board
     * whose CPU fan and pump headers are both known: elsewhere an unnamed header may be the pump
     * (at a steady 100 %, the fastest RPM) or a second cooler fan, not a case fan. */
    static bool CaseFansKnown(const memsensors::FanReading& f) { return f.valid && f.extras && f.cpu < f.count && f.pump < f.count; }
    static int CaseFanIndex(const memsensors::FanReading& f)
    {
        if (!CaseFansKnown(f))
            return -1;
        int best = -1, best_pct = -2;
        for (uint32_t i = 0; i < f.count && i < memsensors::max_fans; i++) {
            if (i == f.cpu || i == f.pump || f.rpm[i] == memsensors::no_rpm || f.rpm[i] == 0)
                continue;
            int p = f.Percent(uint8_t(i));
            if (p > best_pct || (p == best_pct && best >= 0 && f.rpm[i] > f.rpm[best])) {
                best = int(i);
                best_pct = p;
            }
        }
        return best;
    }
    int CaseFanPercent()
    {
        const auto& f = Fans();
        int i = CaseFanIndex(f);
        return i < 0 ? -1 : f.Percent(uint8_t(i));
    }
    int CaseFanRpm()
    {
        const auto& f = Fans();
        int i = CaseFanIndex(f);
        return i < 0 ? -1 : int(f.rpm[i]);
    }

    /// The input the board table names the CPU's, in whole degrees, or -1
    int CpuTemperature() { return Fans().CpuTemperature(); }

    template<typename Line> void LogFans(const std::string& kind, Line line)
    {
        if (kind == fan_kind || fan_lines >= 20)
            return;
        fan_kind = kind;
        fan_lines++;
        hdrlog::Write("%s", line().c_str());
    }

    /// One line when the reading starts, and again whenever it changes kind (another chip, another
    /// state, another header or input taken): every tachometer's speed and control value, which
    /// ones are the CPU fan's and the pump's, every temperature input and which is the CPU's
    void LogFans(const memsensors::FanReading& f)
    {
        char kind[96];
        if (!f.present) {
            LogFans("old", [] {
                return std::string("Screen: CPU fan: the sensor helper publishes no fan speeds (a helper from before the fan "
                                   "reading); from LibreHardwareMonitor / Open Hardware Monitor when one runs");
            });
            return;
        }
        if (!f.valid) {
            LogFans("stale", [] { return std::string("Screen: CPU fan: the sensor helper's fan reading is stale; not used"); });
            return;
        }
        // A bus held by another program for a moment keeps the last speeds: not a change of kind
        memsensors::FanStatus st = f.status == memsensors::FanStatus::BusBusy && f.count ? memsensors::FanStatus::Ok : f.status;
        snprintf(kind, sizeof(kind), "%u:%04x:%04x:%u:%u:%u:%u:%u:%u", unsigned(st), f.chip, f.port, unsigned(f.count), unsigned(f.cpu),
                 unsigned(f.extras), unsigned(f.pump), unsigned(f.temps), unsigned(f.cpu_temp));
        LogFans(kind, [&] {
            std::string line;
            char buf[256];
            if (st == memsensors::FanStatus::Ok) {
                snprintf(buf, sizeof(buf), "Screen: CPU fan from the sensor helper: %s chip %04X at port 0x%04X, %u tachometers:", f.chip >> 8 == 0x86 || f.chip >> 8 == 0x87 ? "ITE" : "Nuvoton",
                         f.chip, f.port, unsigned(f.count));
                line = buf;
                for (uint32_t i = 0; i < f.count; i++) {
                    if (f.rpm[i] == memsensors::no_rpm)
                        snprintf(buf, sizeof(buf), " #%u -", i + 1);
                    else
                        snprintf(buf, sizeof(buf), " #%u %u", i + 1, unsigned(f.rpm[i]));
                    line += buf;
                    if (f.extras) {
                        int p = f.Percent(uint8_t(i));
                        if (p >= 0)
                            snprintf(buf, sizeof(buf), " (%d %%)", p);
                        line += p >= 0 ? buf : " (- %)";
                    }
                }
                line += " RPM; ";
                if (f.cpu < f.count)
                    snprintf(buf, sizeof(buf), "the CPU fan is #%u", unsigned(f.cpu) + 1);
                else
                    snprintf(buf, sizeof(buf), "none is taken as the CPU fan");
                line += buf;
                if (!f.extras) {
                    line += " (a helper without the fan controls and temperatures)";
                    return line;
                }
                if (f.pump < f.count)
                    snprintf(buf, sizeof(buf), ", the pump header #%u", unsigned(f.pump) + 1);
                else
                    snprintf(buf, sizeof(buf), ", no pump header known for this board");
                line += buf;
                if (int c = CaseFanIndex(f); c >= 0)
                    snprintf(buf, sizeof(buf), ", the case fans #%d", c + 1);
                else if (!CaseFansKnown(f))
                    snprintf(buf, sizeof(buf), ", no case fans shown (the CPU fan or pump header not known)");
                else
                    snprintf(buf, sizeof(buf), ", no case fan header turns");
                line += buf;
                line += "; temperatures:";
                for (uint32_t i = 0; i < f.temps; i++) {
                    if (f.temp[i] == memsensors::no_temp)
                        snprintf(buf, sizeof(buf), " #%u -", i + 1);
                    else
                        snprintf(buf, sizeof(buf), " #%u %d", i + 1, int(f.temp[i]));
                    line += buf;
                }
                if (f.cpu_temp < f.temps)
                    snprintf(buf, sizeof(buf), "; the CPU's is #%u", unsigned(f.cpu_temp) + 1);
                else
                    snprintf(buf, sizeof(buf), "; no CPU input known for this board");
                line += buf;
                // What feeds the inputs, as the chip reports it (see Linux's it87 driver, get_temp_type)
                snprintf(buf, sizeof(buf), " (registers 0x51 = %02X, 0x0A = %02X)", unsigned(f.temp_enable), unsigned(f.temp_ifsel));
                line += buf;
                return line;
            }
            const char* why = "unknown";
            switch (f.status) {
            case memsensors::FanStatus::Starting: why = "starting"; break;
            case memsensors::FanStatus::NoPawnIO: why = "PawnIO isn't installed, or its folder isn't administrators-only"; break;
            case memsensors::FanStatus::PawnIORefused: why = "PawnIO wouldn't open"; break;
            case memsensors::FanStatus::NoModule: why = "no LpcIO.bin beside the helper or in OpenRGB's folder (administrators-only)"; break;
            case memsensors::FanStatus::ModuleRefused: why = "PawnIO refused to load LpcIO.bin"; break;
            case memsensors::FanStatus::NoMutex: why = "the ISA bus mutex couldn't be made or opened"; break;
            case memsensors::FanStatus::BusBusy: why = "another program held the ISA bus"; break;
            case memsensors::FanStatus::NoChip: why = "no ITE or Nuvoton chip answered at port 0x2E or 0x4E"; break;
            case memsensors::FanStatus::UnknownChip: why = "the mainboard's sensor chip isn't one this helper reads"; break;
            case memsensors::FanStatus::NoController: why = "the mainboard's sensor chip didn't identify itself, or its monitoring is off"; break;
            default: break;
            }
            snprintf(buf, sizeof(buf), "Screen: CPU fan: no reading from the sensor helper: %s (status %u, chip id %04X, port 0x%04X)", why,
                     unsigned(f.status), f.chip, f.port);
            line = buf;
            if (f.CpuTemperature() >= 0) {
                snprintf(buf, sizeof(buf), "; the CPU's own sensor says %d C", f.CpuTemperature());
                line += buf;
            }
            return line;
        });
    }
};

/// Network throughput over all live adapters, with a minute of history for the graph
struct NetMeter
{
    uint64_t when = 0;
    double down_bps = 0, up_bps = 0;   // bits per second
    uint64_t link_bps = 0;             // fastest link among the adapters counted
    uint64_t total_in = 0, total_out = 0; // bytes the named adapter has carried since Windows started
    std::wstring adapter;              // its hardware name ("Realtek Gaming 2.5GbE"), for display
    uint64_t adapter_luid = 0;         // ...the adapter itself (two of the same model share a name)
    uint64_t adapter_link_bps = 0;     // ...its link, for the name ("2.5GbE")
    bool wifi = false;                 // ...and whether it is a wireless one
    std::vector<float> down_hist, up_hist; // bits per second, newest last (60 entries)
    // Each counted adapter's counters at the previous tick, by its LUID: a rate is the sum of the
    // adapters' own gains, so an adapter that comes up (or back) adds nothing on its first tick
    // rather than its whole counter as one second of traffic
    std::vector<std::pair<uint64_t, std::pair<uint64_t, uint64_t>>> previous;

    void Tick()
    {
        MIB_IF_TABLE2* table = nullptr;
        if (GetIfTable2(&table) != NO_ERROR)
            return;
        uint64_t in = 0, out = 0, link = 0, busiest = 0, busiest_speed = 0;
        bool any = false;
        decltype(previous) seen;
        for (ULONG i = 0; i < table->NumEntries; i++) {
            const MIB_IF_ROW2& r = table->Table[i];
            if (r.OperStatus != IfOperStatusUp || r.Type == IF_TYPE_SOFTWARE_LOOPBACK || r.Type == IF_TYPE_TUNNEL
                || !r.InterfaceAndOperStatusFlags.HardwareInterface)
                continue;
            uint64_t luid = r.InterfaceLuid.Value;
            for (const auto& p : previous)
                if (p.first == luid && r.InOctets >= p.second.first && r.OutOctets >= p.second.second) {
                    in += r.InOctets - p.second.first;
                    out += r.OutOctets - p.second.second;
                }
            seen.push_back({ luid, { r.InOctets, r.OutOctets } });
            // A driver that doesn't know its speed reports NET_IF_LINK_SPEED_UNKNOWN (all ones): 0, unknown, here
            auto known = [](uint64_t bps) { return bps == ~0ULL ? 0ULL : bps; };
            uint64_t speed = std::max(known(r.TransmitLinkSpeed), known(r.ReceiveLinkSpeed));
            link = std::max(link, speed);
            // The tile is named after the adapter that has carried the most (with a cable and
            // Wi-Fi both up, the faster link is not always the one in use)
            uint64_t carried = r.InOctets + r.OutOctets;
            if (!any || carried > busiest || (carried == busiest && speed > busiest_speed)) {
                any = true;
                busiest = carried;
                busiest_speed = speed;
                total_in = r.InOctets, total_out = r.OutOctets;
                wifi = r.Type == IF_TYPE_IEEE80211;
                adapter_luid = luid;
                // the hardware's name, not the user's label for the connection
                adapter = Without(r.Description, { L"(R)", L"(TM)", L" Family Controller", L" Controller" });
                size_t hash = adapter.find(L" #");
                if (hash != std::wstring::npos)
                    adapter.erase(hash);
            }
        }
        FreeMibTable(table);
        previous = std::move(seen);
        adapter_link_bps = busiest_speed;
        uint64_t now = GetTickCount64();
        if (when && now > when) {
            double s = (now - when) / 1000.0;
            down_bps = in * 8.0 / s;
            up_bps = out * 8.0 / s;
            down_hist.push_back(float(down_bps));
            up_hist.push_back(float(up_bps));
            if (down_hist.size() > 60)
                down_hist.erase(down_hist.begin());
            if (up_hist.size() > 60)
                up_hist.erase(up_hist.begin());
        }
        when = now;
        link_bps = link;
    }

    /// "12.3 Mb/s", "870 Kb/s" (bits: Kb/s, Mb/s, Gb/s; bytes are MB/s)
    static std::wstring Rate(double bps)
    {
        wchar_t buf[32];
        if (bps >= 1e9)
            swprintf(buf, 32, L"%.2f Gb/s", bps / 1e9);
        else if (bps >= 1e7)
            swprintf(buf, 32, L"%.0f Mb/s", bps / 1e6);
        else if (bps >= 1e6)
            swprintf(buf, 32, L"%.1f Mb/s", bps / 1e6);
        else
            swprintf(buf, 32, L"%.0f Kb/s", bps / 1e3);
        return buf;
    }

    /// A ring's number and its unit, two digits at most: whole Kb below 100 ("0" to "99"), then
    /// tenths of a Mb up to 9.9, whole Mb to 99, then Gb the same way. Rounded first, then the
    /// form chosen, so 99.6 Kb/s is "0.1" Mb and 9.96 Mb/s is "10" Mb (never "100" or "10.0").
    /// A rate that is no number ("--", no unit) is no reading.
    static std::pair<std::wstring, std::wstring> RingRate(double bps)
    {
        wchar_t buf[32];
        if (!std::isfinite(bps))
            return { L"--", L"" };
        bps = std::max(bps, 0.0);
        if (double kb = std::round(bps / 1e3); kb < 100) {
            swprintf(buf, 32, L"%.0f", kb);
            return { buf, L"Kb" };
        }
        for (int giga = 0; giga < 2; giga++) {
            double v = bps / (giga ? 1e9 : 1e6);
            if (double tenths = std::round(v * 10); tenths < 100) {
                swprintf(buf, 32, L"%.1f", tenths / 10);
                return { buf, giga ? L"Gb" : L"Mb" };
            }
            if (double whole = std::round(v); whole < 100 || giga) {
                swprintf(buf, 32, L"%.0f", std::min(whole, 99.0));
                return { buf, giga ? L"Gb" : L"Mb" };
            }
        }
        return { L"--", L"" };
    }

    /// A rate in bits per second as megabytes per second (10^6 bytes, so 8 Mb/s is 1 MB/s):
    /// "112 MB/s", "12.4 MB/s", "0.87 MB/s", "0 MB/s"
    static std::wstring RateBytes(double bps)
    {
        wchar_t buf[32];
        if (!std::isfinite(bps))
            return L"-- MB/s";
        double mbs = std::max(bps, 0.0) / 8e6;
        if (mbs >= 99.95) // (the bounds where the shorter form would round up to the next)
            swprintf(buf, 32, L"%.0f MB/s", mbs);
        else if (mbs >= 9.995)
            swprintf(buf, 32, L"%.1f MB/s", mbs);
        else if (mbs >= 0.005)
            swprintf(buf, 32, L"%.2f MB/s", mbs);
        else
            swprintf(buf, 32, L"0 MB/s");
        return buf;
    }

    /// "12.4 GB", "850 MB", "1.2 TB" (in units of 1024, as the memory tile counts)
    static std::wstring Bytes(uint64_t bytes)
    {
        wchar_t buf[32];
        double mb = bytes / (1024.0 * 1024), gb = mb / 1024, tb = gb / 1024;
        if (tb >= 1)
            swprintf(buf, 32, L"%.1f TB", tb);
        else if (gb >= 100)
            swprintf(buf, 32, L"%.0f GB", gb);
        else if (gb >= 1)
            swprintf(buf, 32, L"%.1f GB", gb);
        else
            swprintf(buf, 32, L"%.0f MB", mb);
        return buf;
    }

    /* What the tile remembers between starts, for the panel only (never in a file render). No
     * PC knows how fast its internet plan is, so the rings' full mark is learned: per direction
     * the fastest this PC has gone, held for three seconds (one odd sample from a counter can't
     * set it). And the traffic of today, since local midnight, counted from the named adapter's
     * counters: what can't be placed in today (traffic while Lightswitch was closed over
     * midnight, before it started in a Windows session begun on an earlier day, a jump when the
     * adapter changes) is left out, not guessed. */
    static constexpr wchar_t kMemoryKey[] = L"Software\\Lightswitch\\Lighting\\Stats";
    double fastest_down = 0, fastest_up = 0;  // bits per second
    uint64_t today_in = 0, today_out = 0;     // bytes
    DWORD today = 0;                          // the date they belong to, yyyymmdd
    uint64_t base_in = 0, base_out = 0;       // the adapter's counters they were counted up to
    uint64_t base_luid = 0;                   // ...that adapter
    uint64_t boot = 0;                        // ...in the Windows session started then (seconds)
    std::optional<DWORD> boot_id;             // ...and Windows' number for that session
    bool placed = false, unsaved = false;
    uint64_t saved_at = 0;

    struct Stored // the "Today" value
    {
        uint32_t version, day;
        uint64_t in, out, base_in, base_out, boot, luid;
        uint32_t boot_id, has_boot_id;
    };

    static DWORD Day(const SYSTEMTIME& t) { return DWORD(t.wYear * 10000 + t.wMonth * 100 + t.wDay); }

    /// Windows' count of its starts, one higher each time it starts; the clock can't move it
    static std::optional<DWORD> BootId()
    {
        DWORD id = 0, size = sizeof(id);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management\\PrefetchParameters",
                         L"BootId", RRF_RT_REG_DWORD, nullptr, &id, &size)
            != ERROR_SUCCESS)
            return std::nullopt;
        return id;
    }

    /// When Windows started, in seconds since 1601
    static uint64_t BootTime()
    {
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        uint64_t t = (uint64_t(now.dwHighDateTime) << 32 | now.dwLowDateTime) / 10000000;
        return t - GetTickCount64() / 1000;
    }

    static DWORD LocalDay(uint64_t seconds)
    {
        uint64_t ft = seconds * 10000000;
        FILETIME utc = { DWORD(ft), DWORD(ft >> 32) };
        SYSTEMTIME st, local;
        if (!FileTimeToSystemTime(&utc, &st) || !SystemTimeToTzSpecificLocalTime(nullptr, &st, &local))
            return 0;
        return Day(local);
    }

    /// The ring's full mark: the usual plan step at or above the record (10 Mb/s while nothing
    /// faster has been seen), never above the fastest link
    double Ceiling(double fastest) const
    {
        static const double steps[] = { 10, 25, 50, 100, 200, 300, 500, 1000, 2000, 2500, 5000, 10000 };
        double mbps = std::max(fastest / 1e6, 10.0), full = mbps;
        for (double s : steps)
            if (s >= mbps) {
                full = s;
                break;
            }
        full *= 1e6;
        if (link_bps)
            full = std::min(full, double(link_bps));
        return std::max(full, 1e5);
    }

    void SaveFastest()
    {
        DWORD down = DWORD(std::min(fastest_down / 1e3, 4e9)), up = DWORD(std::min(fastest_up / 1e3, 4e9));
        RegSetKeyValueW(settings::UserHive(), kMemoryKey, L"FastestDownKbps", REG_DWORD, &down, sizeof(down));
        RegSetKeyValueW(settings::UserHive(), kMemoryKey, L"FastestUpKbps", REG_DWORD, &up, sizeof(up));
    }

    void SaveToday()
    {
        if (!placed || !unsaved)
            return;
        Stored s = { 2, today, today_in, today_out, base_in, base_out, boot, base_luid, boot_id.value_or(0), boot_id ? 1u : 0u };
        RegSetKeyValueW(settings::UserHive(), kMemoryKey, L"Today", REG_BINARY, &s, sizeof(s));
        unsaved = false;
        saved_at = GetTickCount64();
    }

    /// After a Tick, on the panel: today's totals and the records move on, and are kept
    void Remember()
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        DWORD day = Day(st);
        uint64_t started = BootTime();
        if (!placed) {
            placed = true;
            DWORD kbps = 0, size = sizeof(kbps);
            if (RegGetValueW(settings::UserHive(), kMemoryKey, L"FastestDownKbps", RRF_RT_REG_DWORD, nullptr, &kbps, &size) == ERROR_SUCCESS)
                fastest_down = kbps * 1e3;
            size = sizeof(kbps);
            if (RegGetValueW(settings::UserHive(), kMemoryKey, L"FastestUpKbps", RRF_RT_REG_DWORD, nullptr, &kbps, &size) == ERROR_SUCCESS)
                fastest_up = kbps * 1e3;
            Stored s {};
            size = sizeof(s);
            if (RegGetValueW(settings::UserHive(), kMemoryKey, L"Today", RRF_RT_REG_BINARY, nullptr, &s, &size) != ERROR_SUCCESS
                || size != sizeof(s) || s.version != 2)
                s = {};
            boot_id = BootId();
            // A date earlier than the stored one (the clock set back) keeps counting under the
            // stored date
            bool same_day = s.day && s.day >= day;
            today = same_day ? s.day : day;
            if (same_day)
                today_in = s.in, today_out = s.out;
            // The same Windows session by Windows' own start count; without it, by the start
            // time (the clock and the tick count are read a moment apart: a start time a little
            // off is the same start)
            bool ids = boot_id && s.has_boot_id;
            bool same_windows = ids ? s.boot_id == *boot_id : s.boot && (s.boot > started ? s.boot - started : started - s.boot) < 120;
            if (same_windows && s.luid == adapter_luid && total_in >= s.base_in && total_out >= s.base_out) {
                // Lightswitch started again in the same Windows session: what the counters
                // gained meanwhile, if it was all today
                if (same_day)
                    today_in += total_in - s.base_in, today_out += total_out - s.base_out;
            } else if (ids && !same_windows && LocalDay(started) == day) {
                // Windows certainly started again, and today: all its counters hold is today's.
                // In every doubtful case nothing is added.
                today_in += total_in, today_out += total_out;
            }
            base_in = total_in, base_out = total_out, base_luid = adapter_luid, boot = started;
            unsaved = true;
            SaveToday();
        } else if (day > today) {
            // Midnight: today begins at zero (the second that straddles it is left out)
            today = day, today_in = today_out = 0;
            base_in = total_in, base_out = total_out, base_luid = adapter_luid, boot = started;
            unsaved = true;
        } else {
            if (adapter_luid == base_luid && total_in >= base_in && total_out >= base_out) {
                unsaved |= total_in != base_in || total_out != base_out;
                today_in += total_in - base_in, today_out += total_out - base_out;
            } else {
                unsaved = true; // another adapter, or its counters started again: a new baseline
            }
            base_in = total_in, base_out = total_out, base_luid = adapter_luid, boot = started;
        }
        if (unsaved && GetTickCount64() - saved_at >= 60000)
            SaveToday();
        // A record: three seconds in a row, none of them faster than the link can carry
        auto held = [&](const std::vector<float>& h) {
            if (h.size() < 3)
                return 0.0;
            double sum = 0;
            for (size_t i = h.size() - 3; i < h.size(); i++) {
                if (link_bps && h[i] > link_bps * 1.05)
                    return 0.0;
                sum += h[i];
            }
            return sum / 3;
        };
        double down = held(down_hist), up = held(up_hist);
        if (down > fastest_down || up > fastest_up) {
            fastest_down = std::max(fastest_down, down);
            fastest_up = std::max(fastest_up, up);
            SaveFastest();
        }
    }
};


std::wstring CpuName()
{
    wchar_t name[128] = {};
    DWORD size = sizeof(name) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString",
                     RRF_RT_REG_SZ, nullptr, name, &size)
        != ERROR_SUCCESS)
        return L"";
    return TidyCpuName(name);
}

} // namespace

bool MainGpuIds(unsigned& vendor, unsigned& device)
{
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))))
        return false;
    DXGI_ADAPTER_DESC1 desc {};
    IDXGIAdapter3* adapter = PickMainGpu(factory, desc);
    factory->Release();
    if (!adapter)
        return false;
    adapter->Release();
    vendor = desc.VendorId;
    device = desc.DeviceId;
    return true;
}

const wchar_t* RotationName(Rotation r)
{
    switch (r) {
    case Rotation::Right: return T(L"Horizontal, turned right"); // lang: how the small USB screen is mounted; max 38
    case Rotation::Left: return T(L"Horizontal, turned left"); // lang: how the small USB screen is mounted; max 38
    case Rotation::Upright: return T(L"Vertical"); // lang: how the small USB screen is mounted; max 38
    case Rotation::UpsideDown: return T(L"Vertical, upside down"); // lang: how the small USB screen is mounted; max 38
    }
    return L"";
}

const wchar_t* ModeName(Mode m)
{
    switch (m) {
    case Mode::Off: return L"Off (blank screen)";
    case Mode::Picture: return L"Picture or GIF";
    case Mode::Stats: return L"System stats";
    }
    return L"";
}

const wchar_t* StatsTileName(StatsTile t)
{
    switch (t) {
    case StatsTile::Clock: return T(L"Clock and date"); // lang: a part of the stats page
    case StatsTile::Cpu: return T(L"CPU");
    case StatsTile::Gpu: return T(L"Graphics card");
    case StatsTile::Memory: return T(L"Memory");
    case StatsTile::Network: return T(L"Network"); // lang: a part of the stats page: how much is sent and received
    case StatsTile::Count: break;
    }
    return L"";
}

static const wchar_t* const stats_tile_ids[] = { L"clock", L"cpu", L"gpu", L"ram", L"net" };

std::wstring StatsOptions::EncodeTiles() const
{
    std::wstring s;
    for (StatsTile t : tiles) {
        if (int(t) < 0 || t >= StatsTile::Count)
            continue;
        if (!s.empty())
            s += L',';
        s += stats_tile_ids[int(t)];
    }
    return s;
}

std::vector<StatsTile> StatsOptions::DecodeTiles(const std::wstring& text)
{
    std::vector<StatsTile> out;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find(L',', pos);
        if (end == std::wstring::npos)
            end = text.size();
        std::wstring id = text.substr(pos, end - pos);
        for (int i = 0; i < int(StatsTile::Count); i++)
            if (id == stats_tile_ids[i] && std::find(out.begin(), out.end(), StatsTile(i)) == out.end())
                out.push_back(StatsTile(i));
        pos = end + 1;
    }
    return out.empty() ? StatsOptions().tiles : out;
}

struct Panel::Impl
{
    lianli::Manager* lcd;           // null when rendering to a file only
    mutable std::mutex mutex;
    std::condition_variable cond;
    bool quit = false;
    std::atomic<bool> stopping { false }; ///< `quit` without the lock: a long picture preparation ends early
    bool changed = true;
    bool at_once = false;   ///< the settings changed: the next picture goes to the panel without waiting (panel thread)
    Settings settings;
    /// What the screen shows, for the Screen tab: kept in English and put into the language in use
    /// when it is asked for
    struct Shows
    {
        const wchar_t* text = TLater(L"Off"); ///< %1: `name`; of an animation %1 is its frames, %2 `name`
        std::wstring name = {};
        size_t frames = 0;               ///< more than one: an animation
        bool reason = false;             ///< `name` is a text of ours: why there is no picture
        std::wstring Text() const
        {
            if (frames > 1)
                return lang::Fill(lang::Counted(text, static_cast<long long>(frames)).c_str(), { std::to_wstring(frames), name });
            return lang::Fill(T(text), { reason ? std::wstring(T(name.c_str())) : name });
        }
    } status;
    std::thread thread;

    // Worker
    Graphics gfx;
    std::vector<Frame> frames;
    size_t frame_index = 0;
    Canvas background;              // the chosen part of the background picture, at content size
    std::wstring background_key;    // path + crop + rotation it was made for
    CpuMeter cpu;
    AfterburnerReader afterburner;
    CpuClockMeter cpu_clock;
    StandbyMeter standby;           // the memory tile's cached part
    CpuTemperatureSource cpu_temp_source;
    std::shared_ptr<RamInfo> ram = std::make_shared<RamInfo>();
    /* The memory modules' name and speed (one WMI query, on a thread of its own) and their
     * temperatures (from the sensor helper) start with the first stats page drawn for a screen
     * that is there; never for a picture, a blank screen or a PC without the screen. */
    bool ram_queried = false;
    MemorySensorReader memory_sensors;
    bool hardware = false;          // may talk to devices (false: rendering to a file only)
    NetMeter net;
    std::wstring cpu_name = CpuName();
    GenericGpuMeter generic_gpu;    // for GPUs without NVAPI
    sensors::External external;     // LibreHardwareMonitor / OHM, for temperatures nothing else gives
    bool stats_logged = false;
    bool stats_failed_logged = false;
    // Where each network ring's number and fraction were last placed by their ink (download,
    // upload; see `ring_rate`): the same reading in the same ring keeps that place
    struct RingPlace
    {
        std::wstring text, unit;
        float color[3] = {}, cx = 0, cy = 0, inner = 0, base = 0, digits_px = 0, small_px = 0;
        float sx = 0, squeeze = 1; // the place
        bool operator==(const RingPlace& o) const
        {
            return text == o.text && unit == o.unit && std::equal(color, color + 3, o.color) && cx == o.cx && cy == o.cy && inner == o.inner
                && base == o.base && digits_px == o.digits_px && small_px == o.small_px;
        }
    };
    std::optional<RingPlace> ring_places[2];
    float net_scale = 1e5f; // the traffic graph's full scale: follows the peak up at once, down slowly
    // Load of the last minute in percent, one sample a second, newest last (the graph at the
    // foot of the CPU, GPU and RAM tiles; the memory's is how much of it is in use)
    std::vector<float> cpu_hist, gpu_hist, ram_hist;
    uint64_t hist_tick = 0;
    bool demo_history = false;      // rendering to a file: a made-up minute that ends at the real reading
    bool graphics_logged = false;
    std::wstring dump_path;
    Com<IDWriteTextFormat> fmt_time, fmt_date, fmt_label, fmt_value, fmt_caption, fmt_line, fmt_small, fmt_label_left, fmt_name_right, fmt_tiny_right;

    explicit Impl(lianli::Manager* l, bool run = true) : lcd(l), hardware(l != nullptr)
    {
        // Debugging: LIGHTSWITCH_SCREEN_DUMP=<file> keeps a copy of the latest frame there (this
        // program runs as the user, so the user's variable can only name the user's own files)
        wchar_t dump[1024] = {};
        DWORD dump_len = GetEnvironmentVariableW(L"LIGHTSWITCH_SCREEN_DUMP", dump, 1024);
        if (dump_len > 0 && dump_len < 1024)
            dump_path = dump;
        if (run)
            thread = std::thread([this] { Run(); });
    }

    ~Impl()
    {
        {
            std::lock_guard lock(mutex);
            quit = true;
            stopping = true;
        }
        cond.notify_all();
        if (thread.joinable())
            thread.join();
    }

    void SetStatus(Shows s)
    {
        std::lock_guard lock(mutex);
        status = std::move(s);
    }

    void Run()
    {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch screen panel");
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        hdrlog::Write("Screen: panel thread running");
        std::unique_lock lock(mutex);
        while (!quit) {
            Settings s = settings;
            bool reload = std::exchange(changed, false);
            lock.unlock();
            unsigned wait_ms = 60000;
            if (!gfx.Init()) {
                SetStatus({ TLater(L"Graphics unavailable") }); // lang: nothing can be drawn for the small USB screen
                if (!graphics_logged)
                    hdrlog::Write("Screen: Direct2D/WIC/DirectWrite unavailable; nothing can be drawn");
                graphics_logged = true;
            } else {
                if (reload) {
                    at_once = true;
                    if (s.mode != Mode::Stats)
                        net.SaveToday(); // the stats page is left: today's count stops here for now

                    try {
                        Reload(s);
                    } catch (const std::exception&) {
                        frames.clear();
                        background = Canvas();
                        SetStatus({ TLater(L"Picture: not enough memory") });
                        hdrlog::Write("Screen: out of memory preparing the picture");
                    }
                }
                if (s.mode == Mode::Picture && !frames.empty()) {
                    if (lcd)
                        lcd->SetScreenPicture(frames[frame_index].jpeg, std::exchange(at_once, false));
                    if (frames.size() > 1) {
                        wait_ms = std::max(40u, frames[frame_index].delay_ms);
                        frame_index = (frame_index + 1) % frames.size();
                    }
                } else if (s.mode == Mode::Stats) {
                    if (!stats_logged && !stats_failed_logged)
                        hdrlog::Write("Screen: rendering the first stats page");
                    std::shared_ptr<const std::vector<uint8_t>> jpeg;
                    try {
                        jpeg = RenderStats(s.rotation, s.stats);
                    } catch (const std::exception&) {
                        jpeg = nullptr; // out of memory: logged once below
                    }
                    if (!jpeg && !stats_failed_logged) {
                        stats_failed_logged = true;
                        hdrlog::Write("Screen: the stats page couldn't be rendered");
                    }
                    if (jpeg) {
                        if (!stats_logged) {
                            stats_logged = true;
                            hdrlog::Write("Screen: stats page is %zu bytes of JPEG", jpeg->size());
                        }
                        if (!dump_path.empty()) {
                            // Debugging: LIGHTSWITCH_SCREEN_DUMP=<file> keeps a copy of the latest frame there
                            if (FILE* f = _wfopen(dump_path.c_str(), L"wb")) {
                                fwrite(jpeg->data(), 1, jpeg->size(), f);
                                fclose(f);
                            }
                        }
                        if (lcd)
                            lcd->SetScreenPicture(std::move(jpeg), std::exchange(at_once, false));
                    }
                    wait_ms = 1000;
                }
            }
            lock.lock();
            cond.wait_for(lock, std::chrono::milliseconds(wait_ms), [this] { return quit || changed; });
        }
        lock.unlock();
        net.SaveToday(); // (only once the panel has counted: never from a file render)
        frames.clear();
        for (auto* f : { &fmt_time, &fmt_date, &fmt_label, &fmt_value, &fmt_caption, &fmt_line, &fmt_small, &fmt_label_left, &fmt_name_right, &fmt_tiny_right })
            { if (*f) (*f)->Release(); *f = nullptr; }
        gfx.wic.Reset(), gfx.d2d.Reset(), gfx.dwrite.Reset();
        external.Close(); // its WMI connection belongs to this thread's apartment, which ends here
        CoUninitialize();
    }

    static void ContentSize(Rotation r, UINT& w, UINT& h)
    {
        bool horizontal = r == Rotation::Right || r == Rotation::Left;
        w = horizontal ? panel_h : panel_w;
        h = horizontal ? panel_w : panel_h;
    }

    void Reload(const Settings& s)
    {
        frames.clear();
        frame_index = 0;
        // File names only in the log: full paths carry the user's name
        auto file_name = [](const std::wstring& p) { return p.substr(p.find_last_of(L"\\/") + 1); };
        hdrlog::Write("Screen: mode %d, rotation %d, picture \"%ls\", background \"%ls\"", int(s.mode), int(s.rotation),
                      file_name(s.picture).c_str(), file_name(s.background).c_str());
        if (s.mode == Mode::Off) {
            // The panel keeps showing whatever it was last sent, so "off" is a black frame
            if (lcd) {
                UINT cw, ch;
                ContentSize(s.rotation, cw, ch);
                Canvas black(cw, ch, opaque_black);
                if (auto jpeg = gfx.EncodeJpeg(Graphics::ToPanel(black, s.rotation), 0.5f))
                    lcd->SetScreenPicture(std::move(jpeg), std::exchange(at_once, false));
            }
            SetStatus({ TLater(L"Off") });
            return;
        }
        if (s.mode == Mode::Stats) {
            LoadBackground(s);
            SetStatus({ background.w ? TLater(L"Stats on a picture") : TLater(L"Stats") }); // lang: what the small USB screen shows; max 28
            return;
        }
        if (s.picture.empty()) {
            SetStatus({ TLater(L"Picture: no file chosen") }); // lang: max 28
            return;
        }
        std::vector<Canvas> decoded;
        std::vector<unsigned> delays;
        std::wstring error;
        auto t0 = std::chrono::steady_clock::now();
        if (!gfx.Decode(s.picture, decoded, delays, error, max_frames, &stopping)) {
            // lang: %1: why the picture isn't shown: "file not found"
            SetStatus({ TLater(L"Picture: %1"), error, 0, true });
            hdrlog::Write("Screen: %ls: %ls", s.picture.substr(s.picture.find_last_of(L"\\/") + 1).c_str(), error.c_str());
            return;
        }
        UINT cw, ch;
        ContentSize(s.rotation, cw, ch);
        for (size_t i = 0; i < decoded.size(); i++) {
            if (stopping) {
                frames.clear(); // the panel is closing: nothing more is shown
                return;
            }
            Canvas fitted;
            if (!gfx.Fit(decoded[i], cw, ch, fitted))
                continue;
            auto jpeg = gfx.EncodeJpeg(Graphics::ToPanel(fitted, s.rotation), 0.82f);
            if (!jpeg)
                continue;
            frames.push_back({ std::move(jpeg), delays[i] });
        }
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        std::wstring name = s.picture.substr(s.picture.find_last_of(L"\\/") + 1);
        if (frames.empty()) {
            // lang: %1: a file's name
            SetStatus({ TLater(L"Picture: %1 couldn't be converted"), name });
            return;
        }
        size_t bytes = 0;
        for (const auto& f : frames)
            bytes += f.jpeg->size();
        hdrlog::Write("Screen: %ls: %zu of %zu frames, %u x %u, %zu KB of JPEG, prepared in %lld ms", name.c_str(), frames.size(),
                      decoded.size(), decoded[0].w, decoded[0].h, bytes / 1024, static_cast<long long>(ms));
        // lang: %1: the pictures of an animation; %2: a file's name
        SetStatus(frames.size() > 1 ? Shows { TLater(L"Picture: %2 (%1 frame)|Picture: %2 (%1 frames)"), name, frames.size() }
                                    : Shows { TLater(L"Picture: %1"), name });
    }

    /// The background picture's chosen part, scaled to the content size (once per setting)
    void LoadBackground(const Settings& s)
    {
        std::wstring key = s.background + L"|" + std::to_wstring(s.background_crop.x) + L"," + std::to_wstring(s.background_crop.y) + L","
            + std::to_wstring(s.background_crop.w) + L"," + std::to_wstring(s.background_crop.h) + L"|" + std::to_wstring(int(s.rotation));
        if (key == background_key)
            return;
        background_key.clear(); // (kept only once it is read: its drive may not have been ready yet)
        background = Canvas();
        if (s.background.empty()) {
            background_key = key;
            return;
        }
        std::vector<Canvas> decoded;
        std::vector<unsigned> delays;
        std::wstring error;
        if (!gfx.Decode(s.background, decoded, delays, error, 1, &stopping) || decoded.empty()) {
            hdrlog::Write("Screen: background %ls: %ls", s.background.substr(s.background.find_last_of(L"\\/") + 1).c_str(), error.c_str());
            return;
        }
        background_key = key;
        const Canvas& img = decoded[0];
        UINT cw, ch;
        ContentSize(s.rotation, cw, ch);
        Crop c = s.background_crop;
        // (Checked when read from the registry; again here, since a bad crop scales by anything)
        if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.w) || !std::isfinite(c.h) || c.w < 1 || c.h < 1
            || std::fabs(c.x) > 65536 || std::fabs(c.y) > 65536 || c.w > 65536 || c.h > 65536)
            c = {};
        if (c.w <= 0 || c.h <= 0) {
            // Whole picture, cropped to the screen's shape around its centre
            double aspect = double(cw) / ch;
            if (img.w / double(img.h) > aspect)
                c.h = img.h, c.w = img.h * aspect, c.x = (img.w - c.w) / 2, c.y = 0;
            else
                c.w = img.w, c.h = img.w / aspect, c.x = 0, c.y = (img.h - c.h) / 2;
        }
        double scale = cw / c.w;
        // The part of the crop inside the picture, scaled and placed; the rest stays black
        double ix0 = std::max(0.0, c.x), iy0 = std::max(0.0, c.y);
        double ix1 = std::min(double(img.w), c.x + c.w), iy1 = std::min(double(img.h), c.y + c.h);
        background = Canvas(cw, ch, opaque_black);
        if (ix1 <= ix0 || iy1 <= iy0)
            return;
        Com<IWICBitmap> bitmap;
        if (FAILED(gfx.wic->CreateBitmapFromMemory(img.w, img.h, GUID_WICPixelFormat32bppPBGRA, img.w * 4, UINT(img.px.size()),
                                                   const_cast<BYTE*>(img.px.data()), &bitmap)))
            return;
        Com<IWICBitmapClipper> clipper;
        WICRect rect = { int(ix0), int(iy0), std::max(1, int(ix1 - ix0)), std::max(1, int(iy1 - iy0)) };
        if (FAILED(gfx.wic->CreateBitmapClipper(&clipper)) || FAILED(clipper->Initialize(bitmap.p, &rect)))
            return;
        // At most four times the screen each way: more can't show and only costs memory
        double fw = std::clamp(rect.Width * scale, 1.0, 4.0 * cw), fh = std::clamp(rect.Height * scale, 1.0, 4.0 * ch);
        UINT sw = UINT(std::lround(fw)), sh = UINT(std::lround(fh));
        Com<IWICBitmapScaler> scaler;
        if (FAILED(gfx.wic->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(clipper.p, sw, sh, WICBitmapInterpolationModeFant)))
            return;
        Canvas scaled(sw, sh);
        if (FAILED(scaler->CopyPixels(nullptr, sw * 4, UINT(scaled.px.size()), scaled.px.data())))
            return;
        Over(background, scaled, int(std::lround((ix0 - c.x) * scale)), int(std::lround((iy0 - c.y) * scale)));
        hdrlog::Write("Screen: background %ls, %u x %u, showing %.0f,%.0f %.0fx%.0f",
                      s.background.substr(s.background.find_last_of(L"\\/") + 1).c_str(), img.w, img.h, c.x, c.y, c.w, c.h);
    }

    bool Formats()
    {
        if (fmt_time)
            return true;
        auto make = [&](Com<IDWriteTextFormat>& f, float size, DWRITE_FONT_WEIGHT weight) {
            return SUCCEEDED(gfx.dwrite->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                                           DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &f));
        };
        bool ok = make(fmt_time, 150.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) && make(fmt_date, 42.f, DWRITE_FONT_WEIGHT_NORMAL)
            && make(fmt_label, 24.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) && make(fmt_value, 72.f, DWRITE_FONT_WEIGHT_SEMI_BOLD)
            && make(fmt_caption, 20.f, DWRITE_FONT_WEIGHT_NORMAL) && make(fmt_line, 28.f, DWRITE_FONT_WEIGHT_NORMAL)
            && make(fmt_small, 22.f, DWRITE_FONT_WEIGHT_NORMAL) && make(fmt_label_left, 30.f, DWRITE_FONT_WEIGHT_SEMI_BOLD)
            && make(fmt_name_right, 24.f, DWRITE_FONT_WEIGHT_NORMAL) && make(fmt_tiny_right, 18.f, DWRITE_FONT_WEIGHT_NORMAL);
        if (ok) {
            for (auto* f : { &fmt_time, &fmt_date, &fmt_label, &fmt_value, &fmt_caption, &fmt_line, &fmt_small, &fmt_label_left,
                             &fmt_name_right, &fmt_tiny_right }) {
                (*f)->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                (*f)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                (*f)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP); // one line: text shrinks instead of wrapping
            }
            fmt_label_left->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            fmt_name_right->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            fmt_tiny_right->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        return ok;
    }

    /// Draw a filled curve of up to 60 samples (newest right) scaled to `peak`
    /// A smoothed, filled curve growing from one edge of its box: upward from the bottom, or
    /// hanging down from the top
    void Area(ID2D1RenderTarget* rt, const std::vector<float>& hist, float peak, D2D1_RECT_F box, D2D1_COLOR_F color, bool downward,
              float alpha_far = 0.55f, float alpha_base = 0.06f, float alpha_line = 1.f, float line_width = 2.f)
    {
        if (hist.size() < 2)
            return;
        size_t n = hist.size();
        std::vector<float> v(n); // three-sample average: the raw per-second values are too spiky to read
        for (size_t i = 0; i < n; i++)
            v[i] = (hist[i ? i - 1 : 0] + hist[i] + hist[i + 1 < n ? i + 1 : n - 1]) / 3.f;
        float step = (box.right - box.left) / 59.f, span = box.bottom - box.top, base = downward ? box.top : box.bottom;
        auto at = [&](size_t i) {
            float x = box.right - step * float(n - 1 - i);
            float f = std::min(1.f, v[i] / peak);
            return D2D1::Point2F(x, downward ? base + span * f : base - span * f);
        };
        auto mid = [](D2D1_POINT_2F a, D2D1_POINT_2F b) { return D2D1::Point2F((a.x + b.x) / 2, (a.y + b.y) / 2); };
        // The curve runs through the midpoints between samples, each sample steering it
        auto trace = [&](ID2D1GeometrySink* sink) {
            for (size_t i = 1; i + 1 < n; i++)
                sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(at(i), mid(at(i), at(i + 1))));
            sink->AddLine(at(n - 1));
        };
        Com<ID2D1PathGeometry> fill, line;
        Com<ID2D1GeometrySink> sink;
        if (FAILED(gfx.d2d->CreatePathGeometry(&fill)) || FAILED(fill->Open(&sink)))
            return;
        sink->BeginFigure(D2D1::Point2F(at(0).x, base), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(at(0));
        trace(sink.p);
        sink->AddLine(D2D1::Point2F(at(n - 1).x, base));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        sink.Reset();
        if (FAILED(gfx.d2d->CreatePathGeometry(&line)) || FAILED(line->Open(&sink)))
            return;
        sink->BeginFigure(at(0), D2D1_FIGURE_BEGIN_HOLLOW);
        trace(sink.p);
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->Close();
        // Fade from the box's far edge to the base line
        Com<ID2D1GradientStopCollection> stops;
        D2D1_COLOR_F strong = color, faint = color;
        strong.a = alpha_far;
        faint.a = alpha_base;
        D2D1_GRADIENT_STOP gs[2] = { { 0.f, strong }, { 1.f, faint } };
        Com<ID2D1LinearGradientBrush> gradient;
        if (SUCCEEDED(rt->CreateGradientStopCollection(gs, 2, &stops))) {
            D2D1_POINT_2F from = D2D1::Point2F(box.left, downward ? box.bottom : box.top), to = D2D1::Point2F(box.left, base);
            rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(from, to), stops.p, &gradient);
        }
        Com<ID2D1SolidColorBrush> brush;
        D2D1_COLOR_F line_color = color;
        line_color.a = alpha_line;
        rt->CreateSolidColorBrush(line_color, &brush);
        rt->FillGeometry(fill.p, gradient ? static_cast<ID2D1Brush*>(gradient.p) : brush.p);
        rt->DrawGeometry(line.p, brush.p, line_width);
    }

    void Curve(ID2D1RenderTarget* rt, const std::vector<float>& hist, float peak, D2D1_RECT_F area, D2D1_COLOR_F color,
               bool fill)
    {
        if (hist.size() < 2)
            return;
        Com<ID2D1PathGeometry> path;
        Com<ID2D1GeometrySink> sink;
        if (FAILED(gfx.d2d->CreatePathGeometry(&path)) || FAILED(path->Open(&sink)))
            return;
        float step = (area.right - area.left) / 59.f;
        size_t n = hist.size();
        auto at = [&](size_t i) {
            float x = area.right - step * float(n - 1 - i);
            float y = area.bottom - (area.bottom - area.top) * std::min(1.f, hist[i] / peak);
            return D2D1::Point2F(x, y);
        };
        sink->BeginFigure(fill ? D2D1::Point2F(at(0).x, area.bottom) : at(0), fill ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
        for (size_t i = fill ? 0 : 1; i < n; i++)
            sink->AddLine(at(i));
        if (fill)
            sink->AddLine(D2D1::Point2F(area.right, area.bottom));
        sink->EndFigure(fill ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
        sink->Close();
        Com<ID2D1SolidColorBrush> brush;
        if (fill) {
            D2D1_COLOR_F faint = color;
            faint.a = 0.28f;
            rt->CreateSolidColorBrush(faint, &brush);
            rt->FillGeometry(path.p, brush.p);
            brush.Reset();
        }
        rt->CreateSolidColorBrush(color, &brush);
        rt->DrawGeometry(path.p, brush.p, fill ? 2.5f : 3.f);
    }

    std::shared_ptr<const std::vector<uint8_t>> RenderStats(Rotation rotation, const StatsOptions& options)
    {
        // The first page's steps go to the log: a hang or failure then shows where
        auto step = [&](const char* what, HRESULT hr = S_OK) {
            if (!stats_logged && !stats_failed_logged)
                hdrlog::Write("Screen: first stats page: %s (0x%08lx)", what, static_cast<unsigned long>(hr));
        };
        if (!Formats()) {
            step("text formats couldn't be made");
            return nullptr;
        }
        UINT cw, ch;
        ContentSize(rotation, cw, ch);
        Com<IWICBitmap> bitmap;
        HRESULT hr = gfx.wic->CreateBitmap(cw, ch, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap);
        if (FAILED(hr)) {
            step("drawing bitmap couldn't be made", hr);
            return nullptr;
        }
        Com<ID2D1RenderTarget> rt;
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        hr = gfx.d2d->CreateWicBitmapRenderTarget(bitmap.p, &props, &rt);
        if (FAILED(hr)) {
            step("Direct2D render target couldn't be made", hr);
            return nullptr;
        }
        step("surface ready; reading the sensors");

        // ---- Readings
        cpu.Tick();
        // A gap (the page was off for a while) starts the traffic's minute anew as well, from a new
        // count: one sample averaged over the gap is no rate. (A file render draws a made-up minute
        // of traffic instead, the same on every PC.)
        if (!demo_history && GetTickCount64() - hist_tick > 5000) {
            net.down_hist.clear();
            net.up_hist.clear();
            net.down_bps = net.up_bps = 0;
            net.when = 0;
            net_scale = 1e5f;
        }
        if (!demo_history)
            net.Tick();
        if (hardware)
            net.Remember();
        MEMORYSTATUSEX mem = { sizeof(mem) };
        GlobalMemoryStatusEx(&mem);
        double ram_used_gb = double(mem.ullTotalPhys - mem.ullAvailPhys) / (1024.0 * 1024 * 1024);
        double ram_total_gb = double(mem.ullTotalPhys) / (1024.0 * 1024 * 1024);
        int ram_pct = int(std::lround(100.0 * ram_used_gb / std::max(ram_total_gb, 0.1)));
        // Of what is not in use, the part that holds cached data (shown paler after the bar's fill)
        double standby_bytes = standby.Bytes();
        int ram_cached_pct = standby_bytes < 0 || !mem.ullTotalPhys
            ? -1
            : std::clamp(int(std::lround(100.0 * standby_bytes / double(mem.ullTotalPhys))), 0, 100 - std::clamp(ram_pct, 0, 100));
        nvddc::GpuStats gpu;
        if (!nvddc::GetGpuStats(gpu)) {
            generic_gpu.Read(gpu);     // any vendor: name, memory, load
            // Radeon: temperature, clocks, load; of the card named, and not when that is another
            // vendor's (a Radeon iGPU's readings would show as that card's)
            if (!generic_gpu.adapter || generic_gpu.vendor == 0x1002)
                amdgpu::GetGpuStats(gpu, generic_gpu.device);
        }
        // The CPU's: the sensor helper's (this program's own source) when fresh, else Afterburner,
        // else a monitoring program
        int cpu_temp = cpu_temp_source.Pick(
            hardware ? memory_sensors.CpuTemperature() : -1, [&] { return afterburner.CpuTemperature(); },
            [&] { return external.CpuTemperature(); }, [&] { return external.Source(); });
        if (gpu.temperature < 0)
            gpu.temperature = external.GpuTemperature();
        // Fans: the card's from its driver, else from Afterburner or a monitoring program. The
        // CPU's sits on the mainboard's Super I/O chip: read by the sensor helper when it is on
        // and has a fresh reading, else by a monitoring program.
        if (gpu.fan_rpm < 0)
            gpu.fan_rpm = afterburner.GpuFanRpm();
        if (gpu.fan_rpm < 0)
            gpu.fan_rpm = external.GpuFanRpm();
        int cpu_fan = hardware ? memory_sensors.CpuFanRpm([&] { return external.CpuFanRpm(); }) : external.CpuFanRpm(); // the helper reads the chip
        // Fan speeds as a share of full speed, in percent (-1: not known); filled by the sensor code
        int cpu_fan_pct = hardware ? memory_sensors.CpuFanPercent([&] { return external.CpuFanPercent(); }) : external.CpuFanPercent(),
            cpu_pump_pct = hardware ? memory_sensors.PumpPercent([&] { return external.CpuPumpPercent(); }) : external.CpuPumpPercent(),
            gpu_fan_pct = gpu.fan_percent >= 0 ? gpu.fan_percent
                : afterburner.GpuFanPercent() >= 0 ? afterburner.GpuFanPercent() : external.GpuFanPercent();
        // The case fans (the mainboard's other headers), from the sensor helper only; -1: none
        int case_fan_pct = hardware ? memory_sensors.CaseFanPercent() : -1;
        int case_fan_rpm = hardware ? memory_sensors.CaseFanRpm() : -1;
        if (demo_history) {
            auto made_up = [](std::vector<float>& h, int now, float bump, float where, float width) {
                h.clear();
                for (int i = 0; i < 60 && now >= 0; i++) {
                    float t = i / 59.f;
                    float v = float(now) + bump * std::exp(-std::pow((t - where) / width, 2.f)) + 1.5f * std::sin(i * 1.3f) * std::sin(i * 0.41f);
                    h.push_back(i == 59 ? float(now) : std::clamp(v, 0.f, 100.f));
                }
            };
            made_up(cpu_hist, cpu.percent, 55.f, 0.45f, 0.10f);
            made_up(gpu_hist, gpu.utilization, 70.f, 0.55f, 0.16f);
            made_up(ram_hist, ram_pct, 5.f, 0.3f, 0.2f);
        } else {
            // A gap (the page was off for a while) starts the minute anew
            uint64_t tick = GetTickCount64();
            if (tick - hist_tick > 5000) {
                cpu_hist.clear();
                gpu_hist.clear();
                ram_hist.clear();
            }
            hist_tick = tick;
            auto sample = [](std::vector<float>& h, int v) {
                if (v < 0) {
                    h.clear();
                    return;
                }
                h.push_back(float(v));
                if (h.size() > 60)
                    h.erase(h.begin());
            };
            sample(cpu_hist, cpu.percent);
            sample(gpu_hist, gpu.utilization);
            sample(ram_hist, ram_pct);
        }
        // The modules' name and speed: once, on a thread of its own (WMI can take a while; the
        // thread holds the RamInfo it fills, so it may outlive this page)
        if (!ram_queried && hardware && lcd && lcd->HasScreen()) {
            ram_queried = true;
            std::thread([info = ram] {
                SetThreadDescription(GetCurrentThread(), L"Lightswitch memory info");
                CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                info->Query();
                CoUninitialize();
            }).detach();
        }
        // Their temperatures, when the user installed the sensor helper ("Memory temperatures and CPU fan")
        int ram_temp = hardware ? memory_sensors.HottestDegrees() : -1;
        std::wstring ram_name;
        int ram_clock = -1;
        ram->Get(ram_name, ram_clock);
        // Clocks: Windows' own performance counters (always there, no rights needed), else Afterburner
        // Average and fastest from one source, so the two always agree: both from Windows when it
        // has both, else both from Afterburner; and the fastest never below the average
        int cpu_mhz = cpu_clock.Mhz();
        int cpu_max_mhz = cpu_clock.MaxMhz();
        if (cpu_mhz < 0 || cpu_max_mhz < 0) {
            cpu_mhz = afterburner.CpuClockMhz();
            cpu_max_mhz = afterburner.CpuMaxClockMhz();
            if (cpu_mhz < 0) {
                // Not even that: Windows' average alone, as before there was a "Max"
                cpu_mhz = cpu_clock.LastMhz();
                cpu_max_mhz = -1;
            }
        }
        if (cpu_max_mhz >= 0 && cpu_mhz >= 0 && cpu_max_mhz < cpu_mhz)
            cpu_max_mhz = cpu_mhz;
        SYSTEMTIME now;
        GetLocalTime(&now);
        // Initialised: a call that fails (a long AM/PM marker) leaves an empty string, not garbage.
        // The date in the user's own short format, after the weekday
        wchar_t time_text[64] = {}, day_text[32] = {}, short_date[64] = {}, am_pm[32] = {};
        if (options.clock == ClockFormat::Hours12) {
            // The AM/PM marker small after the time, so the digits keep their size
            GetTimeFormatEx(nullptr, 0, &now, L"h:mm", time_text, 64);
            GetTimeFormatEx(nullptr, 0, &now, L"tt", am_pm, 32);
        } else if (options.clock == ClockFormat::Hours24) {
            GetTimeFormatEx(nullptr, 0, &now, L"HH:mm", time_text, 64);
        } else {
            // The user's own format. Where it ends in an AM/PM marker, that marker is drawn small
            // after the time as in the 12-hour form, so the digits keep their size.
            wchar_t bare[64] = {};
            GetTimeFormatEx(nullptr, TIME_NOSECONDS, &now, nullptr, time_text, 64);
            if (GetTimeFormatEx(nullptr, TIME_NOSECONDS | TIME_NOTIMEMARKER, &now, nullptr, bare, 64) > 1) {
                size_t n = wcslen(bare);
                if (n && wcsncmp(time_text, bare, n) == 0 && time_text[n] == L' ' && time_text[n + 1]) {
                    wcsncpy(am_pm, time_text + n + 1, 31);
                    time_text[n] = 0;
                }
            }
        }
        GetDateFormatEx(nullptr, 0, &now, L"ddd'.'", day_text, 32, nullptr);
        GetDateFormatEx(nullptr, DATE_SHORTDATE, &now, nullptr, short_date, 64, nullptr);
        wchar_t date_text[100] = {};
        swprintf(date_text, 100, L"%ls%ls%ls", day_text, day_text[0] && short_date[0] ? L" " : L"", short_date);

        // Temperatures arrive in \u00B0C (below zero: no reading); the page shows the bare degree sign
        bool fahrenheit = options.fahrenheit;
        auto deg = [fahrenheit](int v) {
            if (v < 0)
                return std::wstring(L"--");
            return std::to_wstring(fahrenheit ? int(std::lround(v * 9.0 / 5.0 + 32)) : v) + L"\u00B0";
        };
        auto mhz = [](int v) { return v < 0 ? std::wstring(L"-- MHz") : std::to_wstring(v) + L" MHz"; };
        wchar_t buf[96];
        std::wstring gpu_name = TidyGpuName(gpu.name);
        std::wstring vram_usage;
        int vram_pct = -1;
        if (gpu.memory_used_mb >= 0 && gpu.memory_total_mb >= 512) { // (less is an integrated adapter's carve-out)
            swprintf(buf, 96, L"VRAM\t%.1f of %.0f GB", gpu.memory_used_mb / 1024.0, gpu.memory_total_mb / 1024.0);
            vram_usage = buf;
            vram_pct = int(std::lround(100.0 * gpu.memory_used_mb / gpu.memory_total_mb));
        }
        // (each line: what its bar shows, a tab, the reading; drawn at the two ends of the line)
        swprintf(buf, 96, L"Threads\t%d of %d busy", cpu.threads_busy, cpu.threads);
        std::wstring cpu_usage = buf;
        swprintf(buf, 96, L"Memory\t%.1f of %.0f GB", ram_used_gb, ram_total_gb);
        std::wstring ram_usage = buf;
        std::wstring net_name = TidyNetName(net.adapter, net.adapter_link_bps, net.wifi);
        // The network's last minute: its peaks, and the graph's one scale for both directions,
        // the larger peak eased downwards so the graph doesn't jump every time a burst leaves
        // the window (with a 100 Kb/s floor so idle noise isn't a mountain)
        float peak_down = 0, peak_up = 0;
        for (float v : net.down_hist)
            peak_down = std::max(peak_down, v);
        for (float v : net.up_hist)
            peak_up = std::max(peak_up, v);
        float net_peak = std::max({ peak_down, peak_up, 1e5f });
        net_scale = net_peak > net_scale ? net_peak : std::max(net_peak, net_scale * 0.97f);
        std::wstring net_down_total = NetMeter::Bytes(net.today_in), net_up_total = NetMeter::Bytes(net.today_out);

        using Cell = std::pair<std::wstring, std::wstring>; // value, caption
        struct Tile
        {
            const wchar_t* label;
            std::wstring name;              // right of the label
            std::vector<Cell> row2;         // the clocks (or the network's peaks) with their captions
            int percent;                    // bar fill, -1 none
            std::wstring usage;             // the line under the bar: its label, a tab, its reading
            D2D1_COLOR_F color;
            bool graph = false;
            std::vector<int> bars;          // one small bar per entry instead of the single bar
            // The two gauges: load in percent and temperature in \u00B0C (-1: no reading), and the
            // temperatures up to which the part is calm, at which it is warm (amber) and hot (red)
            int load = -1, temp = -1;
            float calm = 0, warm = 0, hot = 0;
            int fan = -1;                   // turns a minute, -1 none
            const std::vector<float>* history = nullptr; // the last minute of load
            int fan_pct = -1, pump_pct = -1; // the fans' and the pump's share of full speed, -1 none
            int cached = -1;                // percent of the bar, after its fill and paler (memory that only holds a cache)
            int case_fan_pct = -1, case_fan = -1; // the memory tile: the case fans' share and turns a minute, -1 none
        };
        std::vector<int> thread_bars;
        for (const auto& pr : cpu.procs)
            thread_bars.push_back(pr.percent);
        // Load and temperature need no words (% and \u00B0 say it); clocks get a short qualifier
        // after the number where there are two of them
        auto ghz = [](int v) -> std::wstring {
            if (v < 0)
                return L"--";
            wchar_t b[32];
            swprintf(b, 32, L"%.1f GHz", v / 1000.0);
            return b;
        };
        auto mts = [](int v) -> std::wstring {
            if (v < 0)
                return L"--";
            wchar_t b[32];
            swprintf(b, 32, L"%d MT/s", v);
            return b;
        };
        std::vector<Cell> cpu_row2 = { { ghz(cpu_mhz), cpu_max_mhz >= 0 ? L"Avg" : L"" } };
        if (cpu_max_mhz >= 0)
            cpu_row2.push_back({ ghz(cpu_max_mhz), L"Max" });
        std::vector<Tile> tiles = {
            { L"CPU", cpu_name, cpu_row2, cpu.percent, cpu_usage, D2D1::ColorF(1.0f, 0.62f, 0.3f), false, thread_bars,
              cpu.percent, cpu_temp, 68.f, 75.f, 90.f, cpu_fan, &cpu_hist },
            { L"GPU", gpu_name,
              { { mhz(gpu.core_mhz), L"Core" }, { ghz(gpu.memory_mhz), L"Mem" } }, vram_pct, vram_usage,
              D2D1::ColorF(0.45f, 0.88f, 0.52f), false, {}, gpu.utilization, gpu.temperature, 65.f, 72.f, 86.f, gpu.fan_rpm, &gpu_hist },
            { L"RAM", ram_name, { { mts(ram_clock), L"Speed" } }, ram_pct, ram_usage, D2D1::ColorF(0.33f, 0.64f, 1.0f), false, {},
              ram_pct, ram_temp, 45.f, 52.f, 62.f, -1, &ram_hist },
            { L"NET", net_name, { { NetMeter::Rate(peak_down), L"Peak" }, { NetMeter::Rate(peak_up), L"Peak" } },
              -1, L"Today\t↓ " + net_down_total + L"   ↑ " + net_up_total, D2D1::ColorF(0.75f, 0.58f, 1.0f), true },
        };
        tiles[0].fan_pct = cpu_fan_pct, tiles[0].pump_pct = cpu_pump_pct;
        tiles[1].fan_pct = gpu_fan_pct; // (the busiest of the card's fan controllers)
        tiles[2].case_fan_pct = case_fan_pct, tiles[2].case_fan = case_fan_rpm;
        tiles[2].cached = ram_cached_pct;
        // One accent color for every tile, if chosen. A very dark one is lifted so the numbers
        // stay readable on the dark cards.
        D2D1_COLOR_F down_color = D2D1::ColorF(0.62f, 0.86f, 0.98f); // download, on the network tile (upload is the tile's color)
        if (options.accent) {
            uint32_t rgb = *options.accent & 0xFFFFFF;
            D2D1_COLOR_F c = D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.f, ((rgb >> 8) & 0xFF) / 255.f, (rgb & 0xFF) / 255.f);
            auto luminance = [](D2D1_COLOR_F k) { return 0.2126f * k.r + 0.7152f * k.g + 0.0722f * k.b; };
            auto mix = [](D2D1_COLOR_F a, D2D1_COLOR_F b, float f) {
                return D2D1::ColorF(a.r + (b.r - a.r) * f, a.g + (b.g - a.g) * f, a.b + (b.b - a.b) * f);
            };
            const D2D1_COLOR_F white_c = D2D1::ColorF(1, 1, 1);
            for (int i = 0; i < 10 && luminance(c) < 0.3f; i++)
                c = mix(c, white_c, 0.15f);
            for (Tile& t : tiles)
                t.color = c;
            // Download in a tone apart from upload: paler for a strong color, deeper for a pale one
            down_color = luminance(c) > 0.6f ? mix(c, D2D1::ColorF(0, 0, 0), 0.4f) : mix(c, white_c, 0.5f);
        }

        step("sensors read; drawing");
        // ---- Drawing. Text is collected first so that every item of a kind (the big numbers,
        // the clocks, the names...) gets one font size across all the cards: the size the
        // tightest of them needs.
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0.055f, 0.055f, 0.055f));
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        bool on_picture = background.w == cw && background.h == ch;
        if (on_picture) {
            Com<ID2D1Bitmap> bg;
            D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            if (SUCCEEDED(rt->CreateBitmap(D2D1::SizeU(cw, ch), background.px.data(), cw * 4, bp, &bg))) {
                rt->DrawBitmap(bg.p, D2D1::RectF(0, 0, float(cw), float(ch)));
                // Toned down so the readings stay legible
                Com<ID2D1SolidColorBrush> shade;
                rt->CreateSolidColorBrush(D2D1::ColorF(0.03f, 0.03f, 0.03f, 0.38f), &shade);
                rt->FillRectangle(D2D1::RectF(0, 0, float(cw), float(ch)), shade.p);
            }
        }
        Com<ID2D1SolidColorBrush> white, dim, card, edge, track, accent;
        rt->CreateSolidColorBrush(D2D1::ColorF(0.96f, 0.96f, 0.96f), &white);
        rt->CreateSolidColorBrush(on_picture ? D2D1::ColorF(0.76f, 0.76f, 0.76f) : D2D1::ColorF(0.57f, 0.57f, 0.57f), &dim);
        rt->CreateSolidColorBrush(on_picture ? D2D1::ColorF(0.065f, 0.065f, 0.065f, 0.78f) : D2D1::ColorF(0.105f, 0.105f, 0.105f), &card);
        rt->CreateSolidColorBrush(D2D1::ColorF(0.18f, 0.18f, 0.18f), &edge);
        // The bars' empty part: a step lighter than the card edge, so a bar reads as a gauge
        rt->CreateSolidColorBrush(on_picture ? D2D1::ColorF(0.34f, 0.34f, 0.34f, 0.55f) : D2D1::ColorF(0.245f, 0.245f, 0.245f), &track);
        rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1), &accent);

        enum Kind { KindTime, KindDate, KindLabel, KindName, KindGauge, KindClock, KindUsage, KindFan, KindUsageValue, KindCount };
        struct Style { float size; DWRITE_FONT_WEIGHT weight; DWRITE_TEXT_ALIGNMENT align; const wchar_t* family; };
        const wchar_t* text_face = L"Segoe UI";
        const wchar_t* number_face = L"Bahnschrift"; // used semi-condensed: narrow digits, larger numbers in the same width
        Style styles[KindCount] = {
            { 168.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, number_face }, // time
            { 42.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, text_face },       // date
            { 30.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, text_face },   // label
            { 30.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, text_face },     // name (the label's size)
            { 78.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, number_face },  // the numbers in the gauges
            { 46.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, number_face },  // clocks (number; unit and word stacked after it)
            { 24.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, text_face },      // the lines under the bars: the label
            { 24.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, text_face },       // the rings' openings: the page's small size
            { 24.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, text_face },     // the lines under the bars: the reading
        };
        // The page has one small size for its grey words and units: the rings' openings', which
        // the values row's unit-over-word stacks and the lines under the bars share
        float small_px = styles[KindFan].size;
        const float kStack = 0.40f; // the clock's AM/PM after the time, in parts of its size
        D2D1_COLOR_F col_white = D2D1::ColorF(0.96f, 0.96f, 0.96f);
        D2D1_COLOR_F col_dim = on_picture ? D2D1::ColorF(0.76f, 0.76f, 0.76f) : D2D1::ColorF(0.57f, 0.57f, 0.57f);
        // The same grey a step darker for the grey words drawn larger than the usage lines (the
        // rings' openings, the clocks' words): heavier strokes reach the full grey more often, so
        // at the same color they read lighter
        D2D1_COLOR_F col_dim_large = on_picture ? D2D1::ColorF(0.733f, 0.733f, 0.733f) : D2D1::ColorF(0.55f, 0.55f, 0.55f);
        struct Span { UINT32 start, length; D2D1_COLOR_F color; };
        struct Item
        {
            Kind kind;
            std::wstring text;
            D2D1_RECT_F rect;
            D2D1_COLOR_F color;
            std::wstring qualifier;         // small text after the value ("GHz"), in `qualifier_color`
            D2D1_COLOR_F qualifier_color;
            std::vector<Span> spans;        // parts of `text` in their own color (the network's arrows)
            // A value's unit over its word ("GHz" over "Avg"), small, after the number; the
            // qualifier then only keeps the place for the wider of the two
            std::wstring stack_top, stack_bottom;
            // A drawn mark: a fan, a drop (the pump) or a case fan
            enum Mark { MarkFan, MarkDrop, MarkCase };
            // A network ring's number: its unit ("Kb", "Mb" or "Gb") stands beside it over the
            // seconds, as a fraction, its direction's arrow under it (see `ring_rate`)
            std::wstring ring_unit;
            bool fit_only = false;          // only sets its kind's size; drawn elsewhere
            bool ring_up = false;           // the ring's direction: upload
            float ring_cx = 0, ring_cy = 0, ring_inner = 0, ring_wy = 0; // its centre, its inner edge's radius, its opening's line
            float bar_edge = 0, strip_edge = 0; // the line under a bar: the bar's bottom edge and the strip's top edge
        };
        std::vector<Item> items;
        auto add = [&](Kind k, const std::wstring& text, D2D1_RECT_F r, D2D1_COLOR_F c, const std::wstring& qualifier = L"",
                       std::optional<D2D1_COLOR_F> qualifier_color = std::nullopt) -> Item* {
            if (text.empty())
                return nullptr;
            items.push_back({ k, text, r, c, qualifier, qualifier_color.value_or(col_dim), {}, {}, {}, {}, false });
            return &items.back();
        };
        /* The lines in the rings' openings, laid out once the page's small size is known. Each
         * piece is a text or a drawn mark. How a line stands under its ring:
         * - Centred: the whole line's ink centred on the ring's centre line (a word), or on the
         *   rings' midpoint (the network's one "MB/s" between its two rates).
         * - Digits: one value; its digits centred on the centre line, its "%" hanging to their
         *   right and its mark (and anything before it) to their left.
         * - Pair: two values with a small dot between them on the centre line, each side laid
         *   outward from the dot (a space a little wider than a mark's, the value, the mark), so
         *   the marks stand on the outside.
         * A value wider than the usual two digits ("100%") is drawn narrower to their width, as
         * the rings' numbers are, so the line keeps its place; every mark has the same space
         * beside it. */
        struct Piece
        {
            std::wstring text;              // empty: a mark
            Item::Mark mark = Item::MarkFan;
            D2D1_COLOR_F color;
            bool value = false;             // a reading: kept to the width of two digits
        };
        enum class LineForm { Centred, Digits, Pair };
        struct Opening { LineForm form; float cx, wy, R; std::vector<Piece> pieces; float lo = 0, hi = 0; }; // lo, hi: how far it may reach
        std::vector<Opening> openings;

        // How wide a label of the lines under the bars is at their largest size (it keeps that room)
        Com<IDWriteTextFormat> usage_format;
        gfx.dwrite->CreateTextFormat(text_face, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     styles[KindUsage].size, L"en-us", &usage_format);
        auto usage_width = [&](const std::wstring& s) {
            Com<IDWriteTextLayout> one;
            DWRITE_TEXT_METRICS mt {};
            if (usage_format && SUCCEEDED(gfx.dwrite->CreateTextLayout(s.c_str(), UINT32(s.size()), usage_format.p, 1e6f, 1e6f, &one)))
                one->GetMetrics(&mt);
            return mt.width;
        };
        // A part of a ring: from the lower left, clockwise, `sweep` degrees (270 is the whole gauge)
        Com<ID2D1StrokeStyle> round_ends;
        gfx.d2d->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND), nullptr, 0,
                                   &round_ends);
        auto arc = [&](float cx, float cy, float r, float sweep, ID2D1Brush* with, float width) {
            const float to_rad = 3.14159265f / 180.f;
            float a0 = 135.f * to_rad, a1 = (135.f + sweep) * to_rad;
            Com<ID2D1PathGeometry> path;
            Com<ID2D1GeometrySink> sink;
            if (FAILED(gfx.d2d->CreatePathGeometry(&path)) || FAILED(path->Open(&sink)))
                return;
            sink->BeginFigure(D2D1::Point2F(cx + r * std::cos(a0), cy + r * std::sin(a0)), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(cx + r * std::cos(a1), cy + r * std::sin(a1)), D2D1::SizeF(r, r), 0.f,
                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, sweep > 180.f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            rt->DrawGeometry(path.p, with, width, round_ends.p);
        };
        // A fan (three blades about a hub), a drop (a point at the top, round below) or a case fan
        // (the fan in its frame) about `c`, `rad` from its middle to its ends. Drawn, not taken
        // from a font, so they look the same on every PC.
        // (`blades` blades evenly round the hub, the first turned `turn` degrees from upright)
        auto rotor = [&](D2D1_POINT_2F c, float rad, ID2D1Brush* with, int blades = 3, float turn = 15.f) {
            D2D1_MATRIX_3X2_F was;
            rt->GetTransform(&was);
            for (int b = 0; b < blades; b++) {
                rt->SetTransform(D2D1::Matrix3x2F::Rotation(turn + 360.f / blades * b, c) * was);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(c.x + rad * 0.12f, c.y - rad * 0.52f), rad * 0.3f, rad * 0.5f), with);
            }
            rt->SetTransform(was);
            rt->FillEllipse(D2D1::Ellipse(c, rad * 0.2f, rad * 0.2f), with);
        };
        // Where a rotor's ink reaches from its centre, for a radius of 1: the blades' outlines as
        // `rotor` sets them (three leaning blades put it off centre; four are even about the hub)
        struct Extent { float left, right, top, bottom; };
        auto rotor_extent = [](int blades, float turn) {
            Extent e { 0, 0, 0, 0 };
            for (int b = 0; b < blades; b++) {
                float a = (turn + 360.f / blades * b) * 3.14159265f / 180.f;
                for (int k = 0; k < 72; k++) {
                    float u = k * 3.14159265f / 36.f, x = 0.12f + 0.3f * std::cos(u), y = -0.52f + 0.5f * std::sin(u);
                    float rx = x * std::cos(a) - y * std::sin(a), ry = x * std::sin(a) + y * std::cos(a);
                    e.left = std::min(e.left, rx), e.right = std::max(e.right, rx), e.top = std::min(e.top, ry), e.bottom = std::max(e.bottom, ry);
                }
            }
            return e;
        };
        const Extent rotor_ink = rotor_extent(3, 15.f);
        /* The case fans' mark, beside the bare rotor of the CPU and graphics card tiles: a rotor
         * of four blades (the CPU's blade shape, 90 degrees apart) in a square frame with gently
         * rounded corners, as a case fan looks face-on. Four blades are even about their hub, so
         * the hub sits on the frame's centre and the ink is the same on every side (three are
         * not: centring their ink put the hub off the middle). The frame 20 px on the usual page
         * (of the marks' radius, so it scales with the small size), its outline 2 px on whole
         * pixels; the rotor as large as fits with about 1.5 px clear of the outline. (Screw holes
         * in the frame's corners were tried: at this size they merge into them.) */
        const int kCaseBlades = 4;
        const float kCaseTurn = 15.f; // (the blades lean like the CPU's: pointing to the sides it reads as a plus, to the corners as a cross)
        const Extent case_rotor_ink = rotor_extent(kCaseBlades, kCaseTurn);
        struct CaseMarkShape { float w, line, corner, rotor; };
        auto case_mark_shape = [&](float rad) -> CaseMarkShape {
            float w = std::round(rad * 2.08f), line = std::max(1.f, std::round(rad * 0.2f));
            float room = w - 2 * line - 2 * rad * 0.156f;
            // (the hub on the frame's centre: as large as its farthest reach from the hub allows)
            const Extent& e = case_rotor_ink;
            return { w, line, w * 0.175f, room / 2 / std::max({ -e.left, e.right, -e.top, e.bottom }) };
        };
        auto draw_mark = [&](Item::Mark mark, D2D1_POINT_2F c, float rad, ID2D1Brush* with) {
            if (mark == Item::MarkFan) {
                rotor(c, rad, with);
                return;
            }
            if (mark == Item::MarkCase) {
                CaseMarkShape k = case_mark_shape(rad);
                // (the outline on whole pixels, so the frame's sides are crisp)
                c = D2D1::Point2F(std::round(c.x - k.w / 2) + k.w / 2, std::round(c.y - k.w / 2) + k.w / 2);
                float in = k.line / 2;
                D2D1_ROUNDED_RECT box = { D2D1::RectF(c.x - k.w / 2 + in, c.y - k.w / 2 + in, c.x + k.w / 2 - in, c.y + k.w / 2 - in), k.corner, k.corner };
                rt->DrawRoundedRectangle(box, with, k.line);
                rotor(c, k.rotor, with, kCaseBlades, kCaseTurn);
                return;
            }
            Com<ID2D1PathGeometry> drop;
            Com<ID2D1GeometrySink> sink;
            if (FAILED(gfx.d2d->CreatePathGeometry(&drop)) || FAILED(drop->Open(&sink)))
                return;
            float a = rad * 0.62f, cy2 = c.y + rad * 0.25f;
            sink->BeginFigure(D2D1::Point2F(c.x, c.y - rad), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(c.x + a * 0.869f, cy2 - a * 0.496f));
            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(c.x - a * 0.869f, cy2 - a * 0.496f), D2D1::SizeF(a, a), 0.f,
                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            rt->FillGeometry(drop.p, with);
        };
        // A part that gets hot shows it: its own color while calm, amber when warm, red when hot
        auto blend = [](D2D1_COLOR_F a, D2D1_COLOR_F b, float f) -> D2D1_COLOR_F {
            f = std::clamp(f, 0.f, 1.f);
            return D2D1::ColorF(a.r + (b.r - a.r) * f, a.g + (b.g - a.g) * f, a.b + (b.b - a.b) * f);
        };
        auto heat = [&](D2D1_COLOR_F own, int degrees, float calm, float warm, float hot) -> D2D1_COLOR_F {
            const D2D1_COLOR_F amber = D2D1::ColorF(1.0f, 0.76f, 0.16f), red = D2D1::ColorF(1.0f, 0.2f, 0.2f);
            if (degrees < 0 || float(degrees) <= calm)
                return own;
            if (float(degrees) < warm) {
                // (kept as bright as its ends: halfway from blue to amber is otherwise a dull grey)
                D2D1_COLOR_F c = blend(own, amber, (float(degrees) - calm) / (warm - calm));
                float top = std::max({ c.r, c.g, c.b, 0.01f });
                return D2D1::ColorF(c.r / top, c.g / top, c.b / top);
            }
            return blend(amber, red, (float(degrees) - warm) / (hot - warm));
        };

        /* Layout, from the chosen parts in their order. Horizontal: one row, the clock a column of
         * 26 % of the width, the tiles sharing the rest. Vertical: the clock a band of 22 % of the
         * height, the tiles in rows beneath and above it (four tiles side by side make a 2 x 2
         * grid). With all five parts in the usual order this is the page as it always was. */
        bool horizontal = cw > ch;
        const float kClockShare = 0.22f; // the clock's column, in parts of the page's width
        float W = float(cw), H = float(ch), m = 22.f, gap = 16.f;
        std::vector<StatsTile> order;
        for (StatsTile p : options.tiles)
            if (int(p) >= 0 && p < StatsTile::Count && std::find(order.begin(), order.end(), p) == order.end())
                order.push_back(p);
        if (order.empty())
            order = StatsOptions().tiles;
        bool has_clock = std::find(order.begin(), order.end(), StatsTile::Clock) != order.end();
        int tile_count = int(order.size()) - (has_clock ? 1 : 0);
        D2D1_RECT_F clock_rect = {};
        struct Placed { const Tile* tile; float x0, y0, w; };
        std::vector<Placed> placed;
        float th = 0;
        if (horizontal) {
            float clock_w = !has_clock ? 0.f : tile_count ? W * kClockShare - m : W - 2 * m;
            float tw = tile_count ? (W - 2 * m - (has_clock ? clock_w + gap : 0.f) - gap * (tile_count - 1)) / tile_count : 0.f;
            th = H - 2 * m;
            // A tile no wider than 1.6 times its height; what is left over goes to the sides
            float used = W - 2 * m;
            if (tile_count && tw > th * 1.6f) {
                used -= (tw - th * 1.6f) * tile_count;
                tw = th * 1.6f;
            }
            float x = (W - used) / 2;
            for (StatsTile p : order) {
                if (p == StatsTile::Clock) {
                    clock_rect = D2D1::RectF(x, m, x + clock_w, H - m);
                    x += clock_w + gap;
                } else {
                    placed.push_back({ &tiles[int(p) - 1], x, m, tw });
                    x += tw + gap;
                }
            }
        } else {
            // Runs of tiles between the clock; a run of four is a 2 x 2 grid, others one per row
            std::vector<std::vector<StatsTile>> runs(1);
            for (StatsTile p : order) {
                if (p == StatsTile::Clock)
                    runs.push_back({ StatsTile::Clock }), runs.emplace_back();
                else
                    runs.back().push_back(p);
            }
            int tile_rows = 0, blocks = 0;
            for (const auto& run : runs) {
                if (run.empty() || run[0] == StatsTile::Clock) {
                    blocks += run.empty() ? 0 : 1;
                    continue;
                }
                int r = run.size() == 4 ? 2 : int(run.size());
                tile_rows += r, blocks += r;
            }
            float clock_h = !has_clock ? 0.f : tile_count ? H * 0.22f - m : H - 2 * m;
            th = tile_rows ? (H - 2 * m - clock_h - gap * (blocks - 1)) / tile_rows : 0.f;
            // A full-width tile no taller than 1.6 times its width; what is left over goes above and below
            float used = H - 2 * m;
            bool grid = std::any_of(runs.begin(), runs.end(), [](const auto& r) { return r.size() == 4; });
            if (tile_rows && !grid && th > (W - 2 * m) * 1.6f) {
                used -= (th - (W - 2 * m) * 1.6f) * tile_rows;
                th = (W - 2 * m) * 1.6f;
            }
            float y = (H - used) / 2;
            for (const auto& run : runs) {
                if (run.empty())
                    continue;
                if (run[0] == StatsTile::Clock) {
                    clock_rect = D2D1::RectF(m, y, W - m, y + clock_h);
                    y += clock_h + gap;
                    continue;
                }
                int cols = run.size() == 4 ? 2 : 1;
                float tw = (W - 2 * m - gap * (cols - 1)) / cols;
                for (size_t i = 0; i < run.size(); i++)
                    placed.push_back({ &tiles[int(run[i]) - 1], m + (tw + gap) * (i % cols), y + (th + gap) * (i / cols), tw });
                y += (th + gap) * ((run.size() + cols - 1) / cols);
            }
        }
        if (has_clock && tile_count == 0) {
            // The clock on its own: larger, in proportion to its area (the usual column is 477 x 436)
            float f = std::clamp(std::min((clock_rect.right - clock_rect.left) / 477.f, (clock_rect.bottom - clock_rect.top) / 436.f), 1.f, 2.4f);
            styles[KindTime].size *= f;
            styles[KindDate].size *= f;
        }
        if (has_clock) {
            float h = clock_rect.bottom - clock_rect.top;
            // Time over date as one block, centred on the clock area's middle
            add(KindTime, time_text, D2D1::RectF(clock_rect.left, clock_rect.top + h * 0.19f, clock_rect.right, clock_rect.top + h * 0.65f), col_white,
                am_pm);
            add(KindDate, date_text, D2D1::RectF(clock_rect.left, clock_rect.top + h * 0.65f, clock_rect.right, clock_rect.top + h * 0.81f), col_dim);
        }

        const D2D1_COLOR_F mark_col = col_dim_large; // the drawn marks: the grey of the openings' words
        const float kGraphTop = 0.895f; // where the load graph's strip begins, in parts of the tile's height
        // The rows between the rings and that strip, in parts of the tile's height. Set by
        // measuring the page: the values row (its unit-over-word stacks, which are taller than
        // its digits) stands about evenly between the openings' text and the bar; the bar takes
        // the rest, down to the usage line's room (the room sets its size; the line itself stands
        // in the middle of the space between the bar and the strip).
        const float kRowTop = 0.4718f, kRowBottom = 0.6568f, kBarTop = 0.6674f, kBarHeight = 0.1284f, kUsageTop = 0.7923f, kUsageBottom = 0.8823f;
        for (const Placed& pl : placed) {
            const Tile& t = *pl.tile;
            float x0 = pl.x0, y0 = pl.y0;
            float tw = pl.w;
            D2D1_ROUNDED_RECT rr = { D2D1::RectF(x0, y0, x0 + tw, y0 + th), 18.f, 18.f };
            rt->FillRoundedRectangle(rr, card.p);
            // The last minute of load in a strip of its own at the foot of the card, edge to edge
            // and clipped to its rounded corners: nothing else is drawn there, so the graph
            // covers no number. The network's shows both directions on one scale, growing from
            // the same foot: download as the filled area, upload as a line over it.
            if (t.history || t.graph) {
                Com<ID2D1RoundedRectangleGeometry> shape;
                Com<ID2D1Layer> layer;
                if (SUCCEEDED(gfx.d2d->CreateRoundedRectangleGeometry(rr, &shape)) && SUCCEEDED(rt->CreateLayer(&layer))) {
                    rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), shape.p), layer.p);
                    D2D1_RECT_F strip = D2D1::RectF(x0, y0 + th * kGraphTop, x0 + tw, y0 + th);
                    // A faint wash marks the strip even when the load is low; the zero line sits
                    // a little above the card's edge so an idle minute still shows as a line
                    D2D1_COLOR_F wash = t.color;
                    wash.a = 0.07f;
                    accent->SetColor(wash);
                    rt->FillRectangle(strip, accent.p);
                    strip.bottom -= 4.f;
                    if (t.graph) {
                        Area(rt.p, net.down_hist, net_scale, strip, down_color, false);
                        Area(rt.p, net.up_hist, net_scale, strip, t.color, false, 0.16f, 0.02f);
                    } else {
                        Area(rt.p, *t.history, 100.f, strip, t.color, false);
                    }
                    rt->PopLayer();
                }
            }
            // A glow in the tile's color from the top edge, and the edge itself lit there
            auto fading = [&](float alpha, float depth, Com<ID2D1LinearGradientBrush>& brush) {
                D2D1_COLOR_F from = t.color, to = t.color;
                from.a = alpha;
                to.a = 0.f;
                D2D1_GRADIENT_STOP gs[2] = { { 0.f, from }, { 1.f, to } };
                Com<ID2D1GradientStopCollection> stops;
                return SUCCEEDED(rt->CreateGradientStopCollection(gs, 2, &stops))
                    && SUCCEEDED(rt->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(x0, y0), D2D1::Point2F(x0, y0 + depth)), stops.p, &brush));
            };
            Com<ID2D1LinearGradientBrush> glow, lit;
            if (fading(0.26f, std::min(th * 0.22f, 110.f), glow))
                rt->FillRoundedRectangle(rr, glow.p);
            rt->DrawRoundedRectangle(rr, edge.p, 1.5f);
            if (fading(0.95f, 30.f, lit))
                rt->DrawRoundedRectangle(rr, lit.p, 2.f);
            accent->SetColor(t.color);
            float pad = std::max(14.f, tw * 0.06f);
            float lx = x0 + pad, rx = x0 + tw - pad;
            auto band = [&](float a, float b2) { return D2D1::RectF(lx, y0 + th * a, rx, y0 + th * b2); };
            // Label line: the label in the tile's color, the part's name on the right
            // (high on the card, so it has air between it and the rings)
            D2D1_RECT_F label = band(0.010f, 0.100f);
            float label_w = 0;
            {
                Com<IDWriteTextLayout> layout;
                if (SUCCEEDED(gfx.dwrite->CreateTextLayout(t.label, UINT32(wcslen(t.label)), fmt_label_left.p, 1e6f, 1e6f, &layout))) {
                    DWRITE_TEXT_METRICS mt {};
                    layout->GetMetrics(&mt);
                    label_w = mt.width;
                }
            }
            add(KindLabel, t.label, D2D1::RectF(lx, label.top, rx, label.bottom), t.color);
            add(KindName, t.name, D2D1::RectF(lx + label_w + 14, label.top, rx, label.bottom), col_white);
            /* A row of values on one line, evenly spaced: each number large, and after it, small
             * and at the number's height, its unit in the value's color over its word in grey
             * ("5.3" then "GHz" over "Avg"). One line keeps the row clear of the rings above and
             * the bar below. A missing reading ("--") is drawn dim, so it doesn't pass for a
             * value. */
            auto row = [&](const std::vector<Cell>& cells, float top, float bottom, const D2D1_COLOR_F* colors = nullptr) {
                // (reaching a little into the card's side padding, as the rings do, with a narrow
                // gap between the cells: the numbers can then be large)
                float rl = lx - 12.f, rr = rx + 12.f;
                // The cells share the width by what they hold at most: a clock in MHz has four
                // digits at work, the others three, so it gets that much more room, and the
                // row's size holds for both without the cells moving with the readings
                auto weight = [](const Cell& cell) { return cell.first.find(L"MHz") != std::wstring::npos ? 3.4f : 2.9f; };
                float total = 0, before = 0;
                for (const Cell& cell : cells)
                    total += weight(cell);
                for (size_t c = 0; c < cells.size(); c++) {
                    float cl = rl + (rr - rl) * before / total + 2;
                    before += weight(cells[c]);
                    float cr = rl + (rr - rl) * before / total - 2;
                    D2D1_COLOR_F color = colors ? colors[c] : t.color;
                    std::wstring value = cells[c].first, unit;
                    if (auto sp = value.find_last_of(L' '); sp != std::wstring::npos) {
                        unit = value.substr(sp + 1);
                        value = value.substr(0, sp);
                    }
                    if (value == L"--")
                        color = col_dim;
                    if (auto* it = add(KindClock, value, D2D1::RectF(cl, y0 + th * top, cr, y0 + th * bottom), color, unit, color)) {
                        it->stack_top = unit;
                        it->stack_bottom = cells[c].second;
                    }
                }
            };
            // Load and temperature as gauges: a ring open at the bottom, the number inside it and
            // its word in the opening. Where the fan that cools the part is known, its speed
            // stands there in place of "Temp" (the degree sign says what the number is).
            {
                // The pair of rings may reach a little into the card's side padding, so that they
                // are large enough for a three-digit number ("100%", "540") to stand clear of the
                // ring, with a gap between them; on a wide card they stand over the two columns
                // of the row below
                const float reach = 8.f, least = 16.f;
                float top = y0 + th * 0.132f, bottom = y0 + th * 0.467f, colw = (rx - lx) / 2;
                float d = std::min((rx - lx + 2 * reach - least) / 2, bottom - top), R = d / 2, stroke = d * 0.075f, r = R - stroke / 2;
                // (a card wider than its rings need: the pair spreads into it, up to a third of a ring apart)
                float between = std::clamp(rx - lx + 2 * reach - 2 * d, least, d * 0.34f);
                float apart = std::max(d + between, colw), cy = (top + bottom) / 2;
                for (int g = 0; g < 2; g++) {
                    bool temperature = g == 1;
                    float cx = (lx + rx) / 2 + apart * (float(g) - 0.5f);
                    float nw = d * 0.625f, nh = d * 0.605f, ny = cy - R * 0.08f;
                    D2D1_RECT_F number = D2D1::RectF(cx - nw / 2, ny - nh / 2, cx + nw / 2, ny + nh / 2);
                    // The openings' line, just under the ring's ends (see Opening). A word there
                    // sets the page's small size: it has to fit the opening's height.
                    float wy = cy + R * 0.92f, wh = R * 0.5f;
                    if (Item* fit = add(KindFan, L"Load", D2D1::RectF(cx - d * 0.31f, wy - wh / 2, cx + d * 0.31f, wy + wh / 2), col_dim_large))
                        fit->fit_only = true;
                    // (a line may reach the tile's middle on one side and, on the other, as far
                    // as the values row does)
                    Opening line { LineForm::Centred, cx, wy, R, {}, g ? (lx + rx) / 2 + 6.f : lx - 12.f, g ? rx + 12.f : (lx + rx) / 2 - 6.f };
                    auto value_piece = [&](const std::wstring& text, D2D1_COLOR_F c) { return Piece { text, Item::MarkFan, text == L"--" ? col_dim : c, true }; };
                    auto mark_piece = [](Item::Mark m, D2D1_COLOR_F c) { return Piece { L"", m, c, false }; };
                    if (t.graph) {
                        // The network: download and upload, the number inside with its unit and
                        // arrow, the same rate in megabytes a second in the opening. The ring fills
                        // on a logarithmic scale from 1 Kb/s to the fastest this PC has gone in
                        // that direction (rounded up to a plan's speed), so everyday rates move it
                        // visibly and the scale only ever grows.
                        double bps = g ? net.up_bps : net.down_bps;
                        double full = net.Ceiling(g ? net.fastest_up : net.fastest_down);
                        float part = bps < 1e3 ? 0.f : float(std::log10(bps / 1e3) / std::log10(full / 1e3));
                        D2D1_COLOR_F color = g ? t.color : down_color;
                        arc(cx, cy, r, 270.f, track.p, stroke);
                        if (std::isfinite(bps)) { // (a rate that is no number is no reading: the track alone)
                            accent->SetColor(color);
                            arc(cx, cy, r, std::max(1.f, 270.f * std::clamp(part, 0.f, 1.f)), accent.p, stroke);
                        }
                        auto [value, unit] = NetMeter::RingRate(bps);
                        if (unit.empty()) // (no reading: dim, as in the other rings)
                            add(KindGauge, value, number, col_dim);
                        else if (Item* it = add(KindGauge, value, number, color)) {
                            it->ring_unit = unit, it->ring_up = g == 1;
                            it->ring_cx = cx, it->ring_cy = cy, it->ring_inner = R - stroke, it->ring_wy = wy;
                        }
                        // Its MB/s in the opening, the digits on the ring's centre line; the unit
                        // once, between the rings: "0.05  MB/s  0.47" (the arrows stand once, in
                        // the rings)
                        std::wstring mbs = NetMeter::RateBytes(bps);
                        mbs = mbs.substr(0, mbs.find(L' '));
                        line.form = LineForm::Digits;
                        line.pieces.push_back({ mbs, Item::MarkFan, mbs == L"--" ? col_dim : color, false });
                        openings.push_back(line);
                        if (g == 1)
                            openings.push_back({ LineForm::Centred, (lx + rx) / 2, wy, R, { { L"MB/s", Item::MarkFan, col_dim_large, false } }, lx, rx });
                        continue;
                    }
                    int reading = temperature ? t.temp : t.load;
                    D2D1_COLOR_F color = temperature ? heat(t.color, t.temp, t.calm, t.warm, t.hot) : t.color;
                    // Load fills the ring at 100 %; a temperature from 20\u00B0 to a little past hot
                    float part = temperature ? (float(reading) - 20.f) / (t.hot + 8.f - 20.f) : float(reading) / 100.f;
                    float sweep = std::max(1.f, 270.f * std::clamp(part, 0.f, 1.f));
                    arc(cx, cy, r, 270.f, track.p, stroke);
                    if (reading >= 0) {
                        accent->SetColor(color);
                        arc(cx, cy, r, sweep, accent.p, stroke);
                    }
                    if (reading < 0)
                        add(KindGauge, L"--", number, col_dim);
                    else if (temperature)
                        add(KindGauge, deg(reading), number, color);
                    else
                        add(KindGauge, std::to_wstring(reading), number, color, L"%", color);
                    /* Under the temperature, in the tile's color, each with its drawn mark: the
                     * fans and the pump that cool the part (their share of full speed, or where
                     * only that is known a fan's turns a minute, the number alone: the mark says
                     * what it is). The CPU: its fans, then its pump. The graphics card: its
                     * busiest fan. The memory: the case fans. */
                    auto pct = [](int share, int rpm) { return share >= 0 ? std::to_wstring(share) + L"%" : rpm >= 0 ? std::to_wstring(rpm) : L""; };
                    if (temperature) {
                        std::wstring fan = pct(t.fan_pct, t.fan), pump = pct(t.pump_pct, -1);
                        if (!fan.empty() && !pump.empty()) {
                            line.form = LineForm::Pair;
                            line.pieces = { mark_piece(Item::MarkFan, mark_col), value_piece(fan, t.color), value_piece(pump, t.color),
                                            mark_piece(Item::MarkDrop, mark_col) };
                        } else if (!fan.empty() || !pump.empty()) {
                            line.form = LineForm::Digits;
                            line.pieces = { mark_piece(fan.empty() ? Item::MarkDrop : Item::MarkFan, mark_col), value_piece(fan.empty() ? pump : fan, t.color) };
                        } else if (std::wstring cases = pct(t.case_fan_pct, t.case_fan); !cases.empty()) {
                            // The case fans: their own mark (a fan in its frame), the value's digits
                            // on the centre line
                            line.form = LineForm::Digits;
                            line.pieces = { mark_piece(Item::MarkCase, mark_col), value_piece(cases, t.color) };
                        }
                    }
                    if (line.pieces.empty())
                        line.pieces.push_back({ temperature ? L"Temp" : L"Load", Item::MarkFan, col_dim_large, false });
                    openings.push_back(line);
                }
                accent->SetColor(t.color);
            }
            // Clocks (the network's peaks of the last minute), centred between the rings and the
            // bar
            const D2D1_COLOR_F rate_colors[2] = { down_color, t.color };
            row(t.row2, kRowTop, kRowBottom, t.graph ? rate_colors : nullptr);
            // Usage: one bar per thread for the CPU, otherwise a single bar; text beneath
            // The usage band is the same for every tile: the CPU fills it with one bar per thread,
            // the others with a single bar of the same height
            float bar_y = y0 + th * kBarTop, bar_h = th * kBarHeight;
            if (!t.bars.empty()) {
                float top = bar_y, bottom = bar_y + bar_h;
                float slot = (rx - lx) / t.bars.size(), w = std::max(3.f, slot - 5.f);
                for (size_t k = 0; k < t.bars.size(); k++) {
                    float bl = lx + slot * k + (slot - w) / 2;
                    rt->FillRoundedRectangle({ D2D1::RectF(bl, top, bl + w, bottom), 2, 2 }, track.p);
                    float fill = bottom - (bottom - top) * std::clamp(t.bars[k], 0, 100) / 100.f;
                    rt->FillRoundedRectangle({ D2D1::RectF(bl, std::min(fill, bottom - 4), bl + w, bottom), 2, 2 }, accent.p);
                }
            } else {
                /* One rounded track; what fills it is drawn inside the track's own rounded shape,
                 * so its ends are the track's ends and two parts meet in one clean straight edge
                 * on a whole pixel, with nothing of the track showing between them. The memory:
                 * the part in use, then the part that only holds a cache (free at once when asked
                 * for), paler, starting a little brighter beside the part in use and thinning out
                 * towards free memory. The network: today's download and upload shares, in the
                 * order of the rings (a share too small to see keeps a sliver). */
                const float radius = 6.f;
                D2D1_ROUNDED_RECT bg = { D2D1::RectF(lx, bar_y, rx, bar_y + bar_h), radius, radius };
                rt->FillRoundedRectangle(bg, track.p);
                struct Part { float from, to; D2D1_COLOR_F color, color_end; };
                std::vector<Part> parts;
                uint64_t carried = net.today_in + net.today_out;
                if (t.graph && carried) {
                    float span = rx - lx, least = radius;
                    float down_w = span * float(double(net.today_in) / double(carried));
                    if (net.today_in)
                        down_w = std::max(down_w, least);
                    if (net.today_out)
                        down_w = std::min(down_w, span - least);
                    parts = { { lx, lx + down_w, down_color, down_color }, { lx + down_w, rx, t.color, t.color } };
                } else if (!t.graph && t.percent >= 0) {
                    float fill = lx + (rx - lx) * std::clamp(t.percent, 0, 100) / 100.f;
                    parts.push_back({ lx, fill, t.color, t.color });
                    if (t.cached > 0) {
                        D2D1_COLOR_F pale = t.color, pale_end = t.color;
                        pale.a = 0.56f, pale_end.a = 0.30f;
                        parts.push_back({ fill, std::min(rx, fill + (rx - lx) * float(t.cached) / 100.f), pale, pale_end });
                    }
                }
                parts.erase(std::remove_if(parts.begin(), parts.end(), [](const Part& p) { return p.to - p.from < 0.5f; }), parts.end());
                Com<ID2D1RoundedRectangleGeometry> shape;
                Com<ID2D1Layer> layer;
                if (!parts.empty() && SUCCEEDED(gfx.d2d->CreateRoundedRectangleGeometry(bg, &shape)) && SUCCEEDED(rt->CreateLayer(&layer))) {
                    rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), shape.p), layer.p);
                    for (size_t k = 0; k < parts.size(); k++) {
                        const Part& p = parts[k];
                        // the meeting edges on whole pixels; the bar's own end where it falls
                        float from = k ? std::round(p.from) : p.from, to = k + 1 < parts.size() ? std::round(p.to) : p.to;
                        D2D1_RECT_F r = D2D1::RectF(from, bar_y, to, bar_y + bar_h);
                        D2D1_GRADIENT_STOP gs[2] = { { 0.f, p.color }, { 1.f, p.color_end } };
                        Com<ID2D1GradientStopCollection> stops;
                        Com<ID2D1LinearGradientBrush> fade;
                        if (memcmp(&p.color, &p.color_end, sizeof p.color) && SUCCEEDED(rt->CreateGradientStopCollection(gs, 2, &stops))
                            && SUCCEEDED(rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(from, 0), D2D1::Point2F(to, 0)),
                                                                       stops.p, &fade))) {
                            rt->FillRectangle(r, fade.p);
                        } else {
                            accent->SetColor(p.color);
                            rt->FillRectangle(r, accent.p);
                        }
                    }
                    rt->PopLayer();
                }
                accent->SetColor(t.color);
            }
            /* Right under the bar, above the graph's strip, level across the tiles: what the bar
             * shows at the left and its reading at the right, as the tile's label and name stand
             * at the top (the network's totals with their arrows in their directions' colors).
             * A reading too wide for the room the label leaves is drawn narrower. Its capitals and
             * digits stand in the middle of the space between the bar and the strip (see the
             * drawing below). */
            if (size_t tab = t.usage.find(L'\t'); tab != std::wstring::npos) {
                std::wstring label = t.usage.substr(0, tab), value = t.usage.substr(tab + 1);
                float top = y0 + th * kUsageTop, bottom = y0 + th * kUsageBottom, room = usage_width(label) * 1.05f + 12.f;
                const float bar_edge = bar_y + bar_h, strip_edge = y0 + th * kGraphTop;
                if (auto* it = add(KindUsage, label, D2D1::RectF(lx, top, lx + room, bottom), col_dim))
                    it->bar_edge = bar_edge, it->strip_edge = strip_edge;
                if (auto* it = add(KindUsageValue, value, D2D1::RectF(lx + room, top, rx, bottom), col_dim)) {
                    it->bar_edge = bar_edge, it->strip_edge = strip_edge;
                    for (UINT32 i = 0; t.graph && i < it->text.size(); i++)
                        if (it->text[i] == L'↑' || it->text[i] == L'↓')
                            it->spans.push_back({ i, 1, it->text[i] == L'↓' ? down_color : t.color });
                }
            }
        }
        // A stacked unit and word keep the place of the wider of the two
        auto word_width = [&](const std::wstring& s) {
            Com<IDWriteTextFormat> f;
            Com<IDWriteTextLayout> layout;
            DWRITE_TEXT_METRICS mt {};
            if (SUCCEEDED(gfx.dwrite->CreateTextFormat(text_face, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                                       DWRITE_FONT_STRETCH_NORMAL, 100.f, L"en-us", &f))
                && SUCCEEDED(gfx.dwrite->CreateTextLayout(s.c_str(), UINT32(s.size()), f.p, 1e6f, 1e6f, &layout)))
                layout->GetMetrics(&mt);
            return mt.widthIncludingTrailingWhitespace;
        };
        for (Item& it : items)
            if (it.kind == KindClock && !it.stack_top.empty() && !it.stack_bottom.empty())
                it.qualifier = word_width(it.stack_bottom) > word_width(it.stack_top) ? it.stack_bottom : it.stack_top;
        // The two cells of the clock row share the tile's width; a gap between a number's unit and
        // the next number keeps "5.3 GHz  5.3 GHz" from running together
        for (Item& it : items)
            if (it.kind == KindClock && !it.qualifier.empty())
                it.qualifier = L" " + it.qualifier;

        // One size per kind: the largest that fits every item of that kind
        float sizes[KindCount];
        for (int k = 0; k < KindCount; k++)
            sizes[k] = styles[k].size;
        // A qualifier ("avg", "core") follows its value on the same line, small and dim
        /* A drawn mark in text of size `em`: its radius, how wide its ink is and how far the ink's
         * middle is right of the mark's centre (the fan's blades lean, so its ink is off centre) */
        struct MarkBox { float rad, ink, off; };
        auto mark_box = [&](Item::Mark mark, float em) -> MarkBox {
            float rad = em * 0.40f;
            if (mark == Item::MarkFan)
                return { rad, rad * (rotor_ink.right - rotor_ink.left), rad * (rotor_ink.left + rotor_ink.right) / 2 };
            if (mark == Item::MarkCase)
                return { rad, case_mark_shape(rad).w, 0.f };
            return { rad, rad * 1.24f, 0.f }; // the drop: round below
        };
        auto layout_for = [&](const Item& it, float size, float maxw, float maxh, Com<IDWriteTextLayout>& layout) -> bool {
            Com<IDWriteTextFormat> f;
            bool numbers = styles[it.kind].family == number_face;
            if (FAILED(gfx.dwrite->CreateTextFormat(styles[it.kind].family, nullptr, styles[it.kind].weight, DWRITE_FONT_STYLE_NORMAL,
                                                     numbers ? DWRITE_FONT_STRETCH_SEMI_CONDENSED : DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &f)))
                return false;
            f->SetTextAlignment(styles[it.kind].align);
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            // (a gauge's "%" sits against its number; a unit follows after a space; the clock's
            // AM/PM after a hair space of its own small size, so it reads as part of the time)
            bool tight = it.kind == KindGauge, small_space = it.kind == KindTime;
            std::wstring text = it.qualifier.empty() ? it.text : it.text + (tight ? L"" : small_space ? L"\u200a" : L" ") + it.qualifier;
            if (FAILED(gfx.dwrite->CreateTextLayout(text.c_str(), UINT32(text.size()), f.p, maxw, maxh, &layout)))
                return false;
            if (!it.qualifier.empty()) {
                DWRITE_TEXT_RANGE range = { UINT32(it.text.size() + (tight || small_space ? 0 : 1)), UINT32(it.qualifier.size() + (small_space ? 1 : 0)) };
                float qualifier_size = tight ? size * 0.5f : it.kind == KindClock ? small_px : size * kStack;
                layout->SetFontSize(std::max(12.f, std::floor(qualifier_size)), range);
                layout->SetFontWeight(DWRITE_FONT_WEIGHT_NORMAL, range);
                layout->SetFontFamilyName(text_face, range);
                layout->SetFontStretch(DWRITE_FONT_STRETCH_NORMAL, range);
            }
            return true;
        };
        auto measure = [&](const Item& it, float size, float& w, float& h) -> bool {
            Com<IDWriteTextLayout> layout;
            if (!layout_for(it, size, 1e6f, 1e6f, layout))
                return false;
            DWRITE_TEXT_METRICS mt {};
            layout->GetMetrics(&mt);
            w = mt.width, h = mt.height;
            return true;
        };
        /* The sizes must not follow the readings: "100%" is wider than "9%", "9.9" than "5",
         * and a size worked out from what a place shows right now grows and shrinks by a point
         * or two from one picture to the next. The loads, temperatures and rates are measured
         * with the usual widest reading instead (two digits), which gives the large size at all
         * times; a reading wider than that ("100%") is drawn narrower below, at the same height
         * (a network ring's number has two digits at most and its own rule, see `ring_rate`).
         * The other kinds are measured with their own text, digits
         * as the widest digit, so "1" against "8" makes no difference. */
        auto eights = [](std::wstring s) {
            for (wchar_t& c : s)
                if (c >= L'0' && c <= L'9')
                    c = L'8';
            return s;
        };
        auto steady = [](Kind k) { return k == KindGauge || k == KindFan || k == KindUsageValue; };
        auto usual = [&](const Item& it) {
            Item w = it;
            switch (it.kind) {
            case KindGauge: // a load (its "%" is the qualifier), a temperature or a network rate: two digits
                w.text = !it.text.empty() && it.text.back() == L'\u00B0' ? L"88\u00B0" : L"88";
                if (it.qualifier.empty() && w.text.size() == 2)
                    w.qualifier = L"%"; // (no reading, or a rate: measured like a load)
                break;
            case KindClock: // the card's core clock in MHz has three digits at rest and four at work
                // (the unit stands in the stack; the qualifier only keeps the wider word's place)
                w.text = it.stack_top.find(L"MHz") != std::wstring::npos || it.qualifier.find(L"MHz") != std::wstring::npos
                    ? std::wstring(L"8888")
                    : eights(it.text);
                break;
            case KindUsageValue: // (a usual reading; a longer one, the network's totals, is drawn narrower)
                w.text = L"88.8 of 88 GB";
                break;
            case KindFan: { // a fan's share or a temperature in two digits, turns a minute in four
                w.text.clear();
                for (size_t i = 0; i < it.text.size();) {
                    if (it.text[i] < L'0' || it.text[i] > L'9') {
                        w.text += it.text[i++];
                        continue;
                    }
                    while (i < it.text.size() && it.text[i] >= L'0' && it.text[i] <= L'9')
                        i++;
                    bool rpm = i >= it.text.size() || it.text[i] == L' ' || it.text[i] == L' ';
                    w.text += rpm ? L"8888" : L"88"; // ("100%" is drawn narrower, as in the rings)
                }
                break;
            }
            default:
                w.text = eights(it.text);
                break;
            }
            return w;
        };
        // (the small size first: the values row's stacks are measured with it)
        for (int pass = 0; pass < 2; pass++) {
            for (const Item& it : items) {
                float w = 0, h = 0;
                if ((it.kind == KindFan) != (pass == 0) || !measure(usual(it), styles[it.kind].size, w, h))
                    continue;
                // (the values row keeps a clear gap between one cell's word and the next number)
                float room = (it.rect.right - it.rect.left) * (it.kind == KindClock ? 0.9f : 0.96f);
                float scale = std::min(room / std::max(w, 1.f), (it.rect.bottom - it.rect.top) / std::max(h, 1.f));
                if (scale < 1.f)
                    sizes[it.kind] = std::min(sizes[it.kind], std::max(11.f, std::floor(styles[it.kind].size * scale)));
            }
            small_px = sizes[KindFan];
        }
        // The part's name is as large as the tile's title: the two share a size. The lines under
        // the bars are in the page's small size (a reading too wide for its room drawn narrower).
        sizes[KindLabel] = sizes[KindName] = std::min(sizes[KindLabel], sizes[KindName]);
        sizes[KindUsage] = sizes[KindUsageValue] = small_px;
        // (a line's reading keeps all the room its label, at that size, leaves)
        for (size_t k = 0; k + 1 < items.size(); k++)
            if (items[k].kind == KindUsage && items[k + 1].kind == KindUsageValue)
                items[k + 1].rect.left = items[k].rect.left + usage_width(items[k].text) * small_px / styles[KindUsage].size * 1.05f + 12.f;
        step("text laid out");
        Com<ID2D1SolidColorBrush> brush, clear;
        rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1), &brush);
        rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0), &clear);
        /* A gauge's "%" is centred on the height of its digits rather than sitting on their
         * baseline. DirectWrite can't raise part of a line, so the combined layout keeps placing
         * and measuring it (the widths and shared sizes stay as they were) with the sign drawn
         * invisibly, and the sign is drawn again on its own, raised by half the difference
         * between the digits' cap height and its own. */
        auto cap_height = [&](const wchar_t* family, DWRITE_FONT_WEIGHT weight, DWRITE_FONT_STRETCH stretch) {
            float cap = 0.7f;
            Com<IDWriteFontCollection> fonts;
            Com<IDWriteFontFamily> fam;
            Com<IDWriteFont> font;
            UINT32 index = 0;
            BOOL exists = FALSE;
            if (SUCCEEDED(gfx.dwrite->GetSystemFontCollection(&fonts, FALSE)) && SUCCEEDED(fonts->FindFamilyName(family, &index, &exists)) && exists
                && SUCCEEDED(fonts->GetFontFamily(index, &fam)) && SUCCEEDED(fam->GetFirstMatchingFont(weight, stretch, DWRITE_FONT_STYLE_NORMAL, &font))) {
                DWRITE_FONT_METRICS fm {};
                font->GetMetrics(&fm);
                if (fm.designUnitsPerEm && fm.capHeight)
                    cap = float(fm.capHeight) / fm.designUnitsPerEm;
            }
            return cap;
        };
        const float digit_cap = cap_height(number_face, styles[KindGauge].weight, DWRITE_FONT_STRETCH_SEMI_CONDENSED);
        const float sign_cap = cap_height(text_face, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL);
        std::vector<ID2D1SolidColorBrush*> span_brushes; // kept until the layouts are drawn
        // A text at the page's small size, with where its ink begins and ends (from its origin)
        // and its baseline: the openings' lines and the network rings' units are placed by ink
        struct Ink
        {
            Com<IDWriteTextLayout> layout;
            float left = 0, right = 0, base = 0, top = 0, bottom = 0; // top, bottom: where its ink begins and ends, from the baseline (up is -)
            float width() const { return right - left; }
        };
        Com<IDWriteTextFormat> small_format;
        gfx.dwrite->CreateTextFormat(text_face, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, small_px,
                                     L"en-us", &small_format);
        // The network rings' unit beside the number: two thirds of the small size (16 px on the
        // usual page), so it reads as part of the number and not as a line of its own
        const float unit_px = std::round(small_px * 2.f / 3.f);
        Com<IDWriteTextFormat> unit_format;
        gfx.dwrite->CreateTextFormat(text_face, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, unit_px,
                                     L"en-us", &unit_format);
        auto ink = [&](const std::wstring& s, IDWriteTextFormat* format = nullptr) {
            Ink out;
            DWRITE_TEXT_METRICS mt {};
            DWRITE_OVERHANG_METRICS om {};
            DWRITE_LINE_METRICS lm {};
            UINT32 n = 0;
            if (!format)
                format = small_format.p;
            if (!format || s.empty() || FAILED(gfx.dwrite->CreateTextLayout(s.c_str(), UINT32(s.size()), format, 1e4f, 1e4f, &out.layout)))
                return out;
            out.layout->GetMetrics(&mt);
            float w = std::max(mt.width, 1.f);
            out.layout->SetMaxWidth(w);
            out.layout->GetOverhangMetrics(&om);
            out.layout->GetLineMetrics(&lm, 1, &n);
            out.left = -om.left, out.right = w + om.right, out.base = lm.baseline, out.top = -om.top - lm.baseline;
            out.bottom = out.layout->GetMaxHeight() + om.bottom - lm.baseline;
            return out;
        };
        // Draws `t` with its ink starting at `x`, on the baseline `base`, `squeeze` times as wide
        auto draw_ink = [&](const Ink& t, float x, float base, D2D1_COLOR_F c, float squeeze = 1.f) {
            if (!t.layout)
                return;
            D2D1_MATRIX_3X2_F was;
            rt->GetTransform(&was);
            if (squeeze < 1.f)
                rt->SetTransform(D2D1::Matrix3x2F::Scale(squeeze, 1.f, D2D1::Point2F(x, 0)) * was);
            brush->SetColor(c);
            rt->DrawTextLayout(D2D1::Point2F(x - t.left, base - t.base), t.layout.p, brush.p);
            rt->SetTransform(was);
        };
        /* The network tile's arrows, the two in the line under the Today bar and the one under each
         * ring's number: the line's glyph in its face and size, each drawn on its own so that all
         * four have the same crisp shaft. Its ink is centred on `centre` taken to the nearest place
         * where the shaft (as thick as the text's strokes) falls on whole pixels: a pixel's edge
         * when even, a pixel's middle when odd; its baseline on a whole row. */
        Com<IDWriteTextFormat> arrow_format;
        gfx.dwrite->CreateTextFormat(text_face, nullptr, styles[KindUsageValue].weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     sizes[KindUsageValue], L"en-us", &arrow_format);
        auto arrow_ink = [&](wchar_t glyph) { return arrow_format ? ink(std::wstring(1, glyph), arrow_format.p) : Ink {}; };
        auto draw_arrow = [&](const Ink& arrow, float centre, float base, D2D1_COLOR_F c) {
            float shaft = std::max(1.f, std::round(sizes[KindUsageValue] / 12.f));
            float ax = int(shaft) % 2 ? std::floor(centre) + 0.5f : std::round(centre);
            draw_ink(arrow, ax - arrow.width() / 2, std::round(base), c);
        };
        /* A network ring's number, on the line of the other rings' numbers and in their size, with
         * its unit beside it written as a fraction: the unit ("Kb", "Mb", "Gb") over a thin bar
         * over "s", in the unit's size, set as the values row's unit-over-word stacks are: the two
         * lines' baselines as far apart, in proportion to the text, as "GHz" and "Avg" are (the
         * small size's gap plus a capital's height), the bar in the middle of the space between
         * the unit's baseline and the top of the "s", 1 px on whole pixels on the usual page (the
         * weight of the letters' strokes) and as wide as the wider text. The fraction is centred
         * on the digits' height, its bar on their middle line. Between number and fraction the
         * values row's space between a number and its stack, in proportion to the text (11 px on
         * the usual page), one value for every reading. The group stands as far from the ring's
         * inner edge on its left, at the rows the digits occupy, as on its right, at the rows the
         * fraction occupies (the ring is wider at the fraction's rows, so the group sits right of
         * the centre line and the digits keep away from the ring). The number has two digits at
         * most (see NetMeter::RingRate) and keeps the other rings' digits' shape and line. Its
         * direction's arrow under it is the arrow of the line under the Today bar, the same glyph
         * in the same face and size, on the ring's centre line, in the middle of the free space
         * between the digits and the opening's line. */
        // (what both rings share, made once a page when the first is drawn)
        struct RingShared
        {
            Com<IDWriteTextFormat> digits;
            Ink eight, per, opening_eight;
        };
        std::optional<RingShared> ring_shared;
        auto ring_rate = [&](const Item& it) {
            const float digits_px = sizes[KindGauge];
            if (!ring_shared) {
                RingShared s;
                if (FAILED(gfx.dwrite->CreateTextFormat(number_face, nullptr, styles[KindGauge].weight, DWRITE_FONT_STYLE_NORMAL,
                                                         DWRITE_FONT_STRETCH_SEMI_CONDENSED, digits_px, L"en-us", &s.digits)))
                    return;
                s.eight = ink(L"8", s.digits.p), s.per = ink(L"s", unit_format.p), s.opening_eight = ink(L"8");
                ring_shared = std::move(s);
            }
            const RingShared& shared = *ring_shared;
            Com<IDWriteTextLayout> layout;
            if (!layout_for(it, digits_px, 1e4f, it.rect.bottom - it.rect.top, layout))
                return;
            // (the baseline the other rings' numbers have: the same layout in the same place)
            DWRITE_TEXT_METRICS tm {};
            DWRITE_LINE_METRICS lm {};
            UINT32 lines = 0;
            layout->GetMetrics(&tm);
            layout->GetLineMetrics(&lm, 1, &lines);
            const float base = it.rect.top + tm.top + lm.baseline;
            Ink number = ink(it.text, shared.digits.p), unit = ink(it.ring_unit, unit_format.p);
            const Ink &per = shared.per, &eight = shared.eight;
            const float digits_top = base + eight.top, digits_bottom = base + eight.bottom;
            const float stack_w = std::ceil(std::max(unit.width(), per.width()));
            // The fraction's rows: the bar on the digits' middle line, the lines about it
            float bar = std::max(1.f, std::round(small_px / 24.f));
            float bar_y = std::round((digits_top + digits_bottom) / 2 - bar / 2);
            // (the values row's stacks: their baselines 0.2 of the size plus a capital apart, which
            // lands on whole pixels as drawn: 22 px at 24, so 15 px at 16)
            float lines_apart = std::round(unit_px * std::round(small_px * (0.2f + sign_cap)) / small_px);
            float above = std::round((lines_apart + per.top - bar) / 2); // (the space over the bar: half the room to the "s")
            const float least = std::max(1.f, std::round(small_px / 12.f)); // (at least 2 px clear on each side of the bar)
            if (above < least)
                lines_apart += least - above, above = least;
            if (float below = lines_apart + per.top - bar - above; below < least)
                lines_apart += std::ceil(least - below);
            float unit_base = bar_y - above, per_base = unit_base + lines_apart;
            const float gap = std::round(unit_px * 17.f / 24.f); // (the values row: 17 px before a 24 px stack)
            // The group, its stack's left side at `sx` (a whole pixel, so the bar is crisp)
            auto draw_group = [&](ID2D1RenderTarget* to, ID2D1SolidColorBrush* with, float sx, float squeeze) {
                auto put = [&](const Ink& t, float x, float base, float sq) {
                    if (!t.layout)
                        return;
                    D2D1_MATRIX_3X2_F was;
                    to->GetTransform(&was);
                    if (sq < 1.f)
                        to->SetTransform(D2D1::Matrix3x2F::Scale(sq, 1.f, D2D1::Point2F(x, 0)) * was);
                    to->DrawTextLayout(D2D1::Point2F(x - t.left, base - t.base), t.layout.p, with);
                    to->SetTransform(was);
                };
                put(number, sx - gap - number.width() * squeeze, base, squeeze);
                put(unit, sx + (stack_w - unit.width()) / 2, unit_base, 1.f);
                put(per, sx + (stack_w - per.width()) / 2, per_base, 1.f);
                to->FillRectangle(D2D1::RectF(sx, bar_y, sx + stack_w, bar_y + bar), with);
            };
            /* The group's place, by its ink as drawn: the same clear space to the ring's inner edge
             * on its left (at the digits' rows) and on its right (at the fraction's), row by row.
             * The group is drawn once more, alone, into a small bitmap, in its own color (how much
             * of a text's edge pixels Direct2D covers depends on the color), and its ink read back
             * (a pixel counts as ink from 3/8 covered, about where it shows against the card). On
             * a smaller page the digits are drawn narrower rather than nearer the ring than 4.5 px
             * on the usual page. */
            struct Clear { float left = 0, right = 0; bool ok = false; }; // clear space with the stack's left side at 0
            const int oy = int(std::floor(std::min(digits_top, unit_base + unit.top))) - 3;
            const int rows = int(std::ceil(std::max(digits_bottom, per_base + per.bottom))) + 3 - oy;
            auto clearances = [&](float squeeze) {
                Clear c;
                const int ox = int(std::ceil(number.width() + gap)) + 4, cols = ox + int(stack_w) + 8;
                Com<IWICBitmap> bm;
                Com<ID2D1RenderTarget> mt;
                Com<ID2D1SolidColorBrush> ink_brush;
                D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
                    D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
                if (FAILED(gfx.wic->CreateBitmap(UINT(cols), UINT(rows), GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bm))
                    || FAILED(gfx.d2d->CreateWicBitmapRenderTarget(bm.p, &props, &mt))
                    || FAILED(mt->CreateSolidColorBrush(it.color, &ink_brush)))
                    return c;
                mt->BeginDraw();
                mt->Clear(D2D1::ColorF(0, 0, 0, 0));
                mt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
                mt->SetTransform(D2D1::Matrix3x2F::Translation(float(ox), float(-oy)));
                draw_group(mt.p, ink_brush.p, 0.f, squeeze);
                if (FAILED(mt->EndDraw()))
                    return c;
                Com<IWICBitmapLock> lock;
                WICRect all = { 0, 0, cols, rows };
                UINT stride = 0, size = 0;
                BYTE* px = nullptr;
                if (FAILED(bm->Lock(&all, WICBitmapLockRead, &lock)) || FAILED(lock->GetStride(&stride)) || FAILED(lock->GetDataPointer(&size, &px)))
                    return c;
                c.left = c.right = 1e6f;
                for (int y = 0; y < rows; y++) {
                    const BYTE* row = px + size_t(y) * stride;
                    int first = -1, last = -1;
                    for (int x = 0; x < cols; x++)
                        if (row[x * 4 + 3] >= 96)
                            last = x, first = first < 0 ? x : first;
                    if (first < 0)
                        continue;
                    float dy = float(oy + y) + 0.5f - it.ring_cy;
                    float half = std::sqrt(std::max(0.f, it.ring_inner * it.ring_inner - dy * dy));
                    c.left = std::min(c.left, float(first - ox) - (it.ring_cx - half)); // (plus where the stack's left side goes)
                    c.right = std::min(c.right, (it.ring_cx + half) - float(last + 1 - ox)); // (minus it)
                }
                c.ok = c.left < 1e5f;
                return c;
            };
            // (a reading whose text, ring and sizes are those of the last page keeps its place: the
            // read-back is about 0.25 ms a ring)
            RingPlace key { it.text, it.ring_unit, { it.color.r, it.color.g, it.color.b }, it.ring_cx, it.ring_cy, it.ring_inner, base, digits_px, small_px };
            std::optional<RingPlace>& kept = ring_places[it.ring_up ? 1 : 0];
            float sx = 0, squeeze = 1.f;
            if (kept && *kept == key)
                sx = kept->sx, squeeze = kept->squeeze;
            else {
                const float least_clear = small_px * 4.5f / 24.f;
                Clear c = clearances(1.f);
                float even = (c.right - c.left) / 2; // where the stack's left side makes both sides the same
                if (c.ok && (c.right + c.left) / 2 < least_clear) {
                    squeeze = std::clamp(1.f - (2 * least_clear - c.right - c.left) / std::max(number.width(), 1.f), 0.5f, 1.f);
                    if (Clear n = clearances(squeeze); n.ok)
                        c = n;
                    else // (no second bitmap: the narrower digits' left side, worked out)
                        c.left += number.width() * (1 - squeeze);
                    even = (c.right - c.left) / 2;
                }
                if (!c.ok) // (no bitmap: the group centred)
                    even = it.ring_cx + (number.width() + gap - stack_w) / 2;
                sx = std::round(even);
                if (c.ok)
                    key.sx = sx, key.squeeze = squeeze, kept = std::move(key);
                else
                    kept.reset();
            }
            brush->SetColor(it.color);
            draw_group(rt.p, brush.p, sx, squeeze);
            // The arrow (see draw_arrow): on the centre line, in the middle of the space between
            // the digits' ink and the opening line's
            Ink arrow = arrow_ink(it.ring_up ? L'\u2191' : L'\u2193');
            float opening_top = it.ring_wy + small_px * sign_cap / 2 + shared.opening_eight.top; // the opening's line's digits' ink top (see Opening)
            draw_arrow(arrow, it.ring_cx, std::round((digits_bottom + opening_top) / 2 - (arrow.top + arrow.bottom) / 2), it.color);
        };
        for (const Item& it : items) {
            if (it.fit_only)
                continue;
            if (!it.ring_unit.empty()) {
                ring_rate(it);
                continue;
            }
            // A reading wider than its place at the steady size: the same height, drawn narrower
            float place_w = it.rect.right - it.rect.left, squeeze = 1.f, need_w = 0, need_h = 0;
            D2D1_RECT_F place = it.rect;
            if (steady(it.kind) && measure(it, sizes[it.kind], need_w, need_h) && need_w > place_w)
                squeeze = place_w / need_w;
            Com<IDWriteTextLayout> layout;
            if (!layout_for(it, sizes[it.kind], place_w / squeeze, place.bottom - place.top, layout))
                continue;
            if (it.strip_edge > it.bar_edge) {
                /* The line under a bar, by the band its capitals and digits fill, from the capitals'
                 * top to the baseline (not by its descenders): as many clear rows from the bar's
                 * last row to the capitals as from the baseline to the strip's first row, the odd
                 * row above. A row counts as the bar's or the strip's when they cover any of it.
                 * The text is hinted, so its capitals fill whole rows: their height in rows is the
                 * size's cap height rounded, and the baseline stands on a row's edge. */
                DWRITE_TEXT_METRICS m {};
                DWRITE_LINE_METRICS l {};
                UINT32 n = 0;
                layout->GetMetrics(&m);
                layout->GetLineMetrics(&l, 1, &n);
                const float first_clear = std::ceil(it.bar_edge - 1.f / 64), strip_row = std::floor(it.strip_edge + 1.f / 64);
                const float caps = std::round(sizes[it.kind] * sign_cap);
                const float base = strip_row - std::floor((strip_row - first_clear - caps) / 2);
                const float shift = base - (place.top + m.top + l.baseline);
                place.top += shift, place.bottom += shift;
            }
            auto colour_range = [&](UINT32 start, UINT32 length, D2D1_COLOR_F c) {
                ID2D1SolidColorBrush* b = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(c, &b))) {
                    layout->SetDrawingEffect(b, { start, length });
                    span_brushes.push_back(b);
                }
            };
            bool raised_sign = it.kind == KindGauge && !it.qualifier.empty();
            bool stacked = !it.stack_top.empty() && !it.qualifier.empty();
            if (raised_sign)
                layout->SetDrawingEffect(clear.p, { UINT32(it.text.size()), UINT32(it.qualifier.size()) });
            else if (stacked)
                layout->SetDrawingEffect(clear.p, { UINT32(it.text.size() + 1), UINT32(it.qualifier.size()) });
            else if (!it.qualifier.empty())
                colour_range(UINT32(it.text.size() + 1), UINT32(it.qualifier.size()), it.qualifier_color);
            // (the network's arrows keep their place in the line, drawn apart: see draw_arrow)
            std::vector<Span> arrows;
            for (const Span& s : it.spans)
                if (s.length == 1 && (it.text[s.start] == L'↑' || it.text[s.start] == L'↓') && arrow_format) {
                    layout->SetDrawingEffect(clear.p, { s.start, 1 });
                    arrows.push_back(s);
                } else
                    colour_range(s.start, s.length, s.color);
            D2D1_POINT_2F at = D2D1::Point2F(place.left, place.top);
            brush->SetColor(it.color);
            D2D1_MATRIX_3X2_F before;
            rt->GetTransform(&before);
            if (squeeze < 1.f)
                rt->SetTransform(D2D1::Matrix3x2F::Scale(squeeze, 1.f, D2D1::Point2F(place.left, 0)) * before);
            rt->DrawTextLayout(at, layout.p, brush.p, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            DWRITE_TEXT_METRICS tm {};
            DWRITE_LINE_METRICS lm {};
            UINT32 lines = 0;
            layout->GetMetrics(&tm);
            layout->GetLineMetrics(&lm, 1, &lines);
            float baseline = at.y + tm.top + lm.baseline;
            if (stacked) {
                // The unit over the word, both in the page's small size and closely set, the
                // pair centred on the digits' height
                DWRITE_HIT_TEST_METRICS hm {};
                FLOAT sx = 0, sy = 0;
                layout->HitTestTextPosition(UINT32(it.text.size() + 2), FALSE, &sx, &sy, &hm);
                float small = small_px, gap = small * 0.2f;
                float middle = baseline - sizes[it.kind] * digit_cap / 2;
                bool two = !it.stack_bottom.empty();
                float top_base = two ? middle - gap / 2 : middle + small * sign_cap / 2;
                float bottom_base = middle + gap / 2 + small * sign_cap;
                Com<IDWriteTextFormat> f;
                if (SUCCEEDED(gfx.dwrite->CreateTextFormat(text_face, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                                           DWRITE_FONT_STRETCH_NORMAL, small, L"en-us", &f))) {
                    auto line = [&](const std::wstring& s, float base, D2D1_COLOR_F c) {
                        Com<IDWriteTextLayout> one;
                        DWRITE_LINE_METRICS ol {};
                        UINT32 n = 0;
                        if (s.empty() || FAILED(gfx.dwrite->CreateTextLayout(s.c_str(), UINT32(s.size()), f.p, 1e6f, 1e6f, &one)))
                            return;
                        one->GetLineMetrics(&ol, 1, &n);
                        brush->SetColor(c);
                        rt->DrawTextLayout(D2D1::Point2F(at.x + sx, base - ol.baseline), one.p, brush.p);
                    };
                    line(it.stack_top, top_base, it.qualifier_color);
                    if (two)
                        line(it.stack_bottom, bottom_base, col_dim_large);
                }
            }
            if (squeeze < 1.f)
                rt->SetTransform(before);
            if (squeeze < 1.f)
                rt->SetTransform(D2D1::Matrix3x2F::Scale(squeeze, 1.f, D2D1::Point2F(place.left, 0)) * before);
            if (raised_sign) {
                // Where the combined layout put the sign, and the line's baseline
                DWRITE_TEXT_METRICS tm {};
                DWRITE_LINE_METRICS lm {};
                DWRITE_HIT_TEST_METRICS hm {};
                UINT32 lines = 0;
                FLOAT sx = 0, sy = 0;
                layout->GetMetrics(&tm);
                layout->GetLineMetrics(&lm, 1, &lines);
                layout->HitTestTextPosition(UINT32(it.text.size()), FALSE, &sx, &sy, &hm);
                float digits = sizes[it.kind], sign = std::max(12.f, std::floor(digits * 0.5f));
                float baseline = at.y + tm.top + lm.baseline - (digits * digit_cap - sign * sign_cap) / 2;
                Com<IDWriteTextFormat> f;
                Com<IDWriteTextLayout> alone;
                if (SUCCEEDED(gfx.dwrite->CreateTextFormat(text_face, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                                           DWRITE_FONT_STRETCH_NORMAL, sign, L"en-us", &f))
                    && SUCCEEDED(gfx.dwrite->CreateTextLayout(it.qualifier.c_str(), UINT32(it.qualifier.size()), f.p, 1e6f, 1e6f, &alone))) {
                    DWRITE_LINE_METRICS sl {};
                    alone->GetLineMetrics(&sl, 1, &lines);
                    brush->SetColor(it.qualifier_color);
                    rt->DrawTextLayout(D2D1::Point2F(at.x + sx, baseline - sl.baseline), alone.p, brush.p);
                }
            }
            if (squeeze < 1.f)
                rt->SetTransform(before);
            for (const Span& s : arrows) {
                // Where the line put the arrow's ink (in a line drawn narrower, where it put its middle)
                DWRITE_HIT_TEST_METRICS hm {};
                FLOAT hx = 0, hy = 0;
                layout->HitTestTextPosition(s.start, FALSE, &hx, &hy, &hm);
                Ink arrow = arrow_ink(it.text[s.start]);
                float centre = at.x + hx + (arrow.left + arrow.right) / 2;
                draw_arrow(arrow, place.left + (centre - place.left) * squeeze, baseline, s.color);
            }
        }
        // The openings' lines (see Opening), their digits and marks centred on the line's height,
        // the same space beside every mark in every line (about 8 px on the usual page)
        for (const Opening& o : openings) {
            const float s = small_px, gap = s * 0.35f, base = o.wy + s * sign_cap / 2;
            const float dot_r = s / 12.f, dot_gap = s * 0.45f; // a pair's dot (4 px across on the usual page) and the space beside it
            struct Laid
            {
                Ink text;
                MarkBox box {};
                float w = 0, slot = 0, squeeze = 1, digits_mid = 0, x = 0; // x: where its slot begins
            };
            std::vector<Laid> laid(o.pieces.size());
            for (size_t k = 0; k < o.pieces.size(); k++) {
                const Piece& p = o.pieces[k];
                Laid& l = laid[k];
                if (p.text.empty()) {
                    l.box = mark_box(p.mark, s);
                    l.w = l.slot = l.box.ink;
                    continue;
                }
                l.text = ink(p.text);
                l.w = l.slot = l.text.width();
                l.digits_mid = l.w / 2;
                if (!p.value)
                    continue;
                // A value: one wider than two digits with what follows them ("88%") is drawn
                // narrower to that width; a narrower one ("0", "--") keeps its own width, so the
                // space beside its mark is the same as beside any other. A speed in turns a
                // minute ("1450") is held to four digits instead. Where its digits' ink is.
                size_t last = p.text.find_last_of(L"0123456789-");
                std::wstring after = last == std::wstring::npos ? L"" : p.text.substr(last + 1);
                if (!after.empty()) {
                    Ink d = ink(p.text.substr(0, last + 1));
                    l.digits_mid = (d.left + d.right) / 2 - l.text.left;
                }
                bool rpm = last != std::wstring::npos && last >= 3;
                float usual = ink((rpm ? L"8888" : L"88") + after).width();
                if (l.w > usual + 0.5f)
                    l.squeeze = usual / l.w, l.digits_mid *= l.squeeze, l.w = usual;
                l.slot = l.w;
            }
            auto place_after = [&](size_t from, float x) { // pieces from `from` on, left to right from x
                for (size_t k = from; k < laid.size(); k++)
                    laid[k].x = x, x += laid[k].slot + gap;
            };
            if (o.form == LineForm::Centred || laid.size() < 2) {
                float total = -gap;
                for (const Laid& l : laid)
                    total += l.slot + gap;
                place_after(0, o.cx - total / 2);
            } else if (o.form == LineForm::Digits) {
                // The value's digits on the centre line; what is before it to its left
                Laid& v = laid.back();
                float ink_left = o.cx - v.digits_mid;
                v.x = ink_left - (v.slot - v.w) / 2;
                float x = ink_left - gap;
                for (size_t k = laid.size() - 1; k-- > 0;)
                    x -= laid[k].slot, laid[k].x = x, x -= gap;
            } else if (laid.size() == 4) {
                // Pair: the dot on the centre line; each side outward from it: the dot's space (a
                // little wider than a mark's, so the two values read as two), the value, a
                // mark's space, the mark. A side that would pass its bounds closes all the spaces
                // up evenly.
                float need_l = dot_r + laid[1].slot + laid[0].slot, need_r = dot_r + laid[2].slot + laid[3].slot;
                float c = std::round(o.cx); // (the dot's centre, see below)
                float f = std::min({ 1.f, (c - o.lo - need_l) / (dot_gap + gap), (o.hi - c - need_r) / (dot_gap + gap) });
                f = std::max(f, 0.5f);
                laid[1].x = c - dot_r - dot_gap * f - laid[1].slot;
                laid[0].x = laid[1].x - gap * f - laid[0].slot;
                laid[2].x = c + dot_r + dot_gap * f;
                laid[3].x = laid[2].x + laid[2].slot + gap * f;
            }
            // A line wider than the ring is drawn narrower about the centre line
            float reach = 0;
            for (const Laid& l : laid)
                reach = std::max({ reach, o.cx - l.x, l.x + l.slot - o.cx });
            float narrow = o.form == LineForm::Pair ? 1.f : std::min(1.f, (o.R + 2.f) / std::max(reach, 1.f));
            D2D1_MATRIX_3X2_F was;
            rt->GetTransform(&was);
            if (narrow < 1.f)
                rt->SetTransform(D2D1::Matrix3x2F::Scale(narrow, 1.f, D2D1::Point2F(o.cx, 0)) * was);
            for (size_t k = 0; k < laid.size(); k++) {
                const Piece& p = o.pieces[k];
                const Laid& l = laid[k];
                if (p.text.empty()) {
                    brush->SetColor(p.color);
                    draw_mark(p.mark, D2D1::Point2F(l.x + l.slot / 2 - l.box.off, o.wy), l.box.rad, brush.p);
                } else {
                    draw_ink(l.text, l.x + (l.slot - l.w) / 2, base, p.color, l.squeeze);
                }
            }
            if (o.form == LineForm::Pair && laid.size() == 4) {
                // (round, in the marks' grey, at the middle of the digits' height; centred on a
                // pixel corner, so a dot of 4 px fills a crisp 4 x 4 block)
                brush->SetColor(mark_col);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(std::round(o.cx), std::round(o.wy)), dot_r, dot_r), brush.p);
            }
            rt->SetTransform(was);
        }
        for (auto* b : span_brushes)
            b->Release();
        hr = rt->EndDraw();
        if (FAILED(hr)) {
            step("drawing failed", hr);
            return nullptr;
        }
        rt.Reset();
        step("drawn; encoding the JPEG");

        Canvas c(cw, ch);
        if (FAILED(bitmap->CopyPixels(nullptr, cw * 4, UINT(c.px.size()), c.px.data())))
            return nullptr;
        return gfx.EncodeJpeg(Graphics::ToPanel(c, rotation), 0.85f);
    }
};

Panel::Panel(lianli::Manager& lcd) : impl(std::make_unique<Impl>(&lcd)) { }

bool Panel::RenderToFile(const std::wstring& path, Rotation rotation, const StatsOptions& options)
{
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Impl impl(nullptr, false);
    if (!impl.gfx.Init())
        return false;
    impl.ram->Query(); // (no memory temperatures in a file render)
    impl.cpu.Tick();
    impl.net.Tick(); // (only for the adapter's name; its traffic is made up below)
    Sleep(1200); // the meters need two samples
    impl.demo_history = true;
    // A made-up minute of traffic: a download burst, steady upload with a burst of its own after
    // it (so both lines of the graph show), some idle noise
    impl.net.down_hist.clear();
    impl.net.up_hist.clear();
    for (int i = 0; i < 60; i++) {
        float t = i / 59.f;
        float burst = std::exp(-std::pow((t - 0.55f) / 0.12f, 2.f)) * 180e6f + std::exp(-std::pow((t - 0.2f) / 0.05f, 2.f)) * 40e6f;
        float noise = 0.4e6f + 0.35e6f * std::sin(i * 1.7f) * std::sin(i * 0.37f);
        impl.net.down_hist.push_back(burst + noise);
        float sending = std::exp(-std::pow((t - 0.8f) / 0.06f, 2.f)) * 62e6f;
        impl.net.up_hist.push_back(2.2e6f + 1.8e6f * std::sin(i * 0.5f) * std::sin(i * 0.5f) + sending);
    }
    impl.net.down_bps = impl.net.down_hist.back();
    impl.net.up_bps = impl.net.up_hist.back();
    // and made-up values for what the panel remembers (a render neither reads nor writes them),
    // so the picture is the same on every PC: a gigabit line, a day of ordinary use
    impl.net.link_bps = 1000000000;
    impl.net.fastest_down = impl.net.fastest_up = 1e9;
    impl.net.today_in = uint64_t(12.4 * 1024 * 1024 * 1024);
    impl.net.today_out = uint64_t(1.1 * 1024 * 1024 * 1024);
    auto jpeg = impl.RenderStats(rotation, options);
    if (!jpeg)
        return false;
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f)
        return false;
    fwrite(jpeg->data(), 1, jpeg->size(), f);
    fclose(f);
    return true;
}

Panel::~Panel() = default;

void Panel::Set(const Settings& settings)
{
    {
        std::lock_guard lock(impl->mutex);
        if (impl->settings == settings)
            return;
        impl->settings = settings;
        impl->changed = true;
    }
    impl->cond.notify_all();
}

std::wstring Panel::Status() const
{
    std::lock_guard lock(impl->mutex);
    return impl->status.Text();
}

struct CpuTemperatureReader::Impl
{
    std::mutex mutex;
    std::condition_variable cond;
    std::thread thread;
    bool quit = false;
    uint64_t asked = 0;
    std::atomic<int> celsius { temperature_not_read };

    void Run()
    {
        SetThreadDescription(GetCurrentThread(), L"Lightswitch CPU temperature");
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        {
            MemorySensorReader helper;
            AfterburnerReader afterburner;
            sensors::External external;
            CpuTemperatureSource source;
            std::unique_lock lock(mutex);
            while (!quit) {
                if (GetTickCount64() - asked > 10000) {
                    celsius = temperature_not_read;
                    cond.wait(lock, [&] { return quit || GetTickCount64() - asked <= 10000; });
                    continue;
                }
                lock.unlock();
                celsius = source.Pick(
                    helper.CpuTemperature(), [&] { return afterburner.CpuTemperature(); }, [&] { return external.CpuTemperature(); },
                    [&] { return external.Source(); });
                lock.lock();
                cond.wait_for(lock, std::chrono::seconds(2), [&] { return quit; });
            }
            external.Close(); // its WMI connection belongs to this thread's apartment
        }
        CoUninitialize();
    }
};

CpuTemperatureReader::CpuTemperatureReader() : impl(std::make_unique<Impl>()) { }

CpuTemperatureReader::~CpuTemperatureReader()
{
    {
        std::lock_guard lock(impl->mutex);
        impl->quit = true;
    }
    impl->cond.notify_all();
    if (impl->thread.joinable())
        impl->thread.join();
}

int CpuTemperatureReader::Read()
{
    {
        std::lock_guard lock(impl->mutex);
        bool idle = GetTickCount64() - impl->asked > 10000;
        impl->asked = GetTickCount64();
        if (!impl->thread.joinable())
            impl->thread = std::thread([this] { impl->Run(); });
        else if (!idle)
            return impl->celsius;
    }
    impl->cond.notify_all();
    return impl->celsius;
}

} // namespace screen
