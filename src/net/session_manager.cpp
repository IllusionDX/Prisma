#include "net/session_manager.h"

#include "paint/documentfile.h"
#include "paint/fill.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace prisma::net {

namespace {

std::atomic<uint64_t> g_temp_snapshot_seq{1};

std::filesystem::path make_temp_snapshot_path() {
    const uint64_t seq = g_temp_snapshot_seq.fetch_add(1, std::memory_order_relaxed);
    return std::filesystem::temp_directory_path() /
           ("prisma_net_snap_" + std::to_string(seq) + ".prisma");
}

} // namespace

SessionManager::SessionManager() {
    replay_painter_.setRasterBackend(prisma::RasterBackendKind::Avx2);
}

SessionManager::~SessionManager() {
    stop();
}

bool SessionManager::start_host(const HostOptions& opts, std::string& out_error) {
    stop();
    last_error_.clear();

    server_ = create_websocket_server_transport();
    if (!server_->start(opts.bind_host, opts.port, out_error)) {
        last_error_ = out_error;
        server_.reset();
        return false;
    }

    authority_mode_ = opts.authority_mode;
    role_ = (opts.authority_mode == AuthorityMode::DedicatedServer)
                ? SessionRole::DedicatedServer
                : SessionRole::HostP2P;
    session_name_ = opts.session_name.empty() ? "Prisma Session" : opts.session_name;
    room_pin_ = opts.room_pin.empty() ? generate_room_pin() : opts.room_pin;
    local_display_name_ = opts.display_name.empty() ? "Host" : opts.display_name;
    local_accent_rgb_ = opts.accent_rgb;
    lan_ipv4_ = detect_local_ipv4();
    current_seq_ = 0;
    next_peer_id_ = 2;
    client_welcomed_ = false;
    peers_.clear();
    conn_to_peer_.clear();
    peer_to_conn_.clear();

    if (role_ == SessionRole::HostP2P) {
        local_peer_id_ = 1;
        PeerInfo host_peer{};
        host_peer.peer_id = 1;
        host_peer.accent_rgb = local_accent_rgb_;
        host_peer.is_host = true;
        host_peer.display_name = local_display_name_;
        peers_.push_back(std::move(host_peer));
    } else {
        local_peer_id_ = 0;
    }

    if (opts.enable_cloudflare_tunnel) {
        tunnel_.start(server_->bound_port());
    }
    return true;
}

bool SessionManager::join_session(const JoinOptions& opts, std::string& out_error) {
    stop();
    last_error_.clear();

    const SessionCode parsed = SessionCode::parse(opts.join_code_or_url, opts.default_server_origin);
    if (!parsed.valid()) {
        out_error = "Invalid session code or WebSocket URL";
        last_error_ = out_error;
        return false;
    }

    client_ = create_websocket_client_transport();
    if (!client_->connect(parsed.ws_url, out_error)) {
        last_error_ = out_error;
        client_.reset();
        return false;
    }

    role_ = SessionRole::Client;
    room_pin_ = parsed.room_pin;
    local_display_name_ = opts.display_name.empty() ? "Artist" : opts.display_name;
    local_accent_rgb_ = opts.accent_rgb;
    local_peer_id_ = 0;
    current_seq_ = 0;
    next_client_op_id_ = 1;
    client_welcomed_ = false;
    peers_.clear();

    HelloMessage hello{};
    hello.version = kProtocolVersion;
    hello.room_pin = room_pin_;
    hello.display_name = local_display_name_;
    hello.accent_rgb = local_accent_rgb_;
    client_->send(encode_hello(hello));
    return true;
}

void SessionManager::stop() {
    tunnel_.stop();
    if (server_) {
        server_->stop();
        server_.reset();
    }
    if (client_) {
        client_->disconnect();
        client_.reset();
    }
    role_ = SessionRole::Offline;
    local_peer_id_ = 0;
    client_welcomed_ = false;
    peers_.clear();
    conn_to_peer_.clear();
    peer_to_conn_.clear();
}

