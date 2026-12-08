//! Read-only client for the local Kiro Crew API. The authentication is the keyboard Companion's (crew_api.rs there),
//! cut down to what the Aquarium needs; names and flow are kept so the two can be merged:
//!
//! 1. The gateway identity check (CP-09, `crew_identity`) runs before the secret is read and before every request and
//!    WebSocket handshake. It fails closed.
//! 2. `<KIROCREW_HOME>/.local_secret` -> `GET /api/token/local` (header `X-Local-Secret`) -> one-time link token ->
//!    `GET /api/version?token=<link>` -> session token from the `mc_token_<port>` Set-Cookie. Only 127.0.0.1, redirects
//!    are refused, the tokens live in memory only and are registered with the log's redaction.
//! 3. Reads only: `GET /api/chat/slots`, `GET /api/version` and the `/api/ws` event stream. This client has no POST, no
//!    message sending, no approval and no configuration call.
//! 4. Remote Crew instances (0.3.4) are read through the same local gateway: `GET /api/instances` and
//!    `GET /api/instances/{id}/chat-slots`. The hub gateway owns the tunnels and the remote tokens; this client never
//!    sees a remote token or a forwarded port and never connects to either (so the identity check is not loosened).

use std::fs;
use std::io::ErrorKind;
use std::net::{TcpStream, ToSocketAddrs};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use serde::Deserialize;
use serde_json::Value;
use tungstenite::client::IntoClientRequest;
use tungstenite::http::{
    header::{COOKIE, ORIGIN},
    HeaderValue,
};
use tungstenite::{client, Error as WsError, Message};

use crate::crew_identity::{self, ListenerQuery};
use crate::log::{Cat, LogHub};

pub const DEFAULT_CREW_PORT: u16 = 5476;
const CONNECT_TIMEOUT: Duration = Duration::from_secs(3);
const READ_TIMEOUT: Duration = Duration::from_millis(500);
const RECONNECT_MIN: Duration = Duration::from_secs(1);
const RECONNECT_MAX: Duration = Duration::from_secs(15);
/// Besides the `slots` pushes of the WebSocket the list is read again this often, so a missed push cannot freeze the view.
const SLOTS_POLL: Duration = Duration::from_secs(3);
/// Remote instances are polled (the hub gives no stream). `REMOTE_POLL` is the interval for an instance that has a
/// session on the board, `REMOTE_POLL_IDLE` for the others and for the instance list itself.
const REMOTE_POLL: Duration = Duration::from_secs(3);
const REMOTE_POLL_IDLE: Duration = Duration::from_secs(30);
/// After a failed read the interval doubles up to this.
const REMOTE_BACKOFF_MAX: Duration = Duration::from_secs(60);
/// At most this many remote instances are read per poll.
const MAX_REMOTES: usize = 8;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct CrewApiConfig {
    pub port: u16,
    pub crew_home: PathBuf,
}

impl CrewApiConfig {
    /// Release builds always use `~/.kiro/crew` and port 5476 (CP-09: an environment variable must not point the secret
    /// at another directory or port). Debug builds accept `KIROCREW_HOME` / `KIROCREW_PORT`.
    pub fn from_env() -> Self {
        let default_home = home_dir().join(".kiro").join("crew");
        if !cfg!(debug_assertions) {
            return Self { port: DEFAULT_CREW_PORT, crew_home: default_home };
        }
        let crew_home = std::env::var("KIROCREW_HOME")
            .ok()
            .filter(|v| !v.trim().is_empty())
            .map(PathBuf::from)
            .unwrap_or(default_home);
        let port = std::env::var("KIROCREW_PORT").ok().and_then(|v| v.parse::<u16>().ok()).filter(|p| *p != 0).unwrap_or(DEFAULT_CREW_PORT);
        Self { port, crew_home }
    }

    /// Explicit values, for tests with a mock gateway.
    pub fn new(port: u16, crew_home: PathBuf) -> Self {
        Self { port, crew_home }
    }

    pub fn base_url(&self) -> String {
        format!("http://127.0.0.1:{}", self.port)
    }

    fn local_secret_path(&self) -> PathBuf {
        self.crew_home.join(".local_secret")
    }

    /// The gateway must run from under the parent of the Crew home (`~/.kiro`).
    fn install_root(&self) -> PathBuf {
        self.crew_home.parent().map(PathBuf::from).unwrap_or_else(|| self.crew_home.clone())
    }
}

pub fn home_dir() -> PathBuf {
    for k in ["HOME", "USERPROFILE"] {
        if let Some(h) = std::env::var_os(k).filter(|v| !v.is_empty()) {
            return PathBuf::from(h);
        }
    }
    std::env::temp_dir()
}

