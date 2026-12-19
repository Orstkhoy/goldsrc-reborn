use crate::ffi::{
    self, GsrAiStudioCommand, GsrAiStudioSnapshot, GSR_AI_CMD_CYCLE_BOT, GSR_AI_CMD_PING_SOUND,
    GSR_AI_CMD_POLL, GSR_AI_CMD_PUPPETEER_ACTION, GSR_AI_CMD_SELECT_BOT_SLOT,
    GSR_AI_CMD_SET_BOTS_FROZEN, GSR_AI_CMD_SET_HITBOX_OVERLAY, GSR_AI_CMD_SET_PIP_MODE,
    GSR_AI_CMD_SET_POSE_FROZEN, GSR_AI_CMD_TELEPORT_BOT,
    GSR_AI_CMD_SET_CAM_MODE, GSR_AI_CMD_SET_COALITION, GSR_AI_CMD_SET_CONF_OVERRIDE,
    GSR_AI_CMD_SET_OVERLAY_FLAGS, GSR_AI_CMD_SET_RADAR_RANGE, GSR_AI_CMD_SET_SIM_PAUSED,
    GSR_AI_CMD_SET_STUDIO_ENABLED, GSR_AI_CMD_SET_TIME_SCALE, GSR_AI_CMD_STEP_SINGLE_TICK,
    GSR_AI_STUDIO_ABI_VERSION, GSR_AI_STUDIO_DEFAULT_PORT, GSR_AI_STUDIO_SNAP_MAGIC,
};
use crate::theme;
use egui::{pos2, vec2, Align2, Color32, FontId, Pos2, Rect, RichText, Sense, Stroke};
use std::collections::VecDeque;
use std::net::{Ipv4Addr, SocketAddrV4, UdpSocket};
use std::time::{Duration, Instant};

const MAX_HISTORY_SAMPLES: usize = 120;
const SNAPSHOT_SIZE: usize = std::mem::size_of::<GsrAiStudioSnapshot>();
const COMMAND_SIZE: usize = std::mem::size_of::<GsrAiStudioCommand>();

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum StudioTransport {
    Disconnected,
    DirectFfi,
    UdpLoopback,
}

pub struct AiStudioPanel {
    snapshot: GsrAiStudioSnapshot,
    transport: StudioTransport,
    udp_port: u16,
    udp_socket: Option<UdpSocket>,
    last_udp_poll: Option<Instant>,
    last_udp_rx: Option<Instant>,
    last_sampled_frame: u64,
    history_bot_id: i32,
    conf_history: VecDeque<f32>,
    speed_history: VecDeque<f32>,
    ui_time_scale: f32,
    ui_radar_range: f32,
    ui_conf_slider: f32,
    detached_window: bool,
}

impl Default for AiStudioPanel {
    fn default() -> Self {
        Self::new()
    }
}

impl AiStudioPanel {
    pub fn new() -> Self {
        let udp_socket = UdpSocket::bind(SocketAddrV4::new(Ipv4Addr::LOCALHOST, 0))
            .ok()
            .and_then(|sock| {
                sock.set_nonblocking(true).ok()?;
                Some(sock)
            });

        Self {
            snapshot: GsrAiStudioSnapshot::default(),
            transport: StudioTransport::Disconnected,
            udp_port: GSR_AI_STUDIO_DEFAULT_PORT,
            udp_socket,
            last_udp_poll: None,
            last_udp_rx: None,
            last_sampled_frame: u64::MAX,
            history_bot_id: -1,
            conf_history: VecDeque::with_capacity(MAX_HISTORY_SAMPLES),
            speed_history: VecDeque::with_capacity(MAX_HISTORY_SAMPLES),
            ui_time_scale: 1.0,
            ui_radar_range: 1024.0,
            ui_conf_slider: 50.0,
            detached_window: false,
        }
    }

    pub fn is_detached(&self) -> bool {
        self.detached_window
    }

    pub fn set_detached(&mut self, detached: bool) {
        self.detached_window = detached;
    }

    fn target_udp_addr(&self) -> SocketAddrV4 {
        SocketAddrV4::new(Ipv4Addr::LOCALHOST, self.udp_port.max(1))
    }

    fn encode_command_bytes(cmd: &GsrAiStudioCommand) -> [u8; COMMAND_SIZE] {
        let mut out = [0u8; COMMAND_SIZE];
        unsafe {
            std::ptr::copy_nonoverlapping(
                (cmd as *const GsrAiStudioCommand).cast::<u8>(),
                out.as_mut_ptr(),
                COMMAND_SIZE,
            );
        }
        out
    }

    fn decode_snapshot_bytes(bytes: &[u8]) -> Option<GsrAiStudioSnapshot> {
        if bytes.len() != SNAPSHOT_SIZE {
            return None;
        }
        let mut snap = GsrAiStudioSnapshot::default();
        unsafe {
            std::ptr::copy_nonoverlapping(
                bytes.as_ptr(),
                (&mut snap as *mut GsrAiStudioSnapshot).cast::<u8>(),
                SNAPSHOT_SIZE,
            );
        }
        if snap.magic != GSR_AI_STUDIO_SNAP_MAGIC || snap.abi_version != GSR_AI_STUDIO_ABI_VERSION {
            return None;
        }
        Some(snap)
    }

