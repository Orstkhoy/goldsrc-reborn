#include "desktop_common.hpp"
#include "play_recorder.hpp"
#include "replay_playback.hpp"

#if defined(GSR_HAS_X11) && GSR_HAS_X11

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

namespace gsr::desktop {

void apply_x11_fullscreen(Display* dpy, Window win, bool want_fullscreen) {
    if (!dpy || !win) {
        return;
    }
    Atom wm_state = XInternAtom(dpy, "_NET_WM_STATE", False);
    Atom wm_fullscreen = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    if (wm_state == None || wm_fullscreen == None) {
        return;
    }

    XEvent xev{};
    xev.type = ClientMessage;
    xev.xclient.window = win;
    xev.xclient.message_type = wm_state;
    xev.xclient.format = 32;
    xev.xclient.data.l[0] = want_fullscreen ? 1 : 0;
    xev.xclient.data.l[1] = static_cast<long>(wm_fullscreen);
    xev.xclient.data.l[2] = 0;
    xev.xclient.data.l[3] = 1;
    xev.xclient.data.l[4] = 0;

    XSendEvent(
        dpy,
        DefaultRootWindow(dpy),
        False,
        SubstructureRedirectMask | SubstructureNotifyMask,
        &xev
    );
    XFlush(dpy);
}

void apply_x11_resolution(Display* dpy, Window win, int w, int h) {
    if (!dpy || !win) {
        return;
    }
    const unsigned int clamped_w = static_cast<unsigned int>(std::clamp(w, 320, 7680));
    const unsigned int clamped_h = static_cast<unsigned int>(std::clamp(h, 240, 4320));
    XResizeWindow(dpy, win, clamped_w, clamped_h);
    XFlush(dpy);
}

int run_x11_windowed(
    gsr::runtime::EngineConfig config,
    const std::vector<std::string>& startup_cmds,
    ReplayPlayback* replay,
    PlayRecorder* recorder
) {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        gsr::core::log_warn("Desktop", "No X11 DISPLAY available; running single-frame headless fallback.");
        gsr::runtime::Engine engine;
        auto res = engine.initialize(config);
        if (!res) {
            gsr::core::log_error("Desktop", "Engine init failed: " + res.error().message);
            return 1;
        }
        for (const auto& cmd : startup_cmds) engine.execute_command(cmd);
        engine.tick_once();
        engine.shutdown();
        return 0;
    }

    constexpr gsr::u32 kInitWidth = 1280;
    constexpr gsr::u32 kInitHeight = 720;
    const int screen = DefaultScreen(dpy);
    Window win = XCreateSimpleWindow(
        dpy, RootWindow(dpy, screen), 50, 50, kInitWidth, kInitHeight, 1,
        BlackPixel(dpy, screen), BlackPixel(dpy, screen)
    );

