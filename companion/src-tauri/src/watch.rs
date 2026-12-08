//! What each of the six slots shows. No I/O: events and snapshots go in, the six slot states come out, so the rules are
//! tested without a gateway.
//!
//! State rules (from the `slots` snapshot of the gateway, plus two stream events):
//! * `waiting`  pending approval or an open question of the agent (`needs_input`); not `waiting_for_input` (every idle session)
//! * `tool`     a `tool_call` event for the session within the last 3 s while it is running
//! * `running`  running, stopping or sub-agents running
//! * `error`    a `chat_message` with role `error` (kept for 20 s)
//! * `done`     it was running and now is not, without waiting or error (kept for 8 s)
//! * `idle`     everything else
//!
//! Remote Crew sessions come from polling the local gateway (`/api/instances/{id}/chat-slots`): only `running`,
//! `pending_approval` and `needs_input` are known for them, so they never show `tool` or `error`. A session of a remote
//! instance that cannot be read right now (tunnel closed, instance gone, read refused) keeps its slot and is `offline`
//! (the board gets `idle`); sessions of this machine are not touched by it.
//!
//! Slots (0.3.7): every slot is `auto`, `fixed` (one given session) or `off` (the board gets `off`, no fish).
//! * A fixed slot always shows its session. If the session is not in the lists (closed, renamed) the slot says "missing" (找不到),
//!   if its instance cannot be read it says "offline" (离线); the board gets `idle` in both cases.
//! * The automatic slots share the candidates: every visible session (this machine, and the online remote instances when
//!   they are included; no worker sessions) that is not fixed in a slot. Ranking: error > waiting > running / tool > done >
//!   idle; equal ranks by `last_turn_ts`, newest first (still equal: this machine first, then the gateway's order). The
//!   first N candidates (N = number of automatic slots) are the selection. Assignment is stable: a session that is in an
//!   automatic slot and still in the selection keeps its slot (so its fish colour does not change); a session that
//!   dropped out of the selection (or vanished) frees its slot for a newly selected one. Left-over slots show nothing.
//!
//! shortcut: `last_turn_ts` is compared as text across instances, which is right while every gateway writes
//! UTC ISO text; upgrade to parsed times when an instance reports local offsets.

use std::collections::HashMap;
use std::time::{Duration, Instant};

use crate::crew_api::{slot_id, CrewSlot, RemoteSnap};
use crate::protocol::{State, SLOTS};
use crate::settings::SlotCfg;

const TOOL_HOLD: Duration = Duration::from_secs(3);
const DONE_HOLD: Duration = Duration::from_secs(8);
const ERROR_HOLD: Duration = Duration::from_secs(20);

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct SlotView {
    pub state: State,
    pub title: String,
    pub tool: String,
    /// Identity of the session (instance id + key); stays in the Companion, the board only gets slot number and title.
    pub key: String,
    /// Display name of the remote instance; empty for a session on this machine.
    pub instance: String,
    /// The session's instance cannot be read right now (the board gets `idle`).
    pub offline: bool,
    /// A fixed slot whose session is not in the lists (the board gets `idle`).
    pub missing: bool,
    /// The slot's mode as the settings say: `auto`, `fixed` or `off`.
    pub mode: &'static str,
}

impl SlotView {
    fn off(mode: &'static str) -> Self {
        SlotView { state: State::Off, title: String::new(), tool: String::new(), key: String::new(), instance: String::new(), offline: false, missing: false, mode }
    }
}

#[derive(Default)]
struct Track {
    was_busy: bool,
    tool_at: Option<(Instant, String)>,
    error_at: Option<Instant>,
    done_at: Option<Instant>,
}

struct Remote {
    id: String,
    name: String,
    /// Why it is offline; `None` while its sessions are readable.
    offline: Option<String>,
    version: String,
    slots: Vec<CrewSlot>,
}

