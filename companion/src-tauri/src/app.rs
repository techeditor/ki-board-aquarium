//! What the window can ask of the program: the same operations whether the page reaches them through a Tauri command
//! (`gui.rs`) or a test calls them directly. No GUI code here, so it builds and is tested on every host.
//!
//! The page is untrusted input: every argument is checked here (unknown serial port, more than 4 sessions, bad keys),
//! the log it reads is already redacted (see `log.rs`), and nothing here sends to Kiro Crew except the read-only calls
//! of `crew_api.rs`.

use std::path::PathBuf;
use std::sync::mpsc::{Receiver, Sender};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;

use serde::Deserialize;
use serde_json::{json, Value};

use crate::crew_api::{CrewApiClient, CrewSlot};
use crate::i18n::{self, tr, Lang};
use crate::link::{CmdQueue, CrewConn, LinkCmd, LinkParams, SharedStatus, Status};
use crate::theme;
use crate::log::{Cat, CatSet, LogHub};
use crate::protocol::sanitize;
use crate::settings::{self, Config};
use crate::transport::{self, SerialTransport, Transport};
use crate::{start_with_status, Opener, Running};

/// What the engine thread is asked to do.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Cmd {
    /// Close the serial port and the Crew connection and open them again with the current settings.
    Restart,
    /// Stop everything (releases the serial port) and end the engine thread.
    Quit,
}

/// What closing the window does right now.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum CloseAction {
    /// Hide to the tray and keep forwarding.
    Hide,
    /// First time: ask once (the page shows the question).
    Ask,
    /// "Closing quits" is set.
    Quit,
}

/// The answer to the one-time question.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum HintChoice {
    /// Shrink to the tray from now on.
    Tray,
    /// Quit now and from now on when the window is closed.
    Exit,
}

pub struct AppCore {
    pub hub: LogHub,
    pub status: SharedStatus,
    pub client: CrewApiClient,
    cfg: Mutex<Config>,
    cfg_path: PathBuf,
    log_path: PathBuf,
    export_dir: PathBuf,
    cmd: Sender<Cmd>,
    /// The serial ports a setting may name (name, description).
    ports: fn() -> Vec<(String, String)>,
    baud: u32,
    engine: Mutex<Option<JoinHandle<()>>>,
    /// Theme requests for the link thread, and the flag that stops a running install.
    theme_cmds: CmdQueue,
    theme_cancel: Arc<std::sync::atomic::AtomicBool>,
    /// Preview pictures by pack id (data URLs; "" = none saved).
    previews: Mutex<std::collections::HashMap<String, String>>,
}

impl AppCore {
    #[allow(clippy::too_many_arguments)]
    pub fn new(
        hub: LogHub,
        client: CrewApiClient,
        cfg: Config,
        cfg_path: PathBuf,
        log_path: PathBuf,
        export_dir: PathBuf,
        ports: fn() -> Vec<(String, String)>,
        baud: u32,
    ) -> (Arc<AppCore>, Receiver<Cmd>) {
        let (cmd, rx) = std::sync::mpsc::channel();
        let core = AppCore {
            hub,
            status: Arc::new(Mutex::new(Status::default())),
            client,
            cfg: Mutex::new(cfg),
            cfg_path,
            log_path,
            export_dir,
            cmd,
            ports,
            baud,
            engine: Mutex::new(None),
            theme_cmds: Default::default(),
            theme_cancel: Default::default(),
            previews: Default::default(),
        };
        (Arc::new(core), rx)
    }

    pub fn config(&self) -> Config {
        self.cfg.lock().unwrap().clone()
    }

    /// Open the serial port and the Crew connection with the current settings.
    fn launch(&self) -> Running {
        let cfg = self.config();
        *self.status.lock().unwrap() = Status::default();
        self.client.reset_identity_log(); // a (re)connect records the identity result once again
        let baud = self.baud;
        let port = (cfg.serial != "auto").then(|| cfg.serial.clone());
        let opener: Opener = Box::new(move || {
            let name = match &port {
                Some(p) => p.clone(),
                None => transport::find_board(baud).map_err(|e| std::io::Error::new(std::io::ErrorKind::NotFound, e))?,
            };
            Ok(Box::new(SerialTransport::open(&name, baud)?) as Box<dyn Transport>)
        });
        start_with_status(self.client.clone(), self.hub.clone(), LinkParams { slots: cfg.slots, prefix: cfg.instance_prefix, remote: cfg.include_remote, hot: Default::default(), timing: Default::default(), cmds: self.theme_cmds.clone(), cancel: self.theme_cancel.clone(), fast_bauds: None, theme_timing: None }, opener, self.status.clone())
    }

