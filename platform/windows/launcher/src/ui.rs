#[path = "ui_tabs.rs"]
mod ui_tabs;

use crate::ai_studio::AiStudioPanel;
use crate::ffi::{self, LaunchOptions};
use crate::hd_packs::{self, DiscoveredHdPack, PACK_AUTO, PACK_OFF};
use crate::profile::{FavoriteServer, LauncherProfile};
use crate::sdks::{self, RuntimeDllStatus};
use crate::server_browser::{self, ServerEntry};
use crate::steam_discovery::{self, DiscoveredMod};
use crate::theme;
use egui::{Color32, RichText};
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, Receiver};
use std::thread;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum ActiveTab {
    PlayAndMods,
    Multiplayer,
    BotsAndAi,
    AiStudio,
    GraphicsAndConfig,
    DiagnosticsAndLogs,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum EngineTaskKind {
    DesktopLaunch,
    HeadlessSmoke,
}

struct EngineTaskResult {
    kind: EngineTaskKind,
    exit_code: i32,
    error_message: String,
    log_tail: String,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum RuntimeFetchKind {
    All,
    Nvidia,
    AmdFsr,
    Agility,
}

struct RuntimeFetchResult {
    label: &'static str,
    outcome: Result<String, String>,
    status: RuntimeDllStatus,
}

pub struct LauncherApp {
    profile: LauncherProfile,
    ffi_version: String,
    active_tab: ActiveTab,
    mods: Vec<DiscoveredMod>,
    hd_packs: Vec<DiscoveredHdPack>,
    servers: Vec<ServerEntry>,
    new_fav_name: String,
    new_fav_addr: String,
    room_code_input: String,
    log_contents: String,
    status_message: String,
    status_is_error: bool,
    last_exit_code: Option<i32>,
    engine_rx: Option<Receiver<EngineTaskResult>>,
    browser_rx: Option<Receiver<Vec<ServerEntry>>>,
    runtime_rx: Option<Receiver<RuntimeFetchResult>>,
    runtime_status: RuntimeDllStatus,
    runtime_last_log: String,
    ai_studio: AiStudioPanel,
}

impl LauncherApp {
    pub fn new(cc: &eframe::CreationContext<'_>, start_in_ai_studio: bool) -> Self {
        theme::apply_theme(&cc.egui_ctx);

        let mut profile = LauncherProfile::load();
        if profile.base_path.trim().is_empty() {
            if let Some(detected) = steam_discovery::discover_half_life_dir() {
                profile.base_path = detected.to_string_lossy().into_owned();
            }
        }

        let ffi_version = ffi::ffi_version();
        let runtime_status = sdks::auto_wire_runtime_paths();
        let mut app = Self {
            profile,
            ffi_version,
            active_tab: if start_in_ai_studio {
                ActiveTab::AiStudio
            } else {
                ActiveTab::PlayAndMods
            },
            mods: Vec::new(),
            hd_packs: Vec::new(),
            servers: Vec::new(),
            new_fav_name: String::new(),
            new_fav_addr: String::new(),
            room_code_input: String::new(),
            log_contents: String::new(),
            status_message: "Ready".to_string(),
            status_is_error: false,
            last_exit_code: None,
            engine_rx: None,
            browser_rx: None,
            runtime_rx: None,
            runtime_status,
            runtime_last_log: String::new(),
            ai_studio: AiStudioPanel::new(),
        };

        app.rescan_mods();
        app.refresh_log_contents();
        app
    }

    fn active_mod_key(&self) -> String {
        let trimmed = self.profile.selected_mod.trim();
        if trimmed.is_empty() {
            "valve".to_string()
        } else {
            trimmed.to_string()
        }
    }

    pub(super) fn rescan_hd_packs(&mut self) {
        let base = self.profile.base_path.trim();
        if base.is_empty() {
            self.hd_packs.clear();
            return;
        }
        let path = Path::new(base);
        if !path.is_dir() {
            self.hd_packs.clear();
            return;
        }
        let mod_key = self.active_mod_key();
        let known_mods: Vec<String> = self
            .mods
            .iter()
            .map(|m| m.info.dir_name.clone())
            .collect();
        self.hd_packs = hd_packs::scan_hd_packs(path, &mod_key, &known_mods);
    }

    pub(super) fn render_hd_pack_selector(
        &mut self,
        ui: &mut egui::Ui,
        combo_id: &str,
        combo_width: f32,
    ) {
        let mod_key = self.active_mod_key();
        let current_sel = self.profile.rt.active_hd_pack_for(&mod_key).to_string();
        let current_label = hd_packs::selection_short_label(&current_sel, &self.hd_packs);

        let mut next_sel: Option<String> = None;
        let mut did_browse = false;
        let mut did_refresh = false;

        ui.horizontal(|ui| {
            egui::ComboBox::from_id_salt(combo_id)
                .selected_text(&current_label)
                .width(combo_width.max(180.0))
                .show_ui(ui, |ui| {
                    let is_off = current_sel.eq_ignore_ascii_case(PACK_OFF);
                    if ui.selectable_label(is_off, "Off (Classic 1998)").clicked() {
                        next_sel = Some(PACK_OFF.to_string());
                    }

                    let is_auto = current_sel.is_empty();
                    if ui
                        .selectable_label(is_auto, "Auto (Mod *_addon / *_hd)")
                        .clicked()
                    {
                        next_sel = Some(PACK_AUTO.to_string());
                    }

                    let matching: Vec<&DiscoveredHdPack> = self
                        .hd_packs
                        .iter()
                        .filter(|p| p.matches_selected_mod)
                        .collect();
                    let others: Vec<&DiscoveredHdPack> = self
                        .hd_packs
                        .iter()
                        .filter(|p| !p.matches_selected_mod)
                        .collect();

                    if !matching.is_empty() {
                        ui.separator();
                        for pack in &matching {
                            let sel = hd_packs::paths_equal_ci(&current_sel, &pack.path_str);
                            if ui
                                .selectable_label(sel, pack.dropdown_label())
                                .on_hover_text(&pack.path_str)
                                .clicked()
                            {
                                next_sel = Some(pack.path_str.clone());
                            }
                        }
                    }

                    if !others.is_empty() {
                        ui.separator();
                        ui.label(
                            RichText::new("Other mods (hd_packs/)")
                                .small()
                                .color(theme::TEXT_MUTED),
                        );
                        for pack in &others {
                            let sel = hd_packs::paths_equal_ci(&current_sel, &pack.path_str);
                            if ui
                                .selectable_label(sel, pack.dropdown_label())
                                .on_hover_text(&pack.path_str)
                                .clicked()
                            {
                                next_sel = Some(pack.path_str.clone());
                            }
                        }
                    }

                    let is_custom = !current_sel.is_empty()
                        && !current_sel.eq_ignore_ascii_case(PACK_OFF)
                        && !self
                            .hd_packs
                            .iter()
                            .any(|p| hd_packs::paths_equal_ci(&current_sel, &p.path_str));
                    if is_custom {
                        ui.separator();
                        let _ = ui.selectable_label(true, &current_label).on_hover_text(&current_sel);
                    }
                });

            if ui
                .button("Browse .zip...")
                .on_hover_text("Select any custom .zip / .pk3 texture pack")
                .clicked()
            {
                did_browse = true;
            }
            if ui
                .button("Refresh")
                .on_hover_text("Rescan hd_packs/, *_addon/, and *_hd/ folders")
                .clicked()
            {
                did_refresh = true;
            }
        });

        if did_browse {
            let base = Path::new(self.profile.base_path.trim());
            let hd_dir = base.join("hd_packs");
            let initial = if hd_dir.is_dir() {
                Some(hd_dir.as_path())
            } else if base.is_dir() {
                Some(base)
            } else {
                None
            };
            if let Some(picked) = hd_packs::pick_hd_pack_file(initial) {
                next_sel = Some(picked.to_string_lossy().into_owned());
            }
        }

        if did_refresh {
            self.rescan_hd_packs();
            self.set_status(
                format!(
                    "Found {} texture pack(s) for '{}'",
                    self.hd_packs.len(),
                    mod_key
                ),
                false,
            );
        }

        if let Some(chosen) = next_sel {
            self.profile.rt.set_hd_pack_for(&mod_key, chosen.clone());
            let _ = self.profile.save();
            let chosen_label = hd_packs::selection_short_label(&chosen, &self.hd_packs);
            self.set_status(
                format!("Texture pack for '{mod_key}' set to: {chosen_label}"),
                false,
            );
        }

        let active_now = self.profile.rt.active_hd_pack_for(&mod_key);
        if !active_now.is_empty() && !active_now.eq_ignore_ascii_case(PACK_OFF) {
            let p = Path::new(active_now);
            if !p.is_file() {
                ui.label(
                    RichText::new("Selected pack file not found on disk — pick another pack or Auto.")
                        .small()
                        .color(theme::STATUS_WARN),
                );
            } else if let Some(companion) = hd_packs::find_companion_valve_pack(p, &mod_key) {
                let comp_name = companion
                    .file_name()
                    .and_then(|n| n.to_str())
                    .unwrap_or("valve pack");
                ui.label(
                    RichText::new(format!(
                        "Auto-paired base pack: {comp_name} (for shared Half-Life textures)"
                    ))
                    .small()
                    .color(theme::TEXT_MUTED),
                );
            }
        } else if active_now.is_empty() {
            let addon_dir = format!("{mod_key}_addon");
            if let Some(auto_pack) = self
                .hd_packs
                .iter()
                .find(|p| p.source_dir.eq_ignore_ascii_case(&addon_dir))
            {
                ui.label(
                    RichText::new(format!(
                        "Auto loads {} from {}/",
                        auto_pack.file_name, auto_pack.source_dir
                    ))
                    .small()
                    .color(theme::TEXT_MUTED),
                );
            }
        }
    }

    fn rescan_mods(&mut self) {
        let base = self.profile.base_path.trim();
        if base.is_empty() {
            self.mods.clear();
            self.hd_packs.clear();
            return;
        }
        let path = Path::new(base);
        if !path.is_dir() {
            self.mods.clear();
            self.hd_packs.clear();
            self.set_status("Base path does not exist on disk", true);
            return;
        }

        self.mods = steam_discovery::scan_mods(path);
        if !self.mods.is_empty()
            && !self
                .mods
                .iter()
                .any(|m| m.info.dir_name == self.profile.selected_mod)
        {
            self.profile.selected_mod = self.mods[0].info.dir_name.clone();
            self.profile.selected_map.clear();
        }
        self.rescan_hd_packs();
        self.set_status(
            format!(
                "Discovered {} mod(s), {} texture pack(s)",
                self.mods.len(),
                self.hd_packs.len()
            ),
            false,
        );
    }

    fn selected_mod(&self) -> Option<&DiscoveredMod> {
        self.mods
            .iter()
            .find(|m| m.info.dir_name == self.profile.selected_mod)
            .or_else(|| self.mods.first())
    }

    fn set_status(&mut self, msg: impl Into<String>, is_error: bool) {
        self.status_message = msg.into();
        self.status_is_error = is_error;
    }

    fn find_log_path(&self) -> Option<PathBuf> {
        let base = self.profile.base_path.trim();
        if !base.is_empty() {
            let p = Path::new(base).join("gsr.log");
            if p.is_file() {
                return Some(p);
            }
        }
        let cwd_log = PathBuf::from("gsr.log");
        if cwd_log.is_file() {
            return Some(cwd_log);
        }
        None
    }

    fn read_log_text(&self) -> String {
        let Some(path) = self.find_log_path() else {
            return "gsr.log not found in Half-Life base directory or working directory."
                .to_string();
        };
        fs::read_to_string(&path).unwrap_or_else(|e| format!("Failed to read gsr.log: {e}"))
    }

    fn read_log_tail_static(base_path: &str, max_lines: usize) -> String {
        let candidate = if !base_path.trim().is_empty() {
            let p = Path::new(base_path.trim()).join("gsr.log");
            if p.is_file() {
                Some(p)
            } else {
                None
            }
        } else {
            None
        }
        .or_else(|| {
            let p = PathBuf::from("gsr.log");
            if p.is_file() {
                Some(p)
            } else {
                None
            }
        });

        let Some(path) = candidate else {
            return String::new();
        };
        let Ok(text) = fs::read_to_string(path) else {
            return String::new();
        };
        let lines: Vec<&str> = text.lines().collect();
        let start = lines.len().saturating_sub(max_lines);
        lines[start..].join("\n")
    }

    fn refresh_log_contents(&mut self) {
        self.log_contents = self.read_log_text();
    }

    fn build_startup_cmd(&self) -> Option<String> {
        let mut cmds: Vec<String> = Vec::new();
        if self.profile.bots.bot_quota > 0 {
            cmds.push(format!("bot_quota {}", self.profile.bots.bot_quota));
            cmds.push(format!(
                "bot_difficulty {}",
                self.profile.bots.bot_difficulty.min(3)
            ));
        } else if self.profile.bots.bot_difficulty != 1 {
            cmds.push(format!(
                "bot_difficulty {}",
                self.profile.bots.bot_difficulty.min(3)
            ));
        }
        if self.profile.bots.bot_debug > 0 {
            cmds.push(format!("bot_debug {}", self.profile.bots.bot_debug.min(3)));
        }
        if (self.profile.bots.bot_aggression - 0.5).abs() > 0.01 {
            cmds.push(format!("bot_aggression {:.2}", self.profile.bots.bot_aggression.clamp(0.0, 1.0)));
        }
        if (self.profile.bots.bot_teamwork - 0.5).abs() > 0.01 {
            cmds.push(format!("bot_teamwork {:.2}", self.profile.bots.bot_teamwork.clamp(0.0, 1.0)));
        }
        let custom_names = self.profile.bots.custom_names.trim();
        if !custom_names.is_empty() {
            let safe_names: String = custom_names
                .chars()
                .filter(|c| !matches!(c, '"' | ';' | '\r' | '\n'))
                .collect();
            if !safe_names.is_empty() {
                cmds.push(format!("bot_custom_names \"{safe_names}\""));
            }
        }
        if self.profile.rt.rt_mode > 0 {
            cmds.push(format!("r_rt_mode {}", self.profile.rt.rt_mode.min(2)));
            if !self.profile.rt.rt_denoiser.is_empty() && self.profile.rt.rt_denoiser != "auto" {
                cmds.push(format!("r_rt_denoiser {}", self.profile.rt.rt_denoiser));
            }
            if !self.profile.rt.upscaler.is_empty() && self.profile.rt.upscaler != "off" {
                cmds.push(format!("r_upscaler {}", self.profile.rt.upscaler));
                cmds.push(format!(
                    "r_upscaler_quality {}",
                    self.profile.rt.upscaler_quality
                ));
            }
            if !self.profile.rt.frame_gen.is_empty() && self.profile.rt.frame_gen != "off" {
                cmds.push(format!("r_frame_gen {}", self.profile.rt.frame_gen));
                if self.profile.rt.frame_gen == "dlss_g" && self.profile.rt.reflex == "off" {
                    cmds.push("r_reflex on".to_string());
                } else {
                    cmds.push(format!("r_reflex {}", self.profile.rt.reflex));
                }
            } else if !self.profile.rt.reflex.is_empty() && self.profile.rt.reflex != "auto" {
                cmds.push(format!("r_reflex {}", self.profile.rt.reflex));
            }
            if self.profile.rt.rt_debug > 0 {
                cmds.push(format!("r_rt_debug {}", self.profile.rt.rt_debug.min(10)));
            }
        }
        let mod_key = self.active_mod_key();
        let active_pack = self.profile.rt.active_hd_pack_for(&mod_key);
        cmds.extend(hd_packs::build_hd_pack_startup_cmds(active_pack, &mod_key));
        let user_cmd = self.profile.startup_cmd.trim();
        if !user_cmd.is_empty() {
            cmds.push(user_cmd.to_string());
        }
        if cmds.is_empty() {
            None
        } else {
            Some(cmds.join("; "))
        }
    }

    fn build_base_launch_options(&self) -> LaunchOptions {
        LaunchOptions {
            base_path: self.profile.base_path.trim().to_string(),
            game_dir: if self.profile.selected_mod.trim().is_empty() {
                "valve".to_string()
            } else {
                self.profile.selected_mod.trim().to_string()
            },
            map_path: if self.profile.selected_map.trim().is_empty() {
                None
            } else {
                Some(self.profile.selected_map.trim().to_string())
            },
            rhi_backend: if self.profile.rhi_backend.trim().is_empty() {
                "auto".to_string()
            } else {
                self.profile.rhi_backend.trim().to_string()
            },
            connect_addr: None,
            player_name: if self.profile.player_name.trim().is_empty() {
                "Player".to_string()
            } else {
                self.profile.player_name.trim().to_string()
            },
            exec_cfg: if self.profile.exec_cfg.trim().is_empty() {
                None
            } else {
                Some(self.profile.exec_cfg.trim().to_string())
            },
            startup_cmd: self.build_startup_cmd(),
            port: self.profile.port,
            host_listen: false,
            dedicated: false,
            headless: false,
            enable_validation: self.profile.enable_validation,
        }
    }

    fn spawn_engine_task(
        &mut self,
        ctx: &egui::Context,
        kind: EngineTaskKind,
        opts: LaunchOptions,
        label: &str,
    ) {
        if self.engine_rx.is_some() {
            self.set_status("Engine task is already running", true);
            return;
        }
        if kind != EngineTaskKind::HeadlessSmoke && opts.base_path.is_empty() {
            self.set_status("Please select a Half-Life base directory first", true);
            return;
        }

        let _ = self.profile.save();
        let (tx, rx) = mpsc::channel();
        self.engine_rx = Some(rx);
        self.set_status(label, false);

        let ctx_clone = ctx.clone();
        let base_path = opts.base_path.clone();
        let auto_fetch = self.profile.rt.auto_fetch_runtimes && kind == EngineTaskKind::DesktopLaunch;
        thread::spawn(move || {
            sdks::ensure_for_play(auto_fetch);
            let outcome = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| match kind {
                EngineTaskKind::DesktopLaunch => ffi::launch_desktop(&opts),
                EngineTaskKind::HeadlessSmoke => ffi::run_headless_smoke(&opts.rhi_backend),
            }));
            let (exit_code, error_message) = match outcome {
                Ok(pair) => pair,
                Err(_) => (-1, "Engine worker thread panicked unexpectedly".to_string()),
            };
            let log_tail = Self::read_log_tail_static(&base_path, 25);
            let _ = tx.send(EngineTaskResult {
                kind,
                exit_code,
                error_message,
                log_tail,
            });
            ctx_clone.request_repaint();
        });
    }

    fn spawn_runtime_fetch(&mut self, ctx: &egui::Context, kind: RuntimeFetchKind) {
        if self.runtime_rx.is_some() {
            self.set_status("Runtime DLL download is already running", true);
            return;
        }
        let label = match kind {
            RuntimeFetchKind::All => "All Runtimes (NVIDIA + AMD FSR 2.4 + D3D12 Agility)",
            RuntimeFetchKind::Nvidia => "NVIDIA Streamline 2.14.16 (DLSS + RR + FG + Reflex)",
            RuntimeFetchKind::AmdFsr => "AMD FidelityFX 2.4.0 (FSR 4/3 + FG + Ray Regen + VK)",
            RuntimeFetchKind::Agility => "Microsoft DirectX 12 Agility SDK 1.620.2",
        };
        let (tx, rx) = mpsc::channel();
        self.runtime_rx = Some(rx);
        self.set_status(format!("Downloading & verifying {label}..."), false);

        let ctx_clone = ctx.clone();
        thread::spawn(move || {
            let outcome = match kind {
                RuntimeFetchKind::All => sdks::get_all_runtimes(true),
                RuntimeFetchKind::Nvidia => sdks::get_dlss(true),
                RuntimeFetchKind::AmdFsr => sdks::get_fsr(true),
                RuntimeFetchKind::Agility => sdks::get_d3d12(true),
            };
            let status = sdks::auto_wire_runtime_paths();
            let _ = tx.send(RuntimeFetchResult {
                label,
                outcome,
                status,
            });
            ctx_clone.request_repaint();
        });
    }

    fn spawn_server_refresh(&mut self, ctx: &egui::Context) {
        if self.browser_rx.is_some() {
            return;
        }
        let favorites = self.profile.favorites.clone();
        let (tx, rx) = mpsc::channel();
        self.browser_rx = Some(rx);
        self.set_status("Refreshing LAN & favorite servers...", false);

        let ctx_clone = ctx.clone();
        thread::spawn(move || {
            let results = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                server_browser::refresh_all(&favorites)
            }))
            .unwrap_or_default();
            let _ = tx.send(results);
            ctx_clone.request_repaint();
        });
    }

    fn poll_background_tasks(&mut self) {
        if let Some(rx) = &self.engine_rx {
            if let Ok(res) = rx.try_recv() {
                self.engine_rx = None;
                self.last_exit_code = Some(res.exit_code);
                self.refresh_log_contents();

                let label = match res.kind {
                    EngineTaskKind::DesktopLaunch => "Engine exited",
                    EngineTaskKind::HeadlessSmoke => "Headless RHI smoke test finished",
                };
                if res.exit_code == 0 {
                    self.set_status(format!("{label} (code 0)"), false);
                } else {
                    let detail = if !res.error_message.is_empty() {
                        format!(" — {}", res.error_message)
                    } else if !res.log_tail.is_empty() {
                        let last_line = res.log_tail.lines().last().unwrap_or("");
                        format!(" — {last_line}")
                    } else {
                        String::new()
                    };
                    self.set_status(
                        format!("{label} with code {}{}", res.exit_code, detail),
                        true,
                    );
                }
            }
        }

        if let Some(rx) = &self.browser_rx {
            if let Ok(servers) = rx.try_recv() {
                self.browser_rx = None;
                let count = servers.len();
                self.servers = servers;
                self.set_status(format!("Server browser updated ({count} server(s))"), false);
            }
        }

        if let Some(rx) = &self.runtime_rx {
            if let Ok(res) = rx.try_recv() {
                self.runtime_rx = None;
                self.runtime_status = res.status;
                match res.outcome {
                    Ok(log) => {
                        self.runtime_last_log = log;
                        self.set_status(format!("Verified & installed {}", res.label), false);
                    }
                    Err(err) => {
                        self.runtime_last_log = err.clone();
                        self.set_status(format!("Runtime download failed: {err}"), true);
                    }
                }
            }
        }
    }

    fn render_header(&mut self, ui: &mut egui::Ui) {
        ui.horizontal(|ui| {
            ui.label(
                RichText::new("GOLDSRC REBORN")
                    .size(20.0)
                    .strong()
                    .color(theme::AMBER),
            );
            theme::status_badge(
                ui,
                &format!("FFI v{}", self.ffi_version),
                theme::STATUS_OK,
            );
            if self.engine_rx.is_some() {
                theme::status_badge(ui, "RUNNING", theme::STATUS_WARN);
            }
        });

        ui.add_space(4.0);
        ui.horizontal(|ui| {
            ui.label(RichText::new("Half-Life Base:").color(theme::TEXT_MUTED));
            let resp = ui.add(
                egui::TextEdit::singleline(&mut self.profile.base_path)
                    .desired_width(480.0)
                    .hint_text("Path to Half-Life installation (containing valve/)"),
            );
            if resp.lost_focus() {
                self.rescan_mods();
                self.refresh_log_contents();
            }

            if ui.button("Browse...").clicked() {
                if let Some(folder) = steam_discovery::pick_half_life_folder() {
                    self.profile.base_path = folder.to_string_lossy().into_owned();
                    self.rescan_mods();
                    self.refresh_log_contents();
                    let _ = self.profile.save();
                }
            }

            if ui.button("Auto-Detect").clicked() {
                if let Some(detected) = steam_discovery::discover_half_life_dir() {
                    self.profile.base_path = detected.to_string_lossy().into_owned();
                    self.rescan_mods();
                    self.refresh_log_contents();
                    let _ = self.profile.save();
                } else {
                    self.set_status("Could not auto-detect Steam Half-Life directory", true);
                }
            }

            if ui.button("Rescan").clicked() {
                self.rescan_mods();
                self.refresh_log_contents();
            }
        });

        ui.add_space(6.0);
        ui.horizontal(|ui| {
            let tabs = [
                (ActiveTab::PlayAndMods, "Play & Mods"),
                (ActiveTab::Multiplayer, "Multiplayer"),
                (ActiveTab::BotsAndAi, "Bots & AI"),
                (ActiveTab::AiStudio, "AI Studio"),
                (ActiveTab::GraphicsAndConfig, "Graphics & Config"),
                (ActiveTab::DiagnosticsAndLogs, "Diagnostics & Logs"),
            ];
            for (tab, label) in tabs {
                let selected = self.active_tab == tab;
                let tab_color = if selected {
                    theme::AMBER
                } else {
                    theme::TEXT_SECONDARY
                };
                if ui
                    .selectable_label(selected, RichText::new(label).strong().color(tab_color))
                    .clicked()
                {
                    self.active_tab = tab;
                    if tab == ActiveTab::DiagnosticsAndLogs {
                        self.refresh_log_contents();
                    }
                }
            }
        });
    }

    fn render_play_and_mods(&mut self, ui: &mut egui::Ui, ctx: &egui::Context) {
        let is_busy = self.engine_rx.is_some();

        ui.columns(2, |columns| {
            // Left column: Mod cards
            columns[0].heading("Installed Mods");
            columns[0].add_space(4.0);

            if self.mods.is_empty() {
                theme::card_frame(false).show(&mut columns[0], |ui| {
                    ui.label(
                        RichText::new("No mods found. Select your Half-Life folder above.")
                            .color(theme::TEXT_MUTED),
                    );
                });
            } else {
                let mut clicked_mod: Option<String> = None;
                egui::ScrollArea::vertical()
                    .id_salt("mods_scroll")
                    .max_height(460.0)
                    .show(&mut columns[0], |ui| {
                        for m in &self.mods {
                            let selected = m.info.dir_name == self.profile.selected_mod;
                            let resp = theme::card_frame(selected)
                                .show(ui, |ui| {
                                    ui.set_width(ui.available_width());
                                    ui.horizontal(|ui| {
                                        ui.label(
                                            RichText::new(&m.info.display_name)
                                                .size(15.0)
                                                .strong()
                                                .color(theme::TEXT_PRIMARY),
                                        );
                                        ui.with_layout(
                                            egui::Layout::right_to_left(egui::Align::Center),
                                            |ui| {
                                                if m.info.valid {
                                                    theme::status_badge(
                                                        ui,
                                                        "VALID",
                                                        theme::STATUS_OK,
                                                    );
                                                } else {
                                                    theme::status_badge(
                                                        ui,
                                                        "NO LIBLIST",
                                                        theme::STATUS_WARN,
                                                    );
                                                }
                                            },
                                        );
                                    });
                                    ui.horizontal(|ui| {
                                        ui.label(
                                            RichText::new(format!("dir: {}", m.info.dir_name))
                                                .size(12.0)
                                                .color(theme::TEXT_MUTED),
                                        );
                                        ui.label(
                                            RichText::new(format!("• {} maps", m.info.map_count))
                                                .size(12.0)
                                                .color(theme::TEXT_MUTED),
                                        );
                                    });
                                })
                                .response
                                .interact(egui::Sense::click());

                            if resp.clicked() {
                                clicked_mod = Some(m.info.dir_name.clone());
                            }
                            ui.add_space(4.0);
                        }
                    });

                if let Some(dir) = clicked_mod {
                    if self.profile.selected_mod != dir {
                        self.profile.selected_mod = dir;
                        self.profile.selected_map.clear();
                        self.rescan_hd_packs();
                    }
                }
            }

            // Right column: Launch controls
            columns[1].heading("Launch Configuration");
            columns[1].add_space(4.0);

            let selected_info = self.selected_mod().cloned();
            theme::card_frame(false).show(&mut columns[1], |ui| {
                ui.set_width(ui.available_width());

                if let Some(m) = &selected_info {
                    ui.label(
                        RichText::new(&m.info.display_name)
                            .size(18.0)
                            .strong()
                            .color(theme::AMBER),
                    );
                    ui.label(
                        RichText::new(format!(
                            "Folder: {}  |  Maps: {}  |  RHI: {}",
                            m.info.dir_name, m.info.map_count, self.profile.rhi_backend
                        ))
                        .color(theme::TEXT_MUTED),
                    );
                    ui.add_space(10.0);

                    ui.label("Map Selector (.bsp):");
                    let current_label = if self.profile.selected_map.is_empty() {
                        "(Default / Title Screen)".to_string()
                    } else {
                        self.profile.selected_map.clone()
                    };

                    egui::ComboBox::from_id_salt("map_selector_combo")
                        .selected_text(current_label)
                        .width(ui.available_width() - 16.0)
                        .show_ui(ui, |ui| {
                            ui.selectable_value(
                                &mut self.profile.selected_map,
                                String::new(),
                                "(Default / Title Screen)",
                            );
                            for map_name in &m.maps {
                                ui.selectable_value(
                                    &mut self.profile.selected_map,
                                    map_name.clone(),
                                    map_name,
                                );
                            }
                        });

                    ui.add_space(10.0);
                    ui.label(format!("Texture Pack ({}):", m.info.dir_name));
                    let pack_combo_w = (ui.available_width() - 165.0).max(180.0);
                    self.render_hd_pack_selector(ui, "play_hd_pack_combo", pack_combo_w);

                    ui.add_space(14.0);

                    ui.add_enabled_ui(!is_busy, |ui| {
                        if theme::accent_button(ui, "Quick Launch").clicked() {
                            let opts = self.build_base_launch_options();
                            self.spawn_engine_task(
                                ctx,
                                EngineTaskKind::DesktopLaunch,
                                opts,
                                "Launching GoldSrc Reborn...",
                            );
                        }

                        ui.add_space(6.0);
                        ui.horizontal(|ui| {
                            let start_map = if m.info.start_map.is_empty() {
                                "c0a0".to_string()
                            } else {
                                m.info.start_map.clone()
                            };
                            if ui
                                .button(format!("New Game ({start_map})"))
                                .clicked()
                            {
                                let mut opts = self.build_base_launch_options();
                                opts.map_path = Some(start_map);
                                self.spawn_engine_task(
                                    ctx,
                                    EngineTaskKind::DesktopLaunch,
                                    opts,
                                    "Starting New Game...",
                                );
                            }

                            let train_map = if m.info.train_map.is_empty() {
                                "t0a0".to_string()
                            } else {
                                m.info.train_map.clone()
                            };
                            if ui
                                .button(format!("Hazard Course ({train_map})"))
                                .clicked()
                            {
                                let mut opts = self.build_base_launch_options();
                                opts.map_path = Some(train_map);
                                self.spawn_engine_task(
                                    ctx,
                                    EngineTaskKind::DesktopLaunch,
                                    opts,
                                    "Starting Hazard Course...",
                                );
                            }
                        });
                    });
                } else {
                    ui.label(
                        RichText::new("Select a mod on the left to configure launch options.")
                            .color(theme::TEXT_MUTED),
                    );
                }
            });
        });
    }

    fn render_multiplayer(&mut self, ui: &mut egui::Ui, ctx: &egui::Context) {
        let is_busy = self.engine_rx.is_some();

        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.horizontal(|ui| {
                ui.label(RichText::new("Direct Connect:").strong());
                ui.add(
                    egui::TextEdit::singleline(&mut self.profile.connect_addr)
                        .desired_width(220.0)
                        .hint_text("127.0.0.1:27015 or GSR-..."),
                );
                ui.add_enabled_ui(!is_busy, |ui| {
                    if theme::accent_button(ui, "Connect").clicked() {
                        let addr = self.profile.connect_addr.trim().to_string();
                        if addr.is_empty() {
                            self.set_status("Enter a server address or room code", true);
                        } else {
                            let mut opts = self.build_base_launch_options();
                            opts.connect_addr = Some(addr.clone());
                            self.spawn_engine_task(
                                ctx,
                                EngineTaskKind::DesktopLaunch,
                                opts,
                                &format!("Connecting to {addr}..."),
                            );
                        }
                    }
                });

                ui.separator();
                ui.label("Port:");
                ui.add(egui::DragValue::new(&mut self.profile.port).range(1..=65535));

                ui.add_enabled_ui(!is_busy, |ui| {
                    if ui.button("Host Listen Server").clicked() {
                        let mut opts = self.build_base_launch_options();
                        opts.host_listen = true;
                        opts.dedicated = false;
                        self.spawn_engine_task(
                            ctx,
                            EngineTaskKind::DesktopLaunch,
                            opts,
                            "Hosting Listen Server...",
                        );
                    }
                    if ui.button("Dedicated Server").clicked() {
                        let mut opts = self.build_base_launch_options();
                        opts.dedicated = true;
                        opts.host_listen = false;
                        self.spawn_engine_task(
                            ctx,
                            EngineTaskKind::DesktopLaunch,
                            opts,
                            "Launching Dedicated Server...",
                        );
                    }
                });
            });

            ui.add_space(6.0);
            ui.horizontal(|ui| {
                ui.label(RichText::new("Room Code:").strong());
                ui.add(
                    egui::TextEdit::singleline(&mut self.room_code_input)
                        .desired_width(220.0)
                        .hint_text("GSR-XXXX-XXXX-XXXXX"),
                );
                ui.add_enabled_ui(!is_busy, |ui| {
                    if theme::accent_button(ui, "Join by Code").clicked() {
                        let code = self.room_code_input.trim().to_string();
                        if code.is_empty() {
                            self.set_status("Enter a GSR-XXXX-XXXX-XXXXX room code", true);
                        } else {
                            let mut opts = self.build_base_launch_options();
                            opts.connect_addr = Some(code.clone());
                            self.spawn_engine_task(
                                ctx,
                                EngineTaskKind::DesktopLaunch,
                                opts,
                                &format!("Joining room {code}..."),
                            );
                        }
                    }
                });
                ui.label(
                    RichText::new("Tip: While hosting in-game, click [Copy Room Code] in Find Servers or run room_code in console.")
                        .small()
                        .color(theme::TEXT_MUTED),
                );
            });
        });

        ui.add_space(8.0);

        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.horizontal(|ui| {
                ui.heading("LAN & Favorite Servers");
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    let refreshing = self.browser_rx.is_some();
                    ui.add_enabled_ui(!refreshing, |ui| {
                        if ui
                            .button(if refreshing {
                                "Refreshing..."
                            } else {
                                "Refresh LAN & Favorites"
                            })
                            .clicked()
                        {
                            self.spawn_server_refresh(ctx);
                        }
                    });
                });
            });

            ui.horizontal(|ui| {
                ui.label("Add Favorite:");
                ui.add(
                    egui::TextEdit::singleline(&mut self.new_fav_name)
                        .desired_width(160.0)
                        .hint_text("Server Name"),
                );
                ui.add(
                    egui::TextEdit::singleline(&mut self.new_fav_addr)
                        .desired_width(180.0)
                        .hint_text("192.168.1.10:27015"),
                );
                if ui.button("Add").clicked() {
                    let addr = self.new_fav_addr.trim().to_string();
                    if !addr.is_empty() {
                        let name = if self.new_fav_name.trim().is_empty() {
                            addr.clone()
                        } else {
                            self.new_fav_name.trim().to_string()
                        };
                        self.profile
                            .favorites
                            .push(FavoriteServer { name, address: addr });
                        self.new_fav_name.clear();
                        self.new_fav_addr.clear();
                        let _ = self.profile.save();
                        self.spawn_server_refresh(ctx);
                    }
                }
            });

            ui.add_space(6.0);

            let mut connect_target: Option<String> = None;
            let mut remove_fav_addr: Option<String> = None;

            egui::ScrollArea::vertical()
                .id_salt("server_browser_scroll")
                .max_height(360.0)
                .show(ui, |ui| {
                    if self.servers.is_empty() {
                        ui.label(
                            RichText::new(
                                "No servers queried yet. Click 'Refresh LAN & Favorites' to scan.",
                            )
                            .color(theme::TEXT_MUTED),
                        );
                    } else {
                        egui::Grid::new("server_browser_grid")
                            .num_columns(7)
                            .striped(true)
                            .spacing([14.0, 6.0])
                            .show(ui, |ui| {
                                ui.label(RichText::new("Server").strong());
                                ui.label(RichText::new("Address").strong());
                                ui.label(RichText::new("Map").strong());
                                ui.label(RichText::new("Game").strong());
                                ui.label(RichText::new("Players").strong());
                                ui.label(RichText::new("Ping").strong());
                                ui.label(RichText::new("Actions").strong());
                                ui.end_row();

                                for srv in &self.servers {
                                    ui.horizontal(|ui| {
                                        if srv.is_favorite {
                                            theme::status_badge(ui, "FAV", theme::AMBER);
                                        }
                                        if srv.is_lan {
                                            theme::status_badge(ui, "LAN", theme::STATUS_OK);
                                        }
                                        if srv.password_protected {
                                            theme::status_badge(ui, "PW", theme::STATUS_WARN);
                                        }
                                        ui.label(&srv.name);
                                    });
                                    ui.label(
                                        RichText::new(&srv.address).color(theme::TEXT_MUTED),
                                    );
                                    ui.label(&srv.map);
                                    ui.label(&srv.game);
                                    ui.label(format!("{}/{}", srv.players, srv.max_players));
                                    match srv.ping_ms {
                                        Some(ms) => ui.label(format!("{ms} ms")),
                                        None => ui.label(
                                            RichText::new("Offline").color(theme::STATUS_ERR),
                                        ),
                                    };
                                    ui.horizontal(|ui| {
                                        ui.add_enabled_ui(!is_busy, |ui| {
                                            if ui.button("Connect").clicked() {
                                                connect_target = Some(srv.address.clone());
                                            }
                                        });
                                        if srv.is_favorite && ui.button("Remove").clicked() {
                                            remove_fav_addr = Some(srv.address.clone());
                                        }
                                    });
                                    ui.end_row();
                                }
                            });
                    }
                });

            if let Some(addr) = remove_fav_addr {
                self.profile.favorites.retain(|f| f.address != addr);
                let _ = self.profile.save();
                self.servers.retain(|s| s.address != addr || s.is_lan);
            }

            if let Some(addr) = connect_target {
                self.profile.connect_addr = addr.clone();
                let mut opts = self.build_base_launch_options();
                opts.connect_addr = Some(addr.clone());
                self.spawn_engine_task(
                    ctx,
                    EngineTaskKind::DesktopLaunch,
                    opts,
                    &format!("Connecting to {addr}..."),
                );
            }
        });
    }

}