std::string SessionManager::lan_code() const {
    if (!server_ || !server_->is_running()) return {};
    return SessionCode::make_lan(lan_ipv4_.empty() ? "127.0.0.1" : lan_ipv4_,
                                 server_->bound_port(), room_pin_).code;
}

std::string SessionManager::shareable_code() const {
    if (!server_ || !server_->is_running()) return {};
    if (tunnel_.state() == TunnelState::Ready) {
        const std::string pub = tunnel_.public_url();
        if (!pub.empty()) {
            return SessionCode::make_cloudflare(pub, room_pin_).code;
        }
    }
    return lan_code();
}

void SessionManager::submit_local_op(const SessionOp& op) {
    if (role_ == SessionRole::HostP2P && server_) {
        OpCommitMessage commit{};
        commit.seq = ++current_seq_;
        commit.author_peer_id = local_peer_id_;
        commit.client_op_id = next_client_op_id_++;
        commit.op = op;
        broadcast_to_all_clients(encode_op_commit(commit));
    } else if (role_ == SessionRole::Client && client_ && client_welcomed_) {
        OpProposalMessage prop{};
        prop.client_op_id = next_client_op_id_++;
        prop.op = op;
        client_->send(encode_op_proposal(prop));
    }
}

void SessionManager::send_cursor_update(bool visible, bool painting, float doc_x, float doc_y, float radius_px) {
    if (!is_active()) return;
    if (role_ == SessionRole::Client && !client_welcomed_) return;

    const auto now = std::chrono::steady_clock::now();
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_cursor_sent_).count();
    if (visible && elapsed_ms < 30) return; // ~33 Hz cap to keep presence lightweight
    last_cursor_sent_ = now;

    CursorUpdateMessage msg{};
    msg.peer_id = local_peer_id_;
    msg.visible = visible;
    msg.painting = painting;
    msg.doc_x = doc_x;
    msg.doc_y = doc_y;
    msg.radius_px = radius_px;
    auto frame = encode_cursor_update(msg);

    if (role_ == SessionRole::HostP2P && server_) {
        broadcast_to_all_clients(frame);
    } else if (role_ == SessionRole::Client && client_) {
        client_->send(std::move(frame));
    }
}

void SessionManager::send_brush_status(std::string_view brush_name, bool allow_borrow, bool allow_copy) {
    if (!is_active()) return;
    if (role_ == SessionRole::Client && !client_welcomed_) return;

    BrushStatusMessage msg{};
    msg.peer_id = local_peer_id_;
    msg.brush_name = std::string(brush_name);
    msg.allow_borrow = allow_borrow;
    msg.allow_copy = allow_copy;
    if (PeerInfo* self = find_peer_mut(local_peer_id_)) {
        self->active_brush_name = msg.brush_name;
        self->allow_brush_borrow = allow_borrow;
        self->allow_brush_copy = allow_copy;
    }

    auto frame = encode_brush_status(msg);
    if (role_ == SessionRole::HostP2P && server_) {
        broadcast_to_all_clients(frame);
    } else if (role_ == SessionRole::Client && client_) {
        client_->send(std::move(frame));
    }
}

uint64_t SessionManager::request_peer_brush(uint32_t target_peer_id, BrushShareMode mode) {
    if (!is_active() || target_peer_id == 0 || target_peer_id == local_peer_id_) return 0;
    if (role_ == SessionRole::Client && !client_welcomed_) return 0;
    if (role_ == SessionRole::DedicatedServer) return 0;

    BrushRequestMessage req{};
    req.request_id = next_brush_req_id_++;
    req.from_peer_id = local_peer_id_;
    req.target_peer_id = target_peer_id;
    req.mode = mode;

    if (role_ == SessionRole::HostP2P && server_) {
        auto it = peer_to_conn_.find(target_peer_id);
        if (it == peer_to_conn_.end()) return 0;
        server_->send(it->second, encode_brush_request(req));
        return req.request_id;
    }
    if (role_ == SessionRole::Client && client_) {
        client_->send(encode_brush_request(req));
        return req.request_id;
    }
    return 0;
}

