//! Theme packs: reading a `.aqtheme` file (names, slot colours, preview) and installing it on the
//! board over the transport. Mirrors firmware/aquarium/src/aq_theme.c and aq_theme_xfer.c.
//!
//! The install runs at 115200 first, then tries a faster rate (a probe frame must come back at the new rate), and falls
//! back to 115200 on any failure. Data frames are sent one at a time and wait for the board's answer.

use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

use serde_json::Value;

use crate::protocol::{self, BoardFrame};
use crate::transport::Transport;

pub const HEADER_LEN: usize = 256;
/// One slot, bytes (the board refuses a bigger pack).
pub const MAX_PACK: usize = 0x16F000;
pub const FRAME_DATA: usize = 1024;
pub const BASE_BAUD: u32 = 115_200;
/// The rates tried after the handshake, best first.
pub const FAST_BAUDS: [u32; 2] = [921_600, 460_800];

const SEC_PARAMS: u16 = 8;
/// Pack format 3 (firmware 0.4.8): up to six decor objects. Format 2 (0.4.4-0.4.7) is refused with a hint to rebuild it.
pub const PACK_VERSION: u16 = 3;
const SEC_PREVIEW: u16 = 9;
const SEC_LAST_REQUIRED: u16 = 8;

const fn make_table() -> [u32; 256] {
    let mut t = [0u32; 256];
    let mut i = 0;
    while i < 256 {
        let mut c = i as u32;
        let mut k = 0;
        while k < 8 {
            c = if c & 1 != 0 { 0xEDB8_8320 ^ (c >> 1) } else { c >> 1 };
            k += 1;
        }
        t[i] = c;
        i += 1;
    }
    t
}
static TABLE: [u32; 256] = make_table();

/// Standard CRC-32 (zlib); `prev` continues an earlier result (0 to start).
pub fn crc32(prev: u32, data: &[u8]) -> u32 {
    let mut c = !prev;
    for &b in data {
        c = TABLE[((c ^ b as u32) & 0xFF) as usize] ^ (c >> 8);
    }
    !c
}

fn rd32(b: &[u8], o: usize) -> u32 {
    u32::from_le_bytes([b[o], b[o + 1], b[o + 2], b[o + 3]])
}

fn text(b: &[u8]) -> String {
    let end = b.iter().position(|&c| c == 0).unwrap_or(b.len());
    String::from_utf8_lossy(&b[..end]).into_owned()
}

/// What the Companion shows of a pack file.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PackInfo {
    pub name_zh: String,
    pub name_en: String,
    pub author: String,
    pub license: String,
    pub size: usize,
    /// CRC-32 of everything after the header (also the pack id).
    pub crc: u32,
    /// The six slot colours, `#RRGGBB`.
    pub colors: Vec<String>,
    /// PNG, day and night side by side.
    pub preview: Vec<u8>,
}

/// Check a pack file as far as the Companion can (magic, version, header and data CRC, directory, required sections).
/// The board checks every sprite again before it uses the pack.
pub fn parse(b: &[u8]) -> Result<PackInfo, String> {
    if b.len() < HEADER_LEN || &b[..4] != b"AQTP" {
        return Err("not a theme pack (.aqtheme)".into());
    }
    let ver = u16::from_le_bytes([b[4], b[5]]);
    if ver < PACK_VERSION {
        return Err(format!("old pack format (version {ver}): rebuild it with the new theme tools (旧格式，请用新版工具重新打包)"));
    }
    if ver != PACK_VERSION {
        return Err(format!("unsupported pack version {ver} (this Companion reads version {PACK_VERSION})"));
    }
    if rd32(b, 252) != crc32(0, &b[..252]) {
        return Err("the pack header is damaged".into());
    }
    let total = rd32(b, 8) as usize;
    if total != b.len() || total > MAX_PACK || total % 4 != 0 {
        return Err(format!("wrong pack length {} (limit {})", b.len(), MAX_PACK));
    }
    let (dir_off, dir_n) = (rd32(b, 12) as usize, u16::from_le_bytes([b[16], b[17]]) as usize);
    if dir_off != HEADER_LEN || dir_n == 0 || dir_n > 32 || dir_off + dir_n * 16 > total {
        return Err("bad pack directory".into());
    }
    let data_crc = rd32(b, 24);
    if crc32(0, &b[HEADER_LEN..]) != data_crc {
        return Err("the pack data is damaged (CRC)".into());
    }
    let mut params = None;
    let mut preview = Vec::new();
    let mut seen = 0u32;
    for i in 0..dir_n {
        let e = dir_off + i * 16;
        let id = u16::from_le_bytes([b[e], b[e + 1]]);
        let (off, len) = (rd32(b, e + 4) as usize, rd32(b, e + 8) as usize);
        if off % 4 != 0 || off < dir_off + dir_n * 16 || off > total || len > total - off {
            return Err(format!("section {id} is outside the pack"));
        }
        if id >= 1 && id < 32 {
            seen |= 1 << id;
        }
        if id == SEC_PARAMS && len == 128 {
            params = Some(&b[off..off + len]);
        } else if id == SEC_PREVIEW {
            preview = b[off..off + len].to_vec();
        }
    }
    if (1..=SEC_LAST_REQUIRED).any(|id| seen & (1 << id) == 0) {
        return Err("the pack lacks a required section".into());
    }
    let p = params.ok_or("bad parameter section")?;
    let colors = (0..protocol::SLOTS).map(|i| format!("#{:02X}{:02X}{:02X}", p[i * 3], p[i * 3 + 1], p[i * 3 + 2])).collect();
    Ok(PackInfo {
        name_zh: text(&b[32..64]),
        name_en: text(&b[64..96]),
        author: text(&b[96..128]),
        license: text(&b[128..152]),
        size: total,
        crc: data_crc,
        colors,
        preview,
    })
}

// ---------------------------------------------------------------- base64 (the window sends a file as text)

const B64: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

pub fn b64_encode(data: &[u8]) -> String {
    let mut out = String::with_capacity(data.len().div_ceil(3) * 4);
    for c in data.chunks(3) {
        let n = (c[0] as u32) << 16 | (*c.get(1).unwrap_or(&0) as u32) << 8 | *c.get(2).unwrap_or(&0) as u32;
        for i in 0..4 {
            if i <= c.len() {
                out.push(B64[(n >> (18 - 6 * i) & 63) as usize] as char);
            } else {
                out.push('=');
            }
        }
    }
    out
}

