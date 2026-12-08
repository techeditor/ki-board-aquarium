//! The link loop: Crew events in, Crew Link frames out, board frames and raw serial lines in. One thread, no shared
//! state beyond the status the window reads. The transport and the event source are injected, so the whole loop runs in
//! tests against a mock gateway and a pseudo serial port.

use std::collections::VecDeque;
use std::io;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{Receiver, TryRecvError};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use crate::crew_api::{CrewEvent, HotInstances};
use crate::i18n;
use crate::settings::SlotCfg;
use crate::log::{Cat, LogHub};
use crate::protocol::{self, BoardFrame, State, SLOTS, TITLE_MAX};
use crate::theme;
use crate::transport::Transport;
use crate::wifi;
use crate::watch::{SlotView, Watch};

const HEARTBEAT: Duration = Duration::from_secs(5);
const HELLO_RETRY: Duration = Duration::from_secs(3);
/// After a theme install the board needs a moment (re-opening UART0, loading the new theme, the 1.5 s result screen): hello
/// every 500 ms until it answers, for at most this long, then the normal retry goes on.
const POST_INSTALL_HELLO_RETRY: Duration = Duration::from_millis(500);
const POST_INSTALL_HELLO_FOR: Duration = Duration::from_secs(30);
/// The port is open but no hello_ack came for this long: close it and open it again (a fresh handle at 115200, whatever
/// state the driver or the last rate change left behind).
const UNLINKED_REOPEN: Duration = Duration::from_secs(12);
const BOARD_SILENCE: Duration = Duration::from_secs(15);
const REV_LAG: Duration = Duration::from_secs(2);
const REOPEN: Duration = Duration::from_secs(2);
/// Gap between two state frames. The 0.3.6 firmware runs a 50 ms main loop; each pass reads the UART in 128-byte chunks,
/// handles at most 8 lines, keeps the bytes after a line end for the next call, and has a 2048-byte receive buffer
/// (firmware tuya_app_main.c cmd_poll, UART_RX_BUF). A frame is at most 300 bytes, so one frame per loop is far inside
/// what it can take; 60 ms is just over one loop, so frames never pile up even if a loop runs long. A full resend of the
/// six slots takes about 0.36 s (6 x 60 ms), and even all six frames at once (6 x 300 = 1800 bytes) fit the buffer.
const FRAME_GAP: Duration = Duration::from_millis(60);
/// Every slot is sent again this often while the board is linked (a lost frame heals itself).
const RESYNC: Duration = Duration::from_secs(20);

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum CrewConn {
    Connecting,
    Connected,
    Error(String),
}

/// What the window shows (nothing secret, titles already cut to what the board gets).
#[derive(Clone, Debug)]
pub struct Status {
    pub serial: String,
    /// Why the port is not open (the system's error, e.g. "Access is denied" when another program holds it).
    pub serial_error: String,
    pub board_linked: bool,
    pub board_fw: String,
    /// The board's "Kiro Crew interaction" switch, known after hello_ack.
    pub board_crew_on: Option<bool>,
    pub crew: CrewConn,
    pub slots: Vec<(State, String, String)>,
    /// When each slot last changed state (the window shows how long it has been in it).
    pub slot_since: Vec<Instant>,
    /// Per slot: the remote instance's name (empty for this machine) and whether that instance is offline.
    pub slot_inst: Vec<String>,
    pub slot_offline: Vec<bool>,
    /// Per slot: a fixed session that is not in the lists, and the slot's mode (`auto`, `fixed`, `off`).
    pub slot_missing: Vec<bool>,
    pub slot_mode: Vec<String>,
    /// The Kiro Crew gateway's version (empty until it answered).
    pub gateway_version: String,
    /// What this machine's Kiro Crew is called (the gateway's instance label, else the host name); empty until read.
    pub local_name: String,
    /// The remote instances the gateway reports.
    pub remotes: Vec<RemoteInfo>,
    /// Remote Crew is switched off in the settings.
    pub remote_enabled: bool,
    /// Why there is no remote instance list (empty while there is one).
    pub remote_note: String,
    pub last_ack: Option<String>,
    pub tx: u64,
    pub rx: u64,
    pub acks: u32,
    pub theme: ThemeStatus,
    pub install: InstallStatus,
    /// The Wi-Fi page: what the board reported and the scan and join the window asked for.
    pub wifi: wifi::WifiState,
}

