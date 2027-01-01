#ifndef PRISMA_NET_NETWORK_PROTOCOL_H
#define PRISMA_NET_NETWORK_PROTOCOL_H

#include "paint/blend.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace prisma::net {

constexpr uint32_t kProtocolMagic   = 0x54454E50u; // "PNET" little-endian
constexpr uint16_t kProtocolVersion = 1u;

enum class AuthorityMode : uint8_t {
    HostP2P         = 0, // Peer-hosted authoritative star topology (LAN or Cloudflare Tunnel)
    DedicatedServer = 1  // Headless hosted authoritative server (identical wire protocol)
};

enum class MessageType : uint8_t {
    Hello        = 1,  // Client -> Authority: version, room PIN, display name, accent color
    Welcome      = 2,  // Authority -> Client: peer_id, authority_mode, seq, peers, .prisma snapshot
    Reject       = 3,  // Authority -> Client: human-readable rejection reason
    PeerJoined   = 4,  // Authority -> All: new peer info
    PeerLeft     = 5,  // Authority -> All: peer_id
    CursorUpdate = 6,  // Bidirectional ephemeral cursor/tool presence (unsequenced)
    OpProposal   = 7,  // Client -> Authority: client_op_id + SessionOp
    OpCommit     = 8,  // Authority -> All: monotonic seq + author_peer_id + client_op_id + SessionOp
    Ping          = 9,  // Keepalive / RTT probe
    Pong          = 10, // Keepalive / RTT reply
    BrushRequest  = 11, // Peer -> Authority -> Target: request target's current brush (.ptl bytes)
    BrushResponse = 12, // Target -> Authority -> Requester: accept/deny + .ptl payload
    BrushStatus   = 13  // Peer -> Authority -> All: ephemeral active brush name & sharing flags
};

enum class BrushShareMode : uint8_t {
    Borrow = 0, // Temporary session use; not persisted to the requester's library
    Copy   = 1  // Permanent copy imported into the requester's library
};

enum class OperationKind : uint8_t {
    Stroke          = 1,
    Fill            = 2,
    LayerAdd        = 3,
    LayerRemove     = 4,
    LayerVisibility = 5,
    LayerOpacity    = 6,
    LayerBlend      = 7,
    LayerRename     = 8,
    LayerClear      = 9
};

struct StrokeSample {
    float x = 0.0f;
    float y = 0.0f;
    float pressure = 1.0f;
    float time_ms = 0.0f;
};

struct StrokeOpData {
    uint64_t layer_id = 0;
    uint32_t color_rgba8 = 0xFF000000u;
    bool erase = false;
    prisma::BlendMode blend_mode = prisma::BlendMode::Normal;
    float size_px = 12.0f;
    float hardness = 0.90f;
    float opacity = 1.0f;
    float flow = 1.0f;
    float spacing = 0.12f;
    int32_t antialias = 2;
    int32_t stabilizer = 0;
    int32_t taper = 0;
    bool pressure_size = true;
    float pressure_size_min = 0.10f;
    bool pressure_opacity = false;
    float pressure_opacity_min = 0.10f;
    std::string tip_id;
    std::string texture_id;
    float texture_depth = 0.0f;
    std::vector<StrokeSample> samples;
};

struct FillOpData {
    uint64_t layer_id = 0;
    int32_t x = 0;
    int32_t y = 0;
    uint32_t color_rgba8 = 0xFF000000u;
    int32_t tolerance = 32;
    int32_t antialias = 2;
};

struct LayerOpData {
    uint64_t layer_id = 0;
    uint64_t parent_id = 0;
    bool flag = true;     // visible / is_folder
    float value = 1.0f;   // opacity
    prisma::BlendMode blend = prisma::BlendMode::Normal;
    std::string name;
};

struct SessionOp {
    OperationKind kind = OperationKind::Stroke;
    StrokeOpData stroke{};
    FillOpData fill{};
    LayerOpData layer{};
};

struct PeerInfo {
    uint32_t peer_id = 0;
    uint32_t accent_rgb = 0xA882FFu;
    bool is_host = false;
    std::string display_name;

    // Ephemeral presence state (updated via CursorUpdate / BrushStatus, not persisted in op log)
    bool cursor_visible = false;
    float cursor_doc_x = 0.0f;
    float cursor_doc_y = 0.0f;
    float cursor_radius_px = 12.0f;
    bool cursor_painting = false;
    std::string active_brush_name;
    bool allow_brush_borrow = true;
    bool allow_brush_copy = true;
};

struct HelloMessage {
    uint16_t version = kProtocolVersion;
    std::string room_pin;
    std::string display_name;
    uint32_t accent_rgb = 0xA882FFu;
};

struct WelcomeMessage {
    uint32_t assigned_peer_id = 0;
    AuthorityMode authority_mode = AuthorityMode::HostP2P;
    uint64_t current_seq = 0;
    std::string session_name;
    std::vector<PeerInfo> peers;
    std::vector<uint8_t> document_prisma_bytes;
};

