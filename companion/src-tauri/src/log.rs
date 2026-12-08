//! The Companion's log: an in-memory ring buffer with categories, timestamps, filters, export and an optional rolling
//! file. Everything that enters it passes `redact`, so a secret never reaches the window, an export or the file.
//!
//! What is never logged: the contents of `.local_secret`, the link token, the session token, cookies. Session titles are
//! cut to 15 bytes before they get here; no message text is ever read. As a second line of defence the Crew client
//! registers every token it handles with `LogHub::register_secret`, and any occurrence of a registered value (and of
//! the usual `token=` / `mc_token_<port>=` / `X-Local-Secret` shapes) is replaced by `***`.

use std::collections::VecDeque;
use std::fs::{self, File, OpenOptions};
use std::io::Write;
use std::path::PathBuf;
use std::sync::{Arc, Mutex};

/// Where a line comes from.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Cat {
    /// Kiro Crew: connection, reconnect, identity check, session state changes.
    Crew,
    /// A frame sent to the board.
    Tx,
    /// A frame received from the board (hello_ack, pong, ack).
    Rx,
    /// A raw serial line from the board (`#M`, `#KIROCODE`, ...).
    Board,
    /// The Companion itself (start, serial port, errors).
    App,
}

impl Cat {
    pub const ALL: [Cat; 5] = [Cat::Crew, Cat::Tx, Cat::Rx, Cat::Board, Cat::App];

    pub fn name(self) -> &'static str {
        match self {
            Cat::Crew => "crew",
            Cat::Tx => "tx",
            Cat::Rx => "rx",
            Cat::Board => "board",
            Cat::App => "app",
        }
    }

    pub fn from_name(s: &str) -> Option<Cat> {
        Cat::ALL.into_iter().find(|c| c.name() == s)
    }

    fn bit(self) -> u8 {
        1 << (self as u8)
    }
}

/// Set of categories (a filter).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct CatSet(pub u8);

impl CatSet {
    pub const ALL: CatSet = CatSet(0x1F);

    /// `"crew,tx"`; an empty or missing list means all.
    pub fn parse(list: &str) -> CatSet {
        let mut m = 0u8;
        for part in list.split(',').map(str::trim).filter(|p| !p.is_empty()) {
            if let Some(c) = Cat::from_name(part) {
                m |= c.bit();
            }
        }
        if m == 0 {
            CatSet::ALL
        } else {
            CatSet(m)
        }
    }

