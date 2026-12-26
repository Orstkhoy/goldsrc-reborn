#include "gsr/core/log.hpp"
#include "gsr/runtime/engine.hpp"

#ifndef GSR_VERSION_LABEL
#define GSR_VERSION_LABEL "v0.11.4.3"
#endif

#include "macos_menu.hpp"
#if __has_feature(modules)
@import Cocoa;
@import QuartzCore;
@import CoreGraphics;
#else
#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>
#import <CoreGraphics/CoreGraphics.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if __has_feature(objc_arc)
#define GSR_BRIDGE_VOID(obj) ((__bridge void*)(obj))
#else
#define GSR_BRIDGE_VOID(obj) ((void*)(obj))
#endif

// ------------------------------------------------------------------------------
// macOS Hardware Virtual Keycodes (ANSI)
// ------------------------------------------------------------------------------
namespace {

using namespace gsr::macos_desktop;
constexpr unsigned short kMacKeyA         = 0;
constexpr unsigned short kMacKeyS         = 1;
constexpr unsigned short kMacKeyD         = 2;
constexpr unsigned short kMacKeyF         = 3;
constexpr unsigned short kMacKeyG         = 5;
constexpr unsigned short kMacKeyZ         = 6;
constexpr unsigned short kMacKeyX         = 7;
constexpr unsigned short kMacKeyC         = 8;
constexpr unsigned short kMacKeyV         = 9;
constexpr unsigned short kMacKeyB         = 11;
constexpr unsigned short kMacKeyQ         = 12;
constexpr unsigned short kMacKeyW         = 13;
constexpr unsigned short kMacKeyE         = 14;
constexpr unsigned short kMacKeyR         = 15;
constexpr unsigned short kMacKeyY         = 16;
constexpr unsigned short kMacKey1         = 18;
constexpr unsigned short kMacKey2         = 19;
constexpr unsigned short kMacKey3         = 20;
constexpr unsigned short kMacKey4         = 21;
constexpr unsigned short kMacKey6         = 22;
constexpr unsigned short kMacKey5         = 23;
constexpr unsigned short kMacKey9         = 25;
constexpr unsigned short kMacKey7         = 26;
constexpr unsigned short kMacKey8         = 28;
constexpr unsigned short kMacKey0         = 29;
constexpr unsigned short kMacKeyRBracket  = 30;
constexpr unsigned short kMacKeyU         = 32;
constexpr unsigned short kMacKeyLBracket  = 33;
constexpr unsigned short kMacKeyP         = 35;
constexpr unsigned short kMacKeyReturn    = 36;
constexpr unsigned short kMacKeyK         = 40;
constexpr unsigned short kMacKeyN         = 45;
constexpr unsigned short kMacKeyM         = 46;
constexpr unsigned short kMacKeyTab       = 48;
constexpr unsigned short kMacKeySpace     = 49;
constexpr unsigned short kMacKeyGrave     = 50;
constexpr unsigned short kMacKeyBackspace = 51;
constexpr unsigned short kMacKeyEscape    = 53;
constexpr unsigned short kMacKeyKpEnter   = 76;
constexpr unsigned short kMacKeyF6        = 97;
constexpr unsigned short kMacKeyF7        = 98;
constexpr unsigned short kMacKeyF8        = 100;
constexpr unsigned short kMacKeyF9        = 101;
constexpr unsigned short kMacKeyF11       = 103;
constexpr unsigned short kMacKeyPageUp    = 116;
constexpr unsigned short kMacKeyF4        = 118;
constexpr unsigned short kMacKeyF2        = 120;
constexpr unsigned short kMacKeyPageDown  = 121;
constexpr unsigned short kMacKeyF1        = 122;
constexpr unsigned short kMacKeyLeft      = 123;
constexpr unsigned short kMacKeyRight     = 124;
constexpr unsigned short kMacKeyDown      = 125;
constexpr unsigned short kMacKeyUp        = 126;

std::atomic<bool> g_dedicated_stop{false};

void handle_dedicated_signal(int) {
    g_dedicated_stop.store(true, std::memory_order_relaxed);
}

void print_usage() {
    std::cout
        << "GoldSrc Reborn " GSR_VERSION_LABEL " - Native macOS Cocoa & Metal GoldSrc Engine\n"
        << "Usage: goldsrc_reborn [map.bsp] [options]\n"
        << "  --map=<path/to/map.bsp>           Launch directly into a GoldSrc BSP v30 map\n"
        << "  --base=<path>                     Base Half-Life installation path (contains valve/)\n"
        << "  --game=<mod_dir>                  Game/mod directory (default: valve)\n"
        << "  --rhi=<auto|metal|vulkan|null>    Select RHI backend (default: auto -> Metal)\n"
        << "  --backend=<auto|metal|vulkan|null> Alias for --rhi\n"
        << "  --fullscreen                      Start in macOS fullscreen mode\n"
        << "  --width=<pixels>                  Initial window width (default: 1280)\n"
        << "  --height=<pixels>                 Initial window height (default: 720)\n"
        << "  --host                            Host a LAN listen server on startup (UDP 27015)\n"
        << "  --dedicated                       Run a headless 60 Hz dedicated UDP server\n"
        << "  --port=<port>                     UDP port for --host / --dedicated (default: 27015)\n"
        << "  --connect=<ip[:port]>             Connect to a multiplayer server on startup\n"
        << "  --name=<player>                   Set multiplayer player name\n"
        << "  --cmd=\"<console commands>\"        Execute GoldSrc console commands on startup\n"
        << "  --exec=<file.cfg>                 Execute a GoldSrc .cfg file on startup\n"
        << "  --headless                        Run single-frame headless smoke test (no window)\n"
        << "  --no-validation                   Disable GPU validation\n"
        << "  --help                            Show this message\n";
}

void pace_frame_if_capped(const std::chrono::steady_clock::time_point& frame_start, float fps_max) {
    if (fps_max < 10.0f) return;
    const auto target = std::chrono::duration<double>(1.0 / static_cast<double>(fps_max));
    const auto elapsed = std::chrono::steady_clock::now() - frame_start;
    if (elapsed < target) {
        const auto rem = target - elapsed;
        if (rem > std::chrono::milliseconds(2)) {
            std::this_thread::sleep_for(rem - std::chrono::milliseconds(1));
        }
        while (std::chrono::steady_clock::now() - frame_start < target) {
            std::this_thread::yield();
        }
    }
}


int digit_for_keycode(unsigned short keycode) noexcept {
    switch (keycode) {
        case kMacKey0: return 0;
        case kMacKey1: return 1;
        case kMacKey2: return 2;
        case kMacKey3: return 3;
        case kMacKey4: return 4;
        case kMacKey5: return 5;
        case kMacKey6: return 6;
        case kMacKey7: return 7;
        case kMacKey8: return 8;
        case kMacKey9: return 9;
        default: return -1;
    }
}

struct MacHostBridge {
    gsr::runtime::Engine* engine = nullptr;
    CAMetalLayer* metal_layer = nil;
    bool running = true;
    bool focused = true;
    bool minimized = false;
    bool is_fullscreen = false;
    bool needs_clear_keys = false;
    gsr::u32 logical_w = 1280u;
    gsr::u32 logical_h = 720u;
    gsr::u32 pixel_w = 1280u;
    gsr::u32 pixel_h = 720u;
};

} // namespace

