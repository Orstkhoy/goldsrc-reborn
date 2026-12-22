use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::fs;
use std::path::PathBuf;

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct FavoriteServer {
    pub name: String,
    pub address: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(default)]
pub struct BotProfileConfig {
    pub bot_quota: u32,
    pub bot_difficulty: u8,
    pub bot_debug: u8,
    pub bot_aggression: f32,
    pub bot_teamwork: f32,
    pub custom_names: String,
}

impl Default for BotProfileConfig {
    fn default() -> Self {
        Self {
            bot_quota: 0,
            bot_difficulty: 1,
            bot_debug: 0,
            bot_aggression: 0.5,
            bot_teamwork: 0.5,
            custom_names: String::new(),
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(default)]
pub struct RayTracingProfileConfig {
    pub rt_mode: u8,
    pub rt_denoiser: String,
    pub upscaler: String,
    pub upscaler_quality: String,
    pub frame_gen: String,
    pub reflex: String,
    pub rt_debug: u8,
    pub hd_textures: bool,
    /// Per-mod HD texture pack selection: "" = Auto (*_addon / *_hd), "off" = Classic 1998,
    /// or absolute path to an explicit .zip/.pk3 pack mounted at highest VFS priority.
    pub hd_pack_by_mod: BTreeMap<String, String>,
    pub auto_fetch_runtimes: bool,
}

impl Default for RayTracingProfileConfig {
    fn default() -> Self {
        Self {
            rt_mode: 0,
            rt_denoiser: "auto".to_string(),
            upscaler: "off".to_string(),
            upscaler_quality: "quality".to_string(),
            frame_gen: "off".to_string(),
            reflex: "auto".to_string(),
            rt_debug: 0,
            hd_textures: true,
            hd_pack_by_mod: BTreeMap::new(),
            auto_fetch_runtimes: true,
        }
    }
}

impl RayTracingProfileConfig {
    pub fn active_hd_pack_for(&self, mod_dir: &str) -> &str {
        let key = if mod_dir.trim().is_empty() {
            "valve".to_string()
        } else {
            mod_dir.trim().to_ascii_lowercase()
        };
        if let Some(val) = self.hd_pack_by_mod.get(&key) {
            return val.as_str();
        }
        if self.hd_textures {
            ""
        } else {
            "off"
        }
    }

    pub fn set_hd_pack_for(&mut self, mod_dir: &str, value: String) {
        let key = if mod_dir.trim().is_empty() {
            "valve".to_string()
        } else {
            mod_dir.trim().to_ascii_lowercase()
        };
        self.hd_pack_by_mod.insert(key, value);
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(default)]
pub struct LauncherProfile {
    pub base_path: String,
    pub selected_mod: String,
    pub selected_map: String,
    pub rhi_backend: String,
    pub enable_validation: bool,
    pub player_name: String,
    pub exec_cfg: String,
    pub startup_cmd: String,
    pub connect_addr: String,
    pub port: u16,
    pub favorites: Vec<FavoriteServer>,
    pub bots: BotProfileConfig,
    pub rt: RayTracingProfileConfig,
}

impl Default for LauncherProfile {
    fn default() -> Self {
        Self {
            base_path: String::new(),
            selected_mod: "valve".to_string(),
            selected_map: String::new(),
            rhi_backend: "auto".to_string(),
            enable_validation: false,
            player_name: "Player".to_string(),
            exec_cfg: String::new(),
            startup_cmd: String::new(),
            connect_addr: "127.0.0.1:27015".to_string(),
            port: 27015,
            favorites: Vec::new(),
            bots: BotProfileConfig::default(),
            rt: RayTracingProfileConfig::default(),
        }
    }
}

impl LauncherProfile {
    pub fn profile_path() -> PathBuf {
        if let Some(appdata) = std::env::var_os("APPDATA") {
            return PathBuf::from(appdata)
                .join("GoldSrcReborn")
                .join("launcher_profile.json");
        }
        if let Some(home) = std::env::var_os("HOME") {
            return PathBuf::from(home)
                .join(".config")
                .join("GoldSrcReborn")
                .join("launcher_profile.json");
        }
        PathBuf::from("launcher_profile.json")
    }

    pub fn load() -> Self {
        let path = Self::profile_path();
        let Ok(contents) = fs::read_to_string(&path) else {
            return Self::default();
        };
        serde_json::from_str(&contents).unwrap_or_default()
    }

    pub fn save(&self) -> Result<(), String> {
        let path = Self::profile_path();
        if let Some(parent) = path.parent() {
            fs::create_dir_all(parent)
                .map_err(|e| format!("Failed to create profile directory: {e}"))?;
        }
        let json = serde_json::to_string_pretty(self)
            .map_err(|e| format!("Failed to serialize profile: {e}"))?;
        fs::write(&path, json).map_err(|e| format!("Failed to write profile: {e}"))?;
        Ok(())
    }
}
