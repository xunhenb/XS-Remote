#include "codec/OpenH264Encoder.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

#include <Windows.h>
#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include "codec_api.h"

namespace ra::client {
namespace {

#if defined(_WIN64)
constexpr const wchar_t* kDllName = L"openh264-2.5.0-win64.dll";
#else
constexpr const wchar_t* kDllName = L"openh264-2.5.0-win32.dll";
#endif
constexpr const wchar_t* kDllFallback = L"openh264.dll";

using CreateEncoderFn = int (*)(ISVCEncoder**);
using DestroyEncoderFn = void (*)(ISVCEncoder*);

struct OpenH264Api {
    HMODULE module = nullptr;
    CreateEncoderFn create = nullptr;
    DestroyEncoderFn destroy = nullptr;
};

OpenH264Api& api() {
    static OpenH264Api instance;
    static std::once_flag once;
    std::call_once(once, []() {
#ifdef RA_ENABLE_OPENH264
        instance.create = &WelsCreateSVCEncoder;
        instance.destroy = &WelsDestroySVCEncoder;
#else
        wchar_t modulePath[MAX_PATH]{};
        const DWORD length = ::GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
        const std::wstring directory =
            length > 0 ? std::wstring(modulePath, length) : std::wstring();
        const std::size_t slash = directory.find_last_of(L"\\/");
        const std::wstring base =
            slash == std::wstring::npos ? std::wstring() : directory.substr(0, slash + 1);
        for (const wchar_t* name : {kDllName, kDllFallback}) {
            const std::wstring local = base + name;
            instance.module = ::LoadLibraryW(local.c_str());
            if (instance.module == nullptr) {
                instance.module = ::LoadLibraryW(name);
            }
            if (instance.module != nullptr) {
                break;
            }
        }
        if (instance.module != nullptr) {
            instance.create = reinterpret_cast<CreateEncoderFn>(
                ::GetProcAddress(instance.module, "WelsCreateSVCEncoder"));
            instance.destroy = reinterpret_cast<DestroyEncoderFn>(
                ::GetProcAddress(instance.module, "WelsDestroySVCEncoder"));
        }
#endif
    });
    return instance;
}

void bgraToI420(const std::uint8_t* bgra, int width, int height, int stride,
                std::uint8_t* i420) {
    std::uint8_t* y = i420;
    std::uint8_t* u = i420 + static_cast<std::size_t>(width) * height;
    std::uint8_t* v = u + static_cast<std::size_t>(width / 2) * (height / 2);
    for (int row = 0; row < height; ++row) {
        const std::uint8_t* src = bgra + static_cast<std::size_t>(row) * stride;
        std::uint8_t* dstY = y + static_cast<std::size_t>(row) * width;
        for (int col = 0; col < width; ++col) {
            const int b = src[col * 4 + 0];
            const int g = src[col * 4 + 1];
            const int r = src[col * 4 + 2];
            const int luma = ((47 * r + 157 * g + 16 * b + 128) >> 8) + 16;
            dstY[col] = static_cast<std::uint8_t>(std::clamp(luma, 16, 235));
        }
    }
    for (int row = 0; row < height; row += 2) {
        const std::uint8_t* src0 = bgra + static_cast<std::size_t>(row) * stride;
        const std::uint8_t* src1 =
            bgra + static_cast<std::size_t>(std::min(row + 1, height - 1)) * stride;
        std::uint8_t* dstU = u + static_cast<std::size_t>(row / 2) * (width / 2);
        std::uint8_t* dstV = v + static_cast<std::size_t>(row / 2) * (width / 2);
        for (int col = 0; col < width; col += 2) {
            int b = 0, g = 0, r = 0;
            for (const int offset : {0, 4}) {
                b += src0[col * 4 + offset + 0] + src1[col * 4 + offset + 0];
                g += src0[col * 4 + offset + 1] + src1[col * 4 + offset + 1];
                r += src0[col * 4 + offset + 2] + src1[col * 4 + offset + 2];
            }
            b /= 4;
            g /= 4;
            r /= 4;
            const int uu = ((-26 * r - 86 * g + 112 * b + 128) >> 8) + 128;
            const int vv = ((112 * r - 102 * g - 10 * b + 128) >> 8) + 128;
            dstU[col / 2] = static_cast<std::uint8_t>(std::clamp(uu, 16, 240));
            dstV[col / 2] = static_cast<std::uint8_t>(std::clamp(vv, 16, 240));
        }
    }
}

}  // namespace

struct OpenH264Encoder::Impl {
    ISVCEncoder* encoder = nullptr;
    int width = 0;
    int height = 0;
    int fps = 30;
    int bitrateKbps = 2000;
    std::vector<std::uint8_t> i420;
    std::string label = "OpenH264";

