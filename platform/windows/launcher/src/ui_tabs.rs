use crate::profile::BotProfileConfig;
use super::*;

impl LauncherApp {
    pub(super) fn render_bots_and_ai(&mut self, ui: &mut egui::Ui, ctx: &egui::Context) {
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

    pub(super) fn render_graphics_and_config(&mut self, ui: &mut egui::Ui, ctx: &egui::Context) {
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

    pub(super) fn render_diagnostics_and_logs(&mut self, ui: &mut egui::Ui, ctx: &egui::Context) {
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
