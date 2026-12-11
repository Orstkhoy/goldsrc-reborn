#include "gsr/core/log.hpp"
#include "gsr/runtime/engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#endif

#if defined(_WIN32) || (defined(GSR_HAS_X11) && GSR_HAS_X11)
#define GSR_DESKTOP_HAS_WINDOW 1
#else
#define GSR_DESKTOP_HAS_WINDOW 0
#endif

namespace {

void print_usage() {
    std::cout
        << "GoldSrc Reborn v0.4.0 — Vulkan GoldSrc Engine\n"
        << "Usage: goldsrc_reborn [map.bsp] [options] [+<cmd> [args...]]\n"
        << "  --map=<path/to/map.bsp>        Load a GoldSrc BSP v30 map (default: bundled gsr_testchamber.bsp)\n"
        << "  --backend=<auto|vulkan|null>   Select RHI backend (default: auto)\n"
        << "  --game=<mod_dir>               Game/mod directory (default: valve)\n"
        << "  --base=<path>                  Base game installation path (default: .)\n"
        << "  --headless                     Run single-frame headless smoke test (no window)\n"
        << "  --no-validation                Disable Vulkan validation layers\n"
        << "  +<cmd> [args...]               Execute console command/CVar after boot (e.g. +sv_gravity 200 +cl_showpos 1 +map c1a0)\n"
        << "  --help                         Show this message\n";
}

bool is_cli_option_token(std::string_view token) noexcept {
    return token.starts_with("+") || token.starts_with("--") || token == "-h";
}

std::string quote_console_arg(std::string_view token) {
    bool needs_quotes = token.empty();
    for (std::size_t i = 0; i < token.size() && !needs_quotes; ++i) {
        const char c = token[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f' ||
            c == '"' || c == ';') {
            needs_quotes = true;
        } else if (c == '/' && i + 1 < token.size() && token[i + 1] == '/') {
            needs_quotes = true;
        }
    }
    if (!needs_quotes) {
        return std::string(token);
    }

    std::string out;
    out.reserve(token.size() + 2);
    out.push_back('"');
    for (const char c : token) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

void execute_startup_commands(
    gsr::runtime::Engine& engine,
    const std::vector<std::string>& commands
) {
    for (const auto& cmd : commands) {
        if (!cmd.empty()) {
            engine.execute_command(cmd);
        }
    }
}

#if GSR_DESKTOP_HAS_WINDOW

struct CameraState {
    gsr::f32 yaw = 0.0f;
    gsr::f32 pitch = 0.0f;
};

struct ConsoleUiState {
    bool open = false;
    std::string input;
    std::vector<std::string> history;
    std::size_t history_cursor = 0;
    std::string draft_input;
    bool dirty = false;
};

char to_lower_ascii_char(char c) noexcept {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c + ('a' - 'A'));
    }
    return c;
}

void console_append_char(ConsoleUiState& console_ui, char ch) {
    constexpr std::size_t kMaxConsoleInput = 256;
    if (console_ui.input.size() < kMaxConsoleInput) {
        console_ui.input.push_back(ch);
        console_ui.history_cursor = console_ui.history.size();
        console_ui.dirty = true;
    }
}

void console_backspace(ConsoleUiState& console_ui) {
    if (!console_ui.input.empty()) {
        console_ui.input.pop_back();
        console_ui.history_cursor = console_ui.history.size();
        console_ui.dirty = true;
    }
}

void console_history_prev(ConsoleUiState& console_ui) {
    if (console_ui.history.empty()) {
        return;
    }
    if (console_ui.history_cursor == console_ui.history.size()) {
        console_ui.draft_input = console_ui.input;
    }
    if (console_ui.history_cursor > 0) {
        --console_ui.history_cursor;
        console_ui.input = console_ui.history[console_ui.history_cursor];
        console_ui.dirty = true;
    }
}

void console_history_next(ConsoleUiState& console_ui) {
    if (console_ui.history_cursor < console_ui.history.size()) {
        ++console_ui.history_cursor;
        if (console_ui.history_cursor == console_ui.history.size()) {
            console_ui.input = console_ui.draft_input;
        } else {
            console_ui.input = console_ui.history[console_ui.history_cursor];
        }
        console_ui.dirty = true;
    }
}

