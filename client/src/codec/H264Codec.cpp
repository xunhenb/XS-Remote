#define INITGUID
#include <windows.h>

#include "codec/H264Codec.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <codecapi.h>
#include <wmcodecdsp.h>

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include "ra/common/ComPtr.h"
#include "ra/common/Text.h"

namespace ra::client {
namespace {

using common::ComPtr;

// 系统里没有 mfuuid.lib（MinGW 环境），这里显式给出两个 COM 类/接口 ID。
constexpr GUID kClsidH264Encoder = {
    0x6ca50344, 0x051a, 0x4ded, {0x97, 0x79, 0xa4, 0x33, 0x05, 0x16, 0x75, 0x7e}};
constexpr GUID kClsidH264Decoder = {
    0x62ce7e72, 0x4c71, 0x4d20, {0xb1, 0x5f, 0x71, 0x74, 0x1d, 0x29, 0x2f, 0x3c}};
constexpr GUID kIidCodecApi = {
    0x901db4c7, 0x31ce, 0x41dc, {0x85, 0xa2, 0x8f, 0xa0, 0xbf, 0x58, 0x77, 0xdf}};

constexpr LONGLONG kTicksPerSecond = 10'000'000;

bool ensureMediaFoundation() {
    static std::once_flag once;
    static HRESULT result = E_FAIL;
    std::call_once(once, []() { result = ::MFStartup(MF_VERSION); });
    return SUCCEEDED(result);
}

std::string hrText(HRESULT hr) {
    return fmt::format("HRESULT 0x{:08X}", static_cast<unsigned>(hr));
}

ComPtr<IMFMediaType> makeVideoType(
    const GUID& subtype, int width, int height, int fps, int bitrateKbps) {
    ComPtr<IMFMediaType> type;
    if (FAILED(::MFCreateMediaType(type.GetAddressOf()))) {
        return type;
    }
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    type->SetGUID(MF_MT_SUBTYPE, subtype);
    type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (width > 0 && height > 0) {
        ::MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE,
                             static_cast<UINT32>(width),
                             static_cast<UINT32>(height));
    }
    if (fps > 0) {
        ::MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE,
                              static_cast<UINT32>(fps), 1);
    }
    ::MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (bitrateKbps > 0) {
        type->SetUINT32(MF_MT_AVG_BITRATE,
                        static_cast<UINT32>(bitrateKbps) * 1000u);
    }
    return type;
}

bool isAsync(IMFTransform* transform) {
    IMFAttributes* attributes = nullptr;
    UINT32 async = 0;
    if (SUCCEEDED(transform->GetAttributes(&attributes)) && attributes) {
        attributes->GetUINT32(MF_TRANSFORM_ASYNC, &async);
        attributes->Release();
    }
    return async != 0;
}

void unlockAsync(IMFTransform* transform) {
    IMFAttributes* attributes = nullptr;
    if (SUCCEEDED(transform->GetAttributes(&attributes)) && attributes) {
        attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
        attributes->Release();
    }
}

ComPtr<IMFMediaEventGenerator> eventGenerator(IMFTransform* transform) {
    ComPtr<IMFMediaEventGenerator> generator;
    IMFMediaEventGenerator* raw = nullptr;
    if (SUCCEEDED(transform->QueryInterface(
            IID_PPV_ARGS(&raw))) && raw != nullptr) {
        generator.Attach(raw);
    }
    return generator;
}

void drainEvents(IMFMediaEventGenerator* generator) {
    if (generator == nullptr) {
        return;
    }
    for (;;) {
        IMFMediaEvent* event = nullptr;
        if (FAILED(generator->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event))) {
            break;
        }
        event->Release();
    }
}