pub fn b64_decode(s: &str) -> Result<Vec<u8>, String> {
    let s = s.trim().trim_end_matches('=');
    let mut out = Vec::with_capacity(s.len() / 4 * 3 + 3);
    let (mut acc, mut bits) = (0u32, 0);
    for ch in s.bytes() {
        let v = B64.iter().position(|&b| b == ch).ok_or("bad base64")? as u32;
        acc = acc << 6 | v;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            out.push((acc >> bits) as u8);
            acc &= (1 << bits) - 1;
        }
    }
    Ok(out)
}

// ---------------------------------------------------------------- frames

/// `slot` is 1 (A) or 2 (B): the board writes into the slot named here and nowhere else.
pub fn begin_frame(seq: u32, size: usize, crc: u32, slot: u8) -> String {
    protocol::seal(&format!("{{\"v\":1,\"seq\":{seq},\"type\":\"theme_begin\",\"payload\":{{\"size\":{size},\"crc\":\"{crc:08X}\",\"slot\":{slot}}}}}"))
}

pub fn baud_frame(seq: u32, baud: u32) -> String {
    protocol::seal(&format!("{{\"v\":1,\"seq\":{seq},\"type\":\"theme_baud\",\"payload\":{{\"baud\":{baud}}}}}"))
}

pub fn probe_frame(seq: u32, pad: &str) -> String {
    protocol::seal(&format!("{{\"v\":1,\"seq\":{seq},\"type\":\"theme_probe\",\"payload\":{{\"pad\":\"{pad}\"}}}}"))
}

pub fn end_frame(seq: u32) -> String {
    protocol::seal(&format!("{{\"v\":1,\"seq\":{seq},\"type\":\"theme_end\",\"payload\":{{}}}}"))
}

pub fn abort_frame(seq: u32) -> String {
    protocol::seal(&format!("{{\"v\":1,\"seq\":{seq},\"type\":\"theme_abort\",\"payload\":{{}}}}"))
}

/// `A5 5A | off u32 | len u16 | data | crc32 u32` (little endian; the CRC covers off, len and data).
pub fn data_frame(off: u32, data: &[u8]) -> Vec<u8> {
    let mut f = vec![0xA5, 0x5A];
    f.extend_from_slice(&off.to_le_bytes());
    f.extend_from_slice(&(data.len() as u16).to_le_bytes());
    f.extend_from_slice(data);
    let crc = crc32(0, &f[2..]);
    f.extend_from_slice(&crc.to_le_bytes());
    f
}

// ---------------------------------------------------------------- install

/// Waits that tests shorten.
#[derive(Clone, Copy)]
pub struct Timing {
    pub reply: Duration,
    pub verify: Duration,
    /// After a failed rate change: the board returns to 115200 by itself after 2.5 s without a valid frame.
    pub fallback_wait: Duration,
    /// After `theme_baud_ok`: the board still has to drain its TX FIFO (40 ms sleep in th_set_baud) and re-open UART0
    /// (deinit, ring buffer, init). A probe sent earlier is lost, so the PC switches only after this.
    pub switch_wait: Duration,
    /// One probe's wait for its answer, and how many probes are sent at the new rate.
    pub probe_wait: Duration,
    pub probes: u32,
    /// After a failed or cancelled install: how long to wait for the board's `theme_abort_ok`.
    pub abort_wait: Duration,
}

