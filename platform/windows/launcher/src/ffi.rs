use std::ffi::{CStr, CString};
use std::os::raw::{c_char, c_int};
use std::path::Path;

pub const GSR_AI_STUDIO_SNAP_MAGIC: u32 = 0x4753_4153;
pub const GSR_AI_STUDIO_CMD_MAGIC: u32 = 0x4753_4143;
pub const GSR_AI_STUDIO_ABI_VERSION: u32 = 1;
pub const GSR_AI_STUDIO_DEFAULT_PORT: u16 = 27099;

pub const GSR_AI_CMD_POLL: u8 = 0;
pub const GSR_AI_CMD_SET_STUDIO_ENABLED: u8 = 1;
pub const GSR_AI_CMD_SELECT_BOT_SLOT: u8 = 2;
pub const GSR_AI_CMD_CYCLE_BOT: u8 = 3;
pub const GSR_AI_CMD_SET_CAM_MODE: u8 = 4;
pub const GSR_AI_CMD_SET_SIM_PAUSED: u8 = 5;
pub const GSR_AI_CMD_STEP_SINGLE_TICK: u8 = 6;
pub const GSR_AI_CMD_SET_TIME_SCALE: u8 = 7;
pub const GSR_AI_CMD_SET_BOTS_FROZEN: u8 = 8;
pub const GSR_AI_CMD_SET_COALITION: u8 = 9;
pub const GSR_AI_CMD_PING_SOUND: u8 = 10;
pub const GSR_AI_CMD_SET_CONF_OVERRIDE: u8 = 11;
pub const GSR_AI_CMD_SET_OVERLAY_FLAGS: u8 = 12;
pub const GSR_AI_CMD_SET_RADAR_RANGE: u8 = 13;
pub const GSR_AI_CMD_SET_PIP_MODE: u8 = 14;
pub const GSR_AI_CMD_SET_POSE_FROZEN: u8 = 15;
pub const GSR_AI_CMD_SET_HITBOX_OVERLAY: u8 = 16;
pub const GSR_AI_CMD_TELEPORT_BOT: u8 = 17;
pub const GSR_AI_CMD_PUPPETEER_ACTION: u8 = 18;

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

impl Default for GsrLaunchOptions {
    fn default() -> Self {
        Self {
            base_path: std::ptr::null(),
            game_dir: std::ptr::null(),
            map_path: std::ptr::null(),
            rhi_backend: std::ptr::null(),
            connect_addr: std::ptr::null(),
            player_name: std::ptr::null(),
            exec_cfg: std::ptr::null(),
            startup_cmd: std::ptr::null(),
            port: 0,
            host_listen: 0,
            dedicated: 0,
            headless: 0,
            enable_validation: 0,
            reserved: [0; 2],
        }
    }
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

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct GsrAiUtilityBar {
    pub score: f32,
    pub active: u8,
    pub reserved: [u8; 3],
    pub label: [c_char; 32],
}


#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct GsrAiWeaponSlot {
    pub clip: i32,
    pub reserve: i32,
    pub active: u8,
    pub reserved: [u8; 3],
    pub name: [c_char; 32],
}


#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct GsrAiRadarEdge {
    pub ax: f32,
    pub ay: f32,
    pub bx: f32,
    pub by: f32,
    pub kind: u8,
    pub reserved: [u8; 3],
}


#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct GsrAiRadarBlip {
    pub bot_slot: i32,
    pub x: f32,
    pub y: f32,
    pub yaw_rad: f32,
    pub kind: u8,
    pub reserved: [u8; 3],
}