impl Default for Status {
    fn default() -> Self {
        Status {
            serial: String::new(),
            serial_error: String::new(),
            board_linked: false,
            board_fw: String::new(),
            board_crew_on: None,
            crew: CrewConn::Connecting,
            slots: vec![(State::Off, String::new(), String::new()); SLOTS],
            slot_since: vec![Instant::now(); SLOTS],
            slot_inst: vec![String::new(); SLOTS],
            slot_offline: vec![false; SLOTS],
            slot_missing: vec![false; SLOTS],
            slot_mode: vec!["auto".to_string(); SLOTS],
            gateway_version: String::new(),
            local_name: String::new(),
            remotes: Vec::new(),
            remote_enabled: true,
            remote_note: String::new(),
            last_ack: None,
            tx: 0,
            rx: 0,
            acks: 0,
            theme: ThemeStatus::default(),
            install: InstallStatus::default(),
            wifi: wifi::WifiState::default(),
        }
    }
}

pub type SharedStatus = Arc<Mutex<Status>>;

/// The theme the board reports (`theme_info`). Colours are `#RRGGBB`, the Classic ones until the board says.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ThemeStatus {
    pub known: bool,
    /// 0 built-in, 1 slot A, 2 slot B.
    pub active: u8,
    pub name_zh: String,
    pub name_en: String,
    pub colors: Vec<String>,
    /// What is in slot A and slot B (`theme_slot` frames).
    pub slots: [SlotInfo; 2],
    /// Set when the board did not switch to the theme the window asked for (cleared by the next request).
    pub use_failed: bool,
}

/// One theme slot as the board reports it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct SlotInfo {
    /// `unknown` (not reported yet), `empty`, `ok` (a good pack), `bad` (something that is not a good pack).
    pub state: String,
    pub name_zh: String,
    pub name_en: String,
    pub author: String,
    pub colors: Vec<String>,
    /// The pack id (8 hex digits, "" unless `ok`): the key of the preview the program saved when it installed that pack.
    pub id: String,
}

impl Default for SlotInfo {
    fn default() -> Self {
        SlotInfo { state: "unknown".into(), name_zh: String::new(), name_en: String::new(), author: String::new(), colors: vec![], id: String::new() }
    }
}

impl Default for ThemeStatus {
    fn default() -> Self {
        ThemeStatus {
            known: false,
            active: 0,
            name_zh: String::new(),
            name_en: String::new(),
            colors: protocol::CLASSIC_COLORS.iter().map(|c| c.to_string()).collect(),
            slots: Default::default(),
            use_failed: false,
        }
    }
}

/// `RRGGBB,...` as `#RRGGBB` entries; anything that is not six hex colours gives an empty list.
fn parse_colors(tc: &str) -> Vec<String> {
    let v: Vec<String> = tc.split(',').filter(|c| c.len() == 6 && c.chars().all(|x| x.is_ascii_hexdigit())).map(|c| format!("#{}", c.to_uppercase())).collect();
    if v.len() == protocol::SLOTS { v } else { vec![] }
}

/// A theme install as the window shows it.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct InstallStatus {
    /// `idle`, `running`, `done`, `failed`.
    pub phase: String,
    /// `begin`, `baud`, `send`, `verify` while running.
    pub step: String,
    pub percent: u32,
    pub kbps: u32,
    pub baud: u32,
    pub slot: u8,
    /// The reason when it failed.
    pub error: String,
    /// When it worked: why the faster serial rates that were tried did not (empty when the first one worked).
    pub note: String,
}

/// What the window asks the link thread to do with the board.
pub enum LinkCmd {
    /// Install this pack file (already checked by `theme::parse`) into slot 1 (A) or 2 (B).
    Install(Vec<u8>, u8),
    /// Make theme 0 (built-in), 1 or 2 the one in use.
    UseTheme(u8),
    /// Empty slot 1 (A) or 2 (B); the board switches to the built-in theme first when that slot is in use.
    DeleteTheme(u8),
    /// Wi-Fi (firmware 0.4.2): scan once, join a network (the password only lives in this value until it is written),
    /// delete saved network n (0 based, most recent first), forget all, disconnect.
    WifiScan,
    WifiJoin { ssid: String, pass: String },
    WifiDel(u8),
    WifiForget,
    WifiOff,
}

pub type CmdQueue = Arc<Mutex<VecDeque<LinkCmd>>>;

/// One remote instance as the status page shows it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RemoteInfo {
    pub name: String,
    /// Why it cannot be read now; empty while it is online.
    pub offline: String,
    /// Its Kiro Crew gateway version (empty when unknown).
    pub version: String,
}