impl Default for Timing {
    fn default() -> Self {
        Timing {
            reply: Duration::from_millis(1500),
            verify: Duration::from_secs(20),
            fallback_wait: Duration::from_millis(3200),
            switch_wait: Duration::from_millis(250),
            probe_wait: Duration::from_millis(400),
            probes: 4,
            abort_wait: Duration::from_millis(600),
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Progress {
    pub phase: &'static str,
    pub percent: u32,
    pub kbps: u32,
    pub baud: u32,
}

#[derive(Debug, PartialEq, Eq)]
pub struct Installed {
    pub slot: u8,
    pub baud: u32,
    /// Why the faster rates that were tried did not work (empty when the first one did or none was tried).
    pub note: String,
}

struct Session<'a> {
    tr: &'a mut dyn Transport,
    seq: u32,
    t: Timing,
    /// The first bytes of what `recv` skipped since it was cleared (log lines, damaged frames), for the failure reasons.
    junk: Vec<u8>,
    /// The rate the PC side is at now (the board follows it, or falls back to 115200 by itself after 3 s of silence).
    pc_baud: u32,
}

/// `61 62 63` for the first 64 bytes of `b`.
fn hex64(b: &[u8]) -> String {
    b.iter().take(64).map(|x| format!("{x:02x}")).collect::<Vec<_>>().join(" ")
}

impl Session<'_> {
    fn seq(&mut self) -> u32 {
        self.seq += 1;
        self.seq
    }

    fn line(&mut self, f: String) -> Result<(), String> {
        self.tr.write_line(&f).map_err(|e| format!("serial write failed: {e}"))
    }

    /// The next `theme_*` frame within `timeout` (other lines, the board's logs, are skipped).
    fn recv(&mut self, timeout: Duration) -> Result<Option<(String, Value)>, String> {
        let end = Instant::now() + timeout;
        loop {
            let left = end.saturating_duration_since(Instant::now());
            match self.tr.read_line(left.max(Duration::from_millis(1))).map_err(|e| format!("serial read failed: {e}"))? {
                Some(l) => {
                    if protocol::is_frame(&l) {
                        if let Ok(BoardFrame::Theme { kind, payload }) = protocol::parse_board(&l) {
                            return Ok(Some((kind, payload)));
                        }
                    }
                    if self.junk.len() < 64 {
                        self.junk.extend_from_slice(l.as_bytes());
                    }
                }
                None => {}
            }
            if Instant::now() >= end {
                return Ok(None);
            }
        }
    }

    /// `theme_begin` and the board's `theme_ready`: (slot, next offset).
    fn begin(&mut self, size: usize, crc: u32, slot: u8) -> Result<(u8, u32), String> {
        for _ in 0..3 {
            let f = begin_frame(self.seq(), size, crc, slot);
            self.line(f)?;
            let end = Instant::now() + self.t.reply;
            while let Some((kind, p)) = self.recv(end.saturating_duration_since(Instant::now()).max(Duration::from_millis(1)))? {
                match kind.as_str() {
                    "theme_ready" => return Ok((p["slot"].as_u64().unwrap_or(0) as u8, p["next"].as_u64().unwrap_or(0) as u32)),
                    "theme_err" => return Err(format!("the board refused the pack ({})", p["why"].as_str().unwrap_or("?"))),
                    _ => {}
                }
                if Instant::now() >= end {
                    break;
                }
            }
        }
        Err("the board does not answer theme_begin (is it running firmware 0.4.0?)".into())
    }

    /// The install is over (done, refused, failed or cancelled): let the board go back to 115200 before the PC does. The board
    /// sends its last frame (`theme_done`, `theme_err`, `theme_abort_ok`) at the rate it is at, then drains its TX FIFO and
    /// re-opens UART0 at 115200 (firmware th_set_baud: 40 ms + the driver's deinit/init). A PC that switches earlier talks to
    /// a board still at the fast rate, and the board is deaf while it re-opens, so the first hello would be lost.
    /// If the board never answers the abort, it falls back by itself after 3 s without a valid frame (AQ_XFER_FAST_TMO_MS);
    /// the hello retries in link.rs cover that case.
    fn settle(&mut self, aborted: bool, log: &mut dyn FnMut(&str)) {
        if aborted {
            let end = Instant::now() + self.t.abort_wait;
            while let Ok(Some((k, _))) = self.recv(end.saturating_duration_since(Instant::now()).max(Duration::from_millis(1))) {
                if k == "theme_abort_ok" {
                    break;
                }
                if Instant::now() >= end {
                    break;
                }
            }
        }
        if self.pc_baud != BASE_BAUD {
            log(&format!("waiting {} ms for the board to leave {}", self.t.switch_wait.as_millis(), self.pc_baud));
            std::thread::sleep(self.t.switch_wait);
        }
    }

    /// What `recv` skipped, for a failure reason.
    fn junk_note(&self) -> String {
        if self.junk.is_empty() { "nothing else received".into() } else { format!("other bytes received (first {}): {}", self.junk.len().min(64), hex64(&self.junk)) }
    }

    /// Switch both ends to `baud` and check with a probe. Err = the reason it did not work; the caller falls back to 115200.
    ///
    /// The order matters: the board answers `theme_baud_ok` at 115200, then drains its TX FIFO, re-opens UART0 at the new rate
    /// (about 40 ms plus the driver's deinit/init) and is deaf meanwhile. So the PC waits `switch_wait` before it
    /// changes its own rate, and the probe is repeated (a lost probe costs `probe_wait`, not the whole rate).
    fn try_baud(&mut self, baud: u32, log: &mut dyn FnMut(&str)) -> Result<(), String> {
        self.junk.clear();
        let f = baud_frame(self.seq(), baud);
        self.line(f)?;
        let end = Instant::now() + self.t.reply;
        loop {
            let left = end.saturating_duration_since(Instant::now()).max(Duration::from_millis(1));
            match self.recv(left)? {
                Some((k, _)) if k == "theme_baud_ok" => break,
                Some((k, p)) if k == "theme_err" => return Err(format!("the board refused theme_baud ({})", p["why"].as_str().unwrap_or("?"))),
                Some((k, _)) => log(&format!("  waiting for theme_baud_ok, got {k}")),
                None => {}
            }
            if Instant::now() >= end {
                return Err(format!("no theme_baud_ok within {} ms ({})", self.t.reply.as_millis(), self.junk_note()));
            }
        }
        std::thread::sleep(self.t.switch_wait);
        self.tr.set_baud(baud).map_err(|e| format!("set_baud({baud}) on the PC failed: {e}"))?;
        self.pc_baud = baud;
        let pad = "0123456789abcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-0123456789abcdef";
        self.junk.clear();
        for n in 1..=self.t.probes {
            let f = probe_frame(self.seq(), pad);
            self.line(f)?;
            let end = Instant::now() + self.t.probe_wait;
            loop {
                let left = end.saturating_duration_since(Instant::now()).max(Duration::from_millis(1));
                match self.recv(left)? {
                    Some((k, p)) if k == "theme_probe_ack" => {
                        if p["baud"].as_u64() == Some(baud as u64) && p["pad"].as_str() == Some(pad) {
                            if n > 1 {
                                log(&format!("  probe answered on try {n}"));
                            }
                            return Ok(());
                        }
                        return Err(format!("theme_probe_ack does not match: board says baud {} and pad {} bytes (pad should be {} bytes)", p["baud"], p["pad"].as_str().map_or(0, str::len), pad.len()));
                    }
                    Some((k, _)) => log(&format!("  waiting for theme_probe_ack, got {k}")),
                    None => {}
                }
                if Instant::now() >= end {
                    break;
                }
            }
        }
        Err(format!("no theme_probe_ack after {} probes of {} ms ({})", self.t.probes, self.t.probe_wait.as_millis(), self.junk_note()))
    }

    /// Back to 115200 on both ends and begin again (the board continues where it was).
    fn fall_back(&mut self, size: usize, crc: u32, slot: u8, log: &mut dyn FnMut(&str)) -> Result<u32, String> {
        let _ = self.tr.set_baud(BASE_BAUD);
        self.pc_baud = BASE_BAUD;
        log("back to 115200");
        std::thread::sleep(self.t.fallback_wait);
        Ok(self.begin(size, crc, slot)?.1)
    }
}

/// Install `pack` into slot `slot` (1 = A, 2 = B) of the board behind `tr`. `bauds` are the faster rates to try (empty: stay at
/// 115200). At the end the transport is at 115200 again, whatever happened. `cancel` stops the install between frames.
pub fn install(
    tr: &mut dyn Transport,
    pack: &[u8],
    slot: u8,
    bauds: &[u32],
    timing: Timing,
    cancel: &AtomicBool,
    log: &mut dyn FnMut(&str),
    progress: &mut dyn FnMut(&Progress),
) -> Result<Installed, String> {
    let info = parse(pack)?;
    if !(1..=2).contains(&slot) {
        return Err("no such slot".into());
    }
    let mut s = Session { tr, seq: 0, t: timing, junk: vec![], pc_baud: BASE_BAUD };
    let r = run(&mut s, pack, slot, &info, bauds, cancel, log, progress);
    if r.is_err() {
        let f = abort_frame(s.seq());
        let _ = s.line(f);
    }
    s.settle(r.is_err(), log);
    let _ = s.tr.set_baud(BASE_BAUD);
    log("serial port back at 115200");
    r
}

/// The serial rate self-test: for each rate of `bauds` switch both ends, send probes, report what happened, go back to 115200.
/// The board only takes `theme_baud` inside an install, so this opens one with a dummy size (the slot's first sector is
/// erased, like a delete; the caller must have asked for that) and aborts it at the end. Returns one line per rate.
pub fn baud_test(tr: &mut dyn Transport, slot: u8, bauds: &[u32], timing: Timing, log: &mut dyn FnMut(&str)) -> Result<Vec<(u32, Result<(), String>)>, String> {
    if !(1..=2).contains(&slot) {
        return Err("no such slot".into());
    }
    let mut s = Session { tr, seq: 0, t: timing, junk: vec![], pc_baud: BASE_BAUD };
    let (size, crc) = (8192usize, 0u32);
    s.begin(size, crc, slot)?;
    let mut out = vec![];
    for (i, &b) in bauds.iter().enumerate() {
        let r = s.try_baud(b, log);
        log(&match &r {
            Ok(()) => format!("{b}: OK"),
            Err(why) => format!("{b}: FAILED, {why}"),
        });
        out.push((b, r));
        let f = abort_frame(s.seq());
        let _ = s.line(f); // at the fast rate when it worked; ignored by a board that is deaf at this rate
        std::thread::sleep(Duration::from_millis(300));
        let _ = s.tr.set_baud(BASE_BAUD);
        if out[i].1.is_err() {
            std::thread::sleep(s.t.fallback_wait);
        }
        if i + 1 < bauds.len() {
            s.begin(size, crc, slot)?;
        }
    }
    let f = abort_frame(s.seq());
    let _ = s.line(f);
    Ok(out)
}

#[allow(clippy::too_many_arguments)]
fn run(
    s: &mut Session,
    pack: &[u8],
    want: u8,
    info: &PackInfo,
    bauds: &[u32],
    cancel: &AtomicBool,
    log: &mut dyn FnMut(&str),
    progress: &mut dyn FnMut(&Progress),
) -> Result<Installed, String> {
    let size = pack.len();
    let mut p = Progress { phase: "begin", percent: 0, kbps: 0, baud: BASE_BAUD };
    progress(&p);
    let (slot, mut next) = s.begin(size, info.crc, want)?;
    if slot != want {
        return Err(format!("the board chose slot {slot} instead of {want}"));
    }
    log(&format!("install into slot {slot}, first frame at {next}"));
    let mut notes: Vec<String> = vec![];
    for &b in bauds {
        p.phase = "baud";
        progress(&p);
        match s.try_baud(b, log) {
            Ok(()) => {
                p.baud = b;
                log(&format!("serial rate {b}"));
                break;
            }
            Err(why) => {
                log(&format!("rate {b} did not work: {why}"));
                notes.push(format!("{b}: {why}"));
            }
        }
        next = s.fall_back(size, info.crc, want, log)?;
    }

    p.phase = "send";
    let (start, mut got, mut retries) = (Instant::now(), 0usize, 0u32);
    let mut last_report = Instant::now();
    while (next as usize) != size {
        if cancel.load(Ordering::Acquire) {
            return Err("cancelled".into());
        }
        let off = next as usize;
        let len = FRAME_DATA.min(size - off);
        s.tr.write_bytes(&data_frame(off as u32, &pack[off..off + len])).map_err(|e| format!("serial write failed: {e}"))?;
        match s.recv(s.t.reply)? {
            Some((k, q)) if k == "theme_ack" => {
                let n = q["next"].as_u64().unwrap_or(next as u64) as u32;
                if n != next {
                    got += len;
                    next = n;
                    retries = 0;
                }
            }
            Some((k, q)) if k == "theme_nak" => {
                next = q["next"].as_u64().unwrap_or(next as u64) as u32;
                retries += 1;
            }
            Some((k, q)) if k == "theme_err" => return Err(format!("the board stopped the install ({})", q["why"].as_str().unwrap_or("?"))),
            _ => retries += 1,
        }
        if retries > 5 {
            if p.baud == BASE_BAUD {
                return Err("the board stopped answering".into());
            }
            log(&format!("rate {} stopped answering during the transfer", p.baud));
            notes.push(format!("{}: the data frames stopped being answered ({})", p.baud, s.junk_note()));
            next = s.fall_back(size, info.crc, want, log)?;
            p.baud = BASE_BAUD;
            retries = 0;
        }
        if last_report.elapsed() >= Duration::from_millis(200) || (next as usize) == size {
            last_report = Instant::now();
            p.percent = (got * 100 / size) as u32;
            p.kbps = (got as f64 / 1024.0 / start.elapsed().as_secs_f64().max(0.001)) as u32;
            progress(&p);
        }
    }
    p.phase = "verify";
    p.percent = 100;
    progress(&p);
    let f = end_frame(s.seq());
    s.line(f)?;
    let end = Instant::now() + s.t.verify;
    while let Some((k, q)) = s.recv(end.saturating_duration_since(Instant::now()).max(Duration::from_millis(1)))? {
        match k.as_str() {
            "theme_done" => {
                log("the board verified the pack");
                return Ok(Installed { slot: q["slot"].as_u64().unwrap_or(slot as u64) as u8, baud: p.baud, note: notes.join("; ") });
            }
            "theme_err" => return Err(format!("the board refused the pack after the check ({})", q["why"].as_str().unwrap_or("?"))),
            _ => {}
        }
        if Instant::now() >= end {
            break;
        }
    }
    Err("no answer to theme_end".into())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::VecDeque;
    use std::io;
    use std::time::{Duration, Instant};

    // ---- a pack file built like the real packs (sections are filler, names and colours are real)
    fn make_pack(name_en: &str, colors: [[u8; 3]; 6], extra: usize) -> Vec<u8> {
        let ids: Vec<u16> = (1..=9).collect();
        let dir_end = HEADER_LEN + ids.len() * 16;
        let mut body = Vec::new();
        let mut dir = Vec::new();
        let mut off = dir_end;
        for &id in &ids {
            let data: Vec<u8> = if id == SEC_PARAMS {
                let mut p: Vec<u8> = colors.iter().flatten().copied().collect();
                p.resize(128, 0);
                p
            } else if id == SEC_PREVIEW {
                b"\x89PNG-test".to_vec()
            } else {
                vec![id as u8; 100 + extra / 9]
            };
            let pad = (4 - off % 4) % 4;
            body.extend(std::iter::repeat(0).take(pad));
            off += pad;
            dir.extend_from_slice(&id.to_le_bytes());
            dir.extend_from_slice(&0u16.to_le_bytes());
            dir.extend_from_slice(&(off as u32).to_le_bytes());
            dir.extend_from_slice(&(data.len() as u32).to_le_bytes());
            dir.extend_from_slice(&0u32.to_le_bytes());
            off += data.len();
            body.extend_from_slice(&data);
        }
        let pad = (4 - off % 4) % 4;
        body.extend(std::iter::repeat(0).take(pad));
        let total = off + pad;
        let mut data = dir.clone();
        data.extend_from_slice(&body);
        let dcrc = crc32(0, &data);
        let mut h = vec![0u8; HEADER_LEN];
        h[..4].copy_from_slice(b"AQTP");
        h[4..6].copy_from_slice(&PACK_VERSION.to_le_bytes());
        h[8..12].copy_from_slice(&(total as u32).to_le_bytes());
        h[12..16].copy_from_slice(&(HEADER_LEN as u32).to_le_bytes());
        h[16..18].copy_from_slice(&(ids.len() as u16).to_le_bytes());
        h[18..20].copy_from_slice(&4096u16.to_le_bytes());
        h[24..28].copy_from_slice(&dcrc.to_le_bytes());
        h[28..32].copy_from_slice(&dcrc.to_le_bytes());
        h[32..32 + "测试".len()].copy_from_slice("测试".as_bytes());
        h[64..64 + name_en.len()].copy_from_slice(name_en.as_bytes());
        let hc = crc32(0, &h[..252]);
        h[252..256].copy_from_slice(&hc.to_le_bytes());
        h.extend_from_slice(&data);
        h
    }

    const COLORS: [[u8; 3]; 6] = [[255, 150, 60], [47, 120, 235], [170, 230, 90], [240, 110, 200], [60, 220, 180], [155, 123, 255]];

    /// The board's side of the protocol (a port of aq_theme_xfer.c, flash in memory), behind the `Transport` trait.
    struct MockBoard {
        out: VecDeque<String>,
        buf: Vec<u8>,
        flash: Vec<u8>,
        sec: Vec<u8>,
        size: usize,
        crc: u32,
        next: usize,
        active: bool,
        baud_pc: u32,
        baud_board: u32,
        /// the board cannot do this rate (nothing comes back at it)
        max_baud: u32,
        /// drop the answer to the n-th data frame once (the Companion must resend)
        drop_ack_at: Option<usize>,
        corrupt_frame_at: Option<usize>,
        frames: usize,
        done: bool,
        begins: usize,
        slot: u8,
        /// the board is still re-opening UART0 after the rate change: this many probes at the new rate get no answer
        deaf_probes: usize,
        /// the board's side never says theme_baud_ok
        mute_baud_ok: bool,
        /// after its last frame the board needs this long to be back at 115200 (th_set_baud: FIFO drain, UART0 re-open);
        /// it hears nothing and answers nothing meanwhile
        return_delay: Duration,
        return_at: Option<Instant>,
        /// the check at theme_end fails (theme_err)
        bad_verify: bool,
    }

    impl MockBoard {
        fn new(max_baud: u32) -> Self {
            MockBoard { out: VecDeque::new(), buf: vec![], flash: vec![0xFF; 2 * 0x16F000], sec: vec![0; 4096], size: 0, crc: 0, next: 0, active: false, baud_pc: 115_200, baud_board: 115_200, max_baud, drop_ack_at: None, corrupt_frame_at: None, frames: 0, done: false, begins: 0, slot: 0, deaf_probes: 0, mute_baud_ok: false, return_delay: Duration::ZERO, return_at: None, bad_verify: false }
        }

        /// The board's own return to 115200, after the delay.
        fn leave_fast(&mut self) {
            self.return_at = Some(Instant::now() + self.return_delay);
        }

        fn tick(&mut self) {
            if self.return_at.is_some_and(|t| Instant::now() >= t) {
                self.return_at = None;
                self.baud_board = 115_200;
            }
        }

        fn deaf(&self) -> bool {
            self.return_at.is_some()
        }

        fn say(&mut self, kind: &str, payload: &str) {
            if self.baud_pc == self.baud_board {
                self.out.push_back(protocol::seal(&format!("{{\"v\":1,\"seq\":1,\"type\":\"{kind}\",\"payload\":{{{payload}}}}}")).trim_end().to_string());
            }
        }

        fn line(&mut self, l: &str) {
            self.tick();
            if self.deaf() {
                return; // re-opening UART0
            }
            let v: Value = serde_json::from_str(l.rsplit_once('*').unwrap().0).unwrap();
            let p = &v["payload"];
            match v["type"].as_str().unwrap() {
                "theme_begin" => {
                    self.begins += 1;
                    self.slot = p["slot"].as_u64().unwrap() as u8; // the board needs the slot named
                    let (size, crc) = (p["size"].as_u64().unwrap() as usize, u32::from_str_radix(p["crc"].as_str().unwrap(), 16).unwrap());
                    if !(self.active && self.size == size && self.crc == crc) {
                        self.size = size;
                        self.crc = crc;
                        self.next = 4096;
                        self.flash[..4096].fill(0xFF);
                    }
                    self.active = true;
                    let n = self.next;
                    let s = self.slot;
                    self.say("theme_ready", &format!("\"slot\":{s},\"next\":{n},\"max\":{MAX_PACK}"));
                }
                "theme_baud" => {
                    let b = p["baud"].as_u64().unwrap() as u32;
                    if !self.mute_baud_ok {
                        self.say("theme_baud_ok", &format!("\"baud\":{b}"));
                    }
                    self.baud_board = b;
                }
                "theme_probe" => {
                    if self.baud_board > self.max_baud {
                        return; // garbled at this rate: nothing valid comes back
                    }
                    if self.deaf_probes > 0 && self.baud_board != 115_200 {
                        self.deaf_probes -= 1;
                        return;
                    }
                    let (b, pad) = (self.baud_board, p["pad"].as_str().unwrap().to_string());
                    self.say("theme_probe_ack", &format!("\"baud\":{b},\"pad\":\"{pad}\""));
                }
                "theme_end" => {
                    let ok = !self.bad_verify && self.next == self.size && crc32(0, &self.flash[256..self.size]) == self.crc;
                    if ok {
                        self.done = true;
                        self.active = false;
                        let s = self.slot;
                        self.say("theme_done", &format!("\"slot\":{s}"));
                    } else {
                        self.say("theme_err", "\"why\":\"verify\"");
                    }
                    self.leave_fast();
                }
                "theme_abort" => {
                    self.active = false;
                    let s = self.slot;
                    self.say("theme_abort_ok", &format!("\"slot\":{s}"));
                    self.leave_fast();
                }
                "hello" => {
                    self.say("hello_ack", "\"fw\":\"0.4.10\",\"crew\":1,\"slots\":6,\"proto\":1");
                }
                _ => {}
            }
        }

        fn data(&mut self, f: &[u8]) {
            self.frames += 1;
            let idx = self.frames;
            let (off, len) = (rd32(f, 2) as usize, u16::from_le_bytes([f[6], f[7]]) as usize);
            if self.baud_pc != self.baud_board || f.len() != 12 + len || rd32(f, 8 + len) != crc32(0, &f[2..8 + len]) {
                let n = self.next;
                self.say("theme_nak", &format!("\"next\":{n}"));
                return;
            }
            if off != self.next {
                let n = self.next;
                self.say("theme_nak", &format!("\"next\":{n}"));
                return;
            }
            self.sec[off % 4096..off % 4096 + len].copy_from_slice(&f[8..8 + len]);
            let s = off / 4096;
            let sec_end = ((s + 1) * 4096).min(self.size);
            if off + len < sec_end {
                self.next = off + len;
            } else {
                let have = sec_end - s * 4096;
                self.flash[s * 4096..s * 4096 + have].copy_from_slice(&self.sec[..have]);
                let ns = self.size.div_ceil(4096);
                self.next = if s == 0 { self.size } else if s + 1 == ns { 0 } else { (s + 1) * 4096 };
            }
            if self.drop_ack_at == Some(idx) {
                return;
            }
            let n = self.next;
            self.say("theme_ack", &format!("\"next\":{n}"));
        }
    }

    impl Transport for MockBoard {
        fn read_line(&mut self, _t: Duration) -> io::Result<Option<String>> {
            self.tick();
            Ok(self.out.pop_front())
        }
        fn write_line(&mut self, line: &str) -> io::Result<()> {
            if self.baud_pc == self.baud_board {
                self.line(line.trim_end());
            }
            Ok(())
        }
        fn write_bytes(&mut self, b: &[u8]) -> io::Result<()> {
            self.buf.clear();
            let mut f = b.to_vec();
            if self.corrupt_frame_at == Some(self.frames + 1) {
                f[20] ^= 4;
            }
            self.data(&f);
            Ok(())
        }
        fn set_baud(&mut self, baud: u32) -> io::Result<()> {
            self.tick();
            self.baud_pc = baud;
            self.out.clear(); // what was waiting at the old rate is noise
            if baud == 115_200 && self.baud_board != 115_200 && self.return_at.is_none() {
                self.baud_board = 115_200; // the board's own 3 s timeout
            }
            Ok(())
        }
        fn describe(&self) -> String {
            "mock".into()
        }
    }

    fn fast() -> Timing {
        Timing { reply: Duration::from_millis(5), verify: Duration::from_millis(50), fallback_wait: Duration::from_millis(1), switch_wait: Duration::from_millis(1), probe_wait: Duration::from_millis(5), probes: 3, abort_wait: Duration::from_millis(5) }
    }

    fn run_install(b: &mut MockBoard, pack: &[u8], bauds: &[u32]) -> Result<Installed, String> {
        let mut l = Vec::new();
        install(b, pack, 1, bauds, fast(), &AtomicBool::new(false), &mut |s| l.push(s.to_string()), &mut |_| {})
    }

    #[test]
    fn the_target_slot_is_named_in_the_begin_frame_and_nothing_else_is_accepted() {
        let pack = make_pack("A", COLORS, 5_000);
        let mut b = MockBoard::new(921_600);
        let mut l = Vec::new();
        let r = install(&mut b, &pack, 2, &[], fast(), &AtomicBool::new(false), &mut |s| l.push(s.to_string()), &mut |_| {}).unwrap();
        assert_eq!((r.slot, b.slot), (2, 2));
        assert!(begin_frame(1, 1000, 0xAB, 2).contains("\"slot\":2"));
        for bad in [0u8, 3] {
            let mut b = MockBoard::new(921_600);
            assert!(install(&mut b, &pack, bad, &[], fast(), &AtomicBool::new(false), &mut |_| {}, &mut |_| {}).is_err());
            assert_eq!(b.begins, 0); // refused before a single frame is sent
        }
    }

    #[test]
    fn base64_round_trips_and_refuses_junk() {
        for n in 0..9 {
            let d: Vec<u8> = (0..n as u8).map(|i| i.wrapping_mul(37)).collect();
            assert_eq!(b64_decode(&b64_encode(&d)).unwrap(), d);
        }
        assert_eq!(b64_encode(b"Man"), "TWFu");
        assert_eq!(b64_encode(b"Ma"), "TWE=");
        assert!(b64_decode("TW*u").is_err());
    }

    #[test]
    fn crc_is_the_standard_one_and_frames_match_the_firmware_test_vector() {
        assert_eq!(crc32(0, b"123456789"), 0xCBF4_3926);
        assert_eq!(crc32(crc32(0, b"1234"), b"56789"), 0xCBF4_3926);
        let payload: Vec<u8> = (0..8).collect();
        // the same 20 bytes as firmware/tests/test_040.inc (test_040_xfer, golden)
        assert_eq!(data_frame(4096, &payload), vec![0xa5, 0x5a, 0x00, 0x10, 0x00, 0x00, 0x08, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x1f, 0x28, 0xe3, 0x9b]);
        assert!(begin_frame(1, 1000, 0xAB, 1).contains("\"crc\":\"000000AB\"") && begin_frame(1, 1000, 0xAB, 1).ends_with('\n'));
    }

    #[test]
    fn a_pack_is_read_and_every_damage_is_refused() {
        let p = make_pack("Koi Pond", COLORS, 0);
        let i = parse(&p).unwrap();
        assert_eq!((i.name_en.as_str(), i.name_zh.as_str(), i.size), ("Koi Pond", "测试", p.len()));
        assert_eq!(i.colors, ["#FF963C", "#2F78EB", "#AAE65A", "#F06EC8", "#3CDCB4", "#9B7BFF"]);
        assert_eq!(i.preview, b"\x89PNG-test");
        assert!(parse(&p[..p.len() - 4]).is_err() && parse(&p[..100]).is_err() && parse(b"").is_err());
        let mut q = p.clone();
        q[0] ^= 1;
        assert!(parse(&q).is_err());
        let mut q = p.clone();
        q[33] ^= 0x10; // a name byte: the header CRC
        assert!(parse(&q).unwrap_err().contains("header"));
        let mut q = p.clone();
        let n = q.len() / 2;
        q[n] ^= 1; // the data CRC
        assert!(parse(&q).unwrap_err().contains("CRC"));
        // a directory entry that points past the end, with CRCs that are right again
        let mut q = p.clone();
        q[HEADER_LEN + 4..HEADER_LEN + 8].copy_from_slice(&(p.len() as u32 + 8).to_le_bytes());
        let d = crc32(0, &q[HEADER_LEN..]);
        q[24..28].copy_from_slice(&d.to_le_bytes());
        let h = crc32(0, &q[..252]);
        q[252..256].copy_from_slice(&h.to_le_bytes());
        assert!(parse(&q).unwrap_err().contains("outside"));
        // format 2 (firmware 0.4.4-0.4.7), header CRC right: refused with the hint to rebuild it
        let mut q = p.clone();
        q[4..6].copy_from_slice(&2u16.to_le_bytes());
        let h = crc32(0, &q[..252]);
        q[252..256].copy_from_slice(&h.to_le_bytes());
        let e = parse(&q).unwrap_err();
        assert!(e.contains("old pack format") && e.contains("重新打包"), "{e}");
    }

    #[test]
    fn the_repository_packs_are_format_3() {
        // every themes/<name>/package/<name>.aqtheme there is (the classic one at least); a file that is not a pack yet
        // (a pointer text of the large-file store) is skipped
        let dir = format!("{}/../../themes", env!("CARGO_MANIFEST_DIR"));
        let mut n = 0;
        for e in std::fs::read_dir(&dir).unwrap().flatten() {
            let name = e.file_name().to_string_lossy().to_string();
            let path = format!("{dir}/{name}/package/{name}.aqtheme");
            let Ok(b) = std::fs::read(&path) else { continue };
            if !b.starts_with(b"AQTP") {
                continue;
            }
            assert!(parse(&b).is_ok(), "{path}: {:?}", parse(&b).err());
            n += 1;
        }
        assert!(n >= 1);
    }

    #[test]
    fn a_pack_installs_at_the_fast_rate_and_ends_at_115200() {
        let pack = make_pack("A", COLORS, 20_000);
        let mut b = MockBoard::new(921_600);
        let r = run_install(&mut b, &pack, &FAST_BAUDS).unwrap();
        assert_eq!(r, Installed { slot: 1, baud: 921_600, note: String::new() });
        assert!(b.done && b.flash[..pack.len()] == pack[..]);
        assert_eq!((b.baud_pc, b.baud_board), (115_200, 115_200));
    }

    #[test]
    fn a_rate_the_board_cannot_do_falls_back_one_step_at_a_time() {
        let pack = make_pack("A", COLORS, 20_000);
        let mut b = MockBoard::new(460_800); // 921600 does not come through, 460800 does
        assert_eq!(run_install(&mut b, &pack, &FAST_BAUDS).unwrap().baud, 460_800);
        assert!(b.flash[..pack.len()] == pack[..] && b.begins == 2);
        let mut b = MockBoard::new(115_200); // neither: the install goes on at 115200
        let r = run_install(&mut b, &pack, &FAST_BAUDS).unwrap();
        assert_eq!(r.baud, BASE_BAUD);
        assert!(b.flash[..pack.len()] == pack[..] && b.begins == 3 && b.done);
        let mut b = MockBoard::new(921_600); // no fast rate asked
        assert_eq!(run_install(&mut b, &pack, &[]).unwrap().baud, BASE_BAUD);
    }

    #[test]
    fn a_board_that_is_slow_to_reopen_its_uart_still_gets_the_fast_rate() {
        // firmware th_set_baud sleeps 40 ms and re-opens UART0: the first probes at the new rate used to be lost, and the
        // single probe of 0.4.4 made every rate "not work"; probes are repeated now
        let pack = make_pack("A", COLORS, 20_000);
        let mut b = MockBoard::new(921_600);
        b.deaf_probes = 2;
        let r = run_install(&mut b, &pack, &FAST_BAUDS).unwrap();
        assert_eq!((r.baud, r.note.as_str()), (921_600, ""));
        let mut b = MockBoard::new(921_600);
        b.deaf_probes = 3; // deaf for every probe of the first rate: it fails and says why, the next rate works
        let r = run_install(&mut b, &pack, &FAST_BAUDS).unwrap();
        assert_eq!(r.baud, 460_800);
        assert!(r.note.starts_with("921600: no theme_probe_ack after 3 probes of 5 ms"), "{}", r.note);
    }

    #[test]
    fn every_failed_rate_says_why() {
        let pack = make_pack("A", COLORS, 5_000);
        let mut b = MockBoard::new(115_200);
        let r = run_install(&mut b, &pack, &FAST_BAUDS).unwrap();
        assert_eq!(r.baud, BASE_BAUD);
        assert!(r.note.contains("921600: no theme_probe_ack") && r.note.contains("460800: no theme_probe_ack"), "{}", r.note);
        let mut b = MockBoard::new(921_600);
        b.mute_baud_ok = true;
        let r = run_install(&mut b, &pack, &[460_800]).unwrap();
        assert!(r.note.starts_with("460800: no theme_baud_ok within 5 ms"), "{}", r.note);
        assert_eq!(hex64(b"ab\n"), "61 62 0a");
        assert_eq!(hex64(&[0u8; 100]).split(' ').count(), 64);
    }

    #[test]
    fn the_self_test_reports_each_rate_and_ends_at_115200() {
        let mut b = MockBoard::new(460_800);
        let mut l = Vec::new();
        let r = baud_test(&mut b, 1, &[921_600, 460_800, 230_400], fast(), &mut |s| l.push(s.to_string())).unwrap();
        assert_eq!(r.iter().map(|(x, ok)| (*x, ok.is_ok())).collect::<Vec<_>>(), [(921_600, false), (460_800, true), (230_400, true)]);
        assert!(l.iter().any(|s| s.starts_with("921600: FAILED")) && l.iter().any(|s| s == "460800: OK"), "{l:?}");
        assert_eq!((b.baud_pc, b.baud_board), (115_200, 115_200));
        assert!(!b.active);
        assert!(baud_test(&mut MockBoard::new(921_600), 3, &[921_600], fast(), &mut |_| {}).is_err());
    }

    /// Timing with a board that needs 10 ms to re-open its UART at the end, and a PC that waits `switch_wait` for it.
    fn settle_timing(switch_ms: u64) -> Timing {
        Timing { switch_wait: Duration::from_millis(switch_ms), ..fast() }
    }

    /// The link is back: a hello at 115200 is answered.
    fn hello_is_answered(b: &mut MockBoard) -> bool {
        std::thread::sleep(Duration::from_millis(30));
        b.write_line(protocol::hello(1).trim_end()).unwrap();
        matches!(b.read_line(Duration::from_millis(1)), Ok(Some(l)) if l.contains("hello_ack"))
    }

    #[test]
    fn after_a_done_a_failed_check_and_a_cancel_both_ends_are_at_115200_and_hello_is_answered() {
        let pack = make_pack("A", COLORS, 20_000);
        let run = |b: &mut MockBoard, cancel: bool| install(b, &pack, 1, &FAST_BAUDS, settle_timing(30), &AtomicBool::new(cancel), &mut |_| {}, &mut |_| {});
        // done
        let mut b = MockBoard::new(921_600);
        b.return_delay = Duration::from_millis(10);
        assert_eq!(run(&mut b, false).unwrap().baud, 921_600);
        assert_eq!((b.baud_pc, b.baud_board), (115_200, 115_200));
        assert!(hello_is_answered(&mut b));
        // the board refuses the pack after the check (theme_err), the PC was at 921600
        let mut b = MockBoard::new(921_600);
        b.return_delay = Duration::from_millis(10);
        b.bad_verify = true;
        assert!(run(&mut b, false).is_err());
        assert_eq!((b.baud_pc, b.baud_board), (115_200, 115_200));
        assert!(hello_is_answered(&mut b));
        // cancelled at 921600: the abort is sent at the fast rate and answered before the PC switches
        let mut b = MockBoard::new(921_600);
        b.return_delay = Duration::from_millis(10);
        assert_eq!(run(&mut b, true).unwrap_err(), "cancelled");
        assert_eq!((b.baud_pc, b.baud_board), (115_200, 115_200));
        assert!(hello_is_answered(&mut b));
    }

    #[test]
    fn a_pc_that_switches_before_the_board_has_left_the_fast_rate_loses_its_hello() {
        // what 0.4.6 did: set_baud(115200) right after theme_done (the board was still re-opening UART0 at 115200)
        let pack = make_pack("A", COLORS, 5_000);
        let mut b = MockBoard::new(921_600);
        b.return_delay = Duration::from_millis(50);
        assert!(install(&mut b, &pack, 1, &FAST_BAUDS, settle_timing(0), &AtomicBool::new(false), &mut |_| {}, &mut |_| {}).is_ok());
        b.write_line(protocol::hello(1).trim_end()).unwrap();
        assert!(b.read_line(Duration::from_millis(1)).unwrap().is_none());
    }

    #[test]
    fn a_lost_answer_and_a_flipped_bit_are_resent() {
        let pack = make_pack("A", COLORS, 20_000);
        let mut b = MockBoard::new(921_600);
        b.drop_ack_at = Some(3); // the answer to the third frame never arrives: the frame is sent again, the board answers with its next offset
        b.corrupt_frame_at = Some(6);
        assert!(run_install(&mut b, &pack, &[921_600]).is_ok());
        assert!(b.flash[..pack.len()] == pack[..]);
    }

    #[test]
    fn a_dead_board_and_a_cancel_end_with_an_error_and_115200() {
        let pack = make_pack("A", COLORS, 5_000);
        let mut b = MockBoard::new(921_600);
        b.baud_board = 460_800; // answers nothing: begin fails
        assert!(run_install(&mut b, &pack, &[]).unwrap_err().contains("does not answer"));
        assert_eq!(b.baud_pc, 115_200);
        let mut b = MockBoard::new(921_600);
        let cancel = AtomicBool::new(true);
        let r = install(&mut b, &pack, 1, &[921_600], fast(), &cancel, &mut |_| {}, &mut |_| {});
        assert_eq!(r.unwrap_err(), "cancelled");
        assert_eq!(b.baud_pc, 115_200);
        let mut bad = pack.clone();
        bad[100] ^= 1;
        assert!(run_install(&mut MockBoard::new(921_600), &bad, &[]).is_err()); // a damaged file never reaches the board
    }
}