/// One chat session as the gateway lists it (only what the Aquarium needs; titles are cut later).
#[derive(Clone, Debug, Default, Deserialize, PartialEq)]
pub struct CrewSlot {
    pub key: String,
    #[serde(default)]
    pub title: String,
    #[serde(default)]
    pub running: bool,
    #[serde(default)]
    pub stopping: bool,
    #[serde(default)]
    pub pending_approval: bool,
    #[serde(default)]
    pub waiting_for_input: bool,
    #[serde(default)]
    pub needs_input: bool,
    #[serde(default)]
    pub subagents_running: bool,
    #[serde(default, deserialize_with = "null_default")]
    pub crew_root: String,
    #[serde(default, deserialize_with = "null_default")]
    pub mate_root: String,
    /// When the session last had a turn (ISO text); orders idle sessions, newest first.
    #[serde(default, deserialize_with = "null_default")]
    pub last_turn_ts: String,
    /// The remote instance id this session lives on; empty for a local session. Never read from the wire.
    #[serde(skip)]
    pub instance: String,
}

/// The identity of a session across instances: the bare key for a local one, `<instance> <key>` (unit separator) for a
/// remote one. Used by the watcher and the settings; never sent to the board.
pub fn slot_id(instance: &str, key: &str) -> String {
    if instance.is_empty() {
        key.to_string()
    } else {
        format!("{instance}\u{1f}{key}")
    }
}

/// An instance id is put into a URL path: only plain names, never `.`/`..`, `/`, `?` or `%`.
pub fn valid_instance_id(id: &str) -> bool {
    (1..=64).contains(&id.len()) && id.chars().all(|c| c.is_ascii_alphanumeric() || matches!(c, '.' | '_' | '-')) && !id.chars().all(|c| c == '.')
}

/// What the hub gateway reports about one remote instance and its sessions (read through the local gateway only).
#[derive(Clone, Debug, PartialEq)]
pub struct RemoteSnap {
    pub id: String,
    pub name: String,
    /// The instance's Kiro Crew version (empty when unknown).
    pub version: String,
    /// The sessions, or why they could not be read (not connected, tunnel down, refused ...).
    pub slots: Result<Vec<CrewSlot>, String>,
}

#[derive(Debug)]
struct ApiErr {
    status: Option<u16>,
    msg: String,
    /// The reply came but is not JSON.
    unreadable: bool,
}

/// The remote instances that have a session on the board (the link loop keeps it current); they are read often.
pub type HotInstances = Arc<Mutex<Vec<String>>>;

#[derive(Clone, Copy, Debug)]
pub struct RemoteTiming {
    /// Interval for an instance with a session on the board.
    pub hot: Duration,
    /// Interval for the other instances and for the instance list.
    pub idle: Duration,
    /// After failures the interval doubles up to this.
    pub max: Duration,
}

impl Default for RemoteTiming {
    fn default() -> Self {
        RemoteTiming { hot: REMOTE_POLL, idle: REMOTE_POLL_IDLE, max: REMOTE_BACKOFF_MAX }
    }
}

enum ListErr {
    /// No remote instances to read: Remote Crew off (403), no such API (404) or a reply that cannot be parsed.
    Gone(String),
    Failed(String),
}

struct ListedInstance {
    id: String,
    name: String,
    state: String,
    version: String,
}

struct PolledInstance {
    listed: ListedInstance,
    slots: Result<Vec<CrewSlot>, String>,
    due: Instant,
    fails: u32,
}

/// The polling schedule behind `start_remote_poll`, separate from the thread so tests drive it with their own clock.
pub struct RemotePoller {
    api: CrewApiClient,
    timing: RemoteTiming,
    list_due: Instant,
    list_fails: u32,
    avail: Result<(), String>,
    insts: Vec<PolledInstance>,
}

fn backoff(base: Duration, fails: u32, max: Duration) -> Duration {
    base.saturating_mul(1u32 << fails.min(6)).min(max.max(base))
}

impl RemotePoller {
    pub fn new(api: CrewApiClient, timing: RemoteTiming) -> Self {
        RemotePoller { api, timing, list_due: Instant::now(), list_fails: 0, avail: Ok(()), insts: Vec::new() }
    }

