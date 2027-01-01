#include "net/network_protocol.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <random>

namespace prisma::net {

namespace {

constexpr size_t kFrameHeaderSize = 8u;

class ByteWriter {
public:
    explicit ByteWriter(MessageType type) {
        buf_.reserve(128);
        u32(kProtocolMagic);
        u16(kProtocolVersion);
        u8(static_cast<uint8_t>(type));
        u8(0u);
    }

    void u8(uint8_t v) { buf_.push_back(v); }
    void b(bool v) { u8(v ? 1u : 0u); }
    void u16(uint16_t v) {
        buf_.push_back(static_cast<uint8_t>(v & 0xFFu));
        buf_.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    }
    void u32(uint32_t v) {
        for (int i = 0; i < 4; ++i) buf_.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    }
    void i32(int32_t v) { u32(static_cast<uint32_t>(v)); }
    void u64(uint64_t v) {
        for (int i = 0; i < 8; ++i) buf_.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    }
    void f32(float v) {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        u32(bits);
    }
    void str(std::string_view s) {
        const uint32_t len = static_cast<uint32_t>(std::min<size_t>(s.size(), 65536u));
        u32(len);
        buf_.insert(buf_.end(), s.data(), s.data() + len);
    }
    void bytes(const std::vector<uint8_t>& v) {
        u32(static_cast<uint32_t>(v.size()));
        buf_.insert(buf_.end(), v.begin(), v.end());
    }

