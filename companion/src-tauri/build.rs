/// The commands the page may call (`gui.rs`). Anything not listed here cannot be called, whatever the page does.
/// `capabilities/main.json` grants exactly these to the `main` window.
const COMMANDS: &[&str] = &["get_log", "clear_log", "export_log", "get_settings", "get_sessions", "save_settings", "set_prefs", "reconnect", "answer_close_hint", "theme_inspect", "theme_install", "theme_use", "theme_delete", "theme_cancel", "wifi_scan", "wifi_join", "wifi_delete", "wifi_forget", "wifi_off"];

fn main() {
    // Cargo runs this script on the build host, so `cfg!(target_os)` would describe the host.
    // Check the build target instead; that also covers cross compiling to Windows on Linux.
    // The desktop app builds for Windows and macOS; Linux builds only the pure core.
    if matches!(std::env::var("CARGO_CFG_TARGET_OS").as_deref(), Ok("windows") | Ok("macos")) {
        let attrs = tauri_build::Attributes::new().app_manifest(tauri_build::AppManifest::new().commands(COMMANDS));
        tauri_build::try_build(attrs).expect("tauri build script");
    }
}