    /// Start the engine thread: it owns the running link and restarts it on `Cmd::Restart`.
    pub fn start_engine(self: &Arc<Self>, rx: Receiver<Cmd>) {
        let core = self.clone();
        let h = std::thread::Builder::new()
            .name("aq-engine".into())
            .spawn(move || {
                let mut running = core.launch();
                while let Ok(c) = rx.recv() {
                    // Several restarts in a row (settings saved twice) are one restart.
                    let mut quit = c == Cmd::Quit;
                    while let Ok(next) = rx.try_recv() {
                        quit |= next == Cmd::Quit;
                    }
                    running.stop(); // releases the serial port
                    if quit {
                        return;
                    }
                    running = core.launch();
                }
                running.stop();
            })
            .expect("spawn engine thread");
        *self.engine.lock().unwrap() = Some(h);
    }

    /// Stop the engine and wait until the serial port is released, for at most 3 s: a thread that does not stop (a slow
    /// gateway request, a serial driver that does not return) must not keep the process, and with it the port, alive. The
    /// process exits right after this, and the system closes the port then.
    pub fn shutdown(&self) {
        let _ = self.cmd.send(Cmd::Quit);
        if let Some(h) = self.engine.lock().unwrap().take() {
            let (tx, rx) = std::sync::mpsc::channel();
            std::thread::spawn(move || {
                let _ = h.join();
                let _ = tx.send(());
            });
            if rx.recv_timeout(std::time::Duration::from_secs(3)).is_err() {
                self.hub.log(Cat::App, "shutdown: the link did not stop within 3 s, leaving anyway");
            }
        }
    }

    // ---- what the page may ask

    pub fn log(&self, since: u64, cats: &str) -> Value {
        let entries = self.hub.snapshot(since, CatSet::parse(cats), 500);
        let last = entries.last().map(|e| e.id).unwrap_or(since);
        let st = self.status.lock().unwrap().clone();
        json!({
            "entries": entries.iter().map(|e| json!({"id": e.id, "ts": e.ts, "cat": e.cat.name(), "text": e.text})).collect::<Vec<_>>(),
            "last_id": last,
            "status": {
                "version": env!("CARGO_PKG_VERSION"), "gateway_version": st.gateway_version,
                "remotes": st.remotes.iter().map(|r| json!({"name": r.name, "online": r.offline.is_empty(), "offline": r.offline, "version": r.version})).collect::<Vec<_>>(),
                "remote_enabled": st.remote_enabled, "remote_note": st.remote_note,
                "serial": st.serial, "serial_error": st.serial_error, "board_linked": st.board_linked, "board_fw": st.board_fw, "board_crew_on": st.board_crew_on,
                "crew": crew_code(&st.crew), "crew_error": if let CrewConn::Error(e) = &st.crew { e.as_str() } else { "" }, "local_name": st.local_name,
                "slots": st.slots.iter().enumerate().map(|(i, (s, t, tool))| json!({"state": s.name(), "title": t, "tool": tool, "rgb": st.theme.colors.get(i).cloned().unwrap_or_default(), "instance": st.slot_inst.get(i).cloned().unwrap_or_default(), "offline": st.slot_offline.get(i).copied().unwrap_or(false), "missing": st.slot_missing.get(i).copied().unwrap_or(false), "mode": st.slot_mode.get(i).cloned().unwrap_or_default(), "secs": st.slot_since.get(i).map_or(0, |t| t.elapsed().as_secs())})).collect::<Vec<_>>(),
                "tx": st.tx, "rx": st.rx, "acks": st.acks,
                "theme": {"known": st.theme.known, "active": st.theme.active, "name_zh": st.theme.name_zh, "name_en": st.theme.name_en, "colors": st.theme.colors, "use_failed": st.theme.use_failed, "slots": st.theme.slots.iter().map(|s| self.slot_json(s)).collect::<Vec<_>>()},
                "wifi": wifi_json(&st.wifi, st.board_linked, &st.board_fw),
                "install": {"phase": st.install.phase, "step": st.install.step, "percent": st.install.percent, "kbps": st.install.kbps, "baud": st.install.baud, "slot": st.install.slot, "error": st.install.error, "note": st.install.note},
            },
        })
    }

    pub fn clear_log(&self) {
        self.hub.clear();
    }

