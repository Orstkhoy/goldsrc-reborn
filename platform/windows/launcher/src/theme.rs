use egui::{Color32, Frame, Margin, RichText, Rounding, Stroke, Visuals};

pub const BG_SLATE: Color32 = Color32::from_rgb(0x12, 0x14, 0x17);
pub const CARD_BG: Color32 = Color32::from_rgb(0x1B, 0x1F, 0x26);
pub const CARD_BG_HOVER: Color32 = Color32::from_rgb(0x23, 0x28, 0x31);
pub const BORDER_SUBTLE: Color32 = Color32::from_rgb(0x2D, 0x33, 0x3F);
pub const AMBER: Color32 = Color32::from_rgb(0xF0, 0x9C, 0x24);
pub const AMBER_DARK: Color32 = Color32::from_rgb(0xB8, 0x72, 0x12);
pub const TEXT_PRIMARY: Color32 = Color32::from_rgb(0xEC, 0xEF, 0xF4);
pub const TEXT_SECONDARY: Color32 = Color32::from_rgb(0xC8, 0xCF, 0xDC);
pub const TEXT_MUTED: Color32 = Color32::from_rgb(0x96, 0xA0, 0xB0);
pub const STATUS_OK: Color32 = Color32::from_rgb(0x4C, 0xAF, 0x70);
pub const STATUS_WARN: Color32 = Color32::from_rgb(0xF0, 0x9C, 0x24);
pub const STATUS_ERR: Color32 = Color32::from_rgb(0xE0, 0x5A, 0x5A);

pub fn apply_theme(ctx: &egui::Context) {
    let mut visuals = Visuals::dark();

    visuals.panel_fill = BG_SLATE;
    visuals.window_fill = CARD_BG;
    visuals.extreme_bg_color = Color32::from_rgb(0x0C, 0x0E, 0x11);
    visuals.faint_bg_color = Color32::from_rgb(0x17, 0x1A, 0x20);
    visuals.window_rounding = Rounding::same(6.0);
    visuals.window_stroke = Stroke::new(1.0_f32, BORDER_SUBTLE);

    visuals.selection.bg_fill = Color32::from_rgba_premultiplied(0xF0, 0x9C, 0x24, 0x44);
    visuals.selection.stroke = Stroke::new(1.0_f32, AMBER);

    visuals.widgets.noninteractive.bg_fill = CARD_BG;
    visuals.widgets.noninteractive.weak_bg_fill = CARD_BG;
    visuals.widgets.noninteractive.bg_stroke = Stroke::new(1.0_f32, BORDER_SUBTLE);
    visuals.widgets.noninteractive.fg_stroke = Stroke::new(1.0_f32, TEXT_PRIMARY);
    visuals.widgets.noninteractive.rounding = Rounding::same(4.0);

    visuals.widgets.inactive.bg_fill = Color32::from_rgb(0x22, 0x27, 0x30);
    visuals.widgets.inactive.weak_bg_fill = Color32::from_rgb(0x22, 0x27, 0x30);
    visuals.widgets.inactive.bg_stroke = Stroke::new(1.0_f32, BORDER_SUBTLE);
    visuals.widgets.inactive.fg_stroke = Stroke::new(1.0_f32, TEXT_PRIMARY);
    visuals.widgets.inactive.rounding = Rounding::same(4.0);

    visuals.widgets.hovered.bg_fill = CARD_BG_HOVER;
    visuals.widgets.hovered.weak_bg_fill = CARD_BG_HOVER;
    visuals.widgets.hovered.bg_stroke = Stroke::new(1.0_f32, AMBER);
    visuals.widgets.hovered.fg_stroke = Stroke::new(1.5_f32, TEXT_PRIMARY);
    visuals.widgets.hovered.rounding = Rounding::same(4.0);

    visuals.widgets.active.bg_fill = AMBER_DARK;
    visuals.widgets.active.weak_bg_fill = AMBER_DARK;
    visuals.widgets.active.bg_stroke = Stroke::new(1.0_f32, AMBER);
    visuals.widgets.active.fg_stroke = Stroke::new(1.5_f32, TEXT_PRIMARY);
    visuals.widgets.active.rounding = Rounding::same(4.0);

    ctx.set_visuals(visuals);

    ctx.style_mut(|style| {
        style.spacing.item_spacing = egui::vec2(8.0, 8.0);
        style.spacing.button_padding = egui::vec2(12.0, 6.0);
    });
}

pub fn card_frame(selected: bool) -> Frame {
    Frame::none()
        .fill(if selected { CARD_BG_HOVER } else { CARD_BG })
        .stroke(Stroke::new(
            if selected { 1.5_f32 } else { 1.0_f32 },
            if selected { AMBER } else { BORDER_SUBTLE },
        ))
        .rounding(Rounding::same(6.0))
        .inner_margin(Margin::same(12.0))
}

pub fn status_badge(ui: &mut egui::Ui, label: &str, color: Color32) -> egui::Response {
    let fill = Color32::from_rgba_premultiplied(color.r() / 5, color.g() / 5, color.b() / 5, 220);
    Frame::none()
        .fill(fill)
        .stroke(Stroke::new(1.0_f32, color))
        .rounding(Rounding::same(4.0))
        .inner_margin(Margin::symmetric(6.0, 2.0))
        .show(ui, |ui| {
            ui.label(RichText::new(label).size(11.0).strong().color(color));
        })
        .response
}

pub fn accent_button(ui: &mut egui::Ui, text: &str) -> egui::Response {
    let button = egui::Button::new(RichText::new(text).strong().color(Color32::BLACK))
        .fill(AMBER)
        .stroke(Stroke::new(1.0_f32, AMBER))
        .rounding(Rounding::same(4.0));
    ui.add(button)
}