// ------------------------------------------------------------------------------
// Native Cocoa View & Window Delegate
// ------------------------------------------------------------------------------
@interface GSRMetalView : NSView
@end

@implementation GSRMetalView
- (instancetype)initWithFrame:(NSRect)frameRect {
    self = [super initWithFrame:frameRect];
    if (self != nil) {
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawDuringViewResize;
    }
    return self;
}

- (CALayer*)makeBackingLayer {
    return [CAMetalLayer layer];
}

- (BOOL)wantsUpdateLayer {
    return YES;
}

- (BOOL)acceptsFirstResponder {
    return YES;
}
@end

@interface GSRWindowDelegate : NSObject <NSWindowDelegate, NSApplicationDelegate>
@property (nonatomic, assign) MacHostBridge* bridge;
@end

@implementation GSRWindowDelegate

- (void)syncDrawableSizeForWindow:(NSWindow*)window {
    if (self.bridge == nullptr || window == nil || window.contentView == nil) return;
    const NSRect bounds = window.contentView.bounds;
    CGFloat scale = window.backingScaleFactor;
    if (scale <= 0.0) scale = 1.0;

    const gsr::u32 lw = static_cast<gsr::u32>(std::max(1.0, std::round(bounds.size.width)));
    const gsr::u32 lh = static_cast<gsr::u32>(std::max(1.0, std::round(bounds.size.height)));
    const gsr::u32 pw = static_cast<gsr::u32>(std::max(1.0, std::round(bounds.size.width * scale)));
    const gsr::u32 ph = static_cast<gsr::u32>(std::max(1.0, std::round(bounds.size.height * scale)));

    self.bridge->logical_w = lw;
    self.bridge->logical_h = lh;
    if (self.bridge->metal_layer != nil) {
        self.bridge->metal_layer.contentsScale = scale;
        self.bridge->metal_layer.drawableSize = CGSizeMake(static_cast<CGFloat>(pw), static_cast<CGFloat>(ph));
    }
    if (pw != self.bridge->pixel_w || ph != self.bridge->pixel_h) {
        self.bridge->pixel_w = pw;
        self.bridge->pixel_h = ph;
        if (self.bridge->engine != nullptr) {
            self.bridge->engine->resize(pw, ph);
        }
    }
    if (!self.bridge->is_fullscreen && self.bridge->engine != nullptr) {
        self.bridge->engine->console().set_cvar("r_width", std::to_string(lw));
        self.bridge->engine->console().set_cvar("r_height", std::to_string(lh));
    }
}

- (BOOL)windowShouldClose:(NSWindow*)sender {
    (void)sender;
    if (self.bridge != nullptr) {
        self.bridge->running = false;
    }
    return YES;
}