    void destroy() {
        if (encoder != nullptr) {
            encoder->Uninitialize();
            if (api().destroy != nullptr) {
                api().destroy(encoder);
            }
            encoder = nullptr;
        }
    }
};

OpenH264Encoder::OpenH264Encoder() : m_impl(std::make_unique<Impl>()) {}

OpenH264Encoder::~OpenH264Encoder() {
    m_impl->destroy();
}

bool OpenH264Encoder::available() {
    return api().create != nullptr && api().destroy != nullptr;
}

std::string OpenH264Encoder::name() const {
    return m_impl->label;
}

common::Result<void> OpenH264Encoder::configure(
    int width, int height, int fps, int bitrateKbps) {
    if (width <= 0 || height <= 0 || fps <= 0 || bitrateKbps <= 0) {
        return common::Result<void>::failure("invalid OpenH264 parameters");
    }
    if (width % 2 != 0 || height % 2 != 0) {
        return common::Result<void>::failure("OpenH264 requires even dimensions");
    }
    if (!available()) {
        return common::Result<void>::failure(
            "OpenH264 DLL not found (openh264-2.5.0-win64/win32.dll)");
    }
    if (m_impl->encoder != nullptr && m_impl->width == width &&
        m_impl->height == height && m_impl->fps == fps) {
        setBitrate(bitrateKbps);
        return common::Result<void>{};
    }

    m_impl->destroy();
    ISVCEncoder* encoder = nullptr;
    if (api().create(&encoder) != 0 || encoder == nullptr) {
        return common::Result<void>::failure("WelsCreateSVCEncoder failed");
    }

    SEncParamExt parameters{};
    encoder->GetDefaultParams(&parameters);
    parameters.iUsageType = CAMERA_VIDEO_REAL_TIME;
    parameters.iPicWidth = width;
    parameters.iPicHeight = height;
    parameters.iTargetBitrate = bitrateKbps * 1000;
    parameters.iRCMode = RC_BITRATE_MODE;
    parameters.fMaxFrameRate = static_cast<float>(fps);
    parameters.iTemporalLayerNum = 1;
    parameters.iSpatialLayerNum = 1;
    parameters.bEnableDenoise = false;
    parameters.bEnableBackgroundDetection = false;
    parameters.bEnableAdaptiveQuant = false;
    parameters.bEnableFrameSkip = true;
    parameters.bEnableLongTermReference = false;
    parameters.iMultipleThreadIdc = 4;
    parameters.uiIntraPeriod = 3000;
    parameters.eSpsPpsIdStrategy = CONSTANT_ID;
    parameters.bPrefixNalAddingCtrl = false;
    parameters.iEntropyCodingModeFlag = 0;

    SSpatialLayerConfig& layer = parameters.sSpatialLayers[0];
    layer.iVideoWidth = width;
    layer.iVideoHeight = height;
    layer.fFrameRate = static_cast<float>(fps);
    layer.iSpatialBitrate = bitrateKbps * 1000;
    layer.uiProfileIdc = PRO_BASELINE;

    if (encoder->InitializeExt(&parameters) != 0) {
        api().destroy(encoder);
        return common::Result<void>::failure("OpenH264 InitializeExt failed");
    }

    m_impl->encoder = encoder;
    m_impl->width = width;
    m_impl->height = height;
    m_impl->fps = fps;
    m_impl->bitrateKbps = bitrateKbps;
    m_impl->i420.resize(static_cast<std::size_t>(width) * height * 3 / 2);
    spdlog::info("OpenH264 encoder: {}x{}@{} {} kbps", width, height, fps,
                 bitrateKbps);
    return common::Result<void>{};
}

void OpenH264Encoder::setBitrate(int bitrateKbps) {
    if (bitrateKbps <= 0) {
        return;
    }
    m_impl->bitrateKbps = bitrateKbps;
    if (m_impl->encoder == nullptr) {
        return;
    }
    int bitsPerSecond = bitrateKbps * 1000;
    m_impl->encoder->SetOption(ENCODER_OPTION_BITRATE, &bitsPerSecond);
}

common::Result<EncodedVideoFrame> OpenH264Encoder::encode(
    const std::uint8_t* bgra, int width, int height, int stride,
    bool forceKeyframe) {
    if (bgra == nullptr || width <= 0 || height <= 0 || stride <= 0) {
        return common::Result<EncodedVideoFrame>::failure("invalid BGRA frame");
    }
    if (m_impl->encoder == nullptr || width != m_impl->width ||
        height != m_impl->height) {
        const auto configured = configure(width, height, m_impl->fps,
                                          m_impl->bitrateKbps);
        if (!configured) {
            return common::Result<EncodedVideoFrame>::failure(configured.error());
        }
    }

    if (m_impl->i420.size() != static_cast<std::size_t>(width) * height * 3 / 2) {
        m_impl->i420.resize(static_cast<std::size_t>(width) * height * 3 / 2);
    }
    bgraToI420(bgra, width, height, stride, m_impl->i420.data());

    if (forceKeyframe) {
        m_impl->encoder->ForceIntraFrame(true);
    }

    SSourcePicture picture{};
    picture.iPicWidth = width;
    picture.iPicHeight = height;
    picture.iColorFormat = videoFormatI420;
    picture.iStride[0] = width;
    picture.iStride[1] = width / 2;
    picture.iStride[2] = width / 2;
    picture.pData[0] = m_impl->i420.data();
    picture.pData[1] = m_impl->i420.data() + static_cast<std::size_t>(width) * height;
    picture.pData[2] = picture.pData[1] +
                       static_cast<std::size_t>(width / 2) * (height / 2);

    SFrameBSInfo info{};
    const int result = m_impl->encoder->EncodeFrame(&picture, &info);
    if (result != 0) {
        return common::Result<EncodedVideoFrame>::failure(
            fmt::format("OpenH264 EncodeFrame failed: {}", result));
    }
    EncodedVideoFrame frame;
    if (info.eFrameType == videoFrameTypeSkip ||
        info.eFrameType == videoFrameTypeInvalid) {
        return frame;
    }
    for (int layerIndex = 0; layerIndex < info.iLayerNum; ++layerIndex) {
        const SLayerBSInfo& layer = info.sLayerInfo[layerIndex];
        std::size_t layerBytes = 0;
        for (int nalIndex = 0; nalIndex < layer.iNalCount; ++nalIndex) {
            layerBytes += static_cast<std::size_t>(layer.pNalLengthInByte[nalIndex]);
        }
        if (layerBytes > 0 && layer.pBsBuf != nullptr) {
            frame.bytes.insert(frame.bytes.end(), layer.pBsBuf,
                               layer.pBsBuf + layerBytes);
        }
    }
    frame.keyframe = info.eFrameType == videoFrameTypeIDR ||
                     info.eFrameType == videoFrameTypeI;
    return frame;
}

}  // namespace ra::client