// 把一帧 BGRA 转成 BT.709 limited-range NV12。
void bgraToNv12(const std::uint8_t* bgra, int width, int height, int stride,
                std::uint8_t* nv12) {
    std::uint8_t* y = nv12;
    std::uint8_t* uv = nv12 + static_cast<std::size_t>(width) * height;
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
        std::uint8_t* dst = uv + static_cast<std::size_t>(row / 2) * width;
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
            const int u = ((-26 * r - 86 * g + 112 * b + 128) >> 8) + 128;
            const int v = ((112 * r - 102 * g - 10 * b + 128) >> 8) + 128;
            dst[col] = static_cast<std::uint8_t>(std::clamp(u, 16, 240));
            dst[col + 1] = static_cast<std::uint8_t>(std::clamp(v, 16, 240));
        }
    }
}

// BT.709 limited-range NV12 -> BGRA。
void nv12ToBgra(const std::uint8_t* nv12, int width, int height, int stride,
                std::uint8_t* bgra) {
    const std::uint8_t* y = nv12;
    const std::uint8_t* uv = nv12 + static_cast<std::size_t>(stride) * height;
    for (int row = 0; row < height; ++row) {
        const std::uint8_t* srcY = y + static_cast<std::size_t>(row) * stride;
        const std::uint8_t* srcUV = uv + static_cast<std::size_t>(row / 2) * stride;
        std::uint8_t* dst = bgra + static_cast<std::size_t>(row) * width * 4;
        for (int col = 0; col < width; ++col) {
            const int c = srcY[col] - 16;
            const int u = srcUV[(col & ~1)] - 128;
            const int v = srcUV[(col & ~1) + 1] - 128;
            const int r = (298 * c + 459 * v + 128) >> 8;
            const int g = (298 * c - 55 * u - 136 * v + 128) >> 8;
            const int b = (298 * c + 541 * u + 128) >> 8;
            dst[col * 4 + 0] = static_cast<std::uint8_t>(std::clamp(b, 0, 255));
            dst[col * 4 + 1] = static_cast<std::uint8_t>(std::clamp(g, 0, 255));
            dst[col * 4 + 2] = static_cast<std::uint8_t>(std::clamp(r, 0, 255));
            dst[col * 4 + 3] = 255;
        }
    }
}

bool hasSps(const std::uint8_t* data, std::size_t size) {
    for (std::size_t index = 0; index + 4 < size; ++index) {
        if (data[index] == 0 && data[index + 1] == 0) {
            const std::size_t header = data[index + 2] == 1 ? 3
                                                           : (data[index + 2] == 0 &&
                                                              data[index + 3] == 1 ? 4
                                                                                  : 0);
            if (header != 0) {
                const std::size_t nal = index + header;
                if (nal < size && (data[nal] & 0x1F) == 7) {
                    return true;
                }
                index = nal;
            }
        }
    }
    return false;
}

struct PulledSample {
    std::vector<std::uint8_t> bytes;
    bool keyframe = false;
    LONGLONG timestamp = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

// 从 MFT 取一个输出样本；返回 S_OK/S_FALSE（暂无输出）/失败码。
HRESULT pullSample(IMFTransform* transform, IMFMediaEventGenerator* generator,
                   int timeoutMs, PulledSample& output) {
    for (int attempt = 0; attempt <= timeoutMs; ++attempt) {
        MFT_OUTPUT_STREAM_INFO info{};
        if (FAILED(transform->GetOutputStreamInfo(0, &info))) {
            return E_FAIL;
        }
        ComPtr<IMFSample> allocated;
        if ((info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) == 0) {
            if (FAILED(::MFCreateSample(allocated.GetAddressOf()))) {
                return E_OUTOFMEMORY;
            }
            ComPtr<IMFMediaBuffer> buffer;
            if (FAILED(::MFCreateMemoryBuffer(info.cbSize, buffer.GetAddressOf()))) {
                return E_OUTOFMEMORY;
            }
            allocated->AddBuffer(buffer.Get());
        }

        MFT_OUTPUT_DATA_BUFFER data{};
        data.dwStreamID = 0;
        data.pSample = allocated.Get();
        DWORD status = 0;
        const HRESULT hr = transform->ProcessOutput(0, 1, &data, &status);

        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            ComPtr<IMFMediaType> available;
            if (SUCCEEDED(transform->GetOutputAvailableType(
                    0, 0, available.GetAddressOf())) && available.Get() != nullptr) {
                available->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
                transform->SetOutputType(0, available.Get(), 0);
            }
            drainEvents(generator);
            continue;
        }
        if (hr == S_OK) {
            ComPtr<IMFSample> sample;
            sample.Attach(data.pSample != nullptr ? data.pSample : allocated.Get());
            if (data.pSample != nullptr) {
                (void)allocated.Detach();
            }
            if (data.pEvents != nullptr) {
                data.pEvents->Release();
            }
            UINT32 clean = 0;
            if (SUCCEEDED(sample->GetUINT32(MFSampleExtension_CleanPoint, &clean))) {
                output.keyframe = clean != 0;
            }
            sample->GetSampleTime(&output.timestamp);
            ComPtr<IMFMediaBuffer> buffer;
            if (FAILED(sample->ConvertToContiguousBuffer(buffer.GetAddressOf())) ||
                buffer.Get() == nullptr) {
                return E_FAIL;
            }
            BYTE* pointer = nullptr;
            DWORD length = 0;
            if (FAILED(buffer->Lock(&pointer, nullptr, &length))) {
                return E_FAIL;
            }
            output.bytes.assign(pointer, pointer + length);
            buffer->Unlock();
            return S_OK;
        }
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT || hr == E_UNEXPECTED) {
            drainEvents(generator);
            ::Sleep(1);
            continue;
        }
        return hr;
    }
    return S_FALSE;
}

