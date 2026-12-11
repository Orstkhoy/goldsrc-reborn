#include "gsr/core/log.hpp"
#include "gsr/runtime/engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#endif

namespace {

void print_usage() {
    std::cout
        << "GoldSrc Reborn v0.7.0 — Vulkan GoldSrc Engine\n"
        << "Usage: goldsrc_reborn [map.bsp] [options]\n"
        << "  --map=<path/to/map.bsp>        Load a GoldSrc BSP v30 map (default: bundled gsr_testchamber.bsp)\n"
        << "  --cmd=\"<console commands>\"     Execute GoldSrc console commands on startup (e.g. \"sv_gravity 200\")\n"
        << "  --exec=<file.cfg>              Execute a GoldSrc .cfg file on startup\n"
        << "  --backend=<auto|vulkan|null>   Select RHI backend (default: auto)\n"
        << "  --game=<mod_dir>               Game/mod directory (default: valve)\n"
        << "  --base=<path>                  Base game installation path (default: .)\n"
        << "  --headless                     Run single-frame headless smoke test (no window)\n"
        << "  --no-validation                Disable Vulkan validation layers\n"
        << "  --help                         Show this message\n";
}

struct CameraInputState {
    gsr::f32 yaw = 0.0f;
    gsr::f32 pitch = 0.0f;
};

#if defined(_WIN32)

struct Win32AppState {
    gsr::runtime::Engine* engine = nullptr;
    HWND hwnd = nullptr;
    bool running = true;
    bool dragging = false;
    int last_mouse_x = 0;
    int last_mouse_y = 0;
    CameraInputState cam{};
};

void update_win32_title(Win32AppState& state, int fps) {
    if (!state.hwnd || !state.engine) return;
    const auto& wi = state.engine->loaded_world_info();
    const int spd = static_cast<int>(std::round(state.engine->player().horizontal_speed_ups()));
    const int fov = static_cast<int>(std::round(state.engine->console().get_float("default_fov", 90.0f)));
    const char* mode = state.engine->is_noclip() ? "NOCLIP" : "WALK";
    const char* wep = state.engine->weapons().active_spec().display_name;
    const std::string use_hint = state.engine->world_sim().has_nearby_usable() ? " | [E] USE" : "";
    const std::string title =
        "GoldSrc Reborn v0.7.0 [Vulkan] | " + wi.map_name + " | " + wep +
        " | " + mode + " | FOV " + std::to_string(fov) + " | " + std::to_string(fps) + " FPS | " + std::to_string(spd) +
        " ups" + use_hint + " | RMB Fire | R Reload | 1-5/Q Wep | E Use | ~ Console";
    SetWindowTextA(state.hwnd, title.c_str());
}

LRESULT CALLBACK win32_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    auto* state = reinterpret_cast<Win32AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CLOSE:
        case WM_DESTROY:
            if (state) state->running = false;
            PostQuitMessage(0);
            return 0;
        case WM_SIZE:
            if (state && state->engine) {
                state->engine->resize(
                    static_cast<gsr::u32>(LOWORD(lparam)),
                    static_cast<gsr::u32>(HIWORD(lparam))
                );
            }
            return 0;
        case WM_DROPFILES:
            if (state && state->engine) {
                HDROP hdrop = reinterpret_cast<HDROP>(wparam);
                wchar_t file_buf[MAX_PATH]{};
                if (DragQueryFileW(hdrop, 0, file_buf, MAX_PATH) > 0) {
                    const std::filesystem::path dropped(file_buf);
                    auto res = state->engine->load_bsp_file(dropped);
                    if (res) {
                        state->cam.yaw = res.value().spawn_yaw_radians;
                        state->cam.pitch = 0.0f;
                        update_win32_title(*state, 60);
                    } else {
                        MessageBoxA(
                            hwnd,
                            ("Could not load BSP map:\n" + res.error().message).c_str(),
                            "GoldSrc Reborn v0.7.0",
                            MB_ICONWARNING | MB_OK
                        );
                    }
                }
                DragFinish(hdrop);
            }
            return 0;
        case WM_KEYDOWN:
            if (state && state->engine) {
                if (wparam == VK_ESCAPE) {
                    state->running = false;
                    PostQuitMessage(0);
                } else if (wparam == 'F') {
                    const bool fb = !state->engine->console().get_bool("r_fullbright", false);
                    state->engine->console().set_cvar("r_fullbright", fb ? "1" : "0");
                } else if (wparam == 'V') {
                    state->engine->execute_command("noclip");
                } else if (wparam == 'P') {
                    const bool pvs = !state->engine->console().get_bool("r_pvs", true);
                    state->engine->console().set_cvar("r_pvs", pvs ? "1" : "0");
                } else if (wparam == 'K') {
                    const bool sky = !state->engine->console().get_bool("r_skybox", true);
                    state->engine->console().set_cvar("r_skybox", sky ? "1" : "0");
                } else if (wparam == VK_OEM_4) { // '[' decrease FOV
                    const float f = std::clamp(state->engine->console().get_float("default_fov", 90.0f) - 5.0f, 60.0f, 120.0f);
                    state->engine->console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                } else if (wparam == VK_OEM_6) { // ']' increase FOV
                    const float f = std::clamp(state->engine->console().get_float("default_fov", 90.0f) + 5.0f, 60.0f, 120.0f);
                    state->engine->console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                } else if (wparam == VK_OEM_3) { // '`' / '~' toggle 2D Vulkan Console overlay
                    state->engine->toggle_console_overlay();
                } else if (wparam >= '1' && wparam <= '5') {
                    state->engine->select_weapon(static_cast<gsr::world::WeaponId>(wparam - '1'));
                } else if (wparam == 'Q') {
                    state->engine->cycle_weapon(1);
                }
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (state && state->engine) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
                if (delta != 0) {
                    state->engine->cycle_weapon(delta > 0 ? 1 : -1);
                }
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (state) {
                state->dragging = true;
                state->last_mouse_x = GET_X_LPARAM(lparam);
                state->last_mouse_y = GET_Y_LPARAM(lparam);
                SetCapture(hwnd);
            }
            return 0;
        case WM_LBUTTONUP:
            if (state) {
                state->dragging = false;
                ReleaseCapture();
            }
            return 0;
        case WM_MOUSEMOVE:
            if (state && state->dragging) {
                const int mx = GET_X_LPARAM(lparam);
                const int my = GET_Y_LPARAM(lparam);
                const int dx = mx - state->last_mouse_x;
                const int dy = my - state->last_mouse_y;
                state->last_mouse_x = mx;
                state->last_mouse_y = my;
                const gsr::f32 sens = state->engine ? state->engine->console().get_float("sensitivity", 1.0f) : 1.0f;
                const gsr::f32 inv_y = (state->engine && state->engine->console().get_bool("m_invert_y", false)) ? -1.0f : 1.0f;
                state->cam.yaw += static_cast<gsr::f32>(dx) * 0.0055f * sens;
                state->cam.pitch = std::clamp(
                    state->cam.pitch - static_cast<gsr::f32>(dy) * 0.0055f * sens * inv_y,
                    -1.50f,
                    1.50f
                );
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

int run_win32_windowed(gsr::runtime::EngineConfig config, const std::vector<std::string>& startup_cmds) {
    HINSTANCE hinst = GetModuleHandleW(nullptr);
    const wchar_t* kClassName = L"GoldSrcRebornWindowClass";

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = win32_wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = kClassName;

    if (!RegisterClassExW(&wc)) {
        gsr::core::log_error("Desktop", "Failed to register Win32 window class.");
        return 1;
    }

    constexpr int kInitWidth = 1280;
    constexpr int kInitHeight = 720;
    RECT rect{0, 0, kInitWidth, kInitHeight};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);

    HWND hwnd = CreateWindowExW(
        0,
        kClassName,
        L"GoldSrc Reborn v0.7.0 — Vulkan",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        rect.right - rect.left,
        rect.bottom - rect.top,
        nullptr,
        nullptr,
        hinst,
        nullptr
    );

    if (!hwnd) {
        gsr::core::log_error("Desktop", "Failed to create Win32 window.");
        return 1;
    }

    DragAcceptFiles(hwnd, TRUE);

    Win32AppState state{};
    state.hwnd = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));