    /// Do whatever is due at `now`. `Some` when something was read: `Ok(instances)` or `Err(why)` when there are no
    /// remote instances to read (the caller logs that only when it changes).
    pub fn step(&mut self, now: Instant, hot: &[String]) -> Option<Result<Vec<RemoteSnap>, String>> {
        let mut changed = false;
        if now >= self.list_due {
            changed = true;
            let t = self.timing;
            match self.api.read_instances() {
                Ok(listed) => {
                    self.avail = Ok(());
                    self.list_fails = 0;
                    let mut old = std::mem::take(&mut self.insts);
                    self.insts = listed
                        .into_iter()
                        .map(|l| match old.iter().position(|o| o.listed.id == l.id) {
                            Some(i) => {
                                let mut o = old.remove(i);
                                o.listed = l;
                                o
                            }
                            None => PolledInstance { slots: Err("not read yet".into()), listed: l, due: now, fails: 0 },
                        })
                        .collect();
                    self.list_due = now + t.idle;
                }
                Err(ListErr::Gone(why)) => {
                    self.avail = Err(why);
                    self.insts.clear();
                    self.list_due = now + t.idle;
                }
                Err(ListErr::Failed(why)) => {
                    self.avail = Err(why);
                    self.list_fails += 1;
                    self.list_due = now + backoff(t.idle, self.list_fails, t.max);
                }
            }
        }
        if self.avail.is_ok() {
            let t = self.timing;
            let mut down_hot = 0u32;
            for p in self.insts.iter_mut() {
                let is_hot = hot.contains(&p.listed.id);
                if p.listed.state != "connected" {
                    let why = crate::i18n::tr("tunnel.state", &[&p.listed.state]);
                    if p.slots.as_ref().err() != Some(&why) {
                        p.slots = Err(why);
                        changed = true;
                    }
                    if is_hot {
                        down_hot = down_hot.max(1);
                    }
                    continue;
                }
                if now < p.due {
                    continue;
                }
                changed = true;
                let base = if is_hot { t.hot } else { t.idle };
                match self.api.read_instance_slots(&p.listed.id) {
                    Ok(v) => {
                        p.slots = Ok(v);
                        p.fails = 0;
                        p.due = now + base;
                    }
                    Err(why) => {
                        p.slots = Err(why);
                        p.fails += 1;
                        p.due = now + backoff(base, p.fails, t.max);
                        if is_hot {
                            down_hot = down_hot.max(p.fails);
                        }
                    }
                }
            }
            // A session of an instance that is down stays on the board: look at the list again soon, with back-off,
            // so a reconnect shows within seconds rather than half a minute.
            if down_hot > 0 {
                self.list_due = self.list_due.min(now + backoff(t.hot, down_hot, t.max));
            }
        }
        if !changed {
            return None;
        }
        Some(match &self.avail {
            Err(why) => Err(why.clone()),
            Ok(()) => Ok(self
                .insts
                .iter()
                .map(|p| RemoteSnap { id: p.listed.id.clone(), name: p.listed.name.clone(), version: p.listed.version.clone(), slots: p.slots.clone() })
                .collect()),
        })
    }
}

fn null_default<'de, D, T>(d: D) -> Result<T, D::Error>
where
    D: serde::Deserializer<'de>,
    T: Default + Deserialize<'de>,
{
    Ok(Option::<T>::deserialize(d)?.unwrap_or_default())
}

impl CrewSlot {
    /// A worker session dispatched by a Crew Mode root or a Bot.
    pub fn is_worker(&self) -> bool {
        !self.crew_root.is_empty() || !self.mate_root.is_empty()
    }
}

/// What the realtime stream delivers to the watcher.
#[derive(Clone, Debug, PartialEq)]
pub enum CrewEvent {
    Connected,
    Disconnected { error: String, retry_secs: u64 },
    /// The version the local gateway reports (`GET /api/version`).
    GatewayVersion(String),
    /// What this machine's Kiro Crew is called, and whether the gateway's instance label gave it (else the host name).
    LocalName { name: String, from_label: bool },
    /// The remote instances the local gateway reports, each with its sessions or the reason they are unreadable; `Err`
    /// when there are no remote instances to read (Remote Crew off, no such API). A remote missing from the list is gone.
    Remote(Result<Vec<RemoteSnap>, String>),
    Slots(Vec<CrewSlot>),
    /// A tool started in a session. Only the slot key and the tool name are kept.
    Tool { slot: String, tool: String },
    /// A session reported an error. No text is kept.
    Failed { slot: String },
}

#[derive(Clone)]
pub struct CrewApiClient {
    config: CrewApiConfig,
    http: reqwest::blocking::Client,
    token: Arc<Mutex<Option<String>>>,
    identity: Arc<dyn ListenerQuery + Send + Sync>,
    /// The last identity result that was looked at, to log only when it changes.
    identity_last: Arc<Mutex<Option<IdentityLast>>>,
    identity_verbose: Arc<AtomicBool>,
    log: LogHub,
}

#[derive(Clone, Debug, PartialEq, Eq)]
enum IdentityLast {
    Ok(u32),
    Failed(String),
}

impl CrewApiClient {
    pub fn new(config: CrewApiConfig, log: LogHub) -> Result<Self, String> {
        let http = reqwest::blocking::Client::builder()
            .connect_timeout(CONNECT_TIMEOUT)
            .timeout(Duration::from_secs(10))
            // Never follow a redirect: the token exchange URL carries a link token that must reach only the gateway.
            .redirect(reqwest::redirect::Policy::none())
            .no_proxy()
            .build()
            .map_err(|e| format!("build Crew HTTP client: {e}"))?;
        Ok(Self { config, http, token: Arc::default(), identity: Arc::from(crew_identity::system_query()), identity_last: Arc::default(), identity_verbose: Arc::default(), log })
    }

    /// Replace the port-owner query (tests).
    pub fn with_identity_query(mut self, q: Arc<dyn ListenerQuery + Send + Sync>) -> Self {
        self.identity = q;
        self
    }

    pub fn config(&self) -> &CrewApiConfig {
        &self.config
    }

