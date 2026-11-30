#include "files/FileTransferService.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <system_error>
#include <utility>

#include <Windows.h>
#include <ShlObj.h>
#include <ws2tcpip.h>
#include <nlohmann/json.hpp>
#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include "ra/common/Crypto.h"
#include "ra/common/MediaProtocol.h"

namespace ra::client {
namespace {

constexpr std::uint32_t kMaxFilePayload = 1024 * 1024;
constexpr std::size_t kDataChunk = 64 * 1024;

std::uint64_t readU64(const std::uint8_t* data) {
    std::uint64_t value = 0;
    for (int index = 0; index < 8; ++index) {
        value = (value << 8) | data[index];
    }
    return value;
}

void writeU64(std::uint8_t* data, std::uint64_t value) {
    for (int index = 7; index >= 0; --index) {
        data[7 - index] = static_cast<std::uint8_t>((value >> (index * 8)) & 0xFF);
    }
}

bool sendAll(SOCKET socket, const void* data, std::size_t size) {
    const auto* bytes = static_cast<const char*>(data);
    std::size_t sent = 0;
    while (sent < size) {
        const int result = ::send(
            socket, bytes + sent, static_cast<int>(size - sent), 0);
        if (result <= 0) {
            return false;
        }
        sent += static_cast<std::size_t>(result);
    }
    return true;
}

bool recvExact(SOCKET socket, void* data, std::size_t size) {
    auto* bytes = static_cast<char*>(data);
    std::size_t received = 0;
    while (received < size) {
        const int result = ::recv(
            socket, bytes + received, static_cast<int>(size - received), 0);
        if (result <= 0) {
            return false;
        }
        received += static_cast<std::size_t>(result);
    }
    return true;
}

bool sendFrame(
    SOCKET socket, common::FileCommand command, std::uint64_t offset,
    const std::string& payload) {
    common::FileFrameHeader header;
    header.command = command;
    header.offset = offset;
    header.payloadLength = static_cast<std::uint32_t>(payload.size());
    const auto bytes = common::encodeFileHeader(header);
    return sendAll(socket, bytes.data(), bytes.size()) &&
           (payload.empty() || sendAll(socket, payload.data(), payload.size()));
}

bool recvFrame(
    SOCKET socket, common::FileFrameHeader& header, std::string& payload) {
    std::array<std::uint8_t, common::kFileHeaderSize> bytes{};
    if (!recvExact(socket, bytes.data(), bytes.size())) {
        return false;
    }
    const auto decoded = common::decodeFileHeader(bytes);
    if (!decoded) {
        return false;
    }
    header = decoded.value();
    payload.clear();
    if (header.payloadLength > 0) {
        payload.resize(header.payloadLength);
        if (!recvExact(socket, payload.data(), payload.size())) {
            return false;
        }
    }
    return true;
}

void configureSocket(SOCKET socket) {
    int timeout = 5000;
    ::setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO,
                 reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    ::setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO,
                 reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    BOOL noDelay = TRUE;
    ::setsockopt(socket, IPPROTO_TCP, TCP_NODELAY,
                 reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
}

std::string sanitizeRelativePath(const std::string& relative) {
    std::filesystem::path path(relative);
    if (path.is_absolute()) {
        return {};
    }
    std::filesystem::path safe;
    for (const auto& part : path) {
        const std::string text = part.string();
        if (text.empty() || text == "." || text == ".." || text.find(':') != std::string::npos) {
            return {};
        }
        safe /= part;
    }
    return safe.string();
}

}  // namespace

FileTransferService::FileTransferService() = default;

FileTransferService::~FileTransferService() {
    stop();
}

common::Result<std::uint16_t> FileTransferService::start() {
    if (m_running.exchange(true)) {
        return m_listenPort;
    }

    m_listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (m_listener == INVALID_SOCKET) {
        m_running.store(false);
        return common::Result<std::uint16_t>::failure("file listener socket failed");
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = 0;
    if (::bind(m_listener, reinterpret_cast<const sockaddr*>(&address),
               sizeof(address)) != 0 ||
        ::listen(m_listener, 4) != 0) {
        ::closesocket(m_listener);
        m_listener = INVALID_SOCKET;
        m_running.store(false);
        return common::Result<std::uint16_t>::failure("file listener bind/listen failed");
    }
    int length = sizeof(address);
    ::getsockname(m_listener, reinterpret_cast<sockaddr*>(&address), &length);
    m_listenPort = ntohs(address.sin_port);
    m_listenThread = std::thread([this]() { listenLoop(); });
    spdlog::info("file transfer listener on TCP {}", m_listenPort);
    return m_listenPort;
}

void FileTransferService::stop() {
    m_running.store(false);
    if (m_listener != INVALID_SOCKET) {
        ::closesocket(m_listener);
        m_listener = INVALID_SOCKET;
    }
    {
        const std::scoped_lock lock(m_sendSocketMutex);
        if (m_sendSocket != INVALID_SOCKET) {
            ::shutdown(m_sendSocket, SD_BOTH);
            ::closesocket(m_sendSocket);
            m_sendSocket = INVALID_SOCKET;
        }
    }
    if (m_listenThread.joinable()) {
        m_listenThread.join();
    }
    if (m_sendThread.joinable()) {
        m_sendThread.join();
    }
}

void FileTransferService::setSession(
    std::string sessionId, std::uint32_t token, std::string peerIp,
    std::uint16_t peerFilePort) {
    const std::scoped_lock lock(m_sessionMutex);
    m_session.sessionId = std::move(sessionId);
    m_session.token = token;
    m_session.peerIp = std::move(peerIp);
    m_session.peerFilePort = peerFilePort;
}

void FileTransferService::clearSession() {
    const std::scoped_lock lock(m_sessionMutex);
    m_session = {};
}

bool FileTransferService::sessionReady() const {
    const std::scoped_lock lock(m_sessionMutex);
    return !m_session.sessionId.empty() && m_session.token != 0 &&
           !m_session.peerIp.empty() && m_session.peerFilePort != 0;
}

FileTransferService::SessionInfo FileTransferService::session() const {
    const std::scoped_lock lock(m_sessionMutex);
    return m_session;
}

void FileTransferService::setProgress(FileTransferProgress progress) {
    const std::scoped_lock lock(m_progressMutex);
    m_progress = std::move(progress);
}

FileTransferProgress FileTransferService::progress() const {
    const std::scoped_lock lock(m_progressMutex);
    return m_progress;
}

void FileTransferService::updateProgress(
    std::string currentFile, std::uint64_t total, std::uint64_t transferred,
    bool receiving, bool failed, std::string message) {
    const std::scoped_lock lock(m_progressMutex);
    m_progress.active = true;
    m_progress.receiving = receiving;
    m_progress.failed = failed;
    m_progress.currentFile = std::move(currentFile);
    m_progress.totalBytes = total;
    m_progress.transferredBytes = transferred;
    m_progress.message = std::move(message);
}

void FileTransferService::listenLoop() {
    while (m_running.load()) {
        fd_set readSet{};
        FD_ZERO(&readSet);
        FD_SET(m_listener, &readSet);
        timeval timeout{0, 200000};
        const int selected = ::select(0, &readSet, nullptr, nullptr, &timeout);
        if (selected <= 0) {
            continue;
        }
        sockaddr_in clientAddress{};
        int length = sizeof(clientAddress);
        SOCKET client = ::accept(
            m_listener, reinterpret_cast<sockaddr*>(&clientAddress), &length);
        if (client == INVALID_SOCKET) {
            continue;
        }
        configureSocket(client);
        try {
            handleIncoming(client);
        } catch (const std::exception& ex) {
            spdlog::warn("incoming file transfer failed: {}", ex.what());
        }
        ::closesocket(client);
    }
}

void FileTransferService::handleIncoming(SOCKET socket) {
    if (m_receiving.exchange(true)) {
        return;
    }

    const auto info = session();
    common::FileFrameHeader header;
    std::string payload;
    if (!recvFrame(socket, header, payload) ||
        header.command != common::FileCommand::Hello) {
        m_receiving.store(false);
        return;
    }

    try {
        const auto hello = nlohmann::json::parse(payload);
        if (hello.value("sessionId", std::string{}) != info.sessionId ||
            hello.value("token", 0u) != info.token) {
            m_receiving.store(false);
            return;
        }
    } catch (...) {
        m_receiving.store(false);
        return;
    }
    const nlohmann::json helloReply{{"ok", true}};
    if (!sendFrame(socket, common::FileCommand::Hello, 0, helloReply.dump())) {
        m_receiving.store(false);
        return;
    }

    const std::filesystem::path root = receiveRoot() / info.sessionId;
    std::error_code error;
    std::filesystem::create_directories(root, error);
    if (error) {
        m_receiving.store(false);
        return;
    }

    std::ofstream output;
    std::filesystem::path currentPath;
    std::uint64_t fileSize = 0;
    std::uint64_t written = 0;
    std::uint64_t totalTransferred = 0;
    std::uint64_t totalExpected = 0;
    std::uint64_t lastAck = 0;

    while (m_running.load()) {
        if (!recvFrame(socket, header, payload)) {
            break;
        }
        if (header.command == common::FileCommand::Meta) {
            if (output.is_open()) {
                output.close();
            }
            try {
                const auto meta = nlohmann::json::parse(payload);
                const std::string relative = sanitizeRelativePath(
                    meta.value("path", std::string{}));
                fileSize = meta.value("size", static_cast<std::uint64_t>(0));
                if (relative.empty() || fileSize > (1ull << 40)) {
                    break;
                }
                currentPath = root / relative;
                std::filesystem::create_directories(currentPath.parent_path(), error);
                auto partPath = currentPath;
                partPath += L".part";
                written = std::filesystem::exists(partPath, error)
                              ? std::filesystem::file_size(partPath, error)
                              : 0;
                if (error || written > fileSize) {
                    written = 0;
                }
                totalExpected += fileSize;
                output.open(partPath, std::ios::binary | std::ios::in | std::ios::out);
                if (!output) {
                    output.open(partPath, std::ios::binary | std::ios::out);
                }
                output.seekp(static_cast<std::streamoff>(written));
                std::array<std::uint8_t, 8> offsetBytes{};
                writeU64(offsetBytes.data(), written);
                if (!sendFrame(socket, common::FileCommand::Ack, 0,
                               std::string(reinterpret_cast<const char*>(offsetBytes.data()),
                                           offsetBytes.size()))) {
                    break;
                }
                updateProgress(relative, totalExpected, totalTransferred, true, false,
                               "Receiving files");
                lastAck = written;
            } catch (const std::exception&) {
                break;
            }
        } else if (header.command == common::FileCommand::Data) {
            if (!output.is_open()) {
                break;
            }
            output.write(payload.data(), static_cast<std::streamsize>(payload.size()));
            written += payload.size();
            totalTransferred += payload.size();
            if (written - lastAck >= 1024 * 1024) {
                output.flush();
                std::array<std::uint8_t, 8> offsetBytes{};
                writeU64(offsetBytes.data(), written);
                if (!sendFrame(socket, common::FileCommand::Ack, written,
                               std::string(
                                   reinterpret_cast<const char*>(offsetBytes.data()),
                                   offsetBytes.size()))) {
                    break;
                }
                lastAck = written;
            }
            updateProgress(currentPath.filename().string(), totalExpected,
                           totalTransferred, true, false, "Receiving files");
        } else if (header.command == common::FileCommand::Finish) {
            if (output.is_open()) {
                output.flush();
                output.close();
            }
            if (!currentPath.empty()) {
                auto partPath = currentPath;
                partPath += L".part";
                std::error_code renameError;
                std::filesystem::create_directories(currentPath.parent_path(), renameError);
                ::MoveFileExW(partPath.c_str(), currentPath.c_str(),
                              MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            }
            if (!sendFrame(socket, common::FileCommand::Finish, 0, {})) {
                break;
            }
        } else if (header.command == common::FileCommand::Cancel) {
            break;
        }
    }
    if (output.is_open()) {
        output.flush();
        output.close();
    }

    FileTransferProgress progress = this->progress();
    progress.active = false;
    progress.receiving = true;
    progress.failed = false;
    progress.message = "File transfer complete";
    setProgress(std::move(progress));
    m_receiving.store(false);
}

std::filesystem::path FileTransferService::receiveRoot() const {
    PWSTR downloads = nullptr;
    if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_CREATE, nullptr,
                                        &downloads))) {
        std::filesystem::path root = std::filesystem::path(downloads) / L"RemoteAssist";
        ::CoTaskMemFree(downloads);
        return root;
    }
    return std::filesystem::temp_directory_path() / L"RemoteAssist";
}

bool FileTransferService::sendPaths(
    const std::vector<std::filesystem::path>& paths, std::string& error) {
    if (paths.empty()) {
        error = "No files selected";
        return false;
    }
    if (!sessionReady()) {
        error = "No active session";
        return false;
    }
    if (m_sending.load()) {
        error = "A file transfer is already running";
        return false;
    }
    if (m_sendThread.joinable()) {
        m_sendThread.join();
    }
    m_sending.store(true);
    m_sendThread = std::thread([this, paths]() { sendLoop(paths); });
    return true;
}

void FileTransferService::sendLoop(std::vector<std::filesystem::path> paths) {
    struct SendGuard {
        std::atomic_bool& flag;
        ~SendGuard() { flag.store(false); }
    } guard{m_sending};
    struct Item {
        std::filesystem::path source;
        std::string relative;
        std::uint64_t size = 0;
    };
    std::vector<Item> items;
    std::uint64_t total = 0;
    for (const auto& path : paths) {
        std::error_code error;
        if (std::filesystem::is_directory(path, error)) {
            for (const auto& entry : std::filesystem::recursive_directory_iterator(path, error)) {
                if (!entry.is_regular_file(error)) {
                    continue;
                }
                const auto relative = std::filesystem::relative(entry.path(), path, error);
                if (error) {
                    continue;
                }
                const auto size = std::filesystem::file_size(entry.path(), error);
                if (error) {
                    continue;
                }
                items.push_back(Item{entry.path(),
                                     (path.filename() / relative).string(), size});
                total += size;
            }
        } else if (std::filesystem::is_regular_file(path, error)) {
            const auto size = std::filesystem::file_size(path, error);
            if (!error) {
                items.push_back(Item{path, path.filename().string(), size});
                total += size;
            }
        }
    }
    if (items.empty()) {
        updateProgress({}, 0, 0, false, true, "No readable files");
        return;
    }

    const auto info = session();
    SOCKET socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket == INVALID_SOCKET) {
        updateProgress({}, total, 0, false, true, "Cannot create file socket");
        return;
    }
    configureSocket(socket);
    {
        const std::scoped_lock lock(m_sendSocketMutex);
        m_sendSocket = socket;
    }

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(info.peerFilePort);
    ::inet_pton(AF_INET, info.peerIp.c_str(), &address.sin_addr);
    if (::connect(socket, reinterpret_cast<const sockaddr*>(&address),
                  sizeof(address)) != 0) {
        updateProgress({}, total, 0, false, true, "Cannot connect to peer file port");
        ::closesocket(socket);
        return;
    }

