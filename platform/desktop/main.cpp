#include "gsr/core/log.hpp"
#include "gsr/runtime/engine.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

#if defined(_WIN32)
#include <windows.h>
#include <windowsx.h>
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#endif

namespace {

void print_usage() {
    std::cout
        << "GoldSrc Reborn v0.1.0 — Vulkan Engine Preview\n"
        << "Usage: goldsrc_reborn [options]\n"
        << "  --backend=<auto|vulkan|null>   Select RHI backend (default: auto)\n"
        << "  --game=<mod_dir>               Game/mod directory (default: valve)\n"
        << "  --base=<path>                  Base game installation path (default: .)\n"
        << "  --headless                     Run single-frame headless smoke test (no window)\n"
        << "  --no-validation                Disable Vulkan validation layers\n"
        << "  --help                         Show this message\n";
}

#if defined(_WIN32)

struct Win32AppState {
    gsr::runtime::Engine* engine = nullptr;
    bool running = true;
    bool dragging = false;
    int last_mouse_x = 0;
    int last_mouse_y = 0;
    gsr::f32 camera_yaw = 0.65f;
    gsr::f32 camera_pitch = 0.36f;
    gsr::f32 camera_distance = 4.2f;
};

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
        case WM_KEYDOWN:
            if (wparam == VK_ESCAPE && state) {
                state->running = false;
                PostQuitMessage(0);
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
                state->camera_yaw -= static_cast<gsr::f32>(dx) * 0.008f;
                state->camera_pitch = std::clamp(
                    state->camera_pitch + static_cast<gsr::f32>(dy) * 0.008f,
                    -0.35f,
                    1.20f
                );
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (state) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
                state->camera_distance = std::clamp(
                    state->camera_distance - static_cast<gsr::f32>(delta) * 0.0025f,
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
        L"GoldSrc Reborn v0.1.0 — Vulkan (Drag to Orbit | Scroll to Zoom | ESC to Quit)",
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

    Win32AppState state{};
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
            "GoldSrc Reborn v0.1.0",
            MB_ICONERROR | MB_OK
        );
        DestroyWindow(hwnd);
        return 1;
    }
    state.engine = &engine;

    const auto start_time = std::chrono::steady_clock::now();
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

        gsr::rhi::FrameInput frame{};
        frame.time_seconds = elapsed;
        frame.camera_yaw = state.camera_yaw;
        frame.camera_pitch = state.camera_pitch;
        frame.camera_distance = state.camera_distance;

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

    XStoreName(dpy, win, "GoldSrc Reborn v0.1.0 — Vulkan (Drag to Orbit | ESC to Quit)");
    Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_delete, 1);
    XSelectInput(
        dpy,
        win,
        ExposureMask | KeyPressMask | StructureNotifyMask |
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

    bool running = true;
    bool dragging = false;
    int last_x = 0;
    int last_y = 0;
    gsr::f32 yaw = 0.65f;
    gsr::f32 pitch = 0.36f;
    gsr::f32 dist = 4.2f;

    const auto start_time = std::chrono::steady_clock::now();
    while (running) {
        while (XPending(dpy) > 0) {
            XEvent ev{};
            XNextEvent(dpy, &ev);
            if (ev.type == ClientMessage && static_cast<Atom>(ev.xclient.data.l[0]) == wm_delete) {
                running = false;
            } else if (ev.type == KeyPress) {
                const KeySym sym = XLookupKeysym(&ev.xkey, 0);
                if (sym == XK_Escape) {
                    running = false;
                }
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
                    dist = std::clamp(dist - 0.35f, 2.4f, 9.0f);
                } else if (ev.xbutton.button == Button5) {
                    dist = std::clamp(dist + 0.35f, 2.4f, 9.0f);
                }
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
                dragging = false;
            } else if (ev.type == MotionNotify && dragging) {
                const int dx = ev.xmotion.x - last_x;
                const int dy = ev.xmotion.y - last_y;
                last_x = ev.xmotion.x;
                last_y = ev.xmotion.y;
                yaw -= static_cast<gsr::f32>(dx) * 0.008f;
                pitch = std::clamp(pitch + static_cast<gsr::f32>(dy) * 0.008f, -0.35f, 1.20f);
            }
        }

        if (!running) {
            break;
        }

        const auto now = std::chrono::steady_clock::now();
        gsr::rhi::FrameInput frame{};
        frame.time_seconds = std::chrono::duration<float>(now - start_time).count();
        frame.camera_yaw = yaw;
        frame.camera_pitch = pitch;
        frame.camera_distance = dist;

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
        } else if (arg.starts_with("--game=")) {
            config.game_dir = std::string(arg.substr(7));
        } else if (arg.starts_with("--base=")) {
            config.base_path = std::string(arg.substr(7));
        } else if (arg == "--no-validation") {
            config.enable_gpu_validation = false;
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