    XStoreName(dpy, win, "GoldSrc Reborn " GSR_VERSION_LABEL);
    Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_delete, 1);
    XSelectInput(
        dpy, win,
        ExposureMask | KeyPressMask | KeyReleaseMask | StructureNotifyMask |
            FocusChangeMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask
    );
    XMapWindow(dpy, win);
    XFlush(dpy);

    config.surface.display_handle = dpy;
    config.surface.x11_window = static_cast<std::uintptr_t>(win);
    config.surface.width = kInitWidth;
    config.surface.height = kInitHeight;

    gsr::runtime::Engine engine;
    auto init_res = engine.initialize(config);
    if (!init_res) {
        gsr::core::log_error("Desktop", "Engine initialization failed: " + init_res.error().message);
        XDestroyWindow(dpy, win);
        XCloseDisplay(dpy);
        return 1;
    }
    DesktopMenuController menu{};
    load_desktop_settings(engine);
    menu.load_saved_valve_folder(engine);
    for (const auto& cmd : startup_cmds) engine.execute_command(cmd);

    CameraInputState cam{};
    if (engine.has_loaded_world()) {
        cam.yaw = engine.loaded_world_info().spawn_yaw_radians;
        cam.pitch = 0.0f;
        menu.open = false;
    } else {
        menu.open = true;
    }
    menu.sync_to_engine(engine);
    XStoreName(dpy, win, build_desktop_window_title(engine, 60, false).c_str());

    bool running = true;
    bool is_fullscreen = false;
    bool x11_focused = true;
    bool x11_mapped = true;
    bool x11_skip_next_motion = false;
    bool k_sh = false;
    bool x11_cursor_hidden = false;
    Pixmap blank_pm = XCreatePixmap(dpy, win, 1, 1, 1);
    XColor dummy_col{};
    Cursor blank_cursor = XCreatePixmapCursor(dpy, blank_pm, blank_pm, &dummy_col, &dummy_col, 0, 0);
    XFreePixmap(dpy, blank_pm);
    std::array<bool, 256> key_down{};
    gsr::u32 cur_w = kInitWidth;
    gsr::u32 cur_h = kInitHeight;
    int applied_width = static_cast<int>(kInitWidth);
    int applied_height = static_cast<int>(kInitHeight);
    bool pending_windowed_resize = false;
    int x11_team_menu_selected = 1;
    int x11_last_team_choice = 2;

    auto clear_held_inputs = [&]() {
        k_sh = false;
        engine.clear_held_key_binds();
        engine.set_scoreboard_visible(false);
        engine.set_voice_push_to_talk(false);
    };

    // The name of a key in `bind`. The one left of 1 is "`" on every keyboard, whatever it prints. On a German one that is ^.
    auto x11_key_name = [](KeySym sym, unsigned int keycode) -> std::string {
        constexpr unsigned int kLeftOfOne = 49u;
        if (keycode == kLeftOfOne || sym == XK_grave || sym == XK_asciitilde) return "`";
        if (sym >= XK_a && sym <= XK_z) return std::string(1, static_cast<char>(sym));
        if (sym >= XK_A && sym <= XK_Z) return std::string(1, static_cast<char>(sym - XK_A + 'a'));
        if (sym >= XK_0 && sym <= XK_9) return std::string(1, static_cast<char>(sym));
        if (sym >= XK_F1 && sym <= XK_F12) return std::string("f") + std::to_string(static_cast<int>(sym - XK_F1 + 1));
        switch (sym) {
            case XK_space:        return "space";
            case XK_Tab:          return "tab";
            case XK_Return:
            case XK_KP_Enter:     return "enter";
            case XK_BackSpace:    return "backspace";
            case XK_Up:           return "uparrow";
            case XK_Down:         return "downarrow";
            case XK_Left:         return "leftarrow";
            case XK_Right:        return "rightarrow";
            case XK_Shift_L:
            case XK_Shift_R:      return "shift";
            case XK_Control_L:
            case XK_Control_R:    return "ctrl";
            case XK_Alt_L:
            case XK_Alt_R:        return "alt";
            case XK_Insert:       return "ins";
            case XK_Delete:       return "del";
            case XK_Page_Down:    return "pgdn";
            case XK_Page_Up:      return "pgup";
            case XK_Home:         return "home";
            case XK_End:          return "end";
            case XK_bracketleft:  return "[";
            case XK_bracketright: return "]";
            case XK_semicolon:    return ";";
            case XK_apostrophe:   return "'";
            case XK_comma:        return ",";
            case XK_period:       return ".";
            case XK_slash:        return "/";
            case XK_backslash:    return "\\";
            case XK_minus:        return "-";
            case XK_equal:        return "=";
            default:              return {};
        }
    };

    const auto start_time = std::chrono::steady_clock::now();
    auto last_time = start_time;
    auto last_hud_time = start_time;
    int hud_frames = 0;

    while (running) {
        while (XPending(dpy) > 0) {
            XEvent ev{};
            XNextEvent(dpy, &ev);
            if (ev.type == ClientMessage && static_cast<Atom>(ev.xclient.data.l[0]) == wm_delete) {
                running = false;
            } else if (ev.type == FocusIn) {
                x11_focused = true;
            } else if (ev.type == FocusOut) {
                x11_focused = false;
                clear_held_inputs();
                key_down.fill(false);
            } else if (ev.type == UnmapNotify) {
                x11_mapped = false;
                clear_held_inputs();
                key_down.fill(false);
            } else if (ev.type == MapNotify) {
                x11_mapped = true;
            } else if (ev.type == KeyRelease) {
                // Filter synthetic KeyRelease+KeyPress auto-repeat pairs so held movement doesn't stutter
                // and discrete toggles / Escape can detect repeats via key_down[keycode].
                bool is_auto_repeat_release = false;
                if (XEventsQueued(dpy, QueuedAfterReading) > 0) {
                    XEvent next{};
                    XPeekEvent(dpy, &next);
                    if (next.type == KeyPress &&
                        next.xkey.time == ev.xkey.time &&
                        next.xkey.keycode == ev.xkey.keycode) {
                        is_auto_repeat_release = true;
                    }
                }
                if (is_auto_repeat_release) {
                    continue;
                }

                const unsigned int kc = ev.xkey.keycode;
                if (kc < key_down.size()) {
                    key_down[kc] = false;
                }

                const KeySym sym = XLookupKeysym(&ev.xkey, 0);
                if (sym == XK_Shift_L || sym == XK_Shift_R) k_sh = false;
                const std::string gkey = x11_key_name(sym, kc);
                if (!gkey.empty()) {
                    (void)engine.handle_key_event(gkey, false);
                }
            } else if (ev.type == KeyPress) {
                const unsigned int kc = ev.xkey.keycode;
                const bool is_repeat = (kc < key_down.size()) ? key_down[kc] : false;
                if (kc < key_down.size()) {
                    key_down[kc] = true;
                }

                char text_buf[16]{};
                KeySym typed_sym = NoSymbol;
                const int text_len = XLookupString(
                    &ev.xkey,
                    text_buf,
                    static_cast<int>(sizeof(text_buf) - 1),
                    &typed_sym,
                    nullptr
                );
                const KeySym sym = XLookupKeysym(&ev.xkey, 0);
                const bool is_fullscreen_toggle =
                    (sym == XK_F11) ||
                    (((ev.xkey.state & Mod1Mask) != 0) && (sym == XK_Return || sym == XK_KP_Enter));
                const bool is_console_toggle = engine.is_console_key(x11_key_name(sym, kc)) &&
                    !(engine.options_dialog().visible && engine.options_dialog().capturing_bind_row >= 0);

                if (is_fullscreen_toggle) {
                    if (!is_repeat) {
                        const bool fs = !engine.console().get_bool("r_fullscreen", false);
                        engine.console().set_cvar("r_fullscreen", fs ? "1" : "0");
                        (void)save_desktop_settings(engine);
                        if (menu.open) {
                            menu.sync_to_engine(engine);
                        }
                    }
                } else if (is_console_toggle) {
                    if (!is_repeat) {
                        engine.toggle_console_overlay();
                        if (engine.is_console_overlay_open()) {
                            clear_held_inputs();
                        }
                    }
                } else if (engine.is_console_overlay_open()) {
                    if (sym == XK_Escape) {
                        if (!is_repeat) {
                            engine.toggle_console_overlay();
                        }
                    } else if (sym == XK_Return || sym == XK_KP_Enter) {
                        if (!is_repeat) {
                            engine.console_submit_input();
                        }
                    } else if (sym == XK_BackSpace) {
                        engine.console_backspace();
                    } else if (sym == XK_Tab) {
                        if (!is_repeat) engine.console_autocomplete_input();
                    } else if (sym == XK_Page_Up) {
                        engine.console_scroll(5);
                    } else if (sym == XK_Page_Down) {
                        engine.console_scroll(-5);
                    } else if (sym == XK_Up) {
                        engine.console_history_navigate(-1);
                    } else if (sym == XK_Down) {
                        engine.console_history_navigate(1);
                    } else {
                        for (int i = 0; i < text_len; ++i) {
                            const unsigned char uch = static_cast<unsigned char>(text_buf[i]);
                            if (uch >= 32u && uch <= 126u && uch != '`' && uch != '~') {
                                engine.console_append_char(static_cast<char>(uch));
                            }
                        }
                    }
                } else if (engine.is_any_vgui_dialog_open()) {
                    const bool is_esc = (sym == XK_Escape);
                    if (engine.options_dialog().visible && engine.options_dialog().capturing_bind_row >= 0 && !is_esc) {
                        const std::string gkey = x11_key_name(sym, kc);
                        if (!gkey.empty() && !is_repeat) {
                            (void)engine.handle_vgui_dialog_bind_capture(gkey);
                            (void)save_desktop_settings(engine);
                        }
                        continue;
                    }
                    const bool is_ent = (sym == XK_Return || sym == XK_KP_Enter);
                    const bool is_bs  = (sym == XK_BackSpace);
                    const bool is_f1  = (sym == XK_F1);
                    const bool is_f2  = (sym == XK_F2);
                    if (is_esc || is_ent || is_bs || is_f1 || is_f2) {
                        bool started = false;
                        if (engine.handle_vgui_dialog_key(is_esc, is_ent, is_bs, is_f1, is_f2, started) && started) {
                            menu.enter_game(engine, cam);
                        }
                    } else if (engine.options_dialog().visible && engine.options_dialog().focused_field == 0) {
                        auto& od = engine.options_dialog();
                        const int max_r = std::max(0, gsr::ui::options_tab_row_count(od, od.active_tab) - 1);
                        if (sym == XK_Up) {
                            od.selected_row = std::max(0, od.selected_row - 1);
                            if (od.selected_row < od.scroll_offset) od.scroll_offset = od.selected_row;
                        } else if (sym == XK_Down) {
                            od.selected_row = std::min(max_r, od.selected_row + 1);
                            const int vis = (od.active_tab == 2) ? 7 : 8;
                            if (od.selected_row >= od.scroll_offset + vis) od.scroll_offset = od.selected_row - vis + 1;
                        } else if (sym == XK_Left) engine.adjust_options_dialog_row(od.selected_row, -1);
                        else if (sym == XK_Right) engine.adjust_options_dialog_row(od.selected_row, +1);
                    } else {
                        for (int i = 0; i < text_len; ++i) {
                            const unsigned char uch = static_cast<unsigned char>(text_buf[i]);
                            if (uch >= 32u && uch <= 126u) {
                                (void)engine.handle_vgui_dialog_char(static_cast<char>(uch));
                            }
                        }
                    }
                } else if (engine.is_buy_menu_open()) {
                    if ((sym == XK_Escape || sym == XK_b || sym == XK_B) && !is_repeat) {
                        engine.buy_menu_close();
                    } else if (sym == XK_Up) {
                        engine.buy_menu_move(-1);
                    } else if (sym == XK_Down) {
                        engine.buy_menu_move(1);
                    } else if ((sym == XK_Return || sym == XK_KP_Enter) && !is_repeat) {
                        (void)engine.buy_menu_confirm();
                    } else if (sym >= XK_0 && sym <= XK_8 && !is_repeat) {
                        (void)engine.buy_menu_select_number(static_cast<int>(sym - XK_0));
                    }
                } else if (engine.is_team_menu_open()) {
                    auto apply_team_opt = [&](int opt) {
                        engine.team_menu_select(opt);
                        if (opt == 1 || opt == 2) x11_last_team_choice = opt;
                        else if (opt == 5) x11_last_team_choice = (x11_last_team_choice == 1) ? 2 : 1;
                    };
                    if ((sym == XK_Escape || sym == XK_m || sym == XK_M) && !is_repeat) {
                        engine.team_menu_close();
                    } else if (sym == XK_Up) {
                        engine.team_menu_move(-1);
                        x11_team_menu_selected = (x11_team_menu_selected + 3) % 4;
                    } else if (sym == XK_Down) {
                        engine.team_menu_move(1);
                        x11_team_menu_selected = (x11_team_menu_selected + 1) % 4;
                    } else if (sym == XK_1 && !is_repeat) {
                        apply_team_opt(1);
                    } else if (sym == XK_2 && !is_repeat) {
                        apply_team_opt(2);
                    } else if (sym == XK_5 && !is_repeat) {
                        apply_team_opt(5);
                    } else if (sym == XK_6 && !is_repeat) {
                        apply_team_opt(6);
                    } else if ((sym == XK_Return || sym == XK_KP_Enter) && !is_repeat) {
                        apply_team_opt(team_menu_option_for_index(x11_team_menu_selected));
                    }
                } else if (engine.is_class_menu_open()) {
                    if (sym == XK_Escape && !is_repeat) {
                        engine.class_menu_close();
                    } else if (sym == XK_Up) {
                        engine.class_menu_move(-1);
                    } else if (sym == XK_Down) {
                        engine.class_menu_move(1);
                    } else if ((sym == XK_Return || sym == XK_KP_Enter) && !is_repeat) {
                        engine.class_menu_select(engine.active_class_menu_selection() + 1);
                    } else if (sym >= XK_0 && sym <= XK_5 && !is_repeat) {
                        if (sym == XK_0) engine.class_menu_close();
                        else engine.class_menu_select(static_cast<int>(sym - XK_0));
                    }
                } else if (engine.is_radio_menu_open()) {
                    if ((sym == XK_Escape || sym == XK_0) && !is_repeat) {
                        engine.radio_menu_close();
                    } else if (sym == XK_Up) {
                        engine.radio_menu_move(-1);
                    } else if (sym == XK_Down) {
                        engine.radio_menu_move(1);
                    } else if ((sym == XK_Return || sym == XK_KP_Enter) && !is_repeat) {
                        (void)engine.radio_menu_select(engine.active_radio_menu_selection() + 1);
                    } else if (sym >= XK_1 && sym <= XK_9 && !is_repeat) {
                        (void)engine.radio_menu_select(static_cast<int>(sym - XK_0));
                    }
                } else if (engine.is_chat_input_open()) {
                    if (sym == XK_Escape) {
                        if (!is_repeat) engine.chat_input_cancel();
                    } else if (sym == XK_Return || sym == XK_KP_Enter) {
                        if (!is_repeat) engine.chat_input_submit();
                    } else if (sym == XK_BackSpace) {
                        engine.chat_input_backspace();
                    } else {
                        for (int i = 0; i < text_len; ++i) {
                            const unsigned char uch = static_cast<unsigned char>(text_buf[i]);
                            if (uch >= 32u && uch <= 126u) {
                                engine.chat_input_append_char(static_cast<char>(uch));
                            }
                        }
                    }
                } else if (menu.open) {
                    if (sym == XK_Escape && !is_repeat) {
                        (void)menu.handle_escape(engine);
                    } else if (sym == XK_Up) {
                        --menu.selected;
                        menu.sync_to_engine(engine);
                    } else if (sym == XK_Down) {
                        ++menu.selected;
                        menu.sync_to_engine(engine);
                    } else if (sym == XK_Left) {
                        menu.adjust_selected(engine, -1);
                    } else if (sym == XK_Right) {
                        menu.adjust_selected(engine, 1);
                    } else if ((sym == XK_Return || sym == XK_KP_Enter) && !is_repeat) {
                        if (menu.activate_selected(engine, cam, nullptr)) {
                            running = false;
                        }
                    }
                } else {
                    if (sym == XK_Shift_L || sym == XK_Shift_R) k_sh = true;
                    if (sym == XK_Escape && !is_repeat) {
                        menu.open = true;
                        menu.selected = 0;
                        menu.sync_to_engine(engine);
                        clear_held_inputs();
                    } else {
                        const std::string gkey = x11_key_name(sym, kc);
                        const bool has_bind = !gkey.empty() && !engine.get_key_binding(gkey).empty();
                        if (has_bind) {
                            if (!is_repeat) {
                                (void)engine.handle_key_event(gkey, true);
                                if (engine.is_team_menu_open()) {
                                    x11_team_menu_selected = (x11_last_team_choice == 1) ? 0 : 1;
                                }
                                if (is_gameplay_overlay_open(engine)) {
                                    clear_held_inputs();
                                }
                            }
                        } else if (!is_repeat) {
                            if (sym == XK_F4) {
                                engine.toggle_ai_debug_studio();
                            } else if (sym == XK_p || sym == XK_P) {
                                const bool pvs = !engine.console().get_bool("r_pvs", true);
                                engine.console().set_cvar("r_pvs", pvs ? "1" : "0");
                            } else if (sym == XK_F7) {
                                const int rm = (static_cast<int>(engine.console().get_float("vm_rot_mode", 1.0f)) + 1) % 6;
                                engine.console().set_cvar("vm_rot_mode", std::to_string(rm));
                                engine.console().set_cvar("vm_debug", "1");
                            } else if (sym == XK_F8) {
                                engine.console().set_cvar("vm_debug", "1");
                                engine.execute_command("vm_dump");
                            } else if (sym == XK_F10) {
                                const auto path = engine.capture_bug_report({}, GSR_VERSION_LABEL);
                                menu.status_notice = path.empty() ? "FAILED TO SAVE BUG REPORT" : ("SAVED BUG REPORT: " + path.string());
                                engine.console().print(menu.status_notice);
                                if (menu.open) menu.sync_to_engine(engine);
                            } else if (sym == XK_bracketleft) {
                                const float f = std::clamp(engine.console().get_float("default_fov", 90.0f) - 5.0f, 60.0f, 120.0f);
                                engine.console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                            } else if (sym == XK_bracketright) {
                                const float f = std::clamp(engine.console().get_float("default_fov", 90.0f) + 5.0f, 60.0f, 120.0f);
                                engine.console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                            }
                        }
                    }
                }
            } else if (ev.type == ConfigureNotify) {
                const gsr::u32 new_w = static_cast<gsr::u32>(std::max(0, ev.xconfigure.width));
                const gsr::u32 new_h = static_cast<gsr::u32>(std::max(0, ev.xconfigure.height));
                if (new_w != cur_w || new_h != cur_h) {
                    cur_w = new_w;
                    cur_h = new_h;
                    engine.resize(cur_w, cur_h);
                }
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button1) {
                if (!engine.is_console_overlay_open()) {
                    XWindowAttributes wa{};
                    XGetWindowAttributes(dpy, win, &wa);
                    const gsr::f32 xw = static_cast<gsr::f32>(std::max(1, wa.width));
                    const gsr::f32 xh = static_cast<gsr::f32>(std::max(1, wa.height));
                    const gsr::f32 mx = static_cast<gsr::f32>(ev.xbutton.x) * (std::max(1.0f, engine.hud().screen_width()) / xw);
                    const gsr::f32 my = static_cast<gsr::f32>(ev.xbutton.y) * (std::max(1.0f, engine.hud().screen_height()) / xh);
                    bool started = false;
                    std::string clip;
                    if (engine.is_any_vgui_dialog_open() &&
                        engine.handle_vgui_dialog_click(mx, my, started, clip)) {
                        if (!clip.empty()) {
                            copy_text_to_clipboard(clip);
                        }
                        if (started) {
                            menu.enter_game(engine, cam);
                            save_desktop_settings(engine);
                        } else {
                            (void)save_desktop_settings(engine);
                        }
                    } else if (menu.open) {
                        const int hit = engine.hud().hit_test_main_menu(
                            engine.main_menu_state(), mx, my
                        );
                        if (hit >= 0) {
                            menu.selected = hit;
                            if (menu.activate_selected(engine, cam, nullptr)) {
                                running = false;
                            }
                        }

                    } else if (engine.is_gameplay_overlay_open()) {
                        (void)engine.handle_cs_overlay_click(mx, my);
                    } else {
                        if (x11_cursor_hidden) {
                            (void)engine.handle_key_event("mouse1", true);
                        }
                    }
                }
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
                if (engine.handle_vgui_dialog_mouse_up()) {
                    (void)save_desktop_settings(engine);
                }
                (void)engine.handle_key_event("mouse1", false);
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button2) {
                if (engine.options_dialog().visible && engine.options_dialog().capturing_bind_row >= 0) {
                    (void)engine.handle_vgui_dialog_bind_capture("mouse3");
                } else if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
                    (void)engine.handle_key_event("mouse3", true);
                }
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button2) {
                (void)engine.handle_key_event("mouse3", false);
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button3) {
                if (engine.options_dialog().visible && engine.options_dialog().capturing_bind_row >= 0) {
                    (void)engine.handle_vgui_dialog_bind_capture("mouse2");
                } else if (engine.is_buy_menu_open()) {
                    (void)engine.buy_menu_select_number(0);
                } else if (!engine.is_console_overlay_open() && !menu.open && !engine.is_gameplay_overlay_open()) {
                    (void)engine.handle_key_event("mouse2", true);
                }
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button3) {
                (void)engine.handle_key_event("mouse2", false);
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button4) {
                if (engine.is_console_overlay_open()) {
                    engine.console_scroll(3);
                } else if (engine.is_any_vgui_dialog_open() && engine.handle_vgui_dialog_wheel(1)) {
                    // handled by dialog scroll / bind capture
                } else if (!menu.open && !is_gameplay_overlay_open(engine)) {
                    (void)engine.handle_mouse_wheel(1);
                }
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button5) {
                if (engine.is_console_overlay_open()) {
                    engine.console_scroll(-3);
                } else if (engine.is_any_vgui_dialog_open() && engine.handle_vgui_dialog_wheel(-1)) {
                    // handled by dialog scroll / bind capture
                } else if (!menu.open && !is_gameplay_overlay_open(engine)) {
                    (void)engine.handle_mouse_wheel(-1);
                }
            } else if (ev.type == ButtonPress && (ev.xbutton.button == 8u || ev.xbutton.button == 9u)) {
                const char* mbtn = (ev.xbutton.button == 8u) ? "mouse4" : "mouse5";
                if (engine.options_dialog().visible && engine.options_dialog().capturing_bind_row >= 0) {
                    (void)engine.handle_vgui_dialog_bind_capture(mbtn);
                } else if (!engine.is_console_overlay_open() && !menu.open && !engine.is_gameplay_overlay_open()) {
                    (void)engine.handle_key_event(mbtn, true);
                }
            } else if (ev.type == ButtonRelease && (ev.xbutton.button == 8u || ev.xbutton.button == 9u)) {
                const char* mbtn = (ev.xbutton.button == 8u) ? "mouse4" : "mouse5";
                (void)engine.handle_key_event(mbtn, false);
            } else if (ev.type == MotionNotify && !engine.is_console_overlay_open()) {
                if (engine.is_any_vgui_dialog_open() || engine.is_gameplay_overlay_open() || menu.open) {
                    XWindowAttributes wa{};
                    XGetWindowAttributes(dpy, win, &wa);
                    const gsr::f32 xw = static_cast<gsr::f32>(std::max(1, wa.width));
                    const gsr::f32 xh = static_cast<gsr::f32>(std::max(1, wa.height));
                    const gsr::f32 mx = static_cast<gsr::f32>(ev.xmotion.x) * (std::max(1.0f, engine.hud().screen_width()) / xw);
                    const gsr::f32 my = static_cast<gsr::f32>(ev.xmotion.y) * (std::max(1.0f, engine.hud().screen_height()) / xh);
                    if (engine.is_any_vgui_dialog_open()) {
                        (void)engine.handle_vgui_dialog_mouse_move(mx, my);
                        continue;
                    }
                    if (engine.is_gameplay_overlay_open()) {
                        (void)engine.handle_cs_overlay_mouse_move(mx, my);
                        continue;
                    }
                    const int hit = engine.hud().hit_test_main_menu(
                        engine.main_menu_state(), mx, my
                    );
                    if (hit >= 0 && hit != menu.selected) {
                        menu.selected = hit;
                        menu.sync_to_engine(engine);
                    }

                } else if (engine.has_loaded_world() && x11_focused && x11_cursor_hidden && !is_gameplay_overlay_open(engine)) {
                    const int cx = static_cast<int>(cur_w / 2);
                    const int cy = static_cast<int>(cur_h / 2);
                    if (ev.xmotion.x == cx && ev.xmotion.y == cy) {
                        // Ignore synthetic MotionNotify produced by XWarpPointer
                        continue;
                    }
                    if (x11_skip_next_motion) {
                        x11_skip_next_motion = false;
                        XWarpPointer(dpy, None, win, 0, 0, 0, 0, cx, cy);
                        continue;
                    }
                    const int dx = std::clamp(ev.xmotion.x - cx, -512, 512);
                    const int dy = std::clamp(ev.xmotion.y - cy, -512, 512);
                    const gsr::f32 sens = engine.console().get_float("sensitivity", 3.0f) * engine.look_scale();
                    const gsr::f32 inv_y = engine.console().get_bool("m_invert_y", false) ? -1.0f : 1.0f;
                    const gsr::f32 scale = 0.00075f * sens;
                    cam.yaw += static_cast<gsr::f32>(dx) * scale;
                    cam.pitch = std::clamp(cam.pitch - static_cast<gsr::f32>(dy) * scale * inv_y, -1.50f, 1.50f);
                    XWarpPointer(dpy, None, win, 0, 0, 0, 0, cx, cy);
                }
            }
        }

        if (!running) break;

        {
            const bool want_fs = engine.console().get_bool("r_fullscreen", false);
            if (want_fs != is_fullscreen) {
                apply_x11_fullscreen(dpy, win, want_fs);
                is_fullscreen = want_fs;
                if (!is_fullscreen && pending_windowed_resize) {
                    apply_x11_resolution(dpy, win, applied_width, applied_height);
                    cur_w = static_cast<gsr::u32>(applied_width);
                    cur_h = static_cast<gsr::u32>(applied_height);
                    engine.resize(cur_w, cur_h);
                    pending_windowed_resize = false;
                }
            }
            const int want_w = std::clamp(
                static_cast<int>(std::lround(engine.console().get_float("r_width", static_cast<float>(applied_width)))),
                320,
                7680
            );
            const int want_h = std::clamp(
                static_cast<int>(std::lround(engine.console().get_float("r_height", static_cast<float>(applied_height)))),
                240,
                4320
            );
            if (want_w != applied_width || want_h != applied_height) {
                applied_width = want_w;
                applied_height = want_h;
                if (!is_fullscreen) {
                    apply_x11_resolution(dpy, win, want_w, want_h);
                    cur_w = static_cast<gsr::u32>(want_w);
                    cur_h = static_cast<gsr::u32>(want_h);
                    engine.resize(cur_w, cur_h);
                    pending_windowed_resize = false;
                } else {
                    pending_windowed_resize = true;
                }
            }
        }

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
        last_time = now;

        gsr::physics::MoveCommand cmd{};
        cmd.yaw = cam.yaw; cmd.pitch = cam.pitch;
        const bool want_x11_hide = x11_focused &&
                                   !engine.is_console_overlay_open() &&
                                   !menu.open &&
                                   !is_gameplay_overlay_open(engine) &&
                                   engine.has_loaded_world();
        if (want_x11_hide != x11_cursor_hidden) {
            x11_cursor_hidden = want_x11_hide;
            if (x11_cursor_hidden) {
                x11_skip_next_motion = true;
                XDefineCursor(dpy, win, blank_cursor);
                XWarpPointer(dpy, None, win, 0, 0, 0, 0, static_cast<int>(cur_w / 2), static_cast<int>(cur_h / 2));
            } else {
                XUndefineCursor(dpy, win);
            }
        }
        if (!x11_mapped) {
            // A server or a connection goes on while nobody looks
            if (engine.is_multiplayer_active()) engine.step_frame(cmd, dt, true);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        // The menu can save settings, so give the player's own ones back first
        if (replay != nullptr && !replay->finished() && menu.open) replay->release(engine);
        if (recorder != nullptr && menu.open) recorder->pause(engine);
        const bool playing = !menu.open && engine.has_loaded_world();
        if (playing && replay != nullptr && !replay->finished()) {
            replay->advance(engine, dt);
            cam.yaw = replay->yaw();
            cam.pitch = replay->pitch();
        } else {
            if (playing && recorder != nullptr) recorder->before_step(engine);
            engine.step_frame(cmd, dt, menu.open);
            if (playing && recorder != nullptr) recorder->after_step(engine, dt);
        }
        (void)menu.follow_connection(engine);
        if (playing) {
            gsr::f32 bdy = 0.0f, bdp = 0.0f;
            if (engine.take_bound_view_angle_delta(bdy, bdp)) {
                cam.yaw += bdy;
                cam.pitch = std::clamp(cam.pitch + bdp, -1.50f, 1.50f);
            }
        }
        {
            gsr::f32 ry = 0.0f, rp = 0.0f;
            if (engine.take_restored_view_angles(ry, rp)) {
                cam.yaw = ry;
                cam.pitch = rp;
            }
        }

        gsr::rhi::FrameInput frame{};
        frame.time_seconds = std::chrono::duration<float>(now - start_time).count();
        frame.camera_yaw = cam.yaw;
        frame.camera_pitch = cam.pitch;
        frame.use_free_camera = engine.has_loaded_world();
        frame.camera_position = engine.player().eye_position_yup();

        if (!engine.render_frame(frame)) break;
        pace_frame_if_capped(now, engine.console().get_float("fps_max", 0.0f));

        ++hud_frames;
        const float hud_elapsed = std::chrono::duration<float>(now - last_hud_time).count();
        if (hud_elapsed >= 0.35f) {
            const int fps = static_cast<int>(std::round(static_cast<float>(hud_frames) / hud_elapsed));
            XStoreName(dpy, win, build_desktop_window_title(engine, fps, cmd.sprint).c_str());
            if (menu.open && menu.page == DesktopMenuController::Page::JoinServer) {
                menu.sync_to_engine(engine);
            }
            hud_frames = 0;
            last_hud_time = now;
        }
    }

    XFreeCursor(dpy, blank_cursor);
    if (replay != nullptr) replay->release(engine);
    if (recorder != nullptr) recorder->finish(engine);
    engine.shutdown();
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}


} // namespace gsr::desktop

#endif // defined(GSR_HAS_X11) && GSR_HAS_X11
