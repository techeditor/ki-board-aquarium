//! Crew Link frames (docs/crew-link-protocol.md): JSON Lines with an XOR checksum, version 1.
//!
//! Mirrors firmware/aquarium/src/aq_crew.c. Only flat objects with integer and plain string values are used, so the
//! board parses them with a tiny key lookup. The module has no I/O and no dependency on the rest of the crate, so the
//! keyboard Companion can take it over (next to its own display protocol) when the two Companions are merged.

use serde_json::Value;

pub const PROTO_VERSION: u32 = 1;
pub const SLOTS: usize = 6;
/// Longest session title in a frame, in bytes of UTF-8, cut on a character boundary (firmware 0.3.2 shows up to two lines).
pub const TITLE_MAX: usize = 48;
/// Longest tool name in a frame, in bytes.
pub const TOOL_MAX: usize = 15;
/// What the window keeps of a title (the page is not limited to what the board gets).
pub const TITLE_SHOWN_MAX: usize = 120;
/// Longest frame the board accepts, including `*HH`.
pub const FRAME_MAX: usize = 300;

/// Agent state of one watched session (the `st` field).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum State {
    Off,
    Idle,
    Running,
    Tool,
    Waiting,
    Error,
    Done,
}

impl State {
    pub fn name(self) -> &'static str {
        match self {
            State::Off => "off",
            State::Idle => "idle",
            State::Running => "running",
            State::Tool => "tool",
            State::Waiting => "waiting",
            State::Error => "error",
            State::Done => "done",
        }
    }
}

/// The slot colours of the built-in "Classic" theme (`#RRGGBB`), used until the board reports its theme (`theme_info`).
pub const CLASSIC_COLORS: [&str; SLOTS] = ["#FF9640", "#2F78EB", "#AAE65A", "#F06EC8", "#3CDCB4", "#9B7BFF"];

pub fn xor(bytes: &[u8]) -> u8 {
    bytes.iter().fold(0, |a, b| a ^ b)
}

/// `json` + `*HH` + newline.
pub fn seal(json: &str) -> String {
    format!("{json}*{:02X}\n", xor(json.as_bytes()))
}

/// Make a string safe for a frame: control characters, `"` and `\` become spaces, runs of white space collapse, the
/// result is cut to `max` bytes on a character boundary.
pub fn sanitize(s: &str, max: usize) -> String {
    let flat: String = s
        .chars()
        .map(|c| if c.is_control() || c == '"' || c == '\\' { ' ' } else { c })
        .collect::<String>()
        .split_whitespace()
        .collect::<Vec<_>>()
        .join(" ");
    let mut end = flat.len().min(max);
    while !flat.is_char_boundary(end) {
        end -= 1;
    }
    flat[..end].to_string()
}

/// The short instance tag put in front of a remote session's title: the instance name cut to 4 characters (12 bytes)
/// and a full-width colon `：`. The board's font has no half-width `·`, so that is replaced by `-`.
pub fn instance_prefix(name: &str) -> String {
    let name = sanitize(&name.replace('\u{b7}', "-"), 40);
    let mut tag = String::new();
    for c in name.chars().take(4) {
        if tag.len() + c.len_utf8() > 12 {
            break;
        }
        tag.push(c);
    }
    let tag = tag.trim_end_matches(['-', '_', '.', ' ']);
    if tag.is_empty() {
        String::new()
    } else {
        format!("{tag}：")
    }
}

pub fn hello(seq: u32) -> String {
    seal(&format!(
        "{{\"v\":{PROTO_VERSION},\"seq\":{seq},\"type\":\"hello\",\"payload\":{{\"app\":\"aq-companion\",\"ver\":{PROTO_VERSION}}}}}"
    ))
}

pub fn ping(seq: u32, rev: u32) -> String {
    seal(&format!("{{\"v\":{PROTO_VERSION},\"seq\":{seq},\"type\":\"ping\",\"payload\":{{\"rev\":{rev}}}}}"))
}

pub fn state(seq: u32, slot: usize, st: State, title: &str, tool: &str, rev: u32) -> String {
    seal(&format!(
        "{{\"v\":{PROTO_VERSION},\"seq\":{seq},\"type\":\"state\",\"payload\":{{\"slot\":{slot},\"st\":\"{}\",\"title\":\"{}\",\"tool\":\"{}\",\"rev\":{rev}}}}}",
        st.name(),
        sanitize(title, TITLE_MAX),
        sanitize(tool, TOOL_MAX)
    ))
}

/// A frame from the board.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum BoardFrame {
    HelloAck { fw: String, crew: bool, slots: u32 },
    Pong { rev: u32, up_ms: u64, alert: u32 },
    /// `slot` 255 = all pending alerts.
    Ack { slot: u32, why: String },
    /// A `theme_*` frame: the type and the payload object, read by `theme.rs`.
    Theme { kind: String, payload: Value },
    Other(String),
}

/// 1 when the line is a Crew Link frame (the board's logs and answers start with `#`).
pub fn is_frame(line: &str) -> bool {
    line.starts_with("{\"v\":")
}

