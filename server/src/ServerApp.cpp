#include "ra/server/ServerApp.h"

#include <algorithm>
#include <chrono>
#include <conio.h>
#include <cstdint>
#include <ctime>
#include <exception>
#include <fstream>
#include <iostream>
#include <sstream>
#include <future>
#include <cmath>
#include <system_error>
#include <utility>

#include <Windows.h>
#include <psapi.h>
#include <asio/error.hpp>
#include <asio/ip/address.hpp>
#include <asio/post.hpp>
#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include "ra/common/Crypto.h"

#ifndef RA_VERSION
#define RA_VERSION "1.1.0"
#endif

namespace ra::server {

namespace {

using nlohmann::json;

std::int64_t nowMilliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string utcNowIso8601() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t time = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
    ::gmtime_s(&utc, &time);
    char buffer[32]{};
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return buffer;
}

json userJson(const UserRecord& user) {
    return json{
        {"id", user.id},
        {"username", user.username},
        {"nickname", user.nickname},
        {"email", user.email},
    };
}

json candidatesJson(const common::DeviceInfo& device) {
    json candidates = json::array();
    if (!device.lanIp.empty() && device.udpPort != 0) {
        candidates.push_back(
            {{"ip", device.lanIp}, {"port", device.udpPort}, {"kind", "host"}});
    }
    if (!device.publicIp.empty() && device.udpPort != 0 &&
        device.publicIp != device.lanIp) {
        candidates.push_back(
            {{"ip", device.publicIp}, {"port", device.udpPort}, {"kind", "srflx"}});
    }
    return candidates;
}

json sessionRelayJson(std::uint16_t relayPort, std::uint32_t relayToken) {
    return json{
        {"port", relayPort},
        {"token", relayToken},
    };
}

std::string errorCodeForAccountFailure(std::string_view message) {
    if (message.find("disabled") != std::string_view::npos) {
        return "account_disabled";
    }
    if (message.find("credentials") != std::string_view::npos ||
        message.find("password") != std::string_view::npos) {
        return "invalid_credentials";
    }
    return "account_error";
}

}  // namespace

ServerApp::ServerApp(ServerOptions options, common::AppPaths paths)
    : m_options(std::move(options)),
      m_paths(std::move(paths)),
      m_workGuard(asio::make_work_guard(m_io)),
      m_acceptor(m_io),
      m_signals(m_io),
      m_sweepTimer(m_io),
      m_adminTimer(m_io),
      m_relay(std::make_unique<RelayServer>(m_io)),
      m_accounts(m_paths.dataDir / L"accounts.json") {
    m_options.ioThreads = std::clamp(m_options.ioThreads, 1u, 32u);
}

ServerApp::~ServerApp() {
    requestStop();
    m_io.stop();
    for (auto& thread : m_threads) {
        if (thread.joinable()) {
            thread.join();
        }
    }
    m_connections.clear();
}

common::Result<void> ServerApp::start() {
    m_startedAt = std::chrono::steady_clock::now();
    m_startedAtIso = utcNowIso8601();
    auto accountLoad = m_accounts.load();
    if (!accountLoad) {
        return accountLoad;
    }
    loadDevices();

    if (m_options.port >= 65535) {
        return common::Result<void>::failure("signaling port must leave room for relay port");
    }
    m_relayPort = m_options.relayPort != 0
                      ? m_options.relayPort
                      : static_cast<std::uint16_t>(m_options.port + 1);
    auto relayStart = m_relay->start(m_relayPort);
    if (!relayStart) {
        return relayStart;
    }

    std::error_code error;
    const auto address = asio::ip::make_address(m_options.bindAddress, error);
    if (error) {
        return common::Result<void>::failure(fmt::format(
            "invalid bind address '{}': {}", m_options.bindAddress, error.message()));
    }

    const asio::ip::tcp::endpoint endpoint(address, m_options.port);
    m_acceptor.open(endpoint.protocol(), error);
    if (error) {
        return common::Result<void>::failure(
            fmt::format("acceptor.open failed: {}", error.message()));
    }
    if (error) {
        return common::Result<void>::failure(
            fmt::format("acceptor.set_option(SO_REUSEADDR) failed: {}", error.message()));
    }
    m_acceptor.bind(endpoint, error);
    if (error) {
        return common::Result<void>::failure(fmt::format(
            "cannot bind {}:{}: {}", m_options.bindAddress, m_options.port,
            error.message()));
    }
    m_acceptor.listen(asio::socket_base::max_listen_connections, error);
    if (error) {
        return common::Result<void>::failure(
            fmt::format("acceptor.listen failed: {}", error.message()));
    }

    m_signals.add(SIGINT);
    m_signals.add(SIGTERM);
    m_signals.async_wait([this](const std::error_code& signalError, int signalNumber) {
        if (!signalError) {
            spdlog::info("received signal {}, stopping server", signalNumber);
            requestStop();
        }
    });

    startSweepTimer();
    startAdminTimer();
    doAccept();

    const auto local = m_acceptor.local_endpoint(error);
    const auto boundPort = error ? m_options.port : local.port();
    spdlog::info("signaling server listening on {}:{} with {} io thread(s)",
                 m_options.bindAddress, boundPort, m_options.ioThreads);
    spdlog::info("UDP relay port: {}", m_relayPort);
    spdlog::info("accounts: {}", (m_paths.dataDir / L"accounts.json").string());
    return common::Result<void>{};
}

void ServerApp::run() {
    const unsigned threadCount = std::max(1u, m_options.ioThreads);
    m_threads.reserve(static_cast<std::size_t>(threadCount - 1));

    try {
        for (unsigned index = 1; index < threadCount; ++index) {
            m_threads.emplace_back([this]() { workerLoop(); });
        }
    } catch (...) {
        spdlog::critical("failed to create asio worker thread");
        requestStop();
        m_io.stop();
        for (auto& thread : m_threads) {
            if (thread.joinable()) {
                thread.join();
            }
        }
        throw;
    }

    workerLoop();

    for (auto& thread : m_threads) {
        if (thread.joinable()) {
            thread.join();
        }
    }
    m_connections.clear();
    spdlog::info("asio io_context stopped");
}

