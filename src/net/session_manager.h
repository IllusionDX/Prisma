#ifndef PRISMA_NET_SESSION_MANAGER_H
#define PRISMA_NET_SESSION_MANAGER_H

#include "net/network_protocol.h"
#include "net/transport.h"
#include "net/tunnel_provider.h"
#include "paint/document.h"
#include "paint/painter.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace prisma::net {

enum class SessionRole : uint8_t {
    Offline = 0,
    HostP2P,          // Authoritative peer host with local artist + optional Cloudflare Tunnel
    DedicatedServer,  // Authoritative headless server (no local artist; same wire protocol)
    Client            // Connected peer receiving authoritative commits & snapshots
};

struct HostOptions {
    std::string display_name = "Host";
    std::string session_name = "Prisma Session";
    std::string room_pin;               // Auto-generated 4-char PIN if empty
    std::string bind_host = "0.0.0.0";  // Bind address (127.0.0.1 or 0.0.0.0)
    uint16_t port = 7777;               // 0 = ephemeral OS port
    uint32_t accent_rgb = 0xA882FFu;
    bool enable_cloudflare_tunnel = true;
    AuthorityMode authority_mode = AuthorityMode::HostP2P;
};

struct JoinOptions {
    std::string display_name = "Artist";
    std::string join_code_or_url;
    std::string default_server_origin = "wss://sessions.prisma.app";
    uint32_t accent_rgb = 0x4EC9B0u;
};

struct SessionPollResult {
    bool document_replaced = false; // True when client received initial Welcome .prisma snapshot
    bool document_mutated = false;  // True when one or more remote ops were applied to Document
    bool peers_changed = false;
    bool cursors_changed = false;
    bool brush_status_changed = false;
    bool disconnected = false;
    std::string status_notice;
    std::vector<BrushRequestMessage> brush_requests;
    std::vector<BrushResponseMessage> brush_responses;
};

// Unified authoritative session manager supporting both Host-Authoritative P2P
// (LAN or Cloudflare Quick Tunnel) and future Dedicated Server deployments over the
// exact same binary protocol and transport abstraction.
class SessionManager {
public:
    SessionManager();
    ~SessionManager();

    SessionManager(const SessionManager&) = delete;
    SessionManager& operator=(const SessionManager&) = delete;

    bool start_host(const HostOptions& opts, std::string& out_error);
    bool join_session(const JoinOptions& opts, std::string& out_error);
    void stop();

    SessionRole role() const noexcept { return role_; }
    bool is_active() const noexcept { return role_ != SessionRole::Offline; }
    bool is_authority() const noexcept {
        return role_ == SessionRole::HostP2P || role_ == SessionRole::DedicatedServer;
    }
    bool is_client_welcomed() const noexcept { return role_ == SessionRole::Client && client_welcomed_; }

    uint32_t local_peer_id() const noexcept { return local_peer_id_; }
    uint64_t current_seq() const noexcept { return current_seq_; }
    uint16_t bound_port() const noexcept { return server_ ? server_->bound_port() : 0; }
    const std::string& room_pin() const noexcept { return room_pin_; }
    const std::string& last_error() const noexcept { return last_error_; }

    TunnelState tunnel_state() const noexcept { return tunnel_.state(); }
    std::string tunnel_public_url() const { return tunnel_.public_url(); }
    std::string tunnel_error() const { return tunnel_.last_error(); }

    // Canonical shareable code: returns CF-<slug>-<PIN> once tunnel is ready, else LAN-<ip>:<port>-<PIN>.
    std::string shareable_code() const;
    std::string lan_code() const;

    const std::vector<PeerInfo>& peers() const noexcept { return peers_; }

    // Submits a local operation (Stroke, Fill, Layer edit) that has ALREADY been applied locally
    // by the local user. Host assigns seq and broadcasts to peers; Client sends OpProposal to Host.
    void submit_local_op(const SessionOp& op);

    // Broadcasts ephemeral local cursor presence (throttled internally to ~30 Hz).
    void send_cursor_update(bool visible, bool painting, float doc_x, float doc_y, float radius_px);

    // Broadcasts the local peer's active brush name and sharing policy (borrow/copy).
    void send_brush_status(std::string_view brush_name, bool allow_borrow, bool allow_copy);

    // Requests another connected peer's current brush as a portable .ptl payload.
    // Returns a nonzero request_id on dispatch, or 0 if offline or targeting self/invalid peer.
    uint64_t request_peer_brush(uint32_t target_peer_id, BrushShareMode mode);

    // Sends a reply (accepted with .ptl bytes, or denied with reason) to a BrushRequest.
    void send_brush_response(const BrushResponseMessage& resp);

    // Pumps incoming network events on the UI/document thread and applies authoritative remote ops.
    SessionPollResult poll(prisma::Document& doc);

    // Applies a single SessionOp deterministically onto `doc` using `painter`.
    static bool apply_op_to_document(const SessionOp& op, prisma::Document& doc, prisma::Painter& painter);

private:
    void poll_authority(prisma::Document& doc, SessionPollResult& out);
    void poll_client(prisma::Document& doc, SessionPollResult& out);
    void broadcast_to_all_clients(const std::vector<uint8_t>& frame, ConnectionId exclude_conn = 0);
    std::vector<uint8_t> snapshot_document_bytes(const prisma::Document& doc) const;
    bool restore_document_bytes(prisma::Document& doc, const std::vector<uint8_t>& bytes) const;
    PeerInfo* find_peer_mut(uint32_t peer_id);

    SessionRole role_ = SessionRole::Offline;
    AuthorityMode authority_mode_ = AuthorityMode::HostP2P;
    uint32_t local_peer_id_ = 0;
    uint32_t next_peer_id_ = 2;
    uint64_t current_seq_ = 0;
    uint64_t next_client_op_id_ = 1;
    uint64_t next_brush_req_id_ = 1;
    bool client_welcomed_ = false;

    std::string session_name_;
    std::string room_pin_;
    std::string local_display_name_;
    uint32_t local_accent_rgb_ = 0xA882FFu;
    std::string lan_ipv4_;
    std::string last_error_;

    std::unique_ptr<IServerTransport> server_;
    std::unique_ptr<IClientTransport> client_;
    CloudflareTunnelProvider tunnel_;

    std::vector<PeerInfo> peers_;
    std::unordered_map<ConnectionId, uint32_t> conn_to_peer_;
    std::unordered_map<uint32_t, ConnectionId> peer_to_conn_;

    // Dedicated painter instance for deterministic remote stroke replay (isolated from local tool state).
    prisma::Painter replay_painter_;

    std::chrono::steady_clock::time_point last_cursor_sent_{};
};

} // namespace prisma::net

#endif // PRISMA_NET_SESSION_MANAGER_H
