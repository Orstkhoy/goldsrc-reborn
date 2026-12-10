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
        << "GoldSrc Reborn v0.2.0 — Vulkan GoldSrc Engine\n"
        << "Usage: goldsrc_reborn [map.bsp] [options]\n"
        << "  --map=<path/to/map.bsp>        Load a GoldSrc BSP v30 map (or drag & drop a .bsp onto the window)\n"
        << "  --backend=<auto|vulkan|null>   Select RHI backend (default: auto)\n"
        << "  --game=<mod_dir>               Game/mod directory (default: valve)\n"
        << "  --base=<path>                  Base game installation path (default: .)\n"
        << "  --headless                     Run single-frame headless smoke test (no window)\n"
        << "  --no-validation                Disable Vulkan validation layers\n"
        << "  --help                         Show this message\n";
}

struct FlyCamera {
    gsr::Vec3 pos{0.0f, 64.0f, 0.0f};
    gsr::f32 yaw = 0.65f;
    gsr::f32 pitch = 0.0f;
    gsr::f32 orbit_distance = 4.2f;
    bool fullbright = false;

    void apply_movement(gsr::f32 forward_in, gsr::f32 right_in, gsr::f32 up_in, gsr::f32 dt, bool sprint) noexcept {
        const gsr::f32 speed = sprint ? 680.0f : 320.0f;
        const gsr::f32 cp = std::cos(pitch);
        const gsr::Vec3 fwd{cp * std::sin(yaw), std::sin(pitch), -cp * std::cos(yaw)};
        const gsr::Vec3 right{std::cos(yaw), 0.0f, std::sin(yaw)};

        pos.x += (fwd.x * forward_in + right.x * right_in) * speed * dt;
        pos.y += (fwd.y * forward_in + up_in) * speed * dt;
        pos.z += (fwd.z * forward_in + right.z * right_in) * speed * dt;
    }
};

#if defined(_WIN32)

struct Win32AppState {
    gsr::runtime::Engine* engine = nullptr;
    HWND hwnd = nullptr;
    bool running = true;
    bool dragging = false;
    int last_mouse_x = 0;
    int last_mouse_y = 0;
    FlyCamera cam{};
};

