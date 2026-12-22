#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include "bridge/BitwigBridgeClient.h"
#include "io/JsonMini.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace retrocap {

namespace {

#if defined(_WIN32)
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;

void closeSocket(SocketHandle s) noexcept {
    if (s != INVALID_SOCKET) {
        closesocket(s);
    }
}

void setSocketTimeoutMs(SocketHandle s, int timeoutMs) noexcept {
    const DWORD tv = static_cast<DWORD>(std::max(1, timeoutMs));
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
}

class WsaGuard {
public:
    static bool ensure() noexcept {
        static std::mutex mtx;
        static bool initialized = false;
        std::lock_guard<std::mutex> lock(mtx);
        if (!initialized) {
            WSADATA wsa{};
            if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
                return false;
            }
            initialized = true;
        }
        return true;
    }
};
#else
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;

void closeSocket(SocketHandle s) noexcept {
    if (s >= 0) {
        close(s);
    }
}

void setSocketTimeoutMs(SocketHandle s, int timeoutMs) noexcept {
    const int ms = std::max(1, timeoutMs);
    timeval tv{};
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

struct WsaGuard {
    static bool ensure() noexcept { return true; }
};
#endif

bool sendAll(SocketHandle s, const char* data, size_t len) noexcept {
    size_t sent = 0;
    while (sent < len) {
#if defined(_WIN32)
        const int n = send(s, data + sent, static_cast<int>(len - sent), 0);
#else
        const ssize_t n = send(s, data + sent, len - sent, MSG_NOSIGNAL);
#endif
        if (n <= 0) {
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

std::string getEnvVar(const char* name) {
#if defined(_WIN32)
    char* val = nullptr;
    size_t len = 0;
    if (_dupenv_s(&val, &len, name) == 0 && val != nullptr) {
        std::string out(val);
        std::free(val);
        return out;
    }
    return {};
#else
    const char* val = std::getenv(name);
    return (val && val[0]) ? std::string(val) : std::string{};
#endif
}

std::string toLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string trimAscii(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

struct ParsedHttp {
    std::string startLine;
    std::string method;
    std::string path;
    int statusCode = 0;
    size_t contentLength = 0;
    std::string tokenHeader;
    std::string body;
};

bool readHttpMessage(SocketHandle s, ParsedHttp& out, size_t maxBytes = 65536) {
    std::string raw;
    raw.reserve(2048);
    char buf[1024];

    size_t headerEnd = std::string::npos;
    while (raw.size() < maxBytes) {
#if defined(_WIN32)
        const int n = recv(s, buf, static_cast<int>(sizeof(buf)), 0);
#else
        const ssize_t n = recv(s, buf, sizeof(buf), 0);
#endif
        if (n <= 0) {
            break;
        }
        raw.append(buf, static_cast<size_t>(n));
        headerEnd = raw.find("\r\n\r\n");
        if (headerEnd != std::string::npos) {
            break;
        }
    }

    if (headerEnd == std::string::npos) {
        return false;
    }

    const std::string headersPart = raw.substr(0, headerEnd);
    out.body = raw.substr(headerEnd + 4);

    std::istringstream iss(headersPart);
    if (!std::getline(iss, out.startLine)) {
        return false;
    }
    if (!out.startLine.empty() && out.startLine.back() == '\r') {
        out.startLine.pop_back();
    }

    // Parse request line ("POST /v1/trigger HTTP/1.1") or response line ("HTTP/1.1 200 OK").
    {
        std::istringstream ls(out.startLine);
        std::string a, b;
        ls >> a >> b;
        if (a.compare(0, 5, "HTTP/") == 0) {
            out.statusCode = std::atoi(b.c_str());
        } else {
            out.method = a;
            out.path = b;
            const size_t q = out.path.find('?');
            if (q != std::string::npos) {
                out.path.resize(q);
            }
        }
    }

    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const size_t colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        const std::string key = toLowerAscii(trimAscii(line.substr(0, colon)));
        const std::string val = trimAscii(line.substr(colon + 1));
        if (key == "content-length") {
            out.contentLength = static_cast<size_t>(std::strtoul(val.c_str(), nullptr, 10));
        } else if (key == "x-retrocap-token") {
            out.tokenHeader = val;
        }
    }

    if (out.contentLength > maxBytes) {
        return false;
    }
    while (out.body.size() < out.contentLength) {
#if defined(_WIN32)
        const int n = recv(s, buf, static_cast<int>(sizeof(buf)), 0);
#else
        const ssize_t n = recv(s, buf, sizeof(buf), 0);
#endif
        if (n <= 0) {
            break;
        }
        out.body.append(buf, static_cast<size_t>(n));
    }
    if (out.body.size() > out.contentLength && out.contentLength > 0) {
        out.body.resize(out.contentLength);
    }
    return true;
}

void writeHttpResponse(SocketHandle s, int statusCode, const char* statusText, const std::string& jsonBody) {
    char header[256];
    const int hdrLen = std::snprintf(
        header, sizeof(header),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n\r\n",
        statusCode, statusText, jsonBody.size());
    if (hdrLen > 0) {
        sendAll(s, header, static_cast<size_t>(hdrLen));
        if (!jsonBody.empty()) {
            sendAll(s, jsonBody.data(), jsonBody.size());
        }
    }
}

} // namespace

bool httpPostLoopback(uint16_t port,
                      const std::string& path,
                      const std::string& token,
                      const std::string& jsonBody,
                      int& outStatusCode,
                      std::string& outBody,
                      int timeoutMs) {
    outStatusCode = 0;
    outBody.clear();
    if (port == 0 || !WsaGuard::ensure()) {
        return false;
    }

    SocketHandle sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == kInvalidSocket) {
        return false;
    }
    setSocketTimeoutMs(sock, timeoutMs);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (connect(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        closeSocket(sock);
        return false;
    }

    std::ostringstream req;
    req << "POST " << path << " HTTP/1.1\r\n"
        << "Host: 127.0.0.1:" << port << "\r\n"
        << "Content-Type: application/json\r\n";
    if (!token.empty()) {
        req << "X-RetroCap-Token: " << token << "\r\n";
    }
    req << "Content-Length: " << jsonBody.size() << "\r\n"
        << "Connection: close\r\n\r\n"
        << jsonBody;

    const std::string reqStr = req.str();
    if (!sendAll(sock, reqStr.data(), reqStr.size())) {
        closeSocket(sock);
        return false;
    }

    ParsedHttp resp{};
    const bool ok = readHttpMessage(sock, resp);
    closeSocket(sock);
    if (!ok) {
        return false;
    }
    outStatusCode = resp.statusCode;
    outBody = std::move(resp.body);
    return true;
}

BitwigBridgeClient::~BitwigBridgeClient() {
    stop();
}

std::string BitwigBridgeClient::defaultDiscoveryFilePath() {
#if defined(_WIN32)
    const std::string localAppData = getEnvVar("LOCALAPPDATA");
    if (!localAppData.empty()) {
        return (std::filesystem::path(localAppData) / "RetroCap" / "bitwig-bridge.json").string();
    }
#else
    const std::string xdgData = getEnvVar("XDG_DATA_HOME");
    if (!xdgData.empty()) {
        return (std::filesystem::path(xdgData) / "RetroCap" / "bitwig-bridge.json").string();
    }
    const std::string home = getEnvVar("HOME");
    if (!home.empty()) {
        return (std::filesystem::path(home) / ".local" / "share" / "RetroCap" / "bitwig-bridge.json").string();
    }
#endif
    return (std::filesystem::temp_directory_path() / "RetroCap" / "bitwig-bridge.json").string();
}

bool BitwigBridgeClient::start(const BridgeConfig& config, BridgeCallbacks callbacks) {
    stop();
    if (!WsaGuard::ensure()) {
        return false;
    }

    config_ = config;
    if (config_.discoveryFilePath.empty()) {
        config_.discoveryFilePath = defaultDiscoveryFilePath();
    }
    callbacks_ = std::move(callbacks);

    SocketHandle ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == kInvalidSocket) {
        return false;
    }

    int opt = 1;
#if defined(_WIN32)
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = 0; // ephemeral port
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (bind(ls, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(ls, 8) != 0) {
        closeSocket(ls);
        return false;
    }

    sockaddr_in boundAddr{};
#if defined(_WIN32)
    int addrLen = sizeof(boundAddr);
#else
    socklen_t addrLen = sizeof(boundAddr);
#endif
    if (getsockname(ls, reinterpret_cast<sockaddr*>(&boundAddr), &addrLen) != 0) {
        closeSocket(ls);
        return false;
    }

    listenSock_ = static_cast<intptr_t>(ls);
    localPort_.store(ntohs(boundAddr.sin_port), std::memory_order_release);
    linked_.store(false, std::memory_order_release);
    remotePort_.store(0, std::memory_order_release);
    metaDirty_.store(true, std::memory_order_release);
    running_.store(true, std::memory_order_release);

    thread_ = std::thread(&BitwigBridgeClient::threadLoop, this);
    return true;
}

void BitwigBridgeClient::stop() {
    if (running_.exchange(false, std::memory_order_acq_rel)) {
        if (thread_.joinable()) {
            thread_.join();
        }
        sendUnregister();
    } else if (thread_.joinable()) {
        thread_.join();
    }

    if (listenSock_ != -1) {
        closeSocket(static_cast<SocketHandle>(listenSock_));
        listenSock_ = -1;
    }
    localPort_.store(0, std::memory_order_release);
    remotePort_.store(0, std::memory_order_release);
    linked_.store(false, std::memory_order_release);
}

std::string BitwigBridgeClient::buildStatusJson(const BridgeInstanceMeta& meta) const {
    std::ostringstream oss;
    oss << "{\"instanceId\":\"" << jsonEscape(meta.instanceId) << "\","
        << "\"callbackPort\":" << localPort_.load(std::memory_order_relaxed) << ","
        << "\"trackName\":\"" << jsonEscape(meta.trackName) << "\","
        << "\"trackColor\":{\"r\":" << static_cast<int>(meta.colorR)
        << ",\"g\":" << static_cast<int>(meta.colorG)
        << ",\"b\":" << static_cast<int>(meta.colorB) << "},"
        << "\"previewActive\":" << (meta.previewActive ? "true" : "false") << ","
        << "\"activeStep\":" << meta.activeStep << "}";
    return oss.str();
}

bool BitwigBridgeClient::sendRegister(uint16_t remotePort, const std::string& token) {
    BridgeInstanceMeta meta{};
    if (callbacks_.getStatus) {
        meta = callbacks_.getStatus();
    }
    const std::string body = buildStatusJson(meta);
    int status = 0;
    std::string resp;
    const bool ok = httpPostLoopback(remotePort, "/v1/register", token, body, status, resp, config_.requestTimeoutMs);
    return ok && status >= 200 && status < 300;
}

void BitwigBridgeClient::sendUnregister() {
    uint16_t port = 0;
    std::string token;
    {
        std::lock_guard<std::mutex> lock(connMutex_);
        port = discoveredPort_;
        token = discoveredToken_;
    }
    if (port == 0 || !callbacks_.getStatus) {
        return;
    }
    const BridgeInstanceMeta meta = callbacks_.getStatus();
    const std::string body = "{\"instanceId\":\"" + jsonEscape(meta.instanceId) + "\"}";
    int status = 0;
    std::string resp;
    (void)httpPostLoopback(port, "/v1/unregister", token, body, status, resp, 250);
}

bool BitwigBridgeClient::tryDiscoverAndRegister() {
    std::ifstream ifs(config_.discoveryFilePath);
    if (!ifs.is_open()) {
        linked_.store(false, std::memory_order_release);
        remotePort_.store(0, std::memory_order_release);
        return false;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    const std::string json = ss.str();

    int portInt = 0;
    std::string token;
    if (!jsonExtractInt(json, "port", portInt) || portInt <= 0 || portInt > 65535) {
        linked_.store(false, std::memory_order_release);
        remotePort_.store(0, std::memory_order_release);
        return false;
    }
    (void)jsonExtractString(json, "token", token);

    const uint16_t port = static_cast<uint16_t>(portInt);
    {
        std::lock_guard<std::mutex> lock(connMutex_);
        discoveredPort_ = port;
        discoveredToken_ = token;
    }

    if (sendRegister(port, token)) {
        remotePort_.store(port, std::memory_order_release);
        linked_.store(true, std::memory_order_release);
        return true;
    }
    linked_.store(false, std::memory_order_release);
    remotePort_.store(0, std::memory_order_release);
    return false;
}

void BitwigBridgeClient::handleAcceptedSocket(intptr_t clientSockInt) {
    SocketHandle cs = static_cast<SocketHandle>(clientSockInt);
    setSocketTimeoutMs(cs, 500);

    ParsedHttp req{};
    if (!readHttpMessage(cs, req)) {
        writeHttpResponse(cs, 400, "Bad Request", "{\"ok\":false,\"error\":\"malformed request\"}");
        closeSocket(cs);
        return;
    }

    std::string expectedToken;
    {
        std::lock_guard<std::mutex> lock(connMutex_);
        expectedToken = discoveredToken_;
    }
    if (!expectedToken.empty() && req.tokenHeader != expectedToken) {
        writeHttpResponse(cs, 401, "Unauthorized", "{\"ok\":false,\"error\":\"invalid token\"}");
        closeSocket(cs);
        return;
    }

    if (req.method == "GET" && req.path == "/v1/status") {
        BridgeInstanceMeta meta{};
        if (callbacks_.getStatus) {
            meta = callbacks_.getStatus();
        }
        writeHttpResponse(cs, 200, "OK", buildStatusJson(meta));
    } else if (req.method == "POST" && req.path == "/v1/trigger") {
        BridgeTriggerCommand cmd{};
        cmd.hasStep = jsonExtractInt(req.body, "step", cmd.step);
        cmd.hasDelta = jsonExtractInt(req.body, "delta", cmd.delta);
        (void)jsonExtractBool(req.body, "toggleLast", cmd.toggleLast);
        (void)jsonExtractBool(req.body, "selectOnly", cmd.selectOnly);
        cmd.hasBeats = jsonExtractInt(req.body, "beats", cmd.beats);
        if (callbacks_.onTrigger) {
            callbacks_.onTrigger(cmd);
        }
        writeHttpResponse(cs, 200, "OK", "{\"ok\":true}");
    } else if (req.method == "POST" && req.path == "/v1/cancel") {
        if (callbacks_.onCancel) {
            callbacks_.onCancel();
        }
        writeHttpResponse(cs, 200, "OK", "{\"ok\":true}");
    } else if (req.method == "POST" && req.path == "/v1/commit") {
        BridgeCommitCommand cmd{};
        std::string marginStr;
        if (jsonExtractString(req.body, "marginMode", marginStr)) {
            cmd.hasMarginMode = true;
            if (marginStr == "margin4") {
                cmd.marginMode = ExportMarginMode::Margin4Bars;
            } else if (marginStr == "loop") {
                cmd.marginMode = ExportMarginMode::LoopOnly;
            } else {
                cmd.marginMode = ExportMarginMode::Full;
            }
        }
        int bitDepth = 0;
        if (jsonExtractInt(req.body, "bitDepth", bitDepth)) {
            cmd.hasWavFormat = true;
            cmd.wavFormat = (bitDepth == 24) ? WavFormat::Pcm24 : WavFormat::Float32;
        }
        if (callbacks_.onCommit) {
            callbacks_.onCommit(cmd);
        }
        writeHttpResponse(cs, 200, "OK", "{\"ok\":true}");
    } else if (req.method == "POST" && req.path == "/v1/release") {
        BridgeReleaseCommand cmd{};
        (void)jsonExtractBool(req.body, "now", cmd.releaseNow);
        cmd.hasAtBeat = jsonExtractNumber(req.body, "atBeat", cmd.atBeat);
        if (callbacks_.onRelease) {
            callbacks_.onRelease(cmd);
        }
        writeHttpResponse(cs, 200, "OK", "{\"ok\":true}");
    } else {
        writeHttpResponse(cs, 404, "Not Found", "{\"ok\":false,\"error\":\"not found\"}");
    }

    closeSocket(cs);
}

void BitwigBridgeClient::threadLoop() {
    auto nextMaintenance = std::chrono::steady_clock::now();
    SocketHandle ls = static_cast<SocketHandle>(listenSock_);

    while (running_.load(std::memory_order_acquire)) {
        const auto now = std::chrono::steady_clock::now();
        if (metaDirty_.exchange(false, std::memory_order_acq_rel) || now >= nextMaintenance) {
            (void)tryDiscoverAndRegister();
            const int intervalMs = linked_.load(std::memory_order_relaxed)
                ? std::max(200, config_.heartbeatIntervalMs)
                : std::max(200, config_.discoveryIntervalMs);
            nextMaintenance = std::chrono::steady_clock::now() + std::chrono::milliseconds(intervalMs);
        }

#if defined(_WIN32)
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(ls, &readSet);
        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 50000; // 50 ms
        const int ready = select(0, &readSet, nullptr, nullptr, &tv);
        if (ready > 0 && FD_ISSET(ls, &readSet)) {
            SocketHandle cs = accept(ls, nullptr, nullptr);
            if (cs != INVALID_SOCKET) {
                handleAcceptedSocket(static_cast<intptr_t>(cs));
            }
        }
#else
        pollfd pfd{};
        pfd.fd = ls;
        pfd.events = POLLIN;
        const int ready = poll(&pfd, 1, 50);
        if (ready > 0 && (pfd.revents & POLLIN) != 0) {
            SocketHandle cs = accept(ls, nullptr, nullptr);
            if (cs >= 0) {
                handleAcceptedSocket(static_cast<intptr_t>(cs));
            }
        }
#endif
    }
}

BridgePushClipResponse BitwigBridgeClient::pushClip(const ExportResult& result, const BridgeInstanceMeta& meta) {
    BridgePushClipResponse out{};
    uint16_t port = 0;
    std::string token;
    {
        std::lock_guard<std::mutex> lock(connMutex_);
        port = discoveredPort_;
        token = discoveredToken_;
    }
    if (port == 0 || !linked_.load(std::memory_order_acquire)) {
        out.error = "Bitwig bridge not linked";
        return out;
    }

    std::ostringstream oss;
    oss << "{\"instanceId\":\"" << jsonEscape(meta.instanceId) << "\","
        << "\"commitId\":" << result.commitId << ","
        << "\"trackName\":\"" << jsonEscape(meta.trackName) << "\","
        << "\"audioPath\":\"" << jsonEscape(result.audioPath) << "\","
        << "\"midiPath\":\"" << jsonEscape(result.midiPath) << "\","
        << "\"hasAudio\":" << (result.hasAudio ? "true" : "false") << ","
        << "\"hasMidi\":" << (result.hasMidi ? "true" : "false") << ","
        << "\"bpm\":" << result.bpm << ","
        << "\"timeSigNum\":" << result.timeSigNum << ","
        << "\"timeSigDen\":" << result.timeSigDen << ","
        << "\"loopStartBeats\":" << result.loopStartBeats << ","
        << "\"loopLengthBeats\":" << result.loopLengthBeats << ","
        << "\"playStartBeats\":" << result.playStartBeats << ","
        << "\"playStartOffsetBeats\":" << result.playStartOffsetBeats << ","
        << "\"hostPlaying\":" << (result.hostPlaying ? "true" : "false") << ","
        << "\"hostBeat\":" << result.hostBeat << ","
        << "\"step\":" << result.step << "}";

    int status = 0;
    std::string respBody;
    if (!httpPostLoopback(port, "/v1/push-clip", token, oss.str(), status, respBody, config_.requestTimeoutMs)) {
        out.error = "HTTP request to Bitwig bridge failed";
        return out;
    }

    if (status < 200 || status >= 300) {
        out.error = "Bitwig bridge returned HTTP " + std::to_string(status);
        (void)jsonExtractString(respBody, "error", out.error);
        return out;
    }

    bool okField = true;
    (void)jsonExtractBool(respBody, "ok", okField);
    out.ok = okField;
    out.hasLaunchBeat = jsonExtractNumber(respBody, "launchBeat", out.launchBeat);
    (void)jsonExtractBool(respBody, "releaseNow", out.releaseNow);
    (void)jsonExtractString(respBody, "error", out.error);
    return out;
}

} // namespace retrocap
