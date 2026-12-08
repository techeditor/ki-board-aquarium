//! The Wi-Fi page (firmware 0.4.2, docs/crew-link-protocol.md "Wi-Fi commands"): the text commands the board takes and
//! the lines it answers with. No I/O here.
//!
//! SSIDs and passwords go over the serial line as hex of their bytes, so spaces, quotes, commas and any language are safe.
//! The password only exists in the command line that `join_line` builds; the caller wipes it right after the write, and
//! nothing in this module formats it into a log text (`join_log` names the SSID only).

use std::time::Instant;

pub const SSID_MAX: usize = 32;
pub const PASS_MAX: usize = 63;
/// The first firmware with the Wi-Fi commands.
pub const MIN_FW: (u32, u32, u32) = (0, 4, 2);

pub fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

pub fn unhex(h: &str) -> Option<Vec<u8>> {
    if h.len() % 2 != 0 || !h.is_ascii() {
        return None;
    }
    (0..h.len() / 2).map(|i| u8::from_str_radix(&h[2 * i..2 * i + 2], 16).ok()).collect()
}

/// `0.4.2` or newer.
pub fn fw_has_wifi(fw: &str) -> bool {
    let mut it = fw.split('.').map(|p| p.trim().parse::<u32>().unwrap_or(0));
    (it.next().unwrap_or(0), it.next().unwrap_or(0), it.next().unwrap_or(0)) >= MIN_FW
}

/// `WIFIJOIN <ssid hex> <password hex|->` with a leading newline (it ends whatever partial line the board holds).
/// Checks the lengths the board accepts: an SSID of 1..32 bytes, a password of 0..63 bytes, no NUL.
pub fn join_line(ssid: &str, pass: &str) -> Result<String, String> {
    if ssid.is_empty() || ssid.len() > SSID_MAX || ssid.contains('\0') {
        return Err("ssid".into());
    }
    if pass.len() > PASS_MAX || pass.contains('\0') {
        return Err("password".into());
    }
    Ok(format!("\nWIFIJOIN {} {}\n", hex(ssid.as_bytes()), if pass.is_empty() { "-".to_string() } else { hex(pass.as_bytes()) }))
}

/// What the log says about a join: the SSID, never the password.
pub fn join_log(ssid: &str, has_password: bool) -> String {
    format!("Wi-Fi join requested: {} ({})", crate::protocol::sanitize(ssid, SSID_MAX), if has_password { "password ****" } else { "open network" })
}

/// Overwrite a secret before it is dropped.
pub fn wipe(s: &mut String) {
    // SAFETY: zero bytes are valid UTF-8 and the length is unchanged.
    unsafe { s.as_bytes_mut().fill(0) };
    std::hint::black_box(&s);
    s.clear();
}

/// The board's `#WSTAT` line.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Stat {
    /// The board answered `WIFI` (firmware 0.4.2 or newer).
    pub known: bool,
    /// An IP address is held now (the board only connects briefly, for the clock exchange).
    pub link: bool,
    pub busy: bool,
    /// 0 idle, 1 scan, 2 join, 3 clock exchange.
    pub phase: u8,
    /// 0 none, 1 wrong password, 2 network not found, 3 timeout, 4 clock server unreachable.
    pub reason: u8,
    /// The network of the last attempt.
    pub ssid: String,
    pub rssi: i32,
    pub ip: String,
    pub saved: u32,
    pub max: u32,
    /// UTC seconds of the last network time (0 = never).
    pub last_sync: u64,
    pub syncs: u32,
    pub fails: u32,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ScanAp {
    pub ssid: String,
    pub rssi: i32,
    pub channel: u32,
    pub secure: bool,
    pub saved: bool,
}

/// One line from the board, decoded.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Reply {
    Stat(Stat),
    /// `#WSCAN,start,rt=N` (0 started, -1 busy).
    ScanStart(i32),
    ScanBegin,
    ScanAp(ScanAp),
    ScanEnd,
    /// `#WLIST,count=N,max=M`
    ListHead(u32),
    /// `#WLIST,<n>,<ssid hex>`
    ListItem(String),
    /// `#WIFIJOIN,rt=N` (0 started, -1 bad arguments, -2 busy).
    JoinRt(i32),
    Deleted(i32),
    Forgot(i32),
}

