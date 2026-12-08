//! End to end on the dev machine: a mock Kiro Crew gateway (HTTP + WebSocket on 127.0.0.1) and a pseudo serial port (pty)
//! with a small board simulator on the other end. The real `.local_secret` is never touched: the mock reads its own
//! secret from a temp directory.
#![cfg(unix)]

use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::os::fd::{FromRawFd, RawFd};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use aquarium_companion::crew_api::{CrewApiClient, CrewApiConfig, RemoteTiming};
use aquarium_companion::crew_identity::{Listener, ListenerQuery, OwnerId};
use aquarium_companion::link::{CrewConn, LinkParams};
use aquarium_companion::settings::{SlotCfg, WatchRef};
use aquarium_companion::log::{CatSet, LogHub};
use aquarium_companion::protocol;
use aquarium_companion::transport::{SerialTransport, Transport};
use aquarium_companion::app::AppCore;
use aquarium_companion::{start, start_with_status, Opener};
use tungstenite::handshake::server::{Request, Response};
use tungstenite::Message;

const SECRET: &str = "MOCK-LOCAL-SECRET-123456";
const LINK: &str = "LINK-TOKEN-xyz123";
const SESSION: &str = "SESSION-TOKEN-abc789";

// ------------------------------------------------------------------ mock gateway

#[derive(Default)]
struct Mock {
    token_hits: AtomicUsize,
    slot_hits: AtomicUsize,
    stop: AtomicBool,
    queue: Mutex<Vec<String>>,
    /// `GET /api/instances` answer (status, body); `None` = no instances.
    instances: Mutex<Option<(u16, String)>>,
    /// `GET /api/instances/<id>/chat-slots` answers by instance id.
    remote: Mutex<std::collections::HashMap<String, (u16, String)>>,
    /// `GET /api/instances/versions` answer body; `None` = 404.
    versions: Mutex<Option<String>>,
    /// Every plain request the gateway saw: `METHOD path` (no query).
    seen: Mutex<Vec<String>>,
    /// The next authenticated request gets a 401 (the owner session token expired).
    expire_once: AtomicBool,
    /// `GET /api/dashboard/branding` answer body; `None` = the route is refused.
    branding: Mutex<Option<String>>,
}

/// The "forwarded port" of a remote instance: a listener that counts connections. The Companion must never open one.
fn start_forward_port(hits: Arc<AtomicUsize>, stop: Arc<AtomicBool>) -> u16 {
    let l = TcpListener::bind("127.0.0.1:0").unwrap();
    let port = l.local_addr().unwrap().port();
    l.set_nonblocking(true).unwrap();
    thread::spawn(move || {
        while !stop.load(Ordering::Acquire) {
            match l.accept() {
                Ok(_) => {
                    hits.fetch_add(1, Ordering::SeqCst);
                }
                Err(_) => thread::sleep(Duration::from_millis(10)),
            }
        }
    });
    port
}

fn start_gateway(mock: Arc<Mock>) -> u16 {
    let l = TcpListener::bind("127.0.0.1:0").unwrap();
    let port = l.local_addr().unwrap().port();
    l.set_nonblocking(true).unwrap();
    thread::spawn(move || {
        while !mock.stop.load(Ordering::Acquire) {
            match l.accept() {
                Ok((s, _)) => {
                    let m = mock.clone();
                    thread::spawn(move || serve(s, m, port));
                }
                Err(_) => thread::sleep(Duration::from_millis(10)),
            }
        }
    });
    port
}

fn slots_json() -> String {
    r#"[{"key":"sess-a","title":"build the thing","running":true,"last_message":"SECRET BODY TEXT"},
        {"key":"sess-b","title":"notes","running":false,"waiting_for_input":true},
        {"key":"sess-w","title":"worker","running":true,"mate_root":"bot"}]"#
        .to_string()
}

fn serve(mut s: TcpStream, mock: Arc<Mock>, port: u16) {
    s.set_nonblocking(false).unwrap();
    let mut head = Vec::new();
    for _ in 0..200 {
        let mut b = [0u8; 4096];
        let n = s.peek(&mut b).unwrap_or(0);
        head = b[..n].to_vec();
        if head.windows(4).any(|w| w == b"\r\n\r\n") {
            break;
        }
        thread::sleep(Duration::from_millis(5));
    }
    let text = String::from_utf8_lossy(&head).to_string();
    let first = text.lines().next().unwrap_or("").to_string();
    let cookie_ok = text.contains(&format!("mc_token_{port}={SESSION}"));
    // the session token expired: 401, and the client must mint a new one
    let expired = cookie_ok && !first.starts_with("GET /api/ws") && mock.expire_once.swap(false, Ordering::SeqCst);
    mock.seen.lock().unwrap().push(first.split('?').next().unwrap_or("").replace(" HTTP/1.1", ""));
    if first.starts_with("GET /api/ws") {
        if !cookie_ok {
            let _ = s.write_all(b"HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n");
            return;
        }
        let cb = move |req: &Request, resp: Response| {
            assert!(req.headers().get("origin").is_some());
            Ok(resp)
        };
        let Ok(mut ws) = tungstenite::accept_hdr(s, cb) else { return };
        ws.get_mut().set_read_timeout(Some(Duration::from_millis(30))).unwrap();
        let _ = ws.send(Message::text(format!("{{\"type\":\"slots\",\"data\":{}}}", slots_json())));
        while !mock.stop.load(Ordering::Acquire) {
            let q: Vec<String> = std::mem::take(&mut *mock.queue.lock().unwrap());
            for f in q {
                if ws.send(Message::text(f)).is_err() {
                    return;
                }
            }
            match ws.read() {
                Ok(_) => {}
                Err(tungstenite::Error::Io(e)) if matches!(e.kind(), std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut) => {}
                Err(_) => return,
            }
        }
        return;
    }
    // plain HTTP: consume the head we peeked
    let mut sink = vec![0u8; head.len()];
    s.read_exact(&mut sink).unwrap();
    let reply = |code: &str, extra: &str, body: &str| format!("HTTP/1.1 {code}\r\n{extra}Content-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}", body.len());
    let out = if expired {
        reply("401 Unauthorized", "", "{}")
    } else if first.starts_with("GET /api/token/local") {
        mock.token_hits.fetch_add(1, Ordering::SeqCst);
        if text.contains(&format!("x-local-secret: {SECRET}")) || text.contains(&format!("X-Local-Secret: {SECRET}")) {
            reply("200 OK", "", &format!("{{\"token\":\"{LINK}\",\"expires_in\":300}}"))
        } else {
            reply("403 Forbidden", "", "{}")
        }
    } else if first.starts_with("GET /api/version") && first.contains(&format!("token={LINK}")) {
        reply("200 OK", &format!("Set-Cookie: mc_token_{port}={SESSION}; Path=/; HttpOnly\r\n"), "{}")
    } else if first.starts_with("GET /api/version") && cookie_ok {
        reply("200 OK", "", "{\"version\":\"0.14.2\"}")
    } else if first.starts_with("GET /api/dashboard/branding") && cookie_ok && mock.branding.lock().unwrap().is_some() {
        reply("200 OK", "", &mock.branding.lock().unwrap().clone().unwrap_or_default())
    } else if first.starts_with("GET /api/instances/versions") && cookie_ok {
        match mock.versions.lock().unwrap().clone() {
            Some(body) => reply("200 OK", "", &body),
            None => reply("404 Not Found", "", "{}"),
        }
    } else if first.starts_with("GET /api/instances/") && first.contains("/chat-slots") && cookie_ok {
        let id = first.trim_start_matches("GET /api/instances/").split('/').next().unwrap_or("").to_string();
        match mock.remote.lock().unwrap().get(&id) {
            Some((code, body)) => reply(code_line(*code), "", body),
            None => reply("404 Not Found", "", "{\"code\":\"instance_not_found\"}"),
        }
    } else if first.starts_with("GET /api/instances ") && cookie_ok {
        match mock.instances.lock().unwrap().clone() {
            Some((code, body)) => reply(code_line(code), "", &body),
            None => reply("200 OK", "", "{\"active\":true,\"instances\":[]}"),
        }
    } else if first.starts_with("GET /api/chat/slots") && cookie_ok {
        mock.slot_hits.fetch_add(1, Ordering::SeqCst);
        reply("200 OK", "", &slots_json())
    } else {
        reply("403 Forbidden", "", "{}")
    };
    let _ = s.write_all(out.as_bytes());
}

fn code_line(code: u16) -> &'static str {
    match code {
        200 => "200 OK",
        403 => "403 Forbidden",
        404 => "404 Not Found",
        502 => "502 Bad Gateway",
        _ => "503 Service Unavailable",
    }
}

