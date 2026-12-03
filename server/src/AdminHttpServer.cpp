#include "ra/server/AdminHttpServer.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <deque>
#include <map>
#include <string>
#include <string_view>

#include <asio/buffer.hpp>
#include <asio/read.hpp>
#include <asio/read_until.hpp>
#include <asio/streambuf.hpp>
#include <asio/write.hpp>
#include <spdlog/spdlog.h>

#include <Windows.h>

#include "ra/server/AdminConsoleHtml.h"

namespace ra::server {
namespace {

using asio::ip::tcp;

constexpr std::size_t kMaxHeaderBytes = 32 * 1024;
constexpr std::size_t kMaxBodyBytes = 64 * 1024;

std::string lowerCase(std::string_view text) {
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}

std::string trimCarriageReturn(std::string line) {
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    return line;
}

bool constantTimeEquals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}


// 日志里混有 Windows 给出的 GBK 错误文本。按 RFC 3629 严格校验，
// 只保留合法 UTF-8（含拒绝过长编码/代理对），其余字节替换成 '?',
// 这样 JSON 序列化永远不会抛异常。
bool utf8SequenceLength(const std::string_view input, std::size_t index,
                        std::size_t& length) {
    const auto byte = static_cast<unsigned char>(input[index]);
    const auto at = [&](std::size_t offset) {
        return static_cast<unsigned char>(input[index + offset]);
    };
    const auto continuation = [&](std::size_t offset) {
        return (at(offset) & 0xC0) == 0x80;
    };
    if (byte < 0x80) {
        length = 1;
        return true;
    }
    if (byte >= 0xC2 && byte <= 0xDF) {
        length = 2;
        return index + 1 < input.size() && continuation(1);
    }
    if (byte == 0xE0) {
        length = 3;
        return index + 2 < input.size() && at(1) >= 0xA0 && at(1) <= 0xBF &&
               continuation(2);
    }
    if ((byte >= 0xE1 && byte <= 0xEC) || (byte >= 0xEE && byte <= 0xEF)) {
        length = 3;
        return index + 2 < input.size() && continuation(1) && continuation(2);
    }
    if (byte == 0xED) {
        length = 3;
        return index + 2 < input.size() && at(1) >= 0x80 && at(1) <= 0x9F &&
               continuation(2);
    }
    if (byte == 0xF0) {
        length = 4;
        return index + 3 < input.size() && at(1) >= 0x90 && at(1) <= 0xBF &&
               continuation(2) && continuation(3);
    }
    if (byte >= 0xF1 && byte <= 0xF3) {
        length = 4;
        return index + 3 < input.size() && continuation(1) && continuation(2) &&
               continuation(3);
    }
    if (byte == 0xF4) {
        length = 4;
        return index + 3 < input.size() && at(1) >= 0x80 && at(1) <= 0x8F &&
               continuation(2) && continuation(3);
    }
    return false;
}

std::string logTextToUtf8(std::string_view input) {
    std::string output;
    output.reserve(input.size());
    std::size_t index = 0;
    while (index < input.size()) {
        std::size_t length = 0;
        if (utf8SequenceLength(input, index, length)) {
            output.append(input.substr(index, length));
            index += length;
        } else {
            output.push_back('?');
            ++index;
        }
    }
    return output;
}

std::string statusText(int code) {
    switch (code) {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        default: return "Internal Server Error";
    }
}

}  // namespace

struct AdminHttpServer::Session {
    explicit Session(asio::io_context& io) : socket(io) {}

    tcp::socket socket;
    asio::streambuf buffer{kMaxHeaderBytes};
    std::string method;
    std::string path;
    std::string query;
    std::map<std::string, std::string> headers;
    std::string body;
};

AdminHttpServer::AdminHttpServer(std::string bindAddress, std::uint16_t port,
                                 std::string token)
    : m_bindAddress(std::move(bindAddress)),
      m_port(port),
      m_token(std::move(token)),
      m_acceptor(m_io) {}