fn kv<'a>(parts: &'a [&'a str], key: &str) -> Option<&'a str> {
    parts.iter().find_map(|p| p.strip_prefix(key).and_then(|r| r.strip_prefix('=')))
}

fn text(h: &str) -> String {
    unhex(h).map(|b| String::from_utf8_lossy(&b).into_owned()).unwrap_or_default()
}

/// Decode a board line; `None` = not a Wi-Fi line (the caller logs it as usual).
pub fn parse_line(line: &str) -> Option<Reply> {
    let rest = line.trim().strip_prefix('#')?;
    let parts: Vec<&str> = rest.split(',').collect();
    let num = |k: &str| kv(&parts, k).and_then(|v| v.parse::<i64>().ok()).unwrap_or(0);
    match parts[0] {
        "WSTAT" => Some(Reply::Stat(Stat {
            known: true,
            link: num("link") != 0,
            busy: num("busy") != 0,
            phase: num("phase").clamp(0, 9) as u8,
            reason: num("reason").clamp(0, 9) as u8,
            ssid: kv(&parts, "ssid").map(text).unwrap_or_default(),
            rssi: num("rssi") as i32,
            ip: kv(&parts, "ip").unwrap_or("").chars().filter(|c| c.is_ascii_digit() || *c == '.').collect(),
            saved: num("saved").max(0) as u32,
            max: num("max").max(0) as u32,
            last_sync: num("last_sync").max(0) as u64,
            syncs: num("syncs").max(0) as u32,
            fails: num("fails").max(0) as u32,
        })),
        "WSCAN" => match parts.get(1).copied() {
            Some("start") => Some(Reply::ScanStart(num("rt") as i32)),
            Some("begin") => Some(Reply::ScanBegin),
            Some("end") => Some(Reply::ScanEnd),
            Some("ap") if parts.len() >= 7 => {
                let ssid = text(parts[2]);
                (!ssid.is_empty()).then(|| ScanAp { ssid, rssi: parts[3].parse().unwrap_or(-100), channel: parts[4].parse().unwrap_or(0), secure: parts[5] != "0", saved: parts[6] != "0" }).map(Reply::ScanAp)
            }
            _ => None,
        },
        "WLIST" => match parts.get(1) {
            Some(p) if p.starts_with("count=") => Some(Reply::ListHead(num("count").max(0) as u32)),
            Some(_) if parts.len() == 3 => Some(Reply::ListItem(text(parts[2]))),
            _ => None,
        },
        "WIFIJOIN" => Some(Reply::JoinRt(num("rt") as i32)),
        "WIFIDEL" => Some(Reply::Deleted(num("rt") as i32)),
        "WIFIFORGET" => Some(Reply::Forgot(num("rt") as i32)),
        _ => None,
    }
}

/// What the window shows.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct WifiState {
    pub stat: Stat,
    /// `idle`, `running`, `done`, `failed`.
    pub scan_phase: &'static str,
    pub scan: Vec<ScanAp>,
    /// The saved SSIDs, most recent first (the list the board reported last).
    pub saved: Vec<String>,
    /// `idle`, `running`, `ok`, `failed`.
    pub join_phase: &'static str,
    pub join_ssid: String,
    /// `password`, `not_found`, `timeout`, `ntp`, `busy`, `args`, `nolink`, `silent`, or "".
    pub join_reason: &'static str,
}

impl Default for WifiState {
    fn default() -> Self {
        WifiState { stat: Stat::default(), scan_phase: "idle", scan: vec![], saved: vec![], join_phase: "idle", join_ssid: String::new(), join_reason: "" }
    }
}

pub fn reason_name(r: u8) -> &'static str {
    match r {
        1 => "password",
        2 => "not_found",
        3 => "timeout",
        4 => "ntp",
        _ => "",
    }
}

