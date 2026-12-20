//! Victory-style embedded runtime DLL fetchers (`--get-dlss`, `--get-fsr`, `--get-d3d12`,
//! `--get-runtimes`) and automatic runtime path discovery (`%LOCALAPPDATA%\GoldSrcReborn\...`,
//! folders beside the executable, and optional fallback to `%LOCALAPPDATA%\victory\...`).
//!
//! Zero proprietary DLLs are shipped in Git — every DLL is downloaded on demand directly from
//! NVIDIA, AMD, or Microsoft (NuGet) and verified by Authenticode signature and/or pinned SHA-256.

use std::path::{Path, PathBuf};
use std::process::Command;

#[cfg(windows)]
use std::os::windows::process::CommandExt;

const GET_NVIDIA_SDKS_PS1: &str = include_str!("sdks/get-nvidia-sdks.ps1");
const GET_AMD_FSR_PS1: &str = include_str!("sdks/get-amd-fsr.ps1");
const GET_D3D12_PS1: &str = include_str!("sdks/get-d3d12.ps1");

#[cfg(windows)]
const CREATE_NO_WINDOW: u32 = 0x0800_0000;

#[derive(Debug, Clone, Default)]
pub struct RuntimeDllStatus {
    pub nvidia_streamline_dir: Option<PathBuf>,
    pub nvidia_has_rr: bool,
    pub nvidia_has_fg: bool,
    pub amd_fsr_dir: Option<PathBuf>,
    pub amd_has_vk: bool,
    pub amd_has_denoiser: bool,
    pub agility_dir: Option<PathBuf>,
}

impl RuntimeDllStatus {
    pub fn nvidia_ready(&self) -> bool {
        self.nvidia_streamline_dir.is_some()
    }

    pub fn amd_ready(&self) -> bool {
        self.amd_fsr_dir.is_some()
    }

    pub fn agility_ready(&self) -> bool {
        self.agility_dir.is_some()
    }
}

pub fn runtime_home() -> PathBuf {
    if let Some(custom) = std::env::var_os("GSR_RUNTIME_HOME") {
        let p = PathBuf::from(custom);
        if !p.as_os_str().is_empty() {
            return p;
        }
    }
    if let Some(local) = std::env::var_os("LOCALAPPDATA") {
        return PathBuf::from(local).join("GoldSrcReborn");
    }
    if let Some(home) = std::env::var_os("HOME") {
        return PathBuf::from(home)
            .join(".local")
            .join("share")
            .join("GoldSrcReborn");
    }
    PathBuf::from("runtimes")
}

fn victory_runtime_home() -> Option<PathBuf> {
    if let Some(custom) = std::env::var_os("VICTORY_HOME") {
        let p = PathBuf::from(custom);
        if !p.as_os_str().is_empty() {
            return Some(p);
        }
    }
    std::env::var_os("LOCALAPPDATA").map(|local| PathBuf::from(local).join("victory"))
}

fn auto_fetch_disabled() -> bool {
    std::env::var_os("GSR_NO_AUTO_FETCH").is_some_and(|v| v == "1")
}

fn find_dir_with(candidates: &[PathBuf], marker: &str) -> Option<PathBuf> {
    candidates.iter().find(|d| d.join(marker).is_file()).cloned()
}

