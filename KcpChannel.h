#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <vector>

struct IKCPCB;

namespace ra::client {

// KCP 可靠有序通道。输出回调由 RemoteSession 加上 5 字节 UDP 信封后发送。
class KcpChannel {
public:
    using OutputCallback = std::function<void(std::span<const std::uint8_t>)>;

    KcpChannel(std::uint32_t conversation, OutputCallback output);
    ~KcpChannel();

    KcpChannel(const KcpChannel&) = delete;
    KcpChannel& operator=(const KcpChannel&) = delete;

    void input(std::span<const std::uint8_t> bytes);
    void send(std::span<const std::uint8_t> bytes);
    void update();

    [[nodiscard]] bool receive(std::vector<std::uint8_t>& message);
    [[nodiscard]] int waitSize() const;

private:
    static int outputCallback(
        const char* buffer, int length, IKCPCB* kcp, void* user);
    void flushLocked();

    mutable std::mutex m_mutex;
    IKCPCB* m_kcp = nullptr;
    OutputCallback m_output;
    std::uint32_t m_lastUpdate = 0;
};

}  // namespace ra::client
