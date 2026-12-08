//! User settings of the Companion window: which serial port, what each of the six slots does, raw board log, log file.
//! Stored as JSON in the user's config directory (Windows `%APPDATA%\aquarium-companion\config.json`).
//! Nothing secret is ever stored here: no token, no `.local_secret`, no cookie (there is a test for it).

use std::fs;
use std::path::{Path, PathBuf};

use serde::{Deserialize, Serialize};

use crate::crew_api::{slot_id, valid_instance_id};
use crate::i18n::{self, tr};
use crate::protocol::SLOTS;

/// One watched session: the Remote Crew instance id (empty = this machine) and the session key. No token ever.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct WatchRef {
    #[serde(default)]
    pub instance: String,
    pub key: String,
}

impl WatchRef {
    pub fn local(key: &str) -> Self {
        WatchRef { instance: String::new(), key: key.to_string() }
    }

    pub fn id(&self) -> String {
        slot_id(&self.instance, &self.key)
    }
}

/// What one slot does (0.3.7): `auto` takes the next session by priority, `fixed` is one given session, `off` sends
/// `off` so no fish appears. File form: `{"mode":"fixed","instance":"dev","key":"k"}`, `{"mode":"auto"}`, `{"mode":"off"}`.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "mode", rename_all = "lowercase")]
pub enum SlotCfg {
    Auto,
    Off,
    Fixed(WatchRef),
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct Config {
    /// "auto" or a serial port name such as COM5.
    pub serial: String,
    /// Exactly `SLOTS` entries, slot 0 first. Default: all automatic.
    pub slots: Vec<SlotCfg>,
    /// Read the sessions of Remote Crew instances through the local gateway. Off: the instances API is never requested.
    pub include_remote: bool,
    /// Put a short instance name in front of the title of a remote session on the board ("<instance>：title").
    pub instance_prefix: bool,
    /// Keep the board's raw serial log (`#M`, `#KIROCODE` ...) in the window.
    pub board_raw: bool,
    /// Also write a rolling log file next to the config file.
    pub log_file: bool,
    /// Closing the window shrinks to the tray and keeps forwarding (false: closing the window quits).
    pub close_to_tray: bool,
    /// The one-time "closing shrinks to the tray" question was answered. Set by the program, not by the settings form.
    pub tray_hint_shown: bool,
    /// Colour theme: `system` (follow the OS, default), `light` or `dark`. Changed by the header switch, not by the form.
    pub theme: String,
    /// Interface language: `zh` or `en`. Changed by the header switch, not by the form.
    pub lang: String,
}

impl Default for Config {
    fn default() -> Self {
        Config { serial: "auto".into(), slots: vec![SlotCfg::Auto; SLOTS], include_remote: true, instance_prefix: true, board_raw: true, log_file: false, close_to_tray: true, tray_hint_shown: false, theme: "system".into(), lang: "zh".into() }
    }
}

impl Config {
    /// Check a config that came from the window (or a file). `ports` are the serial ports that exist right now.
    pub fn validate(&self, ports: &[String]) -> Result<(), String> {
        if self.serial != "auto" && !ports.iter().any(|p| *p == self.serial) {
            return Err(tr("err.port_missing", &[&self.serial]));
        }
        self.validate_prefs()?;
        self.validate_slots()
    }

    /// Theme and language must be one of the known values.
    pub fn validate_prefs(&self) -> Result<(), String> {
        if !matches!(self.theme.as_str(), "system" | "light" | "dark") || i18n::Lang::parse(&self.lang).is_none() {
            return Err(tr("err.pref_bad", &[]));
        }
        Ok(())
    }