    /// Write the (redacted) log to a file next to the config and return its path. The page cannot choose the path.
    pub fn export_log(&self, cats: &str) -> Result<String, String> {
        std::fs::create_dir_all(&self.export_dir).map_err(|e| format!("cannot create {}: {e}", self.export_dir.display()))?;
        let name = format!("aquarium-companion-{}.log", chrono::Local::now().format("%Y%m%d-%H%M%S"));
        let path = self.export_dir.join(name);
        std::fs::write(&path, self.hub.export(CatSet::parse(cats))).map_err(|e| format!("cannot write {}: {e}", path.display()))?;
        Ok(path.display().to_string())
    }

    pub fn settings(&self) -> Value {
        let ports: Vec<_> = (self.ports)().into_iter().map(|(n, d)| json!({"name": n, "desc": d})).collect();
        json!({"config": self.config(), "i18n": i18n::table(), "ports": ports, "config_path": self.cfg_path.display().to_string(), "log_path": self.log_path.display().to_string(), "version": env!("CARGO_PKG_VERSION")})
    }

    /// The sessions the settings page offers, grouped by instance: this machine first, then every remote instance the
    /// local gateway reports (with whether it can be read now). Remote sessions are read through the local gateway only.
    /// `remote`: what the settings form shows now for "include remote instances" (unsaved); `None` = the saved value.
    pub fn sessions(&self, remote: Option<bool>) -> Result<Value, String> {
        let remote = remote.unwrap_or_else(|| self.config().include_remote);
        let rows = |v: &[CrewSlot]| v.iter().map(|s| json!({"key": s.key, "title": sanitize(&s.title, 60), "running": s.running, "worker": s.is_worker()})).collect::<Vec<_>>();
        let local = self.client.list_slots()?;
        let local_name = self.client.local_name().0; // this machine's real name, never a fixed label
        let mut groups = vec![json!({"id": "", "name": local_name, "online": true, "error": "", "sessions": rows(&local)})];
        let mut remote_note = None;
        if remote {
            match self.client.read_remote_once() {
                Ok(snaps) => {
                    for s in snaps {
                        groups.push(match &s.slots {
                            Ok(v) => json!({"id": s.id, "name": s.name, "online": true, "error": "", "sessions": rows(v)}),
                            Err(e) => json!({"id": s.id, "name": s.name, "online": false, "error": sanitize(e, 80), "sessions": []}),
                        });
                    }
                }
                Err(e) => remote_note = Some(sanitize(&e, 80)),
            }
        }
        Ok(json!({"groups": groups, "remote_note": remote_note, "remote_enabled": remote, "local_name": local_name}))
    }

    /// Check, store and apply new settings. Returns whether the link restarts.
    pub fn save_settings(&self, mut new: Config) -> Result<bool, String> {
        let ports: Vec<String> = (self.ports)().into_iter().map(|(n, _)| n).collect();
        new.validate(&ports)?;
        let old = {
            let mut g = self.cfg.lock().unwrap();
            new.tray_hint_shown = g.tray_hint_shown; // set by the program only
            new.theme = g.theme.clone(); // changed by `set_prefs`, never by the settings form
            new.lang = g.lang.clone();
            std::mem::replace(&mut *g, new.clone())
        };
        if let Err(e) = settings::save(&self.cfg_path, &new) {
            self.hub.log(Cat::App, &format!("settings not saved: {e}"));
        }
        self.hub.set_board_raw(new.board_raw);
        if new.log_file != old.log_file {
            if new.log_file {
                if let Err(e) = self.hub.set_file(self.log_path.clone()) {
                    self.hub.log(Cat::App, &format!("log file: {e}"));
                }
            } else {
                self.hub.clear_file();
            }
        }
        let restart = new.serial != old.serial || new.slots != old.slots || new.instance_prefix != old.instance_prefix || new.include_remote != old.include_remote;
        if restart {
            self.hub.log(Cat::App, "settings changed: reconnecting");
            let _ = self.cmd.send(Cmd::Restart);
        }
        Ok(restart)
    }

    /// The header switches (colour theme, language): stored at once, no reconnect, and the program's own texts follow.
    pub fn set_prefs(&self, theme: &str, lang: &str) -> Result<(), String> {
        let new = {
            let mut c = self.cfg.lock().unwrap();
            let next = Config { theme: theme.to_string(), lang: lang.to_string(), ..c.clone() };
            next.validate_prefs()?;
            *c = next.clone();
            next
        };
        i18n::set_lang(Lang::parse(lang).unwrap_or(Lang::Zh));
        if let Err(e) = settings::save(&self.cfg_path, &new) {
            self.hub.log(Cat::App, &format!("settings not saved: {e}"));
        }
        Ok(())
    }

