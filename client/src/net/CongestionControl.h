#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace ra::client {

// 简单的 AIMD 拥塞控制：丢包/排队时乘性降，链路干净时加性升。
// 只运行在发送端的接收线程上，非线程安全。
class CongestionController {
public:
    void reset(int initialKbps, int capKbps) {
        m_cap = std::max(300, capKbps);
        m_target = std::clamp(initialKbps, 300, m_cap);
        m_baseRttMs = 0;
        m_fpsScale = 100;
        m_cleanReports = 0;
        m_lastDecrease = {};
    }

    void setCap(int capKbps) {
        m_cap = std::max(300, capKbps);
        m_target = std::min(m_target, m_cap);
    }

    // 接收端每 200 ms 上报一次：丢包千分比 + 最近 RTT。
    void onReport(int lossPermille, int rttMs) {
        if (rttMs > 0) {
            m_baseRttMs = m_baseRttMs == 0 ? rttMs : std::min(m_baseRttMs, rttMs);
        }
        const bool severe = lossPermille >= 80 ||
                            (m_baseRttMs > 0 && rttMs > m_baseRttMs * 3 + 100);
        const bool moderate = lossPermille >= 30 ||
                              (m_baseRttMs > 0 && rttMs > m_baseRttMs * 2 + 50);
        const bool mild = lossPermille >= 8;
        const bool clean = lossPermille < 3 &&
                           (m_baseRttMs == 0 || rttMs < m_baseRttMs * 3 / 2 + 30);
        const auto now = std::chrono::steady_clock::now();

        if (severe) {
            decrease(70);
        } else if (moderate) {
            decrease(85);
        } else if (mild) {
            decrease(95);
        } else if (clean &&
                   std::chrono::duration_cast<std::chrono::milliseconds>(
                       now - m_lastDecrease)
                           .count() > 500) {
            ++m_cleanReports;
            const int boost = m_cleanReports >= 3 ? 130 : 115;
            const int extra = m_cleanReports >= 3 ? 200 : 100;
            m_target = std::min(m_cap, m_target * boost / 100 + extra);
        }
        if (!clean) {
            m_cleanReports = 0;
        }
        m_target = std::clamp(m_target, 300, m_cap);
        updateFrameScale(lossPermille);
    }

    // 发送端收到一批 NACK 时立刻降档，不等下一个上报周期。
    void onNackBurst(int missingPackets) {
        if (missingPackets >= 8) {
            decrease(85);
            m_target = std::clamp(m_target, 300, m_cap);
        }
    }

    [[nodiscard]] int targetKbps() const noexcept { return m_target; }
    [[nodiscard]] int baseRttMs() const noexcept { return m_baseRttMs; }
    // 码率已经压到很低仍然丢包时，用降帧率兜底（100 / 66 / 50）。
    [[nodiscard]] int fpsScale() const noexcept { return m_fpsScale; }

private:
    void updateFrameScale(int lossPermille) {
        if (m_target <= m_cap / 5 && lossPermille >= 30) {
            m_fpsScale = 50;
        } else if (m_target <= m_cap / 3 && lossPermille >= 30) {
            m_fpsScale = 66;
        } else if (lossPermille < 5 && m_target >= m_cap / 2) {
            m_fpsScale = 100;
        }
    }

    void decrease(int percent) {
        m_target = std::max(300, m_target * percent / 100);
        m_lastDecrease = std::chrono::steady_clock::now();
    }

    int m_target = 4000;
    int m_cap = 8000;
    int m_baseRttMs = 0;
    int m_fpsScale = 100;
    int m_cleanReports = 0;
    std::chrono::steady_clock::time_point m_lastDecrease{};
};

}  // namespace ra::client