    /// The slot list alone: six entries, every fixed session well-formed, no session fixed twice.
    pub fn validate_slots(&self) -> Result<(), String> {
        if self.slots.len() != SLOTS {
            return Err(tr("err.slot_count", &[&SLOTS.to_string()]));
        }
        let fixed: Vec<&WatchRef> = self.slots.iter().filter_map(|s| if let SlotCfg::Fixed(w) = s { Some(w) } else { None }).collect();
        for (i, w) in fixed.iter().enumerate() {
            let k = &w.key;
            if k.is_empty() || k.len() > 200 || k.chars().any(|c| c.is_control()) {
                return Err(tr("err.key_bad", &[]));
            }
            if !w.instance.is_empty() && !valid_instance_id(&w.instance) {
                return Err(tr("err.instance_bad", &[]));
            }
            if fixed[..i].contains(w) {
                return Err(tr("err.dup_session", &[]));
            }
        }
        Ok(())
    }
}

/// `%APPDATA%\aquarium-companion` on Windows, `~/Library/Application Support/aquarium-companion` on macOS,
/// `$XDG_CONFIG_HOME` or `~/.config` elsewhere.
pub fn config_dir() -> PathBuf {
    let var = |k: &str| std::env::var_os(k).map(PathBuf::from).filter(|p| !p.as_os_str().is_empty());
    let base = if cfg!(windows) {
        var("APPDATA")
    } else if cfg!(target_os = "macos") {
        var("HOME").map(|h| h.join("Library").join("Application Support"))
    } else {
        var("XDG_CONFIG_HOME").or_else(|| var("HOME").map(|h| h.join(".config")))
    };
    base.unwrap_or_else(std::env::temp_dir).join("aquarium-companion")
}

pub fn config_path() -> PathBuf {
    config_dir().join("config.json")
}

pub fn log_file_path() -> PathBuf {
    config_dir().join("aquarium-companion.log")
}

/// A missing file gives the defaults. A file that cannot be read or parsed is an `Err`: the caller logs it and
/// uses the defaults (a broken file must not keep the window from opening).
pub fn load(path: &Path) -> Result<Config, String> {
    match fs::read_to_string(path) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(Config::default()),
        Err(e) => Err(format!("cannot read {}: {e}", path.display())),
        Ok(t) => {
            let cfg: Config = serde_json::from_str(&t).map_err(|e| format!("cannot parse {}: {e}", path.display()))?;
            cfg.validate_slots().map_err(|e| format!("bad slots in {}: {e}", path.display()))?;
            cfg.validate_prefs().map_err(|e| format!("bad theme or language in {}: {e}", path.display()))?;
            Ok(cfg)
        }
    }
}