void ServerApp::requestStop() {
    if (m_stopping.exchange(true)) {
        return;
    }
    asio::post(m_io, [this]() { shutdownOnIoThread(); });
}

void ServerApp::shutdownOnIoThread() {
    spdlog::info("shutting down signaling server");

    std::error_code ignored;
    m_sweepTimer.cancel();
    m_adminTimer.cancel();
    m_acceptor.close(ignored);
    m_signals.cancel(ignored);
    m_relay->stop();

    const auto saved = saveDevices();
    if (!saved) {
        spdlog::warn("save devices during shutdown failed: {}", saved.error());
    }

    std::vector<std::shared_ptr<Connection>> connections;
    {
        const std::scoped_lock lock(m_stateMutex);
        connections.assign(m_connections.begin(), m_connections.end());
    }
    for (const auto& connection : connections) {
        connection->close();
    }

    m_workGuard.reset();
}

void ServerApp::doAccept() {
    if (m_stopping.load(std::memory_order_relaxed)) {
        return;
    }
    m_acceptor.async_accept(
        [this](const std::error_code& error, asio::ip::tcp::socket socket) {
            handleAccept(error, std::move(socket));
        });
}

void ServerApp::handleAccept(
    std::error_code error, asio::ip::tcp::socket socket) {
    if (m_stopping.load(std::memory_order_relaxed)) {
        std::error_code ignored;
        socket.close(ignored);
        return;
    }

    if (error) {
        if (error != asio::error::operation_aborted) {
            spdlog::warn("accept failed: {}", error.message());
        }
        doAccept();
        return;
    }

    try {
        auto connection = std::make_shared<Connection>(
            std::move(socket),
            [this](std::shared_ptr<Connection> closedConnection) {
                onConnectionClosed(std::move(closedConnection));
            },
            [this](std::shared_ptr<Connection> source, common::SignalFrame frame) {
                handleFrame(std::move(source), std::move(frame));
            });

        {
            const std::scoped_lock lock(m_stateMutex);
            if (m_stopping.load(std::memory_order_relaxed)) {
                return;
            }
            m_connections.insert(connection);
        }
        spdlog::info("client connected: id={} peer={}",
                     connection->id(), connection->remoteEndpoint());
        connection->start();
    } catch (const std::exception& ex) {
        spdlog::error("failed to create connection: {}", ex.what());
    }
    doAccept();
}

common::Result<json> ServerApp::parseRequest(const common::SignalFrame& frame) const {
    auto parsed = json::parse(frame.payload, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return common::Result<json>::failure("payload is not a JSON object");
    }
    return parsed;
}

std::string ServerApp::deviceKey(
    std::string_view username, std::string_view deviceId) const {
    return std::string(username) + "/" + std::string(deviceId);
}

std::optional<ServerApp::AuthState> ServerApp::authFor(Connection* connection) const {
    const std::scoped_lock lock(m_stateMutex);
    const auto iterator = m_authByConnection.find(connection);
    if (iterator == m_authByConnection.end()) {
        return std::nullopt;
    }
    return iterator->second;
}

void ServerApp::sendJson(
    std::shared_ptr<Connection> connection, common::SignalType type,
    const json& payload) {
    if (connection) {
        connection->send(type, payload.dump());
    }
}

void ServerApp::sendError(
    std::shared_ptr<Connection> connection, std::string code, std::string message) {
    sendJson(std::move(connection), common::SignalType::Error,
             json{{"code", std::move(code)}, {"message", std::move(message)}});
}

void ServerApp::handleFrame(
    std::shared_ptr<Connection> connection, common::SignalFrame frame) {
    if (connection) {
        spdlog::debug("frame type={} from id={}", static_cast<int>(frame.type),
                      connection->id());
    }
    if (frame.type == common::SignalType::Ping) {
        json response{{"serverTimeMs", nowMilliseconds()}};
        const auto request = json::parse(frame.payload, nullptr, false);
        if (!request.is_discarded() && request.is_object() &&
            request.contains("nonce") && request["nonce"].is_string()) {
            response["nonce"] = request["nonce"];
        }
        sendJson(connection, common::SignalType::Pong, response);
        return;
    }
    if (frame.type == common::SignalType::Hello) {
        sendJson(connection, common::SignalType::Hello,
                 json{{"server", "XS Remote Server"},
                      {"version", "1.1.0"},
                      {"relayPort", m_relayPort}});
        return;
    }

    if (frame.type == common::SignalType::Register) {
        auto request = parseRequest(frame);
        if (!request) {
            sendError(connection, "invalid_request", request.error());
            return;
        }
        handleRegister(std::move(connection), request.value());
        return;
    }
    if (frame.type == common::SignalType::Login) {
        auto request = parseRequest(frame);
        if (!request) {
            sendError(connection, "invalid_request", request.error());
            return;
        }
        handleLogin(std::move(connection), request.value());
        return;
    }

    const auto auth = authFor(connection.get());
    if (!auth) {
        sendError(connection, "auth_required", "login required");
        return;
    }

    auto request = parseRequest(frame);
    if (!request) {
        sendError(connection, "invalid_request", request.error());
        return;
    }

    switch (frame.type) {
        case common::SignalType::Heartbeat:
            handleHeartbeat(std::move(connection), request.value());
            break;
        case common::SignalType::DeviceList:
            handleDeviceList(std::move(connection));
            break;
        case common::SignalType::DeviceUpdate:
            handleDeviceUpdate(std::move(connection), request.value());
            break;
        case common::SignalType::ConnectReq:
            handleConnectReq(std::move(connection), request.value());
            break;
        case common::SignalType::ConnectResp:
            handleConnectResp(std::move(connection), request.value());
            break;
        case common::SignalType::Control:
            handleControl(std::move(connection), request.value());
            break;
        case common::SignalType::Disconnect:
            handleDisconnect(std::move(connection), request.value());
            break;
        case common::SignalType::AccountUpdate:
            handleAccountUpdate(std::move(connection), request.value());
            break;
        default:
            sendError(connection, "unsupported_type",
                      fmt::format("unsupported signal type {}",
                                  common::signalTypeName(frame.type)));
            break;
    }
}