impl eframe::App for LauncherApp {
    fn update(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        self.poll_background_tasks();
        self.ai_studio.render_detached_viewport_if_open(ctx);

        egui::TopBottomPanel::top("header_panel")
            .frame(
                egui::Frame::none()
                    .fill(theme::CARD_BG)
                    .inner_margin(egui::Margin::same(12.0))
                    .stroke(egui::Stroke::new(1.0_f32, theme::BORDER_SUBTLE)),
            )
            .show(ctx, |ui| {
                self.render_header(ui);
            });

        egui::TopBottomPanel::bottom("status_panel")
            .frame(
                egui::Frame::none()
                    .fill(theme::CARD_BG)
                    .inner_margin(egui::Margin::symmetric(12.0, 6.0))
                    .stroke(egui::Stroke::new(1.0_f32, theme::BORDER_SUBTLE)),
            )
            .show(ctx, |ui| {
                ui.horizontal(|ui| {
                    let color = if self.status_is_error {
                        theme::STATUS_ERR
                    } else if self.engine_rx.is_some() || self.browser_rx.is_some() {
                        theme::STATUS_WARN
                    } else {
                        theme::STATUS_OK
                    };
                    ui.colored_label(color, "●");
                    ui.label(&self.status_message);

                    if let Some(code) = self.last_exit_code {
                        ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                            let code_color: Color32 = if code == 0 {
                                theme::TEXT_MUTED
                            } else {
                                theme::STATUS_ERR
                            };
                            ui.label(
                                RichText::new(format!("Last Exit Code: {code}")).color(code_color),
                            );
                        });
                    }
                });
            });

        egui::CentralPanel::default()
            .frame(
                egui::Frame::none()
                    .fill(theme::BG_SLATE)
                    .inner_margin(egui::Margin::same(14.0)),
            )
            .show(ctx, |ui| match self.active_tab {
                ActiveTab::PlayAndMods => self.render_play_and_mods(ui, ctx),
                ActiveTab::Multiplayer => self.render_multiplayer(ui, ctx),
                ActiveTab::BotsAndAi => self.render_bots_and_ai(ui, ctx),
                ActiveTab::AiStudio => {
                    if self.ai_studio.is_detached() {
                        theme::card_frame(false).show(ui, |ui| {
                            ui.set_width(ui.available_width());
                            ui.heading("Rust AI Debug Studio is Open in a Detached Window");
                            ui.add_space(6.0);
                            if ui.button("Dock AI Studio Back in Tab").clicked() {
                                self.ai_studio.set_detached(false);
                            }
                        });
                    } else {
                        egui::ScrollArea::vertical()
                            .id_salt("ai_studio_main_scroll")
                            .show(ui, |ui| {
                                self.ai_studio.render(ui, ctx, true);
                            });
                    }
                }
                ActiveTab::GraphicsAndConfig => self.render_graphics_and_config(ui, ctx),
                ActiveTab::DiagnosticsAndLogs => self.render_diagnostics_and_logs(ui, ctx),
            });
    }

    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        let _ = self.profile.save();
    }
}