void SessionManager::send_brush_response(const BrushResponseMessage& resp) {
    if (!is_active()) return;
    if (role_ == SessionRole::Client && !client_welcomed_) return;

    BrushResponseMessage out_msg = resp;
    out_msg.from_peer_id = local_peer_id_;

    if (role_ == SessionRole::HostP2P && server_) {
        auto it = peer_to_conn_.find(out_msg.target_peer_id);
        if (it == peer_to_conn_.end()) return;
        server_->send(it->second, encode_brush_response(out_msg));
    } else if (role_ == SessionRole::Client && client_) {
        client_->send(encode_brush_response(out_msg));
    }
}

SessionPollResult SessionManager::poll(prisma::Document& doc) {
    SessionPollResult res{};
    if (is_authority()) {
        poll_authority(doc, res);
    } else if (role_ == SessionRole::Client) {
        poll_client(doc, res);
    }
    return res;
}

PeerInfo* SessionManager::find_peer_mut(uint32_t peer_id) {
    for (auto& p : peers_) {
        if (p.peer_id == peer_id) return &p;
    }
    return nullptr;
}

void SessionManager::broadcast_to_all_clients(const std::vector<uint8_t>& frame, ConnectionId exclude_conn) {
    if (!server_) return;
    for (const auto& [cid, pid] : conn_to_peer_) {
        (void)pid;
        if (cid == exclude_conn) continue;
        server_->send(cid, frame);
    }
}

std::vector<uint8_t> SessionManager::snapshot_document_bytes(const prisma::Document& doc) const {
    const auto tmp = make_temp_snapshot_path();
    std::string err;
    std::vector<uint8_t> out;
    if (prisma::saveDocumentFile(doc, tmp.string(), err)) {
        std::ifstream ifs(tmp, std::ios::binary | std::ios::ate);
        if (ifs) {
            const auto sz = ifs.tellg();
            if (sz > 0) {
                ifs.seekg(0, std::ios::beg);
                out.resize(static_cast<size_t>(sz));
                ifs.read(reinterpret_cast<char*>(out.data()), sz);
            }
        }
    }
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    return out;
}

bool SessionManager::restore_document_bytes(prisma::Document& doc, const std::vector<uint8_t>& bytes) const {
    if (bytes.empty()) return false;
    const auto tmp = make_temp_snapshot_path();
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    std::string err;
    const bool ok = prisma::loadDocumentFile(doc, tmp.string(), err);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    return ok;
}