    // ---- themes

    /// The page sends a pack file as base64 text (it has no file access of its own). Check it as far as the program can.
    fn pack_from_page(b64: &str) -> Result<(Vec<u8>, theme::PackInfo), String> {
        if b64.len() > theme::MAX_PACK / 3 * 4 + 16 {
            return Err(tr("theme.err.big", &[]));
        }
        let bytes = theme::b64_decode(b64)?;
        let info = theme::parse(&bytes).map_err(|e| tr("theme.err.pack", &[&e]))?;
        Ok((bytes, info))
    }

    /// Name, author, size, slot colours and the preview picture of a pack file, for the page to show before installing.
    pub fn theme_inspect(&self, b64: &str) -> Result<Value, String> {
        let (_, i) = Self::pack_from_page(b64)?;
        Ok(json!({"name_zh": sanitize(&i.name_zh, 40), "name_en": sanitize(&i.name_en, 40), "author": sanitize(&i.author, 40), "license": sanitize(&i.license, 30),
                  "size": i.size, "colors": i.colors, "preview": format!("data:image/png;base64,{}", theme::b64_encode(&i.preview))}))
    }

    /// The preview pictures the program saved when it installed a pack, next to the config (one PNG per pack id). The board
    /// cannot report a picture, so a pack installed elsewhere shows none here.
    fn preview_dir(&self) -> PathBuf {
        self.cfg_path.parent().map(|p| p.join("theme-previews")).unwrap_or_else(|| PathBuf::from("theme-previews"))
    }

    fn save_preview(&self, id: &str, png: &[u8]) {
        let dir = self.preview_dir();
        let r = std::fs::create_dir_all(&dir).and_then(|_| std::fs::write(dir.join(format!("{id}.png")), png));
        if let Err(e) = r {
            self.hub.log(Cat::App, &format!("theme preview not saved: {e}"));
        }
        self.previews.lock().unwrap().insert(id.to_string(), format!("data:image/png;base64,{}", theme::b64_encode(png)));
    }

    /// The saved preview of pack `id` (8 hex digits, checked) as a data URL, "" when there is none.
    fn preview_of(&self, id: &str) -> String {
        if id.len() != 8 || !id.chars().all(|c| c.is_ascii_hexdigit()) {
            return String::new();
        }
        let mut m = self.previews.lock().unwrap();
        if let Some(v) = m.get(id) {
            return v.clone();
        }
        let v = std::fs::read(self.preview_dir().join(format!("{id}.png"))).map(|b| format!("data:image/png;base64,{}", theme::b64_encode(&b))).unwrap_or_default();
        m.insert(id.to_string(), v.clone());
        v
    }

    fn slot_json(&self, s: &crate::link::SlotInfo) -> Value {
        json!({"state": s.state, "name_zh": s.name_zh, "name_en": s.name_en, "author": s.author, "colors": s.colors, "id": s.id, "preview": self.preview_of(&s.id)})
    }

    /// Queue an install into slot 1 (A) or 2 (B) for the link thread. Refused while another one runs. The slot is always named
    /// by the caller: the program never picks one for the user.
    pub fn theme_install(&self, b64: &str, slot: u8) -> Result<(), String> {
        if !(1..=2).contains(&slot) {
            return Err(tr("theme.err.slot", &[]));
        }
        let (bytes, i) = Self::pack_from_page(b64)?;
        {
            let mut st = self.status.lock().unwrap();
            if st.install.phase == "running" {
                return Err(tr("theme.err.busy", &[]));
            }
            if !st.board_linked {
                return Err(tr("theme.err.nolink", &[]));
            }
            st.install = crate::link::InstallStatus { phase: "running".into(), step: "begin".into(), ..Default::default() };
        }
        self.hub.log(Cat::App, &format!("theme install requested: {} ({} bytes)", sanitize(&i.name_en, 40), i.size));
        self.save_preview(&format!("{:08X}", i.crc), &i.preview);
        self.theme_cmds.lock().unwrap().push_back(LinkCmd::Install(bytes, slot));
        Ok(())
    }

    /// Use theme 0 (built-in), 1 (slot A) or 2 (slot B). A slot that holds no good pack is refused here.
    pub fn theme_use(&self, n: u8) -> Result<(), String> {
        self.theme_ready(n, true)?;
        self.theme_cmds.lock().unwrap().push_back(LinkCmd::UseTheme(n));
        Ok(())
    }

