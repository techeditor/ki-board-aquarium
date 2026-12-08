//! Aquarium Companion: forwards the state of Kiro Crew sessions to the Ki-board Aquarium (docs/crew-link-protocol.md).
//!
//! Structure (each module has one job, so the keyboard Companion can take them over one by one):
//! * `protocol`      Crew Link frames, no I/O
//! * `crew_identity` gateway identity check (CP-09), verbatim copy of the keyboard Companion's file
//! * `crew_api`      read-only Kiro Crew client: token flow, slot list, event stream, remote instances (via the local gateway)
//! * `watch`         which sessions are shown and which state each is in, no I/O
//! * `transport`     the `Transport` trait and its USB serial implementation (BLE GATT goes here later)
//! * `link`          the loop that ties them together
//! * `log`           the log buffer with redaction
//! * `app`           what the window may ask (settings, log, reconnect), checked and testable without a GUI
//! * `cli` / `entry` the command line, the terminal-only mode (`--headless`) and `run()`
//! * `gui`           the Tauri window, tray and single-instance guard (Windows and macOS builds only)

pub mod app;
pub mod cli;
pub mod crew_api;
pub mod crew_identity;
pub mod entry;
pub mod i18n;
#[cfg(any(windows, target_os = "macos"))]
pub mod gui;
pub mod link;
pub mod log;
pub mod protocol;
pub mod settings;
pub mod theme;
pub mod transport;
pub mod watch;
pub mod wifi;

pub use entry::run;

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc;
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;

use crew_api::CrewApiClient;
use link::{LinkParams, SharedStatus, Status};
use log::LogHub;

/// A running Companion: the Crew event thread and the link thread.
pub struct Running {
    stop: Arc<AtomicBool>,
    threads: Vec<JoinHandle<()>>,
    pub hub: LogHub,
    pub status: SharedStatus,
}

pub type Opener = Box<dyn FnMut() -> std::io::Result<Box<dyn transport::Transport>> + Send>;

/// Start the Crew event stream and the link loop.
pub fn start(client: CrewApiClient, hub: LogHub, params: LinkParams, open: Opener) -> Running {
    start_with_status(client, hub, params, open, Arc::new(Mutex::new(Status::default())))
}

/// Same, with a status object that outlives this run (the window keeps reading it across a reconnect).
pub fn start_with_status(client: CrewApiClient, hub: LogHub, params: LinkParams, open: Opener, status: SharedStatus) -> Running {
    let stop = Arc::new(AtomicBool::new(false));
    let (tx, rx) = mpsc::channel();
    let tx2 = tx.clone();
    let ws = client.start_realtime(stop.clone(), move |ev| {
        let _ = tx.send(ev);
    });
    // Remote Crew instances: read through the same local gateway, polled (the hub has no stream for them). With
    // "include remote" off nothing is started, so the instances API is never requested.
    let remote = params.remote.then(|| {
        client.start_remote_poll(stop.clone(), params.timing, params.hot.clone(), move |ev| {
            let _ = tx2.send(ev);
        })
    });
    // The gateway pushes the full `slots` list as soon as the WebSocket is up, then every change.
    let (h2, s2, stop2) = (hub.clone(), status.clone(), stop.clone());
    let link = std::thread::Builder::new()
        .name("aq-link".into())
        .spawn(move || link::run(params, h2, s2, rx, open, stop2))
        .expect("spawn link thread");
    Running { stop, threads: [Some(ws), remote, Some(link)].into_iter().flatten().collect(), hub, status }
}

impl Running {
    pub fn stop(&mut self) {
        self.stop.store(true, Ordering::Release);
        for t in self.threads.drain(..) {
            let _ = t.join();
        }
    }
}

impl Drop for Running {
    fn drop(&mut self) {
        self.stop();
    }
}