void ServerApp::handleRegister(
    std::shared_ptr<Connection> connection, const json& request) {
    const std::string username = request.value("username", std::string{});
    const std::string email = request.value("email", std::string{});
    const std::string authHash = request.value("authHash", std::string{});
    const int passwordLength = request.value("passwordLength", 0);
    const std::string nickname = request.value("nickname", std::string{});

    if (passwordLength < 8) {
        sendError(connection, "weak_password", "password must be at least 8 characters");
        return;
    }

    auto registered = m_accounts.registerUser(username, email, authHash, nickname);
    if (!registered) {
        sendError(connection, "register_failed", registered.error());
        return;
    }
    sendJson(connection, common::SignalType::RegisterResp,
             json{{"code", 0}, {"user", userJson(registered.value())}});
}

void ServerApp::handleLogin(
    std::shared_ptr<Connection> connection, const json& request) {
    const std::string username = request.value("username", std::string{});
    const std::string authHash = request.value("authHash", std::string{});

    auto authenticated = m_accounts.authenticate(username, authHash);
    if (!authenticated) {
        sendError(connection, errorCodeForAccountFailure(authenticated.error()),
                  authenticated.error());
        return;
    }
    const auto& user = authenticated.value();

    const json deviceJson = request.value("device", json::object());
    common::DeviceInfo device;
    device.deviceId = deviceJson.value("deviceId", std::string{});
    if (device.deviceId.empty()) {
        device.deviceId = common::randomUuid();
    }
    device.name = deviceJson.value("name", std::string{"Windows device"});
    device.os = deviceJson.value("os", std::string{"Windows"});
    device.lanIp = deviceJson.value("lanIp", std::string{});
    device.udpPort = static_cast<std::uint16_t>(
        deviceJson.value("udpPort", static_cast<unsigned>(0)));
    device.filePort = static_cast<std::uint16_t>(
        deviceJson.value("filePort", static_cast<unsigned>(0)));
    device.publicIp = connection->remoteIp();
    device.online = true;
    device.lastSeenMs = nowMilliseconds();

    std::string token;
    const auto tokenBytes = common::randomBytes(32);
    if (tokenBytes) {
        token = common::base64Encode(tokenBytes.value());
    }
    if (token.empty()) {
        sendError(connection, "internal_error", "cannot generate session token");
        return;
    }

    const std::string key = deviceKey(user.username, device.deviceId);
    std::shared_ptr<Connection> replaced;
    {
        const std::scoped_lock lock(m_stateMutex);
        m_authByConnection.erase(connection.get());
        const auto existing = m_connectionsByDevice.find(key);
        if (existing != m_connectionsByDevice.end() &&
            existing->second.get() != connection.get()) {
            replaced = existing->second;
        }

        AuthState auth;
        auth.username = user.username;
        auth.deviceKey = key;
        auth.token = token;
        auth.device = device;
        m_authByConnection[connection.get()] = std::move(auth);
        m_connectionsByDevice[key] = connection;
        m_devices[key] = device;
    }

    if (replaced) {
        sendError(replaced, "session_replaced", "another login replaced this device");
        replaced->close();
    }

    auto devices = buildDeviceList(user.username);
    json response{
        {"token", token},
        {"user", userJson(user)},
        {"relayPort", m_relayPort},
        {"serverTimeMs", nowMilliseconds()},
        {"devices", devices ? devices.value() : json::array()},
    };
    sendJson(connection, common::SignalType::LoginResp, response);
    saveDevices();
    broadcastDevices(user.username);
    spdlog::info("user '{}' device '{}' logged in from {}", user.username,
                 device.name, connection->remoteEndpoint());
}

void ServerApp::handleHeartbeat(
    std::shared_ptr<Connection> connection, const json& /*request*/) {
    const auto auth = authFor(connection.get());
    if (!auth) {
        sendError(connection, "auth_required", "login required");
        return;
    }

    const std::int64_t now = nowMilliseconds();
    {
        const std::scoped_lock lock(m_stateMutex);
        auto authIterator = m_authByConnection.find(connection.get());
        if (authIterator != m_authByConnection.end()) {
            authIterator->second.device.lastSeenMs = now;
            authIterator->second.device.online = true;
        }
        const auto deviceIterator = m_devices.find(auth->deviceKey);
        if (deviceIterator != m_devices.end()) {
            deviceIterator->second.lastSeenMs = now;
            deviceIterator->second.online = true;
        }
    }
    sendJson(connection, common::SignalType::HeartbeatResp,
             json{{"serverTimeMs", now}});
}

common::Result<json> ServerApp::buildDeviceList(std::string_view username) const {
    const std::string prefix = std::string(username) + "/";
    json devices = json::array();
    const std::scoped_lock lock(m_stateMutex);
    for (const auto& [key, device] : m_devices) {
        if (key.rfind(prefix, 0) == 0) {
            devices.push_back(device);
        }
    }
    return devices;
}

void ServerApp::sendDevices(
    std::shared_ptr<Connection> connection, const AuthState& auth) {
    auto devices = buildDeviceList(auth.username);
    if (!devices) {
        sendError(connection, "internal_error", devices.error());
        return;
    }
    sendJson(connection, common::SignalType::DeviceList,
             json{{"devices", devices.value()}});
}

void ServerApp::handleDeviceList(std::shared_ptr<Connection> connection) {
    const auto auth = authFor(connection.get());
    if (!auth) {
        sendError(connection, "auth_required", "login required");
        return;
    }
    sendDevices(std::move(connection), auth.value());
}

void ServerApp::broadcastDevices(std::string_view username) {
    const std::string prefix = std::string(username) + "/";
    std::vector<std::shared_ptr<Connection>> recipients;
    {
        const std::scoped_lock lock(m_stateMutex);
        for (const auto& [key, pointer] : m_connectionsByDevice) {
            if (key.rfind(prefix, 0) == 0 && pointer) {
                recipients.push_back(pointer);
            }
        }
    }
    for (const auto& recipient : recipients) {
        const auto auth = authFor(recipient.get());
        if (auth) {
            sendDevices(recipient, auth.value());
        }
    }
}