/// The link thread's bookkeeping for the page: collects the answers into a `WifiState`.
#[derive(Default)]
pub struct Tracker {
    pub st: WifiState,
    scan_buf: Vec<ScanAp>,
    list_buf: Vec<String>,
    list_want: Option<u32>,
    scan_since: Option<Instant>,
    join_since: Option<Instant>,
    saw_busy: bool,
}

const SCAN_TIMEOUT_S: u64 = 25;
/// The board tries a network up to 3 times for 20 s, then asks a clock server: a minute and a half at most.
const JOIN_TIMEOUT_S: u64 = 120;

impl Tracker {
    pub fn scan_started(&mut self) {
        self.st.scan_phase = "running";
        self.scan_since = Some(Instant::now());
        self.scan_buf.clear();
    }

    pub fn scan_failed(&mut self) {
        self.st.scan_phase = "failed";
        self.scan_since = None;
    }

    pub fn join_started(&mut self, ssid: &str) {
        self.st.join_phase = "running";
        self.st.join_ssid = ssid.to_string();
        self.st.join_reason = "";
        self.join_since = Some(Instant::now());
        self.saw_busy = false;
    }

    pub fn join_failed(&mut self, why: &'static str) {
        self.st.join_phase = "failed";
        self.st.join_reason = why;
        self.join_since = None;
    }

    /// The board is a real 0.4.2 one while it answers; a silent one clears the page.
    pub fn reset(&mut self) {
        *self = Tracker::default();
    }

    pub fn feed(&mut self, r: Reply) {
        match r {
            Reply::Stat(s) => {
                let done = self.st.join_phase == "running" && (self.saw_busy || self.join_since.is_some_and(|t| t.elapsed().as_secs() >= 3)) && !s.busy;
                self.saw_busy |= s.busy;
                if done {
                    // reason 4 (clock server unreachable) still means the network works and is saved
                    let why = reason_name(s.reason);
                    self.st.join_phase = if s.reason == 0 || s.reason == 4 { "ok" } else { "failed" };
                    self.st.join_reason = why;
                    self.join_since = None;
                }
                self.st.stat = s;
            }
            Reply::ScanStart(rt) => {
                if rt != 0 {
                    self.scan_failed();
                }
            }
            Reply::ScanBegin => self.scan_buf.clear(),
            Reply::ScanAp(a) => {
                if self.scan_buf.len() < 64 {
                    self.scan_buf.push(a);
                }
            }
            Reply::ScanEnd => {
                self.st.scan = std::mem::take(&mut self.scan_buf);
                self.st.scan_phase = "done";
                self.scan_since = None;
            }
            Reply::ListHead(n) => {
                self.list_buf.clear();
                self.list_want = Some(n);
                if n == 0 {
                    self.st.saved.clear();
                }
            }
            Reply::ListItem(s) => {
                if self.list_buf.len() < 8 {
                    self.list_buf.push(s);
                }
                if self.list_want == Some(self.list_buf.len() as u32) {
                    self.st.saved = std::mem::take(&mut self.list_buf);
                    self.list_want = None;
                }
            }
            Reply::JoinRt(rt) => match rt {
                0 => {}
                -1 => self.join_failed("args"),
                _ => self.join_failed("busy"),
            },
            Reply::Deleted(_) | Reply::Forgot(_) => {}
        }
    }

    /// Timeouts: a scan or a join the board never finished.
    pub fn tick(&mut self) {
        if self.st.scan_phase == "running" && self.scan_since.is_some_and(|t| t.elapsed().as_secs() >= SCAN_TIMEOUT_S) {
            self.scan_failed();
        }
        if self.st.join_phase == "running" && self.join_since.is_some_and(|t| t.elapsed().as_secs() >= JOIN_TIMEOUT_S) {
            self.join_failed("timeout");
        }
    }