    fn ingest_snapshot(&mut self, snap: GsrAiStudioSnapshot, mode: StudioTransport) {
        self.transport = mode;
        if snap.time_scale.is_finite() && snap.time_scale >= 0.05 {
            self.ui_time_scale = snap.time_scale.clamp(0.05, 2.0);
        }
        if snap.radar_range_u.is_finite() && snap.radar_range_u >= 256.0 {
            self.ui_radar_range = snap.radar_range_u.clamp(256.0, 4096.0);
        }
        if snap.conf_override_active != 0 && snap.conf_total.is_finite() {
            self.ui_conf_slider = (snap.conf_total.clamp(0.0, 1.0) * 100.0).round();
        }

        if snap.bot_id != self.history_bot_id {
            self.history_bot_id = snap.bot_id;
            self.conf_history.clear();
            self.speed_history.clear();
            self.last_sampled_frame = u64::MAX;
        }

        if snap.bot_id >= 0 && snap.frame_index != self.last_sampled_frame {
            self.last_sampled_frame = snap.frame_index;
            if self.conf_history.len() >= MAX_HISTORY_SAMPLES {
                self.conf_history.pop_front();
            }
            if self.speed_history.len() >= MAX_HISTORY_SAMPLES {
                self.speed_history.pop_front();
            }
            self.conf_history
                .push_back(snap.conf_total.clamp(0.0, 1.0));
            self.speed_history
                .push_back((snap.speed_ups / 320.0).clamp(0.0, 1.0));
        }

        self.snapshot = snap;
    }

    fn drain_udp_replies(&mut self) -> bool {
        let mut received_any = false;
        let mut latest_snap: Option<GsrAiStudioSnapshot> = None;
        if let Some(sock) = &self.udp_socket {
            let mut buf = vec![0u8; SNAPSHOT_SIZE + 64];
            for _ in 0..8 {
                match sock.recv_from(&mut buf) {
                    Ok((len, src)) => {
                        if src.ip().is_loopback() {
                            if let Some(snap) = Self::decode_snapshot_bytes(&buf[..len]) {
                                latest_snap = Some(snap);
                                received_any = true;
                            }
                        }
                    }
                    Err(_) => break,
                }
            }
        }
        if let Some(snap) = latest_snap {
            self.last_udp_rx = Some(Instant::now());
            self.ingest_snapshot(snap, StudioTransport::UdpLoopback);
        }
        received_any
    }

    pub fn poll(&mut self, ctx: &egui::Context) {
        let mut ffi_snap = GsrAiStudioSnapshot::default();
        let rc = ffi::get_ai_studio_snapshot(&mut ffi_snap);
        if rc == 1
            && ffi_snap.magic == GSR_AI_STUDIO_SNAP_MAGIC
            && ffi_snap.engine_active != 0
        {
            self.ingest_snapshot(ffi_snap, StudioTransport::DirectFfi);
            ctx.request_repaint_after(Duration::from_millis(16));
            return;
        }

        let now = Instant::now();
        let should_poll = self
            .last_udp_poll
            .is_none_or(|t| now.duration_since(t) >= Duration::from_millis(33));
        if should_poll {
            self.last_udp_poll = Some(now);
            if let Some(sock) = &self.udp_socket {
                let poll_cmd = GsrAiStudioCommand::new(GSR_AI_CMD_POLL, 0, 0, 0.0);
                let pkt = Self::encode_command_bytes(&poll_cmd);
                let _ = sock.send_to(&pkt, self.target_udp_addr());
            }
        }

        self.drain_udp_replies();

        let udp_alive = self
            .last_udp_rx
            .is_some_and(|t| now.duration_since(t) <= Duration::from_millis(650));
        if udp_alive {
            ctx.request_repaint_after(Duration::from_millis(33));
        } else {
            self.transport = StudioTransport::Disconnected;
            self.snapshot.engine_active = 0;
            ctx.request_repaint_after(Duration::from_millis(250));
        }
    }

    pub fn send_command(&mut self, cmd: GsrAiStudioCommand) {
        if self.transport == StudioTransport::DirectFfi && ffi::send_ai_studio_command(&cmd) == 1 {
            let mut ffi_snap = GsrAiStudioSnapshot::default();
            if ffi::get_ai_studio_snapshot(&mut ffi_snap) == 1 && ffi_snap.engine_active != 0 {
                self.ingest_snapshot(ffi_snap, StudioTransport::DirectFfi);
            }
            return;
        }

        if let Some(sock) = &self.udp_socket {
            let pkt = Self::encode_command_bytes(&cmd);
            let _ = sock.send_to(&pkt, self.target_udp_addr());
        }
        self.drain_udp_replies();
    }

    pub fn render_detached_viewport_if_open(&mut self, ctx: &egui::Context) {
        if !self.detached_window {
            return;
        }
        self.poll(ctx);

        let viewport_id = egui::ViewportId::from_hash_of("gsr_ai_debug_studio_viewport");
        let builder = egui::ViewportBuilder::default()
            .with_title("GoldSrc Reborn — Rust AI Debug Studio")
            .with_inner_size([1200.0, 760.0])
            .with_min_inner_size([920.0, 600.0]);

        let mut close_requested = false;
        ctx.show_viewport_immediate(viewport_id, builder, |vctx, _class| {
            if vctx.input(|i| i.viewport().close_requested()) {
                close_requested = true;
            }
            egui::CentralPanel::default()
                .frame(
                    egui::Frame::none()
                        .fill(theme::BG_SLATE)
                        .inner_margin(egui::Margin::same(12.0)),
                )
                .show(vctx, |ui| {
                    self.render_body(ui, vctx, false);
                });
        });

        if close_requested {
            self.detached_window = false;
        }
    }

    pub fn render(&mut self, ui: &mut egui::Ui, ctx: &egui::Context, allow_popout_toggle: bool) {
        self.poll(ctx);
        self.render_body(ui, ctx, allow_popout_toggle);
    }

    fn render_body(
        &mut self,
        ui: &mut egui::Ui,
        _ctx: &egui::Context,
        allow_popout_toggle: bool,
    ) {
        self.render_top_bar(ui, allow_popout_toggle);
        ui.add_space(6.0);

        if self.transport == StudioTransport::Disconnected || self.snapshot.engine_active == 0 {
            self.render_disconnected_card(ui);
            return;
        }

        self.render_controls_ribbon(ui);
        ui.add_space(8.0);

        ui.columns(3, |cols| {
            self.render_roster_and_loadout(&mut cols[0]);
            self.render_confidence_and_brain(&mut cols[1]);
            self.render_tactical_radar(&mut cols[2]);
        });
    }