fn collect_search_candidates() -> (Vec<PathBuf>, Vec<PathBuf>, Vec<PathBuf>) {
    let exe_dir = std::env::current_exe()
        .ok()
        .and_then(|p| p.parent().map(Path::to_path_buf));
    let home = runtime_home();
    let victory_home = victory_runtime_home();

    let mut nv = Vec::new();
    let mut fsr = Vec::new();
    let mut agility = Vec::new();

    for env_key in ["GSR_STREAMLINE_DIR", "GSR_DLSS_PATH", "VICTORY_STREAMLINE_DIR"] {
        if let Some(val) = std::env::var_os(env_key) {
            let p = PathBuf::from(val);
            if !p.as_os_str().is_empty() {
                nv.push(p);
            }
        }
    }
    for env_key in ["GSR_FSR_PATH", "VICTORY_FSR_PATH"] {
        if let Some(val) = std::env::var_os(env_key) {
            let p = PathBuf::from(val);
            if !p.as_os_str().is_empty() {
                fsr.push(p);
            }
        }
    }
    if let Some(val) = std::env::var_os("GSR_AGILITY_DIR") {
        let p = PathBuf::from(val);
        if !p.as_os_str().is_empty() {
            agility.push(p);
        }
    }

    if let Some(d) = &exe_dir {
        nv.push(d.join("nvidia-sdk").join("Streamline").join("bin").join("x64"));
        nv.push(d.join("streamline"));
        nv.push(d.join("dlss"));
        nv.push(d.clone());

        fsr.push(d.join("amd-fidelityfx"));
        fsr.push(d.join("fidelityfx"));
        fsr.push(d.join("fsr"));
        fsr.push(d.clone());

        agility.push(d.join("D3D12"));
    }

    nv.push(home.join("nvidia-sdk").join("Streamline").join("bin").join("x64"));
    nv.push(home.join("nvidia-sdk"));
    fsr.push(home.join("amd-fidelityfx"));
    agility.push(home.join("D3D12"));

    if let Some(vh) = &victory_home {
        nv.push(vh.join("nvidia-sdk").join("Streamline").join("bin").join("x64"));
        nv.push(vh.join("nvidia-sdk"));
        fsr.push(vh.join("amd-fidelityfx"));
        agility.push(vh.join("D3D12"));
    }

    (nv, fsr, agility)
}

pub fn probe_runtime_status() -> RuntimeDllStatus {
    let (nv, fsr, agility) = collect_search_candidates();
    let nvidia_streamline_dir = find_dir_with(&nv, "sl.interposer.dll");
    let nvidia_has_rr = nvidia_streamline_dir.as_ref().is_some_and(|d| {
        d.join("sl.dlss_d.dll").is_file() && d.join("nvngx_dlssd.dll").is_file()
    });
    let nvidia_has_fg = nvidia_streamline_dir.as_ref().is_some_and(|d| {
        d.join("sl.dlss_g.dll").is_file() && d.join("nvngx_dlssg.dll").is_file()
    });

    let amd_fsr_dir = find_dir_with(&fsr, "amd_fidelityfx_loader_dx12.dll")
        .or_else(|| find_dir_with(&fsr, "amd_fidelityfx_loader_vk.dll"));
    let amd_has_vk = amd_fsr_dir
        .as_ref()
        .is_some_and(|d| d.join("amd_fidelityfx_loader_vk.dll").is_file());
    let amd_has_denoiser = amd_fsr_dir
        .as_ref()
        .is_some_and(|d| d.join("amd_fidelityfx_denoiser_dx12.dll").is_file());

    let agility_dir = find_dir_with(&agility, "D3D12Core.dll");

    RuntimeDllStatus {
        nvidia_streamline_dir,
        nvidia_has_rr,
        nvidia_has_fg,
        amd_fsr_dir,
        amd_has_vk,
        amd_has_denoiser,
        agility_dir,
    }
}

/// Wires `GSR_STREAMLINE_DIR`, `GSR_DLSS_PATH`, `GSR_FSR_PATH`, and `GSR_AGILITY_DIR` from
/// discovered runtime directories so the in-process C++ RHI upscaler adapters load them
/// automatically without manual DLL copying.
pub fn auto_wire_runtime_paths() -> RuntimeDllStatus {
    let status = probe_runtime_status();
    if let Some(dir) = &status.nvidia_streamline_dir {
        if std::env::var_os("GSR_STREAMLINE_DIR").is_none_or(|v| v.is_empty()) {
            std::env::set_var("GSR_STREAMLINE_DIR", dir);
        }
        if std::env::var_os("GSR_DLSS_PATH").is_none_or(|v| v.is_empty())
            && dir.join("nvngx_dlss.dll").is_file()
        {
            std::env::set_var("GSR_DLSS_PATH", dir);
        }
    }
    if let Some(dir) = &status.amd_fsr_dir {
        if std::env::var_os("GSR_FSR_PATH").is_none_or(|v| v.is_empty()) {
            std::env::set_var("GSR_FSR_PATH", dir);
        }
    }
    if let Some(dir) = &status.agility_dir {
        if std::env::var_os("GSR_AGILITY_DIR").is_none_or(|v| v.is_empty()) {
            std::env::set_var("GSR_AGILITY_DIR", dir);
        }
    }
    status
}