AdminHttpServer::~AdminHttpServer() {
    stop();
}

void AdminHttpServer::setHandlers(StatusProvider status, CommandHandler command,
                                  StopHandler stop, LogProvider logs) {
    m_status = std::move(status);
    m_command = std::move(command);
    m_stop = std::move(stop);
    m_logs = std::move(logs);
}

common::Result<void> AdminHttpServer::start() {
    std::error_code error;
    const auto address = asio::ip::make_address(m_bindAddress, error);
    if (error) {
        return common::Result<void>::failure(
            "invalid admin bind address: " + m_bindAddress);
    }
    const tcp::endpoint endpoint(address, m_port);
    m_acceptor.open(endpoint.protocol(), error);
    if (error) {
        return common::Result<void>::failure("admin listen failed: " + error.message());
    }
    m_acceptor.set_option(asio::socket_base::reuse_address(true), error);
    m_acceptor.bind(endpoint, error);
    if (error) {
        return common::Result<void>::failure("admin bind failed: " + error.message());
    }
    m_acceptor.listen(asio::socket_base::max_listen_connections, error);
    if (error) {
        return common::Result<void>::failure("admin listen failed: " + error.message());
    }
    m_port = m_acceptor.local_endpoint(error).port();
    m_running = true;
    acceptLoop();
    m_thread = std::thread([this]() {
        try {
            m_io.run();
        } catch (const std::exception& ex) {
            spdlog::error("admin console io error: {}", ex.what());
        }
    });
    return common::Result<void>{};
}