/// One remote instance as the status page shows it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct InstanceInfo {
    pub id: String,
    pub name: String,
    pub offline: Option<String>,
    pub version: String,
}

pub struct Watch {
    cfg: Vec<SlotCfg>,
    /// The session of every slot (fixed: from the settings; auto: chosen by `assign`, kept while it stays selected).
    assigned: [Option<String>; SLOTS],
    local: Vec<CrewSlot>,
    /// This machine's gateway has delivered a session list (until then, and after `clear`, every slot shows nothing).
    have_local: bool,
    remotes: Vec<Remote>,
    tracks: HashMap<String, Track>,
    /// Remote instances are on but have not answered yet: sessions are not handed out to automatic slots until they do, so
    /// a quick answer of this machine does not fill the slots before the remote ones can compete for them.
    pending_remote: bool,
}

fn busy(s: &CrewSlot) -> bool {
    s.running || s.stopping || s.subagents_running
}

/// "Waiting for you" is a pending tool approval or an open question of the agent. NOT `waiting_for_input`: the gateway
/// sets that for every idle session whose last message is the assistant's (dashboard/slot_projection.py:425-431), i.e.
/// every finished turn; the Mission Control board skips it for the same reason (http_routes/board.py:103-105).
fn waiting(s: &CrewSlot) -> bool {
    s.pending_approval || s.needs_input
}

/// Priority of a shown state for the automatic slots: error > waiting > running / tool > done > idle.
fn rank(st: State) -> u8 {
    match st {
        State::Error => 5,
        State::Waiting => 4,
        State::Running | State::Tool => 3,
        State::Done => 2,
        State::Idle => 1,
        State::Off => 0,
    }
}

/// A session found in the snapshots: its data, whether its instance is offline and the instance's display name.
struct Found<'a> {
    slot: &'a CrewSlot,
    offline: bool,
    instance: &'a str,
}

fn split_id(id: &str) -> (&str, &str) {
    id.split_once('\u{1f}').unwrap_or(("", id))
}

fn mode_name(c: &SlotCfg) -> &'static str {
    match c {
        SlotCfg::Auto => "auto",
        SlotCfg::Off => "off",
        SlotCfg::Fixed(_) => "fixed",
    }
}

/// The automatic slots' choice, as a pure function. `cands` are the candidates in tie-break order with their rank and
/// `last_turn_ts`; `prev` is what the slots held before. Returns what each slot holds now; only the slots in `auto` change.
fn choose(auto: &[usize], cands: &[(String, u8, String)], prev: &[Option<String>; SLOTS]) -> [Option<String>; SLOTS] {
    let mut sorted: Vec<&(String, u8, String)> = cands.iter().collect();
    sorted.sort_by(|a, b| b.1.cmp(&a.1).then_with(|| b.2.cmp(&a.2))); // stable: ties keep the order given
    let selected: Vec<&str> = sorted.iter().take(auto.len()).map(|c| c.0.as_str()).collect();
    let mut out = prev.clone();
    for &i in auto {
        if out[i].as_deref().is_some_and(|id| !selected.contains(&id)) {
            out[i] = None; // dropped out of the selection (or vanished)
        }
    }
    let fresh: Vec<&str> = selected.into_iter().filter(|id| !out.iter().any(|o| o.as_deref() == Some(*id))).collect();
    let mut fresh = fresh.into_iter();
    for &i in auto {
        if out[i].is_none() {
            out[i] = fresh.next().map(str::to_string);
        }
    }
    out
}

impl Watch {
    pub fn new(cfg: Vec<SlotCfg>) -> Self {
        let mut cfg = cfg;
        cfg.resize(SLOTS, SlotCfg::Auto);
        Watch { cfg, assigned: Default::default(), local: Vec::new(), have_local: false, remotes: Vec::new(), tracks: HashMap::new(), pending_remote: false }
    }

    /// Remote instances are included: wait for their first answer (or "none") before choosing sessions automatically.
    pub fn expect_remote(&mut self) {
        self.pending_remote = true;
    }