    pub fn has(self, c: Cat) -> bool {
        self.0 & c.bit() != 0
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Entry {
    pub id: u64,
    /// Local time `HH:MM:SS.mmm`.
    pub ts: String,
    pub cat: Cat,
    pub text: String,
}

impl Entry {
    pub fn line(&self) -> String {
        format!("{} [{:<5}] {}", self.ts, self.cat.name(), self.text)
    }
}

const MAX_TEXT: usize = 400;
const FILE_MAX_BYTES: u64 = 512 * 1024;

struct Inner {
    ring: VecDeque<Entry>,
    cap: usize,
    next_id: u64,
    secrets: Vec<String>,
    board_raw: bool,
    file: Option<(PathBuf, File, u64)>,
    echo: Option<(CatSet, bool)>, // terminal echo: categories, board raw
}

/// Shared handle; clones share the buffer.
#[derive(Clone)]
pub struct LogHub {
    inner: Arc<Mutex<Inner>>,
}

impl LogHub {
    pub fn new(cap: usize) -> LogHub {
        LogHub {
            inner: Arc::new(Mutex::new(Inner {
                ring: VecDeque::new(),
                cap: cap.max(10),
                next_id: 1,
                secrets: Vec::new(),
                board_raw: true,
                file: None,
                echo: None,
            })),
        }
    }

    /// Remember a token or secret so that it is blanked wherever it shows up. Values under 6 bytes are ignored.
    pub fn register_secret(&self, s: &str) {
        let s = s.trim();
        if s.len() >= 6 {
            let mut g = self.inner.lock().unwrap();
            if !g.secrets.iter().any(|x| x == s) {
                g.secrets.push(s.to_string());
                if g.secrets.len() > 32 {
                    g.secrets.remove(0);
                }
            }
        }
    }

    /// Raw board lines (`#M` ...) are dropped at the door while this is off.
    pub fn set_board_raw(&self, on: bool) {
        self.inner.lock().unwrap().board_raw = on;
    }

    pub fn board_raw(&self) -> bool {
        self.inner.lock().unwrap().board_raw
    }

    /// Print new lines to the terminal too. `cats` filters; `board` adds raw board lines.
    pub fn set_echo(&self, cats: Option<CatSet>) {
        self.inner.lock().unwrap().echo = cats.map(|c| (c, true));
    }

    /// Write every line to `path` as well; at 512 KiB the file is renamed to `<path>.1` (one old file is kept).
    pub fn set_file(&self, path: PathBuf) -> std::io::Result<()> {
        let f = OpenOptions::new().create(true).append(true).open(&path)?;
        let len = f.metadata().map(|m| m.len()).unwrap_or(0);
        self.inner.lock().unwrap().file = Some((path, f, len));
        Ok(())
    }

    pub fn clear_file(&self) {
        self.inner.lock().unwrap().file = None;
    }

    pub fn log(&self, cat: Cat, text: &str) {
        let mut g = self.inner.lock().unwrap();
        if cat == Cat::Board && !g.board_raw {
            return;
        }
        let text = redact(text, &g.secrets);
        let e = Entry { id: g.next_id, ts: chrono::Local::now().format("%H:%M:%S%.3f").to_string(), cat, text };
        g.next_id += 1;
        if let Some((cats, _)) = g.echo {
            if cats.has(cat) {
                println!("{}", e.line());
            }
        }
        if let Some((path, file, len)) = g.file.as_mut() {
            let line = format!("{}\n", e.line());
            if *len + line.len() as u64 > FILE_MAX_BYTES {
                let old = PathBuf::from(format!("{}.1", path.display()));
                let _ = fs::remove_file(&old);
                let _ = fs::rename(&*path, &old);
                if let Ok(nf) = OpenOptions::new().create(true).append(true).open(&*path) {
                    *file = nf;
                    *len = 0;
                }
            }
            if file.write_all(line.as_bytes()).is_ok() {
                *len += line.len() as u64;
            }
        }
        g.ring.push_back(e);
        while g.ring.len() > g.cap {
            g.ring.pop_front();
        }
    }

    /// Entries with id > `since` in the categories, at most `limit` (the newest).
    pub fn snapshot(&self, since: u64, cats: CatSet, limit: usize) -> Vec<Entry> {
        let g = self.inner.lock().unwrap();
        let mut v: Vec<Entry> = g.ring.iter().filter(|e| e.id > since && cats.has(e.cat)).cloned().collect();
        if v.len() > limit {
            v.drain(..v.len() - limit);
        }
        v
    }

    pub fn clear(&self) {
        self.inner.lock().unwrap().ring.clear();
    }

    pub fn len(&self) -> usize {
        self.inner.lock().unwrap().ring.len()
    }

    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }

    /// The buffer as text (one line per entry), filtered; passes `redact` once more.
    pub fn export(&self, cats: CatSet) -> String {
        let g = self.inner.lock().unwrap();
        let mut out = String::new();
        for e in g.ring.iter().filter(|e| cats.has(e.cat)) {
            out.push_str(&redact(&e.line(), &g.secrets));
            out.push('\n');
        }
        out
    }
}

/// Blank registered secrets and the usual token shapes; cut to a sane length.
pub fn redact(text: &str, secrets: &[String]) -> String {
    let mut s = text.replace(['\r', '\n'], " ");
    for sec in secrets {
        s = s.replace(sec.as_str(), "***");
    }
    for key in ["token=", "mc_token_", "x-local-secret", "x-internal-secret", "set-cookie", "cookie:", "bearer ", "basic "] {
        s = blank_after(&s, key);
    }
    if s.len() > MAX_TEXT {
        let mut end = MAX_TEXT;
        while !s.is_char_boundary(end) {
            end -= 1;
        }
        s.truncate(end);
        s.push('…');
    }
    s
}

/// Replace what follows each (case-insensitive) occurrence of `key` up to the next separator with `***`.
fn blank_after(s: &str, key: &str) -> String {
    let lower = s.to_ascii_lowercase();
    let mut out = String::new();
    let mut at = 0;
    while let Some(i) = lower[at..].find(key) {
        let start = at + i + key.len();
        out.push_str(&s[at..start]);
        // mc_token_<port>=<value>: also skip the port digits and the `=`
        let mut end = start;
        let bytes = s.as_bytes();
        while end < s.len() && (bytes[end] == b' ' || bytes[end] == b':' || bytes[end] == b'=' || bytes[end].is_ascii_digit() && key == "mc_token_") {
            end += 1;
        }
        let vstart = end;
        while end < s.len() && !matches!(bytes[end], b' ' | b';' | b',' | b'&' | b'"' | b'\'' | b')') {
            end += 1;
        }
        out.push_str(&s[start..vstart]);
        if end > vstart {
            out.push_str("***");
        }
        at = end;
    }
    out.push_str(&s[at..]);
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ring_is_bounded_and_filters_by_category() {
        let h = LogHub::new(50);
        for i in 0..80 {
            h.log(if i % 2 == 0 { Cat::Crew } else { Cat::Tx }, &format!("line {i}"));
        }
        assert_eq!(h.len(), 50);
        let crew = h.snapshot(0, CatSet::parse("crew"), 1000);
        assert!(crew.iter().all(|e| e.cat == Cat::Crew) && crew.len() == 25);
        let since = h.snapshot(0, CatSet::ALL, 1000).last().unwrap().id;
        assert!(h.snapshot(since, CatSet::ALL, 10).is_empty());
        assert_eq!(h.snapshot(0, CatSet::ALL, 3).len(), 3);
        h.clear();
        assert!(h.is_empty());
        assert_eq!(CatSet::parse("").0, CatSet::ALL.0);
        assert_eq!(CatSet::parse("bogus").0, CatSet::ALL.0);
    }

    #[test]
    fn board_raw_lines_can_be_switched_off() {
        let h = LogHub::new(50);
        h.log(Cat::Board, "#M,1,2,3");
        h.set_board_raw(false);
        h.log(Cat::Board, "#M,4,5,6");
        h.log(Cat::Rx, "pong");
        assert_eq!(h.len(), 2);
    }

    #[test]
    fn secrets_and_token_shapes_never_survive() {
        let h = LogHub::new(50);
        h.register_secret("s3cr3t-LOCAL-value");
        h.register_secret("link.TOKEN.abc123");
        h.log(Cat::Crew, "read s3cr3t-LOCAL-value ok");
        h.log(Cat::Crew, "GET /api/version?token=link.TOKEN.abc123&x=1");
        h.log(Cat::Crew, "Cookie: mc_token_5476=sess.ION.zzz999; other=1");
        h.log(Cat::Crew, "X-Local-Secret: hunter2hunter2");
        h.log(Cat::Crew, "error for https://127.0.0.1:5476/?token=unregisteredvalue");
        h.log(Cat::Crew, "Authorization: Bearer abcdef123456");
        let all = h.export(CatSet::ALL);
        for bad in ["s3cr3t-LOCAL-value", "link.TOKEN.abc123", "sess.ION.zzz999", "hunter2hunter2", "unregisteredvalue", "abcdef123456"] {
            assert!(!all.contains(bad), "{bad} leaked: {all}");
        }
        assert!(all.contains("***") && all.contains("x=1") && all.contains("other=1"));
    }

    #[test]
    fn long_lines_are_cut_and_newlines_removed() {
        let h = LogHub::new(10);
        h.log(Cat::App, &format!("a\nb{}", "x".repeat(1000)));
        let e = &h.snapshot(0, CatSet::ALL, 1)[0];
        assert!(!e.text.contains('\n') && e.text.len() < 420);
    }

    #[test]
    fn file_log_rolls_over() {
        let dir = std::env::temp_dir().join(format!("aqlog-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let p = dir.join("c.log");
        let h = LogHub::new(10);
        h.set_file(p.clone()).unwrap();
        for i in 0..2000 {
            h.log(Cat::App, &format!("{i} {}", "y".repeat(380)));
        }
        assert!(p.exists() && dir.join("c.log.1").exists());
        assert!(fs::metadata(&p).unwrap().len() <= FILE_MAX_BYTES);
        fs::remove_dir_all(&dir).unwrap();
    }
}