struct CursorUpdateMessage {
    uint32_t peer_id = 0;
    bool visible = true;
    bool painting = false;
    float doc_x = 0.0f;
    float doc_y = 0.0f;
    float radius_px = 12.0f;
};

struct OpProposalMessage {
    uint64_t client_op_id = 0;
    SessionOp op{};
};

struct OpCommitMessage {
    uint64_t seq = 0;
    uint32_t author_peer_id = 0;
    uint64_t client_op_id = 0;
    SessionOp op{};
};

struct BrushRequestMessage {
    uint64_t request_id = 0;
    uint32_t from_peer_id = 0;
    uint32_t target_peer_id = 0;
    BrushShareMode mode = BrushShareMode::Borrow;
};

struct BrushResponseMessage {
    uint64_t request_id = 0;
    uint32_t from_peer_id = 0;
    uint32_t target_peer_id = 0;
    BrushShareMode mode = BrushShareMode::Borrow;
    bool accepted = false;
    std::string brush_name;
    std::string reason;
    std::vector<uint8_t> ptl_bytes;
};

struct BrushStatusMessage {
    uint32_t peer_id = 0;
    std::string brush_name;
    bool allow_borrow = true;
    bool allow_copy = true;
};

// Shareable session code supporting Cloudflare Quick Tunnels, direct LAN, and future hosted servers:
//   - "CF-<slug>-<PIN>"        -> wss://<slug>.trycloudflare.com  (PIN=<PIN>)
//   - "LAN-<host>:<port>-<PIN>" -> ws://<host>:<port>              (PIN=<PIN>)
//   - "PRISMA-<room6>"         -> wss://<default_server>/room/<room6>
//   - Raw "ws://..." or "wss://..." URL (optional "#<PIN>" suffix)
struct SessionCode {
    enum class Kind : uint8_t {
        Invalid = 0,
        CloudflareTunnel,
        DirectLan,
        HostedServer,
        RawUrl
    };

    Kind kind = Kind::Invalid;
    std::string ws_url;
    std::string room_pin;
    std::string code;

    bool valid() const noexcept { return kind != Kind::Invalid && !ws_url.empty(); }

    static SessionCode make_cloudflare(std::string_view tunnel_https_or_slug, std::string_view pin);
    static SessionCode make_lan(std::string_view host, uint16_t port, std::string_view pin);
    static SessionCode make_server(std::string_view room_code,
                                   std::string_view server_origin = "wss://sessions.prisma.app");
    static SessionCode parse(std::string_view input,
                             std::string_view default_server_origin = "wss://sessions.prisma.app");
};

std::string generate_room_pin();

std::vector<uint8_t> encode_hello(const HelloMessage& msg);
bool decode_hello(const uint8_t* data, size_t size, HelloMessage& out);

std::vector<uint8_t> encode_welcome(const WelcomeMessage& msg);
bool decode_welcome(const uint8_t* data, size_t size, WelcomeMessage& out);

std::vector<uint8_t> encode_reject(std::string_view reason);
bool decode_reject(const uint8_t* data, size_t size, std::string& out_reason);

std::vector<uint8_t> encode_peer_joined(const PeerInfo& peer);
bool decode_peer_joined(const uint8_t* data, size_t size, PeerInfo& out);

std::vector<uint8_t> encode_peer_left(uint32_t peer_id);
bool decode_peer_left(const uint8_t* data, size_t size, uint32_t& out_peer_id);

std::vector<uint8_t> encode_cursor_update(const CursorUpdateMessage& msg);
bool decode_cursor_update(const uint8_t* data, size_t size, CursorUpdateMessage& out);

std::vector<uint8_t> encode_op_proposal(const OpProposalMessage& msg);
bool decode_op_proposal(const uint8_t* data, size_t size, OpProposalMessage& out);

std::vector<uint8_t> encode_op_commit(const OpCommitMessage& msg);
bool decode_op_commit(const uint8_t* data, size_t size, OpCommitMessage& out);

std::vector<uint8_t> encode_ping_pong(MessageType kind, uint64_t timestamp_us);
bool decode_ping_pong(const uint8_t* data, size_t size, uint64_t& out_timestamp_us);

std::vector<uint8_t> encode_brush_request(const BrushRequestMessage& msg);
bool decode_brush_request(const uint8_t* data, size_t size, BrushRequestMessage& out);

std::vector<uint8_t> encode_brush_response(const BrushResponseMessage& msg);
bool decode_brush_response(const uint8_t* data, size_t size, BrushResponseMessage& out);

std::vector<uint8_t> encode_brush_status(const BrushStatusMessage& msg);
bool decode_brush_status(const uint8_t* data, size_t size, BrushStatusMessage& out);

bool peek_message_type(const uint8_t* data, size_t size, MessageType& out_type, uint16_t* out_version = nullptr);

} // namespace prisma::net

#endif // PRISMA_NET_NETWORK_PROTOCOL_H