void console_tab_complete(gsr::runtime::Engine& engine, ConsoleUiState& console_ui) {
    std::size_t start = 0;
    while (start < console_ui.input.size() && console_ui.input[start] == ' ') {
        ++start;
    }
    const std::string_view trimmed(console_ui.input.data() + start, console_ui.input.size() - start);
    if (trimmed.find(' ') != std::string_view::npos) {
        return;
    }

    const auto matches = engine.console().complete_prefix(trimmed);
    if (matches.empty()) {
        return;
    }

    if (matches.size() == 1) {
        console_ui.input = matches[0] + " ";
        console_ui.history_cursor = console_ui.history.size();
        console_ui.dirty = true;
        return;
    }

    std::string common = matches[0];
    for (std::size_t i = 1; i < matches.size(); ++i) {
        std::size_t n = 0;
        const std::size_t lim = std::min(common.size(), matches[i].size());
        while (n < lim && to_lower_ascii_char(common[n]) == to_lower_ascii_char(matches[i][n])) {
            ++n;
        }
        common.resize(n);
    }
    if (common.size() > trimmed.size()) {
        console_ui.input = common;
        console_ui.history_cursor = console_ui.history.size();
    }

    std::string summary = "Matches:";
    const std::size_t max_listed = std::min<std::size_t>(matches.size(), 6);
    for (std::size_t i = 0; i < max_listed; ++i) {
        summary += " " + matches[i];
    }
    if (matches.size() > max_listed) {
        summary += " (+" + std::to_string(matches.size() - max_listed) + " more)";
    }
    engine.console().print(summary);
    console_ui.dirty = true;
}

void console_submit(gsr::runtime::Engine& engine, ConsoleUiState& console_ui) {
    std::string cmd = console_ui.input;
    console_ui.input.clear();
    console_ui.draft_input.clear();
    console_ui.dirty = true;

    const std::size_t first = cmd.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        console_ui.history_cursor = console_ui.history.size();
        return;
    }
    const std::size_t last = cmd.find_last_not_of(" \t\r\n");
    cmd = cmd.substr(first, last - first + 1);

    constexpr std::size_t kMaxHistory = 128;
    if (console_ui.history.empty() || console_ui.history.back() != cmd) {
        if (console_ui.history.size() >= kMaxHistory) {
            console_ui.history.erase(console_ui.history.begin());
        }
        console_ui.history.push_back(cmd);
    }
    console_ui.history_cursor = console_ui.history.size();

    engine.execute_command(cmd);
}

std::string format_window_title(
    const gsr::runtime::Engine& engine,
    const CameraState& cam,
    const ConsoleUiState& console_ui,
    gsr::f32 fps
) {
    if (console_ui.open) {
        std::string last_line = engine.console().joined_lines(1);
        for (char& c : last_line) {
            if (c == '\r' || c == '\n' || c == '\t') {
                c = ' ';
            }
        }
        constexpr std::size_t kMaxLastLineLen = 120;
        if (last_line.size() > kMaxLastLineLen) {
            last_line.resize(kMaxLastLineLen - 3);
            last_line += "...";
        }
        if (last_line.empty()) {
            last_line = "ready (Tab: complete, Esc: close)";
        }
        return "[CONSOLE] > " + console_ui.input + "_ | " + last_line;
    }

    const auto& wi = engine.loaded_world_info();
    const std::string map_name =
        (engine.has_loaded_world() && !wi.map_name.empty()) ? wi.map_name : "<no map>";
    const char* mode = engine.is_noclip() ? "NOCLIP" : "WALK";
    const int fps_int =
        (std::isfinite(fps) && fps > 0.0f) ? static_cast<int>(std::lround(fps)) : 0;
    const gsr::f32 raw_speed = engine.player().horizontal_speed_ups();
    const int speed_ups =
        (std::isfinite(raw_speed) && raw_speed > 0.0f) ? static_cast<int>(std::lround(raw_speed)) : 0;

    std::string title = "GoldSrc Reborn v0.4.0 | " + map_name + " | " + mode +
                        " | " + std::to_string(fps_int) + " FPS | " +
                        std::to_string(speed_ups) + " ups";
    if (engine.is_pvs_culling_active()) {
        title += " | PVS " + std::to_string(wi.visible_batch_count) + "/" +
                 std::to_string(wi.batch_count);
    }
    if (engine.cvars().get_bool("cl_showpos", false)) {
        title += " | " + engine.format_showpos(cam.yaw, cam.pitch);
    }
    return title;
}

#endif // GSR_DESKTOP_HAS_WINDOW

#if defined(_WIN32)