    pub fn busy_page(&self) -> bool {
        self.st.scan_phase == "running" || self.st.join_phase == "running"
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hex_round_trips_any_text() {
        for s in ["", "home", "我的 Wi-Fi", "a b,c\"d\\e;'f", "emoji \u{1F41F}"] {
            assert_eq!(String::from_utf8(unhex(&hex(s.as_bytes())).unwrap()).unwrap(), s);
        }
        assert_eq!(hex("中".as_bytes()), "e4b8ad");
        assert!(unhex("4").is_none() && unhex("zz").is_none() && unhex("中").is_none());
    }

    #[test]
    fn the_join_line_carries_chinese_spaces_special_characters_and_open_networks() {
        let l = join_line("我的 Wi-Fi", "p w,\"d\\;'  x").unwrap();
        assert_eq!(l, format!("\nWIFIJOIN {} {}\n", hex("我的 Wi-Fi".as_bytes()), hex("p w,\"d\\;'  x".as_bytes())));
        // one line, two hex words: nothing in it can break the board's parser
        let body = l.trim();
        assert_eq!(body.split(' ').count(), 3);
        assert!(body.bytes().all(|b| b.is_ascii_alphanumeric() || b == b' ' || b == b'-'));
        // an open network sends "-", a hidden network is just an SSID typed by hand
        assert_eq!(join_line("cafe", "").unwrap(), format!("\nWIFIJOIN {} -\n", hex(b"cafe")));
        // limits: 32 bytes (not characters) and 63 bytes
        assert!(join_line(&"s".repeat(32), &"p".repeat(63)).is_ok());
        assert_eq!(join_line(&"s".repeat(33), "").unwrap_err(), "ssid");
        assert_eq!(join_line(&"中".repeat(11), "").unwrap_err(), "ssid"); // 33 bytes
        assert_eq!(join_line("ok", &"p".repeat(64)).unwrap_err(), "password");
        assert!(join_line("", "x").is_err() && join_line("a\0b", "").is_err() && join_line("a", "b\0").is_err());
    }

    #[test]
    fn the_log_text_of_a_join_has_the_ssid_and_no_password() {
        let t = join_log("net\n中", true);
        assert!(t.contains("net 中") && t.contains("****") && !t.contains('\n'));
        let mut p = String::from("hunter2-secret");
        wipe(&mut p);
        assert!(p.is_empty());
    }

    #[test]
    fn firmware_versions() {
        assert!(fw_has_wifi("0.4.2") && fw_has_wifi("0.4.10") && fw_has_wifi("0.5.0") && fw_has_wifi("1.0.0"));
        assert!(!fw_has_wifi("0.4.1") && !fw_has_wifi("0.3.9") && !fw_has_wifi("") && !fw_has_wifi("x"));
    }

    #[test]
    fn board_lines_are_decoded() {
        let s = format!("#WSTAT,link=1,busy=0,phase=0,reason=0,ssid={},rssi=-57,ip=192.168.1.23,saved=2,max=8,last_sync=1796600000,syncs=3,fails=1,state=4", hex("我的 Wi-Fi".as_bytes()));
        let Some(Reply::Stat(st)) = parse_line(&s) else { panic!() };
        assert!(st.known && st.link && !st.busy && st.ssid == "我的 Wi-Fi" && st.rssi == -57 && st.ip == "192.168.1.23");
        assert_eq!((st.saved, st.max, st.last_sync, st.syncs, st.fails), (2, 8, 1_796_600_000, 3, 1));
        // no SSID yet, no IP
        let Some(Reply::Stat(st)) = parse_line("#WSTAT,link=0,busy=1,phase=2,reason=0,ssid=,rssi=0,ip=,saved=0,max=8,last_sync=0,syncs=0,fails=0,state=1") else { panic!() };
        assert!(!st.link && st.busy && st.phase == 2 && st.ssid.is_empty() && st.ip.is_empty());
        assert_eq!(parse_line("#WSCAN,start,rt=0"), Some(Reply::ScanStart(0)));
        assert_eq!(parse_line("#WSCAN,start,rt=-1"), Some(Reply::ScanStart(-1)));
        assert_eq!(parse_line("#WSCAN,begin,n=2"), Some(Reply::ScanBegin));
        assert_eq!(parse_line("#WSCAN,end"), Some(Reply::ScanEnd));
        let ap = format!("#WSCAN,ap,{},-48,11,1,0", hex("咖啡 店".as_bytes()));
        assert_eq!(parse_line(&ap), Some(Reply::ScanAp(ScanAp { ssid: "咖啡 店".into(), rssi: -48, channel: 11, secure: true, saved: false })));
        assert_eq!(parse_line("#WSCAN,ap,zz,-48,11,1,0"), None);
        assert_eq!(parse_line("#WLIST,count=2,max=8"), Some(Reply::ListHead(2)));
        assert_eq!(parse_line(&format!("#WLIST,1,{}", hex(b"home"))), Some(Reply::ListItem("home".into())));
        assert_eq!(parse_line("#WIFIJOIN,rt=-2"), Some(Reply::JoinRt(-2)));
        assert_eq!(parse_line("#WIFIDEL,1,rt=0"), Some(Reply::Deleted(0)));
        assert_eq!(parse_line("#WIFIFORGET,rt=0"), Some(Reply::Forgot(0)));
        // other lines are not Wi-Fi lines
        for l in ["#M,1,2,3", "#WIFI,saved=1,max=8", "#ERR,unknown_command", "{\"v\":1}", ""] {
            assert_eq!(parse_line(l), None, "{l}");
        }
    }

    fn stat(busy: bool, reason: u8) -> Reply {
        Reply::Stat(Stat { known: true, busy, reason, ..Default::default() })
    }

    #[test]
    fn a_scan_collects_between_begin_and_end() {
        let mut t = Tracker::default();
        t.scan_started();
        assert_eq!(t.st.scan_phase, "running");
        t.feed(Reply::ScanStart(0));
        t.feed(Reply::ScanBegin);
        for (i, n) in ["a", "b"].iter().enumerate() {
            t.feed(Reply::ScanAp(ScanAp { ssid: n.to_string(), rssi: -40 - i as i32, channel: 1, secure: i == 0, saved: false }));
        }
        assert!(t.st.scan.is_empty()); // not shown half way
        t.feed(Reply::ScanEnd);
        assert_eq!((t.st.scan_phase, t.st.scan.len()), ("done", 2));
        t.scan_started();
        t.feed(Reply::ScanStart(-1)); // the board was busy
        assert_eq!(t.st.scan_phase, "failed");
    }

    #[test]
    fn a_join_ends_when_the_board_is_idle_again_and_says_why_it_failed() {
        let mut t = Tracker::default();
        t.join_started("net");
        t.feed(stat(false, 0)); // the worker has not started yet (and 3 s have not passed): still running
        assert_eq!(t.st.join_phase, "running");
        t.feed(stat(true, 0));
        t.feed(stat(false, 1));
        assert_eq!((t.st.join_phase, t.st.join_reason), ("failed", "password"));
        for (r, ph, why) in [(2, "failed", "not_found"), (3, "failed", "timeout"), (0, "ok", ""), (4, "ok", "ntp")] {
            t.join_started("net");
            t.feed(stat(true, 0));
            t.feed(stat(false, r));
            assert_eq!((t.st.join_phase, t.st.join_reason), (ph, why), "reason {r}");
        }
        t.join_started("net");
        t.feed(Reply::JoinRt(-2));
        assert_eq!((t.st.join_phase, t.st.join_reason), ("failed", "busy"));
        t.join_started("net");
        t.feed(Reply::JoinRt(-1));
        assert_eq!(t.st.join_reason, "args");
    }

    #[test]
    fn the_saved_list_is_taken_when_complete() {
        let mut t = Tracker::default();
        t.feed(Reply::ListHead(2));
        t.feed(Reply::ListItem("a".into()));
        assert!(t.st.saved.is_empty());
        t.feed(Reply::ListItem("b".into()));
        assert_eq!(t.st.saved, ["a", "b"]);
        t.feed(Reply::ListHead(0));
        assert!(t.st.saved.is_empty());
    }
}