    config.surface.window_handle = hwnd;
    config.surface.display_handle = hinst;
    config.surface.width = static_cast<gsr::u32>(kInitWidth);
    config.surface.height = static_cast<gsr::u32>(kInitHeight);

    gsr::runtime::Engine engine;
    auto init_res = engine.initialize(config);
    if (!init_res) {
        gsr::core::log_error("Desktop", "Engine initialization failed: " + init_res.error().message);
        MessageBoxA(
            hwnd,
            ("Failed to initialize Vulkan graphics:\n" + init_res.error().message).c_str(),
            "GoldSrc Reborn v0.7.0",
            MB_ICONERROR | MB_OK
        );
        DestroyWindow(hwnd);
        return 1;
    }
    state.engine = &engine;

    for (const auto& cmd : startup_cmds) {
        engine.execute_command(cmd);
    }

    if (engine.has_loaded_world()) {
        state.cam.yaw = engine.loaded_world_info().spawn_yaw_radians;
        state.cam.pitch = 0.0f;
    }

    const auto start_time = std::chrono::steady_clock::now();
    auto last_time = start_time;
    auto last_hud_time = start_time;
    int hud_frames = 0;

    MSG msg{};
    while (state.running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                state.running = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (!state.running) break;

        const auto now = std::chrono::steady_clock::now();
        const float elapsed = std::chrono::duration<float>(now - start_time).count();
        const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
        last_time = now;

        gsr::physics::MoveCommand cmd{};
        cmd.yaw = state.cam.yaw;
        cmd.pitch = state.cam.pitch;

        if (GetForegroundWindow() == hwnd) {
            auto key_down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
            cmd.forward = (key_down('W') || key_down(VK_UP) ? 1.0f : 0.0f) -
                          (key_down('S') || key_down(VK_DOWN) ? 1.0f : 0.0f);
            cmd.right   = (key_down('D') || key_down(VK_RIGHT) ? 1.0f : 0.0f) -
                          (key_down('A') || key_down(VK_LEFT) ? 1.0f : 0.0f);
            cmd.up      = (key_down(VK_SPACE) ? 1.0f : 0.0f) -
                          (key_down(VK_CONTROL) || key_down('C') ? 1.0f : 0.0f);
            cmd.jump    = key_down(VK_SPACE);
            cmd.crouch  = key_down(VK_CONTROL) || key_down('C');
            cmd.sprint  = key_down(VK_SHIFT);
            cmd.use     = key_down('E');
            cmd.fire    = key_down(VK_RBUTTON) || key_down(VK_RETURN);
            cmd.reload  = key_down('R');
        }

        engine.step_player(cmd, dt);

        gsr::rhi::FrameInput frame{};
        frame.time_seconds = elapsed;
        frame.camera_yaw = state.cam.yaw;
        frame.camera_pitch = state.cam.pitch;
        frame.use_free_camera = engine.has_loaded_world();
        frame.camera_position = engine.player().eye_position_yup();

        if (!engine.render_frame(frame)) {
            gsr::core::log_error("Desktop", "Frame rendering failed; exiting.");
            break;
        }

        ++hud_frames;
        const float hud_elapsed = std::chrono::duration<float>(now - last_hud_time).count();
        if (hud_elapsed >= 0.35f) {
            const int fps = static_cast<int>(std::round(static_cast<float>(hud_frames) / hud_elapsed));
            update_win32_title(state, fps);
            hud_frames = 0;
            last_hud_time = now;
        }
    }