struct AllowQuery(PathBuf);
impl ListenerQuery for AllowQuery {
    fn listeners(&self, _port: u16) -> Result<Vec<Listener>, String> {
        Ok(vec![Listener { pid: 42, owner: OwnerId("u".into()), exe: self.0.join("crew-python").join("bin").join("python3") }])
    }
    fn current_user(&self) -> Result<OwnerId, String> {
        Ok(OwnerId("u".into()))
    }
}

struct DenyQuery;
impl ListenerQuery for DenyQuery {
    fn listeners(&self, _port: u16) -> Result<Vec<Listener>, String> {
        Ok(vec![Listener { pid: 66, owner: OwnerId("u".into()), exe: PathBuf::from("/tmp/evil/python3") }])
    }
    fn current_user(&self) -> Result<OwnerId, String> {
        Ok(OwnerId("u".into()))
    }
}

fn temp_home(name: &str) -> (PathBuf, PathBuf) {
    let root = std::env::temp_dir().join(format!("aq-e2e-{name}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&root);
    let crew = root.join(".kiro").join("crew");
    std::fs::create_dir_all(&crew).unwrap();
    let f = crew.join(".local_secret");
    std::fs::write(&f, SECRET).unwrap();
    use std::os::unix::fs::PermissionsExt;
    std::fs::set_permissions(&f, std::fs::Permissions::from_mode(0o600)).unwrap();
    (root.join(".kiro"), crew)
}

// ------------------------------------------------------------------ pseudo serial port and board

struct Pty {
    master: std::fs::File,
    _slave: std::fs::File,
    path: String,
}

fn open_pty() -> Pty {
    let (mut m, mut s): (RawFd, RawFd) = (0, 0);
    let mut name = [0 as libc::c_char; 128];
    // SAFETY: plain libc calls with valid out pointers.
    unsafe {
        assert_eq!(libc::openpty(&mut m, &mut s, name.as_mut_ptr(), std::ptr::null_mut(), std::ptr::null_mut()), 0);
        let mut t: libc::termios = std::mem::zeroed();
        libc::tcgetattr(s, &mut t);
        libc::cfmakeraw(&mut t);
        libc::tcsetattr(s, libc::TCSANOW, &t);
        let path = std::ffi::CStr::from_ptr(name.as_ptr()).to_string_lossy().into_owned();
        Pty { master: std::fs::File::from_raw_fd(m), _slave: std::fs::File::from_raw_fd(s), path }
    }
}

/// The board: answers like firmware/aquarium/src/aq_crew.c and keeps what it was told.
struct Board {
    master: std::fs::File,
    buf: Vec<u8>,
    crew_on: bool,
    seq: u32,
    rev: u32,
    states: [String; 6],
    titles: [String; 6],
    tools: [String; 6],
    state_frames: usize,
    pings: usize,
    all_frames: Vec<String>,
    last_poll: Option<Instant>,
    /// answer hello with a theme_info frame even with the Crew switch off
    theme_on_hello: bool,
    /// The board's themes: the one in use (0 built-in, 1, 2) and whether slot A and B hold a pack.
    th_active: u8,
    th_slots: [bool; 2],
    /// a 0.4.2 board: the firmware version it reports, and the Wi-Fi command answers (see `wifi_line`)
    fw: String,
    wifi: Option<WifiBoard>,
}

/// What the 0.4.2 firmware keeps for the Wi-Fi commands (aq_nettime.c, tuya_app_main.c).
#[derive(Default)]
struct WifiBoard {
    saved: Vec<String>,
    /// The (ssid, password) of every WIFIJOIN, decoded the way the firmware does.
    joins: Vec<(String, String)>,
    /// How the next join ends: 0 ok, 1 wrong password, 2 not found.
    next_reason: u8,
    busy_until: Option<Instant>,
    last_ssid: String,
    reason: u8,
    scans: usize,
}

impl Board {
    fn new(master: std::fs::File, crew_on: bool) -> Board {
        master.set_nonblocking_compat();
        Board { master, buf: vec![], crew_on, seq: 0, rev: 0, states: Default::default(), titles: Default::default(), tools: Default::default(), state_frames: 0, pings: 0, all_frames: vec![], last_poll: None, theme_on_hello: false, th_active: 2, th_slots: [false, true], fw: "0.3.0".into(), wifi: None }
    }

    /// theme_info and one theme_slot per slot, as the firmware sends them (th_send_info).
    fn theme_frames(&mut self) {
        let (zh, en, tc) = match self.th_active {
            0 => ("经典", "Classic", "FF9640,2F78EB,AAE65A,F06EC8,3CDCB4,9B7BFF"),
            _ => ("锦鲤池", "Koi Pond", "112233,445566,778899,AABBCC,DDEEFF,0A0B0C"),
        };
        let r = self.frame("theme_info", &format!("\"active\":{},\"zh\":\"{zh}\",\"en\":\"{en}\",\"tc\":\"{tc}\",\"max\":1503232", self.th_active));
        self.write(&r);
        for s in 1..=2usize {
            let p = if self.th_slots[s - 1] {
                format!("\"slot\":{s},\"st\":\"ok\",\"zh\":\"锦鲤池\",\"en\":\"Koi Pond\",\"au\":\"Ann\",\"tc\":\"112233,445566,778899,AABBCC,DDEEFF,0A0B0C\",\"id\":\"0000ABCD\"")
            } else {
                format!("\"slot\":{s},\"st\":\"empty\",\"zh\":\"\",\"en\":\"\",\"tc\":\"\",\"id\":\"00000000\"")
            };
            let r = self.frame("theme_slot", &p);
            self.write(&r);
        }
    }

    fn write(&mut self, s: &str) {
        self.master.write_all(s.as_bytes()).unwrap();
    }

    fn frame(&mut self, ty: &str, payload: &str) -> String {
        self.seq += 1;
        protocol::seal(&format!("{{\"v\":1,\"seq\":{},\"type\":\"{ty}\",\"payload\":{{{payload}}}}}", self.seq))
    }

    /// Read what the Companion sent and answer it, like the 0.3.6 firmware (tuya_app_main.c cmd_poll): one pass every
    /// 50 ms, each pass handles at most 8 lines, the UART is read in 128-byte chunks and the bytes after a line end stay
    /// for the next line.
    fn pump(&mut self) {
        if !self.last_poll.is_none_or(|t| t.elapsed() >= Duration::from_millis(50)) {
            return;
        }
        self.last_poll = Some(Instant::now());
        let mut lines: Vec<String> = Vec::new();
        for _ in 0..8 {
            while !self.buf.contains(&b'\n') {
                let mut b = [0u8; 128];
                match self.master.read(&mut b) {
                    Ok(n) if n > 0 => self.buf.extend_from_slice(&b[..n]),
                    _ => break,
                }
            }
            let Some(i) = self.buf.iter().position(|c| *c == b'\n') else { break };
            lines.push(String::from_utf8_lossy(&self.buf.drain(..=i).collect::<Vec<u8>>()).trim().to_string());
        }
        for line in lines {
            if line.is_empty() {
                continue;
            }
            self.all_frames.push(line.clone());
            if let Some(n) = line.strip_prefix("THEMEDEL ") {
                // the firmware: an unknown slot is refused, the slot in use goes back to the built-in theme, then its header is erased
                if let Some(s) = n.parse::<usize>().ok().filter(|s| (1..=2).contains(s)) {
                    if self.th_active as usize == s {
                        self.th_active = 0;
                    }
                    self.th_slots[s - 1] = false;
                }
                self.theme_frames();
                continue;
            }
            if let Some(n) = line.strip_prefix("THEME ") {
                let n: usize = n.parse().unwrap_or(9);
                if n == 0 || (n <= 2 && self.th_slots[n - 1]) {
                    self.th_active = n as u8; // an empty slot: the board stays on what it had
                }
                self.theme_frames();
                continue;
            }
            if self.wifi.is_some() && line.starts_with("WIFI") {
                self.wifi_line(&line);
                continue;
            }
            let Some((json, hex)) = line.rsplit_once('*') else { continue };
            assert_eq!(u8::from_str_radix(hex, 16).unwrap(), protocol::xor(json.as_bytes()), "checksum of {line}");
            assert!(line.len() <= protocol::FRAME_MAX, "frame too long for the board: {line}");
            let v: serde_json::Value = serde_json::from_str(json).unwrap();
            let p = &v["payload"];
            match v["type"].as_str().unwrap() {
                "hello" => {
                    let r = self.frame("hello_ack", &format!("\"fw\":\"{}\",\"crew\":{},\"slots\":6,\"proto\":1", self.fw, self.crew_on as u8));
                    self.write(&r);
                    if self.crew_on || self.theme_on_hello {
                        self.theme_frames();
                    }
                }
                "state" if self.crew_on => {
                    let i = p["slot"].as_u64().unwrap() as usize;
                    self.states[i] = p["st"].as_str().unwrap().into();
                    self.titles[i] = p["title"].as_str().unwrap().into();
                    self.tools[i] = p["tool"].as_str().unwrap().into();
                    self.rev = p["rev"].as_u64().unwrap() as u32;
                    self.state_frames += 1;
                    let r = self.frame("pong", &format!("\"rev\":{},\"up\":1000,\"alert\":0,\"conn\":1", self.rev));
                    self.write(&r);
                }
                "ping" if self.crew_on => {
                    self.pings += 1;
                    let r = self.frame("pong", &format!("\"rev\":{},\"up\":1000,\"alert\":0,\"conn\":1", self.rev));
                    self.write(&r);
                }
                _ => {}
            }
        }
    }
}

impl Board {
    /// The answers of firmware 0.4.2 to the Wi-Fi commands, in the format of docs/crew-link-protocol.md.
    fn wifi_line(&mut self, line: &str) {
        use aquarium_companion::wifi::{hex, unhex};
        let mut out = String::new();
        let w = self.wifi.as_mut().unwrap();
        let busy = w.busy_until.is_some_and(|t| Instant::now() < t);
        let mut it = line.split(' ');
        match it.next().unwrap() {
            "WIFI" => out = format!("#WSTAT,link=0,busy={},phase={},reason={},ssid={},rssi=0,ip=,saved={},max=8,last_sync=0,syncs=0,fails=0,state=1\n", busy as u8, if busy { 2 } else { 0 }, if busy { 0 } else { w.reason }, hex(w.last_ssid.as_bytes()), w.saved.len()),
            "WIFILIST" => {
                out = format!("#WLIST,count={},max=8\n", w.saved.len());
                for (i, s) in w.saved.iter().enumerate() {
                    out += &format!("#WLIST,{},{}\n", i + 1, hex(s.as_bytes()));
                }
            }
            "WIFISCAN" => {
                w.scans += 1;
                out = format!("#WSCAN,start,rt=0\n#WSCAN,begin,n=2\n#WSCAN,ap,{},-48,11,1,{}\n#WSCAN,ap,{},-71,1,0,0\n#WSCAN,end\n", hex("咖啡 店".as_bytes()), w.saved.iter().any(|s| s == "咖啡 店") as u8, hex(b"open-net"));
            }
            "WIFIJOIN" => {
                let (a, b) = (it.next().unwrap_or(""), it.next().unwrap_or("-"));
                let ssid = String::from_utf8(unhex(a).unwrap()).unwrap();
                let pass = if b == "-" { String::new() } else { String::from_utf8(unhex(b).unwrap()).unwrap() };
                w.joins.push((ssid.clone(), pass));
                w.reason = w.next_reason;
                w.last_ssid = ssid.clone();
                if w.reason == 0 && !w.saved.contains(&ssid) {
                    w.saved.insert(0, ssid);
                }
                w.busy_until = Some(Instant::now() + Duration::from_millis(1200));
                out = "#WIFIJOIN,rt=0\n".into();
            }
            "WIFIDEL" => {
                let n: usize = it.next().unwrap_or("0").parse().unwrap_or(0);
                if n >= 1 && n <= w.saved.len() {
                    w.saved.remove(n - 1);
                }
                out = format!("#WIFIDEL,{n},rt=0\n");
            }
            "WIFIFORGET" => {
                w.saved.clear();
                out = "#WIFIFORGET,rt=0\n".into();
            }
            _ => {}
        }
        self.write(&out);
    }
}

trait NonBlock {
    fn set_nonblocking_compat(&self);
}
impl NonBlock for std::fs::File {
    fn set_nonblocking_compat(&self) {
        use std::os::fd::AsRawFd;
        // SAFETY: fcntl on a valid fd.
        unsafe {
            let fl = libc::fcntl(self.as_raw_fd(), libc::F_GETFL);
            libc::fcntl(self.as_raw_fd(), libc::F_SETFL, fl | libc::O_NONBLOCK);
        }
    }
}

fn wait_for(what: &str, secs: u64, board: &mut Board, mut f: impl FnMut(&mut Board) -> bool) {
    let end = Instant::now() + Duration::from_secs(secs);
    while Instant::now() < end {
        board.pump();
        if f(board) {
            return;
        }
        thread::sleep(Duration::from_millis(20));
    }
    panic!("timeout waiting for {what}; frames so far: {:#?}", board.all_frames);
}

fn opener(path: String) -> Opener {
    Box::new(move || Ok(Box::new(SerialTransport::open(&path, 115200)?) as Box<dyn Transport>))
}

fn client(crew_home: PathBuf, port: u16, hub: &LogHub, allow: bool, root: PathBuf) -> CrewApiClient {
    let c = CrewApiClient::new(CrewApiConfig::new(port, crew_home), hub.clone()).unwrap();
    if allow {
        c.with_identity_query(Arc::new(AllowQuery(root)))
    } else {
        c.with_identity_query(Arc::new(DenyQuery))
    }
}

// ------------------------------------------------------------------ the tests

#[test]
fn six_states_flow_from_the_gateway_to_the_board_and_back() {
    let (kiro_root, crew_home) = temp_home("flow");
    let mock = Arc::new(Mock::default());
    let port = start_gateway(mock.clone());
    let pty = open_pty();
    let hub = LogHub::new(2000);
    let c = client(crew_home, port, &hub, true, kiro_root.clone());
    let mut running = start(c, hub.clone(), LinkParams::default(), opener(pty.path.clone()));
    let mut board = Board::new(pty.master.try_clone().unwrap(), true);

    // the first snapshot: the worker session is left out, a (running) takes slot 0, b (idle) slot 1
    wait_for("running + idle slots", 15, &mut board, |b| b.states[0] == "running" && b.states[1] == "idle" && b.states[2] == "off");
    assert_eq!(board.titles[0], "build the thing");
    assert_eq!(board.states[2], "off");
    assert_eq!(mock.token_hits.load(Ordering::SeqCst) >= 1, true);

    // a tool starts
    mock.queue.lock().unwrap().push(r#"{"type":"tool_call","data":{"slot":"sess-a","tool":"fs_write","input_preview":"SECRET INPUT"}}"#.into());
    wait_for("tool", 10, &mut board, |b| b.states[0] == "tool" && b.tools[0] == "fs_write");

    // waiting for the user, then an error, then done
    mock.queue.lock().unwrap().push(r#"{"type":"slots","data":[{"key":"sess-a","title":"build the thing","running":true,"pending_approval":true},{"key":"sess-b","title":"notes"}]}"#.into());
    wait_for("waiting", 10, &mut board, |b| b.states[0] == "waiting");
    mock.queue.lock().unwrap().push(r#"{"type":"slots","data":[{"key":"sess-a","title":"build the thing","running":true},{"key":"sess-b","title":"notes"}]}"#.into());
    mock.queue.lock().unwrap().push(r#"{"type":"chat_message","data":{"slot":"sess-b","role":"error","content":"SECRET ERROR BODY"}}"#.into());
    wait_for("error", 10, &mut board, |b| b.states[1] == "error");
    mock.queue.lock().unwrap().push(r#"{"type":"slots","data":[{"key":"sess-a","title":"build the thing","running":false},{"key":"sess-b","title":"notes"}]}"#.into());
    wait_for("done", 10, &mut board, |b| b.states[0] == "done");

    // the board says "got it": the Companion logs it and counts it, and sends nothing to Kiro Crew (the mock has no POST route)
    let ack = board.frame("ack", "\"slot\":255,\"why\":\"knob\"");
    board.write(&ack);
    board.write("#M,123,40,12,0,0,5,0,0,0,0,0\n#KIROCODE,hz1=2000,hz2=2600,ok=1\n");
    let end = Instant::now() + Duration::from_secs(10);
    while Instant::now() < end && running.status.lock().unwrap().acks == 0 {
        board.pump();
        thread::sleep(Duration::from_millis(20));
    }
    thread::sleep(Duration::from_millis(300));
    {
        let s = running.status.lock().unwrap();
        assert_eq!(s.acks, 1);
        assert!(s.board_linked && s.board_crew_on == Some(true) && s.crew == CrewConn::Connected);
        assert!(s.tx > 3 && s.rx > 3);
    }

    // the log has all four sources, and no secret or message body
    let all = hub.export(CatSet::ALL);
    for must in ["identity check ok", "Kiro Crew connected", "slot 0 (#FF9640): ", "board acknowledged all alerts", "#KIROCODE", "#M,123", "state slot 0", "pong"] {
        assert!(all.contains(must), "log lacks {must:?}:\n{all}");
    }
    for never in [SECRET, LINK, SESSION, "SECRET BODY", "SECRET INPUT", "SECRET ERROR", "mc_token_", "sess-a", "sess-b"] {
        assert!(!all.contains(never), "log leaks {never:?}:\n{all}");
    }
    // the filters: crew only, and the raw board lines switched off
    assert!(hub.export(CatSet::parse("crew")).lines().all(|l| l.contains("[crew ]")));
    assert!(!hub.export(CatSet::parse("tx")).contains("#M,123"));
    // every frame the board saw is short and carries only the cut title
    assert!(board.all_frames.iter().all(|f| !f.contains("SECRET")));

    // the gateway goes away: the Companion reports it and drops the sessions on the board
    mock.stop.store(true, Ordering::Release);
    wait_for("sessions dropped after the gateway is gone", 20, &mut board, |b| b.states.iter().all(|s| s == "off" || s.is_empty()) && b.states[0] == "off");
    running.stop();
    let _ = std::fs::remove_dir_all(kiro_root.parent().unwrap());
}

#[test]
fn a_board_with_the_switch_off_gets_no_state_frames() {
    let (kiro_root, crew_home) = temp_home("off");
    let mock = Arc::new(Mock::default());
    let port = start_gateway(mock.clone());
    let pty = open_pty();
    let hub = LogHub::new(500);
    let c = client(crew_home, port, &hub, true, kiro_root.clone());
    let mut running = start(c, hub.clone(), LinkParams::default(), opener(pty.path.clone()));
    let mut board = Board::new(pty.master.try_clone().unwrap(), false);
    wait_for("hello", 10, &mut board, |b| b.all_frames.iter().any(|f| f.contains("\"type\":\"hello\"")));
    wait_for("the link to know the switch is off", 10, &mut board, |_| running.status.lock().unwrap().board_crew_on == Some(false));
    thread::sleep(Duration::from_millis(800));
    board.pump();
    assert!(board.all_frames.iter().all(|f| !f.contains("\"type\":\"state\"") && !f.contains("\"type\":\"ping\"")), "{:?}", board.all_frames);
    assert!(hub.export(CatSet::ALL).contains("switch is off"));
    mock.stop.store(true, Ordering::Release);
    running.stop();
    let _ = std::fs::remove_dir_all(kiro_root.parent().unwrap());
}

#[test]
fn the_theme_the_board_reports_gives_the_slot_colours_and_a_theme_request_reaches_the_board() {
    let (kiro_root, crew_home) = temp_home("theme");
    let mock = Arc::new(Mock::default());
    let port = start_gateway(mock.clone());
    let pty = open_pty();
    let hub = LogHub::new(500);
    let c = client(crew_home, port, &hub, true, kiro_root.clone());
    let params = LinkParams::default();
    let cmds = params.cmds.clone();
    let mut running = start(c, hub.clone(), params, opener(pty.path.clone()));
    let mut board = Board::new(pty.master.try_clone().unwrap(), false);
    board.theme_on_hello = true;
    wait_for("the theme", 10, &mut board, |_| running.status.lock().unwrap().theme.known);
    {
        let st = running.status.lock().unwrap();
        assert_eq!((st.theme.active, st.theme.name_en.as_str(), st.theme.name_zh.as_str()), (2, "Koi Pond", "锦鲤池"));
        assert_eq!(st.theme.colors, ["#112233", "#445566", "#778899", "#AABBCC", "#DDEEFF", "#0A0B0C"]);
        assert_eq!((st.theme.slots[0].state.as_str(), st.theme.slots[1].state.as_str()), ("empty", "ok"));
        assert_eq!((st.theme.slots[1].name_en.as_str(), st.theme.slots[1].id.as_str(), st.theme.slots[1].colors.len()), ("Koi Pond", "0000ABCD", 6));
        assert_eq!(st.theme.slots[1].author, "Ann");
    }
    // "use theme 1" is the board's own text command THEME 1; slot A is empty, so the board stays on B and the window says it did not switch
    cmds.lock().unwrap().push_back(aquarium_companion::link::LinkCmd::UseTheme(1));
    wait_for("THEME 1", 10, &mut board, |b| b.all_frames.iter().any(|f| f == "THEME 1"));
    wait_for("use failed", 10, &mut board, |_| running.status.lock().unwrap().theme.use_failed);
    assert_eq!(running.status.lock().unwrap().theme.active, 2);
    // the built-in theme: the board reports it, the failure flag is gone
    cmds.lock().unwrap().push_back(aquarium_companion::link::LinkCmd::UseTheme(0));
    wait_for("THEME 0", 10, &mut board, |b| b.all_frames.iter().any(|f| f == "THEME 0"));
    wait_for("built-in in use", 10, &mut board, |_| running.status.lock().unwrap().theme.active == 0);
    {
        let st = running.status.lock().unwrap();
        assert!(!st.theme.use_failed && st.theme.name_en == "Classic");
    }
    // use slot B, then delete it while it is in use: the board falls back to the built-in theme and slot B is empty
    cmds.lock().unwrap().push_back(aquarium_companion::link::LinkCmd::UseTheme(2));
    wait_for("slot B in use", 10, &mut board, |_| running.status.lock().unwrap().theme.active == 2);
    cmds.lock().unwrap().push_back(aquarium_companion::link::LinkCmd::DeleteTheme(2));
    wait_for("THEMEDEL 2", 10, &mut board, |b| b.all_frames.iter().any(|f| f == "THEMEDEL 2"));
    wait_for("slot B empty", 10, &mut board, |_| {
        let st = running.status.lock().unwrap();
        st.theme.slots[1].state == "empty" && st.theme.active == 0
    });
    assert!(hub.export(CatSet::ALL).contains("theme in use: Koi Pond (slot B)"));
    mock.stop.store(true, Ordering::Release);
    running.stop();
    let _ = std::fs::remove_dir_all(kiro_root.parent().unwrap());
}

#[test]
fn after_a_theme_install_the_port_is_opened_again_and_the_board_is_linked_again() {
    // Companion 0.4.6 kept the handle that had changed its rate and flushed it: after an install the board stayed offline.
    // Now the install ends with a fresh handle at 115200 and a fast hello. Here the board ignores the theme frames, so the
    // install fails; theme.rs tests the done, refused and cancelled ends of the protocol itself.
    let (kiro_root, crew_home) = temp_home("reopen");
    let mock = Arc::new(Mock::default());
    let port = start_gateway(mock.clone());
    let pty = open_pty();
    let hub = LogHub::new(2000);
    let c = client(crew_home, port, &hub, true, kiro_root.clone());
    let params = LinkParams { theme_timing: Some(aquarium_companion::theme::Timing { reply: Duration::from_millis(200), ..Default::default() }), fast_bauds: Some(vec![]), ..Default::default() };
    let cmds = params.cmds.clone();
    let mut running = start(c, hub.clone(), params, opener(pty.path.clone()));
    let mut board = Board::new(pty.master.try_clone().unwrap(), false);
    wait_for("linked", 10, &mut board, |_| running.status.lock().unwrap().board_linked);
    let pack = include_bytes!("../../../themes/classic/package/classic.aqtheme").to_vec();
    cmds.lock().unwrap().push_back(aquarium_companion::link::LinkCmd::Install(pack, 1));
    wait_for("the install ends", 10, &mut board, |_| running.status.lock().unwrap().install.phase == "failed");
    wait_for("linked again", 5, &mut board, |_| running.status.lock().unwrap().board_linked);
    let log = hub.export(CatSet::ALL);
    assert!(log.contains("theme install over: serial port closed and opened again at 115200"), "{log}");
    assert!(log.matches("serial port open:").count() >= 2, "{log}");
    mock.stop.store(true, Ordering::Release);
    running.stop();
    let _ = std::fs::remove_dir_all(kiro_root.parent().unwrap());
}

#[test]
fn a_port_that_gets_no_hello_ack_is_closed_and_opened_again_and_links_when_the_board_is_back() {
    // the board restarts (or the driver is stuck) and nothing answers for a while: the Companion does not keep waiting on
    // the same handle, and links as soon as the board answers again
    let (kiro_root, crew_home) = temp_home("watchdog");
    let mock = Arc::new(Mock::default());
    let port = start_gateway(mock.clone());
    let pty = open_pty();
    let hub = LogHub::new(2000);
    let c = client(crew_home, port, &hub, true, kiro_root.clone());
    let mut running = start(c, hub.clone(), LinkParams::default(), opener(pty.path.clone()));
    let mut board = Board::new(pty.master.try_clone().unwrap(), false);
    let end = Instant::now() + Duration::from_secs(14);
    while Instant::now() < end && !hub.export(CatSet::ALL).contains("closing and opening it again") {
        thread::sleep(Duration::from_millis(100)); // the board is silent: no pump
    }
    assert!(hub.export(CatSet::ALL).contains("no hello_ack for 12 s with the port open: closing and opening it again"));
    board.buf.clear();
    wait_for("linked after the reopen", 10, &mut board, |_| running.status.lock().unwrap().board_linked);
    mock.stop.store(true, Ordering::Release);
    running.stop();
    // the port is free again once the Companion stopped: it can be opened at once
    assert!(aquarium_companion::transport::SerialTransport::open(&pty.path, 115_200).is_ok());
    let _ = std::fs::remove_dir_all(kiro_root.parent().unwrap());
}

#[test]
fn a_failed_identity_check_sends_nothing_to_the_listener() {
    let (kiro_root, crew_home) = temp_home("deny");
    let mock = Arc::new(Mock::default());
    let port = start_gateway(mock.clone());
    let pty = open_pty();
    let hub = LogHub::new(500);
    let c = client(crew_home, port, &hub, false, kiro_root.clone());
    let mut running = start(c, hub.clone(), LinkParams::default(), opener(pty.path.clone()));
    let mut board = Board::new(pty.master.try_clone().unwrap(), true);
    wait_for("the identity failure", 15, &mut board, |_| matches!(running.status.lock().unwrap().crew, CrewConn::Error(_)));
    assert_eq!(mock.token_hits.load(Ordering::SeqCst), 0, "the secret must not be sent to an unverified listener");
    assert_eq!(mock.slot_hits.load(Ordering::SeqCst), 0);
    let all = hub.export(CatSet::ALL);
    assert!(all.contains("Crew identity check failed") && !all.contains(SECRET));
    mock.stop.store(true, Ordering::Release);
    running.stop();
    let _ = std::fs::remove_dir_all(kiro_root.parent().unwrap());
}

#[test]
fn idle_sessions_are_idle_a_new_busy_one_enters_a_slot_and_all_frames_reach_the_board() {
    let (kiro_root, crew_home) = temp_home("four");
    let mock = Arc::new(Mock::default());
    let port = start_gateway(mock.clone());
    let pty = open_pty();
    let hub = LogHub::new(1000);
    let c = client(crew_home, port, &hub, true, kiro_root.clone());
    let mut running = start(c, hub.clone(), LinkParams::default(), opener(pty.path.clone()));
    let mut board = Board::new(pty.master.try_clone().unwrap(), true);
    let long = "一个很长的会话标题用来测试四十八字节的上限是否生效啊啊啊啊";
    let idle = |k: &str, title: &str| format!(r#"{{"key":"{k}","title":"{title}","running":false,"waiting_for_input":true}}"#);
    let frame = |rows: &[String]| format!(r#"{{"type":"slots","data":[{}]}}"#, rows.join(","));
    // the first list the gateway pushes is the default one (a running, b idle); replace it with five idle sessions
    wait_for("first frames", 15, &mut board, |b| b.states[0] == "running");
    mock.queue.lock().unwrap().push(frame(&[idle("s1", long), idle("s2", "two"), idle("s3", "three"), idle("s4", "four"), idle("s5", "five")]));
    wait_for("five idle slots", 20, &mut board, |b| b.states[..5].iter().all(|s| s == "idle") && b.titles[..5].iter().all(|t| !t.is_empty()) && b.states[5] == "off");
    // none of them is "waiting for you"; the window keeps the whole title, the board gets at most 48 bytes
    assert!(running.status.lock().unwrap().slots[..5].iter().all(|s| s.0 == protocol::State::Idle));
    assert_eq!(board.titles[0].len(), 48, "{:?}", board.titles);
    assert!(long.starts_with(&board.titles[0]));
    assert!(running.status.lock().unwrap().slots[0].1.len() > 48);
    // the user speaks in the fifth session: it runs and takes a slot
    mock.queue.lock().unwrap().push(frame(&[idle("s1", long), idle("s2", "two"), idle("s3", "three"), idle("s4", "four"), r#"{"key":"s5","title":"five","running":true}"#.to_string()]));
    wait_for("the busy session in a slot", 20, &mut board, |b| b.states.iter().any(|s| s == "running") && b.titles.iter().any(|t| t == "five"));
    assert!(board.states.iter().all(|s| !s.is_empty()));
    mock.stop.store(true, Ordering::Release);
    running.stop();
    let _ = std::fs::remove_dir_all(kiro_root.parent().unwrap());
}

#[test]
fn a_full_resend_of_six_frames_reaches_a_0_3_6_board_at_the_60_ms_gap() {
    let (kiro_root, crew_home) = temp_home("burst");
    let mock = Arc::new(Mock::default());
    let port = start_gateway(mock.clone());
    let pty = open_pty();
    let hub = LogHub::new(1000);
    let c = client(crew_home, port, &hub, true, kiro_root.clone());
    let mut running = start(c, hub.clone(), LinkParams::default(), opener(pty.path.clone()));
    let mut board = Board::new(pty.master.try_clone().unwrap(), true);
    let idle = |k: &str, title: &str| format!(r#"{{"key":"{k}","title":"{title}","running":false}}"#);
    mock.queue.lock().unwrap().push(format!(
        r#"{{"type":"slots","data":[{},{},{},{}]}}"#,
        idle("s1", "一个很长的会话标题用来测试四十八字节的上限"),
        idle("s2", "二"),
        idle("s3", "三"),
        idle("s4", "四")
    ));
    wait_for("four slots", 20, &mut board, |b| b.titles[..4].iter().all(|t| !t.is_empty()) && b.states[..4].iter().all(|s| s == "idle") && b.states[4] == "off" && b.states[5] == "off");
    // the 20 s full re-send (or a re-link) puts all six frames out back to back: the simulated 0.3.6 board (50 ms loop,
    // 128-byte reads, the bytes after a line end kept) gets every one of them, none is cut or lost
    let before = board.state_frames;
    let sent_before = running.status.lock().unwrap().tx;
    // the board's switch goes off and on again: the Companion sends all six slots again
    let off = board.frame("hello_ack", "\"fw\":\"0.3.6\",\"crew\":0,\"slots\":6,\"proto\":1");
    let on = board.frame("hello_ack", "\"fw\":\"0.3.6\",\"crew\":1,\"slots\":6,\"proto\":1");
    board.write(&off);
    board.write(&on);
    wait_for("all six sent again", 15, &mut board, |b| b.state_frames >= before + 6);
    assert!(running.status.lock().unwrap().tx >= sent_before + 6);
    // every state frame the board saw parsed (pump asserts the checksum of each line)
    assert!(board.all_frames.iter().filter(|f| f.contains("\"type\":\"state\"")).count() >= before + 6);
    mock.stop.store(true, Ordering::Release);
    running.stop();
    let _ = std::fs::remove_dir_all(kiro_root.parent().unwrap());
}

// ------------------------------------------------------------------ Remote Crew instances (read through the local gateway)

const REMOTE_TOKEN: &str = "REMOTE-TOKEN-9f8e7d6c";

fn instances_json(fwd: u16, dev_state: &str) -> String {
    format!(
        r#"{{"active":true,"instances":[
        {{"id":"dev","name":"实验机","ssh_host":"h","local_port":{fwd},"token":"{REMOTE_TOKEN}","status":{{"state":"{dev_state}","local_port":{fwd},"remote_port":5476}}}},
        {{"id":"edge","name":"edge-box","status":{{"state":"disconnected"}}}},
        {{"id":"tk","name":"n {REMOTE_TOKEN}","status":{{"state":"disconnected"}}}},
        {{"id":"../evil","name":"evil","status":{{"state":"connected"}}}},
        {{"id":"bad id","name":"bad","status":{{"state":"connected"}}}}]}}"#
    )
}

fn dev_slots() -> String {
    r#"[{"key":"r-1","title":"远程构建","running":true,"row_identity":"dev:r-1","last_turn_ts":"2026-12-05T10:00:00Z"},{"key":"r-2","title":"docs","running":false,"last_turn_ts":"2026-12-05T09:00:00Z"},{"key":"r-3","title":"third","running":false,"last_turn_ts":"2026-12-01T09:00:00Z"}]"#.to_string()
}

/// Short poll intervals so the tests do not wait for the real 3 s / 30 s.
fn fast() -> RemoteTiming {
    RemoteTiming { hot: Duration::from_millis(200), idle: Duration::from_secs(2), max: Duration::from_secs(2) }
}

/// The given sessions fixed in the first slots, the other slots off (so no other session is shown or read).
fn only(watch: Vec<WatchRef>) -> Vec<SlotCfg> {
    (0..protocol::SLOTS).map(|i| watch.get(i).cloned().map_or(SlotCfg::Off, SlotCfg::Fixed)).collect()
}

fn remote_params(slots: Vec<SlotCfg>, prefix: bool) -> LinkParams {
    LinkParams { slots, prefix, remote: true, timing: fast(), ..Default::default() }
}

struct Rig {
    mock: Arc<Mock>,
    running: aquarium_companion::Running,
    board: Board,
    hub: LogHub,
    fwd_hits: Arc<AtomicUsize>,
    root: PathBuf,
    _pty: Pty,
}

fn rig(name: &str, params: LinkParams) -> Rig {
    rig_with(name, params, None)
}

fn rig_with(name: &str, params: LinkParams, branding: Option<&str>) -> Rig {
    let (kiro_root, crew_home) = temp_home(name);
    let mock = Arc::new(Mock::default());
    *mock.branding.lock().unwrap() = branding.map(String::from);
    let port = start_gateway(mock.clone());
    let fwd_hits = Arc::new(AtomicUsize::new(0));
    let fwd = start_forward_port(fwd_hits.clone(), Arc::new(AtomicBool::new(false)));
    *mock.instances.lock().unwrap() = Some((200, instances_json(fwd, "connected")));
    *mock.versions.lock().unwrap() = Some(format!(r#"{{"local_version":"0.14.2","instances":[{{"id":"dev","name":"实验机","version":"0.14.1","behind":true,"error":"","token":"{REMOTE_TOKEN}"}}]}}"#));
    mock.remote.lock().unwrap().insert("dev".into(), (200, dev_slots()));
    let pty = open_pty();
    let hub = LogHub::new(3000);
    let c = client(crew_home, port, &hub, true, kiro_root.clone());
    let running = start(c, hub.clone(), params, opener(pty.path.clone()));
    let board = Board::new(pty.master.try_clone().unwrap(), true);
    Rig { mock, running, board, hub, fwd_hits, root: kiro_root.parent().unwrap().to_path_buf(), _pty: pty }
}

impl Rig {
    fn finish(mut self) {
        self.mock.stop.store(true, Ordering::Release);
        self.running.stop();
        let _ = std::fs::remove_dir_all(&self.root);
    }

    fn count(&self, line: &str) -> usize {
        self.mock.seen.lock().unwrap().iter().filter(|l| l.as_str() == line).count()
    }
}

#[test]
fn remote_sessions_are_picked_across_instances_and_go_offline_with_their_tunnel() {
    let mut r = rig("remote", remote_params(vec![SlotCfg::Auto; protocol::SLOTS], true));
    let status = r.running.status.clone();
    // busy sessions first (this machine's sess-a, the remote r-1; the remote one has the newer turn, so it is slot 0),
    // then the idle ones by newest turn: docs, third (notes has no turn time and is left out)
    wait_for("cross-instance slots", 20, &mut r.board, |b| b.titles.iter().any(|t| t == "实验机：third") && b.titles.iter().any(|t| t == "build the thing"));
    let at = |b: &Board, t: &str| b.titles.iter().position(|x| x == t).unwrap_or_else(|| panic!("no slot titled {t:?}: {:?}", b.titles));
    let (li, ri) = (at(&r.board, "build the thing"), at(&r.board, "实验机：远程构建"));
    let _ = ri;
    assert_eq!((r.board.states[li].as_str(), r.board.states[ri].as_str()), ("running", "running"));
    assert!(ri < li && li < at(&r.board, "实验机：docs") && at(&r.board, "实验机：docs") < at(&r.board, "实验机：third"), "{:?}", r.board.titles);
    assert!(r.board.titles.iter().all(|t| t.len() <= protocol::TITLE_MAX));
    {
        let s = status.lock().unwrap();
        assert_eq!(s.slot_inst[li], "");
        assert_eq!(s.slot_inst[ri], "实验机");
        assert_eq!(s.gateway_version, "0.14.2");
        let dev = s.remotes.iter().find(|i| i.name == "实验机").unwrap();
        assert!(dev.offline.is_empty() && dev.version == "0.14.1");
        assert!(s.remotes.iter().any(|i| i.name == "edge-box" && !i.offline.is_empty()));
    }

    // the tunnel to the remote drops: its sessions are no longer visible, so their automatic slots go empty (the board gets
    // off); this machine's sessions keep their slots
    r.mock.remote.lock().unwrap().insert("dev".into(), (502, "{}".into()));
    wait_for("remote sessions leave their slots", 20, &mut r.board, |b| !b.titles.iter().any(|t| t.starts_with("实验机：")));
    {
        let s = status.lock().unwrap();
        assert_eq!(s.slots[li].0, protocol::State::Running); // this machine's session did not notice
        assert!(s.slot_inst.iter().all(|i| i.is_empty()));
    }
    assert_eq!((r.board.states[li].as_str(), r.board.titles[li].as_str()), ("running", "build the thing"));
    // it comes back: its sessions take free slots again, no restart needed
    r.mock.remote.lock().unwrap().insert("dev".into(), (200, dev_slots()));
    wait_for("remote back", 25, &mut r.board, |b| b.titles.iter().any(|t| t == "实验机：远程构建"));
    assert_eq!(r.board.states[at(&r.board, "实验机：远程构建")], "running");
    assert_eq!(at(&r.board, "build the thing"), li, "the local session keeps its slot");
    // the instance is disconnected in Kiro Crew: its sessions leave again, no more session reads for it
    *r.mock.instances.lock().unwrap() = Some((200, instances_json(0, "disconnected")));
    wait_for("remote gone by state", 25, &mut r.board, |b| !b.titles.iter().any(|t| t.starts_with("实验机：")));

    // the log names the instance, stays free of tokens
    let all = r.hub.export(CatSet::ALL);
    for must in ["远程实例 实验机：在线", "远程实例 实验机：离线", "slot 0 (#FF9640) @实验机", "隧道状态 disconnected", "Kiro Crew gateway version 0.14.2"] {
        assert!(all.contains(must), "log lacks {must:?}:\n{all}");
    }
    for never in [SECRET, LINK, SESSION, REMOTE_TOKEN, "mc_token_", "r-1", "sess-a"] {
        assert!(!all.contains(never), "log leaks {never:?}:\n{all}");
    }
    // the instance whose NAME carried a token-like value is shown with it blanked
    assert!(all.contains("远程实例 n "), "{all}");
    // nothing but reads on the local gateway; the forwarded port was reported but never opened
    let seen = r.mock.seen.lock().unwrap().clone();
    assert!(seen.iter().all(|l| l.starts_with("GET ")), "{seen:?}");
    assert!(seen.iter().all(|l| !l.contains("/connect") && !l.contains("refresh-token") && !l.contains("embed-token")), "{seen:?}");
    assert_eq!(r.fwd_hits.load(Ordering::SeqCst), 0, "the Companion must not connect to a forwarded port");
    // an instance id that cannot be a URL path segment, and a disconnected instance, are never requested
    assert!(seen.iter().all(|l| !l.contains("evil") && !l.contains("bad") && !l.contains("/edge/") && !l.contains("/tk/")), "{seen:?}");
    assert!(r.count("GET /api/instances/dev/chat-slots") >= 3);
    assert!(r.board.all_frames.iter().all(|f| !f.contains("REMOTE-TOKEN")));
    r.finish();
}

#[test]
fn watched_remote_sessions_are_found_by_instance_id_and_key_and_unreported_instances_are_never_asked() {
    let watch = vec![
        WatchRef { instance: "dev".into(), key: "r-2".into() },
        WatchRef { instance: "edge".into(), key: "x".into() },
        WatchRef { instance: "ghost".into(), key: "k".into() },
        WatchRef::local("sess-b"),
    ];
    let mut r = rig("watched", remote_params(only(watch), true));
    let status = r.running.status.clone();
    wait_for("watched slots", 20, &mut r.board, |b| b.titles[0] == "实验机：docs" && b.states[3] == "idle" && b.titles[3] == "notes");
    // edge is disconnected and ghost is not in the gateway's list: both slots are offline, nobody asked for them
    wait_for("offline placeholders", 10, &mut r.board, |_| {
        let s = status.lock().unwrap();
        s.slot_offline[1] && s.slot_offline[2]
    });
    assert_eq!(status.lock().unwrap().slot_inst[1], "edge-box");
    assert_eq!(status.lock().unwrap().slot_inst[2], "ghost");
    let seen = r.mock.seen.lock().unwrap().clone();
    assert!(seen.iter().all(|l| !l.contains("/edge/") && !l.contains("/ghost/")), "{seen:?}");
    // the key is local: the same key on this machine is not the remote one
    assert_eq!(r.board.titles[3], "notes");
    assert_eq!(r.fwd_hits.load(Ordering::SeqCst), 0);
    r.finish();
}

#[test]
fn this_machines_name_is_the_gateways_instance_label_else_the_host_name() {
    // `GET /api/instances` lists only the remote instances; the local name is `instance_label` of `/api/dashboard/branding`
    let mut r = rig_with("lname", remote_params(vec![], true), Some(r#"{"bot_name":"Kiro Crew","instance_label":"Lab box","direct_local":true}"#));
    wait_for("local name", 20, &mut r.board, |_| r.hub.export(CatSet::ALL).contains("本地实例名：Lab box（来源：网关实例标签）"));
    assert_eq!(r.running.status.lock().unwrap().local_name, "Lab box");
    r.finish();
    // an empty label, or a route that is refused: the host name, never a fixed word
    for (n, branding) in [("lname2", Some(r#"{"instance_label":""}"#)), ("lname3", None)] {
        let mut r = rig_with(n, remote_params(vec![], true), branding);
        wait_for("host name", 20, &mut r.board, |_| r.hub.export(CatSet::ALL).contains("来源：主机名"));
        let name = r.running.status.lock().unwrap().local_name.clone();
        assert!(!name.is_empty() && name != "本机" && !name.contains("实验机"), "{name}");
        r.finish();
    }
}

#[test]
fn the_title_prefix_can_be_switched_off() {
    let mut r = rig("noprefix", remote_params(only(vec![WatchRef { instance: "dev".into(), key: "r-1".into() }]), false));
    wait_for("remote slot without prefix", 20, &mut r.board, |b| b.titles[0] == "远程构建");
    r.finish();
}

#[test]
fn an_expired_owner_token_is_minted_again_and_remote_crew_off_leaves_the_local_sessions_alone() {
    let mut r = rig("expire", remote_params(vec![], false));
    wait_for("remote slot", 20, &mut r.board, |b| b.titles.iter().any(|t| t == "远程构建"));
    let mints = r.mock.token_hits.load(Ordering::SeqCst);
    r.mock.expire_once.store(true, Ordering::SeqCst);
    // within a few polls the client has hit the 401, minted a new token and read the remote again
    let end = Instant::now() + Duration::from_secs(15);
    while Instant::now() < end && r.mock.token_hits.load(Ordering::SeqCst) == mints {
        r.board.pump();
        thread::sleep(Duration::from_millis(50));
    }
    assert!(r.mock.token_hits.load(Ordering::SeqCst) > mints, "no new token was minted after the 401");
    wait_for("remote still there", 20, &mut r.board, |b| b.titles.iter().any(|t| t == "远程构建") && b.states.iter().any(|s| s == "running"));
    // Remote Crew is off (403): no remote sessions, this machine's sessions keep working, and it is said once
    *r.mock.instances.lock().unwrap() = Some((403, r#"{"code":"instances_disabled"}"#.into()));
    wait_for("remote gone", 25, &mut r.board, |b| !b.titles.iter().any(|t| t == "远程构建"));
    let li = r.board.titles.iter().position(|t| t == "build the thing").expect("the local session stays");
    assert_eq!(r.board.states[li], "running");
    wait_for("note logged", 10, &mut r.board, |_| r.hub.export(CatSet::ALL).contains("没有可读的远程实例（HTTP 403）"));
    thread::sleep(Duration::from_secs(3)); // more polls: still said once (and rarely asked)
    assert_eq!(r.hub.export(CatSet::ALL).matches("没有可读的远程实例").count(), 1);
    assert!(r.running.status.lock().unwrap().remote_note.contains("403"));
    // 404 (an older Kiro Crew) and a reply that cannot be parsed are the same: "no remote instances", one line each
    *r.mock.instances.lock().unwrap() = Some((404, "{}".into()));
    wait_for("404 logged", 10, &mut r.board, |_| r.hub.export(CatSet::ALL).contains("没有可读的远程实例（HTTP 404）"));
    *r.mock.instances.lock().unwrap() = Some((200, "this is not json".into()));
    wait_for("parse failure logged", 10, &mut r.board, |_| r.hub.export(CatSet::ALL).contains("没有可读的远程实例（unreadable reply"));
    r.finish();
}

#[test]
fn with_include_remote_off_the_instances_api_is_never_requested() {
    let mut r = rig("remote-off", LinkParams { remote: false, timing: fast(), ..Default::default() });
    wait_for("local slots", 15, &mut r.board, |b| b.states[0] == "running" && b.titles[0] == "build the thing");
    thread::sleep(Duration::from_secs(2));
    let seen = r.mock.seen.lock().unwrap().clone();
    assert!(seen.iter().all(|l| !l.contains("/api/instances")), "{seen:?}");
    assert!(!r.running.status.lock().unwrap().remote_enabled);
    assert!(r.board.titles.iter().all(|t| t != "远程构建" && !t.contains("：")));
    r.finish();
}

#[test]
fn instances_with_a_session_on_the_board_are_read_often_the_others_rarely_and_failures_back_off() {
    // dev has a watched session (hot); cold is connected but nothing of it is shown (idle interval)
    let mut r = rig("intervals", remote_params(only(vec![WatchRef { instance: "dev".into(), key: "r-1".into() }]), true));
    *r.mock.instances.lock().unwrap() = Some((
        200,
        r#"{"active":true,"instances":[{"id":"dev","name":"实验机","status":{"state":"connected"}},{"id":"cold","name":"冷","status":{"state":"connected"}}]}"#.into(),
    ));
    r.mock.remote.lock().unwrap().insert("cold".into(), (200, "[]".into()));
    wait_for("hot slot", 20, &mut r.board, |b| b.titles[0] == "实验机：远程构建");
    let (d0, c0) = (r.count("GET /api/instances/dev/chat-slots"), r.count("GET /api/instances/cold/chat-slots"));
    let end = Instant::now() + Duration::from_millis(4500);
    while Instant::now() < end {
        r.board.pump();
        thread::sleep(Duration::from_millis(20));
    }
    let (d1, c1) = (r.count("GET /api/instances/dev/chat-slots") - d0, r.count("GET /api/instances/cold/chat-slots") - c0);
    assert!(d1 >= 10, "hot instance read only {d1} times in 4.5 s");
    assert!(c1 <= 3, "idle instance read {c1} times in 4.5 s");
    // a failing instance is read less and less often (200 ms doubling up to 2 s), not every 200 ms
    r.mock.remote.lock().unwrap().insert("dev".into(), (502, "{}".into()));
    let f0 = r.count("GET /api/instances/dev/chat-slots");
    let end = Instant::now() + Duration::from_millis(4500);
    while Instant::now() < end {
        r.board.pump();
        thread::sleep(Duration::from_millis(20));
    }
    let f1 = r.count("GET /api/instances/dev/chat-slots") - f0;
    assert!(f1 <= 8, "failing instance read {f1} times in 4.5 s: no back-off");
    r.finish();
}

fn demo_watch() -> Vec<WatchRef> {
    // this machine's two sessions, a remote one and one of the disconnected instance (shown offline)
    vec![WatchRef::local("sess-a"), WatchRef { instance: "dev".into(), key: "r-1".into() }, WatchRef { instance: "cloud".into(), key: "c-1".into() }, WatchRef::local("sess-b")]
}

/// Not a test: runs the whole scenario and dumps what the window's commands answer (log, settings, sessions) into a JSON
/// file, for the screenshots in the release report (`frontend/` rendered with a stand-in for the Tauri bridge).
/// `AQ_DEMO_OUT=<file> cargo test --test e2e demo_for_screenshots -- --ignored --nocapture`
#[test]
#[ignore]
fn demo_for_screenshots() {
    let out = std::env::var("AQ_DEMO_OUT").expect("AQ_DEMO_OUT");
    let (kiro_root, crew_home) = temp_home("demo");
    let mock = Arc::new(Mock::default());
    let port = start_gateway(mock.clone());
    let pty = open_pty();
    let hub = LogHub::new(2000);
    let c = client(crew_home, port, &hub, true, kiro_root.clone());
    let dir = kiro_root.parent().unwrap().join("demo-config");
    let (core, _rx) = AppCore::new(
        hub.clone(),
        c.clone(),
        aquarium_companion::settings::Config { slots: only(demo_watch()), ..Default::default() },
        dir.join("config.json"),
        dir.join("aquarium-companion.log"),
        dir.clone(),
        || vec![("COM5".to_string(), "USB 303a:1001 Ki-board 鱼缸".to_string()), ("COM7".to_string(), "USB 10c4:ea60 CP210x".to_string())],
        115200,
    );
    // two remote instances for the screenshots: one connected with two sessions, one disconnected
    *mock.instances.lock().unwrap() = Some((200, r#"{"active":true,"instances":[{"id":"dev","name":"实验机","status":{"state":"connected"}},{"id":"cloud","name":"云端","status":{"state":"disconnected"}}]}"#.into()));
    *mock.versions.lock().unwrap() = Some(r#"{"local_version":"0.14.2","instances":[{"id":"dev","name":"实验机","version":"0.14.2","behind":false,"error":""}]}"#.into());
    mock.remote.lock().unwrap().insert("dev".into(), (200, r#"[{"key":"r-1","title":"重构登录模块","running":true},{"key":"r-2","title":"周报","running":false}]"#.into()));
    let _running = start_with_status(c, hub.clone(), LinkParams { slots: only(demo_watch()), prefix: true, remote: true, timing: RemoteTiming { hot: Duration::from_millis(500), ..RemoteTiming::default() }, ..Default::default() }, opener(pty.path.clone()), core.status.clone());
    let mut board = Board::new(pty.master.try_clone().unwrap(), true);
    wait_for("states", 15, &mut board, |b| b.states[0] == "running");
    mock.queue.lock().unwrap().push(r#"{"type":"tool_call","data":{"slot":"sess-a","tool":"fs_write"}}"#.into());
    wait_for("tool", 10, &mut board, |b| b.states[0] == "tool");
    mock.queue.lock().unwrap().push(r#"{"type":"slots","data":[{"key":"sess-a","title":"build the thing","running":true,"pending_approval":true},{"key":"sess-b","title":"notes"}]}"#.into());
    wait_for("waiting", 10, &mut board, |b| b.states[0] == "waiting");
    let ack = board.frame("ack", "\"slot\":0,\"why\":\"whistle\"");
    board.write(&ack);
    board.write("#KIROCODE,hz1=2000,hz2=2600,gap_ms=820,ratio=1.30,ok=1,reason=ok,kind=1\n#KIRO,start\n");
    mock.queue.lock().unwrap().push(r#"{"type":"chat_message","data":{"slot":"sess-b","role":"error"}}"#.into());
    // a third session that is running a tool, for the status page
    mock.queue.lock().unwrap().push(r#"{"type":"slots","data":[{"key":"sess-a","title":"build the thing","running":true,"pending_approval":true},{"key":"sess-b","title":"notes"},{"key":"sess-c","title":"写单元测试","running":true}]}"#.into());
    mock.queue.lock().unwrap().push(r#"{"type":"tool_call","data":{"slot":"sess-c","tool":"fs_write"}}"#.into());
    for i in 0..60 {
        board.write(&format!("#M,{},40,12,0,0,5,0,0,0,0,0\n", 300 + i * 7));
        board.pump();
        let dump = serde_json::json!({"log": core.log(0, "crew,tx,rx,board,app"), "settings": core.settings(), "sessions": core.sessions(None).unwrap_or(serde_json::json!({"groups": []}))});
        std::fs::write(&out, dump.to_string()).unwrap();
        if std::path::Path::new(&format!("{out}.stop")).exists() {
            break;
        }
        thread::sleep(Duration::from_millis(500));
    }
    mock.stop.store(true, Ordering::Release);
    let _ = std::fs::remove_dir_all(kiro_root.parent().unwrap());
}

#[test]
fn the_wifi_page_scans_joins_deletes_and_the_password_never_reaches_the_log_or_the_status() {
    const PASS: &str = "Pa ss,w\"0rd;密码-S3CRET";
    let (kiro_root, crew_home) = temp_home("wifi");
    let mock = Arc::new(Mock::default());
    let port = start_gateway(mock.clone());
    let pty = open_pty();
    let hub = LogHub::new(2000);
    let c = client(crew_home, port, &hub, true, kiro_root.clone());
    let dir = kiro_root.parent().unwrap().join("wifi-config");
    let (core, rx) = AppCore::new(
        hub.clone(),
        c,
        aquarium_companion::settings::Config { serial: pty.path.clone(), ..Default::default() },
        dir.join("config.json"),
        dir.join("x.log"),
        dir.clone(),
        Vec::new,
        115200,
    );
    core.start_engine(rx);
    let mut board = Board::new(pty.master.try_clone().unwrap(), false);
    board.fw = "0.4.2".into();
    board.wifi = Some(WifiBoard { saved: vec!["home".into()], ..Default::default() });
    let wifi = |core: &AppCore| core.log(0, "app")["status"]["wifi"].clone();
    wait_for("the saved list", 15, &mut board, |_| wifi(&core)["saved"] == serde_json::json!(["home"]) && wifi(&core)["known"] == true);

    // scan: the list comes back with the open and the secured network
    core.wifi_scan().unwrap();
    wait_for("the scan", 10, &mut board, |_| wifi(&core)["scan_phase"] == "done");
    let w = wifi(&core);
    assert_eq!(w["scan"][0]["ssid"], "咖啡 店");
    assert_eq!((w["scan"][0]["secure"].as_bool(), w["scan"][1]["secure"].as_bool(), w["scan"][1]["ssid"].as_str()), (Some(true), Some(false), Some("open-net")));

    // join a network whose name and password hold spaces, quotes, commas and Chinese; it arrives intact
    core.wifi_join("咖啡 店".into(), PASS.into()).unwrap();
    wait_for("the join to end", 15, &mut board, |_| wifi(&core)["join_phase"] == "ok");
    assert_eq!(board.wifi.as_ref().unwrap().joins, vec![("咖啡 店".to_string(), PASS.to_string())]);
    wait_for("the new saved list", 10, &mut board, |_| wifi(&core)["saved"] == serde_json::json!(["咖啡 店", "home"]));
    // a wrong password: the page learns why
    board.wifi.as_mut().unwrap().next_reason = 1;
    core.wifi_join("home".into(), "wrong-pass-123".into()).unwrap();
    wait_for("the failure", 15, &mut board, |_| wifi(&core)["join_phase"] == "failed");
    assert_eq!(wifi(&core)["join_reason"], "password");
    // an open network and a hidden one typed by hand have no or any password
    board.wifi.as_mut().unwrap().next_reason = 0;
    core.wifi_join("open-net".into(), String::new()).unwrap();
    wait_for("the open join", 15, &mut board, |_| wifi(&core)["join_phase"] == "ok");
    assert_eq!(board.wifi.as_ref().unwrap().joins.last().unwrap(), &("open-net".to_string(), String::new()));
    // delete one, then forget all
    core.wifi_delete(0).unwrap();
    wait_for("the delete", 10, &mut board, |_| wifi(&core)["saved"] == serde_json::json!(["咖啡 店", "home"]));
    core.wifi_forget().unwrap();
    wait_for("the forget", 10, &mut board, |_| wifi(&core)["saved"] == serde_json::json!([]));

    // the password is nowhere: not in the log (as text or as the hex the board got), the export, the status the page reads
    let hex_pass = aquarium_companion::wifi::hex(PASS.as_bytes());
    for pw in ["wrong-pass-123"].iter().chain([PASS].iter()) {
        let hexed = aquarium_companion::wifi::hex(pw.as_bytes());
        let all = [hub.export(CatSet::ALL), core.log(0, "crew,tx,rx,board,app").to_string(), format!("{:?}", core.status.lock().unwrap().wifi), core.settings().to_string()].join("\n");
        assert!(!all.contains(pw) && !all.contains(&hexed), "the password {pw:?} leaked");
    }
    let _ = hex_pass;
    let log = hub.export(CatSet::ALL);
    assert!(log.contains("Wi-Fi join requested: 咖啡 店 (password ****)") && log.contains("Wi-Fi join requested: open-net (open network)"), "{log}");
    assert!(!dir.join("config.json").exists() || !std::fs::read_to_string(dir.join("config.json")).unwrap().contains("S3CRET"));
    mock.stop.store(true, Ordering::Release);
    core.shutdown();
    let _ = std::fs::remove_dir_all(kiro_root.parent().unwrap());
}
