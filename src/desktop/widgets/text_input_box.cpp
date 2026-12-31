#include "widgets/studio_widgets.h"

#include <algorithm>
#include <memory>

namespace prisma::desktop::widgets {

using namespace prismaui;

namespace {

struct TextBoxState {
    FocusHandle focus{};
    std::string buffer;
    std::unique_ptr<TextBufferInputHandler> handler;
    bool auto_focused = false;
    bool was_focused = false;

    void ensure(Window& win) {
        if (!focus.valid()) {
            focus = win.create_focus_handle();
        }
        if (!handler) {
            handler = std::make_unique<TextBufferInputHandler>(&buffer);
        } else {
            handler->set_external_buffer(&buffer);
        }
    }
};

} // namespace

ElementPtr text_input_box(const TextInputProps& props, const StudioPalette& pal, Window& win) {
    auto& st = win.use_state<TextBoxState>("tbox::" + props.id);
    st.ensure(win);

    const bool focused = st.focus.is_focused(win);
    if (!focused && st.buffer != props.value) {
        st.handler->set_text(props.value);
    }
    if (props.auto_focus_once && !st.auto_focused) {
        st.auto_focused = true;
        st.handler->set_text(props.value);
        st.focus.focus(win);
        if (props.select_all_on_focus) {
            st.handler->select_all(win);
        } else {
            st.handler->move_to_end(false, win);
        }
    }

    const bool is_empty = st.buffer.empty();
    std::string display_str;
    if (is_empty && !focused) {
        display_str = props.placeholder;
    } else if (focused) {
        const size_t caret = std::min(st.handler->selection().head(), st.buffer.size());
        display_str = st.buffer.substr(0, caret) + "|" + st.buffer.substr(caret);
    } else {
        display_str = st.buffer;
    }

    const auto on_change = props.on_change;
    const auto on_commit = props.on_commit;
    const auto on_cancel = props.on_cancel;
    const bool select_all_on_focus = props.select_all_on_focus;

    return div()
        .track_focus(st.focus)
        .key_context(KeyContext("TextInput"))
        .text_input_handler(st.handler.get())
        .w_full().h(props.height).px(7.0f).rounded(2.0f)
        .flex().flex_row().items_center().overflow_hidden()
        .cursor(CursorKind::IBeam)
        .bg(pal.bg_recessed)
        .border_1(focused ? pal.accent : pal.border_control)
        .hover_border(focused ? pal.accent : pal.text_dim)
        .child(
            text(display_str)
                .size(props.font_size)
                .color((is_empty && !focused) ? pal.text_dim : pal.text)
        )
        .on_mouse_down([&st, &win, select_all_on_focus](MouseDownEvent& ev) {
            ev.handled = true;
            const bool already = st.focus.is_focused(win);
            st.focus.focus(win);
            if (!already && select_all_on_focus) {
                st.handler->select_all(win);
            } else if (!already) {
                st.handler->move_to_end(false, win);
            }
        })
        .on_blur([&st, on_commit](Window&) {
            st.auto_focused = false;
            if (on_commit) on_commit(st.buffer);
        })
        .on_text_input([&st, on_change](TextInputEvent& ev, Window& w) {
            if (ev.codepoint >= 0x20u && ev.codepoint != 0x7Fu) {
                std::string enc = utf8_encode_codepoint(ev.codepoint);
                if (!enc.empty()) {
                    st.handler->replace_text_in_range(std::nullopt, enc, w);
                    if (on_change) on_change(st.buffer);
                }
                ev.handled = true;
            }
        })
        .on_key([&st, on_change, on_commit, on_cancel](KeyEvent& ev, Window& w) {
            if (!ev.pressed) {
                ev.handled = true;
                return;
            }
            const bool ctrl = ev.mods.ctrl || ev.mods.super;
            if (ev.key_code == key::Enter) {
                if (on_commit) on_commit(st.buffer);
                w.set_focus(0);
                ev.handled = true;
                return;
            }
            if (ev.key_code == key::Escape) {
                if (on_cancel) on_cancel();
                w.set_focus(0);
                ev.handled = true;
                return;
            }
            if (ev.key_code == key::Backspace) {
                if (st.handler->delete_backward(w) && on_change) on_change(st.buffer);
                ev.handled = true;
                return;
            }
            if (ev.key_code == key::Delete) {
                if (st.handler->delete_forward(w) && on_change) on_change(st.buffer);
                ev.handled = true;
                return;
            }
            if (ev.key_code == key::Left) {
                st.handler->move_cursor(-1, ev.mods.shift, w);
                ev.handled = true;
                return;
            }
            if (ev.key_code == key::Right) {
                st.handler->move_cursor(1, ev.mods.shift, w);
                ev.handled = true;
                return;
            }
            if (ev.key_code == key::Home) {
                st.handler->move_to_start(ev.mods.shift, w);
                ev.handled = true;
                return;
            }
            if (ev.key_code == key::End) {
                st.handler->move_to_end(ev.mods.shift, w);
                ev.handled = true;
                return;
            }
            if (ctrl && ev.key_code == 'A') {
                st.handler->select_all(w);
                ev.handled = true;
                return;
            }
            if (ctrl && ev.key_code == 'C') {
                if (auto sel = st.handler->selected_text_range(); sel && !sel->range.empty()) {
                    w.set_clipboard_text(st.handler->text_for_range(sel->range.normalized()));
                } else {
                    w.set_clipboard_text(st.buffer);
                }
                ev.handled = true;
                return;
            }
            if (ctrl && ev.key_code == 'X') {
                if (auto sel = st.handler->selected_text_range(); sel && !sel->range.empty()) {
                    w.set_clipboard_text(st.handler->text_for_range(sel->range.normalized()));
                    st.handler->replace_text_in_range(sel->range.normalized(), "", w);
                    if (on_change) on_change(st.buffer);
                }
                ev.handled = true;
                return;
            }
            if (ctrl && ev.key_code == 'V') {
                std::string clip = w.clipboard_text();
                clip.erase(std::remove(clip.begin(), clip.end(), '\r'), clip.end());
                clip.erase(std::remove(clip.begin(), clip.end(), '\n'), clip.end());
                if (!clip.empty()) {
                    st.handler->replace_text_in_range(std::nullopt, clip, w);
                    if (on_change) on_change(st.buffer);
                }
                ev.handled = true;
                return;
            }
            if (!ctrl && !ev.mods.alt && ev.key_code != key::Tab) {
                // Consume plain printable keystrokes so single-key studio shortcuts never fire.
                ev.handled = true;
            }
        })
        .into_any();
}

} // namespace prisma::desktop::widgets
