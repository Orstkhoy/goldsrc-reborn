use std::collections::HashSet;
use std::fs;
use std::path::{Path, PathBuf};

pub const PACK_AUTO: &str = "";
pub const PACK_OFF: &str = "off";

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DiscoveredHdPack {
    pub path: PathBuf,
    pub path_str: String,
    pub display_name: String,
    pub source_dir: String,
    pub file_name: String,
    pub size_bytes: u64,
    pub matches_selected_mod: bool,
}

impl DiscoveredHdPack {
    pub fn dropdown_label(&self) -> String {
        let size = format_size(self.size_bytes);
        let stem = self
            .path
            .file_stem()
            .and_then(|s| s.to_str())
            .unwrap_or(&self.file_name);
        if self.display_name.eq_ignore_ascii_case(stem) {
            format!("{} ({}) [{}]", self.file_name, size, self.source_dir)
        } else {
            format!(
                "{} — {} ({}) [{}]",
                self.display_name, self.file_name, size, self.source_dir
            )
        }
    }
}

pub fn format_size(bytes: u64) -> String {
    const GIB: f64 = 1_073_741_824.0;
    const MIB: f64 = 1_048_576.0;
    const KIB: f64 = 1_024.0;

    let b = bytes as f64;
    if b >= GIB {
        format!("{:.2} GB", b / GIB)
    } else if b >= MIB {
        format!("{:.0} MB", b / MIB)
    } else if b >= KIB {
        format!("{:.0} KB", b / KIB)
    } else {
        format!("{bytes} B")
    }
}

fn friendly_pack_name(stem: &str) -> String {
    let low = stem.to_ascii_lowercase();
    if low.contains("modern_2026") || low.contains("modern2026") {
        "Modern 2026".to_string()
    } else if low.contains("modern") {
        "Modern HD".to_string()
    } else if low.contains("nano_banana") || low.contains("classic_hd") {
        "Classic HD".to_string()
    } else {
        stem.to_string()
    }
}

fn stem_matches_mod_prefix(stem_low: &str, mod_low: &str) -> bool {
    if mod_low.is_empty() {
        return false;
    }
    stem_low == mod_low
        || stem_low.starts_with(&format!("{mod_low}_"))
        || stem_low.starts_with(&format!("{mod_low}-"))
}

fn pack_matches_selected_mod(
    stem_low: &str,
    mod_low: &str,
    from_mod_specific_dir: bool,
    known_mod_dirs: &[String],
) -> bool {
    if from_mod_specific_dir || stem_matches_mod_prefix(stem_low, mod_low) {
        return true;
    }

    const BUILTIN_MODS: &[&str] = &[
        "valve", "cstrike", "czero", "gearbox", "bshift", "tfc", "dod", "dmc", "ricochet",
    ];
    for other in BUILTIN_MODS {
        if !other.eq_ignore_ascii_case(mod_low) && stem_matches_mod_prefix(stem_low, other) {
            return false;
        }
    }
    for other in known_mod_dirs {
        let other_low = other.to_ascii_lowercase();
        if other_low != mod_low && stem_matches_mod_prefix(stem_low, &other_low) {
            return false;
        }
    }
    true
}

fn canonical_key(path: &Path) -> String {
    fs::canonicalize(path)
        .unwrap_or_else(|_| path.to_path_buf())
        .to_string_lossy()
        .replace('\\', "/")
        .to_ascii_lowercase()
}

pub fn paths_equal_ci(a: &str, b: &str) -> bool {
    let norm = |s: &str| {
        s.trim()
            .replace('\\', "/")
            .trim_end_matches('/')
            .to_ascii_lowercase()
    };
    norm(a) == norm(b)
}

pub fn scan_hd_packs(
    base_path: &Path,
    selected_mod: &str,
    known_mod_dirs: &[String],
) -> Vec<DiscoveredHdPack> {
    let mod_dir = if selected_mod.trim().is_empty() {
        "valve"
    } else {
        selected_mod.trim()
    };
    let mod_low = mod_dir.to_ascii_lowercase();

    let search_dirs: Vec<(PathBuf, String, bool)> = vec![
        (base_path.join("hd_packs"), "hd_packs".to_string(), false),
        (
            base_path.join(format!("{mod_dir}_addon")),
            format!("{mod_dir}_addon"),
            true,
        ),
        (
            base_path.join(format!("{mod_dir}_hd")),
            format!("{mod_dir}_hd"),
            true,
        ),
    ];

    let mut seen = HashSet::new();
    let mut packs = Vec::new();

    for (dir, source_label, mod_specific_dir) in search_dirs {
        let Ok(entries) = fs::read_dir(&dir) else {
            continue;
        };
        for entry in entries.flatten() {
            let path = entry.path();
            if !path.is_file() {
                continue;
            }
            let Some(ext) = path.extension().and_then(|e| e.to_str()) else {
                continue;
            };
            if !ext.eq_ignore_ascii_case("zip") && !ext.eq_ignore_ascii_case("pk3") {
                continue;
            }
            if !seen.insert(canonical_key(&path)) {
                continue;
            }

            let file_name = path
                .file_name()
                .and_then(|n| n.to_str())
                .unwrap_or("pack.zip")
                .to_string();
            let stem = path
                .file_stem()
                .and_then(|s| s.to_str())
                .unwrap_or(&file_name);
            let stem_low = stem.to_ascii_lowercase();
            let display_name = friendly_pack_name(stem);
            let size_bytes = entry.metadata().map(|m| m.len()).unwrap_or(0);
            let matches_selected_mod =
                pack_matches_selected_mod(&stem_low, &mod_low, mod_specific_dir, known_mod_dirs);

            packs.push(DiscoveredHdPack {
                path_str: path.to_string_lossy().into_owned(),
                path,
                display_name,
                source_dir: source_label.clone(),
                file_name,
                size_bytes,
                matches_selected_mod,
            });
        }
    }

    packs.sort_by(|a, b| {
        let rank = |p: &DiscoveredHdPack| -> (u8, u8, String) {
            let mod_rank = if p.matches_selected_mod { 0 } else { 1 };
            let tier_rank = if p.display_name == "Modern 2026" {
                0
            } else if p.source_dir == "hd_packs" {
                1
            } else {
                2
            };
            (mod_rank, tier_rank, p.file_name.to_ascii_lowercase())
        };
        rank(a).cmp(&rank(b))
    });

    packs
}

