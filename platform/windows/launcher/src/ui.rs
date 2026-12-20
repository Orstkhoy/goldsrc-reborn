use crate::ai_studio::AiStudioPanel;
use crate::ffi::{self, LaunchOptions};
use crate::profile::{BotProfileConfig, FavoriteServer, LauncherProfile};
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
    servers: Vec<ServerEntry>,
    new_fav_name: String,
    new_fav_addr: String,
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
            servers: Vec::new(),
            new_fav_name: String::new(),
            new_fav_addr: String::new(),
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

    fn rescan_mods(&mut self) {
        let base = self.profile.base_path.trim();
        if base.is_empty() {
            self.mods.clear();
            return;
        }
        let path = Path::new(base);
        if !path.is_dir() {
            self.mods.clear();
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
        self.set_status(
            format!("Discovered {} mod(s)", self.mods.len()),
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
        if !self.profile.rt.hd_textures {
            cmds.push("r_hd_textures 0".to_string());
        }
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
                        .hint_text("127.0.0.1:27015"),
                );
                ui.add_enabled_ui(!is_busy, |ui| {
                    if theme::accent_button(ui, "Connect").clicked() {
                        let addr = self.profile.connect_addr.trim().to_string();
                        if addr.is_empty() {
                            self.set_status("Enter a server address (ip:port)", true);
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

    fn render_bots_and_ai(&mut self, ui: &mut egui::Ui, ctx: &egui::Context) {
        let is_busy = self.engine_rx.is_some();

        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.heading("Bots & AI Configuration");
            ui.label(
                RichText::new("Configure offline bot quota, skill tier, AI debug overlay, and personality.")
                    .color(theme::TEXT_MUTED),
            );
            ui.add_space(8.0);

            egui::Grid::new("bots_ai_grid")
                .num_columns(2)
                .spacing([16.0, 10.0])
                .show(ui, |ui| {
                    ui.label("Bot Count (bot_quota):");
                    ui.add(egui::Slider::new(&mut self.profile.bots.bot_quota, 0..=32));
                    ui.end_row();

                    ui.label("Difficulty (bot_difficulty):");
                    let diff_labels = ["0 — Easy", "1 — Normal", "2 — Hard", "3 — Expert"];
                    let diff_idx = (self.profile.bots.bot_difficulty as usize).min(3);
                    egui::ComboBox::from_id_salt("bot_difficulty_combo")
                        .selected_text(diff_labels[diff_idx])
                        .show_ui(ui, |ui| {
                            for (idx, label) in diff_labels.iter().enumerate() {
                                ui.selectable_value(
                                    &mut self.profile.bots.bot_difficulty,
                                    idx as u8,
                                    *label,
                                );
                            }
                        });
                    ui.end_row();

                    ui.label("AI Debug Overlay (bot_debug):");
                    let debug_labels = [
                        "0 — Off",
                        "1 — HUD + Paths / LKP",
                        "2 — +NavGraph Waypoints",
                        "3 — Full Verbose",
                    ];
                    let dbg_idx = (self.profile.bots.bot_debug as usize).min(3);
                    egui::ComboBox::from_id_salt("bot_debug_combo")
                        .selected_text(debug_labels[dbg_idx])
                        .show_ui(ui, |ui| {
                            for (idx, label) in debug_labels.iter().enumerate() {
                                ui.selectable_value(
                                    &mut self.profile.bots.bot_debug,
                                    idx as u8,
                                    *label,
                                );
                            }
                        });
                    ui.end_row();

                    ui.label("Aggression:");
                    ui.add(
                        egui::Slider::new(&mut self.profile.bots.bot_aggression, 0.0..=1.0)
                            .fixed_decimals(2),
                    );
                    ui.end_row();

                    ui.label("Teamwork:");
                    ui.add(
                        egui::Slider::new(&mut self.profile.bots.bot_teamwork, 0.0..=1.0)
                            .fixed_decimals(2),
                    );
                    ui.end_row();

                    ui.label("Custom Bot Names:");
                    ui.add(
                        egui::TextEdit::multiline(&mut self.profile.bots.custom_names)
                            .desired_width(420.0)
                            .desired_rows(3)
                            .hint_text("Comma- or newline-separated names (e.g. Maverick, Viper, Goose)"),
                    );
                    ui.end_row();
                });

            ui.add_space(12.0);
            ui.horizontal(|ui| {
                ui.add_enabled_ui(!is_busy, |ui| {
                    if theme::accent_button(ui, "Launch with Bots").clicked() {
                        let opts = self.build_base_launch_options();
                        self.spawn_engine_task(
                            ctx,
                            EngineTaskKind::DesktopLaunch,
                            opts,
                            "Launching GoldSrc Reborn with Bots...",
                        );
                    }
                    if ui.button("Launch & Inspect in AI Studio").clicked() {
                        let opts = self.build_base_launch_options();
                        self.spawn_engine_task(
                            ctx,
                            EngineTaskKind::DesktopLaunch,
                            opts,
                            "Launching GoldSrc Reborn + Rust AI Studio...",
                        );
                        self.active_tab = ActiveTab::AiStudio;
                    }
                });
                if ui.button("Open AI Studio").clicked() {
                    self.active_tab = ActiveTab::AiStudio;
                }

                if ui.button("Save Profile").clicked() {
                    match self.profile.save() {
                        Ok(()) => self.set_status("Profile saved", false),
                        Err(e) => self.set_status(e, true),
                    }
                }

                if ui.button("Reset Defaults").clicked() {
                    self.profile.bots = BotProfileConfig::default();
                    self.set_status("Bot & AI settings reset to defaults", false);
                }
            });
        });
    }

    fn render_graphics_and_config(&mut self, ui: &mut egui::Ui, ctx: &egui::Context) {
        let is_busy = self.engine_rx.is_some();

        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.heading("Graphics & Engine Configuration");
            ui.add_space(6.0);

            egui::Grid::new("config_grid")
                .num_columns(2)
                .spacing([16.0, 10.0])
                .show(ui, |ui| {
                    ui.label("RHI Backend:");
                    egui::ComboBox::from_id_salt("rhi_backend_combo")
                        .selected_text(&self.profile.rhi_backend)
                        .show_ui(ui, |ui| {
                            for backend in ["auto", "vulkan", "dx12"] {
                                ui.selectable_value(
                                    &mut self.profile.rhi_backend,
                                    backend.to_string(),
                                    backend,
                                );
                            }
                        });
                    ui.end_row();

                    ui.label("GPU Validation:");
                    ui.checkbox(
                        &mut self.profile.enable_validation,
                        "Enable RHI validation layers (debug)",
                    );
                    ui.end_row();

                    ui.label("Player Name:");
                    ui.add(
                        egui::TextEdit::singleline(&mut self.profile.player_name)
                            .desired_width(280.0),
                    );
                    ui.end_row();

                    ui.label("Exec Config (.cfg):");
                    ui.add(
                        egui::TextEdit::singleline(&mut self.profile.exec_cfg)
                            .desired_width(280.0)
                            .hint_text("autoexec.cfg"),
                    );
                    ui.end_row();

                    ui.label("Custom --cmd Args:");
                    ui.add(
                        egui::TextEdit::singleline(&mut self.profile.startup_cmd)
                            .desired_width(420.0)
                            .hint_text("+sv_cheats 1 +fps_max 144"),
                    );
                    ui.end_row();
                });

            ui.add_space(12.0);
            ui.horizontal(|ui| {
                ui.add_enabled_ui(!is_busy, |ui| {
                    if theme::accent_button(ui, "Run Headless RHI Smoke Test").clicked() {
                        let opts = self.build_base_launch_options();
                        self.spawn_engine_task(
                            ctx,
                            EngineTaskKind::HeadlessSmoke,
                            opts,
                            "Running Headless RHI Smoke Test...",
                        );
                    }
                });

                if ui.button("Save Profile").clicked() {
                    match self.profile.save() {
                        Ok(()) => self.set_status("Profile saved", false),
                        Err(e) => self.set_status(e, true),
                    }
                }
            });
        });

        ui.add_space(12.0);
        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.heading("Ray Tracing, Upscaling & HD Packs");
            ui.label(
                RichText::new(
                    "DX12 DXR 1.1 / Vulkan 1.2 RayQuery inline RT. SVGF is automatically bypassed when DLSS-RR or FSR Ray Regeneration is active.",
                )
                .small()
                .color(theme::TEXT_MUTED),
            );
            ui.add_space(6.0);

            egui::Grid::new("rt_config_grid")
                .num_columns(2)
                .spacing([16.0, 10.0])
                .show(ui, |ui| {
                    ui.label("Ray Tracing Mode:");
                    let rt_mode_label = match self.profile.rt.rt_mode {
                        1 => "1 — Hybrid (RT Reflections + Dynamic Shadows/AO)",
                        2 => "2 — Full RT Relight (BSP Lights + 1-Bounce GI)",
                        _ => "0 — Off (Classic Raster, Zero RT VRAM)",
                    };
                    egui::ComboBox::from_id_salt("rt_mode_combo")
                        .selected_text(rt_mode_label)
                        .show_ui(ui, |ui| {
                            ui.selectable_value(
                                &mut self.profile.rt.rt_mode,
                                0,
                                "0 — Off (Classic Raster)",
                            );
                            ui.selectable_value(
                                &mut self.profile.rt.rt_mode,
                                1,
                                "1 — Hybrid Enhancement",
                            );
                            ui.selectable_value(
                                &mut self.profile.rt.rt_mode,
                                2,
                                "2 — Full RT Relight",
                            );
                        });
                    ui.end_row();

                    ui.label("RT Denoiser:");
                    egui::ComboBox::from_id_salt("rt_denoiser_combo")
                        .selected_text(&self.profile.rt.rt_denoiser)
                        .show_ui(ui, |ui| {
                            for (tok, lbl) in [
                                ("auto", "auto (DLSS-RR -> FSR-RR -> SVGF)"),
                                ("svgf", "svgf (Built-in Clean-Room SVGF)"),
                                ("dlss_rr", "dlss_rr (NVIDIA Ray Reconstruction)"),
                                ("fsr_rr", "fsr_rr (AMD FSR Ray Regeneration)"),
                                ("off", "off (Raw 1-spp RT)"),
                            ] {
                                ui.selectable_value(
                                    &mut self.profile.rt.rt_denoiser,
                                    tok.to_string(),
                                    lbl,
                                );
                            }
                        });
                    ui.end_row();

                    ui.label("Upscaler:");
                    egui::ComboBox::from_id_salt("rt_upscaler_combo")
                        .selected_text(&self.profile.rt.upscaler)
                        .show_ui(ui, |ui| {
                            for tok in ["off", "auto", "dlss", "fsr", "native"] {
                                ui.selectable_value(
                                    &mut self.profile.rt.upscaler,
                                    tok.to_string(),
                                    tok,
                                );
                            }
                        });
                    ui.end_row();

                    ui.label("Upscaler Quality:");
                    egui::ComboBox::from_id_salt("rt_upscaler_quality_combo")
                        .selected_text(&self.profile.rt.upscaler_quality)
                        .show_ui(ui, |ui| {
                            for tok in [
                                "native_aa",
                                "quality",
                                "balanced",
                                "performance",
                                "ultra_performance",
                            ] {
                                ui.selectable_value(
                                    &mut self.profile.rt.upscaler_quality,
                                    tok.to_string(),
                                    tok,
                                );
                            }
                        });
                    ui.end_row();

                    ui.label("Frame Generation:");
                    egui::ComboBox::from_id_salt("rt_fg_combo")
                        .selected_text(&self.profile.rt.frame_gen)
                        .show_ui(ui, |ui| {
                            for tok in ["off", "auto", "dlss_g", "fsr_fg"] {
                                if ui
                                    .selectable_value(
                                        &mut self.profile.rt.frame_gen,
                                        tok.to_string(),
                                        tok,
                                    )
                                    .clicked()
                                    && tok == "dlss_g"
                                    && self.profile.rt.reflex == "off"
                                {
                                    self.profile.rt.reflex = "on".to_string();
                                }
                            }
                        });
                    ui.end_row();

                    ui.label("Low Latency (Reflex):");
                    egui::ComboBox::from_id_salt("rt_reflex_combo")
                        .selected_text(&self.profile.rt.reflex)
                        .show_ui(ui, |ui| {
                            for tok in ["auto", "off", "on", "boost"] {
                                ui.selectable_value(
                                    &mut self.profile.rt.reflex,
                                    tok.to_string(),
                                    tok,
                                );
                            }
                        });
                    ui.end_row();

                    ui.label("HD Texture Packs (.zip):");
                    ui.checkbox(
                        &mut self.profile.rt.hd_textures,
                        "Auto-load TrueColor 4x HD texture packs (r_hd_textures)",
                    );
                    ui.end_row();

                    ui.label("Auto-Fetch Runtimes:");
                    ui.checkbox(
                        &mut self.profile.rt.auto_fetch_runtimes,
                        "Automatically fetch missing official NVIDIA/AMD/D3D12 DLLs on Play",
                    );
                    ui.end_row();
                });

            ui.add_space(10.0);
            ui.separator();
            ui.add_space(6.0);
            ui.label(RichText::new("Vendor Runtime DLLs (Signed Official Sources, Outside Git)").strong());
            ui.label(
                RichText::new(format!(
                    "Cache root: {} (Authenticode + SHA-256 verified)",
                    sdks::runtime_home().display()
                ))
                .small()
                .color(theme::TEXT_MUTED),
            );
            ui.add_space(6.0);

            egui::Grid::new("runtime_dll_status_grid")
                .num_columns(2)
                .spacing([16.0, 6.0])
                .show(ui, |ui| {
                    ui.label("NVIDIA Streamline 2.14.16:");
                    if let Some(dir) = &self.runtime_status.nvidia_streamline_dir {
                        let extras = match (self.runtime_status.nvidia_has_rr, self.runtime_status.nvidia_has_fg) {
                            (true, true) => "READY (DLSS SR + Ray Reconstruction + FG + Reflex)",
                            (false, true) => "READY (DLSS SR + FG — click Get NVIDIA to add Ray Reconstruction)",
                            _ => "READY (Streamline)",
                        };
                        theme::status_badge(ui, extras, theme::STATUS_OK).on_hover_text(dir.display().to_string());
                    } else {
                        theme::status_badge(ui, "NOT INSTALLED", theme::STATUS_WARN);
                    }
                    ui.end_row();

                    ui.label("AMD FidelityFX 2.4.0:");
                    if let Some(dir) = &self.runtime_status.amd_fsr_dir {
                        let extras = match (self.runtime_status.amd_has_denoiser, self.runtime_status.amd_has_vk) {
                            (true, true) => "READY (DX12 + Vulkan FSR 4/3 + FG + Ray Regen)",
                            _ => "READY (Partial — click Get AMD FSR to add VK + Ray Regen)",
                        };
                        theme::status_badge(ui, extras, theme::STATUS_OK).on_hover_text(dir.display().to_string());
                    } else {
                        theme::status_badge(ui, "NOT INSTALLED", theme::STATUS_WARN);
                    }
                    ui.end_row();

                    ui.label("Microsoft Agility SDK 1.620.2:");
                    if let Some(dir) = &self.runtime_status.agility_dir {
                        theme::status_badge(ui, "READY (D3D12Core.dll)", theme::STATUS_OK)
                            .on_hover_text(dir.display().to_string());
                    } else {
                        theme::status_badge(ui, "NOT INSTALLED", theme::STATUS_WARN);
                    }
                    ui.end_row();
                });

            ui.add_space(8.0);
            let fetch_busy = self.runtime_rx.is_some();
            ui.add_enabled_ui(!fetch_busy && !is_busy, |ui| {
                ui.horizontal_wrapped(|ui| {
                    if theme::accent_button(ui, "Get All Runtimes").clicked() {
                        self.spawn_runtime_fetch(ctx, RuntimeFetchKind::All);
                    }
                    if ui.button("Get NVIDIA DLSS + RR").clicked() {
                        self.spawn_runtime_fetch(ctx, RuntimeFetchKind::Nvidia);
                    }
                    if ui.button("Get AMD FSR 2.4").clicked() {
                        self.spawn_runtime_fetch(ctx, RuntimeFetchKind::AmdFsr);
                    }
                    if ui.button("Get D3D12 Agility").clicked() {
                        self.spawn_runtime_fetch(ctx, RuntimeFetchKind::Agility);
                    }
                    if ui.button("Refresh").clicked() {
                        self.runtime_status = sdks::auto_wire_runtime_paths();
                        self.set_status("Refreshed runtime DLL status", false);
                    }
                });
            });

            if !self.runtime_last_log.is_empty() {
                ui.add_space(6.0);
                let tail: String = self
                    .runtime_last_log
                    .lines()
                    .rev()
                    .take(4)
                    .collect::<Vec<_>>()
                    .into_iter()
                    .rev()
                    .collect::<Vec<_>>()
                    .join("\n");
                ui.label(RichText::new(tail).monospace().small().color(theme::TEXT_MUTED));
            }
        });
    }

    fn render_diagnostics_and_logs(&mut self, ui: &mut egui::Ui, ctx: &egui::Context) {
        let is_busy = self.engine_rx.is_some();

        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.horizontal(|ui| {
                ui.heading("Diagnostics & gsr.log");
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if ui.button("Refresh Log").clicked() {
                        self.refresh_log_contents();
                    }
                    if ui.button("Copy Report").clicked() {
                        let tail = Self::read_log_tail_static(&self.profile.base_path, 40);
                        let report = format!(
                            "GoldSrc Reborn Diagnostic Report\nFFI Version: {}\nBase Path: {}\nSelected Mod: {}\nRHI Backend: {}\nValidation: {}\nLast Exit Code: {:?}\n\n--- gsr.log tail ---\n{}",
                            self.ffi_version,
                            self.profile.base_path,
                            self.profile.selected_mod,
                            self.profile.rhi_backend,
                            self.profile.enable_validation,
                            self.last_exit_code,
                            tail
                        );
                        ctx.copy_text(report);
                        self.set_status("Diagnostic report copied to clipboard", false);
                    }
                });
            });

            ui.add_space(4.0);
            ui.horizontal(|ui| {
                ui.label(RichText::new("Safe Mode Relaunch:").color(theme::TEXT_MUTED));
                ui.add_enabled_ui(!is_busy, |ui| {
                    if ui.button("Safe Mode (Force Vulkan)").clicked() {
                        let mut opts = self.build_base_launch_options();
                        opts.rhi_backend = "vulkan".to_string();
                        opts.enable_validation = false;
                        opts.startup_cmd = None;
                        self.spawn_engine_task(
                            ctx,
                            EngineTaskKind::DesktopLaunch,
                            opts,
                            "Safe Mode relaunch (Vulkan)...",
                        );
                    }
                    if ui.button("Safe Mode (Force DX12)").clicked() {
                        let mut opts = self.build_base_launch_options();
                        opts.rhi_backend = "dx12".to_string();
                        opts.enable_validation = false;
                        opts.startup_cmd = None;
                        self.spawn_engine_task(
                            ctx,
                            EngineTaskKind::DesktopLaunch,
                            opts,
                            "Safe Mode relaunch (DX12)...",
                        );
                    }
                });
            });

            ui.add_space(8.0);
            egui::ScrollArea::vertical()
                .id_salt("gsr_log_scroll")
                .max_height(380.0)
                .stick_to_bottom(true)
                .show(ui, |ui| {
                    ui.add(
                        egui::TextEdit::multiline(&mut self.log_contents)
                            .font(egui::TextStyle::Monospace)
                            .desired_width(f32::INFINITY)
                            .interactive(false),
                    );
                });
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