    std::vector<uint8_t> take() { return std::move(buf_); }

private:
    std::vector<uint8_t> buf_;
};

class ByteReader {
public:
    ByteReader(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    bool check_header(MessageType expected) {
        MessageType got{};
        uint16_t ver = 0;
        if (!peek_message_type(data_, size_, got, &ver)) return false;
        if (got != expected) return false;
        pos_ = kFrameHeaderSize;
        return true;
    }

    bool u8(uint8_t& out) {
        if (pos_ + 1u > size_) return false;
        out = data_[pos_++];
        return true;
    }
    bool b(bool& out) {
        uint8_t v = 0;
        if (!u8(v)) return false;
        out = (v != 0u);
        return true;
    }
    bool u16(uint16_t& out) {
        if (pos_ + 2u > size_) return false;
        out = static_cast<uint16_t>(data_[pos_]) |
              (static_cast<uint16_t>(data_[pos_ + 1u]) << 8);
        pos_ += 2u;
        return true;
    }
    bool u32(uint32_t& out) {
        if (pos_ + 4u > size_) return false;
        out = static_cast<uint32_t>(data_[pos_]) |
              (static_cast<uint32_t>(data_[pos_ + 1u]) << 8) |
              (static_cast<uint32_t>(data_[pos_ + 2u]) << 16) |
              (static_cast<uint32_t>(data_[pos_ + 3u]) << 24);
        pos_ += 4u;
        return true;
    }
    bool i32(int32_t& out) {
        uint32_t v = 0;
        if (!u32(v)) return false;
        out = static_cast<int32_t>(v);
        return true;
    }
    bool u64(uint64_t& out) {
        if (pos_ + 8u > size_) return false;
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= (static_cast<uint64_t>(data_[pos_ + static_cast<size_t>(i)]) << (i * 8));
        }
        pos_ += 8u;
        out = v;
        return true;
    }
    bool f32(float& out) {
        uint32_t bits = 0;
        if (!u32(bits)) return false;
        std::memcpy(&out, &bits, sizeof(out));
        return true;
    }
    bool str(std::string& out, uint32_t max_len = 65536u) {
        uint32_t len = 0;
        if (!u32(len) || len > max_len || pos_ + len > size_) return false;
        out.assign(reinterpret_cast<const char*>(data_ + pos_), len);
        pos_ += len;
        return true;
    }
    bool bytes(std::vector<uint8_t>& out, uint32_t max_len = 128u * 1024u * 1024u) {
        uint32_t len = 0;
        if (!u32(len) || len > max_len || pos_ + len > size_) return false;
        out.assign(data_ + pos_, data_ + pos_ + len);
        pos_ += len;
        return true;
    }

private:
    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
    size_t pos_ = 0;
};

void write_peer_info(ByteWriter& w, const PeerInfo& p) {
    w.u32(p.peer_id);
    w.u32(p.accent_rgb);
    w.b(p.is_host);
    w.str(p.display_name);
}

bool read_peer_info(ByteReader& r, PeerInfo& p) {
    return r.u32(p.peer_id) && r.u32(p.accent_rgb) && r.b(p.is_host) && r.str(p.display_name, 128u);
}

void write_op(ByteWriter& w, const SessionOp& op) {
    w.u8(static_cast<uint8_t>(op.kind));
    if (op.kind == OperationKind::Stroke) {
        const auto& s = op.stroke;
        w.u64(s.layer_id);
        w.u32(s.color_rgba8);
        w.b(s.erase);
        w.u8(static_cast<uint8_t>(s.blend_mode));
        w.f32(s.size_px);
        w.f32(s.hardness);
        w.f32(s.opacity);
        w.f32(s.flow);
        w.f32(s.spacing);
        w.i32(s.antialias);
        w.i32(s.stabilizer);
        w.i32(s.taper);
        w.b(s.pressure_size);
        w.f32(s.pressure_size_min);
        w.b(s.pressure_opacity);
        w.f32(s.pressure_opacity_min);
        w.str(s.tip_id);
        w.str(s.texture_id);
        w.f32(s.texture_depth);
        w.u32(static_cast<uint32_t>(s.samples.size()));
        for (const auto& pt : s.samples) {
            w.f32(pt.x);
            w.f32(pt.y);
            w.f32(pt.pressure);
            w.f32(pt.time_ms);
        }
    } else if (op.kind == OperationKind::Fill) {
        const auto& f = op.fill;
        w.u64(f.layer_id);
        w.i32(f.x);
        w.i32(f.y);
        w.u32(f.color_rgba8);
        w.i32(f.tolerance);
        w.i32(f.antialias);
    } else {
        const auto& l = op.layer;
        w.u64(l.layer_id);
        w.u64(l.parent_id);
        w.b(l.flag);
        w.f32(l.value);
        w.u8(static_cast<uint8_t>(l.blend));
        w.str(l.name);
    }
}

bool read_op(ByteReader& r, SessionOp& op) {
    uint8_t kind_u8 = 0;
    if (!r.u8(kind_u8)) return false;
    op.kind = static_cast<OperationKind>(kind_u8);
    if (op.kind == OperationKind::Stroke) {
        auto& s = op.stroke;
        uint8_t bm = 0;
        uint32_t count = 0;
        if (!(r.u64(s.layer_id) && r.u32(s.color_rgba8) && r.b(s.erase) && r.u8(bm) &&
              r.f32(s.size_px) && r.f32(s.hardness) && r.f32(s.opacity) && r.f32(s.flow) &&
              r.f32(s.spacing) && r.i32(s.antialias) && r.i32(s.stabilizer) && r.i32(s.taper) &&
              r.b(s.pressure_size) && r.f32(s.pressure_size_min) &&
              r.b(s.pressure_opacity) && r.f32(s.pressure_opacity_min) &&
              r.str(s.tip_id, 128u) && r.str(s.texture_id, 128u) && r.f32(s.texture_depth) &&
              r.u32(count))) {
            return false;
        }
        if (count > 200000u) return false;
        s.blend_mode = static_cast<prisma::BlendMode>(bm);
        s.samples.resize(count);
        for (uint32_t i = 0; i < count; ++i) {
            if (!(r.f32(s.samples[i].x) && r.f32(s.samples[i].y) &&
                  r.f32(s.samples[i].pressure) && r.f32(s.samples[i].time_ms))) {
                return false;
            }
        }
        return true;
    }
    if (op.kind == OperationKind::Fill) {
        auto& f = op.fill;
        return r.u64(f.layer_id) && r.i32(f.x) && r.i32(f.y) &&
               r.u32(f.color_rgba8) && r.i32(f.tolerance) && r.i32(f.antialias);
    }
    auto& l = op.layer;
    uint8_t bm = 0;
    if (!(r.u64(l.layer_id) && r.u64(l.parent_id) && r.b(l.flag) &&
          r.f32(l.value) && r.u8(bm) && r.str(l.name, 256u))) {
        return false;
    }
    l.blend = static_cast<prisma::BlendMode>(bm);
    return true;
}

std::string trim_copy(std::string_view sv) {
    size_t a = 0;
    size_t b = sv.size();
    while (a < b && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

std::string to_upper_ascii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

std::string extract_cf_slug(std::string_view raw) {
    std::string s = trim_copy(raw);
    if (s.rfind("https://", 0) == 0) s = s.substr(8);
    else if (s.rfind("http://", 0) == 0) s = s.substr(7);
    else if (s.rfind("wss://", 0) == 0) s = s.substr(6);
    else if (s.rfind("ws://", 0) == 0) s = s.substr(5);
    const size_t slash = s.find('/');
    if (slash != std::string::npos) s = s.substr(0, slash);
    constexpr std::string_view kSuffix = ".trycloudflare.com";
    if (s.size() > kSuffix.size() && s.compare(s.size() - kSuffix.size(), kSuffix.size(), kSuffix) == 0) {
        s = s.substr(0, s.size() - kSuffix.size());
    }
    return s;
}

} // namespace

std::string generate_room_pin() {
    static constexpr char kAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    std::random_device rd;
    std::mt19937 rng(rd());
    std::uniform_int_distribution<size_t> dist(0, sizeof(kAlphabet) - 2u);
    std::string pin;
    pin.reserve(4);
    for (int i = 0; i < 4; ++i) pin.push_back(kAlphabet[dist(rng)]);
    return pin;
}

SessionCode SessionCode::make_cloudflare(std::string_view tunnel_https_or_slug, std::string_view pin) {
    SessionCode sc{};
    const std::string slug = extract_cf_slug(tunnel_https_or_slug);
    if (slug.empty()) return sc;
    const std::string clean_pin = to_upper_ascii(trim_copy(pin));
    sc.kind = Kind::CloudflareTunnel;
    sc.ws_url = "wss://" + slug + ".trycloudflare.com";
    sc.room_pin = clean_pin;
    sc.code = "CF-" + slug + (clean_pin.empty() ? "" : ("-" + clean_pin));
    return sc;
}

SessionCode SessionCode::make_lan(std::string_view host, uint16_t port, std::string_view pin) {
    SessionCode sc{};
    const std::string h = trim_copy(host);
    if (h.empty() || port == 0) return sc;
    const std::string clean_pin = to_upper_ascii(trim_copy(pin));
    sc.kind = Kind::DirectLan;
    sc.ws_url = "ws://" + h + ":" + std::to_string(port);
    sc.room_pin = clean_pin;
    sc.code = "LAN-" + h + ":" + std::to_string(port) + (clean_pin.empty() ? "" : ("-" + clean_pin));
    return sc;
}

SessionCode SessionCode::make_server(std::string_view room_code, std::string_view server_origin) {
    SessionCode sc{};
    const std::string rc = to_upper_ascii(trim_copy(room_code));
    std::string origin = trim_copy(server_origin);
    while (!origin.empty() && origin.back() == '/') origin.pop_back();
    if (rc.empty() || origin.empty()) return sc;
    sc.kind = Kind::HostedServer;
    sc.ws_url = origin + "/room/" + rc;
    sc.room_pin = rc;
    sc.code = "PRISMA-" + rc;
    return sc;
}

SessionCode SessionCode::parse(std::string_view input, std::string_view default_server_origin) {
    SessionCode sc{};
    std::string s = trim_copy(input);
    if (s.empty()) return sc;

    const std::string upper = to_upper_ascii(s);
    if (upper.rfind("CF-", 0) == 0) {
        const std::string rest = s.substr(3);
        const size_t last_dash = rest.rfind('-');
        if (last_dash != std::string::npos && last_dash > 0 && rest.size() - last_dash - 1 == 4) {
            return make_cloudflare(rest.substr(0, last_dash), rest.substr(last_dash + 1));
        }
        return make_cloudflare(rest, "");
    }
    if (upper.rfind("LAN-", 0) == 0) {
        std::string rest = s.substr(4);
        std::string pin;
        const size_t dash = rest.rfind('-');
        if (dash != std::string::npos && dash > 0 && rest.find(':', dash) == std::string::npos) {
            pin = rest.substr(dash + 1);
            rest = rest.substr(0, dash);
        }
        const size_t colon = rest.rfind(':');
        if (colon == std::string::npos) return sc;
        const std::string host = rest.substr(0, colon);
        const long port_l = std::strtol(rest.substr(colon + 1).c_str(), nullptr, 10);
        if (port_l <= 0 || port_l > 65535) return sc;
        return make_lan(host, static_cast<uint16_t>(port_l), pin);
    }
    if (upper.rfind("PRISMA-", 0) == 0) {
        return make_server(s.substr(7), default_server_origin);
    }
    if (s.rfind("ws://", 0) == 0 || s.rfind("wss://", 0) == 0 ||
        s.rfind("http://", 0) == 0 || s.rfind("https://", 0) == 0) {
        std::string pin;
        const size_t hash = s.find('#');
        if (hash != std::string::npos) {
            pin = to_upper_ascii(trim_copy(s.substr(hash + 1)));
            s = s.substr(0, hash);
        }
        if (s.rfind("https://", 0) == 0) s = "wss://" + s.substr(8);
        else if (s.rfind("http://", 0) == 0) s = "ws://" + s.substr(7);
        sc.kind = Kind::RawUrl;
        sc.ws_url = s;
        sc.room_pin = pin;
        sc.code = pin.empty() ? s : (s + "#" + pin);
        return sc;
    }
    return sc;
}

bool peek_message_type(const uint8_t* data, size_t size, MessageType& out_type, uint16_t* out_version) {
    if (!data || size < kFrameHeaderSize) return false;
    const uint32_t magic = static_cast<uint32_t>(data[0]) |
                           (static_cast<uint32_t>(data[1]) << 8) |
                           (static_cast<uint32_t>(data[2]) << 16) |
                           (static_cast<uint32_t>(data[3]) << 24);
    if (magic != kProtocolMagic) return false;
    const uint16_t ver = static_cast<uint16_t>(data[4]) |
                         (static_cast<uint16_t>(data[5]) << 8);
    if (out_version) *out_version = ver;
    out_type = static_cast<MessageType>(data[6]);
    return true;
}

std::vector<uint8_t> encode_hello(const HelloMessage& msg) {
    ByteWriter w(MessageType::Hello);
    w.u16(msg.version);
    w.str(msg.room_pin);
    w.str(msg.display_name);
    w.u32(msg.accent_rgb);
    return w.take();
}

bool decode_hello(const uint8_t* data, size_t size, HelloMessage& out) {
    ByteReader r(data, size);
    if (!r.check_header(MessageType::Hello)) return false;
    return r.u16(out.version) && r.str(out.room_pin, 64u) &&
           r.str(out.display_name, 128u) && r.u32(out.accent_rgb);
}

std::vector<uint8_t> encode_welcome(const WelcomeMessage& msg) {
    ByteWriter w(MessageType::Welcome);
    w.u32(msg.assigned_peer_id);
    w.u8(static_cast<uint8_t>(msg.authority_mode));
    w.u64(msg.current_seq);
    w.str(msg.session_name);
    w.u32(static_cast<uint32_t>(msg.peers.size()));
    for (const auto& p : msg.peers) write_peer_info(w, p);
    w.bytes(msg.document_prisma_bytes);
    return w.take();
}

bool decode_welcome(const uint8_t* data, size_t size, WelcomeMessage& out) {
    ByteReader r(data, size);
    if (!r.check_header(MessageType::Welcome)) return false;
    uint8_t mode_u8 = 0;
    uint32_t peer_count = 0;
    if (!(r.u32(out.assigned_peer_id) && r.u8(mode_u8) && r.u64(out.current_seq) &&
          r.str(out.session_name, 128u) && r.u32(peer_count))) {
        return false;
    }
    if (peer_count > 256u) return false;
    out.authority_mode = static_cast<AuthorityMode>(mode_u8);
    out.peers.resize(peer_count);
    for (uint32_t i = 0; i < peer_count; ++i) {
        if (!read_peer_info(r, out.peers[i])) return false;
    }
    return r.bytes(out.document_prisma_bytes);
}

std::vector<uint8_t> encode_reject(std::string_view reason) {
    ByteWriter w(MessageType::Reject);
    w.str(reason);
    return w.take();
}

bool decode_reject(const uint8_t* data, size_t size, std::string& out_reason) {
    ByteReader r(data, size);
    return r.check_header(MessageType::Reject) && r.str(out_reason, 512u);
}

std::vector<uint8_t> encode_peer_joined(const PeerInfo& peer) {
    ByteWriter w(MessageType::PeerJoined);
    write_peer_info(w, peer);
    return w.take();
}

bool decode_peer_joined(const uint8_t* data, size_t size, PeerInfo& out) {
    ByteReader r(data, size);
    return r.check_header(MessageType::PeerJoined) && read_peer_info(r, out);
}

std::vector<uint8_t> encode_peer_left(uint32_t peer_id) {
    ByteWriter w(MessageType::PeerLeft);
    w.u32(peer_id);
    return w.take();
}

bool decode_peer_left(const uint8_t* data, size_t size, uint32_t& out_peer_id) {
    ByteReader r(data, size);
    return r.check_header(MessageType::PeerLeft) && r.u32(out_peer_id);
}

std::vector<uint8_t> encode_cursor_update(const CursorUpdateMessage& msg) {
    ByteWriter w(MessageType::CursorUpdate);
    w.u32(msg.peer_id);
    w.b(msg.visible);
    w.b(msg.painting);
    w.f32(msg.doc_x);
    w.f32(msg.doc_y);
    w.f32(msg.radius_px);
    return w.take();
}

bool decode_cursor_update(const uint8_t* data, size_t size, CursorUpdateMessage& out) {
    ByteReader r(data, size);
    return r.check_header(MessageType::CursorUpdate) &&
           r.u32(out.peer_id) && r.b(out.visible) && r.b(out.painting) &&
           r.f32(out.doc_x) && r.f32(out.doc_y) && r.f32(out.radius_px);
}

std::vector<uint8_t> encode_op_proposal(const OpProposalMessage& msg) {
    ByteWriter w(MessageType::OpProposal);
    w.u64(msg.client_op_id);
    write_op(w, msg.op);
    return w.take();
}

bool decode_op_proposal(const uint8_t* data, size_t size, OpProposalMessage& out) {
    ByteReader r(data, size);
    return r.check_header(MessageType::OpProposal) &&
           r.u64(out.client_op_id) && read_op(r, out.op);
}

std::vector<uint8_t> encode_op_commit(const OpCommitMessage& msg) {
    ByteWriter w(MessageType::OpCommit);
    w.u64(msg.seq);
    w.u32(msg.author_peer_id);
    w.u64(msg.client_op_id);
    write_op(w, msg.op);
    return w.take();
}

bool decode_op_commit(const uint8_t* data, size_t size, OpCommitMessage& out) {
    ByteReader r(data, size);
    return r.check_header(MessageType::OpCommit) &&
           r.u64(out.seq) && r.u32(out.author_peer_id) &&
           r.u64(out.client_op_id) && read_op(r, out.op);
}

std::vector<uint8_t> encode_ping_pong(MessageType kind, uint64_t timestamp_us) {
    ByteWriter w(kind);
    w.u64(timestamp_us);
    return w.take();
}

bool decode_ping_pong(const uint8_t* data, size_t size, uint64_t& out_timestamp_us) {
    MessageType got{};
    if (!peek_message_type(data, size, got)) return false;
    if (got != MessageType::Ping && got != MessageType::Pong) return false;
    ByteReader r(data, size);
    if (!r.check_header(got)) return false;
    return r.u64(out_timestamp_us);
}

std::vector<uint8_t> encode_brush_request(const BrushRequestMessage& msg) {
    ByteWriter w(MessageType::BrushRequest);
    w.u64(msg.request_id);
    w.u32(msg.from_peer_id);
    w.u32(msg.target_peer_id);
    w.u8(static_cast<uint8_t>(msg.mode));
    return w.take();
}

bool decode_brush_request(const uint8_t* data, size_t size, BrushRequestMessage& out) {
    ByteReader r(data, size);
    uint8_t mode_u8 = 0;
    if (!(r.check_header(MessageType::BrushRequest) &&
          r.u64(out.request_id) && r.u32(out.from_peer_id) &&
          r.u32(out.target_peer_id) && r.u8(mode_u8))) {
        return false;
    }
    out.mode = (mode_u8 == static_cast<uint8_t>(BrushShareMode::Copy))
                   ? BrushShareMode::Copy
                   : BrushShareMode::Borrow;
    return true;
}

std::vector<uint8_t> encode_brush_response(const BrushResponseMessage& msg) {
    ByteWriter w(MessageType::BrushResponse);
    w.u64(msg.request_id);
    w.u32(msg.from_peer_id);
    w.u32(msg.target_peer_id);
    w.u8(static_cast<uint8_t>(msg.mode));
    w.b(msg.accepted);
    w.str(msg.brush_name);
    w.str(msg.reason);
    w.bytes(msg.ptl_bytes);
    return w.take();
}

bool decode_brush_response(const uint8_t* data, size_t size, BrushResponseMessage& out) {
    constexpr uint32_t kMaxBrushPtlBytes = 16u * 1024u * 1024u;
    ByteReader r(data, size);
    uint8_t mode_u8 = 0;
    if (!(r.check_header(MessageType::BrushResponse) &&
          r.u64(out.request_id) && r.u32(out.from_peer_id) &&
          r.u32(out.target_peer_id) && r.u8(mode_u8) && r.b(out.accepted) &&
          r.str(out.brush_name, 256u) && r.str(out.reason, 512u) &&
          r.bytes(out.ptl_bytes, kMaxBrushPtlBytes))) {
        return false;
    }
    out.mode = (mode_u8 == static_cast<uint8_t>(BrushShareMode::Copy))
                   ? BrushShareMode::Copy
                   : BrushShareMode::Borrow;
    return true;
}

std::vector<uint8_t> encode_brush_status(const BrushStatusMessage& msg) {
    ByteWriter w(MessageType::BrushStatus);
    w.u32(msg.peer_id);
    w.str(msg.brush_name);
    w.b(msg.allow_borrow);
    w.b(msg.allow_copy);
    return w.take();
}

bool decode_brush_status(const uint8_t* data, size_t size, BrushStatusMessage& out) {
    ByteReader r(data, size);
    return r.check_header(MessageType::BrushStatus) &&
           r.u32(out.peer_id) && r.str(out.brush_name, 256u) &&
           r.b(out.allow_borrow) && r.b(out.allow_copy);
}

} // namespace prisma::net
