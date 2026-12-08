//! The Tauri window (Windows and macOS builds). It only wires `app::AppCore` to a native window, a tray icon and the
//! single-instance guard; the logic and the argument checks are in `app.rs` and tested there.
//!
//! The page (`../frontend`) is bundled into the program and is the only thing the window loads. It reaches the program
//! through the commands below and nothing else: the command list is fixed in `build.rs` and granted in
//! `capabilities/main.json`; there is no shell, fs, http, dialog or notification plugin.

use std::sync::Arc;
use std::time::Duration;

use serde_json::Value;
use tauri::image::Image;
use tauri::menu::{MenuBuilder, MenuItem, MenuItemBuilder};
use tauri::tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent};
use tauri::{AppHandle, Emitter, Manager, RunEvent, State, WebviewWindow, Wry, WindowEvent};

use crate::app::{AppCore, CloseAction, HintChoice};
use crate::cli::Opts;
use crate::i18n::tr;
use crate::settings::Config;

type Core<'a> = State<'a, Arc<AppCore>>;

// Sync commands with `async` run on the thread pool, not on the window thread: `get_sessions` is a blocking HTTP call.

#[tauri::command(async)]
fn get_log(core: Core, since: u64, cats: String) -> Value {
    core.log(since, &cats)
}

#[tauri::command(async)]
fn clear_log(core: Core) {
    core.clear_log();
}

#[tauri::command(async)]
fn export_log(core: Core, cats: String) -> Result<String, String> {
    core.export_log(&cats)
}

#[tauri::command(async)]
fn get_settings(core: Core) -> Value {
    core.settings()
}

#[tauri::command(async)]
fn get_sessions(core: Core, remote: Option<bool>) -> Result<Value, String> {
    core.sessions(remote)
}

#[tauri::command(async)]
fn save_settings(core: Core, config: Config) -> Result<Value, String> {
    let restarted = core.save_settings(config)?;
    Ok(serde_json::json!({"ok": true, "restarted": restarted}))
}

/// The header switches. The tray menu and the window title follow the language at once.
#[tauri::command(async)]
fn set_prefs(app: AppHandle, core: Core, theme: String, lang: String) -> Result<(), String> {
    core.set_prefs(&theme, &lang)?;
    retitle(&app);
    Ok(())
}

/// A pack file the window read (base64): its name, colours and preview, checked by the program.
#[tauri::command(async)]
fn theme_inspect(core: Core, data: String) -> Result<Value, String> {
    core.theme_inspect(&data)
}

#[tauri::command(async)]
fn theme_install(core: Core, data: String, slot: u8) -> Result<(), String> {
    core.theme_install(&data, slot)
}

#[tauri::command(async)]
fn theme_use(core: Core, n: u8) -> Result<(), String> {
    core.theme_use(n)
}

#[tauri::command(async)]
fn theme_delete(core: Core, n: u8) -> Result<(), String> {
    core.theme_delete(n)
}

#[tauri::command(async)]
fn theme_cancel(core: Core) {
    core.theme_cancel();
}

#[tauri::command(async)]
fn wifi_scan(core: Core) -> Result<(), String> {
    core.wifi_scan()
}

/// The password arrives here as a plain argument of this one call and goes straight to the serial port.
#[tauri::command(async)]
fn wifi_join(core: Core, ssid: String, password: String) -> Result<(), String> {
    core.wifi_join(ssid, password)
}

#[tauri::command(async)]
fn wifi_delete(core: Core, n: u8) -> Result<(), String> {
    core.wifi_delete(n)
}

#[tauri::command(async)]
fn wifi_forget(core: Core) -> Result<(), String> {
    core.wifi_forget()
}

#[tauri::command(async)]
fn wifi_off(core: Core) -> Result<(), String> {
    core.wifi_off()
}

#[tauri::command(async)]
fn reconnect(core: Core) {
    core.reconnect();
}

/// The answer to the one-time "closing shrinks to the tray" question.
#[tauri::command(async)]
fn answer_close_hint(core: Core, window: WebviewWindow, choice: HintChoice) {
    match core.answer_hint(choice) {
        CloseAction::Quit => quit(window.app_handle()),
        _ => {
            let _ = window.hide();
        }
    }
}

/// The tray menu entries, kept so a language change can rewrite their text.
struct TrayItems(MenuItem<Wry>, MenuItem<Wry>, MenuItem<Wry>);

fn retitle(app: &AppHandle) {
    if let Some(w) = app.get_webview_window("main") {
        let _ = w.set_title(&format!("{} {}", tr("app.title", &[]), env!("CARGO_PKG_VERSION")));
    }
    if let Some(t) = app.try_state::<TrayItems>() {
        let _ = t.0.set_text(tr("tray.show", &[]));
        let _ = t.1.set_text(tr("tray.reconnect", &[]));
        let _ = t.2.set_text(tr("tray.exit", &[]));
    }
}

