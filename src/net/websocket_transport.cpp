#include "net/transport.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <winhttp.h>
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
#endif

namespace prisma::net {

namespace {

constexpr size_t kMaxWsFrameBytes = 64u * 1024u * 1024u;

#ifdef _WIN32
struct WinsockGuard {
    WinsockGuard() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    }
    ~WinsockGuard() { WSACleanup(); }
};
void ensure_winsock() {
    static WinsockGuard g_wsa;
}
void close_socket(SocketHandle s) {
    if (s != kInvalidSocket) closesocket(s);
}
void set_nonblocking(SocketHandle s) {
    u_long mode = 1;
    ioctlsocket(s, FIONBIO, &mode);
}
bool socket_would_block() {
    const int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINTR;
}
#else
void ensure_winsock() {}
void close_socket(SocketHandle s) {
    if (s != kInvalidSocket) close(s);
}
void set_nonblocking(SocketHandle s) {
    int flags = fcntl(s, F_GETFL, 0);
    if (flags >= 0) fcntl(s, F_SETFL, flags | O_NONBLOCK);
}
bool socket_would_block() {
    return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR;
}
#endif

std::array<uint8_t, 20> sha1_digest(std::string_view input) {
    auto rol = [](uint32_t v, unsigned bits) -> uint32_t {
        return (v << bits) | (v >> (32u - bits));
    };

    uint32_t h0 = 0x67452301u;
    uint32_t h1 = 0xEFCDAB89u;
    uint32_t h2 = 0x98BADCFEu;
    uint32_t h3 = 0x10325476u;
    uint32_t h4 = 0xC3D2E1F0u;

    std::vector<uint8_t> msg(input.begin(), input.end());
    const uint64_t bit_len = static_cast<uint64_t>(msg.size()) * 8ull;
    msg.push_back(0x80u);
    while ((msg.size() % 64u) != 56u) msg.push_back(0x00u);
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFu));
    }

    uint32_t w[80]{};
    for (size_t chunk = 0; chunk < msg.size(); chunk += 64u) {
        for (int i = 0; i < 16; ++i) {
            const size_t o = chunk + static_cast<size_t>(i) * 4u;
            w[i] = (static_cast<uint32_t>(msg[o]) << 24) |
                   (static_cast<uint32_t>(msg[o + 1u]) << 16) |
                   (static_cast<uint32_t>(msg[o + 2u]) << 8) |
                   static_cast<uint32_t>(msg[o + 3u]);
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }

        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20)      { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d;            k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else             { f = b ^ c ^ d;            k = 0xCA62C1D6u; }
            const uint32_t tmp = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = tmp;
        }
        h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
    }

    std::array<uint8_t, 20> out{};
    const uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        out[static_cast<size_t>(i * 4 + 0)] = static_cast<uint8_t>((hs[i] >> 24) & 0xFFu);
        out[static_cast<size_t>(i * 4 + 1)] = static_cast<uint8_t>((hs[i] >> 16) & 0xFFu);
        out[static_cast<size_t>(i * 4 + 2)] = static_cast<uint8_t>((hs[i] >> 8) & 0xFFu);
        out[static_cast<size_t>(i * 4 + 3)] = static_cast<uint8_t>(hs[i] & 0xFFu);
    }
    return out;
}

std::string base64_encode(const uint8_t* data, size_t len) {
    static constexpr char kTab[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2u) / 3u) * 4u);
    for (size_t i = 0; i < len; i += 3u) {
        const uint32_t b0 = data[i];
        const uint32_t b1 = (i + 1u < len) ? data[i + 1u] : 0u;
        const uint32_t b2 = (i + 2u < len) ? data[i + 2u] : 0u;
        const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kTab[(triple >> 18) & 0x3Fu]);
        out.push_back(kTab[(triple >> 12) & 0x3Fu]);
        out.push_back((i + 1u < len) ? kTab[(triple >> 6) & 0x3Fu] : '=');
        out.push_back((i + 2u < len) ? kTab[triple & 0x3Fu] : '=');
    }
    return out;
}

