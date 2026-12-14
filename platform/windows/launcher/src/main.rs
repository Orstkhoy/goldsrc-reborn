#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod ffi;
mod profile;
mod server_browser;
mod steam_discovery;
mod theme;
mod ui;

use ui::LauncherApp;

fn main() -> eframe::Result<()> {
    let native_options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_inner_size([1120.0, 740.0])
            .with_min_inner_size([880.0, 580.0])
            .with_title("GoldSrc Reborn Launcher"),
        ..Default::default()
    };

    eframe::run_native(
        "GoldSrc Reborn Launcher",
        native_options,
        Box::new(|cc| Ok(Box::new(LauncherApp::new(cc)))),
    )
}