    /// CP-09: the process on 127.0.0.1:<port> must be this user's Kiro Crew gateway. Returns its PID.
    pub fn verify_gateway(&self) -> Result<u32, String> {
        let roots = crew_identity::GatewayRoots { install_root: self.config.install_root(), app_roots: crew_identity::desktop_app_roots() };
        // The check itself runs on every call; only the log line is limited to changes (and to -vv).
        let result = crew_identity::verify_gateway(self.identity.as_ref(), self.config.port, &roots);
        let now = match &result {
            Ok(pid) => IdentityLast::Ok(*pid),
            Err(e) => IdentityLast::Failed(e.to_string()),
        };
        let changed = std::mem::replace(&mut *self.identity_last.lock().unwrap(), Some(now.clone())).as_ref() != Some(&now);
        if changed || self.identity_verbose.load(Ordering::Relaxed) {
            match &result {
                Ok(pid) => self.log.log(Cat::Crew, &format!("identity check ok: gateway pid {pid} on 127.0.0.1:{}", self.config.port)),
                Err(e) => self.log.log(Cat::Crew, &format!("identity check failed: {e}")),
            }
        }
        result.map_err(|e| e.to_string())
    }

    /// The next identity result is logged again (a reconnect).
    pub fn reset_identity_log(&self) {
        *self.identity_last.lock().unwrap() = None;
    }

    /// `-vv`: log every identity check, not only the changes.
    pub fn set_identity_verbose(&self, on: bool) {
        self.identity_verbose.store(on, Ordering::Relaxed);
    }

    fn read_local_secret(&self) -> Result<String, String> {
        let path = self.config.local_secret_path();
        check_secret_permissions(&path)?;
        let secret = fs::read_to_string(&path).map_err(|e| format!("read Kiro Crew local secret {}: {e}", path.display()))?;
        let secret = secret.trim().to_string();
        if secret.is_empty() {
            return Err(format!("Kiro Crew local secret is empty: {}", path.display()));
        }
        self.log.register_secret(&secret); // so it is blanked if it ever reaches a message
        Ok(secret)
    }

    fn mint_token(&self) -> Result<String, String> {
        self.verify_gateway()?; // identity first: nothing is read or sent before the listener passes
        let secret = self.read_local_secret()?;
        let resp = self
            .http
            .get(format!("{}/api/token/local", self.config.base_url()))
            .header("X-Local-Secret", secret)
            .send()
            .map_err(|e| format!("bootstrap Kiro Crew token: {}", e.without_url()))?;
        if !resp.status().is_success() {
            return Err(format!("bootstrap Kiro Crew token: HTTP {}", resp.status().as_u16()));
        }
        let body: Value = resp.json().map_err(|e| format!("decode Kiro Crew token response: {}", e.without_url()))?;
        let link = body["token"].as_str().unwrap_or("").to_string();
        if link.trim().is_empty() {
            return Err("Kiro Crew returned an empty local token".into());
        }
        self.log.register_secret(&link);
        // Crew 0.12+: the link token is traded once for a session token (Set-Cookie mc_token_<port>).
        let resp = self
            .http
            .get(format!("{}/api/version", self.config.base_url()))
            .query(&[("token", link.as_str())])
            .send()
            .map_err(|e| format!("exchange Kiro Crew token: {}", e.without_url()))?;
        if !resp.status().is_success() {
            return Err(format!("exchange Kiro Crew token: HTTP {}", resp.status().as_u16()));
        }
        let cookie = format!("mc_token_{}", self.config.port);
        let session = resp
            .headers()
            .get_all(reqwest::header::SET_COOKIE)
            .iter()
            .filter_map(|v| v.to_str().ok())
            .find_map(|h| cookie_value(h, &cookie))
            .unwrap_or(link);
        self.log.register_secret(&session);
        Ok(session)
    }

    fn session_token(&self) -> Result<String, String> {
        if let Some(t) = self.token.lock().unwrap().clone() {
            return Ok(t);
        }
        let t = self.mint_token()?;
        *self.token.lock().unwrap() = Some(t.clone());
        Ok(t)
    }

    fn forget_token(&self, t: &str) {
        let mut g = self.token.lock().unwrap();
        if g.as_deref() == Some(t) {
            *g = None;
        }
    }

    fn auth_cookie(&self, token: &str) -> String {
        format!("mc_token_{}={token}", self.config.port)
    }