    /// Empty slot 1 (A) or 2 (B). The one in use goes back to the built-in theme first (the board does it).
    pub fn theme_delete(&self, n: u8) -> Result<(), String> {
        if !(1..=2).contains(&n) {
            return Err(tr("theme.err.slot", &[]));
        }
        self.theme_ready(n, false)?;
        self.theme_cmds.lock().unwrap().push_back(LinkCmd::DeleteTheme(n));
        Ok(())
    }

    /// The board is linked, no install is running and (for `use`) the slot holds a good pack.
    fn theme_ready(&self, n: u8, using: bool) -> Result<(), String> {
        if n > 2 {
            return Err(tr("theme.err.slot", &[]));
        }
        let st = self.status.lock().unwrap();
        if !st.board_linked {
            return Err(tr("theme.err.nolink", &[]));
        }
        if st.install.phase == "running" {
            return Err(tr("theme.err.busy", &[]));
        }
        if using && n > 0 && st.theme.slots[n as usize - 1].state != "ok" {
            return Err(tr("theme.err.empty", &[]));
        }
        Ok(())
    }

    pub fn theme_cancel(&self) {
        self.theme_cancel.store(true, std::sync::atomic::Ordering::Release);
    }

    // ---- Wi-Fi (firmware 0.4.2)

    fn wifi_ready(&self) -> Result<(), String> {
        let st = self.status.lock().unwrap();
        if !st.board_linked {
            return Err(tr("wifi.err.nolink", &[]));
        }
        if !crate::wifi::fw_has_wifi(&st.board_fw) {
            return Err(tr("wifi.err.fw", &[]));
        }
        Ok(())
    }

    fn wifi_queue(&self, c: LinkCmd) {
        self.theme_cmds.lock().unwrap().push_back(c);
    }

    pub fn wifi_scan(&self) -> Result<(), String> {
        self.wifi_ready()?;
        if self.status.lock().unwrap().wifi.scan_phase == "running" {
            return Err(tr("wifi.err.busy", &[]));
        }
        self.status.lock().unwrap().wifi.scan_phase = "running";
        self.wifi_queue(LinkCmd::WifiScan);
        Ok(())
    }

    /// Join `ssid`. The password comes from the page for this one call: it is moved into the queue, written to the
    /// serial port by the link thread and wiped there. It is never stored, logged or put in the status.
    pub fn wifi_join(&self, ssid: String, mut password: String) -> Result<(), String> {
        let r = self.wifi_join_checked(&ssid, &password);
        if r.is_ok() {
            self.wifi_queue(LinkCmd::WifiJoin { ssid, pass: std::mem::take(&mut password) });
        }
        crate::wifi::wipe(&mut password);
        r
    }

    fn wifi_join_checked(&self, ssid: &str, password: &str) -> Result<(), String> {
        self.wifi_ready()?;
        crate::wifi::join_line(ssid, password).map(|mut l| crate::wifi::wipe(&mut l)).map_err(|w| tr(if w == "ssid" { "wifi.err.ssid" } else { "wifi.err.password" }, &[]))?;
        {
            let mut st = self.status.lock().unwrap();
            if st.wifi.join_phase == "running" {
                return Err(tr("wifi.err.busy", &[]));
            }
            st.wifi.join_phase = "running";
            st.wifi.join_ssid = sanitize(ssid, crate::wifi::SSID_MAX);
            st.wifi.join_reason = "";
        }
        Ok(())
    }

    /// Delete the saved network at `n` (0 based, the order of the list the board reported).
    pub fn wifi_delete(&self, n: u8) -> Result<(), String> {
        self.wifi_ready()?;
        if n as usize >= 8 {
            return Err(tr("wifi.err.args", &[]));
        }
        self.wifi_queue(LinkCmd::WifiDel(n));
        Ok(())
    }

    pub fn wifi_forget(&self) -> Result<(), String> {
        self.wifi_ready()?;
        self.wifi_queue(LinkCmd::WifiForget);
        Ok(())
    }

    pub fn wifi_off(&self) -> Result<(), String> {
        self.wifi_ready()?;
        self.wifi_queue(LinkCmd::WifiOff);
        Ok(())
    }

    pub fn reconnect(&self) {
        self.hub.log(Cat::App, "reconnect requested");
        let _ = self.cmd.send(Cmd::Restart);
    }

