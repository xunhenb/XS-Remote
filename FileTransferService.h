#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <winsock2.h>

#include "ra/common/Result.h"

namespace ra::client {

struct FileTransferProgress {
    bool active = false;
    bool receiving = false;
    bool failed = false;
    std::string currentFile;
    std::string message;
    std::uint64_t totalBytes = 0;
    std::uint64_t transferredBytes = 0;
    double bytesPerSecond = 0.0;
};

// 文件通道：每个客户端监听一个临时 TCP 端口，连接后使用 RAF1 帧传输。
// 直连对端候选地址；会话 token 用于握手校验。断点续传依赖 .part 文件。
class FileTransferService {
public:
    FileTransferService();
    ~FileTransferService();

    FileTransferService(const FileTransferService&) = delete;
    FileTransferService& operator=(const FileTransferService&) = delete;

    [[nodiscard]] common::Result<std::uint16_t> start();
    void stop();

    void setSession(
        std::string sessionId, std::uint32_t token, std::string peerIp,
        std::uint16_t peerFilePort);
    void clearSession();
    [[nodiscard]] bool sessionReady() const;

    [[nodiscard]] bool sendPaths(
        const std::vector<std::filesystem::path>& paths, std::string& error);
    [[nodiscard]] FileTransferProgress progress() const;

private:
    struct SessionInfo {
        std::string sessionId;
        std::uint32_t token = 0;
        std::string peerIp;
        std::uint16_t peerFilePort = 0;
    };

    void listenLoop();
    void sendLoop(std::vector<std::filesystem::path> paths);
    void handleIncoming(SOCKET socket);
    void setProgress(FileTransferProgress progress);
    void updateProgress(
        std::string currentFile, std::uint64_t total, std::uint64_t transferred,
        bool receiving, bool failed, std::string message);
    [[nodiscard]] SessionInfo session() const;
    [[nodiscard]] std::filesystem::path receiveRoot() const;

    SOCKET m_listener = INVALID_SOCKET;
    std::uint16_t m_listenPort = 0;
    std::atomic_bool m_running{false};
    std::thread m_listenThread;
    std::thread m_sendThread;
    mutable std::mutex m_sessionMutex;
    SessionInfo m_session;
    mutable std::mutex m_progressMutex;
    FileTransferProgress m_progress;
    std::mutex m_sendSocketMutex;
    SOCKET m_sendSocket = INVALID_SOCKET;
    std::atomic_bool m_receiving{false};
    std::atomic_bool m_sending{false};
};

}  // namespace ra::client
