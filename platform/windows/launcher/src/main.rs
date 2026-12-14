#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod ffi;
mod profile;
mod server_browser;
mod steam_discovery;
mod theme;
mod ui;

use std::fs::OpenOptions;
use std::io::Write;
use std::path::PathBuf;
use ui::LauncherApp;

fn log_path() -> PathBuf {
    std::env::current_exe()
        .ok()
        .and_then(|p| p.parent().map(|dir| dir.join("goldsrc_launcher.log")))
        .unwrap_or_else(|| PathBuf::from("goldsrc_launcher.log"))
}

fn append_log(message: &str) {
    let path = log_path();
    if let Ok(mut file) = OpenOptions::new().create(true).append(true).open(&path) {
        let _ = writeln!(file, "{message}");
    }
    eprintln!("{message}");
}

#[cfg(windows)]
fn show_error_dialog(title: &str, message: &str) {
    use std::ffi::OsStr;
    use std::os::windows::ffi::OsStrExt;

    #[link(name = "user32")]
    extern "system" {
        fn MessageBoxW(
            hwnd: *mut std::ffi::c_void,
            text: *const u16,
            caption: *const u16,
            u_type: u32,
        ) -> i32;
    }

    const MB_OK: u32 = 0x0000_0000;
    const MB_ICONERROR: u32 = 0x0000_0010;

    let wide_msg: Vec<u16> = OsStr::new(message).encode_wide().chain(Some(0)).collect();
    let wide_title: Vec<u16> = OsStr::new(title).encode_wide().chain(Some(0)).collect();
    unsafe {
        MessageBoxW(
            std::ptr::null_mut(),
            wide_msg.as_ptr(),
            wide_title.as_ptr(),
            MB_OK | MB_ICONERROR,
        );
    }
}

#[cfg(not(windows))]
fn show_error_dialog(title: &str, message: &str) {
    eprintln!("[{title}] {message}");
}

fn main() {
    std::panic::set_hook(Box::new(|panic_info| {
        let payload = if let Some(s) = panic_info.payload().downcast_ref::<&str>() {
            (*s).to_string()
        } else if let Some(s) = panic_info.payload().downcast_ref::<String>() {
            s.clone()
        } else {
            "Unknown panic payload".to_string()
        };

        let location = panic_info
            .location()
            .map(|loc| format!("{}:{}:{}", loc.file(), loc.line(), loc.column()))
            .unwrap_or_else(|| "unknown location".to_string());

        let msg = format!("PANIC at {location}: {payload}");
        append_log(&msg);
        show_error_dialog(
            "GoldSrc Reborn Launcher - Fatal Error",
            &format!("{msg}\n\nDetails written to goldsrc_launcher.log"),
        );
    }));

    let native_options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_inner_size([1120.0, 740.0])
            .with_min_inner_size([880.0, 580.0])
            .with_title("GoldSrc Reborn Launcher"),
        hardware_acceleration: eframe::HardwareAcceleration::Preferred,
        ..Default::default()
    };

    if let Err(err) = eframe::run_native(
        "GoldSrc Reborn Launcher",
        native_options,
        Box::new(|cc| Ok(Box::new(LauncherApp::new(cc)))),
    ) {
        let msg = format!("Failed to start GoldSrc Reborn Launcher: {err}");
        append_log(&msg);
        show_error_dialog(
            "GoldSrc Reborn Launcher - Startup Error",
            &format!("{msg}\n\nDetails written to goldsrc_launcher.log"),
        );
        std::process::exit(1);
    }
}