void ServerApp::handleDeviceUpdate(
    std::shared_ptr<Connection> connection, const json& request) {
    const auto auth = authFor(connection.get());
    if (!auth) {
        sendError(connection, "auth_required", "login required");
        return;
    }
    const std::string name = request.value("name", std::string{});
    if (name.empty() || name.size() > 64) {
        sendError(connection, "invalid_name", "device name must be 1-64 characters");
        return;
    }

    common::DeviceInfo updated;
    {
        const std::scoped_lock lock(m_stateMutex);
        auto authIterator = m_authByConnection.find(connection.get());
        if (authIterator != m_authByConnection.end()) {
            authIterator->second.device.name = name;
            updated = authIterator->second.device;
        }
        const auto deviceIterator = m_devices.find(auth->deviceKey);
        if (deviceIterator != m_devices.end()) {
            deviceIterator->second.name = name;
            updated = deviceIterator->second;
        }
    }
    saveDevices();
    broadcastDevices(auth->username);
    sendJson(connection, common::SignalType::DeviceUpdate, json{{"device", updated}});
}

std::optional<std::shared_ptr<Connection>> ServerApp::findDeviceConnection(
    std::string_view username, std::string_view deviceId) const {
    const std::string key = deviceKey(username, deviceId);
    const std::scoped_lock lock(m_stateMutex);
    const auto iterator = m_connectionsByDevice.find(key);
    if (iterator == m_connectionsByDevice.end() || !iterator->second) {
        return std::nullopt;
    }
    return iterator->second;
}

std::uint32_t ServerApp::allocateRelayToken() {
    const auto bytes = common::randomBytes(4);
    if (!bytes || bytes.value().size() != 4) {
        return 0;
    }
    const auto* data = bytes.value().data();
    const std::uint32_t token = (static_cast<std::uint32_t>(data[0]) << 24) |
                                (static_cast<std::uint32_t>(data[1]) << 16) |
                                (static_cast<std::uint32_t>(data[2]) << 8) |
                                data[3];
    return token == 0 ? 1 : token;
}

void ServerApp::handleConnectReq(
    std::shared_ptr<Connection> connection, const json& request) {
    const auto auth = authFor(connection.get());
    if (!auth) {
        sendError(connection, "auth_required", "login required");
        return;
    }
    const std::string targetDeviceId = request.value("targetDeviceId", std::string{});
    const bool forceRelay = request.value("forceRelay", false);
    if (targetDeviceId.empty() || targetDeviceId == auth->device.deviceId) {
        sendError(connection, "invalid_target", "invalid target device");
        return;
    }

    std::shared_ptr<Connection> targetConnection;
    common::DeviceInfo targetDevice;
    {
        const std::scoped_lock lock(m_stateMutex);
        const std::string targetKey = deviceKey(auth->username, targetDeviceId);
        const auto targetIterator = m_connectionsByDevice.find(targetKey);
        if (targetIterator == m_connectionsByDevice.end() || !targetIterator->second) {
            sendError(connection, "device_offline", "target device is offline");
            return;
        }
        targetConnection = targetIterator->second;
        const auto deviceIterator = m_devices.find(targetKey);
        if (deviceIterator == m_devices.end() || !deviceIterator->second.online) {
            sendError(connection, "device_offline", "target device is offline");
            return;
        }
        targetDevice = deviceIterator->second;
    }

    SessionState session;
    session.id = common::randomUuid();
    session.controllerKey = auth->deviceKey;
    session.targetKey = deviceKey(auth->username, targetDeviceId);
    session.controllerUsername = auth->username;
    session.targetUsername = auth->username;
    session.controller = connection;
    session.target = targetConnection;
    session.controllerDevice = auth->device;
    session.targetDevice = targetDevice;
    session.relayToken = allocateRelayToken();
    session.forceRelay = forceRelay;
    session.createdAt = std::chrono::steady_clock::now();

    auto timer = std::make_shared<asio::steady_timer>(m_io);
    timer->expires_after(std::chrono::seconds(30));
    session.pendingTimer = timer;
    const std::string sessionId = session.id;

    {
        const std::scoped_lock lock(m_stateMutex);
        m_sessions[sessionId] = session;
    }
    m_relay->addToken(session.relayToken);

    timer->async_wait([this, sessionId](const std::error_code& timerError) {
        if (timerError) {
            return;
        }
        std::shared_ptr<Connection> controller;
        std::shared_ptr<Connection> target;
        {
            const std::scoped_lock lock(m_stateMutex);
            const auto iterator = m_sessions.find(sessionId);
            if (iterator == m_sessions.end() || iterator->second.active) {
                return;
            }
            controller = iterator->second.controller;
            target = iterator->second.target;
            m_relay->removeToken(iterator->second.relayToken);
            m_sessions.erase(iterator);
        }
        if (controller) {
            sendJson(controller, common::SignalType::ConnectResp,
                     json{{"sessionId", sessionId},
                          {"accepted", false},
                          {"state", "timeout"},
                          {"reason", "request timed out"}});
        }
        if (target) {
            sendJson(target, common::SignalType::Disconnect,
                     json{{"sessionId", sessionId}, {"reason", "timeout"}});
        }
    });

    sendJson(connection, common::SignalType::ConnectResp,
             json{{"sessionId", session.id},
                  {"accepted", false},
                  {"state", "ringing"},
                  {"peer", targetDevice}});

    sendJson(targetConnection, common::SignalType::ConnectReq,
             json{{"sessionId", session.id},
                  {"from", auth->device},
                  {"candidates", candidatesJson(auth->device)},
                  {"relay", sessionRelayJson(m_relayPort, session.relayToken)},
                  {"forceRelay", forceRelay}});

    spdlog::info("session {} ringing: {} -> {}", session.id, auth->device.name,
                 targetDevice.name);
}

