#include "dialogs/modal_host.h"

#include <algorithm>
#include <cstdlib>
#include <string>

namespace prisma::desktop::dialogs {

using namespace prismaui;
using namespace prisma::desktop::widgets;
using namespace prisma::net;

void build_session_dialog(Div& card, StudioAppState& st, DocumentTab*,
                          const StudioPalette& pal, Window& win,
                          const std::function<void()>& dismiss) {
    auto& dlg = st.dialogs;
    auto& sm = st.session_mgr;

    card.child(modal_header("Live Session", pal, dismiss));

    auto body = div().flex().flex_col().w_full().p(14.0f).gap(10.0f);

    if (sm.is_active()) {
        const bool is_host = sm.is_authority();
        const std::string role_lbl = is_host ? "Hosting (Authoritative P2P)" : "Connected as Client";

        body.child(
            div().flex().flex_row().w_full().items_center().justify_between().p(8.0f).rounded(3.0f)
                .bg(pal.bg_recessed).border_1(pal.border_hairline)
                .child(
                    div().flex().flex_row().items_center().gap(6.0f)
                        .child(div().size(8).rounded(4.0f).bg(rgb(0x30A46C)))
                        .child(text(role_lbl).size(12.0f).color(pal.text))
                )
                .child(text("Seq #" + std::to_string(sm.current_seq()))
                           .size(10.5f).tabular_nums().color(pal.text_dim))
        );

        if (is_host) {
            const TunnelState ts = sm.tunnel_state();
            std::string tunnel_lbl = "LAN Only (local network)";
            Color tunnel_col = pal.text_muted;
            if (ts == TunnelState::Starting) {
                tunnel_lbl = "Starting Cloudflare Tunnel...";
                tunnel_col = rgb(0xE08A3C);
            } else if (ts == TunnelState::Ready) {
                tunnel_lbl = "Cloudflare Tunnel Ready (Internet)";
                tunnel_col = rgb(0x30A46C);
            } else if (ts == TunnelState::NotInstalled) {
                tunnel_lbl = "LAN Only (install cloudflared for Internet codes)";
                tunnel_col = pal.text_dim;
            } else if (ts == TunnelState::Error) {
                tunnel_lbl = "Tunnel error (LAN still active): " + sm.tunnel_error();
                tunnel_col = rgb(0xD94B4B);
            }

            const std::string share_code = sm.shareable_code();
            const std::string lan_code = sm.lan_code();

            body.child(
                div().flex().flex_col().w_full().gap(5.0f).p(9.0f).rounded(3.0f)
                    .bg(pal.bg_recessed).border_1(pal.border_hairline)
                    .child(text("Shareable Session Code").size(10.5f).color(pal.text_dim))
                    .child(
                        div().flex().flex_row().w_full().items_center().justify_between().gap(6.0f)
                            .child(
                                div().flex_1().px(8.0f).h(26).rounded(2.0f).bg(pal.bg_canvas)
                                    .border_1(pal.border_control).flex().flex_row().items_center().overflow_hidden()
                                    .child(text(share_code).size(11.5f).tabular_nums().color(pal.accent))
                            )
                            .child(modal_action_btn("sess-copy-code", "Copy", true, pal, [&st, share_code](Window& w) {
                                w.set_clipboard_text(share_code);
                                st.status_message = "Copied session code: " + share_code;
                                w.notify();
                            }))
                    )
                    .child(text(tunnel_lbl).size(10.5f).color(tunnel_col))
                    .child(text("LAN fallback: " + lan_code).size(10.0f).color(pal.text_dim))
            );
        }

        auto peers_box = div().flex().flex_col().w_full().gap(4.0f).p(8.0f).rounded(3.0f)
            .bg(pal.bg_recessed).border_1(pal.border_hairline)
            .child(text("Connected Peers (" + std::to_string(sm.peers().size()) + ")").size(10.5f).color(pal.text_dim));
        for (const auto& p : sm.peers()) {
            const bool is_self = (p.peer_id == sm.local_peer_id());
            const std::string tag = p.is_host ? " [Host]" : (is_self ? " [You]" : "");
            auto row = div().flex().flex_row().w_full().items_center().justify_between().gap(6.0f).py(2.0f)
                .child(
                    div().flex().flex_row().items_center().gap(6.0f).min_w(0).flex_1()
                        .child(div().size(8).rounded(4.0f).bg(rgb(p.accent_rgb)))
                        .child(
                            div().flex().flex_col().min_w(0)
                                .child(text(p.display_name + tag).size(11.5f).color(pal.text))
                                .child(text(p.active_brush_name.empty()
                                                ? "Brush: -"
                                                : ("Brush: " + p.active_brush_name))
                                           .size(10.0f).color(pal.text_dim))
                        )
                );
            if (!is_self) {
                const uint32_t target_pid = p.peer_id;
                const std::string pname = p.display_name;
                auto actions = div().flex().flex_row().items_center().gap(4.0f);
                if (p.allow_brush_borrow) {
                    const std::string bid = "sess-borrow-" + std::to_string(target_pid);
                    actions.child(modal_action_btn(bid.c_str(), "Borrow", false, pal,
                        [&st, target_pid, pname](Window& w) {
                            if (st.session_mgr.request_peer_brush(target_pid, BrushShareMode::Borrow) != 0) {
                                st.status_message = "Requested to borrow brush from " + pname;
                            }
                            w.notify();
                        }));
                }
                if (p.allow_brush_copy) {
                    const std::string cid = "sess-copy-" + std::to_string(target_pid);
                    actions.child(modal_action_btn(cid.c_str(), "Copy", false, pal,
                        [&st, target_pid, pname](Window& w) {
                            if (st.session_mgr.request_peer_brush(target_pid, BrushShareMode::Copy) != 0) {
                                st.status_message = "Requested to copy brush from " + pname;
                            }
                            w.notify();
                        }));
                }
                row.child(std::move(actions));
            }
            peers_box.child(std::move(row));
        }
        body.child(std::move(peers_box));

        auto share_toggle = [&](const char* id, const char* label, bool& flag) {
            return div().id(id).flex().flex_row().w_full().items_center().justify_between()
                .px(8.0f).py(5.0f).rounded(2.0f).bg(pal.bg_recessed).border_1(pal.border_hairline)
                .cursor_pointer()
                .child(text(label).size(11.0f).color(pal.text_muted))
                .child(text(flag ? "On" : "Off").size(10.5f).color(flag ? rgb(0x30A46C) : pal.text_dim))
                .on_click([&st, &flag](ClickEvent&, Window& w) {
                    flag = !flag;
                    st.session_mgr.send_brush_status(st.current_preset().name,
                                                     st.share_allow_borrow,
                                                     st.share_allow_copy);
                    w.notify();
                });
        };
        body.child(
            div().flex().flex_col().w_full().gap(4.0f)
                .child(share_toggle("sess-allow-borrow", "Allow others to borrow my brush", st.share_allow_borrow))
                .child(share_toggle("sess-allow-copy", "Allow others to copy my brush", st.share_allow_copy))
        );

        body.child(
            div().flex().flex_row().w_full().justify_end().gap(6.0f).pt(4.0f)
                .child(modal_action_btn("sess-close", "Close", false, pal, [dismiss](Window&) { dismiss(); }))
                .child(modal_action_btn("sess-stop", is_host ? "Stop Hosting" : "Disconnect", true, pal, [&st](Window& w) {
                    st.session_mgr.stop();
                    st.cleanup_transient_brushes();
                    st.recording_net_stroke = false;
                    st.status_message = "Live session closed";
                    w.notify();
                }))
        );
    } else {
        auto tab_btn = [&](const char* id, const char* lbl, int tab_idx) {
            const bool active = (dlg.session_tab == tab_idx);
            return div().id(id).h(24).rounded(2.0f)
                .flex().flex_row().items_center().justify_center().cursor_pointer()
                .bg(active ? pal.bg_selected : Color::transparent())
                .border(1.0f, active ? pal.accent_muted : Color::transparent())
                .hover_bg(active ? pal.bg_selected : pal.bg_hover)
                .child(text(lbl).size(11.5f).color(active ? pal.text : pal.text_muted))
                .on_click([&dlg, tab_idx](ClickEvent&, Window& w) {
                    dlg.session_tab = tab_idx;
                    dlg.session_error_msg.clear();
                    w.notify();
                });
        };

        body.child(
            div().grid_cols(2).w_full().p(2.0f).gap(2.0f).rounded(3.0f)
                .bg(pal.bg_recessed).border_1(pal.border_hairline)
                .child(tab_btn("sess-tab-host", "Host Session", 0))
                .child(tab_btn("sess-tab-join", "Join with Code", 1))
        );

        body.child(
            div().flex().flex_col().w_full().gap(4.0f)
                .child(text("Display Name").size(11.0f).color(pal.text_muted))
                .child(text_input_box({
                    .id = "sess-display-name",
                    .value = dlg.session_display_name,
                    .placeholder = "Your name",
                    .height = 24.0f,
                    .font_size = 11.5f,
                    .on_change = [&dlg](const std::string& v) { dlg.session_display_name = v; },
                    .on_commit = [&dlg](const std::string& v) { dlg.session_display_name = v; }
                }, pal, win))
        );

        if (dlg.session_tab == 0) {
            body.child(
                div().flex().flex_col().w_full().gap(4.0f)
                    .child(text("Local Port").size(11.0f).color(pal.text_muted))
                    .child(text_input_box({
                        .id = "sess-port-input",
                        .value = dlg.session_port_buf,
                        .placeholder = "7777",
                        .height = 24.0f,
                        .font_size = 11.5f,
                        .on_change = [&dlg](const std::string& v) { dlg.session_port_buf = v; },
                        .on_commit = [&dlg](const std::string& v) { dlg.session_port_buf = v; }
                    }, pal, win))
            );
            const bool cf_avail = CloudflareTunnelProvider::is_cloudflared_available();
            body.child(
                div().id("sess-cf-toggle").flex().flex_row().w_full().items_center().justify_between()
                    .p(7.0f).rounded(2.0f).bg(pal.bg_recessed).border_1(pal.border_hairline).cursor_pointer()
                    .child(
                        div().flex().flex_col().gap(1.0f)
                            .child(text("Cloudflare Quick Tunnel").size(11.5f).color(pal.text))
                            .child(text(cf_avail ? "cloudflared detected: generates Internet join code"
                                                 : "cloudflared not found: falls back to LAN code")
                                       .size(10.0f).color(pal.text_dim))
                    )
                    .child(
                        div().px(8.0f).h(20).rounded(2.0f)
                            .bg(dlg.session_use_cloudflare ? pal.bg_selected : pal.bg_control)
                            .border_1(dlg.session_use_cloudflare ? pal.accent : pal.border_control)
                            .flex().flex_row().items_center()
                            .child(text(dlg.session_use_cloudflare ? "ON" : "OFF")
                                       .size(10.0f).color(dlg.session_use_cloudflare ? pal.accent : pal.text_muted))
                    )
                    .on_click([&dlg](ClickEvent&, Window& w) {
                        dlg.session_use_cloudflare = !dlg.session_use_cloudflare;
                        w.notify();
                    })
            );
        } else {
            body.child(
                div().flex().flex_col().w_full().gap(4.0f)
                    .child(text("Session Code or WebSocket URL").size(11.0f).color(pal.text_muted))
                    .child(text_input_box({
                        .id = "sess-join-code",
                        .value = dlg.session_join_code_buf,
                        .placeholder = "CF-... or LAN-192.168.1.5:7777-XXXX or wss://...",
                        .height = 24.0f,
                        .font_size = 11.5f,
                        .on_change = [&dlg](const std::string& v) { dlg.session_join_code_buf = v; },
                        .on_commit = [&dlg](const std::string& v) { dlg.session_join_code_buf = v; }
                    }, pal, win))
            );
        }

        if (!dlg.session_error_msg.empty()) {
            body.child(text(dlg.session_error_msg).size(11.0f).color(rgb(0xD94B4B)));
        }

        body.child(
            div().flex().flex_row().w_full().justify_end().gap(6.0f).pt(4.0f)
                .child(modal_action_btn("sess-cancel", "Cancel", false, pal, [dismiss](Window&) { dismiss(); }))
                .child(modal_action_btn("sess-go", dlg.session_tab == 0 ? "Start Hosting" : "Connect", true, pal,
                    [&st, &dlg](Window& w) {
                        dlg.session_error_msg.clear();
                        std::string err;
                        if (dlg.session_tab == 0) {
                            HostOptions ho{};
                            ho.display_name = dlg.session_display_name.empty() ? "Host" : dlg.session_display_name;
                            const long port_l = std::strtol(dlg.session_port_buf.c_str(), nullptr, 10);
                            ho.port = (port_l > 0 && port_l <= 65535) ? static_cast<uint16_t>(port_l) : 7777u;
                            ho.enable_cloudflare_tunnel = dlg.session_use_cloudflare;
                            ho.authority_mode = AuthorityMode::HostP2P;
                            if (st.session_mgr.start_host(ho, err)) {
                                st.status_message = "Hosting live session (" + st.session_mgr.shareable_code() + ")";
                            } else {
                                dlg.session_error_msg = err;
                            }
                        } else {
                            JoinOptions jo{};
                            jo.display_name = dlg.session_display_name.empty() ? "Artist" : dlg.session_display_name;
                            jo.join_code_or_url = dlg.session_join_code_buf;
                            if (st.session_mgr.join_session(jo, err)) {
                                st.status_message = "Connecting to live session...";
                            } else {
                                dlg.session_error_msg = err;
                            }
                        }
                        w.notify();
                    }))
        );
    }

    card.child(std::move(body));
}

} // namespace prisma::desktop::dialogs
