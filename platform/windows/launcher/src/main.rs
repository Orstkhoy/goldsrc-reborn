#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod ffi;
mod profile;
mod server_browser;
mod steam_discovery;
mod theme;
mod ui;

use std::fs::{self, OpenOptions};
use std::io::Write;
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use ui::LauncherApp;

static SELF_TEST_MODE: AtomicBool = AtomicBool::new(false);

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
    if SELF_TEST_MODE.load(Ordering::Relaxed) {
        return;
    }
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

fn run_self_test() -> Result<(), String> {
    ffi::verify_abi_layout()?;

    let version = ffi::ffi_version();
    if version.is_empty() || version == "unknown" {
        return Err(format!("Unexpected FFI version string: '{version}'"));
    }
    println!("[self-test] gsr_ffi_version = {version}");

    let defaults = ffi::default_launch_options_raw();
    let default_game = ffi::cstr_ptr_preview(defaults.game_dir);
    let default_rhi = ffi::cstr_ptr_preview(defaults.rhi_backend);
    if defaults.port != 27015 || default_game != "valve" || default_rhi != "auto" {
        return Err(format!(
            "gsr_ffi_default_launch_options unexpected values: port={}, game='{}', rhi='{}'",
            defaults.port, default_game, default_rhi
        ));
    }
    println!(
        "[self-test] gsr_ffi_default_launch_options OK (port={}, game={}, rhi={})",
        defaults.port, default_game, default_rhi
    );

    let temp_root = std::env::temp_dir().join(format!(
        "gsr_launcher_selftest_{}",
        std::process::id()
    ));
    let mod_dir = temp_root.join("selftest_mod");
    let maps_dir = mod_dir.join("maps");
    let _ = fs::remove_dir_all(&temp_root);
    fs::create_dir_all(&maps_dir)
        .map_err(|e| format!("Failed to create self-test temp dir: {e}"))?;
    fs::write(
        mod_dir.join("liblist.gam"),
        "game \"SelfTest Mod\"\nstartmap \"st_start\"\ntrainmap \"st_train\"\n",
    )
    .map_err(|e| format!("Failed to write synthetic liblist.gam: {e}"))?;
    fs::write(maps_dir.join("st_start.bsp"), b"")
        .map_err(|e| format!("Failed to write synthetic map stub: {e}"))?;

    let probe_res = ffi::probe_mod(&mod_dir);
    let missing_res = ffi::probe_mod(&temp_root.join("does_not_exist_mod"));
    let _ = fs::remove_dir_all(&temp_root);

    let info = probe_res?;
    if !info.valid
        || info.map_count != 1
        || info.display_name != "SelfTest Mod"
        || info.start_map != "st_start"
        || info.train_map != "st_train"
    {
        return Err(format!("gsr_ffi_probe_mod mismatch: {info:?}"));
    }
    if missing_res.is_ok() {
        return Err("gsr_ffi_probe_mod unexpectedly succeeded on missing directory".to_string());
    }
    println!(
        "[self-test] gsr_ffi_probe_mod OK (display='{}', maps={}, start='{}')",
        info.display_name, info.map_count, info.start_map
    );

    let (smoke_rc, smoke_err) = ffi::run_headless_smoke("null");
    if smoke_rc != 0 {
        return Err(format!(
            "gsr_ffi_run_headless_smoke(\"null\") failed (rc={smoke_rc}): {smoke_err}"
        ));
    }
    println!("[self-test] gsr_ffi_run_headless_smoke(\"null\") OK");

    let (bad_rc, bad_err) = ffi::run_headless_smoke("invalid_rhi_backend_xyz");
    if bad_rc == 0 || bad_err.is_empty() {
        return Err(format!(
            "gsr_ffi_run_headless_smoke invalid backend check failed (rc={bad_rc}, err='{bad_err}')"
        ));
    }
    println!("[self-test] gsr_ffi_run_headless_smoke error buffer OK ('{bad_err}')");

    let mut headless_opts = ffi::LaunchOptions::default();
    headless_opts.headless = true;
    headless_opts.rhi_backend = "null".to_string();
    let (launch_rc, launch_err) = ffi::launch_desktop(&headless_opts);
    if launch_rc != 0 {
        return Err(format!(
            "gsr_ffi_launch_desktop(headless/null) failed (rc={launch_rc}): {launch_err}"
        ));
    }
    println!("[self-test] gsr_ffi_launch_desktop(headless/null) #1 OK");

    let (relaunch_rc, relaunch_err) = ffi::launch_desktop(&headless_opts);
    if relaunch_rc != 0 {
        return Err(format!(
            "gsr_ffi_launch_desktop(headless/null) relaunch #2 failed (rc={relaunch_rc}): {relaunch_err}"
        ));
    }
    println!("[self-test] gsr_ffi_launch_desktop(headless/null) #2 (in-process relaunch) OK");

    println!("[self-test] ALL DIRECT FFI ABI CHECKS PASSED");
    Ok(())
}

fn main() {
    let self_test = std::env::args().any(|arg| arg == "--self-test");
    if self_test {
        SELF_TEST_MODE.store(true, Ordering::Relaxed);
    }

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

    if self_test {
        let code = match run_self_test() {
            Ok(()) => 0,
            Err(err) => {
                eprintln!("[self-test] FAILED: {err}");
                1
            }
        };
        let _ = std::io::stdout().flush();
        let _ = std::io::stderr().flush();
        std::process::exit(code);
    }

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