void SessionManager::poll_authority(prisma::Document& doc, SessionPollResult& out) {
    if (!server_) return;
    std::vector<ServerTransportEvent> events;
    server_->drain_events(events);

    for (const auto& ev : events) {
        if (ev.kind == ServerTransportEvent::Kind::Disconnected) {
            auto it = conn_to_peer_.find(ev.conn_id);
            if (it != conn_to_peer_.end()) {
                const uint32_t pid = it->second;
                conn_to_peer_.erase(it);
                peer_to_conn_.erase(pid);
                std::string left_name = "Peer";
                peers_.erase(std::remove_if(peers_.begin(), peers_.end(), [&](const PeerInfo& p) {
                    if (p.peer_id == pid) { left_name = p.display_name; return true; }
                    return false;
                }), peers_.end());
                broadcast_to_all_clients(encode_peer_left(pid));
                out.peers_changed = true;
                out.status_notice = left_name + " left the session";
            }
            continue;
        }
        if (ev.kind != ServerTransportEvent::Kind::Message) continue;

        MessageType mtype{};
        uint16_t mver = 0;
        if (!peek_message_type(ev.payload.data(), ev.payload.size(), mtype, &mver)) continue;

        if (mtype == MessageType::Hello) {
            HelloMessage hello{};
            if (!decode_hello(ev.payload.data(), ev.payload.size(), hello)) {
                server_->send(ev.conn_id, encode_reject("Malformed Hello message"));
                server_->close_connection(ev.conn_id);
                continue;
            }
            if (hello.version != kProtocolVersion) {
                server_->send(ev.conn_id, encode_reject("Protocol version mismatch"));
                server_->close_connection(ev.conn_id);
                continue;
            }
            if (!room_pin_.empty() && hello.room_pin != room_pin_) {
                server_->send(ev.conn_id, encode_reject("Invalid room PIN"));
                server_->close_connection(ev.conn_id);
                continue;
            }

            const uint32_t pid = next_peer_id_++;
            PeerInfo peer{};
            peer.peer_id = pid;
            peer.accent_rgb = hello.accent_rgb;
            peer.is_host = false;
            peer.display_name = hello.display_name.empty() ? ("Artist " + std::to_string(pid)) : hello.display_name;

            conn_to_peer_[ev.conn_id] = pid;
            peer_to_conn_[pid] = ev.conn_id;
            peers_.push_back(peer);

            WelcomeMessage welcome{};
            welcome.assigned_peer_id = pid;
            welcome.authority_mode = authority_mode_;
            welcome.current_seq = current_seq_;
            welcome.session_name = session_name_;
            welcome.peers = peers_;
            welcome.document_prisma_bytes = snapshot_document_bytes(doc);
            server_->send(ev.conn_id, encode_welcome(welcome));

            broadcast_to_all_clients(encode_peer_joined(peer), ev.conn_id);
            // Push existing peers' active brush info to the newcomer.
            for (const auto& existing : peers_) {
                if (existing.peer_id == pid) continue;
                if (existing.active_brush_name.empty() && existing.allow_brush_borrow && existing.allow_brush_copy) {
                    continue;
                }
                BrushStatusMessage bs{};
                bs.peer_id = existing.peer_id;
                bs.brush_name = existing.active_brush_name;
                bs.allow_borrow = existing.allow_brush_borrow;
                bs.allow_copy = existing.allow_brush_copy;
                server_->send(ev.conn_id, encode_brush_status(bs));
            }
            out.peers_changed = true;
            out.status_notice = peer.display_name + " joined the session";
            continue;
        }

        auto peer_it = conn_to_peer_.find(ev.conn_id);
        if (peer_it == conn_to_peer_.end()) continue;
        const uint32_t sender_pid = peer_it->second;

        if (mtype == MessageType::CursorUpdate) {
            CursorUpdateMessage cm{};
            if (decode_cursor_update(ev.payload.data(), ev.payload.size(), cm)) {
                cm.peer_id = sender_pid; // Authority enforces true sender ID
                if (PeerInfo* p = find_peer_mut(sender_pid)) {
                    p->cursor_visible = cm.visible;
                    p->cursor_painting = cm.painting;
                    p->cursor_doc_x = cm.doc_x;
                    p->cursor_doc_y = cm.doc_y;
                    p->cursor_radius_px = cm.radius_px;
                }
                broadcast_to_all_clients(encode_cursor_update(cm), ev.conn_id);
                out.cursors_changed = true;
            }
        } else if (mtype == MessageType::OpProposal) {
            OpProposalMessage prop{};
            if (decode_op_proposal(ev.payload.data(), ev.payload.size(), prop)) {
                if (apply_op_to_document(prop.op, doc, replay_painter_)) {
                    OpCommitMessage commit{};
                    commit.seq = ++current_seq_;
                    commit.author_peer_id = sender_pid;
                    commit.client_op_id = prop.client_op_id;
                    commit.op = std::move(prop.op);
                    broadcast_to_all_clients(encode_op_commit(commit));
                    out.document_mutated = true;
                }
            }
        } else if (mtype == MessageType::Ping) {
            uint64_t ts = 0;
            if (decode_ping_pong(ev.payload.data(), ev.payload.size(), ts)) {
                server_->send(ev.conn_id, encode_ping_pong(MessageType::Pong, ts));
            }
        } else if (mtype == MessageType::BrushStatus) {
            BrushStatusMessage bs{};
            if (decode_brush_status(ev.payload.data(), ev.payload.size(), bs)) {
                bs.peer_id = sender_pid; // Authority enforces true sender ID
                if (PeerInfo* p = find_peer_mut(sender_pid)) {
                    p->active_brush_name = bs.brush_name;
                    p->allow_brush_borrow = bs.allow_borrow;
                    p->allow_brush_copy = bs.allow_copy;
                }
                broadcast_to_all_clients(encode_brush_status(bs), ev.conn_id);
                out.brush_status_changed = true;
            }
        } else if (mtype == MessageType::BrushRequest) {
            BrushRequestMessage req{};
            if (decode_brush_request(ev.payload.data(), ev.payload.size(), req)) {
                req.from_peer_id = sender_pid; // Authority enforces true requester ID
                if (role_ == SessionRole::HostP2P && req.target_peer_id == local_peer_id_) {
                    out.brush_requests.push_back(std::move(req));
                } else {
                    auto tit = peer_to_conn_.find(req.target_peer_id);
                    if (tit != peer_to_conn_.end()) {
                        server_->send(tit->second, encode_brush_request(req));
                    } else {
                        BrushResponseMessage deny{};
                        deny.request_id = req.request_id;
                        deny.from_peer_id = req.target_peer_id;
                        deny.target_peer_id = sender_pid;
                        deny.mode = req.mode;
                        deny.accepted = false;
                        deny.reason = "Peer is no longer connected";
                        server_->send(ev.conn_id, encode_brush_response(deny));
                    }
                }
            }
        } else if (mtype == MessageType::BrushResponse) {
            BrushResponseMessage resp{};
            if (decode_brush_response(ev.payload.data(), ev.payload.size(), resp)) {
                resp.from_peer_id = sender_pid; // Authority enforces true sender ID
                if (role_ == SessionRole::HostP2P && resp.target_peer_id == local_peer_id_) {
                    out.brush_responses.push_back(std::move(resp));
                } else {
                    auto tit = peer_to_conn_.find(resp.target_peer_id);
                    if (tit != peer_to_conn_.end()) {
                        server_->send(tit->second, encode_brush_response(resp));
                    }
                }
            }
        }
    }
}