    // ---- window and tray

    pub fn close_action(&self) -> CloseAction {
        let c = self.cfg.lock().unwrap();
        match (c.close_to_tray, c.tray_hint_shown) {
            (false, _) => CloseAction::Quit,
            (true, false) => CloseAction::Ask,
            (true, true) => CloseAction::Hide,
        }
    }

    /// The answer to the one-time question. Returns what to do with the window.
    pub fn answer_hint(&self, choice: HintChoice) -> CloseAction {
        let new = {
            let mut c = self.cfg.lock().unwrap();
            c.tray_hint_shown = true;
            c.close_to_tray = choice == HintChoice::Tray;
            c.clone()
        };
        if let Err(e) = settings::save(&self.cfg_path, &new) {
            self.hub.log(Cat::App, &format!("settings not saved: {e}"));
        }
        if new.close_to_tray {
            CloseAction::Hide
        } else {
            CloseAction::Quit
        }
    }

    /// The tray icon's tooltip: the connection state in one short text (Windows cuts tooltips at 127 characters).
    pub fn tray_tooltip(&self) -> String {
        let st = self.status.lock().unwrap();
        let board = tr(if st.board_linked { "tray.board_on" } else { "tray.board_off" }, &[]);
        let crew = tr(
            match &st.crew {
                CrewConn::Connected => "tray.crew_on",
                CrewConn::Connecting => "tray.crew_connecting",
                CrewConn::Error(_) => "tray.crew_off",
            },
            &[],
        );
        let port = if st.serial.is_empty() { tr("tray.no_port", &[]) } else { st.serial.clone() };
        let t = format!("{} {}\n{port} · {board} · {crew}", tr("app.title", &[]), env!("CARGO_PKG_VERSION"));
        t.chars().take(120).collect()
    }
}

/// The Wi-Fi page's data: the board's state and the scan, join and saved lists. SSIDs only; there is no password anywhere in it.
fn wifi_json(w: &crate::wifi::WifiState, linked: bool, fw: &str) -> Value {
    let s = &w.stat;
    json!({
        "supported": linked && crate::wifi::fw_has_wifi(fw), "known": s.known, "link": s.link, "busy": s.busy, "phase": s.phase, "reason": crate::wifi::reason_name(s.reason),
        "ssid": s.ssid, "rssi": s.rssi, "ip": s.ip, "saved_n": s.saved, "max": s.max, "last_sync": s.last_sync, "syncs": s.syncs, "fails": s.fails,
        "scan_phase": w.scan_phase, "scan": w.scan.iter().map(|a| json!({"ssid": a.ssid, "rssi": a.rssi, "channel": a.channel, "secure": a.secure, "saved": a.saved})).collect::<Vec<_>>(),
        "saved": w.saved, "join_phase": w.join_phase, "join_ssid": w.join_ssid, "join_reason": w.join_reason,
    })
}