fn run_embedded_ps1(name: &str, script: &str, args: &[(&str, &str)], hidden: bool) -> Result<String, String> {
    #[cfg(not(windows))]
    let _ = hidden;
    if !cfg!(windows) {
        return Err(format!("{name} is only supported on Windows."));
    }
    let tmp = std::env::temp_dir().join(format!("gsr-sdk-{name}-{}.ps1", std::process::id()));
    std::fs::write(&tmp, script)
        .map_err(|e| format!("Failed to stage {name} script: {e}"))?;

    let mut cmd = Command::new("powershell");
    cmd.args(["-NoProfile", "-ExecutionPolicy", "Bypass", "-File"])
        .arg(&tmp);
    for (flag, value) in args {
        cmd.arg(flag).arg(value);
    }
    #[cfg(windows)]
    if hidden {
        cmd.creation_flags(CREATE_NO_WINDOW);
    }

    let output = cmd
        .output()
        .map_err(|e| format!("Failed to invoke powershell for {name}: {e}"));
    let _ = std::fs::remove_file(&tmp);

    let out = output?;
    let stdout = String::from_utf8_lossy(&out.stdout).trim().to_string();
    let stderr = String::from_utf8_lossy(&out.stderr).trim().to_string();
    if !out.status.success() {
        let detail = if !stderr.is_empty() {
            stderr
        } else if !stdout.is_empty() {
            stdout
        } else {
            format!("exit code {}", out.status.code().unwrap_or(-1))
        };
        return Err(format!("{name} failed: {detail}"));
    }
    Ok(stdout)
}

pub fn get_dlss(hidden: bool) -> Result<String, String> {
    let dest = runtime_home().join("nvidia-sdk");
    let dest_s = dest.to_string_lossy().into_owned();
    let log = run_embedded_ps1("get-nvidia-sdks", GET_NVIDIA_SDKS_PS1, &[("-To", &dest_s)], hidden)?;
    let _ = auto_wire_runtime_paths();
    Ok(log)
}

pub fn get_fsr(hidden: bool) -> Result<String, String> {
    let dest = runtime_home().join("amd-fidelityfx");
    let dest_s = dest.to_string_lossy().into_owned();
    let log = run_embedded_ps1("get-amd-fsr", GET_AMD_FSR_PS1, &[("-To", &dest_s)], hidden)?;
    let _ = auto_wire_runtime_paths();
    Ok(log)
}

pub fn get_d3d12(hidden: bool) -> Result<String, String> {
    let dest = runtime_home().join("D3D12");
    let dest_s = dest.to_string_lossy().into_owned();
    let log = run_embedded_ps1("get-d3d12", GET_D3D12_PS1, &[("-To", &dest_s)], hidden)?;
    let _ = auto_wire_runtime_paths();
    Ok(log)
}

pub fn get_all_runtimes(hidden: bool) -> Result<String, String> {
    let logs = [get_dlss(hidden)?, get_fsr(hidden)?, get_d3d12(hidden)?];
    Ok(logs.join("\n"))
}

/// Ensures missing NVIDIA Streamline/DLSS/RR, AMD FidelityFX 2.4, and DirectX 12 Agility
/// runtime DLLs are fetched into `%LOCALAPPDATA%\GoldSrcReborn\` before launch
/// (skipped when `GSR_NO_AUTO_FETCH=1` or when `auto_fetch` is false).
pub fn ensure_for_play(auto_fetch: bool) {
    let status = auto_wire_runtime_paths();
    if !auto_fetch || auto_fetch_disabled() {
        return;
    }
    if !status.nvidia_ready() || !status.nvidia_has_rr {
        let _ = get_dlss(true);
    }
    if !status.amd_ready() || !status.amd_has_vk || !status.amd_has_denoiser {
        let _ = get_fsr(true);
    }
    if !status.agility_ready() {
        let _ = get_d3d12(true);
    }
    let _ = auto_wire_runtime_paths();
}
