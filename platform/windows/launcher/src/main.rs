#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod ai_studio;
mod ffi;
mod hd_packs;
mod profile;
mod sdks;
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

    let headless_opts = ffi::LaunchOptions {
        headless: true,
        rhi_backend: "null".to_string(),
        ..Default::default()
    };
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

    let null_snap_rc = unsafe { ffi::gsr_ffi_get_ai_studio_snapshot(std::ptr::null_mut()) };
    let null_cmd_rc = unsafe { ffi::gsr_ffi_send_ai_studio_command(std::ptr::null()) };
    if null_snap_rc != -1 || null_cmd_rc != -1 {
        return Err(format!(
            "AI Studio FFI null guard failed (snap_rc={null_snap_rc}, cmd_rc={null_cmd_rc})"
        ));
    }
    let mut idle_snap = ffi::GsrAiStudioSnapshot::default();
    let idle_snap_rc = ffi::get_ai_studio_snapshot(&mut idle_snap);
    let idle_cmd_rc = ffi::send_ai_studio_command(&ffi::GsrAiStudioCommand::default());
    if idle_snap_rc != 0 || idle_snap.engine_active != 0 || idle_cmd_rc != 0 {
        return Err(format!(
            "AI Studio FFI idle check failed (snap_rc={idle_snap_rc}, active={}, cmd_rc={idle_cmd_rc})",
            idle_snap.engine_active
        ));
    }
    println!(
        "[self-test] gsr_ffi_get_ai_studio_snapshot & gsr_ffi_send_ai_studio_command OK (snapshot={}B, cmd={}B)",
        std::mem::size_of::<ffi::GsrAiStudioSnapshot>(),
        std::mem::size_of::<ffi::GsrAiStudioCommand>()
    );

    let pack_root = std::env::temp_dir().join(format!(
        "gsr_launcher_pack_selftest_{}",
        std::process::id()
    ));
    let _ = fs::remove_dir_all(&pack_root);
    fs::create_dir_all(pack_root.join("hd_packs"))
        .and_then(|_| fs::create_dir_all(pack_root.join("cstrike_addon")))
        .map_err(|e| format!("Failed to create HD pack self-test dir: {e}"))?;
    let cs_modern = pack_root.join("hd_packs").join("cstrike_modern_2026.zip");
    let valve_modern = pack_root.join("hd_packs").join("valve_modern_2026.zip");
    let cs_classic = pack_root
        .join("cstrike_addon")
        .join("cstrike_nano_banana3_hero.zip");
    fs::write(&cs_modern, b"PK\x05\x06").map_err(|e| e.to_string())?;
    fs::write(&valve_modern, b"PK\x05\x06").map_err(|e| e.to_string())?;
    fs::write(&cs_classic, b"PK\x05\x06").map_err(|e| e.to_string())?;

    let known_mods = vec!["valve".to_string(), "cstrike".to_string()];
    let found_cs = hd_packs::scan_hd_packs(&pack_root, "cstrike", &known_mods);
    let cs_cmds = hd_packs::build_hd_pack_startup_cmds(&cs_modern.to_string_lossy(), "cstrike");
    let off_cmds = hd_packs::build_hd_pack_startup_cmds(hd_packs::PACK_OFF, "cstrike");
    let _ = fs::remove_dir_all(&pack_root);

    if found_cs.len() != 3 || !found_cs[0].matches_selected_mod || found_cs[0].display_name != "Modern 2026" {
        return Err(format!("hd_packs::scan_hd_packs unexpected result: {found_cs:?}"));
    }
    if cs_cmds.len() != 3
        || cs_cmds[0] != "r_hd_textures 1"
        || !cs_cmds[1].contains("cstrike_modern_2026.zip")
        || !cs_cmds[2].contains("valve_modern_2026.zip")
    {
        return Err(format!(
            "hd_packs::build_hd_pack_startup_cmds companion pairing mismatch: {cs_cmds:?}"
        ));
    }
    if off_cmds != vec!["r_hd_textures 0".to_string()] {
        return Err(format!("hd_packs off command mismatch: {off_cmds:?}"));
    }
    println!("[self-test] hd_packs discovery & companion pairing OK");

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

    // Victory-style CLI runtime DLL fetchers (--get-dlss, --get-fsr, --get-d3d12, --get-runtimes).
    let args: Vec<String> = std::env::args().collect();
    if args.iter().any(|a| {
        matches!(
            a.as_str(),
            "--get-dlss" | "--get-fsr" | "--get-d3d12" | "--get-runtimes"
        )
    }) {
        let mut exit_code = 0;
        let run_step = |label: &str, res: Result<String, String>| -> bool {
            match res {
                Ok(out) => {
                    if !out.is_empty() {
                        println!("{out}");
                    }
                    true
                }
                Err(err) => {
                    eprintln!("[{label}] FAILED: {err}");
                    false
                }
            }
        };
        if args.iter().any(|a| a == "--get-runtimes") {
            if !run_step("get-runtimes", sdks::get_all_runtimes(false)) {
                exit_code = 1;
            }
        } else {
            if args.iter().any(|a| a == "--get-dlss") && !run_step("get-dlss", sdks::get_dlss(false)) {
                exit_code = 1;
            }
            if args.iter().any(|a| a == "--get-fsr") && !run_step("get-fsr", sdks::get_fsr(false)) {
                exit_code = 1;
            }
            if args.iter().any(|a| a == "--get-d3d12") && !run_step("get-d3d12", sdks::get_d3d12(false)) {
                exit_code = 1;
            }
        }
        let _ = std::io::stdout().flush();
        let _ = std::io::stderr().flush();
        std::process::exit(exit_code);
    }

    // Wire GSR_STREAMLINE_DIR / GSR_DLSS_PATH / GSR_FSR_PATH / GSR_AGILITY_DIR on main thread
    // before UI or engine worker threads spawn.
    let _ = sdks::auto_wire_runtime_paths();

    let start_ai_studio = std::env::args().any(|arg| arg == "--ai-studio");
    let win_title = if start_ai_studio {
        "GoldSrc Reborn — Rust AI Debug Studio"
    } else {
        "GoldSrc Reborn Launcher"
    };

    let native_options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_inner_size([1180.0, 760.0])
            .with_min_inner_size([880.0, 580.0])
            .with_title(win_title),
        hardware_acceleration: eframe::HardwareAcceleration::Preferred,
        ..Default::default()
    };

    if let Err(err) = eframe::run_native(
        win_title,
        native_options,
        Box::new(move |cc| Ok(Box::new(LauncherApp::new(cc, start_ai_studio)))),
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