void ServerApp::handleConnectResp(
    std::shared_ptr<Connection> connection, const json& request) {
    const auto auth = authFor(connection.get());
    if (!auth) {
        sendError(connection, "auth_required", "login required");
        return;
    }
    const std::string sessionId = request.value("sessionId", std::string{});
    const bool accepted = request.value("accepted", false);

    SessionState session;
    bool found = false;
    {
        const std::scoped_lock lock(m_stateMutex);
        const auto iterator = m_sessions.find(sessionId);
        if (iterator != m_sessions.end() &&
            iterator->second.target.get() == connection.get() &&
            !iterator->second.active) {
            session = iterator->second;
            found = true;
            if (accepted) {
                iterator->second.active = true;
                iterator->second.startedAt = utcNowIso8601();
                session = iterator->second;
            } else {
                m_relay->removeToken(iterator->second.relayToken);
                if (iterator->second.pendingTimer) {
                    iterator->second.pendingTimer->cancel();
                }
                m_sessions.erase(iterator);
            }
        }
    }
    if (!found) {
        sendError(connection, "session_not_found", "session not found or already handled");
        return;
    }

    if (!accepted) {
        sendJson(session.controller, common::SignalType::ConnectResp,
                 json{{"sessionId", sessionId},
                      {"accepted", false},
                      {"state", "denied"},
                      {"reason", "target declined the request"}});
        spdlog::info("session {} denied", sessionId);
        return;
    }

    if (session.pendingTimer) {
        session.pendingTimer->cancel();
    }

    const json relay = sessionRelayJson(m_relayPort, session.relayToken);
    sendJson(session.controller, common::SignalType::ConnectResp,
             json{{"sessionId", sessionId},
                  {"accepted", true},
                  {"state", "active"},
                  {"role", "controller"},
                  {"peer", session.targetDevice},
                  {"candidates", candidatesJson(session.targetDevice)},
                  {"relay", relay},
                  {"forceRelay", session.forceRelay},
                  {"serverTimeMs", nowMilliseconds()}});

    sendJson(session.target, common::SignalType::ConnectResp,
             json{{"sessionId", sessionId},
                  {"accepted", true},
                  {"state", "active"},
                  {"role", "controlled"},
                  {"peer", session.controllerDevice},
                  {"candidates", candidatesJson(session.controllerDevice)},
                  {"relay", relay},
                  {"forceRelay", session.forceRelay},
                  {"serverTimeMs", nowMilliseconds()}});

    spdlog::info("session {} active: {} -> {}", sessionId,
                 session.controllerDevice.name, session.targetDevice.name);
}

void ServerApp::handleControl(
    std::shared_ptr<Connection> connection, const json& request) {
    const auto auth = authFor(connection.get());
    if (!auth) {
        sendError(connection, "auth_required", "login required");
        return;
    }
    const std::string sessionId = request.value("sessionId", std::string{});
    std::shared_ptr<Connection> peer;
    {
        const std::scoped_lock lock(m_stateMutex);
        const auto iterator = m_sessions.find(sessionId);
        if (iterator == m_sessions.end() || !iterator->second.active) {
            sendError(connection, "session_not_found", "active session not found");
            return;
        }
        if (iterator->second.controller.get() == connection.get()) {
            peer = iterator->second.target;
        } else if (iterator->second.target.get() == connection.get()) {
            peer = iterator->second.controller;
        }
    }
    if (!peer) {
        sendError(connection, "not_participant", "not a participant of this session");
        return;
    }
    json forwarded = request;
    forwarded["fromDeviceId"] = auth->device.deviceId;
    sendJson(peer, common::SignalType::Control, forwarded);
}

void ServerApp::handleDisconnect(
    std::shared_ptr<Connection> connection, const json& request) {
    const auto auth = authFor(connection.get());
    if (!auth) {
        return;
    }
    const std::string sessionId = request.value("sessionId", std::string{});
    endSession(sessionId, "peer_request", true);
}

void ServerApp::endSession(
    const std::string& sessionId, std::string reason, bool notifyPeer) {
    SessionState session;
    bool found = false;
    {
        const std::scoped_lock lock(m_stateMutex);
        const auto iterator = m_sessions.find(sessionId);
        if (iterator == m_sessions.end()) {
            return;
        }
        session = iterator->second;
        found = true;
        if (session.pendingTimer) {
            session.pendingTimer->cancel();
        }
        m_relay->removeToken(session.relayToken);
        m_sessions.erase(iterator);
    }
    if (!found) {
        return;
    }

    if (session.active) {
        finishSessionLog(session, utcNowIso8601(), reason);
    }
    if (notifyPeer) {
        const json message{{"sessionId", sessionId}, {"reason", reason}};
        sendJson(session.controller, common::SignalType::Disconnect, message);
        sendJson(session.target, common::SignalType::Disconnect, message);
    }
    spdlog::info("session {} ended: {}", sessionId, reason);
}

void ServerApp::endSessionsForConnection(Connection* connection, std::string_view reason) {
    std::vector<std::string> sessionIds;
    {
        const std::scoped_lock lock(m_stateMutex);
        for (const auto& [id, session] : m_sessions) {
            if (session.controller.get() == connection ||
                session.target.get() == connection) {
                sessionIds.push_back(id);
            }
        }
    }
    for (const auto& id : sessionIds) {
        endSession(id, std::string(reason), true);
    }
}

void ServerApp::finishSessionLog(
    const SessionState& session, std::string_view endedAt, std::string reason) {
    SessionLogRecord record;
    record.id = session.id;
    record.controllerUser = session.controllerUsername;
    record.controllerDevice = session.controllerDevice.name;
    record.targetUser = session.targetUsername;
    record.targetDevice = session.targetDevice.name;
    record.startedAt = session.startedAt;
    record.endedAt = endedAt;
    record.relay = true;
    record.reason = std::move(reason);
    const auto saved = m_accounts.appendSessionLog(record);
    if (!saved) {
        spdlog::warn("append session log failed: {}", saved.error());
    }
}

void ServerApp::onConnectionClosed(std::shared_ptr<Connection> connection) {
    if (!connection) {
        return;
    }
    {
        const std::scoped_lock lock(m_stateMutex);
        m_connections.erase(connection);
    }
    markOfflineAndRemove(connection, "connection_closed");
}