    state.engine = nullptr;
    engine.shutdown();
    DestroyWindow(hwnd);
    return 0;
}

#elif defined(GSR_HAS_X11) && GSR_HAS_X11

int run_x11_windowed(gsr::runtime::EngineConfig config, const std::vector<std::string>& startup_cmds) {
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

    XStoreName(dpy, win, "GoldSrc Reborn v0.7.0 — Vulkan (WASD+Space+Ctrl | RMB Fire | R Reload | 1-5/Q Wep | E Use | ~ Console | ESC Quit)");
    Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_delete, 1);
    XSelectInput(
        dpy, win,
        ExposureMask | KeyPressMask | KeyReleaseMask | StructureNotifyMask |
            ButtonPressMask | ButtonReleaseMask | PointerMotionMask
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
    for (const auto& cmd : startup_cmds) engine.execute_command(cmd);

    CameraInputState cam{};
    if (engine.has_loaded_world()) {
        cam.yaw = engine.loaded_world_info().spawn_yaw_radians;
        cam.pitch = 0.0f;
    }

    bool running = true;
    bool dragging = false;
    bool k_w = false, k_s = false, k_a = false, k_d = false, k_sp = false, k_ctrl = false, k_sh = false, k_use = false;
    bool k_fire = false, k_reload = false;
    int last_x = 0, last_y = 0;

    const auto start_time = std::chrono::steady_clock::now();
    auto last_time = start_time;

    while (running) {
        while (XPending(dpy) > 0) {
            XEvent ev{};
            XNextEvent(dpy, &ev);
            if (ev.type == ClientMessage && static_cast<Atom>(ev.xclient.data.l[0]) == wm_delete) {
                running = false;
            } else if (ev.type == KeyPress || ev.type == KeyRelease) {
                const bool down = (ev.type == KeyPress);
                const KeySym sym = XLookupKeysym(&ev.xkey, 0);
                if (down && sym == XK_Escape) running = false;
                if (down && (sym == XK_f || sym == XK_F)) {
                    const bool fb = !engine.console().get_bool("r_fullbright", false);
                    engine.console().set_cvar("r_fullbright", fb ? "1" : "0");
                }
                if (down && (sym == XK_v || sym == XK_V)) engine.execute_command("noclip");
                if (down && (sym == XK_p || sym == XK_P)) {
                    const bool pvs = !engine.console().get_bool("r_pvs", true);
                    engine.console().set_cvar("r_pvs", pvs ? "1" : "0");
                }
                if (down && (sym == XK_k || sym == XK_K)) {
                    const bool sky = !engine.console().get_bool("r_skybox", true);
                    engine.console().set_cvar("r_skybox", sky ? "1" : "0");
                }
                if (down && sym == XK_bracketleft) {
                    const float f = std::clamp(engine.console().get_float("default_fov", 90.0f) - 5.0f, 60.0f, 120.0f);
                    engine.console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                }
                if (down && sym == XK_bracketright) {
                    const float f = std::clamp(engine.console().get_float("default_fov", 90.0f) + 5.0f, 60.0f, 120.0f);
                    engine.console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                }
                if (down && sym == XK_grave) {
                    engine.toggle_console_overlay();
                }
                if (down && sym >= XK_1 && sym <= XK_5) {
                    engine.select_weapon(static_cast<gsr::world::WeaponId>(sym - XK_1));
                }
                if (down && (sym == XK_q || sym == XK_Q)) {
                    engine.cycle_weapon(1);
                }
                if (sym == XK_w || sym == XK_W || sym == XK_Up) k_w = down;
                if (sym == XK_s || sym == XK_S || sym == XK_Down) k_s = down;
                if (sym == XK_a || sym == XK_A || sym == XK_Left) k_a = down;
                if (sym == XK_d || sym == XK_D || sym == XK_Right) k_d = down;
                if (sym == XK_space) k_sp = down;
                if (sym == XK_e || sym == XK_E) k_use = down;
                if (sym == XK_r || sym == XK_R) k_reload = down;
                if (sym == XK_Return) k_fire = down;
                if (sym == XK_Control_L || sym == XK_c || sym == XK_C) k_ctrl = down;
                if (sym == XK_Shift_L || sym == XK_Shift_R) k_sh = down;
            } else if (ev.type == ConfigureNotify) {
                engine.resize(
                    static_cast<gsr::u32>(std::max(0, ev.xconfigure.width)),
                    static_cast<gsr::u32>(std::max(0, ev.xconfigure.height))
                );
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button1) {
                dragging = true; last_x = ev.xbutton.x; last_y = ev.xbutton.y;
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
                dragging = false;
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button3) {
                k_fire = true;
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button3) {
                k_fire = false;
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button4) {
                engine.cycle_weapon(1);
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button5) {
                engine.cycle_weapon(-1);
            } else if (ev.type == MotionNotify && dragging) {
                const int dx = ev.xmotion.x - last_x;
                const int dy = ev.xmotion.y - last_y;
                last_x = ev.xmotion.x; last_y = ev.xmotion.y;
                const gsr::f32 sens = engine.console().get_float("sensitivity", 1.0f);
                const gsr::f32 inv_y = engine.console().get_bool("m_invert_y", false) ? -1.0f : 1.0f;
                cam.yaw += static_cast<gsr::f32>(dx) * 0.0055f * sens;
                cam.pitch = std::clamp(cam.pitch - static_cast<gsr::f32>(dy) * 0.0055f * sens * inv_y, -1.50f, 1.50f);
            }
        }

        if (!running) break;

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
        last_time = now;

        gsr::physics::MoveCommand cmd{};
        cmd.yaw = cam.yaw; cmd.pitch = cam.pitch;
        cmd.forward = (k_w ? 1.0f : 0.0f) - (k_s ? 1.0f : 0.0f);
        cmd.right = (k_d ? 1.0f : 0.0f) - (k_a ? 1.0f : 0.0f);
        cmd.up = (k_sp ? 1.0f : 0.0f) - (k_ctrl ? 1.0f : 0.0f);
        cmd.jump = k_sp; cmd.crouch = k_ctrl; cmd.sprint = k_sh; cmd.use = k_use;
        cmd.fire = k_fire; cmd.reload = k_reload;
        engine.step_player(cmd, dt);

        gsr::rhi::FrameInput frame{};
        frame.time_seconds = std::chrono::duration<float>(now - start_time).count();
        frame.camera_yaw = cam.yaw;
        frame.camera_pitch = cam.pitch;
        frame.use_free_camera = engine.has_loaded_world();
        frame.camera_position = engine.player().eye_position_yup();

        if (!engine.render_frame(frame)) break;
    }

    engine.shutdown();
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}

