#include "castlemist/format/wic_image.h"

#include <windows.h>

#include <wincodec.h>
#include <wrl/client.h>

namespace castlemist::wic {

namespace {

using Microsoft::WRL::ComPtr;

void ensure_com_initialized() {
    // Archive decoding and the web render surface may use different threads.
    struct Apartment {
        HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
    };
    thread_local Apartment apartment;
}

template<class T>
bool valid_frame(int width, int height, const std::vector<T>& pixels) {
    return width > 0 && height > 0 && pixels.size() == size_t(width) * height &&
           pixels.size() <= UINT32_MAX / sizeof(T);
}

template<class T>
bool write_png(IWICImagingFactory* factory, IStream* stream, int width, int height,
               std::vector<T>& pixels) {
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    const auto required = sizeof(T) == 2 ? GUID_WICPixelFormat16bppGray : GUID_WICPixelFormat32bppBGRA;
    WICPixelFormatGUID format = required;
    return SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
           SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) &&
           SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
           SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(width, height)) &&
           SUCCEEDED(frame->SetPixelFormat(&format)) && format == required &&
           SUCCEEDED(frame->WritePixels(height, UINT(width * sizeof(T)), UINT(pixels.size() * sizeof(T)),
                                        reinterpret_cast<BYTE*>(pixels.data()))) &&
           SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

template<class T>
bool save_png(const wchar_t* path, int width, int height, std::vector<T>& pixels) {
    if (!path || !valid_frame(width, height, pixels)) return false;
    ensure_com_initialized();
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&factory))) &&
           SUCCEEDED(factory->CreateStream(&stream)) &&
           SUCCEEDED(stream->InitializeFromFilename(path, GENERIC_WRITE)) &&
           write_png(factory.Get(), stream.Get(), width, height, pixels);
}

} // namespace

bool save_opaque_png(const wchar_t* path, int width, int height, std::vector<uint32_t> pixels) {
    for (auto& p : pixels) p |= 0xff000000;
    return save_png(path, width, height, pixels);
}

bool save_bgra_png(const wchar_t* path, int width, int height, std::vector<uint32_t> pixels) {
    return save_png(path, width, height, pixels);
}

bool save_gray16_png(const wchar_t* path, int width, int height, std::vector<uint16_t> pixels) {
    return save_png(path, width, height, pixels);
}

std::vector<uint8_t> encode_opaque_png(int width, int height, std::vector<uint32_t> pixels) {
    if (!valid_frame(width, height, pixels)) return {};
    for (auto& p : pixels) p |= 0xff000000;
    ensure_com_initialized();
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IStream> stream;
    ULARGE_INTEGER size{};
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(&factory))) ||
        FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        !write_png(factory.Get(), stream.Get(), width, height, pixels) ||
        FAILED(stream->Seek({}, STREAM_SEEK_END, &size)) || size.HighPart ||
        FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr))) return {};
    std::vector<uint8_t> data(size.LowPart);
    if (stream->Read(data.data(), size.LowPart, nullptr) != S_OK) return {};
    return data;
}

std::optional<WicImage> decode(const uint8_t* data, size_t size) {
    if (data == nullptr || size == 0) {
        return std::nullopt;
    }

    ensure_com_initialized();

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
        return std::nullopt;
    }

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream))) {
        return std::nullopt;
    }
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(size)))) {
        return std::nullopt;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder))) {
        return std::nullopt;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) {
        return std::nullopt;
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter))) {
        return std::nullopt;
    }
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                      WICBitmapPaletteTypeCustom))) {
        return std::nullopt;
    }

    UINT width = 0;
    UINT height = 0;
    if (FAILED(converter->GetSize(&width, &height)) || width == 0 || height == 0) {
        return std::nullopt;
    }

    WicImage image;
    image.width = width;
    image.height = height;
    image.rgba.resize(static_cast<size_t>(width) * height * 4);

    const UINT stride = width * 4;
    if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(image.rgba.size()), image.rgba.data()))) {
        return std::nullopt;
    }

    return image;
}

} // namespace castlemist::wic