#[derive(Default)]
pub struct LinkParams {
    /// What each slot does (six entries).
    pub slots: Vec<SlotCfg>,
    /// Put a short instance name in front of a remote session's title on the board.
    pub prefix: bool,
    /// Remote instances are included (the poller runs); false: the status page says so.
    pub remote: bool,
    /// Filled by the link loop with the remote instances that have a session on the board (the poller reads them often).
    pub hot: HotInstances,
    /// Poll intervals of the remote instances (tests shorten them).
    pub timing: crate::crew_api::RemoteTiming,
    /// Theme requests from the window (the link thread owns the serial port, so it does them).
    pub cmds: CmdQueue,
    /// Set by the window to stop a running install.
    pub cancel: Arc<AtomicBool>,
    /// The faster serial rates a theme install tries (`None` = `theme::FAST_BAUDS`); tests change it.
    pub fast_bauds: Option<Vec<u32>>,
    pub theme_timing: Option<crate::theme::Timing>,
}

/// What the board gets as the title of a session: the cut title, with a remote session's instance abbreviation in front.
fn board_title(v: &SlotView, prefix: bool) -> String {
    if prefix && !v.instance.is_empty() {
        protocol::sanitize(&format!("{}{}", protocol::instance_prefix(&v.instance), v.title), TITLE_MAX)
    } else {
        protocol::sanitize(&v.title, TITLE_MAX)
    }
}

type Opener = Box<dyn FnMut() -> io::Result<Box<dyn Transport>> + Send>;

struct Link {
    hub: LogHub,
    status: SharedStatus,
    tr: Option<Box<dyn Transport>>,
    seq: u32,
    rev: u32,
    sent: [Option<(State, String, String)>; SLOTS],
    last_hb: Instant,
    last_hello: Option<Instant>,
    /// Set when a theme install ends: the fast hello retry runs until this time or until the board answers.
    post_install_hello_until: Option<Instant>,
    /// Since when the port is open without a hello_ack (None while linked or closed).
    unlinked_since: Option<Instant>,
    last_rx: Instant,
    board_linked: bool,
    board_crew_on: Option<bool>,
    lag_since: Option<Instant>,
    last_open_try: Option<Instant>,
    last_state_tx: Option<Instant>,
    last_resync: Option<Instant>,
    board_fw: String,
    wifi: wifi::Tracker,
    last_wifi_poll: Option<Instant>,
    /// The theme the window asked the board to use; the next theme_info says whether it did.
    want_theme: Option<u8>,
}

impl Link {
    fn send(&mut self, frame: String, what: &str) {
        let Some(t) = self.tr.as_mut() else { return };
        match t.write_line(&frame) {
            Ok(()) => {
                self.status.lock().unwrap().tx += 1;
                self.hub.log(Cat::Tx, &format!("{what}  {}", frame.trim_end()));
            }
            Err(e) => {
                self.hub.log(Cat::App, &format!("serial write failed: {e}; will reopen"));
                self.drop_transport();
            }
        }
    }

    fn drop_transport(&mut self) {
        self.tr = None;
        self.unlinked_since = None;
        self.board_linked = false;
        self.board_crew_on = None;
        self.sent = Default::default();
        self.board_fw.clear();
        self.wifi.reset();
        let mut s = self.status.lock().unwrap();
        s.wifi = Default::default();
        s.serial.clear();
        s.board_linked = false;
        s.board_crew_on = None;
    }

    fn set_install(&self, f: impl FnOnce(&mut InstallStatus)) {
        f(&mut self.status.lock().unwrap().install);
    }