    fn find(&self, id: &str) -> Option<Found<'_>> {
        let (inst, key) = split_id(id);
        if inst.is_empty() {
            return self.local.iter().find(|s| s.key == key).map(|slot| Found { slot, offline: false, instance: "" });
        }
        let r = self.remotes.iter().find(|r| r.id == inst)?;
        r.slots.iter().find(|s| s.key == key).map(|slot| Found { slot, offline: r.offline.is_some(), instance: &r.name })
    }

    fn track(&mut self, instance: &str, slots: &[CrewSlot], now: Instant) {
        for s in slots {
            let t = self.tracks.entry(slot_id(instance, &s.key)).or_default();
            let b = busy(s) && !waiting(s);
            if t.was_busy && !b && !waiting(s) && t.error_at.is_none() {
                t.done_at = Some(now);
            }
            if b {
                t.done_at = None;
            }
            t.was_busy = busy(s);
        }
    }

    fn retain_tracks(&mut self) {
        let mut live: Vec<String> = self.local.iter().map(|s| slot_id("", &s.key)).collect();
        for r in &self.remotes {
            live.extend(r.slots.iter().map(|s| slot_id(&r.id, &s.key)));
        }
        self.tracks.retain(|k, _| live.contains(k));
    }

    /// New `slots` snapshot of this machine's gateway.
    pub fn update_slots(&mut self, slots: Vec<CrewSlot>, now: Instant) {
        self.track("", &slots, now);
        self.local = slots;
        self.have_local = true;
        self.retain_tracks();
    }

    /// New remote picture from the local gateway. An instance that is not in `snaps` is gone: it keeps its last known
    /// sessions and turns offline. A remote whose session list could not be read turns offline the same way.
    pub fn update_remote(&mut self, snaps: Vec<RemoteSnap>, now: Instant) {
        let mut old = std::mem::take(&mut self.remotes);
        let mut next: Vec<Remote> = Vec::new();
        for s in snaps {
            let prev = old.iter().position(|r| r.id == s.id).map(|i| old.remove(i));
            match s.slots {
                Ok(slots) => {
                    self.track(&s.id, &slots, now);
                    next.push(Remote { id: s.id, name: s.name, offline: None, version: s.version, slots });
                }
                Err(why) => {
                    let slots = prev.map(|p| p.slots).unwrap_or_default();
                    next.push(Remote { id: s.id, name: s.name, offline: Some(why), version: s.version, slots });
                }
            }
        }
        for mut gone in old {
            gone.offline = Some(crate::i18n::tr("instance.gone", &[]));
            next.push(gone);
        }
        self.remotes = next;
        self.pending_remote = false;
        self.retain_tracks();
    }

    /// Stream events carry the bare key of a session of this machine.
    pub fn tool_started(&mut self, key: &str, tool: &str, now: Instant) {
        self.tracks.entry(slot_id("", key)).or_default().tool_at = Some((now, tool.to_string()));
    }

    pub fn failed(&mut self, key: &str, now: Instant) {
        self.tracks.entry(slot_id("", key)).or_default().error_at = Some(now);
    }

    /// The gateway link is gone: nothing is known about the sessions.
    pub fn clear(&mut self) {
        self.local.clear();
        self.have_local = false;
        self.remotes.clear();
        self.tracks.clear();
        self.assigned = Default::default();
    }

    /// There are no remote instances to read: forget them (a fixed remote session shows offline).
    pub fn clear_remote(&mut self) {
        self.remotes.clear();
        self.pending_remote = false;
        self.retain_tracks();
    }

    /// The remote instances as the gateway last reported them.
    pub fn instances(&self) -> Vec<InstanceInfo> {
        self.remotes.iter().map(|r| InstanceInfo { id: r.id.clone(), name: r.name.clone(), offline: r.offline.clone(), version: r.version.clone() }).collect()
    }

    /// The remote instances that have a session on the board right now (they are read every 3 s).
    pub fn shown_instances(&self) -> Vec<String> {
        let mut v: Vec<String> = self.assigned.iter().flatten().map(|id| split_id(id).0.to_string()).filter(|i| !i.is_empty()).collect();
        v.sort();
        v.dedup();
        v
    }

    /// State and tool name of a session now.
    fn derive(&self, id: &str, s: &CrewSlot, now: Instant) -> (State, String) {
        let t = self.tracks.get(id);
        let fresh = |at: Option<Instant>, hold: Duration| at.is_some_and(|a| now.duration_since(a) < hold);
        if waiting(s) {
            (State::Waiting, String::new())
        } else if fresh(t.and_then(|t| t.error_at), ERROR_HOLD) {
            (State::Error, String::new())
        } else if let Some((_, name)) = t.and_then(|t| t.tool_at.as_ref()).filter(|(at, _)| busy(s) && now.duration_since(*at) < TOOL_HOLD) {
            (State::Tool, name.clone())
        } else if busy(s) {
            (State::Running, String::new())
        } else if fresh(t.and_then(|t| t.done_at), DONE_HOLD) {
            (State::Done, String::new())
        } else {
            (State::Idle, String::new())
        }
    }

    /// Fill `assigned`: fixed and off slots from the settings, automatic slots by priority.
    fn assign(&mut self, now: Instant) {
        let mut fixed_ids: Vec<String> = Vec::new();
        let mut auto: Vec<usize> = Vec::new();
        for (i, c) in self.cfg.iter().enumerate() {
            match c {
                SlotCfg::Off => self.assigned[i] = None,
                SlotCfg::Fixed(w) => {
                    let id = w.id();
                    fixed_ids.push(id.clone());
                    self.assigned[i] = Some(id);
                }
                SlotCfg::Auto => auto.push(i),
            }
        }
        if self.pending_remote || !self.have_local {
            return; // wait for the first answers; an automatic slot keeps what it has (nothing at the start)
        }
        // candidates: this machine first, then the online instances in the gateway's order
        let mut cands: Vec<(String, u8, String)> = Vec::new();
        let mut add = |id: String, s: &CrewSlot, this: &Self| {
            if !s.is_worker() && !fixed_ids.contains(&id) {
                let st = this.derive(&id, s, now).0;
                cands.push((id, rank(st), s.last_turn_ts.clone()));
            }
        };
        for s in &self.local {
            add(slot_id("", &s.key), s, self);
        }
        for r in self.remotes.iter().filter(|r| r.offline.is_none()) {
            for s in &r.slots {
                add(slot_id(&r.id, &s.key), s, self);
            }
        }
        self.assigned = choose(&auto, &cands, &self.assigned);
    }

    /// The six slot states now.
    pub fn views(&mut self, now: Instant) -> [SlotView; SLOTS] {
        self.assign(now);
        let mut out: [SlotView; SLOTS] = std::array::from_fn(|i| SlotView::off(mode_name(&self.cfg[i])));
        if !self.have_local {
            return out;
        }
        for i in 0..SLOTS {
            let Some(id) = &self.assigned[i] else { continue };
            let mode = mode_name(&self.cfg[i]);
            let Some(f) = self.find(id) else {
                // Only a fixed slot can hold a session that is not in the lists.
                let (inst, _) = split_id(id);
                let blank = |instance: &str, offline: bool| SlotView { state: State::Idle, title: String::new(), tool: String::new(), key: id.clone(), instance: instance.to_string(), offline, missing: !offline, mode };
                if inst.is_empty() {
                    out[i] = blank("", false);
                } else if self.pending_remote {
                    // the instance has not answered yet: show nothing rather than a false "offline"
                } else {
                    let known = self.remotes.iter().find(|r| r.id == inst);
                    out[i] = match known {
                        Some(r) if r.offline.is_none() => blank(&r.name, false),
                        Some(r) => blank(&r.name, true),
                        None => blank(inst, true),
                    };
                }
                continue;
            };
            let s = f.slot;
            if f.offline {
                out[i] = SlotView { state: State::Idle, title: s.title.clone(), tool: String::new(), key: id.clone(), instance: f.instance.to_string(), offline: true, missing: false, mode };
                continue;
            }
            let (state, tool) = self.derive(id, s, now);
            out[i] = SlotView { state, title: s.title.clone(), tool, key: id.clone(), instance: f.instance.to_string(), offline: false, missing: false, mode };
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::settings::WatchRef;

    fn slot(key: &str, running: bool) -> CrewSlot {
        CrewSlot { key: key.into(), title: format!("title {key}"), running, ..Default::default() }
    }

    fn at(key: &str, running: bool, ts: &str) -> CrewSlot {
        CrewSlot { last_turn_ts: ts.into(), ..slot(key, running) }
    }

    fn snap(id: &str, slots: Result<Vec<CrewSlot>, String>) -> RemoteSnap {
        RemoteSnap { id: id.into(), name: format!("name-{id}"), version: "0.14.2".into(), slots }
    }

    fn keys(v: &[SlotView]) -> Vec<&str> {
        v.iter().map(|s| s.key.as_str()).collect()
    }

    fn autos() -> Vec<SlotCfg> {
        vec![SlotCfg::Auto; SLOTS]
    }

    /// `first` slots as given, the rest automatic.
    fn with(first: Vec<SlotCfg>) -> Vec<SlotCfg> {
        let mut v = first;
        v.resize(SLOTS, SlotCfg::Auto);
        v
    }

    fn fixed(key: &str) -> SlotCfg {
        SlotCfg::Fixed(WatchRef::local(key))
    }

    fn fixed_on(inst: &str, key: &str) -> SlotCfg {
        SlotCfg::Fixed(WatchRef { instance: inst.into(), key: key.into() })
    }

    #[test]
    fn six_states_from_snapshots_and_events() {
        let t0 = Instant::now();
        let mut w = Watch::new(autos());
        w.update_slots(vec![slot("a", false)], t0);
        assert_eq!(w.views(t0)[0].state, State::Idle);
        w.update_slots(vec![slot("a", true)], t0);
        assert_eq!(w.views(t0)[0].state, State::Running);
        w.tool_started("a", "fs_write", t0);
        let v = &w.views(t0 + Duration::from_secs(1))[0];
        assert_eq!((v.state, v.tool.as_str()), (State::Tool, "fs_write"));
        assert_eq!(w.views(t0 + Duration::from_secs(4))[0].state, State::Running); // the tool icon times out
        let mut s = slot("a", true);
        s.pending_approval = true;
        w.update_slots(vec![s], t0);
        assert_eq!(w.views(t0)[0].state, State::Waiting);
        w.update_slots(vec![slot("a", true)], t0);
        w.update_slots(vec![slot("a", false)], t0); // finished
        assert_eq!(w.views(t0)[0].state, State::Done);
        assert_eq!(w.views(t0 + Duration::from_secs(9))[0].state, State::Idle);
        w.failed("a", t0);
        assert_eq!(w.views(t0)[0].state, State::Error);
        assert_eq!(w.views(t0 + Duration::from_secs(21))[0].state, State::Idle);
    }

    #[test]
    fn all_auto_six_slots_by_priority_and_workers_are_left_out() {
        let t0 = Instant::now();
        let mut w = Watch::new(autos());
        let mut worker = slot("w", true);
        worker.mate_root = "bot".into();
        let mut waiting_s = at("wt", false, "1");
        waiting_s.needs_input = true;
        // 8 sessions + a worker: error > waiting > running > done > idle, newest first inside a rank
        w.update_slots(vec![at("i1", false, "5"), at("i2", false, "9"), at("r1", true, "2"), worker, waiting_s, at("er", false, "0"), at("i3", false, "7"), at("r2", true, "3")], t0);
        w.failed("er", t0);
        let v = w.views(t0);
        // error, waiting, running (r2 newer than r1), then the newest idle ones; the two oldest idle ones and the worker are out
        assert_eq!(keys(&v), ["er", "wt", "r2", "r1", "i2", "i3"]);
        assert!(v.iter().all(|s| s.mode == "auto"));
        // no candidates at all: nothing shown
        let mut e = Watch::new(autos());
        e.update_slots(vec![], t0);
        assert!(e.views(t0).iter().all(|s| s.state == State::Off && s.mode == "auto"));
    }

    #[test]
    fn fixed_and_auto_never_show_the_same_session() {
        let t0 = Instant::now();
        // slot 2 is fixed to the session that would otherwise be the first automatic pick, slot 4 is off
        let mut w = Watch::new(with(vec![SlotCfg::Auto, SlotCfg::Auto, fixed("top"), SlotCfg::Auto, SlotCfg::Off]));
        w.update_slots(vec![at("top", true, "9"), at("a", true, "8"), at("b", false, "7"), at("c", false, "6"), at("d", false, "5"), at("e", false, "4")], t0);
        let v = w.views(t0);
        assert_eq!(v[2].key, "top");
        assert_eq!(v[2].mode, "fixed");
        assert_eq!(v[4].state, State::Off);
        assert_eq!(v[4].mode, "off");
        // four automatic slots (0, 1, 3, 5) take the best four of the rest, once each
        let auto: Vec<&str> = [0, 1, 3, 5].iter().map(|&i| v[i].key.as_str()).collect();
        assert_eq!(auto, ["a", "b", "c", "d"]);
        let all: Vec<&str> = v.iter().filter(|s| s.state != State::Off).map(|s| s.key.as_str()).collect();
        let mut dedup = all.clone();
        dedup.sort();
        dedup.dedup();
        assert_eq!(all.len(), dedup.len());
        // the same key on another instance is another session: the automatic slots may show it
        let mut w = Watch::new(with(vec![fixed("x")]));
        w.update_slots(vec![slot("x", false)], t0);
        w.update_remote(vec![snap("dev", Ok(vec![slot("x", true)]))], t0);
        let v = w.views(t0);
        assert_eq!((v[0].instance.as_str(), v[1].instance.as_str()), ("", "name-dev"));
    }

    #[test]
    fn assignment_is_stable_and_a_new_alert_pushes_out_the_lowest_priority() {
        let t0 = Instant::now();
        let mut w = Watch::new(autos());
        w.update_slots(vec![at("a", true, "6"), at("b", true, "5"), at("c", true, "4"), at("d", false, "3"), at("e", false, "2"), at("f", false, "1")], t0);
        assert_eq!(keys(&w.views(t0)), ["a", "b", "c", "d", "e", "f"]);
        // the order of the list changes (new turns), nobody moves
        w.update_slots(vec![at("f", true, "9"), at("e", false, "8"), at("d", false, "7"), at("c", true, "6"), at("b", true, "5"), at("a", true, "4")], t0);
        assert_eq!(keys(&w.views(t0)), ["a", "b", "c", "d", "e", "f"]);
        // a seventh session with an error: it takes the place of the lowest-ranked one (the oldest idle: e), the others stay
        let mut l = vec![at("f", true, "9"), at("e", false, "8"), at("d", false, "7"), at("c", true, "6"), at("b", true, "5"), at("a", true, "4"), at("g", false, "10")];
        w.update_slots(l.clone(), t0);
        w.failed("g", t0);
        let v = w.views(t0);
        assert_eq!(keys(&v), ["a", "b", "c", "g", "e", "f"]); // d (idle, older than e) was pushed out, g sits in d's slot
        // a session that disappears frees its slot; a candidate that was waiting outside takes it
        l.retain(|s| s.key != "a");
        w.update_slots(l, t0);
        let v = w.views(t0);
        assert_eq!(keys(&v), ["d", "b", "c", "g", "e", "f"]);
    }

    #[test]
    fn not_enough_candidates_leave_the_extra_auto_slots_off() {
        let t0 = Instant::now();
        let mut w = Watch::new(autos());
        w.update_slots(vec![slot("a", true), slot("b", false)], t0);
        let v = w.views(t0);
        assert_eq!((v[0].state, v[1].state), (State::Running, State::Idle));
        assert!(v[2..].iter().all(|s| s.state == State::Off && s.key.is_empty()));
        // one session closes: its slot empties, the other keeps its place
        w.update_slots(vec![slot("b", false)], t0);
        let v = w.views(t0);
        assert_eq!((v[0].state, v[1].key.as_str()), (State::Off, "b"));
    }

    #[test]
    fn off_slots_shrink_the_selection() {
        let t0 = Instant::now();
        let mut w = Watch::new(vec![SlotCfg::Off, SlotCfg::Auto, SlotCfg::Off, SlotCfg::Auto, SlotCfg::Off, SlotCfg::Off]);
        w.update_slots(vec![at("a", false, "3"), at("b", false, "2"), at("c", false, "1")], t0);
        let v = w.views(t0);
        assert_eq!(keys(&v), ["", "a", "", "b", "", ""]);
        assert!(v.iter().filter(|s| s.mode == "off").all(|s| s.state == State::Off));
    }

    #[test]
    fn a_fixed_slot_follows_its_session_or_says_missing_or_offline() {
        let t0 = Instant::now();
        let mut w = Watch::new(with(vec![fixed("gone"), fixed_on("dev", "r"), fixed_on("nowhere", "q")]));
        w.update_slots(vec![slot("gone", true)], t0);
        w.update_remote(vec![snap("dev", Ok(vec![slot("r", true)]))], t0);
        let v = w.views(t0);
        assert_eq!((v[0].state, v[0].missing), (State::Running, false));
        assert_eq!((v[1].state, v[1].instance.as_str()), (State::Running, "name-dev"));
        // an instance that never showed up: offline (the board gets idle)
        assert_eq!((v[2].state, v[2].offline, v[2].missing), (State::Idle, true, false));
        // the local session is closed: "not found", idle for the board; its place is not taken by an automatic slot
        w.update_slots(vec![slot("other", false)], t0);
        let v = w.views(t0);
        assert_eq!((v[0].state, v[0].missing, v[0].offline, v[0].mode), (State::Idle, true, false, "fixed"));
        assert_eq!(v[3].key, "other");
        // the instance is up but the session is gone: not found; then the instance goes down: offline
        w.update_remote(vec![snap("dev", Ok(vec![]))], t0);
        assert!(w.views(t0)[1].missing);
        w.update_remote(vec![snap("dev", Err("tunnel down".into()))], t0);
        let v = w.views(t0);
        assert_eq!((v[1].offline, v[1].missing, v[1].instance.as_str()), (true, false, "name-dev"));
    }

    #[test]
    fn nothing_is_shown_before_the_gateway_answered_and_after_it_is_lost() {
        let t0 = Instant::now();
        let mut w = Watch::new(with(vec![fixed("a"), SlotCfg::Off]));
        assert!(w.views(t0).iter().all(|s| s.state == State::Off));
        w.update_slots(vec![slot("a", true)], t0);
        assert_eq!(w.views(t0)[0].state, State::Running);
        w.clear();
        let v = w.views(t0);
        assert!(v.iter().all(|s| s.state == State::Off && !s.missing) && w.instances().is_empty());
        assert_eq!((v[0].mode, v[1].mode), ("fixed", "off"));
    }

    #[test]
    fn automatic_choice_across_instances_is_rank_then_newest_turn() {
        let t0 = Instant::now();
        let mut w = Watch::new(with(vec![SlotCfg::Auto, SlotCfg::Auto, SlotCfg::Auto, SlotCfg::Auto]));
        w.expect_remote(); // the remote answer is awaited, so the local sessions do not take the slots first
        let mk = |k: &str, ts: &str| CrewSlot { key: k.into(), title: k.into(), last_turn_ts: ts.into(), ..Default::default() };
        let mut waiting_remote = mk("rw", "2026-01-01T00:00:00Z"); // old turn, but waiting for you
        waiting_remote.pending_approval = true;
        let mut busy_local = mk("lb", "2026-01-02T00:00:00Z");
        busy_local.running = true;
        w.update_slots(vec![mk("l1", "2026-03-01T00:00:00Z"), busy_local, mk("l2", "2026-02-01T00:00:00Z")], t0);
        assert!(w.views(t0).iter().all(|s| s.state == State::Off)); // still waiting for the remote answer
        w.update_remote(vec![snap("dev", Ok(vec![waiting_remote, mk("r1", "2026-04-01T00:00:00Z"), mk("r2", "2026-01-15T00:00:00Z")]))], t0);
        let v = w.views(t0);
        // 6 automatic slots: waiting first, then running, then the idle ones newest first across both machines
        assert_eq!(keys(&v), ["dev\u{1f}rw", "lb", "dev\u{1f}r1", "l1", "l2", "dev\u{1f}r2"]);
        assert_eq!(v[0].state, State::Waiting);
        assert_eq!(w.shown_instances(), ["dev"]);
    }

    #[test]
    fn an_offline_remote_goes_idle_and_does_not_touch_the_local_sessions() {
        let t0 = Instant::now();
        let mut w = Watch::new(with(vec![fixed_on("dev", "r")]));
        w.update_slots(vec![slot("l", true)], t0);
        w.update_remote(vec![snap("dev", Ok(vec![slot("r", true)]))], t0);
        assert!(w.views(t0).iter().any(|s| s.instance == "name-dev" && s.state == State::Running));
        // the instance goes offline: its slot stays, idle + offline, the local session is untouched
        w.update_remote(vec![snap("dev", Err("tunnel down".into()))], t0);
        let v = w.views(t0);
        let r = v.iter().find(|s| s.instance == "name-dev").unwrap();
        assert_eq!((r.state, r.offline, r.title.as_str()), (State::Idle, true, "title r"));
        let l = v.iter().find(|s| s.key == "l").unwrap();
        assert_eq!((l.state, l.offline), (State::Running, false));
        assert!(w.instances()[0].offline.is_some());
        // it vanishes from the list: still offline, not forgotten
        w.update_remote(vec![], t0);
        assert!(w.views(t0).iter().any(|s| s.instance == "name-dev" && s.offline));
        // and when it is back it is online again
        w.update_remote(vec![snap("dev", Ok(vec![slot("r", false)]))], t0);
        assert!(w.views(t0).iter().any(|s| s.instance == "name-dev" && !s.offline && s.state == State::Done)); // it finished meanwhile
    }

    #[test]
    fn an_idle_session_is_not_waiting_for_you() {
        let t0 = Instant::now();
        let mut w = Watch::new(autos());
        // the gateway reports waiting_for_input for every idle session whose last message is the assistant's
        let idle = |k: &str, ts: &str| CrewSlot { key: k.into(), title: k.into(), waiting_for_input: true, last_turn_ts: ts.into(), ..Default::default() };
        w.update_slots(vec![idle("a", "1"), idle("b", "5"), idle("c", "3"), idle("d", "4"), idle("e", "2")], t0);
        let v = w.views(t0);
        assert!(v.iter().take(5).all(|s| s.state == State::Idle), "{v:?}");
        assert_eq!(keys(&v)[..5], ["b", "d", "c", "e", "a"]);
        // an open question or a pending approval is what waiting means
        let mut q = idle("b", "5");
        q.needs_input = true;
        w.update_slots(vec![q, idle("c", "3")], t0);
        assert!(w.views(t0).iter().any(|s| s.key == "b" && s.state == State::Waiting));
    }
}