bool submitSample(IMFTransform* transform, IMFMediaEventGenerator* generator,
                  IMFSample* sample, int timeoutMs) {
    for (int attempt = 0; attempt <= timeoutMs; ++attempt) {
        const HRESULT hr = transform->ProcessInput(0, sample, 0);
        if (hr != MF_E_NOTACCEPTING) {
            return SUCCEEDED(hr);
        }
        drainEvents(generator);
        ::Sleep(1);
    }
    return false;
}

std::string wideToUtf8(const wchar_t* text) {
    return text != nullptr ? common::toUtf8(text) : std::string{};
}

}  // namespace

// ---------------------------------------------------------------------------
// H264Encoder
// ---------------------------------------------------------------------------

struct H264Encoder::Impl {
    ComPtr<IMFTransform> transform;
    ComPtr<IMFMediaEventGenerator> events;
    ComPtr<ICodecAPI> codecApi;
    std::vector<std::uint8_t> nv12;
    std::vector<std::uint8_t> sequenceHeader;
    int width = 0;
    int height = 0;
    int fps = 30;
    int bitrateKbps = 4000;
    LONGLONG frameIndex = 0;
    int pendingBitrate = 0;
    bool bitrateDirty = false;
    std::chrono::steady_clock::time_point lastRebuild{};
    bool hardware = false;
    std::string label;
    bool streaming = false;

    void teardown() {
        if (transform.Get() != nullptr && streaming) {
            transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        streaming = false;
        codecApi.Reset();
        events.Reset();
        transform.Reset();
        sequenceHeader.clear();
    }
};

H264Encoder::H264Encoder() : m_impl(std::make_unique<Impl>()) {}

H264Encoder::~H264Encoder() {
    m_impl->teardown();
}

bool H264Encoder::isAvailable() {
    if (!ensureMediaFoundation()) {
        return false;
    }
    MFT_REGISTER_TYPE_INFO h264Output{MFMediaType_Video, MFVideoFormat_H264};
    IMFActivate** activates = nullptr;
    UINT32 count = 0;
    ::MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE, nullptr,
                &h264Output, &activates, &count);
    if (activates != nullptr) {
        for (UINT32 index = 0; index < count; ++index) {
            activates[index]->Release();
        }
        ::CoTaskMemFree(activates);
    }
    if (count > 0) {
        return true;
    }
    IMFTransform* software = nullptr;
    if (SUCCEEDED(::CoCreateInstance(kClsidH264Encoder, nullptr,
                                     CLSCTX_INPROC_SERVER,
                                     IID_PPV_ARGS(&software))) &&
        software != nullptr) {
        software->Release();
        return true;
    }
    return false;
}