    const nlohmann::json hello{
        {"sessionId", info.sessionId},
        {"token", info.token},
        {"transferId", common::randomUuid()},
    };
    common::FileFrameHeader header;
    std::string payload;
    bool ok = sendFrame(socket, common::FileCommand::Hello, 0, hello.dump()) &&
              recvFrame(socket, header, payload);
    if (!ok) {
        updateProgress({}, total, 0, false, true, "File handshake failed");
        ::closesocket(socket);
        return;
    }

    std::uint64_t transferred = 0;
    for (const auto& item : items) {
        std::ifstream input(item.source, std::ios::binary);
        if (!input) {
            continue;
        }
        const nlohmann::json meta{
            {"path", item.relative},
            {"size", item.size},
        };
        if (!sendFrame(socket, common::FileCommand::Meta, 0, meta.dump()) ||
            !recvFrame(socket, header, payload) ||
            header.command != common::FileCommand::Ack || payload.size() < 8) {
            updateProgress(item.relative, total, transferred, false, true,
                           "Peer rejected file");
            break;
        }
        const std::uint64_t offset =
            std::min<std::uint64_t>(readU64(
                                        reinterpret_cast<const std::uint8_t*>(payload.data())),
                                    item.size);
        input.seekg(static_cast<std::streamoff>(offset));
        transferred += offset;

        std::vector<char> buffer(kDataChunk);
        std::uint64_t position = offset;
        const auto started = std::chrono::steady_clock::now();
        while (position < item.size) {
            const std::size_t amount = static_cast<std::size_t>(
                std::min<std::uint64_t>(buffer.size(), item.size - position));
            input.read(buffer.data(), static_cast<std::streamsize>(amount));
            const std::streamsize read = input.gcount();
            if (read <= 0) {
                break;
            }
            if (!sendFrame(socket, common::FileCommand::Data, position,
                           std::string(buffer.data(), static_cast<std::size_t>(read)))) {
                break;
            }
            position += static_cast<std::uint64_t>(read);
            transferred += static_cast<std::uint64_t>(read);
            const double elapsed = std::chrono::duration<double>(
                                       std::chrono::steady_clock::now() - started)
                                       .count();
            {
                const std::scoped_lock lock(m_progressMutex);
                m_progress = FileTransferProgress{};
                m_progress.active = true;
                m_progress.receiving = false;
                m_progress.currentFile = item.relative;
                m_progress.totalBytes = total;
                m_progress.transferredBytes = transferred;
                m_progress.bytesPerSecond =
                    elapsed > 0.0 ? static_cast<double>(position - offset) / elapsed : 0.0;
                m_progress.message = "Sending files";
            }
            if ((position - offset) % (1024 * 1024) < kDataChunk) {
                if (!recvFrame(socket, header, payload)) {
                    break;
                }
            }
        }
        if (!sendFrame(socket, common::FileCommand::Finish, 0, {}) ||
            !recvFrame(socket, header, payload)) {
            break;
        }
    }

    {
        FileTransferProgress finalProgress;
        finalProgress.active = false;
        finalProgress.receiving = false;
        finalProgress.totalBytes = total;
        finalProgress.transferredBytes = transferred;
        finalProgress.message = "File transfer finished";
        setProgress(std::move(finalProgress));
    }
    {
        const std::scoped_lock lock(m_sendSocketMutex);
        if (m_sendSocket == socket) {
            m_sendSocket = INVALID_SOCKET;
        }
    }
    ::closesocket(socket);
}

}  // namespace ra::client