    /// A theme request from the window. An install blocks this thread (it owns the serial port) until it ends; the Crew
    /// frames wait meanwhile, and the board says hello again afterwards.
    fn theme_cmd(&mut self, cmd: LinkCmd, cancel: &AtomicBool, bauds: &[u32], timing: theme::Timing) {
        match cmd {
            c @ (LinkCmd::WifiScan | LinkCmd::WifiJoin { .. } | LinkCmd::WifiDel(_) | LinkCmd::WifiForget | LinkCmd::WifiOff) => self.wifi_cmd(c),
            LinkCmd::UseTheme(n) => {
                self.hub.log(Cat::App, &format!("theme {n} requested"));
                self.want_theme = Some(n);
                self.status.lock().unwrap().theme.use_failed = false;
                if let Some(t) = self.tr.as_mut() {
                    let _ = t.write_line(&format!("\nTHEME {n}\n"));
                }
            }
            LinkCmd::DeleteTheme(n) => {
                self.hub.log(Cat::App, &format!("theme slot {n} delete requested"));
                if let Some(t) = self.tr.as_mut() {
                    let _ = t.write_line(&format!("\nTHEMEDEL {n}\n"));
                }
            }
            LinkCmd::Install(pack, slot) => {
                let fail = |me: &Link, why: &str| {
                    me.hub.log(Cat::App, &format!("theme install failed: {why}"));
                    me.set_install(|i| *i = InstallStatus { phase: "failed".into(), error: why.to_string(), ..Default::default() });
                };
                if self.tr.is_none() || !self.board_linked {
                    return fail(self, "the board is not connected");
                }
                cancel.store(false, Ordering::Release);
                self.set_install(|i| *i = InstallStatus { phase: "running".into(), step: "begin".into(), baud: theme::BASE_BAUD, ..Default::default() });
                let (hub, status) = (self.hub.clone(), self.status.clone());
                let (h2, s2) = (hub.clone(), status.clone());
                let r = theme::install(
                    self.tr.as_mut().unwrap().as_mut(),
                    &pack,
                    slot,
                    bauds,
                    timing,
                    cancel,
                    &mut |m| h2.log(Cat::App, &format!("theme install: {m}")),
                    &mut |p| {
                        let mut st = s2.lock().unwrap();
                        st.install.step = p.phase.to_string();
                        st.install.percent = p.percent;
                        st.install.kbps = p.kbps;
                        st.install.baud = p.baud;
                    },
                );
                match r {
                    Ok(i) => {
                        hub.log(Cat::App, &format!("theme installed in slot {} at {} baud{}", i.slot, i.baud, if i.note.is_empty() { String::new() } else { format!(" (faster rates failed: {})", i.note) }));
                        self.set_install(|s| *s = InstallStatus { phase: "done".into(), percent: 100, baud: i.baud, slot: i.slot, note: i.note.clone(), ..Default::default() });
                    }
                    Err(e) => fail(self, &e),
                }
                // the board left its install mode: greet it again
                self.board_linked = false;
                self.board_crew_on = None;
                self.sent = Default::default();
                self.last_hello = None;
                // A fresh handle at 115200 instead of trusting the one that changed its rate twice; reopened at once.
                self.drop_transport();
                self.last_open_try = None;
                self.post_install_hello_until = Some(Instant::now() + POST_INSTALL_HELLO_FOR);
                self.hub.log(Cat::App, "theme install over: serial port closed and opened again at 115200, hello every 500 ms until the board answers");
            }
        }
    }

    fn publish_wifi(&self) {
        self.status.lock().unwrap().wifi = self.wifi.st.clone();
    }

    /// Write a command line (the board answers on its own; a failed write drops the port like any other).
    fn raw_write(&mut self, line: &str) -> bool {
        let Some(t) = self.tr.as_mut() else { return false };
        match t.write_line(line) {
            Ok(()) => true,
            Err(e) => {
                self.hub.log(Cat::App, &format!("serial write failed: {e}; will reopen"));
                self.drop_transport();
                false
            }
        }
    }

    /// A Wi-Fi request from the window (firmware 0.4.2 and newer; docs/crew-link-protocol.md). The password is wiped as
    /// soon as the line is written, and the log only gets the SSID.
    fn wifi_cmd(&mut self, cmd: LinkCmd) {
        let ready = self.tr.is_some() && self.board_linked && wifi::fw_has_wifi(&self.board_fw);
        match cmd {
            LinkCmd::WifiJoin { ssid, mut pass } => {
                if !ready {
                    self.wifi.join_started(&ssid);
                    self.wifi.join_failed("nolink");
                } else {
                    match wifi::join_line(&ssid, &pass) {
                        Ok(mut line) => {
                            self.wifi.join_started(&ssid);
                            self.hub.log(Cat::App, &wifi::join_log(&ssid, !pass.is_empty()));
                            let sent = self.raw_write(&line);
                            wifi::wipe(&mut line);
                            if !sent {
                                self.wifi.join_failed("nolink");
                            }
                        }
                        Err(_) => {
                            self.wifi.join_started(&ssid);
                            self.wifi.join_failed("args");
                        }
                    }
                }
                wifi::wipe(&mut pass);
            }
            LinkCmd::WifiScan => {
                self.wifi.scan_started();
                if !ready || !self.raw_write("\nWIFISCAN\n") {
                    self.wifi.scan_failed();
                } else {
                    self.hub.log(Cat::App, "Wi-Fi scan requested");
                }
            }
            LinkCmd::WifiDel(n) if ready => {
                self.hub.log(Cat::App, &format!("Wi-Fi: delete saved network {}", n as u32 + 1));
                self.raw_write(&format!("\nWIFIDEL {}\n", n as u32 + 1));
            }
            LinkCmd::WifiForget if ready => {
                self.hub.log(Cat::App, "Wi-Fi: forget all saved networks");
                self.raw_write("\nWIFIFORGET\n");
            }
            LinkCmd::WifiOff if ready => {
                self.hub.log(Cat::App, "Wi-Fi: disconnect");
                self.raw_write("\nWIFIOFF\n");
            }
            _ => {}
        }
        self.last_wifi_poll = None; // ask for the new state at once
        self.publish_wifi();
    }