    fn render_top_bar(&mut self, ui: &mut egui::Ui, allow_popout_toggle: bool) {
        let snap = self.snapshot;
        let map_name = ffi::fixed_buf_to_string(&snap.map_name);
        let game_dir = ffi::fixed_buf_to_string(&snap.game_dir);

        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.horizontal_wrapped(|ui| {
                ui.label(
                    RichText::new("RUST AI DEBUG STUDIO")
                        .size(16.0)
                        .strong()
                        .color(theme::AMBER),
                );

                match self.transport {
                    StudioTransport::DirectFfi => {
                        theme::status_badge(ui, "DIRECT FFI (IN-PROCESS)", theme::STATUS_OK);
                    }
                    StudioTransport::UdpLoopback => {
                        theme::status_badge(
                            ui,
                            &format!("UDP 127.0.0.1:{}", self.udp_port),
                            theme::STATUS_OK,
                        );
                    }
                    StudioTransport::Disconnected => {
                        theme::status_badge(ui, "STANDBY", theme::STATUS_WARN);
                    }
                }

                if snap.engine_active != 0 {
                    let (mode_title, mode_color) = match snap.game_mode {
                        2 => ("COUNTER-STRIKE 1.6", Color32::from_rgb(0x52, 0xB6, 0xFF)),
                        1 => ("HALF-LIFE FFA DEATHMATCH", theme::AMBER),
                        _ => ("HALF-LIFE CAMPAIGN", theme::STATUS_OK),
                    };
                    theme::status_badge(ui, mode_title, mode_color);

                    let map_label = if map_name.is_empty() {
                        "(no map loaded)".to_string()
                    } else {
                        format!(
                            "{} ({})",
                            map_name,
                            if game_dir.is_empty() { "valve" } else { &game_dir }
                        )
                    };
                    ui.label(RichText::new(map_label).color(theme::TEXT_SECONDARY));
                }

                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if allow_popout_toggle {
                        let pop_lbl = if self.detached_window {
                            "Dock Studio Window"
                        } else {
                            "Pop Out Window"
                        };
                        if ui.button(pop_lbl).clicked() {
                            self.detached_window = !self.detached_window;
                        }
                    } else if self.detached_window && ui.button("Dock Back in Launcher").clicked()
                    {
                        self.detached_window = false;
                    }

                    ui.add(
                        egui::DragValue::new(&mut self.udp_port)
                            .range(1024..=65535)
                            .prefix("UDP Port: "),
                    );
                });
            });
        });
    }

    fn render_disconnected_card(&mut self, ui: &mut egui::Ui) {
        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.heading("Waiting for Live GoldSrc Reborn Engine Session");
            ui.add_space(4.0);
            ui.label(
                RichText::new(
                    "Launch Half-Life or Counter-Strike 1.6 with bots from 'Play & Mods' or 'Bots & AI' (zero-copy Direct C-ABI FFI), \
                     or run standalone goldsrc_reborn alongside this window (auto-connects via localhost UDP 127.0.0.1:27099).",
                )
                .color(theme::TEXT_SECONDARY),
            );
            ui.add_space(6.0);
            ui.label(
                RichText::new(
                    "Tip: Press F4 in-game (or toggle '3D Overlays & Studio Cam' here once connected) to draw 3D NavGraph/A* paths \
                     in the game viewport without unlocking or blocking your FPS mouse aim.",
                )
                .size(12.0)
                .color(theme::TEXT_MUTED),
            );
        });
    }

    fn render_controls_ribbon(&mut self, ui: &mut egui::Ui) {
        let snap = self.snapshot;
        let is_cs = snap.game_mode == 2;
        let is_dm = snap.game_mode == 1;

        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.horizontal_wrapped(|ui| {
                let bridge_on = snap.studio_enabled != 0;
                let bridge_btn = egui::Button::new(
                    RichText::new(if bridge_on {
                        "3D Bridge: ON (F4)"
                    } else {
                        "3D Bridge: OFF (F4)"
                    })
                    .strong()
                    .color(if bridge_on {
                        Color32::BLACK
                    } else {
                        theme::TEXT_PRIMARY
                    }),
                )
                .fill(if bridge_on {
                    theme::AMBER
                } else {
                    Color32::from_rgb(0x25, 0x2B, 0x35)
                });
                if ui.add(bridge_btn).clicked() {
                    self.send_command(GsrAiStudioCommand::new(
                        GSR_AI_CMD_SET_STUDIO_ENABLED,
                        u8::from(!bridge_on),
                        0,
                        0.0,
                    ));
                }

                ui.separator();
                ui.label(RichText::new("Cam:").color(theme::TEXT_MUTED));
                for (cm_id, cm_lbl) in [
                    (0i32, "Player"),
                    (1i32, "1st POV"),
                    (2i32, "Chase"),
                    (3i32, "Free"),
                ] {
                    let active = (snap.studio_enabled != 0 && snap.cam_mode as i32 == cm_id)
                        || (snap.studio_enabled == 0 && cm_id == 0);
                    if ui.selectable_label(active, cm_lbl).clicked() {
                        self.send_command(GsrAiStudioCommand::new(
                            GSR_AI_CMD_SET_CAM_MODE,
                            0,
                            cm_id,
                            0.0,
                        ));
                    }
                }

                ui.separator();
                let paused = snap.sim_paused != 0;
                if ui
                    .selectable_label(paused, if paused { "▶ Resume" } else { "⏸ Pause" })
                    .clicked()
                {
                    self.send_command(GsrAiStudioCommand::new(
                        GSR_AI_CMD_SET_SIM_PAUSED,
                        u8::from(!paused),
                        0,
                        0.0,
                    ));
                }
                if ui
                    .button("⏭ Step +1 Tick")
                    .on_hover_text("Pause simulation and step exactly one deterministic 100 Hz tick")
                    .clicked()
                {
                    self.send_command(GsrAiStudioCommand::new(
                        GSR_AI_CMD_STEP_SINGLE_TICK,
                        1,
                        0,
                        0.0,
                    ));
                }

                let ts_resp = ui.add(
                    egui::Slider::new(&mut self.ui_time_scale, 0.05..=2.0)
                        .text("Speed")
                        .suffix("x")
                        .fixed_decimals(2),
                );
                if ts_resp.changed() {
                    self.send_command(GsrAiStudioCommand::new(
                        GSR_AI_CMD_SET_TIME_SCALE,
                        0,
                        0,
                        self.ui_time_scale,
                    ));
                }
                if ui.small_button("0.25x").clicked() {
                    self.ui_time_scale = 0.25;
                    self.send_command(GsrAiStudioCommand::new(
                        GSR_AI_CMD_SET_TIME_SCALE,
                        0,
                        0,
                        0.25,
                    ));
                }
                if ui.small_button("1.0x").clicked() {
                    self.ui_time_scale = 1.0;
                    self.send_command(GsrAiStudioCommand::new(
                        GSR_AI_CMD_SET_TIME_SCALE,
                        0,
                        0,
                        1.0,
                    ));
                }

                ui.separator();
                let frozen = snap.bots_frozen != 0;
                if ui.selectable_label(frozen, "Freeze Move").clicked() {
                    self.send_command(GsrAiStudioCommand::new(
                        GSR_AI_CMD_SET_BOTS_FROZEN,
                        u8::from(!frozen),
                        0,
                        0.0,
                    ));
                }
                let pose_frz = snap.pose_frozen != 0;
                if ui
                    .selectable_label(pose_frz, "Lock Exact Pose")
                    .on_hover_text("Freeze bots at their exact mid-reload / mid-doorframe animation frame & hitboxes")
                    .clicked()
                {
                    self.send_command(GsrAiStudioCommand::new(
                        GSR_AI_CMD_SET_POSE_FROZEN,
                        u8::from(!pose_frz),
                        -1,
                        0.0,
                    ));
                }

                ui.separator();
                ui.label(RichText::new("PiP:").color(theme::TEXT_MUTED));
                for (pm_id, pm_lbl) in [(0i32, "Off"), (1i32, "1st Eye"), (2i32, "Chase")] {
                    if ui
                        .selectable_label(snap.pip_mode as i32 == pm_id, pm_lbl)
                        .clicked()
                    {
                        self.send_command(GsrAiStudioCommand::new(
                            GSR_AI_CMD_SET_PIP_MODE,
                            0,
                            pm_id,
                            0.0,
                        ));
                    }
                }

                ui.separator();
                ui.label(RichText::new("Hitboxes:").color(theme::TEXT_MUTED));
                for (hb_id, hb_lbl) in [(0i32, "Off"), (1i32, "All"), (2i32, "Sel")] {
                    if ui
                        .selectable_label(snap.show_hitboxes as i32 == hb_id, hb_lbl)
                        .clicked()
                    {
                        self.send_command(GsrAiStudioCommand::new(
                            GSR_AI_CMD_SET_HITBOX_OVERLAY,
                            0,
                            hb_id,
                            0.0,
                        ));
                    }
                }

                if is_dm && !is_cs {
                    let coal = snap.coalition_active != 0;
                    if ui.selectable_label(coal, "Bounty Coalition").clicked() {
                        self.send_command(GsrAiStudioCommand::new(
                            GSR_AI_CMD_SET_COALITION,
                            u8::from(!coal),
                            0,
                            0.0,
                        ));
                    }
                }

                if ui.button("🔊 Sound Ping").clicked() {
                    self.send_command(GsrAiStudioCommand::new(GSR_AI_CMD_PING_SOUND, 0, 0, 0.0));
                }

                ui.separator();
                let mut p_paths = snap.show_3d_paths != 0;
                let mut p_nav = snap.show_3d_nav != 0;
                let mut p_items = snap.show_3d_pickups != 0;
                let mut changed_ov = false;
                changed_ov |= ui.checkbox(&mut p_paths, "3D Paths").changed();
                changed_ov |= ui.checkbox(&mut p_nav, "3D Nav").changed();
                changed_ov |= ui.checkbox(&mut p_items, "3D Items").changed();
                if changed_ov {
                    let mask = u8::from(p_paths)
                        | (u8::from(p_nav) << 1)
                        | (u8::from(p_items) << 2);
                    self.send_command(GsrAiStudioCommand::new(
                        GSR_AI_CMD_SET_OVERLAY_FLAGS,
                        mask,
                        0,
                        0.0,
                    ));
                }
            });
        });
    }

    fn render_roster_and_loadout(&mut self, ui: &mut egui::Ui) {
        let snap = self.snapshot;
        let is_cs = snap.game_mode == 2;

        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.horizontal(|ui| {
                ui.label(
                    RichText::new(format!("BOT ROSTER ({})", snap.bot_count))
                        .strong()
                        .color(theme::AMBER),
                );
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if ui.small_button("Next ▶").clicked() {
                        self.send_command(GsrAiStudioCommand::new(
                            GSR_AI_CMD_CYCLE_BOT,
                            0,
                            1,
                            0.0,
                        ));
                    }
                    if ui.small_button("◀ Prev").clicked() {
                        self.send_command(GsrAiStudioCommand::new(
                            GSR_AI_CMD_CYCLE_BOT,
                            0,
                            -1,
                            0.0,
                        ));
                    }
                });
            });
            ui.add_space(4.0);

            let roster_n = (snap.roster_count as usize).min(snap.roster.len());
            if roster_n == 0 {
                ui.label(
                    RichText::new("No active bots on map (set bot_quota > 0).")
                        .color(theme::TEXT_MUTED),
                );
            } else {
                let mut clicked_slot: Option<i32> = None;
                egui::ScrollArea::vertical()
                    .id_salt("ai_studio_roster_scroll")
                    .max_height(185.0)
                    .show(ui, |ui| {
                        for (idx, entry) in snap.roster.iter().take(roster_n).enumerate() {
                            let is_sel = snap.selected_slot == idx as i32;
                            let name = ffi::fixed_buf_to_string(&entry.name);
                            let intent = ffi::fixed_buf_to_string(&entry.intent);
                            let alive = entry.alive != 0;

                            let resp = theme::card_frame(is_sel)
                                .show(ui, |ui| {
                                    ui.set_width(ui.available_width());
                                    ui.horizontal(|ui| {
                                        if is_cs {
                                            let (tl, tc) = if entry.team == 2 {
                                                ("CT", Color32::from_rgb(0x52, 0xB6, 0xFF))
                                            } else {
                                                ("T", Color32::from_rgb(0xFF, 0x7A, 0x52))
                                            };
                                            theme::status_badge(ui, tl, tc);
                                        }
                                        ui.label(
                                            RichText::new(format!("#{} {}", entry.bot_id, name))
                                                .strong()
                                                .color(if alive {
                                                    theme::TEXT_PRIMARY
                                                } else {
                                                    theme::STATUS_ERR
                                                }),
                                        );
                                        ui.with_layout(
                                            egui::Layout::right_to_left(egui::Align::Center),
                                            |ui| {
                                                ui.label(
                                                    RichText::new(format!(
                                                        "{:.0}%",
                                                        entry.confidence * 100.0
                                                    ))
                                                    .size(11.5)
                                                    .color(theme::AMBER),
                                                );
                                                ui.label(
                                                    RichText::new(if alive {
                                                        format!("{} HP | {}", entry.health, intent)
                                                    } else {
                                                        "DEAD".to_string()
                                                    })
                                                    .size(11.5)
                                                    .color(theme::TEXT_MUTED),
                                                );
                                            },
                                        );
                                    });
                                })
                                .response
                                .interact(Sense::click());
                            if resp.clicked() {
                                clicked_slot = Some(idx as i32);
                            }
                        }
                    });

                if let Some(slot) = clicked_slot {
                    self.send_command(GsrAiStudioCommand::new(
                        GSR_AI_CMD_SELECT_BOT_SLOT,
                        0,
                        slot,
                        0.0,
                    ));
                }
            }
        });

        ui.add_space(6.0);

        // Selected Bot Vitals & Loadout Card
        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            if snap.bot_id < 0 {
                ui.label(RichText::new("No bot selected.").color(theme::TEXT_MUTED));
                return;
            }

            let bot_name = ffi::fixed_buf_to_string(&snap.bot_name);
            let team_lbl = ffi::fixed_buf_to_string(&snap.team_label);
            let intent_lbl = ffi::fixed_buf_to_string(&snap.intent_label);
            let stance_lbl = ffi::fixed_buf_to_string(&snap.stance_label);
            let active_wep = ffi::fixed_buf_to_string(&snap.active_weapon);
            let pickup_goal = ffi::fixed_buf_to_string(&snap.pickup_goal_summary);

            ui.horizontal_wrapped(|ui| {
                ui.label(
                    RichText::new(format!("#{} {}", snap.bot_id, bot_name))
                        .size(15.0)
                        .strong()
                        .color(theme::TEXT_PRIMARY),
                );
                if !team_lbl.is_empty() {
                    let tc = if is_cs && team_lbl == "CT" {
                        Color32::from_rgb(0x52, 0xB6, 0xFF)
                    } else if is_cs {
                        Color32::from_rgb(0xFF, 0x7A, 0x52)
                    } else {
                        theme::AMBER
                    };
                    theme::status_badge(ui, &team_lbl, tc);
                }
                theme::status_badge(ui, &intent_lbl, theme::STATUS_OK);
                theme::status_badge(ui, &stance_lbl, theme::TEXT_SECONDARY);
            });

            ui.add_space(4.0);
            ui.add(
                egui::ProgressBar::new((snap.health as f32 / 100.0).clamp(0.0, 1.0))
                    .fill(theme::STATUS_OK)
                    .text(format!("HP: {} / 100", snap.health)),
            );
            ui.add(
                egui::ProgressBar::new((snap.armor as f32 / 100.0).clamp(0.0, 1.0))
                    .fill(Color32::from_rgb(0x3B, 0x9E, 0xFF))
                    .text(format!("Armor: {} / 100", snap.armor)),
            );

            ui.add_space(4.0);
            ui.horizontal_wrapped(|ui| {
                ui.label(RichText::new("Teleport:").size(11.5).color(theme::TEXT_MUTED));
                for (tp_id, tp_lbl) in [(0i32, "TP -> Crosshair"), (1i32, "Bring Here"), (2i32, "Goto Bot")] {
                    if ui.small_button(tp_lbl).clicked() {
                        self.send_command(GsrAiStudioCommand::new(GSR_AI_CMD_TELEPORT_BOT, 0, tp_id, 0.0));
                    }
                }
            });
            ui.horizontal_wrapped(|ui| {
                ui.label(RichText::new("Puppeteer:").size(11.5).color(theme::TEXT_MUTED));
                for (act_id, act_lbl) in [
                    (1i32, "Reload"),
                    (2i32, "Crouch"),
                    (3i32, "Stand"),
                    (4i32, "Jump"),
                    (5i32, "DuckJump"),
                    (6i32, "Shoot"),
                    (8i32, "+Use"),
                    (15i32, "Move -> Aim"),
                    (16i32, "Look @ Me"),
                    (17i32, "Pose Lock"),
                    (18i32, "Hold"),
                    (19i32, "Resume AI"),
                ] {
                    if ui.small_button(act_lbl).clicked() {
                        self.send_command(GsrAiStudioCommand::new(GSR_AI_CMD_PUPPETEER_ACTION, 0, act_id, 0.0));
                    }
                }
                if is_cs {
                    for (cs_act, cs_lbl) in [
                        (9i32, "HE"),
                        (10i32, "Flash"),
                        (11i32, "Smoke"),
                        (12i32, "Plant"),
                        (13i32, "Defuse"),
                        (14i32, "FakeDef"),
                    ] {
                        if ui.small_button(cs_lbl).clicked() {
                            self.send_command(GsrAiStudioCommand::new(GSR_AI_CMD_PUPPETEER_ACTION, 0, cs_act, 0.0));
                        }
                    }
                }
            });

            ui.horizontal_wrapped(|ui| {
                ui.label(
                    RichText::new(format!(
                        "Speed: {:.0} ups  |  Yaw: {:.0}°  Pitch: {:.0}°",
                        snap.speed_ups, snap.yaw_deg, snap.pitch_deg
                    ))
                    .size(12.0)
                    .color(theme::TEXT_SECONDARY),
                );
            });
            ui.label(
                RichText::new(format!(
                    "Origin: ({:.0}, {:.0}, {:.0})",
                    snap.pos_x, snap.pos_y, snap.pos_z
                ))
                .size(11.5)
                .color(theme::TEXT_MUTED),
            );

            ui.separator();
            ui.label(
                RichText::new(format!(
                    "Equipped: {} ({} / {})",
                    if active_wep.is_empty() {
                        "None"
                    } else {
                        &active_wep
                    },
                    snap.clip,
                    snap.reserve
                ))
                .strong()
                .color(theme::AMBER),
            );

            let inv_n = (snap.inventory_count as usize).min(snap.inventory.len());
            for slot in snap.inventory.iter().take(inv_n) {
                let wname = ffi::fixed_buf_to_string(&slot.name);
                let col = if slot.active != 0 {
                    theme::TEXT_PRIMARY
                } else {
                    theme::TEXT_MUTED
                };
                ui.label(
                    RichText::new(format!(
                        "{} {}  [{}/{}]",
                        if slot.active != 0 { "▸" } else { " " },
                        wname,
                        slot.clip,
                        slot.reserve
                    ))
                    .size(12.0)
                    .color(col),
                );
            }

            if !pickup_goal.is_empty() {
                ui.add_space(2.0);
                ui.label(
                    RichText::new(pickup_goal)
                        .size(11.5)
                        .strong()
                        .color(Color32::from_rgb(0x4E, 0xD4, 0xFF)),
                );
            }
        });
    }

    fn render_confidence_and_brain(&mut self, ui: &mut egui::Ui) {
        let snap = self.snapshot;

        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.horizontal(|ui| {
                ui.label(
                    RichText::new(format!(
                        "DYNAMIC CONFIDENCE: {:.0}%",
                        snap.conf_total * 100.0
                    ))
                    .strong()
                    .color(theme::AMBER),
                );
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if snap.conf_override_active != 0 {
                        theme::status_badge(ui, "LOCKED OVERRIDE", theme::STATUS_WARN);
                    } else {
                        theme::status_badge(ui, "AUTO", theme::STATUS_OK);
                    }
                });
            });

            ui.add_space(4.0);
            ui.horizontal_wrapped(|ui| {
                if ui
                    .selectable_label(snap.conf_override_active == 0, "AUTO")
                    .clicked()
                {
                    self.send_command(GsrAiStudioCommand::new(
                        GSR_AI_CMD_SET_CONF_OVERRIDE,
                        0,
                        snap.bot_id,
                        -1.0,
                    ));
                }
                for pct in [0.0f32, 25.0, 50.0, 75.0, 100.0] {
                    if ui.small_button(format!("{pct:.0}%")).clicked() {
                        self.ui_conf_slider = pct;
                        self.send_command(GsrAiStudioCommand::new(
                            GSR_AI_CMD_SET_CONF_OVERRIDE,
                            1,
                            snap.bot_id,
                            pct / 100.0,
                        ));
                    }
                }
                let slider_resp = ui.add(
                    egui::Slider::new(&mut self.ui_conf_slider, 0.0..=100.0)
                        .suffix("%")
                        .fixed_decimals(0),
                );
                if slider_resp.changed() {
                    self.send_command(GsrAiStudioCommand::new(
                        GSR_AI_CMD_SET_CONF_OVERRIDE,
                        1,
                        snap.bot_id,
                        self.ui_conf_slider / 100.0,
                    ));
                }
            });

            ui.add_space(4.0);
            for (lbl, val) in [
                ("Vitals", snap.conf_vitals),
                ("Weapon", snap.conf_weapon),
                ("Backup", snap.conf_allies),
                ("Terrain", snap.conf_terrain),
                ("Momentum", snap.conf_momentum),
            ] {
                ui.horizontal(|ui| {
                    ui.label(RichText::new(format!("{lbl:<8}")).size(11.5).monospace());
                    ui.add(
                        egui::ProgressBar::new(val.clamp(0.0, 1.0))
                            .desired_width(ui.available_width() - 8.0)
                            .text(format!("{:.0}%", val * 100.0)),
                    );
                });
            }

            ui.add_space(4.0);
            self.render_sparkline(ui);
        });

        ui.add_space(6.0);

        // IAUS Utility AI Brain & Perception Card
        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.label(
                RichText::new("IAUS UTILITY AI & PERCEPTION")
                    .strong()
                    .color(theme::AMBER),
            );
            ui.add_space(4.0);

            let util_n = (snap.utility_count as usize).min(snap.utility_bars.len());
            if util_n == 0 {
                ui.label(RichText::new("No active utility actions.").color(theme::TEXT_MUTED));
            } else {
                for ub in snap.utility_bars.iter().take(util_n) {
                    let lbl = ffi::fixed_buf_to_string(&ub.label);
                    let fill = if ub.active != 0 {
                        theme::AMBER
                    } else {
                        Color32::from_rgb(0x36, 0x5A, 0x7D)
                    };
                    ui.add(
                        egui::ProgressBar::new(ub.score.clamp(0.0, 1.0))
                            .fill(fill)
                            .text(format!(
                                "{}{} ({:.2})",
                                if ub.active != 0 { "★ " } else { "" },
                                lbl,
                                ub.score
                            )),
                    );
                }
            }

            ui.separator();
            let threat = ffi::fixed_buf_to_string(&snap.threat_summary);
            let hearing = ffi::fixed_buf_to_string(&snap.hearing_summary);
            let coalition = ffi::fixed_buf_to_string(&snap.coalition_summary);

            ui.horizontal(|ui| {
                let vis_col = if snap.enemy_visible != 0 {
                    theme::STATUS_ERR
                } else {
                    theme::TEXT_MUTED
                };
                theme::status_badge(
                    ui,
                    if snap.enemy_visible != 0 {
                        "LOS CONTACT"
                    } else {
                        "NO LOS"
                    },
                    vis_col,
                );
                ui.label(
                    RichText::new(format!("Awareness: {:.0}%", snap.awareness_pct))
                        .size(12.0)
                        .color(theme::TEXT_SECONDARY),
                );
            });
            ui.label(RichText::new(threat).size(12.0).color(theme::TEXT_PRIMARY));
            ui.label(
                RichText::new(hearing)
                    .size(12.0)
                    .color(theme::TEXT_SECONDARY),
            );
            ui.label(
                RichText::new(coalition)
                    .size(12.0)
                    .color(theme::TEXT_SECONDARY),
            );

            ui.add_space(2.0);
            ui.label(
                RichText::new(format!(
                    "Nav Node #{}  |  Path {}/{}  |  Exp {:.2}  |  Danger {:.2}",
                    snap.nav_node_id,
                    snap.path_wp_idx,
                    snap.path_wp_count,
                    snap.local_exposure,
                    snap.local_danger
                ))
                .size(11.5)
                .color(theme::TEXT_MUTED),
            );
            ui.horizontal(|ui| {
                if snap.near_cover != 0 {
                    theme::status_badge(ui, "NEAR COVER", theme::STATUS_OK);
                }
                if snap.crouch_ceiling != 0 {
                    theme::status_badge(
                        ui,
                        "HULL-3 DUCT CEILING",
                        Color32::from_rgb(0x4E, 0xD4, 0xFF),
                    );
                }
            });
        });
    }

    fn render_sparkline(&self, ui: &mut egui::Ui) {
        let desired = vec2(ui.available_width(), 54.0);
        let (rect, _) = ui.allocate_exact_size(desired, Sense::hover());
        let painter = ui.painter_at(rect);

        painter.rect_filled(rect, 4.0, Color32::from_rgb(0x10, 0x13, 0x18));
        painter.rect_stroke(rect, 4.0, Stroke::new(1.0_f32, theme::BORDER_SUBTLE));

        let mid_y = rect.center().y;
        painter.line_segment(
            [pos2(rect.left() + 2.0, mid_y), pos2(rect.right() - 2.0, mid_y)],
            Stroke::new(0.5_f32, theme::BORDER_SUBTLE),
        );

        let draw_series = |series: &VecDeque<f32>, color: Color32| {
            if series.len() < 2 {
                return;
            }
            let denom = (MAX_HISTORY_SAMPLES.saturating_sub(1)).max(1) as f32;
            let pts: Vec<Pos2> = series
                .iter()
                .enumerate()
                .map(|(i, &v)| {
                    let tx = i as f32 / denom;
                    let x = rect.left() + 4.0 + tx * (rect.width() - 8.0);
                    let y = rect.bottom() - 4.0 - v.clamp(0.0, 1.0) * (rect.height() - 8.0);
                    pos2(x, y)
                })
                .collect();
            painter.add(egui::Shape::line(pts, Stroke::new(1.5_f32, color)));
        };

        draw_series(&self.speed_history, Color32::from_rgb(0x4E, 0xD4, 0xFF));
        draw_series(&self.conf_history, theme::AMBER);

        painter.text(
            pos2(rect.left() + 6.0, rect.top() + 4.0),
            Align2::LEFT_TOP,
            "Confidence (amber) / Speed (cyan)",
            FontId::proportional(10.5),
            theme::TEXT_MUTED,
        );
    }

    fn render_tactical_radar(&mut self, ui: &mut egui::Ui) {
        let snap = self.snapshot;

        theme::card_frame(false).show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.horizontal(|ui| {
                ui.label(
                    RichText::new("2D TACTICAL RADAR")
                        .strong()
                        .color(theme::AMBER),
                );
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    let r_resp = ui.add(
                        egui::Slider::new(&mut self.ui_radar_range, 256.0..=4096.0)
                            .suffix("u")
                            .fixed_decimals(0),
                    );
                    if r_resp.changed() {
                        self.send_command(GsrAiStudioCommand::new(
                            GSR_AI_CMD_SET_RADAR_RANGE,
                            0,
                            0,
                            self.ui_radar_range,
                        ));
                    }
                });
            });
            ui.add_space(4.0);

            let side = ui.available_width().clamp(200.0, 390.0);
            let (resp, painter) = ui.allocate_painter(vec2(side, side), Sense::click());
            let rect: Rect = resp.rect;
            let center = rect.center();
            let half = side * 0.47;

            if resp.hovered() {
                let scroll_y = ui.input(|i| i.raw_scroll_delta.y);
                if scroll_y.abs() > 0.5 {
                    let factor = if scroll_y > 0.0 { 0.88 } else { 1.14 };
                    self.ui_radar_range = (self.ui_radar_range * factor).clamp(256.0, 4096.0);
                    self.send_command(GsrAiStudioCommand::new(
                        GSR_AI_CMD_SET_RADAR_RANGE,
                        0,
                        0,
                        self.ui_radar_range,
                    ));
                }
            }

            painter.rect_filled(rect, 6.0, Color32::from_rgb(0x0D, 0x11, 0x16));
            painter.rect_stroke(rect, 6.0, Stroke::new(1.0_f32, theme::BORDER_SUBTLE));

            for ring in [0.33f32, 0.66, 1.0] {
                painter.circle_stroke(
                    center,
                    half * ring,
                    Stroke::new(0.75_f32, Color32::from_rgb(0x20, 0x28, 0x33)),
                );
            }
            painter.line_segment(
                [
                    pos2(center.x - half, center.y),
                    pos2(center.x + half, center.y),
                ],
                Stroke::new(0.75_f32, Color32::from_rgb(0x1E, 0x25, 0x2F)),
            );
            painter.line_segment(
                [
                    pos2(center.x, center.y - half),
                    pos2(center.x, center.y + half),
                ],
                Stroke::new(0.75_f32, Color32::from_rgb(0x1E, 0x25, 0x2F)),
            );

            let map_pt = |nx: f32, ny: f32| -> Pos2 {
                pos2(
                    center.x + nx.clamp(-1.0, 1.0) * half,
                    center.y - ny.clamp(-1.0, 1.0) * half,
                )
            };

            // Draw NavGraph & active A* path edges
            let edge_n = (snap.radar_edge_count as usize).min(snap.radar_edges.len());
            for e in snap.radar_edges.iter().take(edge_n) {
                let (col, width) = match e.kind {
                    1 => (Color32::from_rgb(0x38, 0xBD, 0xF8), 1.3_f32),
                    2 => (Color32::from_rgb(0xE0, 0x52, 0x52), 1.3_f32),
                    3 => (theme::AMBER, 2.3_f32),
                    _ => (Color32::from_rgb(0x32, 0x3C, 0x4A), 1.0_f32),
                };
                painter.line_segment([map_pt(e.ax, e.ay), map_pt(e.bx, e.by)], Stroke::new(width, col));
            }

            // Draw blips & click-to-select bot
            let blip_n = (snap.radar_blip_count as usize).min(snap.radar_blips.len());
            let mut clicked_bot_slot: Option<i32> = None;
            let click_pos = if resp.clicked() {
                resp.interact_pointer_pos()
            } else {
                None
            };
            let mut best_click_dist = 16.0f32;

            for bl in snap.radar_blips.iter().take(blip_n) {
                let p = map_pt(bl.x, bl.y);
                match bl.kind {
                    0 => {
                        // Selected bot + forward heading / FOV rays
                        let dir = vec2(bl.yaw_rad.cos(), -bl.yaw_rad.sin());
                        let left_a = bl.yaw_rad + 0.78;
                        let right_a = bl.yaw_rad - 0.78;
                        painter.line_segment(
                            [p, p + vec2(left_a.cos(), -left_a.sin()) * 28.0],
                            Stroke::new(1.0_f32, Color32::from_rgba_unmultiplied(0xF0, 0x9C, 0x24, 110)),
                        );
                        painter.line_segment(
                            [p, p + vec2(right_a.cos(), -right_a.sin()) * 28.0],
                            Stroke::new(1.0_f32, Color32::from_rgba_unmultiplied(0xF0, 0x9C, 0x24, 110)),
                        );
                        painter.line_segment([p, p + dir * 16.0], Stroke::new(2.0_f32, theme::AMBER));
                        painter.circle_filled(p, 5.5, theme::AMBER);
                    }
                    1 => {
                        let col = Color32::from_rgb(0x4E, 0xB8, 0xFF);
                        let dir = vec2(bl.yaw_rad.cos(), -bl.yaw_rad.sin());
                        painter.line_segment([p, p + dir * 11.0], Stroke::new(1.5_f32, col));
                        painter.circle_filled(p, 4.5, col);
                    }
                    2 => {
                        let col = Color32::from_rgb(0xF2, 0x5C, 0x5C);
                        let dir = vec2(bl.yaw_rad.cos(), -bl.yaw_rad.sin());
                        painter.line_segment([p, p + dir * 11.0], Stroke::new(1.5_f32, col));
                        painter.circle_filled(p, 4.5, col);
                    }
                    3 => {
                        painter.rect_filled(
                            Rect::from_center_size(p, vec2(5.0, 5.0)),
                            1.0,
                            Color32::from_rgb(0x38, 0xBD, 0xF8),
                        );
                    }
                    4 => {
                        painter.rect_filled(
                            Rect::from_center_size(p, vec2(5.0, 5.0)),
                            1.0,
                            theme::STATUS_OK,
                        );
                    }
                    5 => {
                        painter.circle_stroke(p, 7.0, Stroke::new(1.6_f32, theme::STATUS_WARN));
                        painter.circle_filled(p, 2.5, theme::STATUS_WARN);
                    }
                    6 => {
                        painter.circle_filled(p, 5.0, Color32::WHITE);
                    }
                    _ => {}
                }

                if bl.bot_slot >= 0 {
                    if let Some(cp) = click_pos {
                        let d = cp.distance(p);
                        if d < best_click_dist {
                            best_click_dist = d;
                            clicked_bot_slot = Some(bl.bot_slot);
                        }
                    }
                }
            }

            if let Some(slot) = clicked_bot_slot {
                self.send_command(GsrAiStudioCommand::new(
                    GSR_AI_CMD_SELECT_BOT_SLOT,
                    0,
                    slot,
                    0.0,
                ));
            }

            ui.add_space(4.0);
            ui.label(
                RichText::new(
                    "Legend: Amber=Selected & A* Path • Red=Rival/Enemy • Blue=Ally/Vent • White=Player • Click bot blip to inspect",
                )
                .size(11.0)
                .color(theme::TEXT_MUTED),
            );
        });
    }
}