std::vector<uint8_t> build_ws_server_frame(uint8_t opcode, const uint8_t* payload, size_t len) {
    std::vector<uint8_t> f;
    f.reserve(len + 10u);
    f.push_back(static_cast<uint8_t>(0x80u | (opcode & 0x0Fu)));
    if (len < 126u) {
        f.push_back(static_cast<uint8_t>(len));
    } else if (len <= 0xFFFFu) {
        f.push_back(126u);
        f.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
        f.push_back(static_cast<uint8_t>(len & 0xFFu));
    } else {
        f.push_back(127u);
        const uint64_t len64 = static_cast<uint64_t>(len);
        for (int i = 7; i >= 0; --i) {
            f.push_back(static_cast<uint8_t>((len64 >> (i * 8)) & 0xFFu));
        }
    }
    if (payload && len > 0) {
        f.insert(f.end(), payload, payload + len);
    }
    return f;
}

std::string find_http_header_ci(const std::string& req, std::string_view key_lower) {
    size_t pos = 0;
    while (pos < req.size()) {
        size_t eol = req.find("\r\n", pos);
        if (eol == std::string::npos) eol = req.size();
        const std::string_view line(req.data() + pos, eol - pos);
        const size_t colon = line.find(':');
        if (colon != std::string_view::npos && colon == key_lower.size()) {
            bool match = true;
            for (size_t i = 0; i < colon; ++i) {
                if (std::tolower(static_cast<unsigned char>(line[i])) != key_lower[i]) {
                    match = false;
                    break;
                }
            }
            if (match) {
                size_t v = colon + 1u;
                while (v < line.size() && (line[v] == ' ' || line[v] == '\t')) ++v;
                size_t vend = line.size();
                while (vend > v && (line[vend - 1u] == ' ' || line[vend - 1u] == '\t')) --vend;
                return std::string(line.substr(v, vend - v));
            }
        }
        if (eol == req.size()) break;
        pos = eol + 2u;
    }
    return {};
}

class WebSocketServerTransport final : public IServerTransport {
public:
    WebSocketServerTransport() = default;
    ~WebSocketServerTransport() override { stop(); }

    bool start(std::string_view bind_host, uint16_t port, std::string& out_error) override {
        stop();
        ensure_winsock();

        SocketHandle srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (srv == kInvalidSocket) {
            out_error = "Failed to create listening socket";
            return false;
        }
        int opt = 1;
        setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        if (bind_host.empty() || bind_host == "0.0.0.0") {
            addr.sin_addr.s_addr = htonl(INADDR_ANY);
        } else {
            const std::string host_s(bind_host);
            if (inet_pton(AF_INET, host_s.c_str(), &addr.sin_addr) != 1) {
                addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            }
        }

        if (bind(srv, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
            close_socket(srv);
            out_error = "Failed to bind port " + std::to_string(port);
            return false;
        }
        if (listen(srv, 16) != 0) {
            close_socket(srv);
            out_error = "Failed to listen on socket";
            return false;
        }

        sockaddr_in actual{};
        socklen_t actual_len = sizeof(actual);
        if (getsockname(srv, reinterpret_cast<sockaddr*>(&actual), &actual_len) == 0) {
            bound_port_.store(ntohs(actual.sin_port), std::memory_order_release);
        } else {
            bound_port_.store(port, std::memory_order_release);
        }

        set_nonblocking(srv);
        listen_sock_ = srv;
        running_.store(true, std::memory_order_release);
        worker_ = std::thread([this]() { run_loop(); });
        return true;
    }

    void stop() override {
        running_.store(false, std::memory_order_release);
        if (worker_.joinable()) worker_.join();
        if (listen_sock_ != kInvalidSocket) {
            close_socket(listen_sock_);
            listen_sock_ = kInvalidSocket;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (auto& kv : conns_) {
                close_socket(kv.second.sock);
            }
            conns_.clear();
            events_.clear();
        }
        bound_port_.store(0, std::memory_order_release);
    }

    bool is_running() const override { return running_.load(std::memory_order_acquire); }
    uint16_t bound_port() const override { return bound_port_.load(std::memory_order_acquire); }

    void send(ConnectionId conn_id, std::vector<uint8_t> payload) override {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = conns_.find(conn_id);
        if (it == conns_.end() || !it->second.handshake_done) return;
        auto frame = build_ws_server_frame(0x2u, payload.data(), payload.size());
        it->second.out_queue.push_back(std::move(frame));
    }

    void close_connection(ConnectionId conn_id) override {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = conns_.find(conn_id);
        if (it != conns_.end()) {
            it->second.closing = true;
        }
    }

    void drain_events(std::vector<ServerTransportEvent>& out_events) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (events_.empty()) return;
        out_events.insert(out_events.end(),
                          std::make_move_iterator(events_.begin()),
                          std::make_move_iterator(events_.end()));
        events_.clear();
    }

private:
    struct Conn {
        ConnectionId id = 0;
        SocketHandle sock = kInvalidSocket;
        bool handshake_done = false;
        bool closing = false;
        std::vector<uint8_t> in_buf;
        std::vector<uint8_t> frag_buf;
        std::deque<std::vector<uint8_t>> out_queue;
        size_t out_offset = 0;
    };