- (void)windowDidResize:(NSNotification*)notification {
    NSWindow* win = static_cast<NSWindow*>(notification.object);
    [self syncDrawableSizeForWindow:win];
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification {
    NSWindow* win = static_cast<NSWindow*>(notification.object);
    [self syncDrawableSizeForWindow:win];
}

- (void)windowDidBecomeKey:(NSNotification*)notification {
    (void)notification;
    if (self.bridge != nullptr) {
        self.bridge->focused = true;
    }
}

- (void)windowDidResignKey:(NSNotification*)notification {
    (void)notification;
    if (self.bridge != nullptr) {
        self.bridge->focused = false;
        self.bridge->needs_clear_keys = true;
    }
}

- (void)windowDidMiniaturize:(NSNotification*)notification {
    (void)notification;
    if (self.bridge != nullptr) {
        self.bridge->minimized = true;
        self.bridge->focused = false;
        self.bridge->needs_clear_keys = true;
    }
}

- (void)windowDidDeminiaturize:(NSNotification*)notification {
    (void)notification;
    if (self.bridge != nullptr) {
        self.bridge->minimized = false;
    }
}

- (void)windowDidEnterFullScreen:(NSNotification*)notification {
    NSWindow* win = static_cast<NSWindow*>(notification.object);
    if (self.bridge != nullptr) {
        self.bridge->is_fullscreen = true;
        if (self.bridge->engine != nullptr) {
            self.bridge->engine->console().set_cvar("r_fullscreen", "1");
        }
    }
    [self syncDrawableSizeForWindow:win];
}

- (void)windowDidExitFullScreen:(NSNotification*)notification {
    NSWindow* win = static_cast<NSWindow*>(notification.object);
    if (self.bridge != nullptr) {
        self.bridge->is_fullscreen = false;
        if (self.bridge->engine != nullptr) {
            self.bridge->engine->console().set_cvar("r_fullscreen", "0");
        }
    }
    [self syncDrawableSizeForWindow:win];
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
    (void)sender;
    if (self.bridge != nullptr) {
        self.bridge->running = false;
    }
    return NSTerminateCancel;
}
@end

namespace {

int run_macos_windowed(
    gsr::runtime::EngineConfig config,
    const std::vector<std::string>& startup_cmds,
    gsr::u32 init_width,
    gsr::u32 init_height,
    bool init_fullscreen,
    bool cli_width_override,
    bool cli_height_override,
    bool cli_fullscreen_override
) {
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];

        // Minimal macOS application menu so Cmd+Q works cleanly
        NSMenu* menubar = [[NSMenu alloc] init];
        NSMenuItem* app_menu_item = [[NSMenuItem alloc] init];
        [menubar addItem:app_menu_item];
        [app setMainMenu:menubar];
        NSMenu* app_menu = [[NSMenu alloc] init];
        NSMenuItem* quit_item = [[NSMenuItem alloc] initWithTitle:@"Quit GoldSrc Reborn"
                                                           action:@selector(terminate:)
                                                    keyEquivalent:@"q"];
        [app_menu addItem:quit_item];
        [app_menu_item setSubmenu:app_menu];
#if !__has_feature(objc_arc)
        [quit_item release];
        [app_menu release];
        [app_menu_item release];
        [menubar release];
#endif

        const NSRect frame = NSMakeRect(0.0, 0.0, static_cast<CGFloat>(init_width), static_cast<CGFloat>(init_height));
        const NSWindowStyleMask style =
            NSWindowStyleMaskTitled |
            NSWindowStyleMaskClosable |
            NSWindowStyleMaskMiniaturizable |
            NSWindowStyleMaskResizable;

        NSWindow* window = [[NSWindow alloc] initWithContentRect:frame
                                                       styleMask:style
                                                         backing:NSBackingStoreBuffered
                                                           defer:NO];
        if (window == nil) {
            gsr::core::log_error("macOS", "Failed to create Cocoa NSWindow.");
            return 1;
        }
        [window setReleasedWhenClosed:NO];
        [window setTitle:@"GoldSrc Reborn " GSR_VERSION_LABEL " [Metal]"];
        [window setCollectionBehavior:NSWindowCollectionBehaviorFullScreenPrimary];
        [window setAcceptsMouseMovedEvents:YES];
        [window center];

        GSRMetalView* view = [[GSRMetalView alloc] initWithFrame:frame];
        [window setContentView:view];
        [window makeFirstResponder:view];

        CAMetalLayer* metal_layer = static_cast<CAMetalLayer*>(view.layer);
        CGFloat scale = window.backingScaleFactor;
        if (scale <= 0.0) scale = 1.0;
        metal_layer.contentsScale = scale;
        const gsr::u32 init_pw = static_cast<gsr::u32>(std::max(1.0, std::round(static_cast<double>(init_width) * scale)));
        const gsr::u32 init_ph = static_cast<gsr::u32>(std::max(1.0, std::round(static_cast<double>(init_height) * scale)));
        metal_layer.drawableSize = CGSizeMake(static_cast<CGFloat>(init_pw), static_cast<CGFloat>(init_ph));

        MacHostBridge bridge{};
        bridge.metal_layer = metal_layer;
        bridge.logical_w = init_width;
        bridge.logical_h = init_height;
        bridge.pixel_w = init_pw;
        bridge.pixel_h = init_ph;

        GSRWindowDelegate* delegate = [[GSRWindowDelegate alloc] init];
        delegate.bridge = &bridge;
        [window setDelegate:delegate];
        [app setDelegate:delegate];

        [window makeKeyAndOrderFront:nil];
        [app finishLaunching];
        [app activateIgnoringOtherApps:YES];

        config.surface.window_handle = GSR_BRIDGE_VOID(metal_layer);
        config.surface.width = init_pw;
        config.surface.height = init_ph;

        gsr::runtime::Engine engine;
        auto init_res = engine.initialize(config);
        if (!init_res) {
            gsr::core::log_error("macOS", "Failed to initialize engine: " + init_res.error().message);
#if !__has_feature(objc_arc)
            [delegate release];
            [view release];
            [window release];
#endif
            return 1;
        }
        bridge.engine = &engine;

        load_desktop_settings(engine, init_width, init_height, init_fullscreen);
        if (cli_fullscreen_override) {
            engine.console().set_cvar("r_fullscreen", init_fullscreen ? "1" : "0");
        }
        if (cli_width_override) {
            engine.console().set_cvar("r_width", std::to_string(init_width));
        }
        if (cli_height_override) {
            engine.console().set_cvar("r_height", std::to_string(init_height));
        }

        for (const auto& scmd : startup_cmds) {
            engine.execute_command(scmd);
        }

        CameraInputState cam{};
        if (engine.has_loaded_world()) {
            cam.yaw = engine.loaded_world_info().spawn_yaw_radians;
        }

        MacMenuController menu{};
        menu.load_saved_valve_folder(engine);
        menu.open = !engine.has_loaded_world();
        menu.sync_to_engine(engine);

        bool k_ctrl_mod = false, k_sh = false;
        int team_menu_selected = 0;
        int last_team_choice = 2;
        bool cursor_captured = false;

        auto clear_held_inputs = [&]() {
            k_ctrl_mod = k_sh = false;
            engine.clear_held_key_binds();
            engine.set_scoreboard_visible(false);
            engine.set_voice_push_to_talk(false);
        };

        auto mac_keycode_to_goldsrc_key = [](unsigned short kc) -> std::string {
            switch (kc) {
                case kMacKeyA: return "a";
                case kMacKeyS: return "s";
                case kMacKeyD: return "d";
                case kMacKeyF: return "f";
                case kMacKeyG: return "g";
                case kMacKeyZ: return "z";
                case kMacKeyX: return "x";
                case kMacKeyC: return "c";
                case kMacKeyV: return "v";
                case kMacKeyB: return "b";
                case kMacKeyQ: return "q";
                case kMacKeyW: return "w";
                case kMacKeyE: return "e";
                case kMacKeyR: return "r";
                case kMacKeyY: return "y";
                case kMacKeyU: return "u";
                case kMacKeyP: return "p";
                case kMacKeyK: return "k";
                case kMacKeyN: return "n";
                case kMacKeyM: return "m";
                case kMacKey1: return "1";
                case kMacKey2: return "2";
                case kMacKey3: return "3";
                case kMacKey4: return "4";
                case kMacKey5: return "5";
                case kMacKey6: return "6";
                case kMacKey7: return "7";
                case kMacKey8: return "8";
                case kMacKey9: return "9";
                case kMacKey0: return "0";
                case kMacKeyReturn:
                case kMacKeyKpEnter:   return "enter";
                case kMacKeyTab:       return "tab";
                case kMacKeySpace:     return "space";
                case kMacKeyBackspace: return "backspace";
                case kMacKeyUp:        return "uparrow";
                case kMacKeyDown:      return "downarrow";
                case kMacKeyLeft:      return "leftarrow";
                case kMacKeyRight:     return "rightarrow";
                case kMacKeyLBracket:  return "[";
                case kMacKeyRBracket:  return "]";
                case kMacKeyF4:        return "f4";
                case kMacKeyF6:        return "f6";
                case kMacKeyF7:        return "f7";
                case kMacKeyF8:        return "f8";
                case kMacKeyF9:        return "f9";
                default:               return {};
            }
        };

        auto set_cursor_capture = [&](bool capture) {
            if (capture == cursor_captured) return;
            cursor_captured = capture;
            if (cursor_captured) {
                CGAssociateMouseAndMouseCursorPosition(false);
                [NSCursor hide];
            } else {
                CGAssociateMouseAndMouseCursorPosition(true);
                [NSCursor unhide];
            }
        };

        auto pick_folder_cb = [&]() -> std::filesystem::path {
            set_cursor_capture(false);
            NSOpenPanel* panel = [NSOpenPanel openPanel];
            [panel setCanChooseFiles:NO];
            [panel setCanChooseDirectories:YES];
            [panel setAllowsMultipleSelection:NO];
            [panel setMessage:@"Select your Half-Life or valve/ folder"];
            if ([panel runModal] == NSModalResponseOK && panel.URL != nil && panel.URL.path != nil) {
                return std::filesystem::path([panel.URL.path UTF8String]);
            }
            return {};
        };

        const auto start_time = std::chrono::steady_clock::now();
        auto last_time = start_time;
        auto last_hud_time = start_time;
        int hud_frames = 0;

        while (bridge.running) {
            @autoreleasepool {
                NSEvent* event = nil;
                while ((event = [app nextEventMatchingMask:NSEventMaskAny
                                                 untilDate:[NSDate distantPast]
                                                    inMode:NSDefaultRunLoopMode
                                                   dequeue:YES]) != nil) {
                    const NSEventType type = event.type;
                    if (type == NSEventTypeKeyDown) {
                        const unsigned short kc = event.keyCode;
                        const bool is_repeat = (event.isARepeat == YES);
                        const NSEventModifierFlags mods = event.modifierFlags;
                        const bool alt_held = (mods & NSEventModifierFlagOption) != 0;
                        const bool cmd_held = (mods & NSEventModifierFlagCommand) != 0;

                        if (cmd_held && kc == kMacKeyQ) {
                            bridge.running = false;
                            break;
                        }

                        const bool is_fs_toggle =
                            (kc == kMacKeyF11) || (alt_held && (kc == kMacKeyReturn || kc == kMacKeyKpEnter));
                        const bool is_console_toggle = (kc == kMacKeyGrave);

                        if (is_fs_toggle) {
                            if (!is_repeat) {
                                const bool fs = !engine.console().get_bool("r_fullscreen", false);
                                engine.console().set_cvar("r_fullscreen", fs ? "1" : "0");
                                (void)save_desktop_settings(engine);
                                if (menu.open) menu.sync_to_engine(engine);
                            }
                        } else if (is_console_toggle) {
                            if (!is_repeat) {
                                engine.toggle_console_overlay();
                                if (engine.is_console_overlay_open()) clear_held_inputs();
                            }
                        } else if (engine.is_console_overlay_open()) {
                            if (kc == kMacKeyEscape && !is_repeat) {
                                engine.toggle_console_overlay();
                            } else if ((kc == kMacKeyReturn || kc == kMacKeyKpEnter) && !is_repeat) {
                                engine.console_submit_input();
                            } else if (kc == kMacKeyBackspace) {
                                engine.console_backspace();
                            } else if (kc == kMacKeyTab) {
                                if (!is_repeat) engine.console_autocomplete_input();
                            } else if (kc == kMacKeyPageUp) {
                                engine.console_scroll(5);
                            } else if (kc == kMacKeyPageDown) {
                                engine.console_scroll(-5);
                            } else if (kc == kMacKeyUp) {
                                engine.console_history_navigate(-1);
                            } else if (kc == kMacKeyDown) {
                                engine.console_history_navigate(1);
                            } else if (event.characters != nil) {
                                const char* utf8 = [event.characters UTF8String];
                                if (utf8 != nullptr) {
                                    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8); *p != 0; ++p) {
                                        if (*p >= 32u && *p <= 126u && *p != '`' && *p != '~') {
                                            engine.console_append_char(static_cast<char>(*p));
                                        }
                                    }
                                }
                            }
                        } else if (engine.is_any_vgui_dialog_open()) {
                            const bool is_esc = (kc == kMacKeyEscape);
                            if (engine.options_dialog().visible && engine.options_dialog().capturing_bind_row >= 0 && !is_esc) {
                                const std::string gkey = mac_keycode_to_goldsrc_key(kc);
                                if (!gkey.empty() && !is_repeat) {
                                    (void)engine.handle_vgui_dialog_bind_capture(gkey);
                                    (void)save_desktop_settings(engine);
                                }
                                continue;
                            }
                            const bool is_ent = (kc == kMacKeyReturn || kc == kMacKeyKpEnter);
                            const bool is_bs  = (kc == kMacKeyBackspace);
                            const bool is_f1  = (kc == kMacKeyF1);
                            const bool is_f2  = (kc == kMacKeyF2);
                            if (is_esc || is_ent || is_bs || is_f1 || is_f2) {
                                bool started = false;
                                if (engine.handle_vgui_dialog_key(is_esc, is_ent, is_bs, is_f1, is_f2, started) && started) {
                                    menu.open = false;
                                }
                            } else if (engine.options_dialog().visible && engine.options_dialog().focused_field == 0 &&
                                       (kc == kMacKeyUp || kc == kMacKeyDown || kc == kMacKeyLeft || kc == kMacKeyRight)) {
                                auto& od = engine.options_dialog();
                                const int max_r = std::max(0, gsr::ui::options_tab_row_count(od, od.active_tab) - 1);
                                if (kc == kMacKeyUp) od.selected_row = std::max(0, od.selected_row - 1);
                                else if (kc == kMacKeyDown) od.selected_row = std::min(max_r, od.selected_row + 1);
                                else if (kc == kMacKeyLeft) engine.adjust_options_dialog_row(od.selected_row, -1);
                                else if (kc == kMacKeyRight) engine.adjust_options_dialog_row(od.selected_row, +1);
                            } else if (event.characters != nil) {
                                const char* utf8 = [event.characters UTF8String];
                                if (utf8 != nullptr) {
                                    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8); *p != 0; ++p) {
                                        if (*p >= 32u && *p <= 126u) {
                                            (void)engine.handle_vgui_dialog_char(static_cast<char>(*p));
                                        }
                                    }
                                }
                            }
                        } else if (engine.is_buy_menu_open()) {
                            const int dig = digit_for_keycode(kc);
                            if ((kc == kMacKeyEscape || kc == kMacKeyB) && !is_repeat) {
                                engine.buy_menu_close();
                            } else if (kc == kMacKeyUp) {
                                engine.buy_menu_move(-1);
                            } else if (kc == kMacKeyDown) {
                                engine.buy_menu_move(1);
                            } else if ((kc == kMacKeyReturn || kc == kMacKeyKpEnter) && !is_repeat) {
                                (void)engine.buy_menu_confirm();
                            } else if (dig >= 0 && dig <= 8 && !is_repeat) {
                                (void)engine.buy_menu_select_number(dig);
                            }
                        } else if (engine.is_team_menu_open()) {
                            auto apply_team_opt = [&](int opt) {
                                engine.team_menu_select(opt);
                                if (opt == 1 || opt == 2) last_team_choice = opt;
                                else if (opt == 5) last_team_choice = (last_team_choice == 1) ? 2 : 1;
                            };
                            if ((kc == kMacKeyEscape || kc == kMacKeyM) && !is_repeat) {
                                engine.team_menu_close();
                            } else if (kc == kMacKeyUp) {
                                engine.team_menu_move(-1);
                                team_menu_selected = (team_menu_selected + 3) % 4;
                            } else if (kc == kMacKeyDown) {
                                engine.team_menu_move(1);
                                team_menu_selected = (team_menu_selected + 1) % 4;
                            } else if (kc == kMacKey1 && !is_repeat) {
                                apply_team_opt(1);
                            } else if (kc == kMacKey2 && !is_repeat) {
                                apply_team_opt(2);
                            } else if (kc == kMacKey5 && !is_repeat) {
                                apply_team_opt(5);
                            } else if (kc == kMacKey6 && !is_repeat) {
                                apply_team_opt(6);
                            } else if ((kc == kMacKeyReturn || kc == kMacKeyKpEnter) && !is_repeat) {
                                apply_team_opt(team_menu_option_for_index(team_menu_selected));
                            }
                        } else if (engine.is_class_menu_open()) {
                            const int dig = digit_for_keycode(kc);
                            if (kc == kMacKeyEscape && !is_repeat) {
                                engine.class_menu_close();
                            } else if (kc == kMacKeyUp) {
                                engine.class_menu_move(-1);
                            } else if (kc == kMacKeyDown) {
                                engine.class_menu_move(1);
                            } else if ((kc == kMacKeyReturn || kc == kMacKeyKpEnter) && !is_repeat) {
                                engine.class_menu_select(engine.active_class_menu_selection() + 1);
                            } else if (dig >= 0 && dig <= 5 && !is_repeat) {
                                if (dig == 0) engine.class_menu_close();
                                else engine.class_menu_select(dig);
                            }
                        } else if (engine.is_radio_menu_open()) {
                            const int dig = digit_for_keycode(kc);
                            if ((kc == kMacKeyEscape || dig == 0) && !is_repeat) {
                                engine.radio_menu_close();
                            } else if (kc == kMacKeyUp) {
                                engine.radio_menu_move(-1);
                            } else if (kc == kMacKeyDown) {
                                engine.radio_menu_move(1);
                            } else if ((kc == kMacKeyReturn || kc == kMacKeyKpEnter) && !is_repeat) {
                                (void)engine.radio_menu_select(engine.active_radio_menu_selection() + 1);
                            } else if (dig >= 1 && dig <= 9 && !is_repeat) {
                                (void)engine.radio_menu_select(dig);
                            }
                        } else if (engine.is_chat_input_open()) {
                            if (kc == kMacKeyEscape && !is_repeat) {
                                engine.chat_input_cancel();
                            } else if ((kc == kMacKeyReturn || kc == kMacKeyKpEnter) && !is_repeat) {
                                engine.chat_input_submit();
                            } else if (kc == kMacKeyBackspace) {
                                engine.chat_input_backspace();
                            } else if (event.characters != nil) {
                                const char* utf8 = [event.characters UTF8String];
                                if (utf8 != nullptr) {
                                    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8); *p != 0; ++p) {
                                        if (*p >= 32u && *p <= 126u) {
                                            engine.chat_input_append_char(static_cast<char>(*p));
                                        }
                                    }
                                }
                            }
                        } else if (menu.open) {
                            if (kc == kMacKeyEscape && !is_repeat) {
                                (void)menu.handle_escape(engine);
                            } else if (kc == kMacKeyUp) {
                                --menu.selected;
                                menu.sync_to_engine(engine);
                            } else if (kc == kMacKeyDown) {
                                ++menu.selected;
                                menu.sync_to_engine(engine);
                            } else if (kc == kMacKeyLeft) {
                                if (menu.page == MacMenuController::Page::Maps && menu.map_page > 0) {
                                    --menu.map_page;
                                    menu.selected = 0;
                                    menu.sync_to_engine(engine);
                                }
                            } else if (kc == kMacKeyRight) {
                                if (menu.page == MacMenuController::Page::Maps) {
                                    ++menu.map_page;
                                    menu.selected = 0;
                                    menu.sync_to_engine(engine);
                                } else if (menu.page == MacMenuController::Page::Settings ||
                                           menu.page == MacMenuController::Page::Graphics ||
                                           menu.page == MacMenuController::Page::HostServer) {
                                    const auto& items = engine.main_menu_state().items;
                                    if (menu.selected >= 0 && static_cast<std::size_t>(menu.selected) < items.size()) {
                                        const std::string& cur_item = items[static_cast<std::size_t>(menu.selected)];
                                        if (cur_item != "BACK" && cur_item != "START LAN SERVER" &&
                                            cur_item != "SAVE SETTINGS" && cur_item != "GRAPHICS SETTINGS..." &&
                                            cur_item != "DUMP VIEWMODEL INFO (LOG)" && cur_item != "RESET VIEWMODEL DEFAULTS") {
                                            (void)menu.activate_selected(engine, cam, pick_folder_cb);
                                        }
                                    }
                                }
                            } else if ((kc == kMacKeyReturn || kc == kMacKeyKpEnter) && !is_repeat) {
                                if (menu.activate_selected(engine, cam, pick_folder_cb)) {
                                    bridge.running = false;
                                }
                            }
                        } else {
                            if (kc == kMacKeyEscape && !is_repeat) {
                                menu.open = true;
                                menu.selected = 0;
                                menu.sync_to_engine(engine);
                                clear_held_inputs();
                            } else {
                                const std::string gkey = mac_keycode_to_goldsrc_key(kc);
                                const bool has_bind = !gkey.empty() && !engine.get_key_binding(gkey).empty();
                                if (has_bind) {
                                    if (!is_repeat) {
                                        (void)engine.handle_key_event(gkey, true);
                                        if (engine.is_team_menu_open()) {
                                            team_menu_selected = (last_team_choice == 1) ? 0 : 1;
                                        }
                                        if (is_gameplay_overlay_open(engine)) {
                                            clear_held_inputs();
                                        }
                                    }
                                } else if (!is_repeat) {
                                    if (kc == kMacKeyF4) {
                                        engine.toggle_ai_debug_studio();
                                    } else if (kc == kMacKeyP) {
                                        const bool pvs = !engine.console().get_bool("r_pvs", true);
                                        engine.console().set_cvar("r_pvs", pvs ? "1" : "0");
                                    } else if (kc == kMacKeyF7) {
                                        const int rm = (static_cast<int>(engine.console().get_float("vm_rot_mode", 1.0f)) + 1) % 6;
                                        engine.console().set_cvar("vm_rot_mode", std::to_string(rm));
                                        engine.console().set_cvar("vm_debug", "1");
                                    } else if (kc == kMacKeyF8) {
                                        engine.console().set_cvar("vm_debug", "1");
                                        engine.execute_command("vm_dump");
                                    } else if (kc == kMacKeyLBracket) {
                                        const float f = std::clamp(engine.console().get_float("default_fov", 90.0f) - 5.0f, 60.0f, 120.0f);
                                        engine.console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                                    } else if (kc == kMacKeyRBracket) {
                                        const float f = std::clamp(engine.console().get_float("default_fov", 90.0f) + 5.0f, 60.0f, 120.0f);
                                        engine.console().set_cvar("default_fov", std::to_string(static_cast<int>(f)));
                                    }
                                }
                            }
                        }
                        continue; // Consumed keyDown (prevents macOS system alert beep)
                    } else if (type == NSEventTypeKeyUp) {
                        const std::string gkey = mac_keycode_to_goldsrc_key(event.keyCode);
                        if (!gkey.empty()) {
                            (void)engine.handle_key_event(gkey, false);
                        }
                        continue;
                    } else if (type == NSEventTypeFlagsChanged) {
                        const NSEventModifierFlags mods = event.modifierFlags;
                        const bool next_sh = (mods & NSEventModifierFlagShift) != 0;
                        const bool next_ctrl = (mods & NSEventModifierFlagControl) != 0;
                        if (next_sh != k_sh) {
                            k_sh = next_sh;
                            if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
                                (void)engine.handle_key_event("shift", next_sh);
                            }
                        }
                        if (next_ctrl != k_ctrl_mod) {
                            k_ctrl_mod = next_ctrl;
                            if (!engine.is_console_overlay_open() && !menu.open && !is_gameplay_overlay_open(engine)) {
                                (void)engine.handle_key_event("ctrl", next_ctrl);
                            }
                        }
                        continue;
                    } else if (type == NSEventTypeLeftMouseDown) {
                        if (!engine.is_console_overlay_open()) {
                            const NSPoint loc = [view convertPoint:event.locationInWindow fromView:nil];
                            const CGFloat sc = window.backingScaleFactor > 0.0 ? window.backingScaleFactor : 1.0;
                            const gsr::f32 px = static_cast<gsr::f32>(loc.x * sc);
                            const gsr::f32 py = static_cast<gsr::f32>((view.bounds.size.height - loc.y) * sc);
                            bool started = false;
                            std::string clip;
                            if (engine.is_any_vgui_dialog_open() &&
                                engine.handle_vgui_dialog_click(px, py, started, clip)) {
                                if (!clip.empty()) {
                                    NSPasteboard* pb = [NSPasteboard generalPasteboard];
                                    [pb clearContents];
                                    [pb setString:[NSString stringWithUTF8String:clip.c_str()] forType:NSPasteboardTypeString];
                                }
                                if (started) {
                                    menu.open = false;
                                }
                                (void)save_desktop_settings(engine);
                            } else if (menu.open) {
                                const int hit = engine.hud().hit_test_main_menu(engine.main_menu_state(), px, py);
                                if (hit >= 0) {
                                    menu.selected = hit;
                                    if (menu.activate_selected(engine, cam, pick_folder_cb)) {
                                        bridge.running = false;
                                    }
                                }

                            } else if (engine.is_gameplay_overlay_open()) {
                                (void)engine.handle_cs_overlay_click(px, py);
                            } else {
                                (void)engine.handle_key_event("mouse1", true);
                            }
                        }
                    } else if (type == NSEventTypeLeftMouseUp) {
                        if (engine.handle_vgui_dialog_mouse_up()) (void)save_desktop_settings(engine);
                        (void)engine.handle_key_event("mouse1", false);
                    } else if (type == NSEventTypeRightMouseDown) {
                        if (engine.options_dialog().visible && engine.options_dialog().capturing_bind_row >= 0) {
                            (void)engine.handle_vgui_dialog_bind_capture("mouse2");
                        } else if (engine.is_buy_menu_open()) {
                            (void)engine.buy_menu_select_number(0);
                        } else if (!engine.is_console_overlay_open() && !menu.open && !engine.is_gameplay_overlay_open()) {
                            (void)engine.handle_key_event("mouse2", true);
                        }
                    } else if (type == NSEventTypeRightMouseUp) {
                        (void)engine.handle_key_event("mouse2", false);
                    } else if (type == NSEventTypeOtherMouseDown) {
                        const NSInteger bn = event.buttonNumber;
                        const char* mbtn = (bn == 2) ? "mouse3" : ((bn == 3) ? "mouse4" : ((bn == 4) ? "mouse5" : nullptr));
                        if (mbtn != nullptr) {
                            if (engine.options_dialog().visible && engine.options_dialog().capturing_bind_row >= 0) {
                                (void)engine.handle_vgui_dialog_bind_capture(mbtn);
                            } else if (!engine.is_console_overlay_open() && !menu.open && !engine.is_gameplay_overlay_open()) {
                                (void)engine.handle_key_event(mbtn, true);
                            }
                        }
                    } else if (type == NSEventTypeOtherMouseUp) {
                        const NSInteger bn = event.buttonNumber;
                        const char* mbtn = (bn == 2) ? "mouse3" : ((bn == 3) ? "mouse4" : ((bn == 4) ? "mouse5" : nullptr));
                        if (mbtn != nullptr) {
                            (void)engine.handle_key_event(mbtn, false);
                        }
                    } else if (type == NSEventTypeScrollWheel) {
                        const CGFloat dy = event.scrollingDeltaY;
                        if (engine.is_console_overlay_open()) {
                            if (dy > 0.1) engine.console_scroll(3);
                            else if (dy < -0.1) engine.console_scroll(-3);
                        } else if (engine.is_any_vgui_dialog_open() && std::abs(dy) > 0.1 &&
                                   engine.handle_vgui_dialog_wheel(dy > 0.0 ? 1 : -1)) {
                        } else if (!menu.open && !is_gameplay_overlay_open(engine)) {
                            if (dy > 0.1) (void)engine.handle_mouse_wheel(1);
                            else if (dy < -0.1) (void)engine.handle_mouse_wheel(-1);
                        }
                    } else if (type == NSEventTypeMouseMoved ||
                               type == NSEventTypeLeftMouseDragged ||
                               type == NSEventTypeRightMouseDragged ||
                               type == NSEventTypeOtherMouseDragged) {
                        if (!engine.is_console_overlay_open()) {
                            if (engine.is_any_vgui_dialog_open() || engine.is_gameplay_overlay_open() || menu.open) {
                                const NSPoint loc = [view convertPoint:event.locationInWindow fromView:nil];
                                const CGFloat sc = window.backingScaleFactor > 0.0 ? window.backingScaleFactor : 1.0;
                                const gsr::f32 px = static_cast<gsr::f32>(loc.x * sc);
                                const gsr::f32 py = static_cast<gsr::f32>((view.bounds.size.height - loc.y) * sc);
                                if (engine.is_any_vgui_dialog_open()) {
                                    (void)engine.handle_vgui_dialog_mouse_move(px, py);
                                    continue;
                                }
                                if (engine.is_gameplay_overlay_open()) {
                                    (void)engine.handle_cs_overlay_mouse_move(px, py);
                                    continue;
                                }
                                const int hit = engine.hud().hit_test_main_menu(engine.main_menu_state(), px, py);
                                if (hit >= 0 && hit != menu.selected) {
                                    menu.selected = hit;
                                    menu.sync_to_engine(engine);
                                }

                            } else if (cursor_captured && engine.has_loaded_world() && !is_gameplay_overlay_open(engine)) {
                                const gsr::f32 dx = static_cast<gsr::f32>(event.deltaX);
                                const gsr::f32 dy = static_cast<gsr::f32>(event.deltaY);
                                if (std::abs(dx) <= 400.0f && std::abs(dy) <= 400.0f) {
                                    const gsr::f32 sens = engine.console().get_float("sensitivity", 3.0f) * engine.look_scale();
                                    const gsr::f32 inv_y = engine.console().get_bool("m_invert_y", false) ? -1.0f : 1.0f;
                                    const gsr::f32 mscale = 0.00075f * sens;
                                    cam.yaw += dx * mscale;
                                    cam.pitch = std::clamp(cam.pitch - dy * mscale * inv_y, -1.50f, 1.50f);
                                }
                            }
                        }
                    }

                    [app sendEvent:event];
                }
                [app updateWindows];

                if (!bridge.running) break;

                if (bridge.needs_clear_keys) {
                    clear_held_inputs();
                    bridge.needs_clear_keys = false;
                }

                // Live fullscreen toggle via r_fullscreen cvar
                {
                    const bool want_fs = engine.console().get_bool("r_fullscreen", false);
                    if (want_fs != bridge.is_fullscreen) {
                        [window toggleFullScreen:nil];
                        bridge.is_fullscreen = want_fs;
                    }
                }

                // Live windowed resolution resize via r_width / r_height cvars
                if (!bridge.is_fullscreen) {
                    const gsr::u32 want_w = static_cast<gsr::u32>(
                        std::clamp<int>(static_cast<int>(std::lround(engine.console().get_float("r_width", static_cast<float>(bridge.logical_w)))), 320, 7680)
                    );
                    const gsr::u32 want_h = static_cast<gsr::u32>(
                        std::clamp<int>(static_cast<int>(std::lround(engine.console().get_float("r_height", static_cast<float>(bridge.logical_h)))), 240, 4320)
                    );
                    if (want_w != bridge.logical_w || want_h != bridge.logical_h) {
                        [window setContentSize:NSMakeSize(static_cast<CGFloat>(want_w), static_cast<CGFloat>(want_h))];
                        [delegate syncDrawableSizeForWindow:window];
                    }
                }

                if (bridge.minimized) {
                    set_cursor_capture(false);
                    last_time = std::chrono::steady_clock::now();
                    std::this_thread::sleep_for(std::chrono::milliseconds(16));
                    continue;
                }

                const auto now = std::chrono::steady_clock::now();
                const float dt = std::min(0.05f, std::chrono::duration<float>(now - last_time).count());
                last_time = now;

                gsr::physics::MoveCommand cmd{};
                cmd.yaw = cam.yaw;
                cmd.pitch = cam.pitch;

                const bool want_capture = bridge.focused &&
                                          !engine.is_console_overlay_open() &&
                                          !menu.open &&
                                          !is_gameplay_overlay_open(engine) &&
                                          engine.has_loaded_world();
                set_cursor_capture(want_capture);

                const bool playing = !menu.open && engine.has_loaded_world();
                engine.step_frame(cmd, dt, menu.open);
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

                if (!engine.render_frame(frame)) {
                    break;
                }

                pace_frame_if_capped(now, engine.console().get_float("fps_max", 0.0f));

                ++hud_frames;
                const float hud_elapsed = std::chrono::duration<float>(now - last_hud_time).count();
                if (hud_elapsed >= 0.35f) {
                    const int fps = static_cast<int>(std::round(static_cast<float>(hud_frames) / hud_elapsed));
                    const std::string title = build_macos_window_title(engine, fps, cmd.sprint);
                    [window setTitle:[NSString stringWithUTF8String:title.c_str()]];
                    if (menu.open && menu.page == MacMenuController::Page::JoinServer) {
                        menu.sync_to_engine(engine);
                    }
                    hud_frames = 0;
                    last_hud_time = now;
                }
            }
        }

        set_cursor_capture(false);
        bridge.engine = nullptr;
        engine.shutdown();
        [window setDelegate:nil];
        [app setDelegate:nil];
        [window close];
