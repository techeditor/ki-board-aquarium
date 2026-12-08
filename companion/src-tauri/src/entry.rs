//! `run()`: what `main` calls. Command line handling, the terminal-only mode and the choice of the window.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::Receiver;
use std::sync::Arc;
use std::time::Duration;

use crate::app::{AppCore, Cmd};
use crate::cli::{self, Opts, Parsed};
use crate::crew_api::{CrewApiClient, CrewApiConfig};
use crate::log::{Cat, CatSet, LogHub};
use crate::settings::{self, Config, SlotCfg, WatchRef};
use crate::{protocol, transport};

/// The program. Returns the process exit code.
pub fn run() -> i32 {
    let o = match cli::parse(std::env::args().skip(1)) {
        Ok(Parsed::Help) => {
            print!("{}", cli::HELP);
            return 0;
        }
        Ok(Parsed::Version) => {
            println!("aquarium-companion {}", env!("CARGO_PKG_VERSION"));
            return 0;
        }
        Ok(Parsed::Run(o)) => o,
        Err(e) => {
            eprintln!("错误：{e}");
            return 2;
        }
    };
    if o.list_ports {
        for (n, d) in transport::usb_ports() {
            println!("{n}\t{d}");
        }
        return 0;
    }
    if o.list_sessions {
        return list_sessions();
    }
    if o.test_baud {
        return test_baud(&o);
    }
    if o.headless {
        return headless(&o);
    }
    window(o)
}

#[cfg(any(windows, target_os = "macos"))]
fn window(o: Opts) -> i32 {
    crate::gui::run(o)
}

/// The dev machine (Linux) has no window build: it runs the terminal mode.
#[cfg(not(any(windows, target_os = "macos")))]
fn window(o: Opts) -> i32 {
    eprintln!("提示：这个平台没有窗口版（窗口只在 Windows 和 macOS 上构建），改用 --headless 终端模式运行。");
    headless(&o)
}

fn new_hub_and_client() -> Result<(LogHub, CrewApiClient), String> {
    let hub = LogHub::new(5000);
    let client = CrewApiClient::new(CrewApiConfig::from_env(), hub.clone()).map_err(|e| e.to_string())?;
    Ok((hub, client))
}

/// `--test-baud`: the serial rate self-test (theme::baud_test) on the board's own port, one line per rate.
fn test_baud(o: &Opts) -> i32 {
    let (Some(slot), true) = (o.slot, o.yes) else {
        eprintln!("错误：--test-baud 会擦掉所选槽位里的主题（和删除一样），需要同时给 --slot A|B 和 --yes。");
        return 2;
    };
    let name = match o.port.clone().map_or_else(|| transport::find_board(115200), Ok) {
        Ok(n) => n,
        Err(e) => {
            eprintln!("错误：没找到摸鱼的串口：{e}（Companion 窗口开着会占住串口，先退出它；或用 --port 指定）。");
            return 1;
        }
    };
    let mut tr = match transport::SerialTransport::open(&name, 115200) {
        Ok(t) => t,
        Err(e) => {
            eprintln!("错误：打不开 {name}：{e}（Companion 窗口开着？先退出它）");
            return 1;
        }
    };
    println!("在 {name} 上自检，槽位 {}（会擦掉它里面的主题）。每档：发 theme_baud，等 theme_baud_ok，等 250 ms，PC 切波特率，最多发 4 次探测帧。", if slot == 1 { "A" } else { "B" });
    let r = crate::theme::baud_test(&mut tr, slot, &[921_600, 460_800, 230_400], Default::default(), &mut |m| println!("  {m}"));
    match r {
        Ok(v) => {
            println!("结果：");
            for (b, r) in &v {
                match r {
                    Ok(()) => println!("  {b:>7}  通过"),
                    Err(why) => println!("  {b:>7}  失败：{why}"),
                }
            }
            if v.iter().any(|(_, r)| r.is_ok()) { 0 } else { 1 }
        }
        Err(e) => {
            eprintln!("错误：{e}（板子要运行固件 0.4.0 及以上的摸鱼）");
            1
        }
    }
}

fn list_sessions() -> i32 {
    let (_hub, client) = match new_hub_and_client() {
        Ok(v) => v,
        Err(e) => {
            eprintln!("错误：{e}");
            return 1;
        }
    };
    match client.list_slots() {
        Ok(v) => {
            for (i, s) in v.iter().enumerate() {
                let st = if s.pending_approval || s.needs_input || s.waiting_for_input { "waiting" } else if s.running { "running" } else { "idle" };
                println!("{i}\t{st}\t{}\t{}", s.key, protocol::sanitize(&s.title, protocol::TITLE_MAX));
            }
            0
        }
        Err(e) => {
            eprintln!("错误：{e}");
            1
        }
    }
}

/// Everything both modes need: the log hub, the Crew client, the settings (window mode starts from the saved ones,
/// terminal mode only from its arguments) and the core object the engine and the window share.
pub fn bootstrap(o: &Opts, gui: bool) -> Result<(Arc<AppCore>, Receiver<Cmd>), String> {
    let (hub, client) = new_hub_and_client()?;
    let cfg_path = settings::config_path();
    let mut cfg = Config::default();
    if gui {
        cfg = settings::load(&cfg_path).unwrap_or_else(|e| {
            hub.log(Cat::App, &format!("config file ignored, using defaults: {e}"));
            Config::default()
        });
    }
    if let Some(p) = &o.port {
        cfg.serial = p.clone();
    }
    if !o.watch.is_empty() {
        // --watch: those sessions are fixed in the first slots, the other slots are off (this run only)
        cfg.slots = (0..protocol::SLOTS).map(|i| o.watch.get(i).map_or(SlotCfg::Off, |k| SlotCfg::Fixed(WatchRef::local(k)))).collect();
    }
    if o.no_board_raw {
        cfg.board_raw = false;
    }
    crate::i18n::set_lang(crate::i18n::Lang::parse(&cfg.lang).unwrap_or(crate::i18n::Lang::Zh));
    hub.set_board_raw(cfg.board_raw);
    client.set_identity_verbose(o.verbose >= 2);
    let log_file = o.log_file.clone().or_else(|| (gui && cfg.log_file).then(settings::log_file_path));
    if let Some(p) = &log_file {
        hub.set_file(p.clone()).map_err(|e| format!("打不开日志文件 {}：{e}", p.display()))?;
    }
    if o.headless || o.verbose > 0 {
        hub.set_echo(Some(match o.verbose {
            0 => CatSet::parse("crew,app"),
            1 => CatSet::parse("crew,app,tx,rx"),
            _ => CatSet::ALL,
        }));
    }
    hub.log(Cat::App, &format!("aquarium-companion {} started", env!("CARGO_PKG_VERSION")));
    Ok(AppCore::new(
        hub,
        client,
        cfg,
        cfg_path,
        settings::log_file_path(),
        settings::config_dir(),
        transport::usb_ports,
        o.baud.unwrap_or(115200),
    ))
}

/// No window: run in the terminal until Ctrl+C.
fn headless(o: &Opts) -> i32 {
    let (core, rx) = match bootstrap(o, false) {
        Ok(v) => v,
        Err(e) => {
            eprintln!("错误：{e}");
            return 1;
        }
    };
    core.start_engine(rx);
    let stop = Arc::new(AtomicBool::new(false));
    let s2 = stop.clone();
    let _ = ctrlc::set_handler(move || s2.store(true, Ordering::Release));
    while !stop.load(Ordering::Acquire) {
        std::thread::sleep(Duration::from_millis(200));
    }
    core.shutdown(); // releases the serial port
    0
}