    /// One read-only `GET` on the local gateway (identity check first, cached owner token). On a status in `retry` the
    /// token is re-minted once. Any token-like field of the reply is registered with the log's redaction.
    fn get_json(&self, path: &str, query: &[(&str, &str)], retry: &[u16], what: &str) -> Result<Value, ApiErr> {
        let err = |status: Option<u16>, msg: String| ApiErr { status, msg, unreadable: false };
        self.verify_gateway().map_err(|e| err(None, e))?; // a cached token is an owner credential too
        let mut token = self.session_token().map_err(|e| err(None, e))?;
        for attempt in 0..2 {
            let resp = self
                .http
                .get(format!("{}{path}", self.config.base_url()))
                .query(query)
                .header(reqwest::header::COOKIE, self.auth_cookie(&token))
                .send()
                .map_err(|e| err(None, format!("Kiro Crew {what}: {}", e.without_url())))?;
            let status = resp.status().as_u16();
            if retry.contains(&status) && attempt == 0 {
                self.forget_token(&token);
                token = self.session_token().map_err(|e| err(None, e))?;
                continue;
            }
            if !(200..300).contains(&status) {
                return Err(err(Some(status), format!("Kiro Crew {what}: HTTP {status}")));
            }
            let v: Value = resp.json().map_err(|e| ApiErr { status: None, msg: format!("decode Kiro Crew {what}: {}", e.without_url()), unreadable: true })?;
            self.register_token_fields(&v);
            return Ok(v);
        }
        Err(err(None, format!("Kiro Crew {what}: refused")))
    }

    /// Defensive: the instances API never returns a token, but if a reply ever carries one it must not reach the log.
    fn register_token_fields(&self, v: &Value) {
        match v {
            Value::Object(m) => {
                for (k, x) in m {
                    match x {
                        Value::String(s) if k.to_ascii_lowercase().contains("token") && s.len() >= 8 => self.log.register_secret(s),
                        _ => self.register_token_fields(x),
                    }
                }
            }
            Value::Array(a) => a.iter().for_each(|x| self.register_token_fields(x)),
            _ => {}
        }
    }

    /// `GET /api/chat/slots?crew=all`. On 401/403 the token is re-minted once.
    pub fn list_slots(&self) -> Result<Vec<CrewSlot>, String> {
        let v = self.get_json("/api/chat/slots", &[("crew", "all")], &[401, 403], "list chats").map_err(|e| e.msg)?;
        serde_json::from_value(v).map_err(|e| format!("decode Kiro Crew chats: {e}"))
    }

    /// `GET /api/instances` (list + tunnel state) and the optional `GET /api/instances/versions`, both through the LOCAL
    /// gateway. `Err(Gone)` means "there are no remote instances to read" (403 = Remote Crew off, 404 = a Kiro Crew
    /// without the API, or a reply this client cannot read); `Err(Failed)` is a transient failure.
    fn read_instances(&self) -> Result<Vec<ListedInstance>, ListErr> {
        let list = self.get_json("/api/instances", &[], &[401], "list instances").map_err(|e| match e.status {
            Some(403 | 404) => ListErr::Gone(format!("HTTP {}", e.status.unwrap_or(0))),
            _ if e.unreadable => ListErr::Gone("unreadable reply".into()),
            Some(_) | None => ListErr::Failed(e.status.map_or(e.msg.clone(), |s| format!("HTTP {s}"))),
        })?;
        let Some(items) = list["instances"].as_array() else { return Err(ListErr::Gone("unreadable reply".into())) };
        let mut out: Vec<ListedInstance> = Vec::new();
        for item in items {
            let id = item["id"].as_str().unwrap_or("");
            if !valid_instance_id(id) || out.iter().any(|o| o.id == id) {
                continue; // an id that cannot be put in a URL path is ignored, never requested
            }
            let name = crate::protocol::sanitize(item["name"].as_str().unwrap_or(""), 40);
            let state = crate::protocol::sanitize(item["status"]["state"].as_str().unwrap_or("disconnected"), 20);
            out.push(ListedInstance { id: id.to_string(), name: if name.is_empty() { id.to_string() } else { name }, state, version: String::new() });
            if out.len() >= MAX_REMOTES {
                break;
            }
        }
        if out.iter().any(|o| o.state == "connected") {
            // Optional: the gateway version of each connected instance. A failure only leaves the version empty.
            if let Ok(v) = self.get_json("/api/instances/versions", &[], &[401], "instance versions") {
                for row in v["instances"].as_array().into_iter().flatten() {
                    let ver = crate::protocol::sanitize(row["version"].as_str().unwrap_or(""), 32);
                    if let Some(o) = out.iter_mut().find(|o| Some(o.id.as_str()) == row["id"].as_str()) {
                        o.version = ver;
                    }
                }
            }
        }
        Ok(out)
    }

    /// `GET /api/instances/{id}/chat-slots`: the hub reads the remote's sessions for us. `id` must be valid.
    fn read_instance_slots(&self, id: &str) -> Result<Vec<CrewSlot>, String> {
        assert!(valid_instance_id(id), "instance id is checked before it is put in a URL");
        let v = self
            .get_json(&format!("/api/instances/{id}/chat-slots"), &[], &[401], "list instance chats")
            .map_err(|e| e.status.map_or(e.msg.clone(), |s| format!("HTTP {s}")))?;
        let mut slots: Vec<CrewSlot> = serde_json::from_value(v).map_err(|_| "unreadable reply".to_string())?;
        slots.iter_mut().for_each(|s| s.instance = id.to_string());
        Ok(slots)
    }

    /// Read the remote instances once, everything due (the settings page). `Err` = there are no remote instances.
    pub fn read_remote_once(&self) -> Result<Vec<RemoteSnap>, String> {
        let mut p = RemotePoller::new(self.clone(), RemoteTiming::default());
        p.step(Instant::now(), &[]).unwrap_or_else(|| Err("no answer".into()))
    }

