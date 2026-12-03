#include "codec/JpegCodec.h"

#include <cstdint>

#include <Windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <spdlog/fmt/fmt.h>

#include "ra/common/ComPtr.h"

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

}  // namespace ra::client