    void run_loop() {
        while (running_.load(std::memory_order_acquire)) {
            fd_set rfds;
            fd_set wfds;
            FD_ZERO(&rfds);
            FD_ZERO(&wfds);

            FD_SET(listen_sock_, &rfds);
#ifndef _WIN32
            int max_fd = listen_sock_;
#endif
            std::vector<std::pair<ConnectionId, SocketHandle>> active;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                active.reserve(conns_.size());
                for (const auto& kv : conns_) {
                    FD_SET(kv.second.sock, &rfds);
                    if (!kv.second.out_queue.empty()) {
                        FD_SET(kv.second.sock, &wfds);
                    }
#ifndef _WIN32
                    if (kv.second.sock > max_fd) max_fd = kv.second.sock;
#endif
                    active.push_back({kv.first, kv.second.sock});
                }
            }

            timeval tv{};
            tv.tv_sec = 0;
            tv.tv_usec = 10000;
#ifdef _WIN32
            const int ready = select(0, &rfds, &wfds, nullptr, &tv);
#else
            const int ready = select(max_fd + 1, &rfds, &wfds, nullptr, &tv);
#endif
            if (ready < 0) continue;

            if (ready > 0 && FD_ISSET(listen_sock_, &rfds)) {
                for (;;) {
                    sockaddr_in cli_addr{};
                    socklen_t cli_len = sizeof(cli_addr);
                    SocketHandle cs = accept(listen_sock_, reinterpret_cast<sockaddr*>(&cli_addr), &cli_len);
                    if (cs == kInvalidSocket) break;
                    set_nonblocking(cs);
                    int nodelay = 1;
                    setsockopt(cs, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
                    std::lock_guard<std::mutex> lock(mutex_);
                    const ConnectionId cid = next_conn_id_++;
                    Conn c{};
                    c.id = cid;
                    c.sock = cs;
                    conns_.emplace(cid, std::move(c));
                }
            }

            std::vector<ConnectionId> to_remove;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (const auto& [cid, sock] : active) {
                    auto it = conns_.find(cid);
                    if (it == conns_.end()) continue;
                    Conn& c = it->second;

                    if (c.closing) {
                        to_remove.push_back(cid);
                        continue;
                    }

                    if (ready > 0 && FD_ISSET(sock, &wfds)) {
                        while (!c.out_queue.empty()) {
                            const auto& front = c.out_queue.front();
                            const size_t rem = front.size() - c.out_offset;
                            const int sent = ::send(sock,
                                                    reinterpret_cast<const char*>(front.data() + c.out_offset),
                                                    static_cast<int>(rem), 0);
                            if (sent > 0) {
                                c.out_offset += static_cast<size_t>(sent);
                                if (c.out_offset >= front.size()) {
                                    c.out_queue.pop_front();
                                    c.out_offset = 0;
                                }
                            } else if (sent < 0 && socket_would_block()) {
                                break;
                            } else {
                                c.closing = true;
                                break;
                            }
                        }
                    }

                    if (c.closing) {
                        to_remove.push_back(cid);
                        continue;
                    }

                    if (ready > 0 && FD_ISSET(sock, &rfds)) {
                        uint8_t tmp[8192];
                        for (;;) {
                            const int n = ::recv(sock, reinterpret_cast<char*>(tmp), sizeof(tmp), 0);
                            if (n > 0) {
                                c.in_buf.insert(c.in_buf.end(), tmp, tmp + n);
                                if (c.in_buf.size() > kMaxWsFrameBytes + 1024u) {
                                    c.closing = true;
                                    break;
                                }
                            } else if (n == 0) {
                                c.closing = true;
                                break;
                            } else {
                                if (!socket_would_block()) c.closing = true;
                                break;
                            }
                        }
                        if (!c.closing) {
                            process_incoming_locked(c);
                        }
                    }

                    if (c.closing) {
                        to_remove.push_back(cid);
                    }
                }

                for (ConnectionId cid : to_remove) {
                    auto it = conns_.find(cid);
                    if (it != conns_.end()) {
                        const bool was_ws = it->second.handshake_done;
                        close_socket(it->second.sock);
                        conns_.erase(it);
                        if (was_ws) {
                            events_.push_back({ServerTransportEvent::Kind::Disconnected, cid, {}});
                        }
                    }
                }
            }
        }
    }

    void process_incoming_locked(Conn& c) {
        if (!c.handshake_done) {
            const std::string req(reinterpret_cast<const char*>(c.in_buf.data()), c.in_buf.size());
            const size_t hdr_end = req.find("\r\n\r\n");
            if (hdr_end == std::string::npos) {
                if (c.in_buf.size() > 16384u) c.closing = true;
                return;
            }
            const std::string ws_key = find_http_header_ci(req.substr(0, hdr_end), "sec-websocket-key");
            if (ws_key.empty()) {
                const std::string ok_resp =
                    "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 14\r\nConnection: close\r\n\r\nPrisma Session";
                c.out_queue.emplace_back(ok_resp.begin(), ok_resp.end());
                c.closing = true;
                return;
            }
            const std::string accept_src = ws_key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
            const auto digest = sha1_digest(accept_src);
            const std::string accept_b64 = base64_encode(digest.data(), digest.size());
            const std::string resp =
                "HTTP/1.1 101 Switching Protocols\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                "Sec-WebSocket-Accept: " + accept_b64 + "\r\n\r\n";
            c.out_queue.emplace_back(resp.begin(), resp.end());
            c.in_buf.erase(c.in_buf.begin(), c.in_buf.begin() + static_cast<ptrdiff_t>(hdr_end + 4u));
            c.handshake_done = true;
            events_.push_back({ServerTransportEvent::Kind::Connected, c.id, {}});
        }

        while (c.in_buf.size() >= 2u) {
            const uint8_t b0 = c.in_buf[0];
            const uint8_t b1 = c.in_buf[1];
            const bool fin = (b0 & 0x80u) != 0u;
            const uint8_t opcode = b0 & 0x0Fu;
            const bool masked = (b1 & 0x80u) != 0u;
            uint64_t payload_len = b1 & 0x7Fu;
            size_t hdr_len = 2u;

            if (payload_len == 126u) {
                if (c.in_buf.size() < 4u) return;
                payload_len = (static_cast<uint64_t>(c.in_buf[2]) << 8) | c.in_buf[3];
                hdr_len = 4u;
            } else if (payload_len == 127u) {
                if (c.in_buf.size() < 10u) return;
                payload_len = 0;
                for (int i = 0; i < 8; ++i) {
                    payload_len = (payload_len << 8) | c.in_buf[2u + static_cast<size_t>(i)];
                }
                hdr_len = 10u;
            }

            if (payload_len > kMaxWsFrameBytes) {
                c.closing = true;
                return;
            }

            const size_t mask_bytes = masked ? 4u : 0u;
            const size_t total_len = hdr_len + mask_bytes + static_cast<size_t>(payload_len);
            if (c.in_buf.size() < total_len) return;

            std::vector<uint8_t> payload(static_cast<size_t>(payload_len));
            if (payload_len > 0) {
                const uint8_t* src = c.in_buf.data() + hdr_len + mask_bytes;
                if (masked) {
                    const uint8_t* mask = c.in_buf.data() + hdr_len;
                    for (size_t i = 0; i < static_cast<size_t>(payload_len); ++i) {
                        payload[i] = src[i] ^ mask[i & 3u];
                    }
                } else {
                    std::memcpy(payload.data(), src, static_cast<size_t>(payload_len));
                }
            }
            c.in_buf.erase(c.in_buf.begin(), c.in_buf.begin() + static_cast<ptrdiff_t>(total_len));

            if (opcode == 0x8u) {
                c.closing = true;
                return;
            } else if (opcode == 0x9u) {
                c.out_queue.push_back(build_ws_server_frame(0xAu, payload.data(), payload.size()));
            } else if (opcode == 0xAu) {
                continue;
            } else if (opcode == 0x0u || opcode == 0x1u || opcode == 0x2u) {
                if (opcode != 0x0u) c.frag_buf.clear();
                c.frag_buf.insert(c.frag_buf.end(), payload.begin(), payload.end());
                if (fin) {
                    events_.push_back({ServerTransportEvent::Kind::Message, c.id, std::move(c.frag_buf)});
                    c.frag_buf.clear();
                }
            }
        }
    }

    SocketHandle listen_sock_ = kInvalidSocket;
    std::atomic<bool> running_{false};
    std::atomic<uint16_t> bound_port_{0};
    std::thread worker_;
    std::mutex mutex_;
    ConnectionId next_conn_id_ = 1;
    std::unordered_map<ConnectionId, Conn> conns_;
    std::vector<ServerTransportEvent> events_;
};

