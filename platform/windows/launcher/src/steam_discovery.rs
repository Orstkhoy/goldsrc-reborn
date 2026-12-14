use crate::ffi::{self, ModInfo};
use std::collections::HashSet;
use std::fs;
use std::path::{Path, PathBuf};

#[derive(Debug, Clone)]
pub struct DiscoveredMod {
    pub info: ModInfo,
    pub maps: Vec<String>,
}

#[cfg(windows)]
fn read_steam_roots_from_registry() -> Vec<PathBuf> {
    use winreg::enums::{HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE, KEY_READ};
    use winreg::RegKey;

    let mut roots = Vec::new();

    let hkcu = RegKey::predef(HKEY_CURRENT_USER);
    if let Ok(key) = hkcu.open_subkey_with_flags(r"Software\Valve\Steam", KEY_READ) {
        if let Ok(path) = key.get_value::<String, _>("SteamPath") {
            let trimmed = path.trim();
            if !trimmed.is_empty() {
                roots.push(PathBuf::from(trimmed));
            }
        }
    }

    let hklm = RegKey::predef(HKEY_LOCAL_MACHINE);
    if let Ok(key) =
        hklm.open_subkey_with_flags(r"SOFTWARE\WOW6432Node\Valve\Steam", KEY_READ)
    {
        if let Ok(path) = key.get_value::<String, _>("InstallPath") {
            let trimmed = path.trim();
            if !trimmed.is_empty() {
                roots.push(PathBuf::from(trimmed));
            }
        }
    }

    roots
}

#[cfg(not(windows))]
fn read_steam_roots_from_registry() -> Vec<PathBuf> {
    Vec::new()
}

fn unescape_vdf_path(raw: &str) -> String {
    raw.replace("\\\\", "\\")
}

fn parse_library_folders_vdf(vdf_path: &Path) -> Vec<PathBuf> {
    let Ok(contents) = fs::read_to_string(vdf_path) else {
        return Vec::new();
    };

    let mut folders = Vec::new();
    for line in contents.lines() {
        let mut tokens = Vec::new();
        let mut chars = line.chars().peekable();
        while let Some(c) = chars.next() {
            if c == '"' {
                let mut val = String::new();
                while let Some(next_c) = chars.next() {
                    if next_c == '\\' {
                        if let Some(escaped) = chars.next() {
                            val.push(escaped);
                        }
                    } else if next_c == '"' {
                        break;
                    } else {
                        val.push(next_c);
                    }
                }
                tokens.push(val);
            }
        }

        if tokens.len() >= 2 {
            let key = tokens[0].as_str();
            let val = tokens[1].as_str();
            let is_legacy_index = !key.is_empty() && key.chars().all(|c| c.is_ascii_digit());
            if (key.eq_ignore_ascii_case("path") || is_legacy_index) && !val.is_empty() {
                let path = PathBuf::from(unescape_vdf_path(val));
                if path.exists() {
                    folders.push(path);
                }
            }
        }
    }

    folders
}

pub fn discover_half_life_dir() -> Option<PathBuf> {
    let mut steam_roots = read_steam_roots_from_registry();

    if cfg!(windows) {
        for fallback in [
            r"C:\Program Files (x86)\Steam",
            r"C:\Program Files\Steam",
            r"D:\Steam",
            r"D:\SteamLibrary",
        ] {
            let p = PathBuf::from(fallback);
            if p.exists() {
                steam_roots.push(p);
            }
        }
    }

    let mut seen_libraries = HashSet::new();
    let mut library_dirs = Vec::new();

    for root in steam_roots {
        if seen_libraries.insert(root.clone()) {
            library_dirs.push(root.clone());
        }
        let vdf = root.join("steamapps").join("libraryfolders.vdf");
        if vdf.is_file() {
            for lib in parse_library_folders_vdf(&vdf) {
                if seen_libraries.insert(lib.clone()) {
                    library_dirs.push(lib);
                }
            }
        }
    }

    for lib in library_dirs {
        let candidate = lib.join("steamapps").join("common").join("Half-Life");
        if candidate.is_dir() {
            return Some(candidate);
        }
    }

    None
}

pub fn pick_half_life_folder() -> Option<PathBuf> {
    rfd::FileDialog::new()
        .set_title("Select Half-Life Base Directory")
        .pick_folder()
}

pub fn scan_maps(base_path: &Path, mod_dir: &str) -> Vec<String> {
    let maps_dir = base_path.join(mod_dir).join("maps");
    let Ok(entries) = fs::read_dir(&maps_dir) else {
        return Vec::new();
    };

    let mut maps = Vec::new();
    for entry in entries.flatten() {
        let path = entry.path();
        if path.is_file() {
            if let Some(ext) = path.extension().and_then(|e| e.to_str()) {
                if ext.eq_ignore_ascii_case("bsp") {
                    if let Some(stem) = path.file_stem().and_then(|s| s.to_str()) {
                        maps.push(stem.to_string());
                    }
                }
            }
        }
    }

    maps.sort_by_key(|a| a.to_ascii_lowercase());
    maps
}

pub fn scan_mods(base_path: &Path) -> Vec<DiscoveredMod> {
    let Ok(entries) = fs::read_dir(base_path) else {
        return Vec::new();
    };

    let base_str = base_path.to_string_lossy();
    let mut mods = Vec::new();

    for entry in entries.flatten() {
        let path = entry.path();
        if !path.is_dir() {
            continue;
        }
        let Some(dir_name) = path.file_name().and_then(|n| n.to_str()) else {
            continue;
        };

        let has_liblist = path.join("liblist.gam").is_file();
        let has_maps = path.join("maps").is_dir();
        if !has_liblist && !has_maps {
            continue;
        }

        let maps = scan_maps(base_path, dir_name);
        let info = match ffi::probe_mod(&base_str, dir_name) {
            Ok(mut probed) => {
                if probed.map_count == 0 && !maps.is_empty() {
                    probed.map_count = maps.len() as u32;
                }
                probed
            }
            Err(_) => ModInfo {
                valid: has_liblist,
                map_count: maps.len() as u32,
                dir_name: dir_name.to_string(),
                display_name: dir_name.to_string(),
                start_map: String::new(),
                train_map: String::new(),
            },
        };

        mods.push(DiscoveredMod { info, maps });
    }

    mods.sort_by(|a, b| {
        let a_valve = a.info.dir_name.eq_ignore_ascii_case("valve");
        let b_valve = b.info.dir_name.eq_ignore_ascii_case("valve");
        match (a_valve, b_valve) {
            (true, false) => std::cmp::Ordering::Less,
            (false, true) => std::cmp::Ordering::Greater,
            _ => a
                .info
                .display_name
                .to_ascii_lowercase()
                .cmp(&b.info.display_name.to_ascii_lowercase()),
        }
    });

    mods
}
