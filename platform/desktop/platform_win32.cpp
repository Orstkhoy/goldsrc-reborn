#include "desktop_common.hpp"

#if defined(_WIN32)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include <windows.h>
#include <mmsystem.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>

namespace gsr::desktop {

struct Win32AppState {
    gsr::runtime::Engine* engine = nullptr;
    HWND hwnd = nullptr;
    bool running = true;
    bool minimized = false;
    bool is_fullscreen = false;
    DWORD saved_style = 0;
    DWORD saved_ex_style = 0;
    RECT saved_rect{};
    int applied_width = 1280;
    int applied_height = 720;
    bool want_mouse_lock = false;
    bool mouse_locked = false;
    bool cursor_hidden = false;
    bool raw_input_active = false;
    int raw_dx = 0;
    int raw_dy = 0;
    bool suppress_next_chat_char = false;
    bool suppress_next_fire = false;
    int team_menu_selected = 1;
    int last_team_choice = 2;
    CameraInputState cam{};
    DesktopMenuController menu{};
};

void apply_win32_fullscreen(
    HWND hwnd,
    bool want_fullscreen,
    bool& is_fullscreen,
    DWORD& saved_style,
    DWORD& saved_ex_style,
    RECT& saved_rect,
    bool mouse_locked
) {
    if (!hwnd || is_fullscreen == want_fullscreen) {
        return;
    }
    if (want_fullscreen) {
        saved_style = static_cast<DWORD>(GetWindowLongW(hwnd, GWL_STYLE));
        saved_ex_style = static_cast<DWORD>(GetWindowLongW(hwnd, GWL_EXSTYLE));
        GetWindowRect(hwnd, &saved_rect);

        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
            const RECT& rc = mi.rcMonitor;
            SetWindowLongW(hwnd, GWL_STYLE, static_cast<LONG>(WS_POPUP | WS_VISIBLE));
            SetWindowLongW(
                hwnd,
                GWL_EXSTYLE,
                static_cast<LONG>(saved_ex_style & ~static_cast<DWORD>(
                    WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE
                ))
            );
            SetWindowPos(
                hwnd,
                HWND_TOP,
                rc.left,
                rc.top,
                rc.right - rc.left,
                rc.bottom - rc.top,
                SWP_FRAMECHANGED | SWP_NOOWNERZORDER
            );
            is_fullscreen = true;
        }
    } else {
        const DWORD restore_style = saved_style ? saved_style : static_cast<DWORD>(WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowLongW(hwnd, GWL_STYLE, static_cast<LONG>(restore_style));
        SetWindowLongW(hwnd, GWL_EXSTYLE, static_cast<LONG>(saved_ex_style));
        const int w = std::max(320, static_cast<int>(saved_rect.right - saved_rect.left));
        const int h = std::max(240, static_cast<int>(saved_rect.bottom - saved_rect.top));
        SetWindowPos(
            hwnd,
            HWND_NOTOPMOST,
            saved_rect.left,
            saved_rect.top,
            w,
            h,
            SWP_FRAMECHANGED | SWP_NOOWNERZORDER
        );
        is_fullscreen = false;
    }
    if (mouse_locked) {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
        ClientToScreen(hwnd, &tl);
        ClientToScreen(hwnd, &br);
        RECT clip{tl.x, tl.y, br.x, br.y};
        ClipCursor(&clip);
    }
}

void apply_win32_resolution(HWND hwnd, int w, int h) {
    if (!hwnd) {
        return;
    }
    const int clamped_w = std::clamp(w, 320, 7680);
    const int clamped_h = std::clamp(h, 240, 4320);
    RECT rc{0, 0, clamped_w, clamped_h};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    SetWindowPos(
        hwnd,
        nullptr,
        0,
        0,
        rc.right - rc.left,
        rc.bottom - rc.top,
        SWP_NOMOVE | SWP_NOZORDER
    );
}

void set_win32_mouse_lock(Win32AppState& state, bool lock) {
    if (state.mouse_locked == lock) return;
    state.mouse_locked = lock;
    state.raw_dx = 0;
    state.raw_dy = 0;
    if (lock && state.hwnd) {
        RECT rc{};
        GetClientRect(state.hwnd, &rc);
        POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
        ClientToScreen(state.hwnd, &tl);
        ClientToScreen(state.hwnd, &br);
        RECT clip{tl.x, tl.y, br.x, br.y};
        ClipCursor(&clip);
        if (!state.raw_input_active) {
            SetCursorPos((tl.x + br.x) / 2, (tl.y + br.y) / 2);
        }
        if (!state.cursor_hidden) {
            ShowCursor(FALSE);
            state.cursor_hidden = true;
        }
    } else {
        ClipCursor(nullptr);
        if (state.cursor_hidden) {
            ShowCursor(TRUE);
            state.cursor_hidden = false;
        }
    }
}

std::filesystem::path browse_win32_folder(HWND owner) {
    const HRESULT hr_com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool com_init = SUCCEEDED(hr_com);

    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = L"Select your Half-Life /valve/ (or Half-Life install) folder";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    std::filesystem::path out;
    if (pidl) {
        wchar_t path_buf[MAX_PATH]{};
        if (SHGetPathFromIDListW(pidl, path_buf)) {
            out = std::filesystem::path(path_buf);
        }
        CoTaskMemFree(pidl);
    }
    if (com_init) {
        CoUninitialize();
    }
    return out;
}

void update_win32_title(Win32AppState& state, int fps, bool shift_held = false) {
    if (!state.hwnd || !state.engine) return;
    const std::string title = build_desktop_window_title(*state.engine, fps, shift_held);
    SetWindowTextA(state.hwnd, title.c_str());
}

LRESULT CALLBACK win32_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    auto* state = reinterpret_cast<Win32AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CLOSE:
        case WM_DESTROY:
            if (state) {
                state->running = false;
                PostQuitMessage(0);
            }
            return 0;
        case WM_SIZE:
            if (state && state->engine) {
                const gsr::u32 w = static_cast<gsr::u32>(LOWORD(lparam));
                const gsr::u32 h = static_cast<gsr::u32>(HIWORD(lparam));
                if (wparam == SIZE_MINIMIZED || w == 0 || h == 0) {
                    state->minimized = true;
                    state->want_mouse_lock = false;
                    set_win32_mouse_lock(*state, false);
                    state->engine->set_scoreboard_visible(false);
                    state->engine->set_voice_push_to_talk(false);
                } else {
                    state->minimized = false;
                    state->engine->resize(w, h);
                    if (state->mouse_locked) {
                        RECT rc{};
                        GetClientRect(hwnd, &rc);
                        POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
                        ClientToScreen(hwnd, &tl);
                        ClientToScreen(hwnd, &br);
                        RECT clip{tl.x, tl.y, br.x, br.y};
                        ClipCursor(&clip);
                    }
                }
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
                        state->menu.open = false;
                        state->want_mouse_lock = true;
                        state->menu.sync_to_engine(*state->engine);
                        update_win32_title(*state, 60);
                    } else {
                        MessageBoxA(
                            hwnd,
                            ("Could not load BSP map:\n" + res.error().message).c_str(),
                            "GoldSrc Reborn " GSR_VERSION_LABEL,
                            MB_ICONWARNING | MB_OK
                        );
                    }
                }
                DragFinish(hdrop);
            }
            return 0;
        case WM_SYSKEYDOWN:
            if (state && state->engine) {
                const bool is_repeat = (lparam & 0x40000000L) != 0;
                if (wparam == VK_RETURN && (lparam & (1 << 29)) != 0) {
                    if (!is_repeat) {
                        const bool fs = !state->engine->console().get_bool("r_fullscreen", false);
                        state->engine->console().set_cvar("r_fullscreen", fs ? "1" : "0");
                        (void)save_desktop_settings(*state->engine);
                        if (state->menu.open) {
                            state->menu.sync_to_engine(*state->engine);
                        }
                    }
                    return 0;
                }
                if (wparam == VK_MENU && !is_repeat && !state->menu.open &&
                    !state->engine->is_console_overlay_open() && !is_gameplay_overlay_open(*state->engine)) {
                    if (state->engine->handle_key_event("alt", true)) {
                        return 0;
                    }
                }
            }
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        case WM_SYSKEYUP:
            if (state && state->engine && wparam == VK_MENU) {
                (void)state->engine->handle_key_event("alt", false);
            }
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        case WM_KEYDOWN:
            if (state && state->engine) {
                if (state->engine->is_any_vgui_dialog_open() || state->engine->invite_toast().visible) {
                    const bool is_esc = (wparam == VK_ESCAPE);
                    if (state->engine->options_dialog().visible && state->engine->options_dialog().capturing_bind_row >= 0 && !is_esc) {
                        std::string bk;
                        if (wparam >= 'A' && wparam <= 'Z') bk.assign(1, static_cast<char>(wparam - 'A' + 'a'));
                        else if (wparam >= '0' && wparam <= '9') bk.assign(1, static_cast<char>(wparam));
                        else if (wparam == VK_SPACE) bk = "space";
                        else if (wparam == VK_SHIFT || wparam == VK_LSHIFT || wparam == VK_RSHIFT) bk = "shift";
                        else if (wparam == VK_CONTROL || wparam == VK_LCONTROL || wparam == VK_RCONTROL) bk = "ctrl";
                        else if (wparam == VK_TAB) bk = "tab";
                        if (!bk.empty()) { (void)state->engine->handle_vgui_dialog_bind_capture(bk); (void)save_desktop_settings(*state->engine); }
                        return 0;
                    }
                    const bool is_ent = (wparam == VK_RETURN);
                    const bool is_bs  = (wparam == VK_BACK);
                    const bool is_f1  = (wparam == VK_F1);
                    const bool is_f2  = (wparam == VK_F2);
                    if (is_esc || is_ent || is_bs || is_f1 || is_f2) {
                        bool started = false;
                        if (state->engine->handle_vgui_dialog_key(is_esc, is_ent, is_bs, is_f1, is_f2, started)) {
                            if (started) {
                                state->menu.open = false;
                                if (state->engine->has_loaded_world()) state->want_mouse_lock = true;
                            }
                            return 0;
                        }
                    } else if (state->engine->options_dialog().visible && state->engine->options_dialog().focused_field == 0) {
                        auto& od = state->engine->options_dialog();
                        const int max_r = std::max(0, gsr::ui::options_tab_row_count(od, od.active_tab) - 1);
                        if (wparam == VK_UP) { od.selected_row = std::max(0, od.selected_row - 1); return 0; }
                        if (wparam == VK_DOWN) { od.selected_row = std::min(max_r, od.selected_row + 1); return 0; }
                        if (wparam == VK_LEFT) { state->engine->adjust_options_dialog_row(od.selected_row, -1); return 0; }
                        if (wparam == VK_RIGHT) { state->engine->adjust_options_dialog_row(od.selected_row, +1); return 0; }
                    }
                }
                const bool is_repeat = (lparam & 0x40000000L) != 0;
                if (wparam == VK_F11) {
                    if (!is_repeat) {
                        const bool fs = !state->engine->console().get_bool("r_fullscreen", false);
                        state->engine->console().set_cvar("r_fullscreen", fs ? "1" : "0");
                        (void)save_desktop_settings(*state->engine);
                        if (state->menu.open) {
                            state->menu.sync_to_engine(*state->engine);
                        }
                    }
                    return 0;
                }
                if (wparam == VK_OEM_3) { // '`' / '~' toggle 2D Vulkan Console overlay
                    if (!is_repeat) {
                        state->engine->toggle_console_overlay();
                        if (state->engine->is_console_overlay_open()) {
                            state->want_mouse_lock = false;
                            set_win32_mouse_lock(*state, false);
                            state->engine->set_scoreboard_visible(false);
                        }
                    }
                    return 0;
                }
                auto win32_vk_to_goldsrc_key = [](WPARAM vk) -> std::string {
                    if (vk >= 'A' && vk <= 'Z') return std::string(1, static_cast<char>(vk - 'A' + 'a'));
                    if (vk >= '0' && vk <= '9') return std::string(1, static_cast<char>(vk));
                    if (vk >= VK_F1 && vk <= VK_F12) return "f" + std::to_string(static_cast<int>(vk - VK_F1 + 1));
                    switch (vk) {
                        case VK_SPACE:    return "space";
                        case VK_TAB:      return "tab";
                        case VK_RETURN:   return "enter";
                        case VK_BACK:     return "backspace";
                        case VK_UP:       return "uparrow";
                        case VK_DOWN:     return "downarrow";
                        case VK_LEFT:     return "leftarrow";
                        case VK_RIGHT:    return "rightarrow";
                        case VK_SHIFT:
                        case VK_LSHIFT:
                        case VK_RSHIFT:   return "shift";
                        case VK_CONTROL:
                        case VK_LCONTROL:
                        case VK_RCONTROL: return "ctrl";
                        case VK_MENU:
                        case VK_LMENU:
                        case VK_RMENU:    return "alt";
                        case VK_INSERT:   return "ins";
                        case VK_DELETE:   return "del";
                        case VK_NEXT:     return "pgdn";
                        case VK_PRIOR:    return "pgup";
                        case VK_HOME:     return "home";
                        case VK_END:      return "end";
                        case VK_OEM_4:    return "[";
                        case VK_OEM_6:    return "]";
                        case VK_OEM_1:    return ";";
                        case VK_OEM_7:    return "'";
                        case VK_OEM_COMMA:  return ",";
                        case VK_OEM_PERIOD: return ".";
                        case VK_OEM_2:    return "/";
                        case VK_OEM_5:    return "\\";
                        case VK_OEM_MINUS: return "-";
                        case VK_OEM_PLUS:  return "=";
                        default:          return {};
                    }
                };
                if (state->engine->is_console_overlay_open()) {
                    if (wparam == VK_ESCAPE) {
                        if (!is_repeat) {
                            state->engine->toggle_console_overlay();
                        }
                    } else if (wparam == VK_RETURN) {
                        if (!is_repeat) {
                            state->engine->console_submit_input();
                        }
                    } else if (wparam == VK_BACK) {
                        state->engine->console_backspace();
                    } else if (wparam == VK_TAB) {
                        if (!is_repeat) state->engine->console_autocomplete_input();
                    } else if (wparam == VK_PRIOR) {
                        state->engine->console_scroll(5);
                    } else if (wparam == VK_NEXT) {
                        state->engine->console_scroll(-5);
                    } else if (wparam == VK_UP) {
                        state->engine->console_history_navigate(-1);
                    } else if (wparam == VK_DOWN) {
                        state->engine->console_history_navigate(1);
                    }
                    return 0;
                }
                if (state->menu.open) {
                    if (wparam == VK_ESCAPE) {
                        if (!is_repeat) {
                            if (state->menu.handle_escape(*state->engine)) {
                                state->want_mouse_lock = true;
                            }
                        }
                    } else if (wparam == VK_UP) {
                        --state->menu.selected;
                        state->menu.sync_to_engine(*state->engine);
                    } else if (wparam == VK_DOWN) {
                        ++state->menu.selected;
                        state->menu.sync_to_engine(*state->engine);
                    } else if (wparam == VK_LEFT) {
                        state->menu.adjust_selected(*state->engine, -1);
                    } else if (wparam == VK_RIGHT) {
                        state->menu.adjust_selected(*state->engine, 1);
                    } else if (wparam == VK_RETURN && !is_repeat) {
                        if (state->menu.activate_selected(*state->engine, state->cam,
                                                          [hwnd]() { return browse_win32_folder(hwnd); })) {
                            state->running = false;
                            PostQuitMessage(0);
                        } else if (!state->menu.open && state->engine->has_loaded_world()) {
                            state->want_mouse_lock = true;
                        }
                    }
                    return 0;
                }
                if (state->engine->is_buy_menu_open()) {
                    if (wparam == VK_ESCAPE || wparam == 'B') {
                        if (!is_repeat) state->engine->buy_menu_close();
                    } else if (wparam == VK_UP) {
                        state->engine->buy_menu_move(-1);
                    } else if (wparam == VK_DOWN) {
                        state->engine->buy_menu_move(1);
                    } else if (wparam == VK_RETURN && !is_repeat) {
                        (void)state->engine->buy_menu_confirm();
                    } else if (wparam >= '0' && wparam <= '8' && !is_repeat) {
                        (void)state->engine->buy_menu_select_number(static_cast<int>(wparam - '0'));
                    }
                    return 0;
                }
                if (state->engine->is_team_menu_open()) {
                    auto apply_team_opt = [&](int opt) {
                        state->engine->team_menu_select(opt);
                        if (opt == 1 || opt == 2) state->last_team_choice = opt;
                        else if (opt == 5) state->last_team_choice = (state->last_team_choice == 1) ? 2 : 1;
                    };
                    if (wparam == VK_ESCAPE || wparam == 'M') {
                        if (!is_repeat) state->engine->team_menu_close();
                    } else if (wparam == VK_UP) {
                        state->engine->team_menu_move(-1);
                        state->team_menu_selected = (state->team_menu_selected + 3) % 4;
                    } else if (wparam == VK_DOWN) {
                        state->engine->team_menu_move(1);
                        state->team_menu_selected = (state->team_menu_selected + 1) % 4;
                    } else if (wparam == '1' && !is_repeat) {
                        apply_team_opt(1);
                    } else if (wparam == '2' && !is_repeat) {
                        apply_team_opt(2);
                    } else if (wparam == '5' && !is_repeat) {
                        apply_team_opt(5);
                    } else if (wparam == '6' && !is_repeat) {
                        apply_team_opt(6);
                    } else if (wparam == VK_RETURN && !is_repeat) {
                        apply_team_opt(team_menu_option_for_index(state->team_menu_selected));
                    }
                    return 0;
                }
                if (state->engine->is_class_menu_open()) {
                    if (wparam == VK_ESCAPE && !is_repeat) {
                        state->engine->class_menu_close();
                    } else if (wparam == VK_UP) {
                        state->engine->class_menu_move(-1);
                    } else if (wparam == VK_DOWN) {
                        state->engine->class_menu_move(1);
                    } else if (wparam == VK_RETURN && !is_repeat) {
                        state->engine->class_menu_select(state->engine->active_class_menu_selection() + 1);
                    } else if (wparam >= '0' && wparam <= '5' && !is_repeat) {
                        if (wparam == '0') state->engine->class_menu_close();
                        else state->engine->class_menu_select(static_cast<int>(wparam - '0'));
                    }
                    return 0;
                }
                if (state->engine->is_radio_menu_open()) {
                    if ((wparam == VK_ESCAPE || wparam == '0') && !is_repeat) {
                        state->engine->radio_menu_close();
                    } else if (wparam == VK_UP) {
                        state->engine->radio_menu_move(-1);
                    } else if (wparam == VK_DOWN) {
                        state->engine->radio_menu_move(1);
                    } else if (wparam == VK_RETURN && !is_repeat) {
                        (void)state->engine->radio_menu_select(state->engine->active_radio_menu_selection() + 1);
                    } else if (wparam >= '1' && wparam <= '9' && !is_repeat) {
                        (void)state->engine->radio_menu_select(static_cast<int>(wparam - '0'));
                    }
                    return 0;
                }
                if (state->engine->is_chat_input_open()) {
                    if (wparam == VK_ESCAPE) {
                        state->engine->chat_input_cancel();
                        state->suppress_next_chat_char = false;
                    } else if (wparam == VK_RETURN) {
                        state->engine->chat_input_submit();
                        state->suppress_next_chat_char = false;
                    } else if (wparam == VK_BACK) {
                        state->engine->chat_input_backspace();
                    }
                    return 0;
                }
                if (wparam == VK_ESCAPE) {
                    if (!is_repeat) {
                        state->want_mouse_lock = false;
                        set_win32_mouse_lock(*state, false);
                        state->engine->clear_held_key_binds();
                        state->menu.open = true;
                        state->menu.selected = 0;
                        state->menu.sync_to_engine(*state->engine);
                    }
                    return 0;
                }
                const std::string gkey = win32_vk_to_goldsrc_key(wparam);
                const bool has_bind = !gkey.empty() && !state->engine->get_key_binding(gkey).empty();
                if (has_bind) {
                    if (!is_repeat) {
                        (void)state->engine->handle_key_event(gkey, true);
                        if (state->engine->is_team_menu_open()) {
                            state->team_menu_selected = (state->last_team_choice == 1) ? 0 : 1;
                        }
                        if (state->engine->is_chat_input_open()) {
                            state->suppress_next_chat_char = true;
                        }
                    }
                } else if (!is_repeat) {
                    if (wparam == VK_F4) {
                        state->engine->toggle_ai_debug_studio();
                    } else if (wparam == 'P') {
                        const bool pvs = !state->engine->console().get_bool("r_pvs", true);
                        state->engine->console().set_cvar("r_pvs", pvs ? "1" : "0");
                    } else if (wparam == VK_F7) {
                        const int rm = (static_cast<int>(state->engine->console().get_float("vm_rot_mode", 1.0f)) + 1) % 6;
                        state->engine->console().set_cvar("vm_rot_mode", std::to_string(rm));
                        state->engine->console().set_cvar("vm_debug", "1");
                    } else if (wparam == VK_F8) {
                        state->engine->console().set_cvar("vm_debug", "1");
                        state->engine->execute_command("vm_dump");
                    } else if (wparam == VK_F10) {
                        const auto path = state->engine->capture_bug_report({}, GSR_VERSION_LABEL);
                        state->menu.status_notice = path.empty() ? "FAILED TO SAVE BUG REPORT" : ("SAVED BUG REPORT: " + path.string());
                        state->engine->console().print(state->menu.status_notice);
                        if (state->menu.open) state->menu.sync_to_engine(*state->engine);
                    } else if (wparam == VK_OEM_4) {
                        const float f = std::clamp(state->engine->console().get_float("default_fov", 90.0f) - 5.0f, 60.0f, 120.0f);
                        state->engine->console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                    } else if (wparam == VK_OEM_6) {
                        const float f = std::clamp(state->engine->console().get_float("default_fov", 90.0f) + 5.0f, 60.0f, 120.0f);
                        state->engine->console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                    }
                }
            }
            return 0;
        case WM_KEYUP:
            if (state && state->engine) {
                std::string gkey;
                if (wparam >= 'A' && wparam <= 'Z') gkey.assign(1, static_cast<char>(wparam - 'A' + 'a'));
                else if (wparam >= '0' && wparam <= '9') gkey.assign(1, static_cast<char>(wparam));
                else if (wparam >= VK_F1 && wparam <= VK_F12) gkey = "f" + std::to_string(static_cast<int>(wparam - VK_F1 + 1));
                else {
                    switch (wparam) {
                        case VK_SPACE: gkey = "space"; break;
                        case VK_TAB: gkey = "tab"; break;
                        case VK_RETURN: gkey = "enter"; break;
                        case VK_BACK: gkey = "backspace"; break;
                        case VK_UP: gkey = "uparrow"; break;
                        case VK_DOWN: gkey = "downarrow"; break;
                        case VK_LEFT: gkey = "leftarrow"; break;
                        case VK_RIGHT: gkey = "rightarrow"; break;
                        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: gkey = "shift"; break;
                        case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: gkey = "ctrl"; break;
                        case VK_MENU: case VK_LMENU: case VK_RMENU: gkey = "alt"; break;
                        case VK_INSERT: gkey = "ins"; break;
                        case VK_DELETE: gkey = "del"; break;
                        case VK_NEXT: gkey = "pgdn"; break;
                        case VK_PRIOR: gkey = "pgup"; break;
                        case VK_HOME: gkey = "home"; break;
                        case VK_END: gkey = "end"; break;
                        case VK_OEM_4: gkey = "["; break;
                        case VK_OEM_6: gkey = "]"; break;
                        case VK_OEM_1: gkey = ";"; break;
                        case VK_OEM_7: gkey = "'"; break;
                        case VK_OEM_COMMA: gkey = ","; break;
                        case VK_OEM_PERIOD: gkey = "."; break;
                        case VK_OEM_2: gkey = "/"; break;
                        case VK_OEM_5: gkey = "\\"; break;
                        case VK_OEM_MINUS: gkey = "-"; break;
                        case VK_OEM_PLUS: gkey = "="; break;
                        default: break;
                    }
                }
                if (!gkey.empty()) {
                    (void)state->engine->handle_key_event(gkey, false);
                }
            }
            return 0;
        case WM_CHAR:
            if (state && state->engine && state->menu.open && state->menu.page == DesktopMenuController::Page::Launcher && (state->menu.launcher_add_friend_active || state->menu.launcher_edit_name_active)) {
                if (wparam == '\r') {
                    state->menu.submit_launcher_add_friend(*state->engine);
                } else if (wparam == '\b') {
                    (void)state->menu.handle_launcher_backspace(*state->engine);
                } else if (wparam >= 32u && wparam <= 126u) {
                    (void)state->menu.handle_launcher_char(*state->engine, static_cast<char>(wparam));
                }
                return 0;
            }
            if (state && state->engine && state->engine->is_any_vgui_dialog_open()) {
                if (wparam >= 32u && wparam <= 126u) {
                    (void)state->engine->handle_vgui_dialog_char(static_cast<char>(wparam));
                }
                return 0;
            }
            if (state && state->engine && state->engine->is_console_overlay_open()) {
                if (wparam >= 32u && wparam <= 126u) {
                    const char ch = static_cast<char>(wparam);
                    if (ch != '`' && ch != '~') {
                        state->engine->console_append_char(ch);
                    }
                }
            } else if (state && state->engine && state->engine->is_chat_input_open()) {
                if (state->suppress_next_chat_char) {
                    state->suppress_next_chat_char = false;
                    return 0;
                }
                if (wparam >= 32u && wparam <= 126u) {
                    state->engine->chat_input_append_char(static_cast<char>(wparam));
                }
            }
            return 0;
        case WM_KILLFOCUS:
            if (state) {
                state->want_mouse_lock = false;
                state->suppress_next_chat_char = false;
                set_win32_mouse_lock(*state, false);
                if (state->engine) {
                    state->engine->clear_held_key_binds();
                }
            }
            return 0;
        case WM_NCLBUTTONDOWN:
            if (state) {
                state->want_mouse_lock = false;
                set_win32_mouse_lock(*state, false);
            }
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        case WM_MOUSEWHEEL:
            if (state && state->engine) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
                if (delta != 0) {
                    if (state->engine->is_console_overlay_open()) {
                        state->engine->console_scroll(delta > 0 ? 3 : -3);
                    } else if (state->engine->is_any_vgui_dialog_open() && state->engine->handle_vgui_dialog_wheel(delta > 0 ? 1 : -1)) {
                    } else if (!state->menu.open && !is_gameplay_overlay_open(*state->engine)) {
                        (void)state->engine->handle_mouse_wheel(delta > 0 ? 1 : -1);
                    }
                }
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (state && state->engine && !state->engine->is_console_overlay_open()) {
                RECT crc{};
                GetClientRect(hwnd, &crc);
                const gsr::f32 cw = static_cast<gsr::f32>(std::max<LONG>(1, crc.right - crc.left));
                const gsr::f32 ch = static_cast<gsr::f32>(std::max<LONG>(1, crc.bottom - crc.top));
                const gsr::f32 mx = static_cast<gsr::f32>(GET_X_LPARAM(lparam)) * (std::max(1.0f, state->engine->hud().screen_width()) / cw);
                const gsr::f32 my = static_cast<gsr::f32>(GET_Y_LPARAM(lparam)) * (std::max(1.0f, state->engine->hud().screen_height()) / ch);
                if (state->engine->is_any_vgui_dialog_open() || state->engine->invite_toast().visible) {
                    bool started = false;
                    std::string clip;
                    if (state->engine->handle_vgui_dialog_click(mx, my, started, clip)) {
                        if (!clip.empty()) {
                            copy_text_to_clipboard(clip);
                        }
                        if (started) {
                            state->menu.open = false;
                            save_desktop_settings(*state->engine);
                            if (state->engine->has_loaded_world()) {
                                state->want_mouse_lock = true;
                            }
                        } else {
                            (void)save_desktop_settings(*state->engine);
                        }
                        return 0;
                    }
                }
                if (state->engine->is_any_vgui_dialog_open()) {
                    (void)state->engine->handle_vgui_dialog_mouse_move(mx, my);
                    return 0;
                }
                if (state->menu.open && state->menu.page == DesktopMenuController::Page::Launcher) {
                    if (state->menu.handle_launcher_click(*state->engine, state->cam, [hwnd]() { return browse_win32_folder(hwnd); }, mx, my)) {
                        state->running = false;
                    }
                    return 0;
                }
                if (state->menu.open) {
                    const int hit = state->engine->hud().hit_test_main_menu(
                        state->engine->main_menu_state(),
                        static_cast<gsr::f32>(mx),
                        static_cast<gsr::f32>(my)
                    );
                    if (hit >= 0) {
                        state->menu.selected = hit;
                        if (state->menu.activate_selected(*state->engine, state->cam,
                                                          [hwnd]() { return browse_win32_folder(hwnd); })) {
                            state->running = false;
                            PostQuitMessage(0);
                        } else if (!state->menu.open && state->engine->has_loaded_world()) {
                            state->want_mouse_lock = true;
                        }
                    }
                    return 0;
                }
                if (state->engine->is_gameplay_overlay_open()) {
                    (void)state->engine->handle_cs_overlay_click(static_cast<gsr::f32>(mx), static_cast<gsr::f32>(my));
                    if (!state->engine->is_gameplay_overlay_open() && state->engine->has_loaded_world()) {
                        state->want_mouse_lock = true;
                        state->suppress_next_fire = true;
                    }
                    return 0;
                }
                if (!state->mouse_locked && state->engine->has_loaded_world()) {
                    state->want_mouse_lock = true;
                    state->suppress_next_fire = true;
                    set_win32_mouse_lock(*state, true);
                } else if (state->mouse_locked && state->engine->has_loaded_world()) {
                    (void)state->engine->handle_key_event("mouse1", true);
                }
            }
            return 0;
        case WM_LBUTTONUP:
            if (state && state->engine) {
                if (state->engine->handle_vgui_dialog_mouse_up()) (void)save_desktop_settings(*state->engine);
                state->suppress_next_fire = false;
                (void)state->engine->handle_key_event("mouse1", false);
            }
            return 0;
        case WM_RBUTTONDOWN:
            if (state && state->engine) {
                if (state->engine->is_buy_menu_open()) {
                    (void)state->engine->buy_menu_select_number(0);
                    return 0;
                }
                if (state->mouse_locked && !state->engine->is_console_overlay_open() &&
                    !state->menu.open && !state->engine->is_gameplay_overlay_open()) {
                    (void)state->engine->handle_key_event("mouse2", true);
                }
            }
            return 0;
        case WM_RBUTTONUP:
            if (state && state->engine) {
                (void)state->engine->handle_key_event("mouse2", false);
            }
            return 0;
        case WM_MBUTTONDOWN:
            if (state && state->engine && state->mouse_locked && !state->engine->is_console_overlay_open() &&
                !state->menu.open && !is_gameplay_overlay_open(*state->engine)) {
                (void)state->engine->handle_key_event("mouse3", true);
            }
            return 0;
        case WM_MBUTTONUP:
            if (state && state->engine) {
                (void)state->engine->handle_key_event("mouse3", false);
            }
            return 0;
        case WM_XBUTTONDOWN:
            if (state && state->engine && state->mouse_locked && !state->engine->is_console_overlay_open() &&
                !state->menu.open && !is_gameplay_overlay_open(*state->engine)) {
                const WORD xb = GET_XBUTTON_WPARAM(wparam);
                (void)state->engine->handle_key_event(xb == XBUTTON2 ? "mouse5" : "mouse4", true);
            }
            return TRUE;
        case WM_XBUTTONUP:
            if (state && state->engine) {
                const WORD xb = GET_XBUTTON_WPARAM(wparam);
                (void)state->engine->handle_key_event(xb == XBUTTON2 ? "mouse5" : "mouse4", false);
            }
            return TRUE;
        case WM_INPUT:
            if (state && state->mouse_locked && state->raw_input_active) {
                RAWINPUT raw{};
                UINT sz = sizeof(raw);
                if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, &raw, &sz, sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1)) {
                    if (raw.header.dwType == RIM_TYPEMOUSE && (raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0) {
                        state->raw_dx += static_cast<int>(raw.data.mouse.lLastX);
                        state->raw_dy += static_cast<int>(raw.data.mouse.lLastY);
                    }
                }
            }
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        case WM_MOUSEMOVE:
            if (state && state->engine && !state->engine->is_console_overlay_open()) {
                RECT crc{};
                GetClientRect(hwnd, &crc);
                const gsr::f32 cw = static_cast<gsr::f32>(std::max<LONG>(1, crc.right - crc.left));
                const gsr::f32 ch = static_cast<gsr::f32>(std::max<LONG>(1, crc.bottom - crc.top));
                const gsr::f32 mx = static_cast<gsr::f32>(GET_X_LPARAM(lparam)) * (std::max(1.0f, state->engine->hud().screen_width()) / cw);
                const gsr::f32 my = static_cast<gsr::f32>(GET_Y_LPARAM(lparam)) * (std::max(1.0f, state->engine->hud().screen_height()) / ch);
                if (state->engine->is_any_vgui_dialog_open()) {
                    (void)state->engine->handle_vgui_dialog_mouse_move(mx, my);
                    return 0;
                }
                if (state->engine->is_gameplay_overlay_open()) {
                    (void)state->engine->handle_cs_overlay_mouse_move(mx, my);
                    return 0;
                }
                if (state->menu.open && state->menu.page == DesktopMenuController::Page::Launcher) {
                    state->menu.handle_launcher_hover(*state->engine, mx, my);
                    return 0;
                }
                if (state->menu.open) {
                    const int hit = state->engine->hud().hit_test_main_menu(
                        state->engine->main_menu_state(),
                        mx,
                        my
                    );
                    if (hit >= 0 && hit != state->menu.selected) {
                        state->menu.selected = hit;
                        state->menu.sync_to_engine(*state->engine);
                    }
                    return 0;
                }
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

struct Win32MicCapture {
    HWAVEIN handle = nullptr;
    static constexpr int kBuffers = 4;
    static constexpr int kSamples = 320; // 20 ms at 16 kHz
    WAVEHDR headers[kBuffers]{};
    gsr::i16 pcm[kBuffers][kSamples]{};
    bool active = false;

    void start() {
        if (active) return;
        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = 1;
        fmt.nSamplesPerSec = 16000;
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = 2;
        fmt.nAvgBytesPerSec = 32000;
        if (waveInOpen(&handle, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
            handle = nullptr;
            return;
        }
        for (int i = 0; i < kBuffers; ++i) {
            headers[i] = {};
            headers[i].lpData = reinterpret_cast<LPSTR>(pcm[i]);
            headers[i].dwBufferLength = static_cast<DWORD>(kSamples * sizeof(gsr::i16));
            if (waveInPrepareHeader(handle, &headers[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR ||
                waveInAddBuffer(handle, &headers[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                stop();
                return;
            }
        }
        if (waveInStart(handle) != MMSYSERR_NOERROR) {
            stop();
            return;
        }
        active = true;
    }

    void poll(gsr::runtime::Engine& engine) {
        if (!active || !handle) return;
        for (int i = 0; i < kBuffers; ++i) {
            if ((headers[i].dwFlags & WHDR_DONE) != 0) {
                const std::size_t n = headers[i].dwBytesRecorded / sizeof(gsr::i16);
                if (n > 0) {
                    engine.push_local_voice_pcm(std::span<const gsr::i16>(pcm[i], n));
                }
                headers[i].dwBytesRecorded = 0;
                headers[i].dwFlags &= ~static_cast<DWORD>(WHDR_DONE);
                if (waveInAddBuffer(handle, &headers[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                    stop();
                    return;
                }
            }
        }
    }

    void stop() {
        if (!handle) {
            active = false;
            return;
        }
        waveInReset(handle);
        for (int i = 0; i < kBuffers; ++i) {
            if ((headers[i].dwFlags & WHDR_PREPARED) != 0) {
                waveInUnprepareHeader(handle, &headers[i], sizeof(WAVEHDR));
            }
        }
        waveInClose(handle);
        handle = nullptr;
        active = false;
    }

    ~Win32MicCapture() { stop(); }
};

int run_win32_windowed(
    gsr::runtime::EngineConfig config,
    const std::vector<std::string>& startup_cmds,
    bool explicit_game_arg
) {
    HINSTANCE hinst = GetModuleHandleW(nullptr);
    const wchar_t* kClassName = L"GoldSrcRebornWindowClass";

    if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {
        using SetDpiCtxFn = BOOL(WINAPI*)(HANDLE);
        auto fn = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(u32, "SetProcessDpiAwarenessContext"));
        if (fn != nullptr) {
            (void)fn(reinterpret_cast<HANDLE>(-4)); // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
        } else {
            SetProcessDPIAware();
        }
    }

    // Drain any stale thread messages (e.g. WM_QUIT from an earlier in-process FFI session on this thread).
    {
        MSG stale_msg{};
        while (PeekMessageW(&stale_msg, nullptr, 0, 0, PM_REMOVE)) {}
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = win32_wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = kClassName;

    const ATOM class_atom = RegisterClassExW(&wc);
    if (class_atom == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        gsr::core::log_error("Desktop", "Failed to register Win32 window class.");
        return 1;
    }

    auto unregister_win32_class = [&]() {
        (void)UnregisterClassW(kClassName, hinst);
    };

    constexpr int kInitWidth = 1280;
    constexpr int kInitHeight = 720;
    RECT rect{0, 0, kInitWidth, kInitHeight};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);

    HWND hwnd = CreateWindowExW(
        0,
        kClassName,
        L"GoldSrc Reborn " GSR_WIDEN(GSR_VERSION_LABEL) L" - Launcher",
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
        unregister_win32_class();
        return 1;
    }

    DragAcceptFiles(hwnd, TRUE);

    Win32AppState state{};
    state.hwnd = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));

    {
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01; // HID_USAGE_PAGE_GENERIC
        rid.usUsage = 0x02;     // HID_USAGE_GENERIC_MOUSE
        rid.dwFlags = 0;
        rid.hwndTarget = hwnd;
        state.raw_input_active = (RegisterRawInputDevices(&rid, 1, sizeof(rid)) != FALSE);
        if (!state.raw_input_active) {
            gsr::core::log_warn("Desktop", "Win32 RegisterRawInputDevices failed; falling back to cursor polling.");
        }
    }

    auto teardown_win32_window = [&]() {
        set_win32_mouse_lock(state, false);
        ClipCursor(nullptr);
        if (state.raw_input_active) {
            RAWINPUTDEVICE rid{};
            rid.usUsagePage = 0x01;
            rid.usUsage = 0x02;
            rid.dwFlags = RIDEV_REMOVE;
            rid.hwndTarget = nullptr;
            (void)RegisterRawInputDevices(&rid, 1, sizeof(rid));
            state.raw_input_active = false;
        }
        state.engine = nullptr;
        if (hwnd != nullptr) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            DragAcceptFiles(hwnd, FALSE);
            DestroyWindow(hwnd);
            hwnd = nullptr;
            state.hwnd = nullptr;
        }
        MSG drain_msg{};
        while (PeekMessageW(&drain_msg, nullptr, 0, 0, PM_REMOVE)) {}
        unregister_win32_class();
    };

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
            ("Failed to initialize graphics:\n" + init_res.error().message).c_str(),
            "GoldSrc Reborn " GSR_VERSION_LABEL,
            MB_ICONERROR | MB_OK
        );
        teardown_win32_window();
        return 1;
    }
    state.engine = &engine;
    load_desktop_settings(engine);
    if (!config.initial_map_path.empty() || explicit_game_arg || (!config.game_dir.empty() && config.game_dir != "valve")) {
        state.menu.page = DesktopMenuController::Page::Main;
    }
    state.menu.load_saved_valve_folder(engine);

    for (const auto& cmd : startup_cmds) {
        engine.execute_command(cmd);
    }

    if (engine.has_loaded_world()) {
        state.cam.yaw = engine.loaded_world_info().spawn_yaw_radians;
        state.cam.pitch = 0.0f;
        state.menu.open = false;
        state.want_mouse_lock = true;
    } else {
        state.menu.open = true;
        state.want_mouse_lock = false;
    }
    state.menu.sync_to_engine(engine);
    update_win32_title(state, 60, false);

    const auto start_time = std::chrono::steady_clock::now();
    auto last_time = start_time;
    auto last_hud_time = start_time;
    int hud_frames = 0;

    MSG msg{};
    Win32MicCapture win_mic{};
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

        {
            const bool want_fs = engine.console().get_bool("r_fullscreen", false);
            const int want_w = std::clamp(
                static_cast<int>(std::lround(engine.console().get_float("r_width", static_cast<float>(state.applied_width)))),
                320,
                7680
            );
            const int want_h = std::clamp(
                static_cast<int>(std::lround(engine.console().get_float("r_height", static_cast<float>(state.applied_height)))),
                240,
                4320
            );
            if (want_fs != state.is_fullscreen) {
                state.applied_width = want_w;
                state.applied_height = want_h;
                apply_win32_fullscreen(
                    hwnd,
                    want_fs,
                    state.is_fullscreen,
                    state.saved_style,
                    state.saved_ex_style,
                    state.saved_rect,
                    state.mouse_locked
                );
                if (state.is_fullscreen) {
                    RECT crc{};
                    GetClientRect(hwnd, &crc);
                    const gsr::u32 cw = static_cast<gsr::u32>(std::max<LONG>(320, crc.right - crc.left));
                    const gsr::u32 ch = static_cast<gsr::u32>(std::max<LONG>(240, crc.bottom - crc.top));
                    engine.resize(cw, ch);
                } else {
                    engine.resize(static_cast<gsr::u32>(want_w), static_cast<gsr::u32>(want_h));
                }
            } else if (want_w != state.applied_width || want_h != state.applied_height) {
                state.applied_width = want_w;
                state.applied_height = want_h;
                if (!state.is_fullscreen) {
                    apply_win32_resolution(hwnd, want_w, want_h);
                }
                engine.resize(static_cast<gsr::u32>(want_w), static_cast<gsr::u32>(want_h));
                if (!state.is_fullscreen) {
                    if (state.mouse_locked) {
                        RECT rc{};
                        GetClientRect(hwnd, &rc);
                        POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
                        ClientToScreen(hwnd, &tl);
                        ClientToScreen(hwnd, &br);
                        RECT clip{tl.x, tl.y, br.x, br.y};
                        ClipCursor(&clip);
                    }
                } else {
                    RECT rc{0, 0, want_w, want_h};
                    const DWORD style = state.saved_style ? state.saved_style : static_cast<DWORD>(WS_OVERLAPPEDWINDOW);
                    AdjustWindowRect(&rc, style, FALSE);
                    state.saved_rect.right = state.saved_rect.left + (rc.right - rc.left);
                    state.saved_rect.bottom = state.saved_rect.top + (rc.bottom - rc.top);
                }
            }
        }

        if (state.minimized || IsIconic(hwnd)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            last_time = std::chrono::steady_clock::now();
            continue;
        }

        const auto now = std::chrono::steady_clock::now();
        const float elapsed = std::chrono::duration<float>(now - start_time).count();
        const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
        last_time = now;

        gsr::physics::MoveCommand cmd{};
        cmd.yaw = state.cam.yaw;
        cmd.pitch = state.cam.pitch;

        const bool window_focused = (GetForegroundWindow() == hwnd);
        if (!window_focused || state.menu.open || !engine.has_loaded_world()) {
            state.want_mouse_lock = false;
            if (!window_focused) {
                engine.set_scoreboard_visible(false);
            }
        }
        const bool can_lock = window_focused &&
                              !engine.is_console_overlay_open() &&
                              !state.menu.open &&
                              !engine.is_gameplay_overlay_open() &&
                              !engine.is_any_vgui_dialog_open() &&
                              engine.has_loaded_world();
        set_win32_mouse_lock(state, state.want_mouse_lock && can_lock);
        if (state.mouse_locked) {
            if (state.raw_input_active) {
                const int dx = state.raw_dx;
                const int dy = state.raw_dy;
                state.raw_dx = 0;
                state.raw_dy = 0;
                if (dx != 0 || dy != 0) {
                    const gsr::f32 sens = engine.console().get_float("sensitivity", 3.0f);
                    const gsr::f32 inv_y = engine.console().get_bool("m_invert_y", false) ? -1.0f : 1.0f;
                    const gsr::f32 scale = 0.00075f * sens;
                    state.cam.yaw += static_cast<gsr::f32>(dx) * scale;
                    state.cam.pitch = std::clamp(
                        state.cam.pitch - static_cast<gsr::f32>(dy) * scale * inv_y,
                        -1.50f,
                        1.50f
                    );
                }
            } else {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
                ClientToScreen(hwnd, &tl);
                ClientToScreen(hwnd, &br);
                const int cx = (tl.x + br.x) / 2;
                const int cy = (tl.y + br.y) / 2;
                POINT cur{};
                if (GetCursorPos(&cur)) {
                    const int dx = cur.x - cx;
                    const int dy = cur.y - cy;
                    if (dx != 0 || dy != 0) {
                        const gsr::f32 sens = engine.console().get_float("sensitivity", 3.0f);
                        const gsr::f32 inv_y = engine.console().get_bool("m_invert_y", false) ? -1.0f : 1.0f;
                        const gsr::f32 scale = 0.00075f * sens;
                        state.cam.yaw += static_cast<gsr::f32>(dx) * scale;
                        state.cam.pitch = std::clamp(
                            state.cam.pitch - static_cast<gsr::f32>(dy) * scale * inv_y,
                            -1.50f,
                            1.50f
                        );
                        SetCursorPos(cx, cy);
                    }
                }
            }
            cmd.yaw = state.cam.yaw;
            cmd.pitch = state.cam.pitch;

            const bool ptt = engine.is_voice_push_to_talk();
            if (ptt && engine.is_multiplayer_connected()) {
                win_mic.start();
                win_mic.poll(engine);
            } else if (win_mic.active) {
                win_mic.stop();
            }
        } else {
            if (win_mic.active) {
                win_mic.stop();
            }
            engine.set_voice_push_to_talk(false);
        }

        if (!state.menu.open && engine.has_loaded_world()) {
            engine.step_player(cmd, dt);
            gsr::f32 bdy = 0.0f, bdp = 0.0f;
            if (engine.take_bound_view_angle_delta(bdy, bdp)) {
                state.cam.yaw += bdy;
                state.cam.pitch = std::clamp(state.cam.pitch + bdp, -1.50f, 1.50f);
            }
        }
        {
            gsr::f32 ry = 0.0f, rp = 0.0f;
            if (engine.take_restored_view_angles(ry, rp)) {
                state.cam.yaw = ry;
                state.cam.pitch = rp;
            }
        }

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
        pace_frame_if_capped(now, engine.console().get_float("fps_max", 0.0f));

        ++hud_frames;
        const float hud_elapsed = std::chrono::duration<float>(now - last_hud_time).count();
        if (hud_elapsed >= 0.35f) {
            const int fps = static_cast<int>(std::round(static_cast<float>(hud_frames) / hud_elapsed));
            update_win32_title(state, fps, cmd.sprint);
            if (state.menu.open && state.menu.page == DesktopMenuController::Page::JoinServer) {
                state.menu.sync_to_engine(engine);
            }
            hud_frames = 0;
            last_hud_time = now;
        }
    }

    win_mic.stop();
    set_win32_mouse_lock(state, false);
    state.engine = nullptr;
    engine.shutdown();
    teardown_win32_window();
    return 0;
}


} // namespace gsr::desktop

#endif // defined(_WIN32)