void AdminHttpServer::stop() {
    if (!m_running) {
        return;
    }
    m_running = false;
    std::error_code ignored;
    m_acceptor.close(ignored);
    m_io.stop();
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void AdminHttpServer::acceptLoop() {
    auto session = std::make_shared<Session>(m_io);
    m_acceptor.async_accept(session->socket, [this, session](std::error_code error) {
        if (!error) {
            handleSession(session);
        } else if (error != asio::error::operation_aborted) {
            spdlog::debug("admin accept error: {}", error.message());
        }
        if (m_running) {
            acceptLoop();
        }
    });
}

void AdminHttpServer::handleSession(std::shared_ptr<Session> session) {
    asio::async_read_until(
        session->socket, session->buffer, "\r\n\r\n",
        [this, session](std::error_code error, std::size_t /*bytes*/) {
            if (error) {
                return;
            }
            std::istream stream(&session->buffer);
            std::string requestLine;
            std::getline(stream, requestLine);
            requestLine = trimCarriageReturn(requestLine);

            std::string line;
            while (std::getline(stream, line)) {
                line = trimCarriageReturn(line);
                if (line.empty()) {
                    break;
                }
                const auto colon = line.find(':');
                if (colon == std::string::npos) {
                    continue;
                }
                std::string key = lowerCase(line.substr(0, colon));
                std::string value = line.substr(colon + 1);
                const auto first = value.find_first_not_of(" \t");
                value = first == std::string::npos ? "" : value.substr(first);
                session->headers[key] = value;
            }

            // 请求行: METHOD SP TARGET SP HTTP/1.1
            const auto firstSpace = requestLine.find(' ');
            const auto secondSpace =
                firstSpace == std::string::npos ? std::string::npos
                                                : requestLine.find(' ', firstSpace + 1);
            if (firstSpace == std::string::npos || secondSpace == std::string::npos) {
                return;  // 协议不对，直接断开
            }
            session->method = requestLine.substr(0, firstSpace);
            std::string target = requestLine.substr(firstSpace + 1,
                                                    secondSpace - firstSpace - 1);
            const auto question = target.find('?');
            if (question == std::string::npos) {
                session->path = target;
            } else {
                session->path = target.substr(0, question);
                session->query = target.substr(question + 1);
            }

            std::size_t contentLength = 0;
            if (const auto it = session->headers.find("content-length");
                it != session->headers.end()) {
                try {
                    contentLength = static_cast<std::size_t>(std::stoul(it->second));
                } catch (...) {
                    contentLength = 0;
                }
            }
            if (contentLength > kMaxBodyBytes) {
                return;
            }
            const std::size_t already = session->buffer.size();
            if (contentLength <= already) {
                std::string body(asio::buffers_begin(session->buffer.data()),
                                 asio::buffers_begin(session->buffer.data()) +
                                     static_cast<std::ptrdiff_t>(contentLength));
                session->body = std::move(body);
                dispatch(session);
                return;
            }

            const std::size_t remaining = contentLength - already;
            asio::async_read(
                session->socket, session->buffer, asio::transfer_exactly(remaining),
                [this, session, contentLength](std::error_code readError, std::size_t) {
                    if (readError) {
                        return;
                    }
                    std::string body(
                        asio::buffers_begin(session->buffer.data()),
                        asio::buffers_begin(session->buffer.data()) +
                            static_cast<std::ptrdiff_t>(contentLength));
                    session->body = std::move(body);
                    dispatch(session);
                });
        });
}

bool AdminHttpServer::authBlocked(const std::string& peer) {
    const auto iterator = m_authFailures.find(peer);
    if (iterator == m_authFailures.end()) {
        return false;
    }
    auto& attempts = iterator->second;
    const auto now = std::chrono::steady_clock::now();
    while (!attempts.empty() &&
           now - attempts.front() > std::chrono::seconds(60)) {
        attempts.pop_front();
    }
    if (attempts.empty()) {
        m_authFailures.erase(iterator);
        return false;
    }
    return attempts.size() >= 12;
}

void AdminHttpServer::recordAuthFailure(const std::string& peer) {
    auto& attempts = m_authFailures[peer];
    attempts.push_back(std::chrono::steady_clock::now());
    if (attempts.size() > 64) {
        attempts.pop_front();
    }
}

void AdminHttpServer::clearAuthFailures(const std::string& peer) {
    m_authFailures.erase(peer);
}

void AdminHttpServer::dispatch(const std::shared_ptr<Session>& session) {
    auto respond = [session](int code, std::string_view contentType,
                             std::string body) {
        const std::string head =
            "HTTP/1.1 " + std::to_string(code) + " " + statusText(code) + "\r\n" +
            "Content-Type: " + std::string(contentType) + "\r\n" +
            "Content-Length: " + std::to_string(body.size()) + "\r\n" +
            "Cache-Control: no-store\r\n"
            "X-Content-Type-Options: nosniff\r\n"
            "X-Frame-Options: DENY\r\n"
            "Referrer-Policy: no-referrer\r\n"
            "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; "
            "script-src 'unsafe-inline'; img-src data:; connect-src 'self'; "
            "base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n"
            "Connection: close\r\n\r\n";
        auto payload = std::make_shared<std::string>(head + body);
        asio::async_write(
            session->socket, asio::buffer(*payload),
            [session, payload](std::error_code, std::size_t) {
                std::error_code ignored;
                session->socket.shutdown(tcp::socket::shutdown_both, ignored);
                session->socket.close(ignored);
            });
    };
    auto respondJson = [&respond](int code, const nlohmann::json& value) {
        respond(code, "application/json; charset=utf-8", value.dump(2));
    };

    std::string peer = "unknown";
    {
        std::error_code endpointError;
        const auto endpoint = session->socket.remote_endpoint(endpointError);
        if (!endpointError) {
            peer = endpoint.address().to_string();
        }
    }

    // 只保护 /api/*；页面本身公开，未带令牌时前端显示登录框。
    const bool needsAuth = session->path.rfind("/api/", 0) == 0 && !m_token.empty();
    if (needsAuth) {
        if (authBlocked(peer)) {
            respondJson(429, {{"error", "too many attempts"}});
            return;
        }
        bool authorized = false;
        if (const auto it = session->headers.find("x-admin-token");
            it != session->headers.end()) {
            authorized = constantTimeEquals(it->second, m_token);
        }
        if (!authorized && !session->query.empty()) {
            std::size_t start = 0;
            while (start <= session->query.size()) {
                const auto end = session->query.find('&', start);
                const std::string pair = session->query.substr(
                    start, end == std::string::npos ? std::string::npos : end - start);
                if (pair.rfind("token=", 0) == 0) {
                    authorized = constantTimeEquals(pair.substr(6), m_token);
                }
                if (end == std::string::npos) {
                    break;
                }
                start = end + 1;
            }
        }
        if (!authorized) {
            recordAuthFailure(peer);
            respondJson(401, {{"error", "unauthorized"}});
            return;
        }
        clearAuthFailures(peer);
    }

    try {
    const std::string& path = session->path;
    if (session->method == "GET" && (path == "/" || path == "/index.html")) {
        respond(200, "text/html; charset=utf-8", std::string(kAdminConsoleHtml));
        return;
    }
    if (session->method == "GET" && path == "/favicon.ico") {
        respond(204, "image/x-icon", {});
        return;
    }
    if (session->method == "GET" && path == "/healthz") {
        respond(200, "text/plain; charset=utf-8", "ok");
        return;
    }
    if (session->method == "POST" && path == "/api/shutdown") {
        spdlog::info("admin shutdown requested from {}", peer);
        respondJson(200, {{"ok", true}});
        if (m_stop) {
            m_stop();
        }
        return;
    }
    if (session->method == "GET" && path == "/api/status") {
        if (!m_status) {
            respondJson(500, {{"error", "status provider missing"}});
            return;
        }
        try {
            respondJson(200, m_status());
        } catch (const std::exception& ex) {
            respondJson(500, {{"error", ex.what()}});
        }
        return;
    }
    if (session->method == "GET" && path == "/api/logs") {
        if (!m_logs) {
            respondJson(404, {{"error", "logs unavailable"}});
            return;
        }
        const std::string text = logTextToUtf8(m_logs(200));
        respondJson(200, {{"text", text}});
        return;
    }
    if (session->method == "POST" && path == "/api/command") {
        if (!m_command) {
            respondJson(500, {{"error", "command handler missing"}});
            return;
        }
        std::string command;
        try {
            const auto body = nlohmann::json::parse(session->body);
            command = body.value("command", std::string{});
        } catch (const std::exception&) {
            respondJson(400, {{"ok", false}, {"output", "请求体不是合法 JSON"}});
            return;
        }
        if (command.empty()) {
            respondJson(400, {{"ok", false}, {"output", "缺少 command 字段"}});
            return;
        }
        if (command.size() > 512) {
            respondJson(400, {{"ok", false}, {"output", "命令过长"}});
            return;
        }
        spdlog::info("admin command from {}: {}", peer, command);
        std::string output;
        try {
            output = m_command(command);
        } catch (const std::exception& ex) {
            output = std::string("命令执行失败: ") + ex.what();
        }
        const bool stopping = lowerCase(command).rfind("quit", 0) == 0;
        respondJson(200, {{"ok", true}, {"output", output}, {"stopping", stopping}});
        if (stopping && m_stop) {
            m_stop();
        }
        return;
    }
    if (session->method != "GET" && session->method != "POST") {
        respondJson(405, {{"error", "method not allowed"}});
        return;
    }
    respondJson(404, {{"error", "not found"}});
    } catch (const std::exception& ex) {
        spdlog::warn("admin request failed: {}", ex.what());
        respondJson(500, {{"error", ex.what()}});
    } catch (...) {
        spdlog::warn("admin request failed: unknown error");
        respondJson(500, {{"error", "unknown error"}});
    }
}

}  // namespace ra::server