bool H264Encoder::hardware() const noexcept {
    return m_impl->hardware;
}

std::string H264Encoder::name() const {
    return m_impl->label.empty() ? "MF-H264" : m_impl->label;
}

common::Result<void> H264Encoder::configure(
    int width, int height, int fps, int bitrateKbps) {
    if (width <= 0 || height <= 0 || fps <= 0 || bitrateKbps <= 0) {
        return common::Result<void>::failure("invalid H.264 encoder parameters");
    }
    if (!ensureMediaFoundation()) {
        return common::Result<void>::failure("MFStartup failed");
    }
    if (m_impl->transform.Get() != nullptr && m_impl->width == width &&
        m_impl->height == height && m_impl->fps == fps) {
        if (bitrateKbps != m_impl->bitrateKbps) {
            m_impl->pendingBitrate = bitrateKbps;
            m_impl->bitrateDirty = true;
        }
        return common::Result<void>{};
    }
    return rebuild(width, height, fps, bitrateKbps);
}

common::Result<void> H264Encoder::rebuild(
    int width, int height, int fps, int bitrateKbps) {
    m_impl->teardown();
    m_impl->width = width;
    m_impl->height = height;
    m_impl->fps = fps;
    m_impl->bitrateKbps = bitrateKbps;
    m_impl->frameIndex = 0;

    auto outputType = makeVideoType(MFVideoFormat_H264, width, height, fps,
                                    bitrateKbps);
    if (outputType.Get() == nullptr) {
        return common::Result<void>::failure("cannot create H.264 output type");
    }
    outputType->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);

    // 1) 硬件 MFT：NVENC / QSV / AMF 都以硬件 MFT 的形式注册。
    MFT_REGISTER_TYPE_INFO h264Output{MFMediaType_Video, MFVideoFormat_H264};
    IMFActivate** activates = nullptr;
    UINT32 count = 0;
    ::MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER,
                MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, nullptr,
                &h264Output, &activates, &count);
    for (UINT32 index = 0; index < count && m_impl->transform.Get() == nullptr;
         ++index) {
        ComPtr<IMFTransform> candidate;
        IMFTransform* raw = nullptr;
        if (FAILED(activates[index]->ActivateObject(IID_PPV_ARGS(&raw))) ||
            raw == nullptr) {
            continue;
        }
        candidate.Attach(raw);
        if (isAsync(candidate.Get())) {
            unlockAsync(candidate.Get());
        }
        if (FAILED(candidate->SetOutputType(0, outputType.Get(), 0))) {
            continue;
        }
        auto inputType = makeVideoType(MFVideoFormat_NV12, width, height, fps, 0);
        if (FAILED(candidate->SetInputType(0, inputType.Get(), 0))) {
            continue;
        }
        LPWSTR friendly = nullptr;
        activates[index]->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute,
                                             &friendly, nullptr);
        m_impl->label = "MF-HW " + wideToUtf8(friendly);
        ::CoTaskMemFree(friendly);
        m_impl->hardware = true;
        m_impl->transform = std::move(candidate);
    }
    if (activates != nullptr) {
        for (UINT32 index = 0; index < count; ++index) {
            activates[index]->Release();
        }
        ::CoTaskMemFree(activates);
    }

    // 2) 系统软件编码器兜底。
    if (m_impl->transform.Get() == nullptr) {
        ComPtr<IMFTransform> candidate;
        IMFTransform* raw = nullptr;
        if (FAILED(::CoCreateInstance(kClsidH264Encoder, nullptr,
                                      CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&raw))) ||
            raw == nullptr) {
            return common::Result<void>::failure(
                "no H.264 encoder MFT available (hardware and software)");
        }
        candidate.Attach(raw);
        if (isAsync(candidate.Get())) {
            unlockAsync(candidate.Get());
        }
        if (FAILED(candidate->SetOutputType(0, outputType.Get(), 0))) {
            return common::Result<void>::failure("software encoder rejected output type");
        }
        auto inputType = makeVideoType(MFVideoFormat_NV12, width, height, fps, 0);
        if (FAILED(candidate->SetInputType(0, inputType.Get(), 0))) {
            return common::Result<void>::failure("software encoder rejected NV12 input");
        }
        m_impl->label = "MF-SW H.264";
        m_impl->hardware = false;
        m_impl->transform = std::move(candidate);
    }

    // 序列头（SPS/PPS）：部分硬件编码器只在首帧带内联，这里再兜一层。
    ComPtr<IMFMediaType> current;
    if (SUCCEEDED(m_impl->transform->GetOutputCurrentType(0, current.GetAddressOf())) &&
        current.Get() != nullptr) {
        UINT32 size = 0;
        if (SUCCEEDED(current->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &size)) &&
            size > 0) {
            m_impl->sequenceHeader.resize(size);
            UINT32 written = 0;
            current->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER,
                             m_impl->sequenceHeader.data(), size, &written);
            m_impl->sequenceHeader.resize(written);
        }
    }

    IMFTransform* transform = m_impl->transform.Get();
    ICodecAPI* codecApi = nullptr;
    if (SUCCEEDED(transform->QueryInterface(kIidCodecApi,
                                            reinterpret_cast<void**>(&codecApi))) &&
        codecApi != nullptr) {
        m_impl->codecApi.Attach(codecApi);
        VARIANT value{};
        value.vt = VT_UI4;
        value.ulVal = eAVEncCommonRateControlMode_CBR;
        m_impl->codecApi->SetValue(&CODECAPI_AVEncCommonRateControlMode, &value);
        value.ulVal = static_cast<ULONG>(bitrateKbps) * 1000u;
        m_impl->codecApi->SetValue(&CODECAPI_AVEncCommonMeanBitRate, &value);
        value.ulVal = static_cast<ULONG>(bitrateKbps) * 1200u;
        m_impl->codecApi->SetValue(&CODECAPI_AVEncCommonMaxBitRate, &value);
        value.ulVal = 0;
        m_impl->codecApi->SetValue(&CODECAPI_AVEncMPVDefaultBPictureCount, &value);
        // 尽量关掉周期性 IDR：部分硬件编码器把 0 解释为“只按请求出 IDR”，
        // 不认时再退回一个很大的 GOP 值。
        value.ulVal = 0;
        if (FAILED(m_impl->codecApi->SetValue(&CODECAPI_AVEncMPVGOPSize, &value))) {
            value.ulVal = 1000000;
            m_impl->codecApi->SetValue(&CODECAPI_AVEncMPVGOPSize, &value);
        }
        value.vt = VT_BOOL;
        value.boolVal = VARIANT_TRUE;
        m_impl->codecApi->SetValue(&CODECAPI_AVEncCommonLowLatency, &value);
    }

    m_impl->events = eventGenerator(transform);
    transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    m_impl->streaming = true;

    m_impl->lastRebuild = std::chrono::steady_clock::now();
    m_impl->bitrateDirty = false;
    spdlog::info("H.264 encoder: {} {}x{}@{} {} kbps", m_impl->label, width,
                 height, fps, bitrateKbps);
    return common::Result<void>{};
}