void SessionManager::poll_client(prisma::Document& doc, SessionPollResult& out) {
    if (!client_) return;
    std::vector<ClientTransportEvent> events;
    client_->drain_events(events);

    for (const auto& ev : events) {
        if (ev.kind == ClientTransportEvent::Kind::Disconnected ||
            ev.kind == ClientTransportEvent::Kind::Error) {
            last_error_ = ev.detail.empty() ? "Disconnected from host" : ev.detail;
            out.disconnected = true;
            out.status_notice = last_error_;
            stop();
            return;
        }
        if (ev.kind != ClientTransportEvent::Kind::Message) continue;

        MessageType mtype{};
        if (!peek_message_type(ev.payload.data(), ev.payload.size(), mtype)) continue;

        if (mtype == MessageType::Reject) {
            std::string reason;
            decode_reject(ev.payload.data(), ev.payload.size(), reason);
            last_error_ = reason.empty() ? "Rejected by host" : reason;
            out.disconnected = true;
            out.status_notice = last_error_;
            stop();
            return;
        }
        if (mtype == MessageType::Welcome) {
            WelcomeMessage w{};
            if (decode_welcome(ev.payload.data(), ev.payload.size(), w)) {
                local_peer_id_ = w.assigned_peer_id;
                authority_mode_ = w.authority_mode;
                current_seq_ = w.current_seq;
                session_name_ = w.session_name;
                peers_ = std::move(w.peers);
                client_welcomed_ = true;
                if (!w.document_prisma_bytes.empty() &&
                    restore_document_bytes(doc, w.document_prisma_bytes)) {
                    out.document_replaced = true;
                    out.document_mutated = true;
                }
                out.peers_changed = true;
                out.status_notice = "Connected to " + session_name_;
            }
        } else if (mtype == MessageType::PeerJoined) {
            PeerInfo p{};
            if (decode_peer_joined(ev.payload.data(), ev.payload.size(), p)) {
                if (!find_peer_mut(p.peer_id)) {
                    peers_.push_back(p);
                }
                out.peers_changed = true;
                out.status_notice = p.display_name + " joined";
            }
        } else if (mtype == MessageType::PeerLeft) {
            uint32_t pid = 0;
            if (decode_peer_left(ev.payload.data(), ev.payload.size(), pid)) {
                peers_.erase(std::remove_if(peers_.begin(), peers_.end(),
                                            [pid](const PeerInfo& p) { return p.peer_id == pid; }),
                             peers_.end());
                out.peers_changed = true;
            }
        } else if (mtype == MessageType::CursorUpdate) {
            CursorUpdateMessage cm{};
            if (decode_cursor_update(ev.payload.data(), ev.payload.size(), cm) &&
                cm.peer_id != local_peer_id_) {
                if (PeerInfo* p = find_peer_mut(cm.peer_id)) {
                    p->cursor_visible = cm.visible;
                    p->cursor_painting = cm.painting;
                    p->cursor_doc_x = cm.doc_x;
                    p->cursor_doc_y = cm.doc_y;
                    p->cursor_radius_px = cm.radius_px;
                    out.cursors_changed = true;
                }
            }
        } else if (mtype == MessageType::OpCommit) {
            OpCommitMessage commit{};
            if (decode_op_commit(ev.payload.data(), ev.payload.size(), commit)) {
                current_seq_ = commit.seq;
                // Local client already applied its own stroke optimistically; apply all other peers' commits.
                if (commit.author_peer_id != local_peer_id_) {
                    if (apply_op_to_document(commit.op, doc, replay_painter_)) {
                        out.document_mutated = true;
                    }
                }
            }
        } else if (mtype == MessageType::BrushStatus) {
            BrushStatusMessage bs{};
            if (decode_brush_status(ev.payload.data(), ev.payload.size(), bs) &&
                bs.peer_id != local_peer_id_) {
                if (PeerInfo* p = find_peer_mut(bs.peer_id)) {
                    p->active_brush_name = bs.brush_name;
                    p->allow_brush_borrow = bs.allow_borrow;
                    p->allow_brush_copy = bs.allow_copy;
                    out.brush_status_changed = true;
                }
            }
        } else if (mtype == MessageType::BrushRequest) {
            BrushRequestMessage req{};
            if (decode_brush_request(ev.payload.data(), ev.payload.size(), req)) {
                out.brush_requests.push_back(std::move(req));
            }
        } else if (mtype == MessageType::BrushResponse) {
            BrushResponseMessage resp{};
            if (decode_brush_response(ev.payload.data(), ev.payload.size(), resp)) {
                out.brush_responses.push_back(std::move(resp));
            }
        }
    }
}