struct ParsedWsUrl {
    bool valid = false;
    bool secure = false;
    std::string host;
    uint16_t port = 80;
    std::string path = "/";
};

ParsedWsUrl parse_ws_url(std::string_view url) {
    ParsedWsUrl p{};
    if (url.rfind("wss://", 0) == 0) {
        p.secure = true;
        p.port = 443;
        url.remove_prefix(6);
    } else if (url.rfind("ws://", 0) == 0) {
        p.secure = false;
        p.port = 80;
        url.remove_prefix(5);
    } else {
        return p;
    }

    const size_t slash = url.find('/');
    const std::string_view authority = (slash == std::string_view::npos) ? url : url.substr(0, slash);
    p.path = (slash == std::string_view::npos) ? "/" : std::string(url.substr(slash));

    const size_t colon = authority.rfind(':');
    if (colon != std::string_view::npos) {
        p.host = std::string(authority.substr(0, colon));
        const long port_l = std::strtol(std::string(authority.substr(colon + 1)).c_str(), nullptr, 10);
        if (port_l <= 0 || port_l > 65535) return p;
        p.port = static_cast<uint16_t>(port_l);
    } else {
        p.host = std::string(authority);
    }
    p.valid = !p.host.empty();
    return p;
}

#ifdef _WIN32
std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