fn show_main(app: &AppHandle) {
    if let Some(w) = app.get_webview_window("main") {
        let _ = w.show();
        let _ = w.unminimize();
        let _ = w.set_focus();
    }
}

/// Release the serial port, then leave. Off the window thread: stopping waits for the link threads.
fn quit(app: &AppHandle) {
    let app = app.clone();
    std::thread::spawn(move || {
        app.state::<Arc<AppCore>>().shutdown();
        app.exit(0);
    });
}

fn build_tray(app: &tauri::App, core: &Arc<AppCore>) -> tauri::Result<()> {
    let show = MenuItemBuilder::with_id("show", tr("tray.show", &[])).build(app)?;
    let reconnect = MenuItemBuilder::with_id("reconnect", tr("tray.reconnect", &[])).build(app)?;
    let exit = MenuItemBuilder::with_id("exit", tr("tray.exit", &[])).build(app)?;
    app.manage(TrayItems(show.clone(), reconnect.clone(), exit.clone()));
    let menu = MenuBuilder::new(app).items(&[&show, &reconnect, &exit]).build()?;
    // The small (simplified) icon: the tray shows 16 to 32 px.
    let icon = Image::from_bytes(include_bytes!("../icons/32x32.png"))?;
    TrayIconBuilder::with_id("main")
        .icon(icon)
        .tooltip(core.tray_tooltip())
        .menu(&menu)
        .show_menu_on_left_click(false)
        .on_menu_event(|app, ev| match ev.id().as_ref() {
            "show" => show_main(app),
            "reconnect" => app.state::<Arc<AppCore>>().reconnect(),
            "exit" => quit(app),
            _ => {}
        })
        .on_tray_icon_event(|tray, ev| {
            if let TrayIconEvent::Click { button: MouseButton::Left, button_state: MouseButtonState::Up, .. } = ev {
                show_main(tray.app_handle());
            }
        })
        .build(app)?;
    // The tooltip shows the connection state: refresh it when it changes.
    let (handle, core) = (app.handle().clone(), core.clone());
    std::thread::Builder::new()
        .name("aq-tray".into())
        .spawn(move || {
            let mut shown = String::new();
            loop {
                std::thread::sleep(Duration::from_secs(2));
                let t = core.tray_tooltip();
                if t != shown {
                    if let Some(tray) = handle.tray_by_id("main") {
                        let _ = tray.set_tooltip(Some(t.as_str()));
                    }
                    shown = t;
                }
            }
        })
        .map_err(|e| tauri::Error::Anyhow(e.into()))?;
    Ok(())
}

/// Open the window. Returns the process exit code.
pub fn run(o: Opts) -> i32 {
    let built = tauri::Builder::default()
        // Must be the first plugin: a second start asks the first to show its window and exits before anything else runs.
        .plugin(tauri_plugin_single_instance::init(|app, _args, _cwd| show_main(app)))
        .invoke_handler(tauri::generate_handler![get_log, clear_log, export_log, get_settings, get_sessions, save_settings, set_prefs, reconnect, answer_close_hint, theme_inspect, theme_install, theme_use, theme_delete, theme_cancel, wifi_scan, wifi_join, wifi_delete, wifi_forget, wifi_off])
        .setup(move |app| {
            let (core, rx) = crate::entry::bootstrap(&o, true)?;
            core.start_engine(rx);
            app.manage(core.clone());
            // The title carries the version, read from Cargo.toml (the one place the version is written).
            build_tray(app, &core)?;
            retitle(app.handle());
            Ok(())
        })
        .on_window_event(|window, ev| {
            if let WindowEvent::CloseRequested { api, .. } = ev {
                match window.state::<Arc<AppCore>>().close_action() {
                    CloseAction::Hide => {
                        api.prevent_close();
                        let _ = window.hide();
                    }
                    CloseAction::Ask => {
                        api.prevent_close();
                        let _ = window.emit("close-hint", ());
                    }
                    CloseAction::Quit => {} // the window closes, the app exits, `RunEvent::Exit` stops the engine
                }
            }
        })
        .build(tauri::generate_context!());
    match built {
        Ok(app) => {
            app.run(|app, ev| {
                if let RunEvent::Exit = ev {
                    if let Some(core) = app.try_state::<Arc<AppCore>>() {
                        core.shutdown();
                    }
                }
            });
            0
        }
        Err(e) => {
            eprintln!("错误：{e}");
            1
        }
    }
}