/// Write to a temp file and rename, so a crash never leaves half a file.
pub fn save(path: &Path, cfg: &Config) -> Result<(), String> {
    let dir = path.parent().ok_or("config path has no directory")?;
    fs::create_dir_all(dir).map_err(|e| format!("cannot create {}: {e}", dir.display()))?;
    let tmp = path.with_extension("json.tmp");
    let text = serde_json::to_string_pretty(cfg).map_err(|e| e.to_string())?;
    fs::write(&tmp, text).map_err(|e| format!("cannot write {}: {e}", tmp.display()))?;
    fs::rename(&tmp, path).map_err(|e| format!("cannot replace {}: {e}", path.display()))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fixed(i: &str, k: &str) -> SlotCfg {
        SlotCfg::Fixed(WatchRef { instance: i.into(), key: k.into() })
    }

    fn with(first: Vec<SlotCfg>) -> Vec<SlotCfg> {
        let mut v = first;
        v.resize(SLOTS, SlotCfg::Auto);
        v
    }

    #[test]
    fn roundtrip_and_validation() {
        let dir = std::env::temp_dir().join(format!("aq-settings-{}", std::process::id()));
        let p = dir.join("config.json");
        assert_eq!(load(&p).unwrap(), Config::default());
        assert_eq!(Config::default().slots, vec![SlotCfg::Auto; 6]);
        let c = Config { serial: "COM5".into(), slots: with(vec![SlotCfg::Fixed(WatchRef::local("a")), SlotCfg::Off, fixed("dev", "b")]), include_remote: false, instance_prefix: false, board_raw: false, log_file: true, close_to_tray: false, tray_hint_shown: true, theme: "dark".into(), lang: "en".into() };
        save(&p, &c).unwrap();
        assert_eq!(load(&p).unwrap(), c);
        fs::write(&p, "{broken").unwrap();
        assert!(load(&p).unwrap_err().contains("cannot parse"));
        let ports = vec!["COM5".to_string()];
        assert!(c.validate(&ports).is_ok());
        assert!(Config { serial: "COM9".into(), ..c.clone() }.validate(&ports).is_err());
        // exactly six slots
        assert!(Config { slots: vec![SlotCfg::Auto; 5], ..Config::default() }.validate(&ports).is_err());
        assert!(Config { slots: vec![SlotCfg::Auto; 7], ..Config::default() }.validate(&ports).is_err());
        // the same session cannot be fixed twice; the same key on two instances is two sessions
        assert!(Config { slots: with(vec![SlotCfg::Fixed(WatchRef::local("x")), SlotCfg::Fixed(WatchRef::local("x"))]), ..Config::default() }.validate(&ports).is_err());
        assert!(Config { slots: with(vec![SlotCfg::Fixed(WatchRef::local("x")), fixed("dev", "x")]), ..Config::default() }.validate(&ports).is_ok());
        assert!(Config { slots: with(vec![fixed("../x", "k")]), ..Config::default() }.validate(&ports).is_err());
        assert!(Config { slots: with(vec![SlotCfg::Fixed(WatchRef::local(""))]), ..Config::default() }.validate(&ports).is_err());
        assert!(Config { slots: with(vec![SlotCfg::Fixed(WatchRef::local("a\nb"))]), ..Config::default() }.validate(&ports).is_err());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn config_file_holds_no_secret_and_unreadable_slots_are_an_error() {
        let dir = std::env::temp_dir().join(format!("aq-settings-nosecret-{}", std::process::id()));
        let p = dir.join("config.json");
        save(&p, &Config { serial: "COM5".into(), slots: with(vec![SlotCfg::Fixed(WatchRef::local("sess-a"))]), ..Config::default() }).unwrap();
        let text = fs::read_to_string(&p).unwrap();
        assert!(text.contains(r#""mode": "fixed""#) && text.contains(r#""mode": "auto""#));
        let low = text.to_lowercase();
        assert!(!low.contains("token") && !low.contains("secret") && !low.contains("cookie"));
        // fields missing from the file take the defaults (all six automatic)
        fs::write(&p, r#"{"serial":"COM5","board_raw":true,"log_file":false}"#).unwrap();
        let c = load(&p).unwrap();
        assert!(c.close_to_tray && !c.tray_hint_shown && c.serial == "COM5" && c.instance_prefix && c.include_remote && c.slots == vec![SlotCfg::Auto; 6]);
        // a theme or language that is not one of the known values is an error too
        fs::write(&p, r#"{"theme":"blue"}"#).unwrap();
        assert!(load(&p).unwrap_err().contains("bad theme"));
        fs::write(&p, r#"{"lang":"fr"}"#).unwrap();
        assert!(load(&p).unwrap_err().contains("bad theme"));
        // the old format (a `watch` list, no `slots`) is not read: the slots stay automatic
        fs::write(&p, r#"{"watch":[{"instance":"dev","key":"k"}]}"#).unwrap();
        assert_eq!(load(&p).unwrap().slots, vec![SlotCfg::Auto; 6]);
        // a slot list of the wrong length or with an unknown mode is an error (the caller logs it and uses the defaults)
        fs::write(&p, r#"{"slots":[{"mode":"auto"}]}"#).unwrap();
        assert!(load(&p).unwrap_err().contains("bad slots"));
        fs::write(&p, r#"{"slots":[{"mode":"nope"},{"mode":"auto"},{"mode":"auto"},{"mode":"auto"},{"mode":"auto"},{"mode":"auto"}]}"#).unwrap();
        assert!(load(&p).unwrap_err().contains("cannot parse"));
        fs::write(&p, r#"{"slots":[{"mode":"fixed","instance":"dev","key":"k"},{"mode":"off"},{"mode":"auto"},{"mode":"auto"},{"mode":"auto"},{"mode":"auto"}]}"#).unwrap();
        assert_eq!(load(&p).unwrap().slots[0], fixed("dev", "k"));
        let _ = fs::remove_dir_all(&dir);
    }
}