/// When launching a non-`valve` mod (e.g. `cstrike`) with a mod-prefixed pack such as
/// `hd_packs/cstrike_modern_2026.zip`, automatically pair a sibling `valve_modern_2026.zip`
/// in the same folder as a secondary VFS mount so shared `halflife.wad` textures match.
pub fn find_companion_valve_pack(selected_pack: &Path, selected_mod: &str) -> Option<PathBuf> {
    let mod_low = selected_mod.trim().to_ascii_lowercase();
    if mod_low.is_empty() || mod_low == "valve" {
        return None;
    }

    let parent = selected_pack.parent()?;
    let stem = selected_pack.file_stem()?.to_str()?;
    let ext = selected_pack.extension()?.to_str()?;
    let stem_low = stem.to_ascii_lowercase();

    let suffix = if stem_low.starts_with(&format!("{mod_low}_"))
        || stem_low.starts_with(&format!("{mod_low}-"))
    {
        &stem[mod_low.len()..]
    } else {
        return None;
    };

    let target_name = format!("valve{suffix}.{ext}");
    let entries = fs::read_dir(parent).ok()?;
    for entry in entries.flatten() {
        let p = entry.path();
        if !p.is_file() {
            continue;
        }
        if let Some(name) = p.file_name().and_then(|n| n.to_str()) {
            if name.eq_ignore_ascii_case(&target_name) {
                return Some(p);
            }
        }
    }
    None
}

pub fn sanitize_console_path(raw: &str) -> String {
    raw.trim()
        .replace('\\', "/")
        .chars()
        .filter(|c| !matches!(c, '"' | ';' | '\r' | '\n'))
        .collect()
}

pub fn build_hd_pack_startup_cmds(selection: &str, selected_mod: &str) -> Vec<String> {
    let trimmed = selection.trim();
    if trimmed.eq_ignore_ascii_case(PACK_OFF) {
        return vec!["r_hd_textures 0".to_string()];
    }
    if trimmed.is_empty() {
        return vec!["r_hd_textures 1".to_string()];
    }

    let mut cmds = vec!["r_hd_textures 1".to_string()];
    let clean = sanitize_console_path(trimmed);
    if !clean.is_empty() {
        cmds.push(format!("hd_pack \"{clean}\""));
        if let Some(companion) = find_companion_valve_pack(Path::new(trimmed), selected_mod) {
            let comp_clean = sanitize_console_path(&companion.to_string_lossy());
            if !comp_clean.is_empty() && !comp_clean.eq_ignore_ascii_case(&clean) {
                cmds.push(format!("hd_pack \"{comp_clean}\""));
            }
        }
    }
    cmds
}

pub fn selection_short_label(selection: &str, discovered: &[DiscoveredHdPack]) -> String {
    let trimmed = selection.trim();
    if trimmed.is_empty() {
        return "Auto (Mod *_addon / *_hd)".to_string();
    }
    if trimmed.eq_ignore_ascii_case(PACK_OFF) {
        return "Off (Classic 1998)".to_string();
    }
    if let Some(found) = discovered
        .iter()
        .find(|p| paths_equal_ci(&p.path_str, trimmed))
    {
        return found.dropdown_label();
    }

    let path = Path::new(trimmed);
    let file_name = path
        .file_name()
        .and_then(|n| n.to_str())
        .unwrap_or(trimmed);
    if let Ok(meta) = fs::metadata(path) {
        format!("Custom — {} ({})", file_name, format_size(meta.len()))
    } else {
        format!("Custom — {file_name} (missing)")
    }
}

pub fn pick_hd_pack_file(initial_dir: Option<&Path>) -> Option<PathBuf> {
    let mut dialog = rfd::FileDialog::new()
        .set_title("Select Texture Pack (.zip / .pk3)")
        .add_filter("Texture Packs", &["zip", "pk3"]);
    if let Some(dir) = initial_dir {
        if dir.is_dir() {
            dialog = dialog.set_directory(dir);
        }
    }
    dialog.pick_file()
}