void update_win32_title(Win32AppState& state, const std::string& map_name = {}) {
    if (!state.hwnd) return;
    std::string title;
    if (state.engine && state.engine->has_loaded_world()) {
        const auto& wi = state.engine->loaded_world_info();
        title = "GoldSrc Reborn v0.2.0 [Vulkan] - " + (map_name.empty() ? "BSP World" : map_name) +
                " (" + std::to_string(wi.triangle_count) + " tris, " + std::to_string(wi.batch_count) +
                " batches) | WASD Move | Drag Look | F Fullbright | Drop .bsp";
    } else {
        title = "GoldSrc Reborn v0.2.0 [Vulkan] | Drag .bsp onto window to load a GoldSrc map! | Drag Orbit | Scroll Zoom";
    }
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
                const gsr::u32 w = static_cast<gsr::u32>(LOWORD(lparam));
                const gsr::u32 h = static_cast<gsr::u32>(HIWORD(lparam));
                state->engine->resize(w, h);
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
                        state->cam.pos = res.value().spawn_position;
                        state->cam.yaw = res.value().spawn_yaw_radians;
                        state->cam.pitch = 0.0f;
                        update_win32_title(*state, dropped.filename().string());
                    } else {
                        MessageBoxA(
                            hwnd,
                            ("Could not load BSP map:\n" + res.error().message).c_str(),
                            "GoldSrc Reborn v0.2.0",
                            MB_ICONWARNING | MB_OK
                        );
                    }
                }
                DragFinish(hdrop);
            }
            return 0;
        case WM_KEYDOWN:
            if (state) {
                if (wparam == VK_ESCAPE) {
                    state->running = false;
                    PostQuitMessage(0);
                } else if (wparam == 'F') {
                    state->cam.fullbright = !state->cam.fullbright;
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
                if (state->engine && state->engine->has_loaded_world()) {
                    state->cam.yaw += static_cast<gsr::f32>(dx) * 0.0055f;
                    state->cam.pitch = std::clamp(
                        state->cam.pitch - static_cast<gsr::f32>(dy) * 0.0055f,
                        -1.50f,
                        1.50f
                    );
                } else {
                    state->cam.yaw -= static_cast<gsr::f32>(dx) * 0.008f;
                    state->cam.pitch = std::clamp(
                        state->cam.pitch + static_cast<gsr::f32>(dy) * 0.008f,
                        -0.35f,
                        1.20f
                    );
                }
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (state) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
                state->cam.orbit_distance = std::clamp(
                    state->cam.orbit_distance - static_cast<gsr::f32>(delta) * 0.0025f,
                    2.4f,
                    9.0f
                );
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

int run_win32_windowed(gsr::runtime::EngineConfig config) {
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
        L"GoldSrc Reborn v0.2.0 — Vulkan",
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
    state.cam.pitch = 0.36f;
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
            "GoldSrc Reborn v0.2.0",
            MB_ICONERROR | MB_OK
        );
        DestroyWindow(hwnd);
        return 1;
    }
    state.engine = &engine;

    if (engine.has_loaded_world()) {
        state.cam.pos = engine.loaded_world_info().spawn_position;
        state.cam.yaw = engine.loaded_world_info().spawn_yaw_radians;
        state.cam.pitch = 0.0f;
    }
    update_win32_title(state, config.initial_map_path.filename().string());

    const auto start_time = std::chrono::steady_clock::now();
    auto last_time = start_time;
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

        if (!state.running) {
            break;
        }

        const auto now = std::chrono::steady_clock::now();
        const float elapsed = std::chrono::duration<float>(now - start_time).count();
        const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
        last_time = now;

        if (engine.has_loaded_world() && GetForegroundWindow() == hwnd) {
            auto key_down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
            const float fwd = (key_down('W') || key_down(VK_UP) ? 1.0f : 0.0f) -
                              (key_down('S') || key_down(VK_DOWN) ? 1.0f : 0.0f);
            const float right = (key_down('D') || key_down(VK_RIGHT) ? 1.0f : 0.0f) -
                                (key_down('A') || key_down(VK_LEFT) ? 1.0f : 0.0f);
            const float up = (key_down(VK_SPACE) || key_down('E') ? 1.0f : 0.0f) -
                             (key_down(VK_CONTROL) || key_down('Q') ? 1.0f : 0.0f);
            state.cam.apply_movement(fwd, right, up, dt, key_down(VK_SHIFT));
        }

        gsr::rhi::FrameInput frame{};
        frame.time_seconds = elapsed;
        frame.camera_yaw = state.cam.yaw;
        frame.camera_pitch = state.cam.pitch;
        frame.camera_distance = state.cam.orbit_distance;
        frame.use_free_camera = engine.has_loaded_world();
        frame.camera_position = state.cam.pos;
        frame.fullbright_mode = state.cam.fullbright;

        if (!engine.render_frame(frame)) {
            gsr::core::log_error("Desktop", "Frame rendering failed; exiting.");
            break;
        }
    }

    state.engine = nullptr;
    engine.shutdown();
    DestroyWindow(hwnd);
    return 0;
}

#elif defined(GSR_HAS_X11) && GSR_HAS_X11