    /// Poll the remote instances until `stop`; each refresh goes to `sink` as `CrewEvent::Remote`. Remote Crew has no
    /// event stream this client may read (the hub's proxy refuses `/api/ws`), so it polls: instances in `hot` (the ones
    /// with a session on the board) every `timing.hot`, the others and the instance list every `timing.idle`.
    pub fn start_remote_poll(&self, stop: Arc<AtomicBool>, timing: RemoteTiming, hot: HotInstances, mut sink: impl FnMut(CrewEvent) + Send + 'static) -> JoinHandle<()> {
        let mut poller = RemotePoller::new(self.clone(), timing);
        thread::Builder::new()
            .name("aq-crew-remote".into())
            .spawn(move || {
                while !stop.load(Ordering::Acquire) {
                    let hot_now = hot.lock().unwrap().clone();
                    if let Some(r) = poller.step(Instant::now(), &hot_now) {
                        sink(CrewEvent::Remote(r));
                    }
                    if sleep_interruptible(&stop, Duration::from_millis(100)) {
                        break;
                    }
                }
            })
            .expect("spawn crew remote thread")
    }

    /// What this machine's Kiro Crew is called. `GET /api/instances` lists only the remote instances (the local one is
    /// never a registry record), so the name is the gateway's own instance label from `GET /api/dashboard/branding`
    /// (`instance_label`, set in Kiro Crew's dashboard settings); when that is empty or unreadable, the host name.
    /// The `bool` is true when the label gave it.
    pub fn local_name(&self) -> (String, bool) {
        let label = self.get_json("/api/dashboard/branding", &[], &[401], "branding").ok().map(|v| crate::protocol::sanitize(v["instance_label"].as_str().unwrap_or(""), 40)).unwrap_or_default();
        if !label.is_empty() {
            return (label, true);
        }
        (host_name(), false)
    }

    /// The gateway's own version (`GET /api/version`, cookie auth); `None` when it does not say.
    pub fn gateway_version(&self) -> Option<String> {
        self.verify_gateway().ok()?;
        let token = self.session_token().ok()?;
        let resp = self.http.get(format!("{}/api/version", self.config.base_url())).header(reqwest::header::COOKIE, self.auth_cookie(&token)).send().ok()?;
        if !resp.status().is_success() {
            return None;
        }
        let v: Value = resp.json().ok()?;
        let s = crate::protocol::sanitize(v["version"].as_str()?, 32);
        (!s.is_empty()).then_some(s)
    }

    /// Stream events until `stop`. Reconnects with a back-off; every reconnect re-reads the secret and re-checks the identity.
    pub fn start_realtime(&self, stop: Arc<AtomicBool>, mut sink: impl FnMut(CrewEvent) + Send + 'static) -> JoinHandle<()> {
        let api = self.clone();
        thread::Builder::new()
            .name("aq-crew-ws".into())
            .spawn(move || {
                let mut retry = RECONNECT_MIN;
                while !stop.load(Ordering::Acquire) {
                    match api.run_connection(&stop, &mut sink) {
                        Ok(()) => retry = RECONNECT_MIN,
                        Err(error) => sink(CrewEvent::Disconnected { error, retry_secs: retry.as_secs() }),
                    }
                    if sleep_interruptible(&stop, retry) {
                        break;
                    }
                    retry = (retry * 2).min(RECONNECT_MAX);
                }
            })
            .expect("spawn crew ws thread")
    }

