// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "ScreenPicture.hpp"

#include "WinSdk.h"

#include <ole2.h>
#include <utility>
#include <wincodec.h>

namespace lianli {

namespace {
constexpr size_t max_jpeg = 512000; // the panels refuse bigger ones

/// Releases what it holds when it goes
template <class T>
struct Held
{
    T* p = nullptr;
    Held() = default;
    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;
    ~Held()
    {
        if (p)
            p->Release();
    }
    T* operator->() const { return p; }
    T** operator&() { return &p; }
};
} // namespace

struct PictureFitter::Imaging
{
    bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    IWICImagingFactory* wic = nullptr;
    Imaging()
    {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
            wic = nullptr;
    }
    ~Imaging()
    {
        if (wic)
            wic->Release();
        if (com)
            CoUninitialize();
    }

    /// `scaled` as a JPEG of that quality; empty when it can't be made
    std::vector<uint8_t> Encode(IWICBitmapSource* scaled, UINT w, UINT h, float quality)
    {
        Held<IStream> stream;
        Held<IWICBitmapEncoder> encoder;
        Held<IWICBitmapFrameEncode> frame;
        Held<IPropertyBag2> options;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))
            || FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder))
            || FAILED(encoder->Initialize(stream.p, WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, &options)))
            return {};
        if (options.p) {
            PROPBAG2 names[2] = {};
            names[0].pstrName = const_cast<LPOLESTR>(L"ImageQuality");
            names[1].pstrName = const_cast<LPOLESTR>(L"JpegYCrCbSubsampling");
            VARIANT values[2];
            VariantInit(&values[0]);
            VariantInit(&values[1]);
            values[0].vt = VT_R4;
            values[0].fltVal = quality;
            values[1].vt = VT_UI1;
            values[1].bVal = WICJpegYCrCbSubsampling420;
            options->Write(2, names, values);
        }
        WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
        if (FAILED(frame->Initialize(options.p)) || FAILED(frame->SetSize(w, h)) || FAILED(frame->SetPixelFormat(&format))
            || FAILED(frame->WriteSource(scaled, nullptr)) || FAILED(frame->Commit()) || FAILED(encoder->Commit()))
            return {};
        STATSTG stat {};
        LARGE_INTEGER start {};
        if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || FAILED(stream->Seek(start, STREAM_SEEK_SET, nullptr)))
            return {};
        std::vector<uint8_t> out(size_t(stat.cbSize.QuadPart));
        ULONG read = 0;
        if (FAILED(stream->Read(out.data(), ULONG(out.size()), &read)) || read != out.size())
            return {};
        return out;
    }
};

PictureFitter::~PictureFitter()
{
    Release();
}

void PictureFitter::Release()
{
    delete std::exchange(imaging, nullptr);
}

PictureFitter::Jpeg PictureFitter::Fit(const Jpeg& jpeg, unsigned width)
{
    if (jpeg == source)
        return fitted;
    source = jpeg;
    fitted.reset();
    if (!jpeg || jpeg->empty() || !width)
        return nullptr;
    if (!imaging)
        imaging = new Imaging;
    if (!imaging->wic)
        return nullptr;
    Held<IWICStream> in;
    Held<IWICBitmapDecoder> decoder;
    Held<IWICBitmapFrameDecode> frame;
    Held<IWICBitmapScaler> scaler;
    Held<IWICFormatConverter> pixels;
    UINT w = 0, h = 0;
    if (FAILED(imaging->wic->CreateStream(&in))
        || FAILED(in->InitializeFromMemory(const_cast<BYTE*>(jpeg->data()), DWORD(jpeg->size())))
        || FAILED(imaging->wic->CreateDecoderFromStream(in.p, nullptr, WICDecodeMetadataCacheOnDemand, &decoder))
        || FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || !w || !h
        || FAILED(imaging->wic->CreateBitmapScaler(&scaler))
        || FAILED(scaler->Initialize(frame.p, width, h, WICBitmapInterpolationModeFant))
        || FAILED(imaging->wic->CreateFormatConverter(&pixels))
        || FAILED(pixels->Initialize(scaler.p, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom)))
        return nullptr;
    for (float quality : { 0.85f, 0.64f, 0.48f, 0.36f }) {
        std::vector<uint8_t> out = imaging->Encode(pixels.p, width, h, quality);
        if (out.empty())
            break;
        if (out.size() <= max_jpeg) {
            fitted = std::make_shared<std::vector<uint8_t>>(std::move(out));
            break;
        }
    }
    return fitted;
}

} // namespace lianli