void H264Encoder::setBitrate(int bitrateKbps) {
    if (bitrateKbps <= 0) {
        return;
    }
    // 部分硬件 MFT（实测 AMD）不认运行中的 MeanBitRate，改动超过 15%
    // 时标记重建，由 encode() 在下一帧重新初始化编码器。
    if (m_impl->transform.Get() != nullptr && m_impl->bitrateKbps > 0) {
        const int difference = std::abs(bitrateKbps - m_impl->bitrateKbps);
        if (difference * 100 >= m_impl->bitrateKbps * 25) {
            m_impl->pendingBitrate = bitrateKbps;
            m_impl->bitrateDirty = true;
            return;
        }
    }
    m_impl->bitrateKbps = bitrateKbps;
    if (m_impl->codecApi.Get() == nullptr) {
        return;
    }
    VARIANT value{};
    value.vt = VT_UI4;
    value.ulVal = static_cast<ULONG>(bitrateKbps) * 1000u;
    m_impl->codecApi->SetValue(&CODECAPI_AVEncCommonMeanBitRate, &value);
    value.ulVal = static_cast<ULONG>(bitrateKbps) * 1200u;
    m_impl->codecApi->SetValue(&CODECAPI_AVEncCommonMaxBitRate, &value);
}

common::Result<EncodedVideoFrame> H264Encoder::encode(
    const std::uint8_t* bgra, int width, int height, int stride,
    bool forceKeyframe) {
    if (bgra == nullptr || width <= 0 || height <= 0 || stride <= 0) {
        return common::Result<EncodedVideoFrame>::failure("invalid BGRA frame");
    }
    if (m_impl->transform.Get() == nullptr || width != m_impl->width ||
        height != m_impl->height) {
        const auto configured = configure(width, height, m_impl->fps,
                                          m_impl->bitrateKbps);
        if (!configured) {
            return common::Result<EncodedVideoFrame>::failure(configured.error());
        }
    } else if (m_impl->bitrateDirty &&
               std::chrono::steady_clock::now() - m_impl->lastRebuild >
                   std::chrono::milliseconds(700)) {
        const int pending = m_impl->pendingBitrate;
        (void)rebuild(width, height, m_impl->fps, pending);
    }

    const std::size_t lumaSize =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (m_impl->nv12.size() != lumaSize * 3 / 2) {
        m_impl->nv12.resize(lumaSize * 3 / 2);
    }
    bgraToNv12(bgra, width, height, stride, m_impl->nv12.data());

    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(::MFCreateMemoryBuffer(static_cast<DWORD>(m_impl->nv12.size()),
                                      buffer.GetAddressOf()))) {
        return common::Result<EncodedVideoFrame>::failure("cannot allocate NV12 buffer");
    }
    BYTE* destination = nullptr;
    if (FAILED(buffer->Lock(&destination, nullptr, nullptr))) {
        return common::Result<EncodedVideoFrame>::failure("cannot lock NV12 buffer");
    }
    std::memcpy(destination, m_impl->nv12.data(), m_impl->nv12.size());
    buffer->Unlock();
    buffer->SetCurrentLength(static_cast<DWORD>(m_impl->nv12.size()));

    ComPtr<IMFSample> sample;
    if (FAILED(::MFCreateSample(sample.GetAddressOf()))) {
        return common::Result<EncodedVideoFrame>::failure("cannot allocate sample");
    }
    sample->AddBuffer(buffer.Get());
    const LONGLONG duration = kTicksPerSecond / std::max(1, m_impl->fps);
    sample->SetSampleTime(m_impl->frameIndex * duration);
    sample->SetSampleDuration(duration);

    if (forceKeyframe && m_impl->codecApi.Get() != nullptr) {
        VARIANT value{};
        value.vt = VT_UI4;
        value.ulVal = 1;
        m_impl->codecApi->SetValue(&CODECAPI_AVEncVideoForceKeyFrame, &value);
    }

    if (!submitSample(m_impl->transform.Get(), m_impl->events.Get(), sample.Get(),
                      20)) {
        return common::Result<EncodedVideoFrame>::failure("encoder rejected frame");
    }
    ++m_impl->frameIndex;

    PulledSample pulled;
    const HRESULT hr = pullSample(m_impl->transform.Get(), m_impl->events.Get(),
                                  20, pulled);
    EncodedVideoFrame frame;
    if (hr == S_FALSE) {
        return frame;  // 编码器还在流水线上，下一帧再取。
    }
    if (FAILED(hr)) {
        return common::Result<EncodedVideoFrame>::failure(
            "encoder ProcessOutput failed: " + hrText(hr));
    }
    if (pulled.keyframe && !m_impl->sequenceHeader.empty() &&
        !hasSps(pulled.bytes.data(), pulled.bytes.size())) {
        frame.bytes.reserve(m_impl->sequenceHeader.size() + pulled.bytes.size());
        frame.bytes.insert(frame.bytes.end(), m_impl->sequenceHeader.begin(),
                           m_impl->sequenceHeader.end());
    }
    frame.bytes.insert(frame.bytes.end(), pulled.bytes.begin(), pulled.bytes.end());
    frame.keyframe = pulled.keyframe;
    return frame;
}