void ServerApp::markOfflineAndRemove(
    std::shared_ptr<Connection> connection, std::string_view reason) {
    std::optional<AuthState> auth;
    std::string username;
    {
        const std::scoped_lock lock(m_stateMutex);
        const auto authIterator = m_authByConnection.find(connection.get());
        if (authIterator == m_authByConnection.end()) {
            return;
        }
        auth = authIterator->second;
        username = auth->username;
        const auto deviceIterator = m_connectionsByDevice.find(auth->deviceKey);
        if (deviceIterator != m_connectionsByDevice.end() &&
            deviceIterator->second.get() == connection.get()) {
            m_connectionsByDevice.erase(deviceIterator);
            const auto storedDevice = m_devices.find(auth->deviceKey);
            if (storedDevice != m_devices.end()) {
                storedDevice->second.online = false;
                storedDevice->second.lastSeenMs = nowMilliseconds();
            }
        }
        m_authByConnection.erase(authIterator);
    }

    saveDevices();
    endSessionsForConnection(connection.get(), reason);
    broadcastDevices(username);
    spdlog::info("user '{}' device '{}' disconnected: {}", username,
                 auth->device.name, reason);
}

void ServerApp::kickUser(std::string_view username, std::string reason) {
    std::vector<std::shared_ptr<Connection>> connections;
    {
        const std::scoped_lock lock(m_stateMutex);
        // m_authByConnection 只保存状态，真实连接从设备索引取。
        std::unordered_set<Connection*> seen;
        for (const auto& [key, pointer] : m_connectionsByDevice) {
            if (pointer && key.rfind(std::string(username) + "/", 0) == 0 &&
                seen.insert(pointer.get()).second) {
                connections.push_back(pointer);
            }
        }
    }
    for (const auto& connection : connections) {
        sendError(connection, "kicked", reason);
        connection->close();
    }
}

void ServerApp::handleAccountUpdate(
    std::shared_ptr<Connection> connection, const json& request) {
    const auto auth = authFor(connection.get());
    if (!auth) {
        sendError(connection, "auth_required", "login required");
        return;
    }
    const std::string action = request.value("action", std::string{});

    if (action == "change_password") {
        const std::string oldAuth = request.value("oldAuthHash", std::string{});
        const std::string newAuth = request.value("newAuthHash", std::string{});
        const int newLength = request.value("passwordLength", 0);
        if (newLength < 8) {
            sendError(connection, "weak_password", "password must be at least 8 characters");
            return;
        }
        const auto changed =
            m_accounts.changePassword(auth->username, oldAuth, newAuth);
        if (!changed) {
            sendError(connection, "password_change_failed", changed.error());
            return;
        }
        sendJson(connection, common::SignalType::AccountUpdate,
                 json{{"code", 0}, {"action", action}});
        return;
    }

    if (action == "update_email") {
        const std::string email = request.value("email", std::string{});
        const auto updated = m_accounts.updateEmail(auth->username, email);
        if (!updated) {
            sendError(connection, "account_update_failed", updated.error());
            return;
        }
        sendJson(connection, common::SignalType::AccountUpdate,
                 json{{"code", 0}, {"action", action}});
        return;
    }

    if (action == "update_nickname") {
        const std::string nickname = request.value("nickname", std::string{});
        const auto updated = m_accounts.updateNickname(auth->username, nickname);
        if (!updated) {
            sendError(connection, "account_update_failed", updated.error());
            return;
        }
        sendJson(connection, common::SignalType::AccountUpdate,
                 json{{"code", 0}, {"action", action}});
        return;
    }

    if (action == "logout") {
        sendJson(connection, common::SignalType::AccountUpdate,
                 json{{"code", 0}, {"action", action}});
        connection->close();
        return;
    }

    sendError(connection, "unsupported_action", "unsupported account action");
}

void ServerApp::startSweepTimer() {
    m_sweepTimer.expires_after(std::chrono::seconds(5));
    m_sweepTimer.async_wait(
        [this](const std::error_code& error) { sweepDevices(error); });
}

void ServerApp::sweepDevices(const std::error_code& error) {
    if (error == asio::error::operation_aborted ||
        m_stopping.load(std::memory_order_relaxed)) {
        return;
    }

    const std::int64_t now = nowMilliseconds();
    std::vector<std::shared_ptr<Connection>> staleConnections;
    std::unordered_set<std::string> usernames;
    {
        const std::scoped_lock lock(m_stateMutex);
        for (auto& [key, device] : m_devices) {
            if (!device.online || now - device.lastSeenMs <= 30000) {
                continue;
            }
            device.online = false;
            const auto slash = key.find('/');
            if (slash != std::string::npos) {
                usernames.insert(key.substr(0, slash));
            }
            const auto connectionIterator = m_connectionsByDevice.find(key);
            if (connectionIterator != m_connectionsByDevice.end()) {
                staleConnections.push_back(connectionIterator->second);
            }
        }
    }

    for (const auto& connection : staleConnections) {
        sendError(connection, "heartbeat_timeout", "heartbeat timeout");
        connection->close();
    }
    if (!usernames.empty()) {
        saveDevices();
        for (const auto& username : usernames) {
            broadcastDevices(username);
        }
    }
    m_sweepTimer.expires_after(std::chrono::seconds(5));
    m_sweepTimer.async_wait(
        [this](const std::error_code& nextError) { sweepDevices(nextError); });
}

void ServerApp::startAdminTimer() {
    if (::GetConsoleWindow() == nullptr) {
        return;
    }
    std::cout << "管理控制台已就绪，输入 help 查看命令。\nxs> " << std::flush;
    m_adminTimer.expires_after(std::chrono::milliseconds(200));
    m_adminTimer.async_wait(
        [this](const std::error_code& error) { pollAdminConsole(error); });
}

void ServerApp::pollAdminConsole(const std::error_code& error) {
    if (error == asio::error::operation_aborted ||
        m_stopping.load(std::memory_order_relaxed)) {
        return;
    }

    while (_kbhit() != 0) {
        const int input = _getch();
        if (input == '\r') {
            std::cout << '\n';
            if (!m_adminInput.empty()) {
                std::cout << executeAdminCommand(m_adminInput) << std::flush;
                m_adminInput.clear();
            }
            std::cout << "xs> " << std::flush;
        } else if (input == '\b') {
            if (!m_adminInput.empty()) {
                m_adminInput.pop_back();
                std::cout << "\b \b" << std::flush;
            }
        } else if (input >= 32 && input < 127) {
            m_adminInput.push_back(static_cast<char>(input));
            std::cout << static_cast<char>(input) << std::flush;
        }
    }

    m_adminTimer.expires_after(std::chrono::milliseconds(200));
    m_adminTimer.async_wait(
        [this](const std::error_code& nextError) { pollAdminConsole(nextError); });
}

