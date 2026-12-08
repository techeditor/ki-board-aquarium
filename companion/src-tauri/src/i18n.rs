//! The one Chinese / English text table of the Companion (`frontend/i18n.json`, `{"zh": {...}, "en": {...}}`).
//! The window gets the table through `get_settings` and translates its own texts; the program uses `tr` for the texts it
//! produces itself (tray menu and tooltip, fixed log lines, settings errors). `{0}`, `{1}` ... are arguments.
//! The language is the saved `lang` setting; `set_lang` is called when it is loaded and when it is saved.

use std::sync::atomic::{AtomicU8, Ordering};
use std::sync::OnceLock;

use serde_json::Value;

const TABLE: &str = include_str!("../../frontend/i18n.json");

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Lang {
    Zh,
    En,
}

impl Lang {
    /// `"zh"` / `"en"`; anything else is not a language.
    pub fn parse(s: &str) -> Option<Lang> {
        match s {
            "zh" => Some(Lang::Zh),
            "en" => Some(Lang::En),
            _ => None,
        }
    }

    fn key(self) -> &'static str {
        match self {
            Lang::Zh => "zh",
            Lang::En => "en",
        }
    }
}

static CURRENT: AtomicU8 = AtomicU8::new(0);

pub fn set_lang(l: Lang) {
    CURRENT.store(l as u8, Ordering::Relaxed);
}

pub fn lang() -> Lang {
    if CURRENT.load(Ordering::Relaxed) == Lang::En as u8 {
        Lang::En
    } else {
        Lang::Zh
    }
}

/// The whole table (the window reads it once).
pub fn table() -> &'static Value {
    static T: OnceLock<Value> = OnceLock::new();
    T.get_or_init(|| serde_json::from_str(TABLE).expect("frontend/i18n.json is valid JSON"))
}

/// The text for `key` in `l` with `{n}` replaced by `args[n]`. A missing key gives the key itself (a test keeps that from happening).
pub fn tr_in(l: Lang, key: &str, args: &[&str]) -> String {
    let mut s = table()[l.key()][key].as_str().unwrap_or(key).to_string();
    for (i, a) in args.iter().enumerate() {
        s = s.replace(&format!("{{{i}}}"), a);
    }
    s
}

/// `tr_in` in the current language.
pub fn tr(key: &str, args: &[&str]) -> String {
    tr_in(lang(), key, args)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn keys(l: &str) -> Vec<String> {
        let mut v: Vec<String> = table()[l].as_object().unwrap().keys().cloned().collect();
        v.sort();
        v
    }

    fn holes(s: &str) -> Vec<String> {
        (0..6).map(|i| format!("{{{i}}}")).filter(|h| s.contains(h)).collect()
    }

    #[test]
    fn zh_and_en_have_the_same_keys_and_arguments() {
        let (zh, en) = (keys("zh"), keys("en"));
        assert!(!zh.is_empty());
        assert_eq!(zh, en, "i18n.json: the zh and en key sets differ");
        for k in &zh {
            let (a, b) = (table()["zh"][k].as_str().unwrap(), table()["en"][k].as_str().unwrap());
            assert!(!a.is_empty() && !b.is_empty(), "empty text for {k}");
            assert_eq!(holes(a), holes(b), "arguments of {k} differ");
        }
    }

    /// Every key the page names exists (`t("key"`, `data-i18n="key"`, `data-tip-i18n="key"`, `data-ph-i18n="key"`).
    #[test]
    fn every_key_the_page_uses_exists() {
        let known = keys("zh");
        let mut used = 0;
        for src in [include_str!("../../frontend/app.js"), include_str!("../../frontend/index.html")] {
            for pat in ["L(\"", "data-i18n=\"", "data-tip-i18n=\"", "data-ph-i18n=\"", "data-aria-i18n=\""] {
                let mut rest = src;
                while let Some(p) = rest.find(pat) {
                    rest = &rest[p + pat.len()..];
                    let key = &rest[..rest.find('"').unwrap()];
                    assert!(known.iter().any(|k| k == key), "missing i18n key {key:?}");
                    used += 1;
                }
            }
        }
        // keys the page picks through a map or a condition: any quoted `prefix.name` with a table prefix
        for tok in include_str!("../../frontend/app.js").split('"').skip(1).step_by(2) {
            let is_key = ["theme.", "wifi.", "mode.", "state.", "dot.", "tip.", "msg.", "log.", "set.", "val.", "rem."].iter().any(|p| tok.starts_with(p)) && tok.chars().all(|c| c.is_ascii_lowercase() || c == '.' || c == '_');
            if is_key {
                assert!(known.iter().any(|k| k == tok), "missing i18n key {tok:?}");
                used += 1;
            }
        }
        assert!(used > 40);
    }

    #[test]
    fn arguments_are_filled_in() {
        assert!(tr_in(Lang::En, "log.remote_up", &["lab"]).contains("lab"));
        assert!(tr_in(Lang::Zh, "log.remote_up", &["lab"]).contains("lab"));
        assert_eq!(tr_in(Lang::En, "no.such.key", &[]), "no.such.key");
        assert_eq!(Lang::parse("en"), Some(Lang::En));
        assert_eq!(Lang::parse("fr"), None);
    }
}