class WinHttpWebSocketClient final : public IClientTransport {
public:
    WinHttpWebSocketClient() = default;
    ~WinHttpWebSocketClient() override { disconnect(); }

    bool connect(std::string_view ws_url, std::string& out_error) override {
        disconnect();
        const ParsedWsUrl u = parse_ws_url(ws_url);
        if (!u.valid) {
            out_error = "Invalid WebSocket URL";
            return false;
        }

        h_session_ = WinHttpOpen(L"PrismaNet/1.0",
                                 WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 WINHTTP_NO_PROXY_NAME,
                                 WINHTTP_NO_PROXY_BYPASS, 0);
        if (!h_session_) {
            out_error = "WinHttpOpen failed";
            return false;
        }

        const std::wstring whost = utf8_to_wide(u.host);
        const std::wstring wpath = utf8_to_wide(u.path);

        h_connect_ = WinHttpConnect(h_session_, whost.c_str(), u.port, 0);
        if (!h_connect_) {
            out_error = "WinHttpConnect failed for " + u.host;
            cleanup_handles();
            return false;
        }

        const DWORD req_flags = u.secure ? WINHTTP_FLAG_SECURE : 0u;
        HINTERNET h_req = WinHttpOpenRequest(h_connect_, L"GET", wpath.c_str(),
                                             nullptr, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES, req_flags);
        if (!h_req) {
            out_error = "WinHttpOpenRequest failed";
            cleanup_handles();
            return false;
        }

        if (!WinHttpSetOption(h_req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0)) {
            out_error = "WinHttpSetOption(UPGRADE_TO_WEB_SOCKET) failed";
            WinHttpCloseHandle(h_req);
            cleanup_handles();
            return false;
        }

        if (!WinHttpSendRequest(h_req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) ||
            !WinHttpReceiveResponse(h_req, nullptr)) {
            out_error = "Could not connect to " + u.host + ":" + std::to_string(u.port);
            WinHttpCloseHandle(h_req);
            cleanup_handles();
            return false;
        }

        h_ws_ = WinHttpWebSocketCompleteUpgrade(h_req, 0);
        WinHttpCloseHandle(h_req);
        if (!h_ws_) {
            out_error = "WebSocket handshake rejected by server";
            cleanup_handles();
            return false;
        }

        connected_.store(true, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(events_mutex_);
            events_.push_back({ClientTransportEvent::Kind::Connected, {}, {}});
        }

        recv_thread_ = std::thread([this]() { recv_loop(); });
        return true;
    }