    /// A line the board sent about Wi-Fi: it goes to the page, not to the log (SSID lists are not log material).
    fn wifi_line(&mut self, line: &str) -> bool {
        let Some(r) = wifi::parse_line(line) else { return false };
        let (join_before, scan_before) = (self.wifi.st.join_phase, self.wifi.st.scan_phase);
        self.wifi.feed(r);
        if self.wifi.st.join_phase != join_before && self.wifi.st.join_phase != "running" {
            let why = self.wifi.st.join_reason;
            self.hub.log(Cat::App, &format!("Wi-Fi join {}: {}{}", crate::protocol::sanitize(&self.wifi.st.join_ssid, wifi::SSID_MAX), self.wifi.st.join_phase, if why.is_empty() { String::new() } else { format!(" ({why})") }));
        }
        if self.wifi.st.scan_phase != scan_before && self.wifi.st.scan_phase != "running" {
            self.hub.log(Cat::App, &format!("Wi-Fi scan {}: {} networks", self.wifi.st.scan_phase, self.wifi.st.scan.len()));
        }
        self.publish_wifi();
        true
    }

    /// The colour of a slot in the theme the board reported.
    fn slot_color(&self, slot: usize) -> String {
        self.status.lock().unwrap().theme.colors.get(slot).cloned().unwrap_or_default()
    }

    fn next_seq(&mut self) -> u32 {
        self.seq = self.seq.wrapping_add(1);
        self.seq
    }

    fn hello(&mut self, now: Instant) {
        let f = protocol::hello(self.next_seq());
        self.last_hello = Some(now);
        self.send(f, "hello");
    }

    fn handle_line(&mut self, line: &str, now: Instant) {
        if self.wifi_line(line) {
            self.last_rx = now;
            return;
        }
        if !protocol::is_frame(line) {
            self.hub.log(Cat::Board, line);
            return;
        }
        self.status.lock().unwrap().rx += 1;
        match protocol::parse_board(line) {
            Err(e) => self.hub.log(Cat::Rx, &format!("bad frame ({e}): {}", line.chars().take(120).collect::<String>())),
            Ok(frame) => {
                self.hub.log(Cat::Rx, line);
                self.last_rx = now;
                match frame {
                    BoardFrame::HelloAck { fw, crew, .. } => {
                        if !self.board_linked {
                            self.hub.log(Cat::App, &format!("board linked (firmware {fw}, Kiro Crew interaction {})", if crew { "on" } else { "OFF" }));
                        }
                        self.post_install_hello_until = None;
                        self.unlinked_since = None;
                        if self.board_crew_on != Some(crew) {
                            if !crew {
                                self.hub.log(Cat::App, "the board's Kiro Crew interaction switch is off: turn it on in the aquarium menu");
                            }
                            self.sent = Default::default(); // send everything again once the switch is on
                        }
                        self.board_linked = true;
                        self.board_crew_on = Some(crew);
                        self.board_fw = fw.clone();
                        let mut s = self.status.lock().unwrap();
                        s.board_linked = true;
                        s.board_fw = fw;
                        s.board_crew_on = Some(crew);
                    }
                    BoardFrame::Pong { rev, .. } => {
                        if rev == self.rev {
                            self.lag_since = None;
                        } else if self.lag_since.is_none() {
                            self.lag_since = Some(now);
                        }
                    }
                    BoardFrame::Ack { slot, why } => {
                        let what = if slot == 255 { "all alerts".to_string() } else { format!("slot {slot} ({})", self.slot_color(slot as usize)) };
                        self.hub.log(Cat::Crew, &format!("board acknowledged {what} by {why} (read-only: nothing is sent to Kiro Crew)"));
                        let mut s = self.status.lock().unwrap();
                        s.acks += 1;
                        s.last_ack = Some(format!("{what} by {why}"));
                    }
                    BoardFrame::Theme { kind, payload } if kind == "theme_info" => {
                        let s = |k: &str| payload[k].as_str().unwrap_or("").to_string();
                        let colors = parse_colors(&s("tc"));
                        let mut st = self.status.lock().unwrap();
                        let before = (st.theme.active, st.theme.name_en.clone());
                        let active = payload["active"].as_u64().unwrap_or(0).min(2) as u8;
                        st.theme = ThemeStatus {
                            known: true,
                            active,
                            name_zh: s("zh"),
                            name_en: s("en"),
                            colors: if colors.is_empty() { st.theme.colors.clone() } else { colors },
                            slots: st.theme.slots.clone(),
                            use_failed: st.theme.use_failed,
                        };
                        if let Some(want) = self.want_theme.take() {
                            // the board answers a THEME request with theme_info: a different theme in use means it could not load the pack
                            st.theme.use_failed = want != active;
                            if want != active {
                                self.hub.log(Cat::App, &format!("the board did not switch to theme {want} (it uses {active})"));
                            }
                        }
                        if before != (st.theme.active, st.theme.name_en.clone()) {
                            self.hub.log(Cat::App, &format!("theme in use: {} (slot {})", st.theme.name_en, ["built-in", "A", "B"][st.theme.active as usize]));
                        }
                    }
                    BoardFrame::Theme { kind, payload } if kind == "theme_slot" => {
                        let s = |k: &str| payload[k].as_str().unwrap_or("").to_string();
                        let n = payload["slot"].as_u64().unwrap_or(0) as usize;
                        if (1..=2).contains(&n) {
                            let state = match s("st").as_str() {
                                "ok" => "ok",
                                "empty" => "empty",
                                "old" => "old", // 0.4.6: a pack of format 2 (firmware 0.4.8 reads format 3 only)
                                _ => "bad",
                            };
                            let id = s("id");
                            let id = if state == "ok" && id.len() == 8 && id.chars().all(|c| c.is_ascii_hexdigit()) { id.to_uppercase() } else { String::new() };
                            self.status.lock().unwrap().theme.slots[n - 1] = SlotInfo { state: state.into(), name_zh: s("zh"), name_en: s("en"), author: s("au"), colors: parse_colors(&s("tc")), id };
                        }
                    }
                    BoardFrame::Theme { kind, .. } => self.hub.log(Cat::Rx, &format!("theme frame {kind} outside an install")),
                    BoardFrame::Other(t) => self.hub.log(Cat::Rx, &format!("ignored frame type {t}")),
                }
            }
        }
    }

