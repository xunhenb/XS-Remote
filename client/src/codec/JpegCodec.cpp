#include "codec/JpegCodec.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include <Windows.h>
#include <objbase.h>
#include <spdlog/fmt/fmt.h>

namespace ra::client {
namespace {

common::Result<void> createFactory(common::ComPtr<IWICImagingFactory>& factory) {
    if (factory) {
        return common::Result<void>{};
    }
    const HRESULT result = ::CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IWICImagingFactory),
        reinterpret_cast<void**>(factory.GetAddressOf()));
    if (FAILED(result)) {
        return common::Result<void>::failure(fmt::format(
            "CoCreateInstance(WICImagingFactory) failed: 0x{:08X}",
            static_cast<std::uint32_t>(result)));
    }
    return common::Result<void>{};
}

}  // namespace

WicJpegEncoder::WicJpegEncoder() {
    const HRESULT comResult = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    m_comInitialized = SUCCEEDED(comResult);
    const auto created = createFactory(m_factory);
    if (!created) {
        // 延迟到 encode 再报错，避免构造函数丢失错误信息。
    }
}

WicJpegEncoder::~WicJpegEncoder() {
    m_factory.Reset();
    if (m_comInitialized) {
        ::CoUninitialize();
    }
}

common::Result<void> WicJpegEncoder::ensureFactory() {
    return createFactory(m_factory);
}

common::Result<std::vector<std::uint8_t>> WicJpegEncoder::encode(
    const std::uint8_t* bgra, int width, int height, int stride, int quality) {
    if (bgra == nullptr || width <= 0 || height <= 0 || stride <= 0) {
        return common::Result<std::vector<std::uint8_t>>::failure(
            "invalid BGRA frame for JPEG encode");
    }
    auto factoryReady = ensureFactory();
    if (!factoryReady) {
        return common::Result<std::vector<std::uint8_t>>::failure(
            factoryReady.error());
    }

    common::ComPtr<IWICBitmap> bitmap;
    HRESULT result = m_factory->CreateBitmapFromMemory(
        static_cast<UINT>(width), static_cast<UINT>(height),
        GUID_WICPixelFormat32bppBGRA, static_cast<UINT>(stride),
        static_cast<UINT>(stride) * static_cast<UINT>(height),
        const_cast<BYTE*>(bgra), bitmap.GetAddressOf());
    if (FAILED(result)) {
        return common::Result<std::vector<std::uint8_t>>::failure(fmt::format(
            "WIC CreateBitmapFromMemory failed: 0x{:08X}",
            static_cast<std::uint32_t>(result)));
    }

    common::ComPtr<IStream> stream;
    result = ::CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf());
    if (FAILED(result)) {
        return common::Result<std::vector<std::uint8_t>>::failure(
            "CreateStreamOnHGlobal failed");
    }

    common::ComPtr<IWICBitmapEncoder> encoder;
    result = m_factory->CreateEncoder(
        GUID_ContainerFormatJpeg, nullptr, encoder.GetAddressOf());
    if (SUCCEEDED(result)) {
        result = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    }
    common::ComPtr<IWICBitmapFrameEncode> frame;
    common::ComPtr<IPropertyBag2> properties;
    if (SUCCEEDED(result)) {
        result = encoder->CreateNewFrame(
            frame.GetAddressOf(), properties.GetAddressOf());
    }
    if (SUCCEEDED(result)) {
        PROPBAG2 option{};
        option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT value{};
        value.vt = VT_R4;
        value.fltVal = std::clamp(quality, 1, 100) / 100.0f;
        properties->Write(1, &option, &value);
        result = frame->Initialize(properties.Get());
    }
    if (SUCCEEDED(result)) {
        result = frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height));
    }
    if (SUCCEEDED(result)) {
        result = frame->SetResolution(96.0, 96.0);
    }
    if (SUCCEEDED(result)) {
        result = frame->WriteSource(bitmap.Get(), nullptr);
    }
    if (SUCCEEDED(result)) {
        result = frame->Commit();
    }
    if (SUCCEEDED(result)) {
        result = encoder->Commit();
    }
    if (FAILED(result)) {
        return common::Result<std::vector<std::uint8_t>>::failure(fmt::format(
            "JPEG encode failed: 0x{:08X}", static_cast<std::uint32_t>(result)));
    }

    STATSTG statistics{};
    result = stream->Stat(&statistics, STATFLAG_NONAME);
    if (FAILED(result) || statistics.cbSize.QuadPart > 64ull * 1024 * 1024) {
        return common::Result<std::vector<std::uint8_t>>::failure(
            "JPEG stream size invalid");
    }
    LARGE_INTEGER zero{};
    stream->Seek(zero, STREAM_SEEK_SET, nullptr);
    std::vector<std::uint8_t> output(
        static_cast<std::size_t>(statistics.cbSize.QuadPart));
    ULONG read = 0;
    result = stream->Read(output.data(), static_cast<ULONG>(output.size()), &read);
    if (FAILED(result) || read != output.size()) {
        return common::Result<std::vector<std::uint8_t>>::failure(
            "JPEG stream read failed");
    }
    return output;
}

