use std::ffi::{CStr, CString};
use std::os::raw::{c_char, c_int};

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct GsrLaunchOptions {
    pub base_path: *const c_char,
    pub game_dir: *const c_char,
    pub map_path: *const c_char,
    pub rhi_backend: *const c_char,
    pub connect_addr: *const c_char,
    pub player_name: *const c_char,
    pub exec_cfg: *const c_char,
    pub startup_cmd: *const c_char,
    pub port: u16,
    pub host_listen: u8,
    pub dedicated: u8,
    pub headless: u8,
    pub enable_validation: u8,
    pub reserved: [u8; 2],
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct GsrModInfo {
    pub valid: u8,
    pub map_count: u32,
    pub dir_name: [c_char; 64],
    pub display_name: [c_char; 128],
    pub start_map: [c_char; 64],
    pub train_map: [c_char; 64],
}

impl Default for GsrModInfo {
    fn default() -> Self {
        Self {
            valid: 0,
            map_count: 0,
            dir_name: [0; 64],
            display_name: [0; 128],
            start_map: [0; 64],
            train_map: [0; 64],
        }
    }
}

extern "C" {
    pub fn gsr_ffi_version() -> *const c_char;
    pub fn gsr_ffi_default_launch_options() -> GsrLaunchOptions;
    pub fn gsr_ffi_probe_mod(
        base_path: *const c_char,
        game_dir: *const c_char,
        out_info: *mut GsrModInfo,
    ) -> c_int;
    pub fn gsr_ffi_run_headless_smoke(options: *const GsrLaunchOptions) -> c_int;
    pub fn gsr_ffi_launch_desktop(options: *const GsrLaunchOptions) -> c_int;
}

#[derive(Debug, Clone)]
pub struct LaunchOptions {
    pub base_path: String,
    pub game_dir: String,
    pub map_path: Option<String>,
    pub rhi_backend: String,
    pub connect_addr: Option<String>,
    pub player_name: String,
    pub exec_cfg: Option<String>,
    pub startup_cmd: Option<String>,
    pub port: u16,
    pub host_listen: bool,
    pub dedicated: bool,
    pub headless: bool,
    pub enable_validation: bool,
}

impl Default for LaunchOptions {
    fn default() -> Self {
        Self {
            base_path: String::new(),
            game_dir: "valve".to_string(),
            map_path: None,
            rhi_backend: "auto".to_string(),
            connect_addr: None,
            player_name: "Player".to_string(),
            exec_cfg: None,
            startup_cmd: None,
            port: 27015,
            host_listen: false,
            dedicated: false,
            headless: false,
            enable_validation: false,
        }
    }
}

#[derive(Debug, Clone, Default)]
pub struct ModInfo {
    pub valid: bool,
    pub map_count: u32,
    pub dir_name: String,
    pub display_name: String,
    pub start_map: String,
    pub train_map: String,
}

fn cstr_ptr_to_string(ptr: *const c_char) -> String {
    if ptr.is_null() {
        return String::new();
    }
    unsafe { CStr::from_ptr(ptr) }
        .to_string_lossy()
        .into_owned()
}

fn fixed_buf_to_string(buf: &[c_char]) -> String {
    let bytes: Vec<u8> = buf
        .iter()
        .take_while(|&&c| c != 0)
        .map(|&c| c as u8)
        .collect();
    String::from_utf8_lossy(&bytes).into_owned()
}

fn make_cstring(value: &str) -> CString {
    let sanitized = if value.contains('\0') {
        value.replace('\0', "")
    } else {
        value.to_string()
    };
    CString::new(sanitized).unwrap_or_default()
}

fn make_optional_cstring(value: Option<&str>) -> Option<CString> {
    value
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .map(make_cstring)
}

struct OwnedCStringLaunchOptions {
    _base_path: Option<CString>,
    _game_dir: Option<CString>,
    _map_path: Option<CString>,
    _rhi_backend: Option<CString>,
    _connect_addr: Option<CString>,
    _player_name: Option<CString>,
    _exec_cfg: Option<CString>,
    _startup_cmd: Option<CString>,
    raw: GsrLaunchOptions,
}

impl OwnedCStringLaunchOptions {
    fn from_safe(opts: &LaunchOptions) -> Self {
        let mut raw = unsafe { gsr_ffi_default_launch_options() };

        let base_path = make_optional_cstring(Some(&opts.base_path));
        let game_dir = make_optional_cstring(Some(&opts.game_dir));
        let map_path = make_optional_cstring(opts.map_path.as_deref());
        let rhi_backend = make_optional_cstring(Some(&opts.rhi_backend));
        let connect_addr = make_optional_cstring(opts.connect_addr.as_deref());
        let player_name = make_optional_cstring(Some(&opts.player_name));
        let exec_cfg = make_optional_cstring(opts.exec_cfg.as_deref());
        let startup_cmd = make_optional_cstring(opts.startup_cmd.as_deref());

        raw.base_path = base_path.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        raw.game_dir = game_dir.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        raw.map_path = map_path.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        raw.rhi_backend = rhi_backend.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        raw.connect_addr = connect_addr.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        raw.player_name = player_name.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        raw.exec_cfg = exec_cfg.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        raw.startup_cmd = startup_cmd.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
        raw.port = opts.port;
        raw.host_listen = u8::from(opts.host_listen);
        raw.dedicated = u8::from(opts.dedicated);
        raw.headless = u8::from(opts.headless);
        raw.enable_validation = u8::from(opts.enable_validation);

        Self {
            _base_path: base_path,
            _game_dir: game_dir,
            _map_path: map_path,
            _rhi_backend: rhi_backend,
            _connect_addr: connect_addr,
            _player_name: player_name,
            _exec_cfg: exec_cfg,
            _startup_cmd: startup_cmd,
            raw,
        }
    }
}

pub fn ffi_version() -> String {
    let ptr = unsafe { gsr_ffi_version() };
    let ver = cstr_ptr_to_string(ptr);
    if ver.is_empty() {
        "unknown".to_string()
    } else {
        ver
    }
}

pub fn probe_mod(base_path: &str, game_dir: &str) -> Result<ModInfo, String> {
    let c_base = make_cstring(base_path);
    let c_game = make_cstring(game_dir);
    let mut raw_info = GsrModInfo::default();

    let rc = unsafe { gsr_ffi_probe_mod(c_base.as_ptr(), c_game.as_ptr(), &mut raw_info) };
    if rc != 0 && raw_info.valid == 0 {
        return Err(format!("gsr_ffi_probe_mod failed with code {rc}"));
    }

    let dir_name = fixed_buf_to_string(&raw_info.dir_name);
    let display_name = fixed_buf_to_string(&raw_info.display_name);

    Ok(ModInfo {
        valid: raw_info.valid != 0,
        map_count: raw_info.map_count,
        dir_name: if dir_name.is_empty() {
            game_dir.to_string()
        } else {
            dir_name
        },
        display_name: if display_name.is_empty() {
            game_dir.to_string()
        } else {
            display_name
        },
        start_map: fixed_buf_to_string(&raw_info.start_map),
        train_map: fixed_buf_to_string(&raw_info.train_map),
    })
}

pub fn run_headless_smoke(options: &LaunchOptions) -> i32 {
    let mut smoke_opts = options.clone();
    smoke_opts.headless = true;
    let owned = OwnedCStringLaunchOptions::from_safe(&smoke_opts);
    unsafe { gsr_ffi_run_headless_smoke(&owned.raw) as i32 }
}

pub fn launch_desktop(options: &LaunchOptions) -> i32 {
    let owned = OwnedCStringLaunchOptions::from_safe(options);
    unsafe { gsr_ffi_launch_desktop(&owned.raw) as i32 }
}