    /// Send the slots that changed (all of them after a re-link), one frame per `FRAME_GAP` unless `burst`.
    fn sync_slots(&mut self, views: &[SlotView; SLOTS], now: Instant, burst: bool, prefix: bool) {
        if self.tr.is_none() || self.board_crew_on != Some(true) {
            return;
        }
        for (i, v) in views.iter().enumerate() {
            let want = (v.state, board_title(v, prefix), protocol::sanitize(&v.tool, protocol::TOOL_MAX));
            if self.sent[i].as_ref() == Some(&want) {
                continue;
            }
            if !burst && self.last_state_tx.is_some_and(|t| now.duration_since(t) < FRAME_GAP) {
                return; // the next pass sends it
            }
            self.last_state_tx = Some(now);
            self.rev += 1;
            let f = protocol::state(self.next_seq(), i, want.0, &want.1, &want.2, self.rev);
            self.send(f, &format!("state slot {i}"));
            self.sent[i] = Some(want);
        }
    }
}

/// Run until `stop`. `events` carries the Crew events; `open` opens the transport (retried every 2 s while closed).
pub fn run(params: LinkParams, hub: LogHub, status: SharedStatus, events: Receiver<CrewEvent>, mut open: Opener, stop: Arc<AtomicBool>) {
    let now0 = Instant::now();
    let mut link = Link {
        hub: hub.clone(),
        status: status.clone(),
        tr: None,
        seq: 0,
        rev: 0,
        sent: Default::default(),
        last_hb: now0,
        last_hello: None,
        post_install_hello_until: None,
        unlinked_since: None,
        last_rx: now0,
        board_linked: false,
        board_crew_on: None,
        lag_since: None,
        last_open_try: None,
        last_state_tx: None,
        last_resync: None,
        board_fw: String::new(),
        wifi: Default::default(),
        last_wifi_poll: None,
        want_theme: None,
    };
    let prefix = params.prefix;
    let hot = params.hot;
    let (cmds, cancel) = (params.cmds.clone(), params.cancel.clone());
    let bauds = params.fast_bauds.clone().unwrap_or_else(|| theme::FAST_BAUDS.to_vec());
    let theme_timing = params.theme_timing.unwrap_or_default();
    status.lock().unwrap().remote_enabled = params.remote;
    let mut watch = Watch::new(params.slots);
    if params.remote {
        watch.expect_remote();
    }
    let mut shown: [Option<(State, bool, bool)>; SLOTS] = Default::default();
    let mut slot_keys: [String; SLOTS] = Default::default();
    // the last state logged per remote instance, so only changes reach the log
    let mut remote_logged: std::collections::HashMap<String, Option<String>> = Default::default();
    while !stop.load(Ordering::Acquire) {
        let now = Instant::now();

        // 1. Crew events
        loop {
            match events.try_recv() {
                Ok(CrewEvent::Connected) => {
                    hub.log(Cat::Crew, "Kiro Crew connected (identity check passed, read-only)");
                    status.lock().unwrap().crew = CrewConn::Connected;
                }
                Ok(CrewEvent::GatewayVersion(v)) => {
                    hub.log(Cat::Crew, &format!("Kiro Crew gateway version {v}"));
                    status.lock().unwrap().gateway_version = v;
                }
                Ok(CrewEvent::LocalName { name, from_label }) => {
                    let src = i18n::tr(if from_label { "src.label" } else { "src.hostname" }, &[]);
                    hub.log(Cat::Crew, &i18n::tr("log.local_name", &[&name, &src]));
                    status.lock().unwrap().local_name = name;
                }
                Ok(CrewEvent::Disconnected { error, retry_secs }) => {
                    hub.log(Cat::Crew, &format!("Kiro Crew: {error} (retry in {retry_secs} s)"));
                    status.lock().unwrap().crew = CrewConn::Error(error);
                    watch.clear();
                    remote_logged.clear();
                    status.lock().unwrap().remotes.clear();
                }
                Ok(CrewEvent::Remote(Err(why))) => {
                    // No remote instances (Remote Crew off, no such API, unreadable reply): only this machine's sessions.
                    watch.clear_remote();
                    remote_logged.clear();
                    let mut st = status.lock().unwrap();
                    st.remotes.clear();
                    if st.remote_note != why {
                        hub.log(Cat::Crew, &i18n::tr("log.remote_none", &[&why]));
                        st.remote_note = why;
                    }
                }
                Ok(CrewEvent::Remote(Ok(snaps))) => {
                    watch.update_remote(snaps, now);
                    let inst = watch.instances();
                    for i in &inst {
                        if remote_logged.get(&i.id) != Some(&i.offline) {
                            match &i.offline {
                                None => hub.log(Cat::Crew, &i18n::tr("log.remote_up", &[&i.name])),
                                Some(why) => hub.log(Cat::Crew, &i18n::tr("log.remote_down", &[&i.name, why])),
                            }
                            remote_logged.insert(i.id.clone(), i.offline.clone());
                        }
                    }
                    remote_logged.retain(|id, _| inst.iter().any(|i| &i.id == id));
                    let mut st = status.lock().unwrap();
                    if !st.remote_note.is_empty() {
                        hub.log(Cat::Crew, &i18n::tr("log.remote_list_ok", &[]));
                        st.remote_note.clear();
                    }
                    st.remotes = inst.iter().map(|i| RemoteInfo { name: i.name.clone(), offline: i.offline.clone().unwrap_or_default(), version: i.version.clone() }).collect();
                }
                Ok(CrewEvent::Slots(v)) => watch.update_slots(v, now),
                Ok(CrewEvent::Tool { slot, tool }) => watch.tool_started(&slot, &tool, now),
                Ok(CrewEvent::Failed { slot }) => watch.failed(&slot, now),
                Err(TryRecvError::Empty) => break,
                Err(TryRecvError::Disconnected) => break,
            }
        }

        // 2. transport
        if link.tr.is_none() && link.last_open_try.is_none_or(|t| now.duration_since(t) >= REOPEN) {
            link.last_open_try = Some(now);
            match open() {
                Ok(t) => {
                    hub.log(Cat::App, &format!("serial port open: {}", t.describe()));
                    {
                        let mut st = status.lock().unwrap();
                        st.serial = t.describe();
                        st.serial_error.clear();
                    }
                    link.tr = Some(t);
                    link.unlinked_since = Some(now);
                    link.last_rx = now;
                    link.hello(now);
                }
                Err(e) => {
                    let e = e.to_string();
                    let mut st = status.lock().unwrap();
                    if st.serial_error != e {
                        hub.log(Cat::App, &format!("serial port not available: {e}"));
                        st.serial_error = e;
                    }
                }
            }
        }

        // 2b. theme requests from the window
        loop {
            let cmd = cmds.lock().unwrap().pop_front();
            let Some(cmd) = cmd else { break };
            link.theme_cmd(cmd, &cancel, &bauds, theme_timing);
        }

        // 3. slot states
        let views = watch.views(now);
        {
            let want = watch.shown_instances();
            let mut h = hot.lock().unwrap();
            if *h != want {
                *h = want;
            }
        }
        for (i, v) in views.iter().enumerate() {
            if shown[i] != Some((v.state, v.offline, v.missing)) {
                if shown[i].is_some() || v.state != State::Off {
                    let at = if v.instance.is_empty() { String::new() } else { format!(" @{}", protocol::sanitize(&v.instance, 40)) };
                    hub.log(
                        Cat::Crew,
                        &format!(
                            "slot {i} ({}){at}: {} -> {}{} \"{}\"{}",
                            link.slot_color(i),
                            shown[i].map_or("-", |(s, o, m)| if o { "offline" } else if m { "missing" } else { s.name() }),
                            v.state.name(),
                            if v.offline { " (offline)" } else if v.missing { " (not found)" } else { "" },
                            protocol::sanitize(&v.title, TITLE_MAX),
                            if v.tool.is_empty() { String::new() } else { format!(" tool={}", protocol::sanitize(&v.tool, protocol::TOOL_MAX)) }
                        ),
                    );
                }
                shown[i] = Some((v.state, v.offline, v.missing));
            }
        }
        {
            let mut s = status.lock().unwrap();
            for (i, v) in views.iter().enumerate() {
                // the time in the current state counts from the moment the slot entered it, or took another session
                if s.slots[i].0 != v.state || slot_keys[i] != v.key {
                    s.slot_since[i] = now;
                    slot_keys[i] = v.key.clone();
                }
                s.slots[i] = (v.state, protocol::sanitize(&v.title, protocol::TITLE_SHOWN_MAX), protocol::sanitize(&v.tool, protocol::TOOL_MAX));
                s.slot_inst[i] = protocol::sanitize(&v.instance, 40);
                s.slot_offline[i] = v.offline;
                s.slot_missing[i] = v.missing;
                s.slot_mode[i] = v.mode.to_string();
            }
        }
        if link.board_crew_on == Some(true) && link.last_resync.is_none_or(|t| now.duration_since(t) >= RESYNC) {
            link.last_resync = Some(now);
            link.sent = Default::default();
        }
        link.sync_slots(&views, now, false, prefix);

        // 4. heartbeat and hello
        if link.tr.is_some() {
            let retry = if link.post_install_hello_until.is_some_and(|u| now < u) { POST_INSTALL_HELLO_RETRY } else { HELLO_RETRY };
            if !link.board_linked && link.last_hello.is_none_or(|t| now.duration_since(t) >= retry) {
                link.hello(now);
            } else if link.board_linked && link.board_crew_on == Some(false) && link.last_hello.is_none_or(|t| now.duration_since(t) >= HELLO_RETRY * 3) {
                link.hello(now); // the switch may have been turned on since
            }
            if now.duration_since(link.last_hb) >= HEARTBEAT && link.board_crew_on == Some(true) {
                link.last_hb = now;
                let f = protocol::ping(link.next_seq(), link.rev);
                link.send(f, "ping");
            }
            if link.lag_since.is_some_and(|t| now.duration_since(t) >= REV_LAG) {
                hub.log(Cat::App, "board lags behind (rev mismatch): sending all slots again");
                link.lag_since = None;
                link.sent = Default::default();
            }
            if link.board_linked && now.duration_since(link.last_rx) >= BOARD_SILENCE {
                hub.log(Cat::App, "board silent for 15 s: link marked down, saying hello again");
                link.board_linked = false;
                link.board_crew_on = None;
                link.unlinked_since = Some(now);
                status.lock().unwrap().board_linked = false;
            }
            if !link.board_linked && link.unlinked_since.is_some_and(|t| now.duration_since(t) >= UNLINKED_REOPEN) {
                hub.log(Cat::App, &format!("no hello_ack for {} s with the port open: closing and opening it again", UNLINKED_REOPEN.as_secs()));
                link.drop_transport();
                link.last_open_try = None;
            }
        }

        // 4b. Wi-Fi state for the page (firmware 0.4.2 and newer): often while a scan or join runs, else every 5 s
        if link.tr.is_some() && link.board_linked && wifi::fw_has_wifi(&link.board_fw) {
            let every = if link.wifi.busy_page() || link.wifi.st.stat.busy { Duration::from_secs(1) } else { Duration::from_secs(5) };
            if link.last_wifi_poll.is_none_or(|t| now.duration_since(t) >= every) {
                link.last_wifi_poll = Some(now);
                link.raw_write("\nWIFI\nWIFILIST\n");
            }
            let before = (link.wifi.st.scan_phase, link.wifi.st.join_phase);
            link.wifi.tick();
            if before != (link.wifi.st.scan_phase, link.wifi.st.join_phase) {
                link.publish_wifi();
            }
        }

        // 5. read
        let mut got = false;
        if let Some(t) = link.tr.as_mut() {
            match t.read_line(Duration::from_millis(50)) {
                Ok(Some(line)) => {
                    got = true;
                    link.handle_line(&line, Instant::now());
                }
                Ok(None) => {}
                Err(e) => {
                    hub.log(Cat::App, &format!("serial read failed: {e}; will reopen"));
                    link.drop_transport();
                }
            }
        }
        if !got {
            std::thread::sleep(Duration::from_millis(if link.tr.is_some() { 1 } else { 50 }));
        }
    }
    // clean stop: tell the board to drop the sessions (it would time out after 30 s anyway)
    watch.clear();
    let views = watch.views(Instant::now());
    link.sync_slots(&views, Instant::now(), true, prefix);
}