common::Result<DecodedImage> decodeImageFile(
    const std::filesystem::path& path) {
    const HRESULT comResult = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool ownsCom = SUCCEEDED(comResult);
    common::ComPtr<IWICImagingFactory> factory;
    const auto factoryReady = createFactory(factory);
    if (!factoryReady) {
        if (ownsCom) ::CoUninitialize();
        return common::Result<DecodedImage>::failure(factoryReady.error());
    }

    common::ComPtr<IWICBitmapDecoder> decoder;
    HRESULT result = factory->CreateDecoderFromFilename(
        path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
        decoder.GetAddressOf());
    if (FAILED(result)) {
        if (ownsCom) ::CoUninitialize();
        return common::Result<DecodedImage>::failure("WIC image open failed");
    }
    common::ComPtr<IWICBitmapFrameDecode> frame;
    result = decoder->GetFrame(0, frame.GetAddressOf());
    common::ComPtr<IWICFormatConverter> converter;
    if (SUCCEEDED(result)) {
        result = factory->CreateFormatConverter(converter.GetAddressOf());
    }
    if (SUCCEEDED(result)) {
        result = converter->Initialize(
            frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
            nullptr, 0.0, WICBitmapPaletteTypeCustom);
    }
    if (FAILED(result)) {
        if (ownsCom) ::CoUninitialize();
        return common::Result<DecodedImage>::failure("WIC image decode failed");
    }
    UINT width = 0;
    UINT height = 0;
    converter->GetSize(&width, &height);
    if (width == 0 || height == 0 || width > 8192 || height > 8192) {
        if (ownsCom) ::CoUninitialize();
        return common::Result<DecodedImage>::failure("invalid image dimensions");
    }
    DecodedImage image;
    image.width = static_cast<int>(width);
    image.height = static_cast<int>(height);
    image.bgra.resize(static_cast<std::size_t>(width) * height * 4);
    result = converter->CopyPixels(
        nullptr, width * 4, static_cast<UINT>(image.bgra.size()), image.bgra.data());
    if (ownsCom) ::CoUninitialize();
    if (FAILED(result)) {
        return common::Result<DecodedImage>::failure("WIC image copy failed");
    }
    return image;
}

WicJpegDecoder::WicJpegDecoder() {
    const HRESULT comResult = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    m_comInitialized = SUCCEEDED(comResult);
    const auto created = createFactory(m_factory);
    (void)created;
}

WicJpegDecoder::~WicJpegDecoder() {
    m_factory.Reset();
    if (m_comInitialized) {
        ::CoUninitialize();
    }
}

common::Result<void> WicJpegDecoder::ensureFactory() {
    return createFactory(m_factory);
}

common::Result<DecodedImage> WicJpegDecoder::decode(
    const std::uint8_t* jpeg, std::size_t size) {
    if (jpeg == nullptr || size == 0) {
        return common::Result<DecodedImage>::failure("empty JPEG");
    }
    auto factoryReady = ensureFactory();
    if (!factoryReady) {
        return common::Result<DecodedImage>::failure(factoryReady.error());
    }

    common::ComPtr<IStream> stream;
    HRESULT result = ::CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf());
    if (FAILED(result)) {
        return common::Result<DecodedImage>::failure(
            "CreateStreamOnHGlobal failed");
    }
    ULONG written = 0;
    result = stream->Write(jpeg, static_cast<ULONG>(size), &written);
    if (FAILED(result) || written != size) {
        return common::Result<DecodedImage>::failure("JPEG stream write failed");
    }
    LARGE_INTEGER zero{};
    stream->Seek(zero, STREAM_SEEK_SET, nullptr);

    common::ComPtr<IWICBitmapDecoder> decoder;
    result = m_factory->CreateDecoderFromStream(
        stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
        decoder.GetAddressOf());
    if (FAILED(result)) {
        return common::Result<DecodedImage>::failure(fmt::format(
            "WIC decoder create failed: 0x{:08X}",
            static_cast<std::uint32_t>(result)));
    }

    common::ComPtr<IWICBitmapFrameDecode> frame;
    result = decoder->GetFrame(0, frame.GetAddressOf());
    if (FAILED(result)) {
        return common::Result<DecodedImage>::failure("WIC GetFrame failed");
    }

    common::ComPtr<IWICFormatConverter> converter;
    result = m_factory->CreateFormatConverter(converter.GetAddressOf());
    if (SUCCEEDED(result)) {
        result = converter->Initialize(
            frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
            nullptr, 0.0, WICBitmapPaletteTypeCustom);
    }
    if (FAILED(result)) {
        return common::Result<DecodedImage>::failure(
            "WIC pixel format conversion failed");
    }

    UINT width = 0;
    UINT height = 0;
    converter->GetSize(&width, &height);
    if (width == 0 || height == 0 || width > 16384 || height > 16384) {
        return common::Result<DecodedImage>::failure("decoded JPEG size invalid");
    }

    DecodedImage image;
    image.width = static_cast<int>(width);
    image.height = static_cast<int>(height);
    image.bgra.resize(static_cast<std::size_t>(width) * height * 4);
    result = converter->CopyPixels(
        nullptr, width * 4, static_cast<UINT>(image.bgra.size()), image.bgra.data());
    if (FAILED(result)) {
        return common::Result<DecodedImage>::failure("WIC CopyPixels failed");
    }
    return image;
}

}  // namespace ra::client