    fn run_connection(&self, stop: &AtomicBool, sink: &mut impl FnMut(CrewEvent)) -> Result<(), String> {
        let token = self.session_token()?;
        self.verify_gateway()?; // the handshake carries the cached token
        let addr = ("127.0.0.1", self.config.port)
            .to_socket_addrs()
            .map_err(|e| format!("resolve gateway: {e}"))?
            .next()
            .ok_or("no address for the gateway")?;
        let stream = TcpStream::connect_timeout(&addr, CONNECT_TIMEOUT).map_err(|e| format!("connect Kiro Crew WebSocket: {e}"))?;
        stream.set_read_timeout(Some(READ_TIMEOUT)).map_err(|e| e.to_string())?;
        stream.set_write_timeout(Some(Duration::from_secs(3))).map_err(|e| e.to_string())?;
        let mut request = format!("ws://127.0.0.1:{}/api/ws", self.config.port).into_client_request().map_err(|e| e.to_string())?;
        request.headers_mut().insert(
            COOKIE,
            HeaderValue::from_str(&self.auth_cookie(&token)).map_err(|_| "Kiro Crew returned a token that is not a valid cookie value".to_string())?,
        );
        request.headers_mut().insert(ORIGIN, HeaderValue::from_str(&self.config.base_url()).map_err(|e| e.to_string())?);
        let (mut socket, _) = client(request, stream).map_err(|e| {
            if let tungstenite::HandshakeError::Failure(WsError::Http(resp)) = &e {
                if matches!(resp.status().as_u16(), 401 | 403) {
                    self.forget_token(&token); // stale: the next try mints a fresh one
                }
            }
            "open Kiro Crew WebSocket failed".to_string()
        })?;
        if let Some(v) = self.gateway_version() {
            sink(CrewEvent::GatewayVersion(v));
        }
        let (name, from_label) = self.local_name();
        sink(CrewEvent::LocalName { name, from_label });
        sink(CrewEvent::Connected);
        let mut last_poll = Instant::now();
        while !stop.load(Ordering::Acquire) {
            if last_poll.elapsed() >= SLOTS_POLL {
                last_poll = Instant::now();
                if let Ok(v) = self.list_slots() {
                    sink(CrewEvent::Slots(v));
                }
            }
            match socket.read() {
                Ok(Message::Text(text)) => {
                    if let Some(ev) = parse_event(text.as_str()) {
                        sink(ev);
                    }
                }
                Ok(Message::Ping(p)) => {
                    socket.send(Message::Pong(p)).map_err(|e| format!("reply to ping: {e}"))?;
                }
                Ok(Message::Close(_)) => return Err("Kiro Crew WebSocket closed".into()),
                Ok(_) => {}
                Err(WsError::Io(e)) if matches!(e.kind(), ErrorKind::WouldBlock | ErrorKind::TimedOut) => {}
                Err(WsError::ConnectionClosed | WsError::AlreadyClosed) => return Err("Kiro Crew WebSocket disconnected".into()),
                Err(e) => return Err(format!("read Kiro Crew WebSocket: {e}")),
            }
        }
        let _ = socket.close(None);
        Ok(())
    }
}

/// Decode one WebSocket text frame into what the watcher cares about; everything else (and every message text) is dropped.
pub fn parse_event(text: &str) -> Option<CrewEvent> {
    let frame: Value = serde_json::from_str(text).ok()?;
    let data = &frame["data"];
    match frame["type"].as_str()? {
        "slots" => serde_json::from_value(data.clone()).ok().map(CrewEvent::Slots),
        "tool_call" if data["is_update"].as_bool() != Some(true) => Some(CrewEvent::Tool {
            slot: data["slot"].as_str()?.to_string(),
            tool: data["tool"].as_str().unwrap_or("").chars().take(40).collect(),
        }),
        "chat_message" if data["role"].as_str() == Some("error") => Some(CrewEvent::Failed { slot: data["slot"].as_str()?.to_string() }),
        _ => None,
    }
}

/// The machine's host name, first DNS label (what the gateway itself falls back to); "local" when nothing answers.
fn host_name() -> String {
    let from_env = ["COMPUTERNAME", "HOSTNAME"].iter().find_map(|k| std::env::var(k).ok().filter(|v| !v.trim().is_empty()));
    let raw = from_env
        .or_else(|| fs::read_to_string("/etc/hostname").ok())
        .or_else(|| std::process::Command::new("hostname").output().ok().map(|o| String::from_utf8_lossy(&o.stdout).into_owned()))
        .unwrap_or_default();
    let name = crate::protocol::sanitize(raw.trim().split('.').next().unwrap_or(""), 40);
    if name.is_empty() {
        crate::i18n::tr("local.generic", &[])
    } else {
        name
    }
}

fn cookie_value(set_cookie: &str, name: &str) -> Option<String> {
    let (pair, _) = set_cookie.split_once(';').unwrap_or((set_cookie, ""));
    let (k, v) = pair.split_once('=')?;
    (k.trim() == name && !v.trim().is_empty()).then(|| v.trim().to_string())
}

/// The secret file must be this user's private file (Unix): owned by the user, mode 0600 (CP-09).
fn check_secret_permissions(path: &Path) -> Result<(), String> {
    #[cfg(unix)]
    {
        use std::os::unix::fs::MetadataExt;
        let meta = fs::symlink_metadata(path).map_err(|e| format!("read Kiro Crew local secret {}: {e}", path.display()))?;
        secret_file_ok(meta.file_type().is_file(), meta.uid(), meta.mode(), crew_identity::current_uid())
            .map_err(|why| format!("Kiro Crew local secret {} {why}; refusing to use it", path.display()))?;
    }
    #[cfg(not(unix))]
    let _ = path;
    Ok(())
}

#[cfg(unix)]
fn secret_file_ok(regular: bool, owner: u32, mode: u32, me: u32) -> Result<(), String> {
    if !regular {
        return Err("is not a regular file".into());
    }
    if owner != me {
        return Err(format!("is owned by uid {owner}, not the current user ({me})"));
    }
    if mode & 0o777 != 0o600 {
        return Err(format!("has mode {:o}, expected 600", mode & 0o777));
    }
    Ok(())
}