// ---------------------------------------------------------------------------
// H264Decoder
// ---------------------------------------------------------------------------

struct H264Decoder::Impl {
    ComPtr<IMFTransform> transform;
    ComPtr<IMFMediaEventGenerator> events;
    ComPtr<IMFMediaType> outputType;
    int width = 0;
    int height = 0;
    LONGLONG timestamp = 0;
    std::string label;

    common::Result<void> initialize() {
        if (transform.Get() != nullptr) {
            return common::Result<void>{};
        }
        if (!ensureMediaFoundation()) {
            return common::Result<void>::failure("MFStartup failed");
        }

        MFT_REGISTER_TYPE_INFO h264Input{MFMediaType_Video, MFVideoFormat_H264};
        MFT_REGISTER_TYPE_INFO nv12Output{MFMediaType_Video, MFVideoFormat_NV12};
        IMFActivate** activates = nullptr;
        UINT32 count = 0;
        ::MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER,
                    MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                    &h264Input, &nv12Output, &activates, &count);
        for (UINT32 index = 0; index < count && transform.Get() == nullptr;
             ++index) {
            ComPtr<IMFTransform> candidate;
            IMFTransform* raw = nullptr;
            if (FAILED(activates[index]->ActivateObject(IID_PPV_ARGS(&raw))) ||
                raw == nullptr) {
                continue;
            }
            candidate.Attach(raw);
            if (isAsync(candidate.Get())) {
                unlockAsync(candidate.Get());
            }
            IMFAttributes* attributes = nullptr;
            if (SUCCEEDED(candidate->GetAttributes(&attributes)) &&
                attributes != nullptr) {
                attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
                attributes->Release();
            }
            // 解码器需要先给一个可接受的尺寸，真实尺寸由 SPS 触发 STREAM_CHANGE。
            auto inputType = makeVideoType(MFVideoFormat_H264, 1920, 1080, 30, 0);
            auto type = makeVideoType(MFVideoFormat_NV12, 1920, 1080, 30, 0);
            if (FAILED(candidate->SetInputType(0, inputType.Get(), 0))) {
                continue;
            }
            if (FAILED(candidate->SetOutputType(0, type.Get(), 0))) {
                continue;
            }
            LPWSTR friendly = nullptr;
            activates[index]->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute,
                                                 &friendly, nullptr);
            label = "MF " + wideToUtf8(friendly);
            ::CoTaskMemFree(friendly);
            transform = std::move(candidate);
        }
        if (activates != nullptr) {
            for (UINT32 index = 0; index < count; ++index) {
                activates[index]->Release();
            }
            ::CoTaskMemFree(activates);
        }
        if (transform.Get() == nullptr) {
            IMFTransform* raw = nullptr;
            if (FAILED(::CoCreateInstance(kClsidH264Decoder, nullptr,
                                          CLSCTX_INPROC_SERVER,
                                          IID_PPV_ARGS(&raw))) ||
                raw == nullptr) {
                return common::Result<void>::failure("no H.264 decoder available");
            }
            transform.Attach(raw);
            // 解码器需要先给一个可接受的尺寸，真实尺寸由 SPS 触发 STREAM_CHANGE。
            auto inputType = makeVideoType(MFVideoFormat_H264, 1920, 1080, 30, 0);
            auto type = makeVideoType(MFVideoFormat_NV12, 1920, 1080, 30, 0);
            transform->SetInputType(0, inputType.Get(), 0);
            transform->SetOutputType(0, type.Get(), 0);
            label = "MF H.264 (sw)";
        }

        events = eventGenerator(transform.Get());
        transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        spdlog::info("H.264 decoder: {}", label);
        return common::Result<void>{};
    }
};