/// The connection as a code the page translates (`connecting`, `connected`, `error`; the reason is `crew_error`).
fn crew_code(c: &CrewConn) -> &'static str {
    match c {
        CrewConn::Connecting => "connecting",
        CrewConn::Connected => "connected",
        CrewConn::Error(_) => "error",
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::crew_api::CrewApiConfig;
    use crate::settings::{SlotCfg, WatchRef};

    fn core(name: &str) -> (Arc<AppCore>, Receiver<Cmd>, PathBuf) {
        let dir = std::env::temp_dir().join(format!("aq-app-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let hub = LogHub::new(100);
        let client = CrewApiClient::new(CrewApiConfig::new(1, dir.clone()), hub.clone()).unwrap();
        let (c, rx) = AppCore::new(
            hub,
            client,
            Config::default(),
            dir.join("config.json"),
            dir.join("x.log"),
            dir.join("exports"),
            || vec![("COM5".to_string(), "USB test".to_string())],
            115200,
        );
        (c, rx, dir)
    }

    /// `watch` sessions fixed in the first slots, the rest automatic.
    fn cfg(serial: &str, watch: &[&str]) -> Config {
        let mut slots: Vec<SlotCfg> = watch.iter().map(|s| SlotCfg::Fixed(WatchRef::local(s))).collect();
        slots.resize(crate::protocol::SLOTS.max(slots.len()), SlotCfg::Auto);
        Config { serial: serial.into(), slots, ..Config::default() }
    }

    #[test]
    fn settings_reject_unknown_port_too_many_sessions_and_bad_keys() {
        let (c, rx, dir) = core("validate");
        assert!(c.save_settings(cfg("/dev/sda", &[])).is_err()); // not a listed serial port
        assert!(c.save_settings(cfg("auto", &["1", "2", "3", "4", "5", "6", "7"])).is_err()); // more than six slots
        assert!(c.save_settings(cfg("auto", &["a", "a"])).is_err()); // duplicate
        assert!(c.save_settings(cfg("auto", &[""])).is_err());
        assert!(c.save_settings(cfg("auto", &["line\nbreak"])).is_err());
        assert!(c.save_settings(cfg("auto", &[&"k".repeat(201)])).is_err());
        // nothing was saved, nothing restarts, the live settings are untouched
        assert!(!dir.join("config.json").exists() && rx.try_recv().is_err());
        assert_eq!(c.config(), Config::default());
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn saving_stores_the_file_without_a_secret_and_restarts_only_on_a_link_change() {
        let (c, rx, dir) = core("save");
        c.hub.register_secret("tok-123");
        assert_eq!(c.save_settings(Config { board_raw: false, ..cfg("COM5", &["sess-a"]) }), Ok(true));
        assert_eq!(rx.try_recv(), Ok(Cmd::Restart));
        assert!(!c.hub.board_raw());
        let saved = std::fs::read_to_string(dir.join("config.json")).unwrap();
        assert!(saved.contains("COM5") && saved.contains("sess-a"));
        let low = saved.to_lowercase();
        assert!(!low.contains("tok-123") && !low.contains("token") && !low.contains("secret"));
        assert_eq!(settings::load(&dir.join("config.json")).unwrap(), c.config());
        // the same link again (only the log switch changes): no restart
        assert_eq!(c.save_settings(Config { log_file: true, board_raw: false, ..cfg("COM5", &["sess-a"]) }), Ok(false));
        assert!(rx.try_recv().is_err());
        c.hub.clear_file();
        assert!(c.settings().to_string().contains("USB test"));
        c.reconnect();
        assert_eq!(rx.try_recv(), Ok(Cmd::Restart));
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// The built-in pack (the same file the firmware carries): the Companion reads it too.
    const CLASSIC: &[u8] = include_bytes!("../../../themes/classic/package/classic.aqtheme");

    #[test]
    fn a_pack_from_the_page_is_checked_and_an_install_needs_a_linked_board_and_runs_once() {
        let (c, _rx, dir) = core("theme");
        let b64 = theme::b64_encode(CLASSIC);
        let v = c.theme_inspect(&b64).unwrap();
        assert_eq!((v["name_en"].as_str(), v["name_zh"].as_str()), (Some("Classic"), Some("经典")));
        assert_eq!(v["colors"][1], "#2F78EB");
        assert!(v["preview"].as_str().unwrap().starts_with("data:image/png;base64,iVBOR"));
        // junk, a damaged pack, a pack that is too big
        assert!(c.theme_inspect("not base64 !!").is_err() && c.theme_inspect("").is_err());
        let mut bad = CLASSIC.to_vec();
        bad[CLASSIC.len() / 2] ^= 1;
        assert!(c.theme_install(&theme::b64_encode(&bad), 1).is_err());
        assert!(c.theme_inspect(&"A".repeat(2_100_000)).is_err());
        // not connected: refused, nothing queued; connected: queued once, a second one is refused while it runs
        assert!(c.theme_install(&b64, 1).is_err());
        c.status.lock().unwrap().board_linked = true;
        assert!(c.theme_install(&b64, 0).is_err() && c.theme_install(&b64, 3).is_err()); // the slot is always named: A or B
        assert!(c.theme_install(&b64, 2).is_ok());
        assert_eq!(c.status.lock().unwrap().install.phase, "running");
        assert!(c.theme_install(&b64, 2).is_err());
        assert_eq!(c.theme_cmds.lock().unwrap().len(), 1);
        assert!(matches!(c.theme_cmds.lock().unwrap().front(), Some(LinkCmd::Install(_, 2))));
        // the preview of the installed pack is kept for the card, keyed by the pack id
        let id = format!("{:08X}", theme::parse(CLASSIC).unwrap().crc);
        assert!(c.preview_of(&id).starts_with("data:image/png;base64,") && c.preview_of("../etc").is_empty() && c.preview_of("00000000").is_empty());
        c.status.lock().unwrap().install.phase = "idle".into();
        // use / delete: only a slot with a good pack can be used, a slot name outside A and B is refused
        assert!(c.theme_use(3).is_err() && c.theme_use(2).is_err() && c.theme_use(0).is_ok());
        c.status.lock().unwrap().theme.slots[1].state = "ok".into();
        assert!(c.theme_use(2).is_ok());
        assert!(c.theme_delete(0).is_err() && c.theme_delete(3).is_err() && c.theme_delete(1).is_ok());
        let q = c.theme_cmds.lock().unwrap();
        assert!(matches!(q.back(), Some(LinkCmd::DeleteTheme(1))) && q.len() == 4);
        drop(q);
        c.theme_cancel();
        assert!(c.theme_cancel.load(std::sync::atomic::Ordering::Acquire));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_form_cannot_set_the_tray_hint_flag() {
        let (c, _rx, dir) = core("flag");
        c.save_settings(Config { tray_hint_shown: true, ..Config::default() }).unwrap();
        assert!(!c.config().tray_hint_shown);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn prefs_are_stored_at_once_without_a_reconnect_and_the_form_cannot_change_them() {
        let (c, rx, dir) = core("prefs");
        assert_eq!((c.config().theme.as_str(), c.config().lang.as_str()), ("system", "zh"));
        c.set_prefs("light", "zh").unwrap(); // `zh` only: the language is process-wide and other tests read the Chinese texts
        assert!(rx.try_recv().is_err());
        assert_eq!(settings::load(&dir.join("config.json")).unwrap().theme, "light");
        assert!(c.set_prefs("blue", "zh").is_err() && c.set_prefs("dark", "fr").is_err());
        assert_eq!(c.config().theme, "light");
        c.save_settings(Config { theme: "dark".into(), ..Config::default() }).unwrap();
        assert_eq!(c.config().theme, "light");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn closing_asks_once_then_hides_or_quits() {
        let (c, _rx, dir) = core("close");
        assert_eq!(c.close_action(), CloseAction::Ask);
        assert_eq!(c.answer_hint(HintChoice::Tray), CloseAction::Hide);
        assert_eq!(c.close_action(), CloseAction::Hide);
        assert!(settings::load(&dir.join("config.json")).unwrap().tray_hint_shown);
        c.save_settings(Config { close_to_tray: false, ..Config::default() }).unwrap();
        assert_eq!(c.close_action(), CloseAction::Quit);
        let (c2, _rx2, dir2) = core("close2");
        assert_eq!(c2.answer_hint(HintChoice::Exit), CloseAction::Quit);
        assert_eq!(c2.close_action(), CloseAction::Quit);
        // an unknown answer from the page does not parse
        assert!(serde_json::from_str::<HintChoice>("\"maybe\"").is_err());
        assert_eq!(serde_json::from_str::<HintChoice>("\"tray\"").unwrap(), HintChoice::Tray);
        let _ = std::fs::remove_dir_all(&dir);
        let _ = std::fs::remove_dir_all(&dir2);
    }

    #[test]
    fn log_reply_and_export_are_redacted_and_the_tooltip_follows_the_state() {
        let (c, _rx, dir) = core("log");
        c.hub.register_secret("s3cr3t-value");
        c.hub.log(Cat::Crew, "hello window with s3cr3t-value inside");
        let v = c.log(0, "crew").to_string();
        assert!(v.contains(concat!("\"version\":\"", env!("CARGO_PKG_VERSION"), "\"")) && v.contains("hello window") && v.contains("\"slots\"") && !v.contains("s3cr3t-value"));
        assert!(!c.log(0, "tx").to_string().contains("hello window")); // category filter
        let path = c.export_log("crew,app").unwrap();
        let text = std::fs::read_to_string(&path).unwrap();
        assert!(text.contains("hello window") && !text.contains("s3cr3t-value"));
        assert!(path.starts_with(dir.join("exports").to_str().unwrap()));
        assert!(c.tray_tooltip().contains("摸鱼未连接") && c.tray_tooltip().contains("Kiro Crew 连接中"));
        {
            let mut st = c.status.lock().unwrap();
            st.serial = "COM5".into();
            st.board_linked = true;
            st.crew = CrewConn::Connected;
        }
        let t = c.tray_tooltip();
        assert!(t.contains(env!("CARGO_PKG_VERSION")) && t.contains("COM5") && t.contains("摸鱼已连接") && t.contains("Kiro Crew 已连接") && t.chars().count() <= 120);
        c.clear_log();
        assert!(c.hub.is_empty());
        let _ = std::fs::remove_dir_all(&dir);
    }
}