bool SessionManager::apply_op_to_document(const SessionOp& op, prisma::Document& doc, prisma::Painter& painter) {
    if (doc.count() <= 0) return false;

    auto resolve_layer_idx = [&doc](uint64_t layer_id) -> int {
        if (layer_id != 0) {
            const int idx = doc.findLayerById(layer_id);
            if (idx >= 0) return idx;
        }
        return doc.activeIndex();
    };

    if (op.kind == OperationKind::Stroke) {
        const auto& s = op.stroke;
        if (s.samples.empty()) return false;
        const int prev_active = doc.activeIndex();
        const int target_idx = resolve_layer_idx(s.layer_id);
        if (target_idx < 0 || target_idx >= doc.count()) return false;

        doc.setActiveIndex(target_idx);
        painter.brush = prisma::Brush{};
        painter.brush.size = std::clamp(s.size_px, 1.0f, 400.0f);
        painter.brush.hardness = std::clamp(s.hardness, 0.0f, 1.0f);
        painter.brush.opacity = std::clamp(s.opacity, 0.01f, 1.0f);
        painter.brush.flow = std::clamp(s.flow, 0.01f, 1.0f);
        painter.brush.spacing = std::clamp(s.spacing, 0.02f, 2.0f);
        painter.brush.antialias = std::clamp(s.antialias, 0, 3);
        painter.brush.blend = s.blend_mode;
        painter.dynamics.clear();
        if (s.pressure_size) {
            prisma::Curve c{};
            c.setPoints({{0.0f, std::clamp(s.pressure_size_min, 0.0f, 1.0f)}, {1.0f, 1.0f}});
            painter.dynamics.add(prisma::DynParam::Size, prisma::Sensor::Pressure, c);
        }
        if (s.pressure_opacity) {
            prisma::Curve c{};
            c.setPoints({{0.0f, std::clamp(s.pressure_opacity_min, 0.0f, 1.0f)}, {1.0f, 1.0f}});
            painter.dynamics.add(prisma::DynParam::Opacity, prisma::Sensor::Pressure, c);
        }
        painter.stabilizer = std::clamp(s.stabilizer, 0, 15);
        painter.taper = std::clamp(s.taper, 0, 8);

        const auto& p0 = s.samples.front();
        painter.begin(doc, p0.x, p0.y, p0.pressure, s.color_rgba8, s.erase, p0.time_ms);
        painter.beginBatch();
        for (size_t i = 1; i < s.samples.size(); ++i) {
            const auto& pt = s.samples[i];
            painter.move(pt.x, pt.y, pt.pressure, pt.time_ms);
        }
        painter.flushBatch();
        painter.end();

        if (prev_active >= 0 && prev_active < doc.count()) {
            doc.setActiveIndex(prev_active);
        }
        return true;
    }

    if (op.kind == OperationKind::Fill) {
        const auto& f = op.fill;
        const int idx = resolve_layer_idx(f.layer_id);
        if (idx < 0 || idx >= doc.count()) return false;
        doc.ensureHostComposite();
        const float aa = prisma::antialiasBand(std::clamp(f.antialias, 0, 3));
        const int ix = f.x;
        const int iy = f.y;
        const int tol = std::clamp(f.tolerance, 0, 255);
        prisma::TileGrid<1> cov = std::visit(
            [ix, iy, tol, aa](const auto& grid) { return prisma::floodFillRegion(grid, ix, iy, tol, aa); },
            doc.composite().data());
        doc.applyFill(idx, cov, f.color_rgba8);
        return true;
    }

    if (op.kind == OperationKind::LayerAdd) {
        doc.addLayer(op.layer.name.empty() ? "Layer" : op.layer.name);
        return true;
    }
    if (op.kind == OperationKind::LayerRemove) {
        const int idx = doc.findLayerById(op.layer.layer_id);
        if (idx >= 0 && doc.count() > 1) { doc.removeLayer(idx); return true; }
        return false;
    }
    if (op.kind == OperationKind::LayerVisibility) {
        const int idx = doc.findLayerById(op.layer.layer_id);
        if (idx >= 0) { doc.setLayerVisible(idx, op.layer.flag); return true; }
        return false;
    }
    if (op.kind == OperationKind::LayerOpacity) {
        const int idx = doc.findLayerById(op.layer.layer_id);
        if (idx >= 0) { doc.setLayerOpacity(idx, std::clamp(op.layer.value, 0.0f, 1.0f)); return true; }
        return false;
    }
    if (op.kind == OperationKind::LayerBlend) {
        const int idx = doc.findLayerById(op.layer.layer_id);
        if (idx >= 0) { doc.setLayerBlend(idx, op.layer.blend); return true; }
        return false;
    }
    if (op.kind == OperationKind::LayerClear) {
        const int idx = doc.findLayerById(op.layer.layer_id);
        if (idx >= 0) { doc.clearLayer(idx); return true; }
        return false;
    }
    return false;
}

} // namespace prisma::net