fn sleep_interruptible(stop: &AtomicBool, d: Duration) -> bool {
    let step = Duration::from_millis(100);
    let mut t = Duration::ZERO;
    while t < d {
        if stop.load(Ordering::Acquire) {
            return true;
        }
        let nap = (d - t).min(step);
        thread::sleep(nap);
        t += nap;
    }
    stop.load(Ordering::Acquire)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn events_keep_only_slot_tool_and_state() {
        let slots = r#"{"type":"slots","data":[{"key":"a","title":"T","running":true,"last_message":"SECRET BODY","mate_root":null}]}"#;
        match parse_event(slots) {
            Some(CrewEvent::Slots(v)) => assert!(v[0].running && v[0].key == "a" && !v[0].is_worker()),
            other => panic!("{other:?}"),
        }
        let tool = r#"{"type":"tool_call","data":{"slot":"a","tool":"fs_write","input_preview":"SECRET","tool_call_id":"1"}}"#;
        assert_eq!(parse_event(tool), Some(CrewEvent::Tool { slot: "a".into(), tool: "fs_write".into() }));
        let upd = r#"{"type":"tool_call","data":{"slot":"a","tool":"x","is_update":true}}"#;
        assert_eq!(parse_event(upd), None);
        let err = r#"{"type":"chat_message","data":{"slot":"a","role":"error","content":"SECRET"}}"#;
        assert_eq!(parse_event(err), Some(CrewEvent::Failed { slot: "a".into() }));
        assert_eq!(parse_event(r#"{"type":"chat_message","data":{"slot":"a","role":"assistant","content":"x"}}"#), None);
        assert_eq!(parse_event("not json"), None);
    }

    struct SwitchQuery(Mutex<Result<Vec<crew_identity::Listener>, String>>);
    impl ListenerQuery for SwitchQuery {
        fn listeners(&self, _port: u16) -> Result<Vec<crew_identity::Listener>, String> {
            self.0.lock().unwrap().clone()
        }
        fn current_user(&self) -> Result<crew_identity::OwnerId, String> {
            Ok(crew_identity::OwnerId("1000".into()))
        }
    }

    fn gateway(pid: u32) -> Result<Vec<crew_identity::Listener>, String> {
        Ok(vec![crew_identity::Listener {
            pid,
            owner: crew_identity::OwnerId("1000".into()),
            exe: PathBuf::from("/home/u/.kiro/crew-python/cpython-3.12/bin/python3.12"),
        }])
    }

    fn identity_lines(hub: &LogHub) -> Vec<String> {
        hub.snapshot(0, crate::log::CatSet::parse("crew"), 100).into_iter().map(|e| e.text).filter(|t| t.contains("identity check")).collect()
    }

    #[test]
    fn identity_is_checked_every_time_but_logged_only_on_change() {
        let hub = LogHub::new(100);
        let q = Arc::new(SwitchQuery(Mutex::new(gateway(42))));
        let c = CrewApiClient::new(CrewApiConfig::new(5476, PathBuf::from("/home/u/.kiro/crew")), hub.clone()).unwrap().with_identity_query(q.clone());
        for _ in 0..5 {
            assert_eq!(c.verify_gateway(), Ok(42)); // still checked on every call
        }
        assert_eq!(identity_lines(&hub).len(), 1);
        // gateway pid changes: one more line
        *q.0.lock().unwrap() = gateway(43);
        assert_eq!(c.verify_gateway(), Ok(43));
        assert_eq!(c.verify_gateway(), Ok(43));
        assert_eq!(identity_lines(&hub).len(), 2);
        // ok -> failure -> ok: one line each, and a failed check still fails closed on every call
        *q.0.lock().unwrap() = Err("denied".into());
        assert!(c.verify_gateway().is_err() && c.verify_gateway().is_err());
        assert_eq!(identity_lines(&hub).len(), 3);
        *q.0.lock().unwrap() = gateway(43);
        assert_eq!(c.verify_gateway(), Ok(43));
        assert_eq!(identity_lines(&hub).len(), 4);
        // a reconnect logs once again
        c.reset_identity_log();
        assert_eq!(c.verify_gateway(), Ok(43));
        assert_eq!(c.verify_gateway(), Ok(43));
        assert_eq!(identity_lines(&hub).len(), 5);
        // -vv: every check
        c.set_identity_verbose(true);
        assert_eq!(c.verify_gateway(), Ok(43));
        assert_eq!(c.verify_gateway(), Ok(43));
        assert_eq!(identity_lines(&hub).len(), 7);
    }

    #[test]
    fn cookie_is_picked_by_name() {
        assert_eq!(cookie_value("mc_token_5476=abc; Path=/", "mc_token_5476"), Some("abc".into()));
        assert_eq!(cookie_value("other=abc", "mc_token_5476"), None);
        assert_eq!(cookie_value("mc_token_5476=; Path=/", "mc_token_5476"), None);
    }

    #[cfg(unix)]
    #[test]
    fn secret_file_rule() {
        assert!(secret_file_ok(true, 5, 0o100600, 5).is_ok());
        assert!(secret_file_ok(true, 5, 0o100644, 5).is_err());
        assert!(secret_file_ok(true, 6, 0o100600, 5).is_err());
        assert!(secret_file_ok(false, 5, 0o100600, 5).is_err());
    }
}
