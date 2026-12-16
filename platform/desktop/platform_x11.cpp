#include "desktop_common.hpp"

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
    bool explicit_game_arg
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

    XStoreName(dpy, win, "GoldSrc Reborn " GSR_VERSION_LABEL " - Launcher");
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
    if (!config.initial_map_path.empty() || explicit_game_arg || (!config.game_dir.empty() && config.game_dir != "valve")) {
        menu.page = DesktopMenuController::Page::Main;
    }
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
    bool k_w = false, k_s = false, k_a = false, k_d = false, k_sp = false, k_ctrl = false, k_sh = false, k_use = false;
    bool k_fire = false, k_alt_fire = false, k_reload = false;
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
        k_alt_fire = false;
        k_w = false;
        k_s = false;
        k_a = false;
        k_d = false;
        k_sp = false;
        k_ctrl = false;
        k_sh = false;
        k_use = false;
        k_fire = false;
        k_reload = false;
        engine.set_scoreboard_visible(false);
        engine.set_voice_push_to_talk(false);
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
                if (sym == XK_w || sym == XK_W || sym == XK_Up) k_w = false;
                if (sym == XK_s || sym == XK_S || sym == XK_Down) k_s = false;
                if (sym == XK_a || sym == XK_A || sym == XK_Left) k_a = false;
                if (sym == XK_d || sym == XK_D || sym == XK_Right) k_d = false;
                if (sym == XK_space) k_sp = false;
                if (sym == XK_e || sym == XK_E) k_use = false;
                if (sym == XK_r || sym == XK_R) k_reload = false;
                if (sym == XK_Return) k_fire = false;
                if (sym == XK_Tab) engine.set_scoreboard_visible(false);
                if (sym == XK_k || sym == XK_K) engine.set_voice_push_to_talk(false);
                if (sym == XK_Control_L || sym == XK_Control_R || sym == XK_c || sym == XK_C) k_ctrl = false;
                if (sym == XK_Shift_L || sym == XK_Shift_R) k_sh = false;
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
                const bool is_console_toggle = (sym == XK_grave || sym == XK_asciitilde ||
                                                typed_sym == XK_grave || typed_sym == XK_asciitilde);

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
                    } else {
                        for (int i = 0; i < text_len; ++i) {
                            const unsigned char uch = static_cast<unsigned char>(text_buf[i]);
                            if (uch >= 32u && uch <= 126u && uch != '`' && uch != '~') {
                                engine.console_append_char(static_cast<char>(uch));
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
                    if (!is_repeat) {
                        if (sym == XK_Escape) {
                            if (engine.is_ai_debug_studio_open()) {
                                engine.set_ai_debug_studio_open(false);
                                clear_held_inputs();
                            } else {
                                menu.open = true;
                                menu.selected = 0;
                                menu.sync_to_engine(engine);
                                clear_held_inputs();
                            }
                        } else if (sym == XK_b || sym == XK_B) {
                            engine.toggle_buy_menu();
                            clear_held_inputs();
                        } else if (sym == XK_m || sym == XK_M) {
                            engine.toggle_team_menu();
                            x11_team_menu_selected = (x11_last_team_choice == 1) ? 0 : 1;
                            clear_held_inputs();
                        } else if ((sym == XK_y || sym == XK_Y) && engine.is_multiplayer_connected()) {
                            engine.open_chat_input(false);
                            clear_held_inputs();
                        } else if ((sym == XK_u || sym == XK_U) && engine.is_multiplayer_connected()) {
                            engine.open_chat_input(true);
                            clear_held_inputs();
                        } else if (sym == XK_f || sym == XK_F) {
                            engine.toggle_flashlight();
                        } else if (sym == XK_g || sym == XK_G) {
                            if (engine.mod_manifest().kind == gsr::formats::ModKind::CounterStrike) {
                                engine.execute_command("drop");
                            } else {
                                const bool fb = !engine.console().get_bool("r_fullbright", false);
                                engine.console().set_cvar("r_fullbright", fb ? "1" : "0");
                            }
                        } else if (sym == XK_F4) {
                            engine.toggle_ai_debug_studio();
                            clear_held_inputs();
                        } else if (sym == XK_v || sym == XK_V) {
                            engine.execute_command("noclip");
                        } else if (sym == XK_p || sym == XK_P) {
                            const bool pvs = !engine.console().get_bool("r_pvs", true);
                            engine.console().set_cvar("r_pvs", pvs ? "1" : "0");
                        } else if (sym == XK_k || sym == XK_K) {
                            engine.set_voice_push_to_talk(true);
                        } else if (sym >= XK_1 && sym <= XK_5) {
                            engine.select_weapon_slot(static_cast<gsr::u8>(sym - XK_0));
                        } else if (sym >= XK_6 && sym <= XK_9) {
                            engine.select_weapon(static_cast<gsr::world::WeaponId>(sym - XK_1));
                        } else if (sym == XK_0) {
                            engine.select_weapon(gsr::world::WeaponId::Egon);
                        } else if (sym == XK_q || sym == XK_Q) {
                            engine.execute_command("lastinv");
                        } else if (sym == XK_F6) {
                            (void)engine.save_game("quicksave");
                        } else if (sym == XK_F7) {
                            const int rm = (static_cast<int>(engine.console().get_float("vm_rot_mode", 1.0f)) + 1) % 6;
                            engine.console().set_cvar("vm_rot_mode", std::to_string(rm));
                            engine.console().set_cvar("vm_debug", "1");
                        } else if (sym == XK_F8) {
                            engine.console().set_cvar("vm_debug", "1");
                            engine.execute_command("vm_dump");
                        } else if (sym == XK_F9) {
                            (void)engine.load_game("quicksave");
                        } else if (sym == XK_F10) {
                            const auto path = engine.capture_bug_report({}, GSR_VERSION_LABEL);
                            menu.status_notice = path.empty() ? "FAILED TO SAVE BUG REPORT" : ("SAVED BUG REPORT: " + path.string());
                            engine.console().print(menu.status_notice);
                            if (menu.open) menu.sync_to_engine(engine);
                        }
                    }
                    if (sym == XK_bracketleft) {
                        const float f = std::clamp(engine.console().get_float("default_fov", 90.0f) - 5.0f, 60.0f, 120.0f);
                        engine.console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                    } else if (sym == XK_bracketright) {
                        const float f = std::clamp(engine.console().get_float("default_fov", 90.0f) + 5.0f, 60.0f, 120.0f);
                        engine.console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                    }
                    if (sym == XK_w || sym == XK_W || sym == XK_Up) k_w = true;
                    if (sym == XK_s || sym == XK_S || sym == XK_Down) k_s = true;
                    if (sym == XK_a || sym == XK_A || sym == XK_Left) k_a = true;
                    if (sym == XK_d || sym == XK_D || sym == XK_Right) k_d = true;
                    if (sym == XK_space) k_sp = true;
                    if (sym == XK_e || sym == XK_E) k_use = true;
                    if (sym == XK_r || sym == XK_R) k_reload = true;
                    if (sym == XK_Return) k_fire = true;
                    if (sym == XK_Tab) engine.set_scoreboard_visible(true);
                    if (sym == XK_Control_L || sym == XK_Control_R || sym == XK_c || sym == XK_C) k_ctrl = true;
                    if (sym == XK_Shift_L || sym == XK_Shift_R) k_sh = true;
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
                    if ((engine.is_any_vgui_dialog_open() || engine.invite_toast().visible) &&
                        engine.handle_vgui_dialog_click(mx, my, started, clip)) {
                        if (started) {
                            menu.open = false;
                            save_desktop_settings(engine);
                        } else {
                            engine.save_multiplayer_stores(".");
                        }
                    } else if (menu.open && menu.page == DesktopMenuController::Page::Launcher) {
                        if (menu.handle_launcher_click(engine, cam, nullptr, mx, my)) {
                            running = false;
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
                    } else if (engine.is_ai_debug_studio_open()) {
                        (void)engine.handle_ai_debug_studio_click(mx, my);
                    } else if (!is_gameplay_overlay_open(engine)) {
                        if (x11_cursor_hidden) {
                            k_fire = true;
                        }
                    }
                }
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
                k_fire = false;
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button3) {
                if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
                    k_alt_fire = true;
                }
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button3) {
                k_alt_fire = false;
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button4) {
                if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
                    engine.cycle_weapon(1);
                }
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button5) {
                if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
                    engine.cycle_weapon(-1);
                }
            } else if (ev.type == MotionNotify && !engine.is_console_overlay_open()) {
                if (menu.open) {
                    XWindowAttributes wa{};
                    XGetWindowAttributes(dpy, win, &wa);
                    const gsr::f32 xw = static_cast<gsr::f32>(std::max(1, wa.width));
                    const gsr::f32 xh = static_cast<gsr::f32>(std::max(1, wa.height));
                    const gsr::f32 mx = static_cast<gsr::f32>(ev.xmotion.x) * (std::max(1.0f, engine.hud().screen_width()) / xw);
                    const gsr::f32 my = static_cast<gsr::f32>(ev.xmotion.y) * (std::max(1.0f, engine.hud().screen_height()) / xh);
                    if (menu.page == DesktopMenuController::Page::Launcher) {
                        menu.handle_launcher_hover(engine, mx, my);
                        continue;
                    }
                    const int hit = engine.hud().hit_test_main_menu(
                        engine.main_menu_state(), mx, my
                    );
                    if (hit >= 0 && hit != menu.selected) {
                        menu.selected = hit;
                        menu.sync_to_engine(engine);
                    }
                } else if (engine.is_ai_debug_studio_open()) {
                    XWindowAttributes wa{};
                    XGetWindowAttributes(dpy, win, &wa);
                    const gsr::f32 xw = static_cast<gsr::f32>(std::max(1, wa.width));
                    const gsr::f32 xh = static_cast<gsr::f32>(std::max(1, wa.height));
                    const gsr::f32 mx = static_cast<gsr::f32>(ev.xmotion.x) * (std::max(1.0f, engine.hud().screen_width()) / xw);
                    const gsr::f32 my = static_cast<gsr::f32>(ev.xmotion.y) * (std::max(1.0f, engine.hud().screen_height()) / xh);
                    engine.handle_ai_debug_studio_hover(mx, my);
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
                    const gsr::f32 sens = engine.console().get_float("sensitivity", 3.0f);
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
        if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
            cmd.forward = (k_w ? 1.0f : 0.0f) - (k_s ? 1.0f : 0.0f);
            cmd.right = (k_d ? 1.0f : 0.0f) - (k_a ? 1.0f : 0.0f);
            cmd.up = (k_sp ? 1.0f : 0.0f) - (k_ctrl ? 1.0f : 0.0f);
            cmd.jump = k_sp; cmd.crouch = k_ctrl; cmd.sprint = k_sh; cmd.use = k_use;
            cmd.fire = k_fire; cmd.alt_fire = k_alt_fire; cmd.reload = k_reload;
        }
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
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        if (!menu.open && engine.has_loaded_world()) {
            engine.step_player(cmd, dt);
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
    engine.shutdown();
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}


} // namespace gsr::desktop

#endif // defined(GSR_HAS_X11) && GSR_HAS_X11