struct Win32AppState {
    gsr::runtime::Engine* engine = nullptr;
    HWND hwnd = nullptr;
    bool running = true;
    bool dragging = false;
    bool title_dirty = true;
    int last_mouse_x = 0;
    int last_mouse_y = 0;
    CameraState cam{};
    ConsoleUiState console_ui{};
};

std::wstring utf8_to_wide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8,
        0,
        utf8.data(),
        static_cast<int>(utf8.size()),
        nullptr,
        0
    );
    if (needed <= 0) {
        return std::wstring(utf8.begin(), utf8.end());
    }
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    (void)MultiByteToWideChar(
        CP_UTF8,
        0,
        utf8.data(),
        static_cast<int>(utf8.size()),
        wide.data(),
        needed
    );
    return wide;
}

void update_win32_title(Win32AppState& state, gsr::f32 fps) {
    if (!state.hwnd || !state.engine) {
        return;
    }
    const std::string title = format_window_title(*state.engine, state.cam, state.console_ui, fps);
    const std::wstring wide = utf8_to_wide(title);
    SetWindowTextW(state.hwnd, wide.c_str());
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
                const UINT path_len = DragQueryFileW(hdrop, 0, nullptr, 0);
                if (path_len > 0) {
                    std::wstring file_buf(static_cast<std::size_t>(path_len) + 1u, L'\0');
                    if (DragQueryFileW(hdrop, 0, file_buf.data(), path_len + 1u) > 0) {
                        file_buf.resize(path_len);
                        const std::filesystem::path dropped(file_buf);
                        auto res = state->engine->load_bsp_file(dropped);
                        if (res) {
                            state->title_dirty = true;
                        } else {
                            const std::wstring err_msg =
                                utf8_to_wide("Could not load BSP map:\n" + res.error().message);
                            MessageBoxW(
                                hwnd,
                                err_msg.c_str(),
                                L"GoldSrc Reborn v0.4.0",
                                MB_ICONWARNING | MB_OK
                            );
                        }
                    }
                }
                DragFinish(hdrop);
            }
            return 0;
        case WM_KEYDOWN:
            if (state) {
                const bool is_repeat = (lparam & 0x40000000) != 0;
                if (wparam == VK_OEM_3) {
                    if (!is_repeat) {
                        state->console_ui.open = !state->console_ui.open;
                        state->console_ui.dirty = true;
                        if (state->console_ui.open && state->dragging) {
                            state->dragging = false;
                            ReleaseCapture();
                        }
                    }
                    return 0;
                }
                if (state->console_ui.open) {
                    if (wparam == VK_ESCAPE) {
                        state->console_ui.open = false;
                        state->console_ui.dirty = true;
                    } else if (wparam == VK_RETURN && state->engine) {
                        console_submit(*state->engine, state->console_ui);
                    } else if (wparam == VK_BACK) {
                        console_backspace(state->console_ui);
                    } else if (wparam == VK_UP) {
                        console_history_prev(state->console_ui);
                    } else if (wparam == VK_DOWN) {
                        console_history_next(state->console_ui);
                    } else if (wparam == VK_TAB && state->engine) {
                        console_tab_complete(*state->engine, state->console_ui);
                    }
                    return 0;
                }
                if (wparam == VK_ESCAPE && !is_repeat) {
                    state->running = false;
                    PostQuitMessage(0);
                } else if (wparam == 'F' && !is_repeat && state->engine) {
                    state->engine->execute_command("toggle r_fullbright");
                    state->title_dirty = true;
                } else if (wparam == 'V' && !is_repeat && state->engine) {
                    state->engine->execute_command("noclip");
                    state->title_dirty = true;
                }
            }
            return 0;
        case WM_CHAR:
            if (state && state->console_ui.open) {
                if (wparam == L'`' || wparam == L'~') {
                    return 0;
                }
                if (wparam >= 32u && wparam <= 126u) {
                    console_append_char(state->console_ui, static_cast<char>(wparam));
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
                state->cam.yaw += static_cast<gsr::f32>(dx) * 0.0055f;
                state->cam.pitch = std::clamp(
                    state->cam.pitch - static_cast<gsr::f32>(dy) * 0.0055f,
                    -1.50f,
                    1.50f
                );
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

int run_win32_windowed(
    gsr::runtime::EngineConfig config,
    const std::vector<std::string>& startup_commands
) {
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
        L"GoldSrc Reborn v0.4.0 — Vulkan",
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
        const std::wstring err_msg =
            utf8_to_wide("Failed to initialize Vulkan graphics:\n" + init_res.error().message);
        MessageBoxW(
            hwnd,
            err_msg.c_str(),
            L"GoldSrc Reborn v0.4.0",
            MB_ICONERROR | MB_OK
        );
        DestroyWindow(hwnd);
        return 1;
    }
    state.engine = &engine;

    execute_startup_commands(engine, startup_commands);
    (void)engine.consume_spawn_reset(state.cam.yaw, state.cam.pitch);
    state.title_dirty = true;

    const auto start_time = std::chrono::steady_clock::now();
    auto last_time = start_time;
    auto last_hud_time = start_time;
    int hud_frames = 0;
    gsr::f32 current_fps = 0.0f;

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

        if (engine.consume_spawn_reset(state.cam.yaw, state.cam.pitch)) {
            state.title_dirty = true;
        }

        const auto now = std::chrono::steady_clock::now();
        const float elapsed = std::chrono::duration<float>(now - start_time).count();
        const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
        last_time = now;

        gsr::physics::MoveCommand cmd{};
        cmd.yaw = state.cam.yaw;
        cmd.pitch = state.cam.pitch;

        if (!state.console_ui.open && GetForegroundWindow() == hwnd) {
            auto key_down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
            cmd.forward = (key_down('W') || key_down(VK_UP) ? 1.0f : 0.0f) -
                          (key_down('S') || key_down(VK_DOWN) ? 1.0f : 0.0f);
            cmd.right   = (key_down('D') || key_down(VK_RIGHT) ? 1.0f : 0.0f) -
                          (key_down('A') || key_down(VK_LEFT) ? 1.0f : 0.0f);
            cmd.up      = (key_down(VK_SPACE) || key_down('E') ? 1.0f : 0.0f) -
                          (key_down(VK_CONTROL) || key_down('Q') ? 1.0f : 0.0f);
            cmd.jump    = key_down(VK_SPACE);
            cmd.crouch  = key_down(VK_CONTROL) || key_down('C');
            cmd.sprint  = key_down(VK_SHIFT);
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
        const bool periodic_hud = (hud_elapsed >= 0.25f);
        if (periodic_hud) {
            current_fps = static_cast<gsr::f32>(hud_frames) / hud_elapsed;
            hud_frames = 0;
            last_hud_time = now;
        }
        if (periodic_hud || state.console_ui.dirty || state.title_dirty) {
            update_win32_title(state, current_fps);
            state.console_ui.dirty = false;
            state.title_dirty = false;
        }
    }

    state.engine = nullptr;
    engine.shutdown();
    DestroyWindow(hwnd);
    return 0;
}

#elif defined(GSR_HAS_X11) && GSR_HAS_X11

void update_x11_title(
    Display* dpy,
    Window win,
    const gsr::runtime::Engine& engine,
    const CameraState& cam,
    const ConsoleUiState& console_ui,
    gsr::f32 fps
) {
    const std::string title = format_window_title(engine, cam, console_ui, fps);
    XStoreName(dpy, win, title.c_str());
    XFlush(dpy);
}

int run_x11_windowed(
    gsr::runtime::EngineConfig config,
    const std::vector<std::string>& startup_commands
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
        execute_startup_commands(engine, startup_commands);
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

    XStoreName(dpy, win, "GoldSrc Reborn v0.4.0 — Vulkan");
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

    execute_startup_commands(engine, startup_commands);

    CameraState cam{};
    ConsoleUiState console_ui{};
    (void)engine.consume_spawn_reset(cam.yaw, cam.pitch);

    bool running = true;
    bool dragging = false;
    bool title_dirty = true;
    bool k_w = false, k_s = false, k_a = false, k_d = false, k_sp = false, k_ctrl = false, k_sh = false;
    int last_x = 0;
    int last_y = 0;
    gsr::u32 last_win_w = kInitWidth;
    gsr::u32 last_win_h = kInitHeight;
    unsigned int last_repeat_keycode = 0u;
    Time last_repeat_time = 0;

    const auto start_time = std::chrono::steady_clock::now();
    auto last_time = start_time;
    auto last_hud_time = start_time;
    int hud_frames = 0;
    gsr::f32 current_fps = 0.0f;

    while (running) {
        while (XPending(dpy) > 0) {
            XEvent ev{};
            XNextEvent(dpy, &ev);
            if (ev.type == ClientMessage && static_cast<Atom>(ev.xclient.data.l[0]) == wm_delete) {
                running = false;
            } else if (ev.type == KeyPress) {
                const bool is_repeat =
                    (ev.xkey.keycode == last_repeat_keycode && ev.xkey.time == last_repeat_time);
                char text_buf[16]{};
                KeySym sym = NoSymbol;
                const int text_len = XLookupString(
                    &ev.xkey,
                    text_buf,
                    static_cast<int>(sizeof(text_buf) - 1),
                    &sym,
                    nullptr
                );
                if (sym == NoSymbol) {
                    sym = XLookupKeysym(&ev.xkey, 0);
                }

                if (sym == XK_grave || sym == XK_asciitilde) {
                    if (!is_repeat) {
                        console_ui.open = !console_ui.open;
                        console_ui.dirty = true;
                        if (console_ui.open) {
                            k_w = k_s = k_a = k_d = k_sp = k_ctrl = k_sh = false;
                            dragging = false;
                        }
                    }
                } else if (console_ui.open) {
                    if (sym == XK_Escape) {
                        if (!is_repeat) {
                            console_ui.open = false;
                            console_ui.dirty = true;
                        }
                    } else if (sym == XK_Return || sym == XK_KP_Enter) {
                        console_submit(engine, console_ui);
                    } else if (sym == XK_BackSpace) {
                        console_backspace(console_ui);
                    } else if (sym == XK_Up) {
                        console_history_prev(console_ui);
                    } else if (sym == XK_Down) {
                        console_history_next(console_ui);
                    } else if (sym == XK_Tab) {
                        console_tab_complete(engine, console_ui);
                    } else if (text_len > 0) {
                        for (int bi = 0; bi < text_len; ++bi) {
                            const unsigned char ch = static_cast<unsigned char>(text_buf[bi]);
                            if (ch >= 32u && ch <= 126u && ch != '`' && ch != '~') {
                                console_append_char(console_ui, static_cast<char>(ch));
                            }
                        }
                    }
                } else {
                    if (sym == XK_Escape && !is_repeat) {
                        running = false;
                    } else if ((sym == XK_f || sym == XK_F) && !is_repeat) {
                        engine.execute_command("toggle r_fullbright");
                        title_dirty = true;
                    } else if ((sym == XK_v || sym == XK_V) && !is_repeat) {
                        engine.execute_command("noclip");
                        title_dirty = true;
                    }
                    if (sym == XK_w || sym == XK_W || sym == XK_Up) k_w = true;
                    if (sym == XK_s || sym == XK_S || sym == XK_Down) k_s = true;
                    if (sym == XK_a || sym == XK_A || sym == XK_Left) k_a = true;
                    if (sym == XK_d || sym == XK_D || sym == XK_Right) k_d = true;
                    if (sym == XK_space || sym == XK_e || sym == XK_E) k_sp = true;
                    if (sym == XK_Control_L || sym == XK_Control_R || sym == XK_c || sym == XK_C ||
                        sym == XK_q || sym == XK_Q) {
                        k_ctrl = true;
                    }
                    if (sym == XK_Shift_L || sym == XK_Shift_R) k_sh = true;
                }
            } else if (ev.type == KeyRelease) {
                if (XEventsQueued(dpy, QueuedAfterReading) > 0) {
                    XEvent next_ev{};
                    XPeekEvent(dpy, &next_ev);
                    if (next_ev.type == KeyPress &&
                        next_ev.xkey.time == ev.xkey.time &&
                        next_ev.xkey.keycode == ev.xkey.keycode) {
                        last_repeat_keycode = next_ev.xkey.keycode;
                        last_repeat_time = next_ev.xkey.time;
                        continue;
                    }
                }
                const KeySym sym = XLookupKeysym(&ev.xkey, 0);
                if (sym == XK_w || sym == XK_W || sym == XK_Up) k_w = false;
                if (sym == XK_s || sym == XK_S || sym == XK_Down) k_s = false;
                if (sym == XK_a || sym == XK_A || sym == XK_Left) k_a = false;
                if (sym == XK_d || sym == XK_D || sym == XK_Right) k_d = false;
                if (sym == XK_space || sym == XK_e || sym == XK_E) k_sp = false;
                if (sym == XK_Control_L || sym == XK_Control_R || sym == XK_c || sym == XK_C ||
                    sym == XK_q || sym == XK_Q) {
                    k_ctrl = false;
                }
                if (sym == XK_Shift_L || sym == XK_Shift_R) k_sh = false;
            } else if (ev.type == ConfigureNotify) {
                const gsr::u32 new_w = static_cast<gsr::u32>(std::max(0, ev.xconfigure.width));
                const gsr::u32 new_h = static_cast<gsr::u32>(std::max(0, ev.xconfigure.height));
                if (new_w != last_win_w || new_h != last_win_h) {
                    last_win_w = new_w;
                    last_win_h = new_h;
                    engine.resize(new_w, new_h);
                }
            } else if (ev.type == ButtonPress && ev.xbutton.button == Button1) {
                dragging = true;
                last_x = ev.xbutton.x;
                last_y = ev.xbutton.y;
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
                dragging = false;
            } else if (ev.type == MotionNotify && dragging) {
                const int dx = ev.xmotion.x - last_x;
                const int dy = ev.xmotion.y - last_y;
                last_x = ev.xmotion.x;
                last_y = ev.xmotion.y;
                cam.yaw += static_cast<gsr::f32>(dx) * 0.0055f;
                cam.pitch = std::clamp(cam.pitch - static_cast<gsr::f32>(dy) * 0.0055f, -1.50f, 1.50f);
            }
        }

        if (!running) {
            break;
        }

        if (engine.consume_spawn_reset(cam.yaw, cam.pitch)) {
            title_dirty = true;
        }

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
        last_time = now;

        gsr::physics::MoveCommand cmd{};
        cmd.yaw = cam.yaw;
        cmd.pitch = cam.pitch;
        if (!console_ui.open) {
            cmd.forward = (k_w ? 1.0f : 0.0f) - (k_s ? 1.0f : 0.0f);
            cmd.right   = (k_d ? 1.0f : 0.0f) - (k_a ? 1.0f : 0.0f);
            cmd.up      = (k_sp ? 1.0f : 0.0f) - (k_ctrl ? 1.0f : 0.0f);
            cmd.jump    = k_sp;
            cmd.crouch  = k_ctrl;
            cmd.sprint  = k_sh;
        }
        engine.step_player(cmd, dt);

        gsr::rhi::FrameInput frame{};
        frame.time_seconds = std::chrono::duration<float>(now - start_time).count();
        frame.camera_yaw = cam.yaw;
        frame.camera_pitch = cam.pitch;
        frame.use_free_camera = engine.has_loaded_world();
        frame.camera_position = engine.player().eye_position_yup();

        if (!engine.render_frame(frame)) {
            break;
        }

        ++hud_frames;
        const float hud_elapsed = std::chrono::duration<float>(now - last_hud_time).count();
        const bool periodic_hud = (hud_elapsed >= 0.25f);
        if (periodic_hud) {
            current_fps = static_cast<gsr::f32>(hud_frames) / hud_elapsed;
            hud_frames = 0;
            last_hud_time = now;
        }
        if (periodic_hud || console_ui.dirty || title_dirty) {
            update_x11_title(dpy, win, engine, cam, console_ui, current_fps);
            console_ui.dirty = false;
            title_dirty = false;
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
    std::vector<std::string> startup_commands;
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
        } else if (arg.starts_with("+")) {
            std::string cmd(arg.substr(1));
            while (i + 1 < argc) {
                const std::string_view next(argv[i + 1]);
                if (is_cli_option_token(next)) {
                    break;
                }
                if (!cmd.empty()) {
                    cmd.push_back(' ');
                }
                cmd += quote_console_arg(next);
                ++i;
            }
            if (!cmd.empty()) {
                startup_commands.push_back(std::move(cmd));
            } else {
                gsr::core::log_warn("Desktop", "Ignoring empty '+' console command argument.");
            }
        } else if (!arg.starts_with("-") && config.initial_map_path.empty()) {
            config.initial_map_path = std::string(arg);
        } else {
            gsr::core::log_warn("Desktop", "Ignoring unknown argument: " + std::string(arg));
        }
    }

    if (!headless) {
#if defined(_WIN32)
        return run_win32_windowed(std::move(config), startup_commands);
#elif defined(GSR_HAS_X11) && GSR_HAS_X11
        return run_x11_windowed(std::move(config), startup_commands);
#endif
    }

    gsr::runtime::Engine engine;
    auto init_res = engine.initialize(config);
    if (!init_res) {
        gsr::core::log_error("Desktop", "Failed to initialize engine: " + init_res.error().message);
        return 1;
    }

    execute_startup_commands(engine, startup_commands);
    engine.tick_once();
    engine.shutdown();
    return 0;
}