    void disconnect() override {
        const bool was = connected_.exchange(false, std::memory_order_acq_rel);
        {
            std::lock_guard<std::mutex> lock(send_mutex_);
            if (h_ws_) {
                WinHttpWebSocketClose(h_ws_, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
                WinHttpCloseHandle(h_ws_);
                h_ws_ = nullptr;
            }
        }
        if (recv_thread_.joinable()) recv_thread_.join();
        cleanup_handles();
        if (was) {
            std::lock_guard<std::mutex> lock(events_mutex_);
            events_.push_back({ClientTransportEvent::Kind::Disconnected, {}, {}});
        }
    }

    bool is_connected() const override { return connected_.load(std::memory_order_acquire); }

    void send(std::vector<uint8_t> payload) override {
        std::lock_guard<std::mutex> lock(send_mutex_);
        if (!h_ws_ || !connected_.load(std::memory_order_acquire)) return;
        const DWORD err = WinHttpWebSocketSend(
            h_ws_,
            WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE,
            payload.empty() ? nullptr : payload.data(),
            static_cast<DWORD>(payload.size()));
        if (err != ERROR_SUCCESS) {
            connected_.store(false, std::memory_order_release);
        }
    }

    void drain_events(std::vector<ClientTransportEvent>& out_events) override {
        std::lock_guard<std::mutex> lock(events_mutex_);
        if (events_.empty()) return;
        out_events.insert(out_events.end(),
                          std::make_move_iterator(events_.begin()),
                          std::make_move_iterator(events_.end()));
        events_.clear();
    }

private:
    void cleanup_handles() {
        if (h_ws_)      { WinHttpCloseHandle(h_ws_);      h_ws_ = nullptr; }
        if (h_connect_) { WinHttpCloseHandle(h_connect_); h_connect_ = nullptr; }
        if (h_session_) { WinHttpCloseHandle(h_session_); h_session_ = nullptr; }
    }

    void recv_loop() {
        std::vector<uint8_t> chunk(16384u);
        std::vector<uint8_t> msg;
        while (connected_.load(std::memory_order_acquire)) {
            DWORD bytes_read = 0;
            WINHTTP_WEB_SOCKET_BUFFER_TYPE buf_type = WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE;
            const DWORD err = WinHttpWebSocketReceive(
                h_ws_, chunk.data(), static_cast<DWORD>(chunk.size()), &bytes_read, &buf_type);
            if (err != ERROR_SUCCESS) {
                if (connected_.exchange(false, std::memory_order_acq_rel)) {
                    std::lock_guard<std::mutex> lock(events_mutex_);
                    events_.push_back({ClientTransportEvent::Kind::Disconnected, {}, "Connection closed"});
                }
                break;
            }
            if (buf_type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
                if (connected_.exchange(false, std::memory_order_acq_rel)) {
                    std::lock_guard<std::mutex> lock(events_mutex_);
                    events_.push_back({ClientTransportEvent::Kind::Disconnected, {}, "Closed by host"});
                }
                break;
            }
            if (bytes_read > 0) {
                msg.insert(msg.end(), chunk.data(), chunk.data() + bytes_read);
                if (msg.size() > kMaxWsFrameBytes) {
                    connected_.store(false, std::memory_order_release);
                    break;
                }
            }
            if (buf_type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE ||
                buf_type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
                std::lock_guard<std::mutex> lock(events_mutex_);
                events_.push_back({ClientTransportEvent::Kind::Message, std::move(msg), {}});
                msg.clear();
            }
        }
    }

    HINTERNET h_session_ = nullptr;
    HINTERNET h_connect_ = nullptr;
    HINTERNET h_ws_ = nullptr;
    std::atomic<bool> connected_{false};
    std::mutex send_mutex_;
    std::mutex events_mutex_;
    std::vector<ClientTransportEvent> events_;
    std::thread recv_thread_;
};
#else
class PosixWebSocketClient final : public IClientTransport {
public:
    ~PosixWebSocketClient() override { disconnect(); }
    bool connect(std::string_view ws_url, std::string& out_error) override {
        const ParsedWsUrl u = parse_ws_url(ws_url);
        if (!u.valid) { out_error = "Invalid WebSocket URL"; return false; }
        if (u.secure) { out_error = "wss:// requires a TLS client transport on POSIX"; return false; }
        out_error = "POSIX ws:// client transport not yet implemented";
        return false;
    }
    void disconnect() override {}
    bool is_connected() const override { return false; }
    void send(std::vector<uint8_t>) override {}
    void drain_events(std::vector<ClientTransportEvent>&) override {}
};
#endif

} // namespace

std::unique_ptr<IServerTransport> create_websocket_server_transport() {
    return std::make_unique<WebSocketServerTransport>();
}

std::unique_ptr<IClientTransport> create_websocket_client_transport() {
#ifdef _WIN32
    return std::make_unique<WinHttpWebSocketClient>();
#else
    return std::make_unique<PosixWebSocketClient>();
#endif
}

std::string detect_local_ipv4() {
    ensure_winsock();
    SocketHandle s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kInvalidSocket) return "127.0.0.1";

    sockaddr_in remote{};
    remote.sin_family = AF_INET;
    remote.sin_port = htons(53);
    inet_pton(AF_INET, "1.1.1.1", &remote.sin_addr);

    std::string result = "127.0.0.1";
    if (::connect(s, reinterpret_cast<const sockaddr*>(&remote), sizeof(remote)) == 0) {
        sockaddr_in local{};
        socklen_t len = sizeof(local);
        if (getsockname(s, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
            char buf[INET_ADDRSTRLEN]{};
            if (inet_ntop(AF_INET, &local.sin_addr, buf, sizeof(buf)) != nullptr) {
                result = buf;
            }
        }
    }
    close_socket(s);
    return result;
}

} // namespace prisma::net
