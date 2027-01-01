#ifndef PRISMA_NET_TRANSPORT_H
#define PRISMA_NET_TRANSPORT_H

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace prisma::net {

using ConnectionId = uint64_t;

struct ServerTransportEvent {
    enum class Kind : uint8_t {
        Connected,
        Disconnected,
        Message
    };
    Kind kind = Kind::Message;
    ConnectionId conn_id = 0;
    std::vector<uint8_t> payload;
};

struct ClientTransportEvent {
    enum class Kind : uint8_t {
        Connected,
        Disconnected,
        Message,
        Error
    };
    Kind kind = Kind::Message;
    std::vector<uint8_t> payload;
    std::string detail;
};

// Abstract server transport (implemented by RFC 6455 WebSocket server today;
// swappable with QUIC, WebRTC, or a hosted relay without changing SessionManager).
class IServerTransport {
public:
    virtual ~IServerTransport() = default;

    virtual bool start(std::string_view bind_host, uint16_t port, std::string& out_error) = 0;
    virtual void stop() = 0;
    virtual bool is_running() const = 0;
    virtual uint16_t bound_port() const = 0;

    virtual void send(ConnectionId conn_id, std::vector<uint8_t> payload) = 0;
    virtual void close_connection(ConnectionId conn_id) = 0;
    virtual void drain_events(std::vector<ServerTransportEvent>& out_events) = 0;
};

// Abstract client transport (native WinHTTP ws:// + wss:// on Windows, POSIX ws:// on Linux/macOS).
class IClientTransport {
public:
    virtual ~IClientTransport() = default;

    virtual bool connect(std::string_view ws_url, std::string& out_error) = 0;
    virtual void disconnect() = 0;
    virtual bool is_connected() const = 0;

    virtual void send(std::vector<uint8_t> payload) = 0;
    virtual void drain_events(std::vector<ClientTransportEvent>& out_events) = 0;
};

std::unique_ptr<IServerTransport> create_websocket_server_transport();
std::unique_ptr<IClientTransport> create_websocket_client_transport();

std::string detect_local_ipv4();

} // namespace prisma::net

#endif // PRISMA_NET_TRANSPORT_H