/// Check the checksum and decode a frame from the board.
pub fn parse_board(line: &str) -> Result<BoardFrame, String> {
    let line = line.trim_end_matches(['\r', '\n', ' ']);
    let (json, hex) = line.rsplit_once('*').ok_or("no checksum")?;
    let want = u8::from_str_radix(hex, 16).map_err(|_| "bad checksum digits".to_string())?;
    if hex.len() != 2 || xor(json.as_bytes()) != want {
        return Err("checksum mismatch".into());
    }
    let v: Value = serde_json::from_str(json).map_err(|e| format!("bad json: {e}"))?;
    if v["v"].as_u64() != Some(PROTO_VERSION as u64) {
        return Err("unsupported version".into());
    }
    let p = &v["payload"];
    let num = |k: &str| p[k].as_u64().unwrap_or(0);
    Ok(match v["type"].as_str().unwrap_or("") {
        "hello_ack" => BoardFrame::HelloAck {
            fw: p["fw"].as_str().unwrap_or("").to_string(),
            crew: num("crew") != 0,
            slots: num("slots") as u32,
        },
        "pong" => BoardFrame::Pong { rev: num("rev") as u32, up_ms: num("up"), alert: num("alert") as u32 },
        "ack" => BoardFrame::Ack { slot: num("slot") as u32, why: p["why"].as_str().unwrap_or("").to_string() },
        other if other.starts_with("theme_") => BoardFrame::Theme { kind: other.to_string(), payload: p.clone() },
        other => BoardFrame::Other(other.to_string()),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn frames_carry_a_checksum_the_board_accepts() {
        let f = state(7, 2, State::Tool, "build \"x\"\n", "fs_write", 9);
        let body = f.trim_end();
        let (json, hex) = body.rsplit_once('*').unwrap();
        assert_eq!(u8::from_str_radix(hex, 16).unwrap(), xor(json.as_bytes()));
        assert!(is_frame(&f) && f.ends_with('\n') && f.len() <= FRAME_MAX);
        assert!(json.contains("\"st\":\"tool\"") && json.contains("\"title\":\"build x\""));
        assert!(!json.contains('\\'));
    }

    #[test]
    fn sanitize_cuts_on_a_character_boundary() {
        assert_eq!(sanitize("0123456789abcd中文", 15), "0123456789abcd");
        assert_eq!(sanitize(&"a".repeat(60), TITLE_MAX).len(), 48);
        assert_eq!(sanitize(&format!("{}中", "a".repeat(47)), TITLE_MAX).len(), 47); // the character would cross byte 48
        assert_eq!(sanitize("a\tb\\c\"d", 15), "a b c d");
        assert_eq!(sanitize("中文标题", 6), "中文");
        assert_eq!(sanitize("", 15), "");
    }

    #[test]
    fn the_instance_tag_is_short_and_has_no_middle_dot() {
        assert_eq!(instance_prefix("实验机"), "实验机：");
        assert_eq!(instance_prefix("dev-box"), "dev：");
        assert_eq!(instance_prefix("很长的实例名字"), "很长的实：");
        assert_eq!(instance_prefix(""), "");
        assert_eq!(instance_prefix("a\u{b7}b"), "a-b：");
        // tag + title is cut to 48 bytes on a character boundary: the tag stays, the title is cut
        let t = sanitize(&format!("{}{}", instance_prefix("很长的实例名"), "中文标题".repeat(10)), TITLE_MAX);
        assert!(t.len() <= TITLE_MAX && t.starts_with("很长的实："), "{t}");
    }

    #[test]
    fn the_longest_state_frame_fits_the_board() {
        let f = state(4_000_000_000, 3, State::Waiting, &"中".repeat(20), "中中中中中", 4_000_000_000);
        assert!(f.contains(&"中".repeat(16)) && !f.contains(&"中".repeat(17))); // 48 bytes = 16 characters
        assert!(f.len() <= FRAME_MAX, "{}", f.len());
    }

    #[test]
    fn board_frames_are_parsed_and_bad_ones_refused() {
        let ack = seal("{\"v\":1,\"seq\":3,\"type\":\"ack\",\"payload\":{\"slot\":255,\"why\":\"knob\"}}");
        assert_eq!(parse_board(&ack), Ok(BoardFrame::Ack { slot: 255, why: "knob".into() }));
        let pong = seal("{\"v\":1,\"seq\":4,\"type\":\"pong\",\"payload\":{\"rev\":7,\"up\":1234,\"alert\":1,\"conn\":1}}");
        assert_eq!(parse_board(&pong), Ok(BoardFrame::Pong { rev: 7, up_ms: 1234, alert: 1 }));
        let hello = seal("{\"v\":1,\"seq\":1,\"type\":\"hello_ack\",\"payload\":{\"fw\":\"0.3.0\",\"crew\":0,\"slots\":4,\"proto\":1}}");
        assert_eq!(parse_board(&hello), Ok(BoardFrame::HelloAck { fw: "0.3.0".into(), crew: false, slots: 4 }));
        let mut bad = pong.clone();
        bad.replace_range(10..11, "x");
        assert!(parse_board(&bad).is_err());
        assert!(parse_board("{\"v\":1}").is_err());
        assert!(parse_board(&seal("{\"v\":2,\"seq\":1,\"type\":\"pong\",\"payload\":{}}")).is_err());
    }
}