H264Decoder::H264Decoder() : m_impl(std::make_unique<Impl>()) {}

H264Decoder::~H264Decoder() {
    if (m_impl->transform.Get() != nullptr) {
        m_impl->transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        m_impl->transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    }
}

std::string H264Decoder::name() const {
    return m_impl->label.empty() ? "MF-H264" : m_impl->label;
}

common::Result<DecodedImage> H264Decoder::decode(
    const std::uint8_t* data, std::size_t size, bool& produced) {
    produced = false;
    if (data == nullptr || size == 0) {
        return common::Result<DecodedImage>::failure("empty access unit");
    }
    const auto ready = m_impl->initialize();
    if (!ready) {
        return common::Result<DecodedImage>::failure(ready.error());
    }

    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(::MFCreateMemoryBuffer(static_cast<DWORD>(size),
                                      buffer.GetAddressOf()))) {
        return common::Result<DecodedImage>::failure("cannot allocate AU buffer");
    }
    BYTE* destination = nullptr;
    if (FAILED(buffer->Lock(&destination, nullptr, nullptr))) {
        return common::Result<DecodedImage>::failure("cannot lock AU buffer");
    }
    std::memcpy(destination, data, size);
    buffer->Unlock();
    buffer->SetCurrentLength(static_cast<DWORD>(size));

    ComPtr<IMFSample> sample;
    if (FAILED(::MFCreateSample(sample.GetAddressOf()))) {
        return common::Result<DecodedImage>::failure("cannot allocate AU sample");
    }
    sample->AddBuffer(buffer.Get());
    const LONGLONG duration = kTicksPerSecond / 30;
    sample->SetSampleTime(m_impl->timestamp);
    sample->SetSampleDuration(duration);
    m_impl->timestamp += duration;

    if (!submitSample(m_impl->transform.Get(), m_impl->events.Get(), sample.Get(),
                      20)) {
        return common::Result<DecodedImage>::failure("decoder rejected access unit");
    }

    PulledSample pulled;
    const HRESULT hr = pullSample(m_impl->transform.Get(), m_impl->events.Get(),
                                  30, pulled);
    if (hr == S_FALSE) {
        return DecodedImage{};
    }
    if (FAILED(hr)) {
        return common::Result<DecodedImage>::failure(
            "decoder ProcessOutput failed: " + hrText(hr));
    }
    ComPtr<IMFMediaType> current;
    m_impl->transform->GetOutputCurrentType(0, current.GetAddressOf());
    UINT32 width = 0;
    UINT32 height = 0;
    if (current.Get() != nullptr) {
        ::MFGetAttributeSize(current.Get(), MF_MT_FRAME_SIZE, &width, &height);
    }
    if (width == 0 || height == 0) {
        width = static_cast<UINT32>(m_impl->width);
        height = static_cast<UINT32>(m_impl->height);
    }
    if (width == 0 || height == 0) {
        return common::Result<DecodedImage>::failure("decoder output size unknown");
    }
    m_impl->width = static_cast<int>(width);
    m_impl->height = static_cast<int>(height);

    const std::size_t expected =
        static_cast<std::size_t>(width) * height * 3 / 2;
    if (pulled.bytes.size() < expected) {
        return common::Result<DecodedImage>::failure("decoder output too small");
    }
    // NV12 连续缓冲：stride 可能带 padding，用总字节反推。
    const int stride = static_cast<int>(
        pulled.bytes.size() * 2 / (static_cast<std::size_t>(height) * 3));
    if (stride < static_cast<int>(width)) {
        return common::Result<DecodedImage>::failure("decoder stride invalid");
    }

    DecodedImage image;
    image.width = static_cast<int>(width);
    image.height = static_cast<int>(height);
    image.bgra.resize(static_cast<std::size_t>(width) * height * 4);
    nv12ToBgra(pulled.bytes.data(), static_cast<int>(width),
               static_cast<int>(height), stride, image.bgra.data());
    produced = true;
    return image;
}

}  // namespace ra::client