#if !__has_feature(objc_arc)
        [delegate release];
        [view release];
        [window release];
#endif
        return 0;
    }
}

} // namespace

int main(int argc, char** argv) {
    gsr::runtime::EngineConfig config{};
    std::vector<std::string> startup_cmds;
    bool headless = false;
    bool dedicated = false;
    bool cli_backend_override = false;
    bool cli_fullscreen_override = false;
    bool cli_width_override = false;
    bool cli_height_override = false;
    bool fullscreen = false;
    gsr::u32 width = 1280u;
    gsr::u32 height = 720u;
    gsr::u16 listen_port = gsr::net::kDefaultPort;

    auto parse_rhi_value = [&](std::string_view val) {
        if (val == "metal") {
            config.graphics_backend = gsr::rhi::BackendType::Metal;
        } else if (val == "vulkan") {
            config.graphics_backend = gsr::rhi::BackendType::Vulkan;
        } else if (val == "null") {
            config.graphics_backend = gsr::rhi::BackendType::Null;
            headless = true;
        } else if (val == "auto") {
            config.graphics_backend = gsr::rhi::BackendType::Auto;
        } else {
            gsr::core::log_warn("macOS", "Ignoring unknown RHI backend: " + std::string(val));
        }
    };

    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        } else if (arg.starts_with("--rhi=")) {
            parse_rhi_value(arg.substr(6));
            cli_backend_override = true;
        } else if (arg.starts_with("--backend=")) {
            parse_rhi_value(arg.substr(10));
            cli_backend_override = true;
        } else if (arg == "--fullscreen") {
            fullscreen = true;
            cli_fullscreen_override = true;
        } else if (arg.starts_with("--width=")) {
            try {
                const int parsed = std::stoi(std::string(arg.substr(8)));
                if (parsed >= 320 && parsed <= 7680) {
                    width = static_cast<gsr::u32>(parsed);
                    cli_width_override = true;
                }
            } catch (...) {
                gsr::core::log_warn("macOS", "Ignoring invalid --width value");
            }
        } else if (arg.starts_with("--height=")) {
            try {
                const int parsed = std::stoi(std::string(arg.substr(9)));
                if (parsed >= 240 && parsed <= 4320) {
                    height = static_cast<gsr::u32>(parsed);
                    cli_height_override = true;
                }
            } catch (...) {
                gsr::core::log_warn("macOS", "Ignoring invalid --height value");
            }
        } else if (arg == "--headless") {
            headless = true;
        } else if (arg == "--dedicated") {
            dedicated = true;
            headless = true;
            config.graphics_backend = gsr::rhi::BackendType::Null;
            config.enable_audio = false;
        } else if (arg == "--host") {
            startup_cmds.emplace_back("host");
        } else if (arg.starts_with("--port=")) {
            try {
                const int parsed = std::stoi(std::string(arg.substr(7)));
                if (parsed >= 1 && parsed <= 65535) {
                    listen_port = static_cast<gsr::u16>(parsed);
                }
            } catch (...) {
                gsr::core::log_warn("macOS", "Ignoring invalid --port value");
            }
            startup_cmds.push_back("port " + std::to_string(listen_port));
        } else if (arg.starts_with("--connect=")) {
            const std::string_view val = arg.substr(10);
            bool safe = !val.empty() && val.size() <= 128u;
            for (char c : val) {
                if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == ':' || c == '-' || c == '_')) {
                    safe = false;
                    break;
                }
            }
            if (safe) {
                startup_cmds.push_back("connect " + std::string(val));
            } else {
                gsr::core::log_warn("macOS", "Ignoring unsafe --connect value");
            }
        } else if (arg.starts_with("--name=")) {
            std::string safe_name;
            for (char c : arg.substr(7)) {
                if (c >= 32 && c <= 126 && c != '"' && c != ';' && c != '\r' && c != '\n' && safe_name.size() < 32u) {
                    safe_name.push_back(c);
                }
            }
            if (!safe_name.empty()) {
                startup_cmds.push_back("name \"" + safe_name + "\"");
            }
        } else if (arg.starts_with("--map=")) {
            config.initial_map_path = std::string(arg.substr(6));
        } else if (arg.starts_with("--server-dll=")) {
            config.server_library_path = std::string(arg.substr(13));
        } else if (arg.starts_with("--client-dll=")) {
            config.client_library_path = std::string(arg.substr(13));
        } else if (arg.starts_with("--cmd=")) {
            startup_cmds.emplace_back(arg.substr(6));
        } else if (arg.starts_with("--exec=")) {
            const std::string_view val = arg.substr(7);
            bool safe = !val.empty() && val.size() <= 128u && val.find("..") == std::string_view::npos;
            for (char c : val) {
                if (c == ';' || c == '"' || c == '\r' || c == '\n') {
                    safe = false;
                    break;
                }
            }
            if (safe) {
                startup_cmds.push_back("exec \"" + std::string(val) + "\"");
            } else {
                gsr::core::log_warn("macOS", "Ignoring unsafe --exec value");
            }
        } else if (arg.starts_with("--game=")) {
            config.game_dir = std::string(arg.substr(7));
        } else if (arg.starts_with("--base=")) {
            config.base_path = std::string(arg.substr(7));
        } else if (arg == "--no-validation") {
            config.enable_gpu_validation = false;
        } else if (!arg.starts_with("-") && config.initial_map_path.empty()) {
            config.initial_map_path = std::string(arg);
        } else {
            gsr::core::log_warn("macOS", "Ignoring unknown argument: " + std::string(arg));
        }
    }

    if (!headless && !cli_backend_override) {
        const auto saved_be = read_saved_backend_from_cfg();
        if (saved_be != gsr::rhi::BackendType::Null) {
            config.graphics_backend = saved_be;
        }
    }

    if (!headless) {
        return run_macos_windowed(
            std::move(config),
            startup_cmds,
            width,
            height,
            fullscreen,
            cli_width_override,
            cli_height_override,
            cli_fullscreen_override
        );
    }

    if (dedicated && config.initial_map_path.empty()) {
        config.load_default_testchamber = true;
    }

    gsr::runtime::Engine engine;
    auto init_res = engine.initialize(config);
    if (!init_res) {
        gsr::core::log_error("macOS", "Failed to initialize engine: " + init_res.error().message);
        return 1;
    }
    for (const auto& scmd : startup_cmds) {
        engine.execute_command(scmd);
    }

    if (dedicated) {
        if (!engine.has_loaded_world()) {
            auto tc_res = engine.load_bundled_testchamber();
            if (!tc_res) {
                gsr::core::log_error("Dedicated", "Failed to load bundled testchamber: " + tc_res.error().message);
                engine.shutdown();
                return 1;
            }
        }
        gsr::net::ServerConfig scfg{};
        scfg.port = listen_port;
        scfg.dedicated = true;
        scfg.hostname = engine.console().get_string("hostname", "GoldSrc Reborn Dedicated");
        scfg.map_name = engine.loaded_world_info().map_name;
        scfg.spawn_eye_yup = engine.loaded_world_info().spawn_position;
        scfg.spawn_yaw = engine.loaded_world_info().spawn_yaw_radians;
        scfg.frag_limit = static_cast<gsr::i16>(
            std::clamp<int>(static_cast<int>(std::lround(engine.console().get_float("mp_fraglimit", 20.0f))), 0, 1000)
        );
        scfg.time_limit_seconds = std::max(0.0f, engine.console().get_float("mp_timelimit", 10.0f)) * 60.0f;
        scfg.friendly_fire = engine.console().get_bool("mp_friendlyfire", false);
        scfg.max_players = static_cast<gsr::u32>(
            std::clamp<int>(static_cast<int>(std::lround(engine.console().get_float("maxplayers", 8.0f))), 1, static_cast<int>(gsr::net::kMaxPlayers))
        );
        auto sres = engine.net_server().start(scfg);
        if (!sres) {
            gsr::core::log_error("Dedicated", sres.error().message);
            engine.shutdown();
            return 1;
        }
        g_dedicated_stop.store(false, std::memory_order_relaxed);
        std::signal(SIGINT, handle_dedicated_signal);
        std::signal(SIGTERM, handle_dedicated_signal);

        const auto t0 = std::chrono::steady_clock::now();
        auto prev_t = t0;
        while (engine.net_server().is_running() && !g_dedicated_stop.load(std::memory_order_relaxed)) {
            const auto now = std::chrono::steady_clock::now();
            const double now_s = std::chrono::duration<double>(now - t0).count();
            const float dt = std::clamp(std::chrono::duration<float>(now - prev_t).count(), 0.001f, 0.05f);
            prev_t = now;

            engine.world_sim().step(
                engine.loaded_world_info().spawn_position,
                engine.loaded_world_info().spawn_position,
                {0.0f, 0.0f, -1.0f},
                false,
                dt
            );
            engine.net_server().tick(engine.collision(), now_s, dt);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        engine.net_server().stop();
        engine.shutdown();
        return 0;
    }

    engine.tick_once();
    engine.shutdown();
    return 0;
}