std::string ServerApp::executeAdminCommand(std::string_view command) {
    std::istringstream input{std::string(command)};
    std::string verb;
    input >> verb;
    std::ostringstream out;

    if (verb.empty() || verb == "help") {
        out << "命令:\n"
               "  status                        服务端状态摘要\n"
               "  users                         列出账号\n"
               "  sessions                      最近 20 条会话\n"
               "  disable <用户名>              禁用账号\n"
               "  enable <用户名>               启用账号\n"
               "  resetpwd <用户名> <新密码>    重置密码\n"
               "  delete <用户名>               删除账号\n"
               "  kick <用户名>                 强制下线\n"
               "  quit                          退出\n";
        return out.str();
    }
    if (verb == "status") {
        const auto snapshot = adminSnapshot();
        out << "版本 " << RA_VERSION << "  运行 " << snapshot.value("uptimeSeconds", 0)
            << " 秒\n"
            << "监听 " << snapshot.value("bind", std::string{}) << ":"
            << snapshot.value("port", 0) << "  中继 UDP " << snapshot.value("relayPort", 0)
            << "\n"
            << "连接 " << snapshot.value("connections", 0) << "  在线设备 "
            << snapshot.value("onlineDevices", 0) << "/" << snapshot.value("totalDevices", 0)
            << "  活跃会话 " << snapshot.value("activeSessions", 0) << "  账号 "
            << snapshot.value("accounts", 0) << "\n";
        return out.str();
    }
    if (verb == "users") {
        const auto users = m_accounts.listUsers();
        if (!users) {
            out << "error: " << users.error() << '\n';
            return out.str();
        }
        if (users.value().empty()) {
            out << "还没有账号\n";
            return out.str();
        }
        for (const auto& user : users.value()) {
            out << user.username << "  " << user.email << "  "
                << (user.disabled ? "已禁用" : "正常") << "  last=" << user.lastLoginAt
                << '\n';
        }
        return out.str();
    }
    if (verb == "sessions") {
        const auto sessions = m_accounts.listSessionLogs();
        if (!sessions) {
            out << "error: " << sessions.error() << '\n';
            return out.str();
        }
        if (sessions.value().empty()) {
            out << "还没有会话记录\n";
            return out.str();
        }
        const std::size_t start =
            sessions.value().size() > 20 ? sessions.value().size() - 20 : 0;
        for (std::size_t index = start; index < sessions.value().size(); ++index) {
            const auto& session = sessions.value()[index];
            out << session.startedAt << " -> " << session.endedAt << "  "
                << session.controllerDevice << " -> " << session.targetDevice << "  "
                << session.reason << '\n';
        }
        return out.str();
    }

    std::string username;
    input >> username;
    if (username.empty()) {
        out << "缺少用户名\n";
        return out.str();
    }

    if (verb == "disable" || verb == "enable") {
        const bool disabled = verb == "disable";
        const auto result = m_accounts.setDisabled(username, disabled);
        if (!result) {
            out << "error: " << result.error() << '\n';
        } else {
            out << username << (disabled ? " 已禁用" : " 已启用") << '\n';
            if (disabled) {
                kickUser(username, "account disabled");
            }
        }
        return out.str();
    }
    if (verb == "delete") {
        kickUser(username, "account deleted");
        const auto result = m_accounts.deleteUser(username);
        out << (result ? "账号已删除" : "error: " + result.error()) << '\n';
        return out.str();
    }
    if (verb == "resetpwd") {
        std::string password;
        input >> password;
        if (password.size() < 8) {
            out << "密码至少需要 8 个字符\n";
            return out.str();
        }
        const auto authHash = common::deriveClientAuthHash(username, password);
        if (authHash.empty()) {
            out << "无法生成密码校验值\n";
            return out.str();
        }
        const auto result = m_accounts.resetPassword(username, authHash);
        if (!result) {
            out << "error: " << result.error() << '\n';
        } else {
            out << username << " 的密码已重置\n";
            kickUser(username, "password reset");
        }
        return out.str();
    }
    if (verb == "kick") {
        kickUser(username, "kicked by administrator");
        out << "已请求下线: " << username << '\n';
        return out.str();
    }
    if (verb == "quit") {
        out << "服务端正在退出…\n";
        requestStop();
        return out.str();
    }
    out << "unknown command; type 'help'\n";
    return out.str();
}

std::string ServerApp::runAdminCommand(const std::string& command) {
    if (m_stopping.load(std::memory_order_relaxed)) {
        return "服务端正在停止，命令未执行\n";
    }
    auto promise = std::make_shared<std::promise<std::string>>();
    auto future = promise->get_future();
    asio::post(m_io, [this, command, promise]() {
        std::string output;
        try {
            output = executeAdminCommand(command);
        } catch (const std::exception& ex) {
            output = std::string("命令执行失败: ") + ex.what();
        }
        // 网页端执行的命令同步回 cmd 终端，两边看到的是同一个终端。
        if (::GetConsoleWindow() != nullptr) {
            std::cout << "\nxs> " << command << '\n' << output << "xs> " << std::flush;
        }
        promise->set_value(std::move(output));
    });
    if (future.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
        return "命令执行超时（服务端正忙）\n";
    }
    return future.get();
}