#endif

} // namespace

int main(int argc, char** argv) {
    gsr::runtime::EngineConfig config{};
    std::vector<std::string> startup_cmds;
    bool headless = false;

    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        } else if (arg == "--backend=vulkan") {
            config.graphics_backend = gsr::rhi::BackendType::Vulkan;
        } else if (arg == "--backend=null") {
            config.graphics_backend = gsr::rhi::BackendType::Null;
            headless = true;
        } else if (arg == "--backend=auto") {
            config.graphics_backend = gsr::rhi::BackendType::Auto;
        } else if (arg == "--headless") {
            headless = true;
        } else if (arg.starts_with("--map=")) {
            config.initial_map_path = std::string(arg.substr(6));
        } else if (arg.starts_with("--server-dll=")) {
            config.server_library_path = std::string(arg.substr(13));
        } else if (arg.starts_with("--client-dll=")) {
            config.client_library_path = std::string(arg.substr(13));
        } else if (arg.starts_with("--cmd=")) {
            startup_cmds.emplace_back(arg.substr(6));
        } else if (arg.starts_with("--exec=")) {
            startup_cmds.push_back("exec \"" + std::string(arg.substr(7)) + "\"");
        } else if (arg.starts_with("--game=")) {
            config.game_dir = std::string(arg.substr(7));
        } else if (arg.starts_with("--base=")) {
            config.base_path = std::string(arg.substr(7));
        } else if (arg == "--no-validation") {
            config.enable_gpu_validation = false;
        } else if (!arg.starts_with("-") && config.initial_map_path.empty()) {
            config.initial_map_path = std::string(arg);
        } else {
            gsr::core::log_warn("Desktop", "Ignoring unknown argument: " + std::string(arg));
        }
    }

    if (!headless) {
#if defined(_WIN32)
        return run_win32_windowed(std::move(config), startup_cmds);
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
        return run_x11_windowed(std::move(config), startup_cmds);
#endif
    }

    gsr::runtime::Engine engine;
    auto init_res = engine.initialize(config);
    if (!init_res) {
        gsr::core::log_error("Desktop", "Failed to initialize engine: " + init_res.error().message);
        return 1;
    }
    for (const auto& cmd : startup_cmds) engine.execute_command(cmd);
    engine.tick_once();
    engine.shutdown();
    return 0;
}