int run_x11_windowed(gsr::runtime::EngineConfig config) {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        gsr::core::log_warn("Desktop", "No X11 DISPLAY available; running single-frame headless fallback.");
        gsr::runtime::Engine engine;
        auto res = engine.initialize(config);
        if (!res) {
            gsr::core::log_error("Desktop", "Engine init failed: " + res.error().message);
            return 1;
        }
        engine.tick_once();
        engine.shutdown();
        return 0;
    }

    constexpr gsr::u32 kInitWidth = 1280;
    constexpr gsr::u32 kInitHeight = 720;
    const int screen = DefaultScreen(dpy);
    Window win = XCreateSimpleWindow(
        dpy,
        RootWindow(dpy, screen),
        50, 50,
        kInitWidth, kInitHeight,
        1,
        BlackPixel(dpy, screen),
        BlackPixel(dpy, screen)
    );

    XStoreName(dpy, win, "GoldSrc Reborn v0.2.0 — Vulkan (WASD Move | Drag Look | F Fullbright | ESC Quit)");
    Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_delete, 1);
    XSelectInput(
        dpy,
        win,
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

    FlyCamera cam{};
    if (engine.has_loaded_world()) {
        cam.pos = engine.loaded_world_info().spawn_position;
        cam.yaw = engine.loaded_world_info().spawn_yaw_radians;
        cam.pitch = 0.0f;
    } else {
        cam.pitch = 0.36f;
    }

    bool running = true;
    bool dragging = false;
    bool k_w = false, k_s = false, k_a = false, k_d = false, k_sp = false, k_ctrl = false, k_sh = false;
    int last_x = 0;
    int last_y = 0;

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
                if (down && (sym == XK_f || sym == XK_F)) cam.fullbright = !cam.fullbright;
                if (sym == XK_w || sym == XK_W || sym == XK_Up) k_w = down;
                if (sym == XK_s || sym == XK_S || sym == XK_Down) k_s = down;
                if (sym == XK_a || sym == XK_A || sym == XK_Left) k_a = down;
                if (sym == XK_d || sym == XK_D || sym == XK_Right) k_d = down;
                if (sym == XK_space || sym == XK_e || sym == XK_E) k_sp = down;
                if (sym == XK_Control_L || sym == XK_q || sym == XK_Q) k_ctrl = down;
                if (sym == XK_Shift_L || sym == XK_Shift_R) k_sh = down;
            } else if (ev.type == ConfigureNotify) {
                engine.resize(
                    static_cast<gsr::u32>(std::max(0, ev.xconfigure.width)),
                    static_cast<gsr::u32>(std::max(0, ev.xconfigure.height))
                );
            } else if (ev.type == ButtonPress) {
                if (ev.xbutton.button == Button1) {
                    dragging = true;
                    last_x = ev.xbutton.x;
                    last_y = ev.xbutton.y;
                } else if (ev.xbutton.button == Button4) {
                    cam.orbit_distance = std::clamp(cam.orbit_distance - 0.35f, 2.4f, 9.0f);
                } else if (ev.xbutton.button == Button5) {
                    cam.orbit_distance = std::clamp(cam.orbit_distance + 0.35f, 2.4f, 9.0f);
                }
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
                dragging = false;
            } else if (ev.type == MotionNotify && dragging) {
                const int dx = ev.xmotion.x - last_x;
                const int dy = ev.xmotion.y - last_y;
                last_x = ev.xmotion.x;
                last_y = ev.xmotion.y;
                if (engine.has_loaded_world()) {
                    cam.yaw += static_cast<gsr::f32>(dx) * 0.0055f;
                    cam.pitch = std::clamp(cam.pitch - static_cast<gsr::f32>(dy) * 0.0055f, -1.50f, 1.50f);
                } else {
                    cam.yaw -= static_cast<gsr::f32>(dx) * 0.008f;
                    cam.pitch = std::clamp(cam.pitch + static_cast<gsr::f32>(dy) * 0.008f, -0.35f, 1.20f);
                }
            }
        }

        if (!running) {
            break;
        }

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
        last_time = now;

        if (engine.has_loaded_world()) {
            const float fwd = (k_w ? 1.0f : 0.0f) - (k_s ? 1.0f : 0.0f);
            const float right = (k_d ? 1.0f : 0.0f) - (k_a ? 1.0f : 0.0f);
            const float up = (k_sp ? 1.0f : 0.0f) - (k_ctrl ? 1.0f : 0.0f);
            cam.apply_movement(fwd, right, up, dt, k_sh);
        }

        gsr::rhi::FrameInput frame{};
        frame.time_seconds = std::chrono::duration<float>(now - start_time).count();
        frame.camera_yaw = cam.yaw;
        frame.camera_pitch = cam.pitch;
        frame.camera_distance = cam.orbit_distance;
        frame.use_free_camera = engine.has_loaded_world();
        frame.camera_position = cam.pos;
        frame.fullbright_mode = cam.fullbright;

        if (!engine.render_frame(frame)) {
            break;
        }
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
        } else if (arg.starts_with("--game=")) {
            config.game_dir = std::string(arg.substr(7));
        } else if (arg.starts_with("--base=")) {
            config.base_path = std::string(arg.substr(7));
        } else if (arg == "--no-validation") {
            config.enable_gpu_validation = false;
        } else if (!arg.starts_with("-") && config.initial_map_path.empty()) {
            // Allows dragging & dropping a .bsp file directly onto goldsrc_reborn.exe!
            config.initial_map_path = std::string(arg);
        } else {
            gsr::core::log_warn("Desktop", "Ignoring unknown argument: " + std::string(arg));
        }
    }

    if (!headless) {
#if defined(_WIN32)
        return run_win32_windowed(std::move(config));
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
        return run_x11_windowed(std::move(config));
#endif
    }

    gsr::runtime::Engine engine;
    auto init_res = engine.initialize(config);
    if (!init_res) {
        gsr::core::log_error("Desktop", "Failed to initialize engine: " + init_res.error().message);
        return 1;
    }

    engine.tick_once();
    engine.shutdown();
    return 0;
}