nlohmann::json ServerApp::adminSnapshot() const {
    json snapshot;
    snapshot["version"] = RA_VERSION;
    snapshot["pid"] = static_cast<std::uint32_t>(::GetCurrentProcessId());
    snapshot["startedAt"] = m_startedAtIso;
    snapshot["uptimeSeconds"] = static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() -
                                                         m_startedAt)
            .count());
    snapshot["bind"] = m_options.bindAddress;
    snapshot["port"] = m_options.port;
    snapshot["relayPort"] = m_relayPort;
    snapshot["adminPort"] = m_options.adminPort;
    snapshot["threads"] = m_options.ioThreads;

    std::size_t accounts = 0;
    std::size_t disabledAccounts = 0;
    std::size_t recentSessions = 0;
    if (const auto users = m_accounts.listUsers(); users) {
        accounts = users.value().size();
        for (const auto& user : users.value()) {
            if (user.disabled) {
                ++disabledAccounts;
            }
        }
    }
    if (const auto logs = m_accounts.listSessionLogs(); logs) {
        recentSessions = logs.value().size();
    }

    json devices = json::array();
    std::size_t onlineDevices = 0;
    json sessions = json::array();
    std::size_t activeSessions = 0;
    std::size_t connections = 0;
    {
        const std::scoped_lock lock(m_stateMutex);
        connections = m_connections.size();
        for (const auto& [key, device] : m_devices) {
            const auto slash = key.find('/');
            json item;
            item["username"] = slash == std::string::npos ? "" : key.substr(0, slash);
            item["deviceId"] = device.deviceId;
            item["name"] = device.name;
            item["os"] = device.os;
            item["lanIp"] = device.lanIp;
            item["publicIp"] = device.publicIp;
            item["udpPort"] = device.udpPort;
            item["online"] = device.online;
            item["lastSeenMs"] = device.lastSeenMs;
            devices.push_back(std::move(item));
            if (device.online) {
                ++onlineDevices;
            }
        }
        std::sort(devices.begin(), devices.end(), [](const json& a, const json& b) {
            if (a.value("online", false) != b.value("online", false)) {
                return a.value("online", false);
            }
            return a.value("name", std::string{}) < b.value("name", std::string{});
        });
        for (const auto& [id, session] : m_sessions) {
            json item;
            item["id"] = session.id;
            item["controllerUser"] = session.controllerUsername;
            item["controllerDevice"] = session.controllerDevice.name;
            item["targetUser"] = session.targetUsername;
            item["targetDevice"] = session.targetDevice.name;
            item["active"] = session.active;
            item["relay"] = session.forceRelay;
            item["startedAt"] = session.startedAt;
            sessions.push_back(std::move(item));
            if (session.active) {
                ++activeSessions;
            }
        }
    }

    snapshot["accounts"] = accounts;
    snapshot["disabledAccounts"] = disabledAccounts;
    snapshot["recentSessions"] = recentSessions;
    snapshot["totalDevices"] = devices.size();
    snapshot["onlineDevices"] = onlineDevices;
    snapshot["activeSessions"] = activeSessions;
    snapshot["connections"] = connections;
    snapshot["devices"] = std::move(devices);
    snapshot["sessions"] = std::move(sessions);

    // 进程内存：动态取 psapi，避免额外链接依赖。
    using GetProcessMemoryInfoFn = BOOL(WINAPI*)(HANDLE, PROCESS_MEMORY_COUNTERS*, DWORD);
    static GetProcessMemoryInfoFn memoryInfo = []() -> GetProcessMemoryInfoFn {
        HMODULE module = ::GetModuleHandleW(L"psapi.dll");
        if (module == nullptr) {
            module = ::LoadLibraryW(L"psapi.dll");
        }
        if (module == nullptr) {
            return nullptr;
        }
        return reinterpret_cast<GetProcessMemoryInfoFn>(
            ::GetProcAddress(module, "GetProcessMemoryInfo"));
    }();
    double memoryMb = 0.0;
    if (memoryInfo != nullptr) {
        PROCESS_MEMORY_COUNTERS counters{};
        if (memoryInfo(::GetCurrentProcess(), &counters, sizeof(counters)) != FALSE) {
            memoryMb = static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
        }
    }
    snapshot["memoryMb"] = std::round(memoryMb * 10.0) / 10.0;
    return snapshot;
}

void ServerApp::loadDevices() {
    const auto path = m_paths.dataDir / L"devices.json";
    std::error_code error;
    if (!std::filesystem::exists(path, error)) {
        return;
    }
    try {
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            return;
        }
        json jsonData;
        input >> jsonData;
        const std::scoped_lock lock(m_stateMutex);
        for (const auto& item : jsonData.value("devices", json::array())) {
            common::DeviceInfo device = item.get<common::DeviceInfo>();
            device.online = false;
            m_devices[deviceKey(item.value("username", std::string{}),
                               device.deviceId)] = device;
        }
    } catch (const std::exception& ex) {
        spdlog::warn("load devices.json failed: {}", ex.what());
    }
}

common::Result<void> ServerApp::saveDevices() {
    const std::scoped_lock persistLock(m_persistMutex);
    json devices = json::array();
    {
        const std::scoped_lock lock(m_stateMutex);
        for (const auto& [key, device] : m_devices) {
            const auto slash = key.find('/');
            json item = device;
            item["username"] = slash == std::string::npos ? "" : key.substr(0, slash);
            devices.push_back(std::move(item));
        }
    }

    try {
        std::error_code error;
        std::filesystem::create_directories(m_paths.dataDir, error);
        if (error) {
            return common::Result<void>::failure(error.message());
        }
        const auto path = m_paths.dataDir / L"devices.json";
        auto temporary = path;
        temporary += L".tmp";
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output) {
                return common::Result<void>::failure("cannot write devices.json.tmp");
            }
            output << json{{"devices", devices}}.dump(2);
            output.flush();
            if (!output) {
                return common::Result<void>::failure("write devices.json.tmp failed");
            }
        }
        if (::MoveFileExW(
                temporary.c_str(), path.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE) {
            return common::Result<void>::failure(fmt::format(
                "MoveFileExW devices.json failed: {}", ::GetLastError()));
        }
        return common::Result<void>{};
    } catch (const std::exception& ex) {
        return common::Result<void>::failure(
            std::string("save devices.json failed: ") + ex.what());
    }
}

void ServerApp::workerLoop() {
    try {
        m_io.run();
    } catch (const std::exception& ex) {
        spdlog::critical("unhandled exception in asio worker: {}", ex.what());
        requestStop();
    } catch (...) {
        spdlog::critical("unknown exception in asio worker");
        requestStop();
    }
}

}  // namespace ra::server