impl Default for GsrAiRadarBlip {
    fn default() -> Self {
        Self {
            bot_slot: -1,
            x: 0.0,
            y: 0.0,
            yaw_rad: 0.0,
            kind: 0,
            reserved: [0; 3],
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct GsrAiBotSummary {
    pub bot_id: i32,
    pub health: i32,
    pub armor: i32,
    pub confidence: f32,
    pub team: u8,
    pub alive: u8,
    pub reserved: [u8; 2],
    pub name: [c_char; 28],
    pub intent: [c_char; 16],
}

impl Default for GsrAiBotSummary {
    fn default() -> Self {
        Self {
            bot_id: -1,
            health: 0,
            armor: 0,
            confidence: 0.0,
            team: 0,
            alive: 0,
            reserved: [0; 2],
            name: [0; 28],
            intent: [0; 16],
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct GsrAiStudioSnapshot {
    pub magic: u32,
    pub abi_version: u32,
    pub frame_index: u64,
    pub engine_active: u8,
    pub has_world: u8,
    pub studio_enabled: u8,
    pub game_mode: u8,
    pub sim_paused: u8,
    pub bots_frozen: u8,
    pub coalition_active: u8,
    pub cam_mode: u8,
    pub show_3d_paths: u8,
    pub show_3d_nav: u8,
    pub show_3d_pickups: u8,
    pub conf_override_active: u8,
    pub enemy_visible: u8,
    pub near_cover: u8,
    pub crouch_ceiling: u8,
    pub bot_alive: u8,
    pub time_scale: f32,
    pub radar_range_u: f32,
    pub bounty_target_id: i32,
    pub bot_count: i32,
    pub selected_slot: i32,
    pub bot_id: i32,
    pub health: i32,
    pub armor: i32,
    pub speed_ups: f32,
    pub yaw_deg: f32,
    pub pitch_deg: f32,
    pub pos_x: f32,
    pub pos_y: f32,
    pub pos_z: f32,
    pub clip: i32,
    pub reserve: i32,
    pub conf_total: f32,
    pub conf_vitals: f32,
    pub conf_weapon: f32,
    pub conf_allies: f32,
    pub conf_terrain: f32,
    pub conf_momentum: f32,
    pub awareness_pct: f32,
    pub nav_node_id: i32,
    pub local_exposure: f32,
    pub local_danger: f32,
    pub path_wp_idx: i32,
    pub path_wp_count: i32,
    pub roster_count: u32,
    pub inventory_count: u32,
    pub utility_count: u32,
    pub radar_edge_count: u32,
    pub radar_blip_count: u32,
    pub pip_mode: u8,
    pub pose_frozen: u8,
    pub show_hitboxes: u8,
    pub reserved_b1: u8,
    pub map_name: [c_char; 64],
    pub game_dir: [c_char; 32],
    pub bot_name: [c_char; 32],
    pub team_label: [c_char; 16],
    pub intent_label: [c_char; 24],
    pub stance_label: [c_char; 24],
    pub active_weapon: [c_char; 32],
    pub threat_summary: [c_char; 64],
    pub hearing_summary: [c_char; 64],
    pub coalition_summary: [c_char; 64],
    pub pickup_goal_summary: [c_char; 64],
    pub roster: [GsrAiBotSummary; 16],
    pub inventory: [GsrAiWeaponSlot; 10],
    pub utility_bars: [GsrAiUtilityBar; 6],
    pub radar_edges: [GsrAiRadarEdge; 64],
    pub radar_blips: [GsrAiRadarBlip; 48],
}

impl Default for GsrAiStudioSnapshot {
    fn default() -> Self {
        Self {
            magic: 0,
            abi_version: 0,
            frame_index: 0,
            engine_active: 0,
            has_world: 0,
            studio_enabled: 0,
            game_mode: 0,
            sim_paused: 0,
            bots_frozen: 0,
            coalition_active: 0,
            cam_mode: 0,
            show_3d_paths: 1,
            show_3d_nav: 1,
            show_3d_pickups: 1,
            conf_override_active: 0,
            enemy_visible: 0,
            near_cover: 0,
            crouch_ceiling: 0,
            bot_alive: 0,
            time_scale: 1.0,
            radar_range_u: 1024.0,
            bounty_target_id: -1,
            bot_count: 0,
            selected_slot: 0,
            bot_id: -1,
            health: 0,
            armor: 0,
            speed_ups: 0.0,
            yaw_deg: 0.0,
            pitch_deg: 0.0,
            pos_x: 0.0,
            pos_y: 0.0,
            pos_z: 0.0,
            clip: 0,
            reserve: 0,
            conf_total: 0.0,
            conf_vitals: 0.0,
            conf_weapon: 0.0,
            conf_allies: 0.0,
            conf_terrain: 0.0,
            conf_momentum: 0.0,
            awareness_pct: 0.0,
            nav_node_id: -1,
            local_exposure: 0.0,
            local_danger: 0.0,
            path_wp_idx: 0,
            path_wp_count: 0,
            roster_count: 0,
            inventory_count: 0,
            utility_count: 0,
            radar_edge_count: 0,
            radar_blip_count: 0,
            pip_mode: 0,
            pose_frozen: 0,
            show_hitboxes: 0,
            reserved_b1: 0,
            map_name: [0; 64],
            game_dir: [0; 32],
            bot_name: [0; 32],
            team_label: [0; 16],
            intent_label: [0; 24],
            stance_label: [0; 24],
            active_weapon: [0; 32],
            threat_summary: [0; 64],
            hearing_summary: [0; 64],
            coalition_summary: [0; 64],
            pickup_goal_summary: [0; 64],
            roster: [GsrAiBotSummary::default(); 16],
            inventory: [GsrAiWeaponSlot::default(); 10],
            utility_bars: [GsrAiUtilityBar::default(); 6],
            radar_edges: [GsrAiRadarEdge::default(); 64],
            radar_blips: [GsrAiRadarBlip::default(); 48],
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct GsrAiStudioCommand {
    pub magic: u32,
    pub kind: u8,
    pub flag_val: u8,
    pub reserved: u16,
    pub int_arg: i32,
    pub float_arg: f32,
}

impl Default for GsrAiStudioCommand {
    fn default() -> Self {
        Self {
            magic: GSR_AI_STUDIO_CMD_MAGIC,
            kind: GSR_AI_CMD_POLL,
            flag_val: 0,
            reserved: 0,
            int_arg: 0,
            float_arg: 0.0,
        }
    }
}

impl GsrAiStudioCommand {
    pub fn new(kind: u8, flag_val: u8, int_arg: i32, float_arg: f32) -> Self {
        Self {
            magic: GSR_AI_STUDIO_CMD_MAGIC,
            kind,
            flag_val,
            reserved: 0,
            int_arg,
            float_arg,
        }
    }
}

extern "C" {
    pub fn gsr_ffi_version() -> *const c_char;
    pub fn gsr_ffi_default_launch_options(out_opts: *mut GsrLaunchOptions);
    pub fn gsr_ffi_probe_mod(mod_dir_utf8: *const c_char, out_info: *mut GsrModInfo) -> c_int;
    pub fn gsr_ffi_run_headless_smoke(
        rhi_backend_utf8: *const c_char,
        err_buf: *mut c_char,
        err_cap: usize,
    ) -> c_int;
    pub fn gsr_ffi_launch_desktop(
        opts: *const GsrLaunchOptions,
        err_buf: *mut c_char,
        err_cap: usize,
    ) -> c_int;
    pub fn gsr_ffi_get_ai_studio_snapshot(out_snapshot: *mut GsrAiStudioSnapshot) -> c_int;
    pub fn gsr_ffi_send_ai_studio_command(cmd: *const GsrAiStudioCommand) -> c_int;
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

pub fn fixed_buf_to_string(buf: &[c_char]) -> String {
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
        let mut raw = default_launch_options_raw();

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

pub fn default_launch_options_raw() -> GsrLaunchOptions {
    let mut raw = GsrLaunchOptions::default();
    unsafe { gsr_ffi_default_launch_options(&mut raw) };
    raw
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

pub fn probe_mod(mod_dir: &Path) -> Result<ModInfo, String> {
    let mod_dir_str = mod_dir.to_string_lossy();
    let fallback_name = mod_dir
        .file_name()
        .and_then(|n| n.to_str())
        .unwrap_or("")
        .to_string();

    let c_mod_dir = make_cstring(&mod_dir_str);
    let mut raw_info = GsrModInfo::default();

    let rc = unsafe { gsr_ffi_probe_mod(c_mod_dir.as_ptr(), &mut raw_info) };
    if rc != 0 && raw_info.valid == 0 {
        return Err(format!("gsr_ffi_probe_mod failed with code {rc}"));
    }

    let dir_name = fixed_buf_to_string(&raw_info.dir_name);
    let display_name = fixed_buf_to_string(&raw_info.display_name);

    Ok(ModInfo {
        valid: raw_info.valid != 0,
        map_count: raw_info.map_count,
        dir_name: if dir_name.is_empty() {
            fallback_name.clone()
        } else {
            dir_name
        },
        display_name: if display_name.is_empty() {
            fallback_name
        } else {
            display_name
        },
        start_map: fixed_buf_to_string(&raw_info.start_map),
        train_map: fixed_buf_to_string(&raw_info.train_map),
    })
}

pub fn run_headless_smoke(rhi_backend: &str) -> (i32, String) {
    let backend = if rhi_backend.trim().is_empty() {
        "null"
    } else {
        rhi_backend.trim()
    };
    let c_backend = make_cstring(backend);
    let mut err_buf = [0 as c_char; 512];
    let rc = unsafe {
        gsr_ffi_run_headless_smoke(c_backend.as_ptr(), err_buf.as_mut_ptr(), err_buf.len())
    };
    (rc as i32, fixed_buf_to_string(&err_buf))
}

pub fn launch_desktop(options: &LaunchOptions) -> (i32, String) {
    let owned = OwnedCStringLaunchOptions::from_safe(options);
    let mut err_buf = [0 as c_char; 512];
    let rc = unsafe {
        gsr_ffi_launch_desktop(&owned.raw, err_buf.as_mut_ptr(), err_buf.len())
    };
    (rc as i32, fixed_buf_to_string(&err_buf))
}

pub fn get_ai_studio_snapshot(out: &mut GsrAiStudioSnapshot) -> i32 {
    unsafe { gsr_ffi_get_ai_studio_snapshot(out) as i32 }
}

pub fn send_ai_studio_command(cmd: &GsrAiStudioCommand) -> i32 {
    unsafe { gsr_ffi_send_ai_studio_command(cmd) as i32 }
}

pub fn verify_abi_layout() -> Result<(), String> {
    let expected_opts_size = 8 * std::mem::size_of::<*const c_char>() + 8;
    let actual_opts_size = std::mem::size_of::<GsrLaunchOptions>();
    if actual_opts_size != expected_opts_size {
        return Err(format!(
            "GsrLaunchOptions size mismatch: got {actual_opts_size}, expected {expected_opts_size}"
        ));
    }
    let expected_mod_size = 328usize;
    let actual_mod_size = std::mem::size_of::<GsrModInfo>();
    if actual_mod_size != expected_mod_size {
        return Err(format!(
            "GsrModInfo size mismatch: got {actual_mod_size}, expected {expected_mod_size}"
        ));
    }
    let checks: &[(&str, usize, usize)] = &[
        ("GsrAiUtilityBar", std::mem::size_of::<GsrAiUtilityBar>(), 40),
        ("GsrAiWeaponSlot", std::mem::size_of::<GsrAiWeaponSlot>(), 44),
        ("GsrAiRadarEdge", std::mem::size_of::<GsrAiRadarEdge>(), 20),
        ("GsrAiRadarBlip", std::mem::size_of::<GsrAiRadarBlip>(), 20),
        ("GsrAiBotSummary", std::mem::size_of::<GsrAiBotSummary>(), 64),
        ("GsrAiStudioSnapshot", std::mem::size_of::<GsrAiStudioSnapshot>(), 4592),
        ("GsrAiStudioCommand", std::mem::size_of::<GsrAiStudioCommand>(), 16),
    ];
    for &(name, actual, expected) in checks {
        if actual != expected {
            return Err(format!(
                "{name} size mismatch: got {actual}, expected {expected}"
            ));
        }
    }
    Ok(())
}

pub fn cstr_ptr_preview(ptr: *const c_char) -> String {
    cstr_ptr_to_string(ptr)
}
