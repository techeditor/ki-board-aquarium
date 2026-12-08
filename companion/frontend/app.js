"use strict";
// The page talks to the program only through these commands (see src-tauri/build.rs and capabilities/main.json).
const invoke = (cmd, args) => window.__TAURI__.core.invoke(cmd, args || {});
const $ = id => document.getElementById(id);
const logEl = $("log");
let last = 0, paused = false, lines = [], query = "";
const cats = () => [...document.querySelectorAll(".cat-f")].filter(c => c.checked).map(c => c.value).join(",");
// the six session slots; the colour of each comes from the theme the board reports (status.slots[i].rgb)
const COLORS = ["s1", "s2", "s3", "s4", "s5", "s6"];
const STEP_KEY = { begin: "theme.step.begin", baud: "theme.step.baud", send: "theme.step.send", verify: "theme.step.verify" };
const MODE_KEY = { auto: "mode.auto", fixed: "mode.fixed", off: "mode.off" };
const DOT_KEY = { crew: "dot.crew", serial: "dot.serial", board: "dot.board" };
const STATE_KEY = { off: "state.off", idle: "state.idle", running: "state.running", tool: "state.tool", waiting: "state.waiting", error: "state.error", done: "state.done" };

// ---- texts: one table (i18n.json, the same file the program reads), `L(key, args...)` gives the text in the saved language
let I18N = null, lang = "zh", theme = "system", localName = "";
const L = (key, ...args) => {
  let s = I18N && I18N[lang] && I18N[lang][key] !== undefined ? I18N[lang][key] : key;
  args.forEach((a, i) => { s = s.split("{" + i + "}").join(a); });
  return s;
};
// the colour of slot i in the theme the board reports (the Classic colours before it did)
const paint = (el, i) => { const c = lastStatus && lastStatus.theme && lastStatus.theme.colors[i]; if (c) el.style.background = c; };
const FISH = c => L("slot.n", COLORS.indexOf(c) + 1);

// ---- tooltips: one floating box. It opens on hover and on keyboard focus of any [data-tip] element (the "i" icons and
// the slot cards), sits above the element (below when there is no room above), and never takes the pointer.
const tipEl = $("tip");
let tipFor = null, infoSeq = 0;
function placeTip(el) {
  tipEl.textContent = el.dataset.tip;
  tipEl.hidden = false;
  tipEl.style.left = "0px"; tipEl.style.top = "0px";
  const r = el.getBoundingClientRect(), w = tipEl.offsetWidth, h = tipEl.offsetHeight, gap = 8, m = 6;
  const vw = document.documentElement.clientWidth, vh = document.documentElement.clientHeight;
  let top = r.top - gap - h, side = "top";
  if (top < m) { top = r.bottom + gap; side = "bottom"; }
  if (top + h > vh - m) top = Math.max(m, vh - m - h);
  const left = Math.min(Math.max(m, r.left + r.width / 2 - w / 2), Math.max(m, vw - m - w));
  tipEl.style.left = Math.round(left) + "px"; tipEl.style.top = Math.round(top) + "px";
  tipEl.dataset.side = side;
}
function showTip(el) { if (!el.dataset.tip) return; tipFor = el; placeTip(el); }
function hideTip() { tipFor = null; tipEl.hidden = true; }
document.addEventListener("mouseover", e => { const el = e.target.closest && e.target.closest("[data-tip]"); if (el) { if (el !== tipFor) showTip(el); } else if (tipFor) hideTip(); });
document.addEventListener("focusin", e => { const el = e.target.closest && e.target.closest("[data-tip]"); if (el) showTip(el); else hideTip(); });
document.addEventListener("focusout", hideTip);
document.addEventListener("keydown", e => { if (e.key === "Escape" && tipFor) hideTip(); });
window.addEventListener("blur", hideTip);
window.addEventListener("resize", hideTip);
document.addEventListener("scroll", hideTip, true);
// An "i" icon is a focusable element that carries its text for screen readers through aria-describedby.
function setTip(el, text) {
  el.dataset.tip = text;
  if (!el.classList.contains("info")) return;
  if (!el.id) el.id = "info" + (++infoSeq);
  let d = $(el.id + "-d");
  if (!d) { d = document.createElement("span"); d.id = el.id + "-d"; d.className = "sr"; el.after(d); el.setAttribute("aria-describedby", d.id); }
  d.textContent = text;
}
function applyStatic() {
  document.documentElement.lang = lang === "zh" ? "zh-CN" : "en";
  document.querySelectorAll("[data-i18n]").forEach(e => { e.textContent = L(e.dataset.i18n); });
  document.querySelectorAll("[data-ph-i18n]").forEach(e => { e.placeholder = L(e.dataset.phI18n); e.setAttribute("aria-label", L(e.dataset.phI18n)); });
  document.querySelectorAll("[data-aria-i18n]").forEach(e => e.setAttribute("aria-label", L(e.dataset.ariaI18n)));
  document.querySelectorAll("[data-tip-i18n]").forEach(e => setTip(e, L(e.dataset.tipI18n)));
  updatePrefs();
  $("pause").textContent = L(paused ? "log.resume" : "log.pause");
  hideTip();
}

// ---- theme: light and dark are two sets of CSS variables chosen by html[data-theme]; "system" follows the OS
const THEMES = ["system", "light", "dark"], THEME_KEY = { system: "pref.system", light: "pref.light", dark: "pref.dark" }, LANG_NAME = { zh: "中文", en: "English" };
const dark = matchMedia("(prefers-color-scheme: dark)");
function applyTheme() {
  document.documentElement.dataset.theme = theme === "system" ? (dark.matches ? "dark" : "light") : theme;
  updatePrefs();
}
dark.addEventListener("change", () => { if (theme === "system") applyTheme(); });
applyTheme();
// Switching is immediate; the program stores it (settings.json) without touching the rest of the settings form.
async function setPrefs(next) {
  theme = next.theme || theme; lang = next.lang || lang;
  applyTheme(); applyStatic(); redraw();
  try { await invoke("set_prefs", { theme, lang }); } catch (e) { say(L("err.save", String(e)), true); }
}
// Two icon buttons: colour cycles auto -> light -> dark; language toggles. Each says its state and what a click does.
function nextTheme() { return THEMES[(THEMES.indexOf(theme) + 1) % THEMES.length]; }
function nextLang() { return lang === "zh" ? "en" : "zh"; }
function updatePrefs() {
  const bt = $("b-theme"), bl = $("b-lang");
  if (!bt || !bl) return;
  bt.dataset.mode = theme;
  const tt = L("pref.theme_tip", L(THEME_KEY[theme]), L(THEME_KEY[nextTheme()]));
  setTip(bt, tt); bt.setAttribute("aria-label", tt);
  const lt = L("pref.lang_tip", LANG_NAME[lang], nextLang() === "en" ? "English" : "中文");
  setTip(bl, lt); bl.setAttribute("aria-label", lt);
  if (tipFor === bt || tipFor === bl) placeTip(tipFor);
}
$("b-theme").onclick = () => setPrefs({ theme: nextTheme() });
$("b-lang").onclick = () => setPrefs({ lang: nextLang() });
function redraw() {
  if (lastStatus) status(lastStatus);
  if (form) { drawPorts(); drawSessions(); touch(); }
  if (cfg) { $("s-path").textContent = L("set.logpath", logPath); $("s-cfg").textContent = L("set.cfgpath", cfgPath); }
}

// ---- tabs (the last one is remembered)
let tab = "status";
const store = { get(k) { try { return localStorage.getItem(k); } catch (e) { return null; } }, set(k, v) { try { localStorage.setItem(k, v); } catch (e) { /* no storage */ } } };
function showTab(t) {
  tab = t;
  store.set("aq-tab", t);
  document.querySelectorAll(".tab").forEach(b => b.classList.toggle("on", b.dataset.tab === t));
  ["status", "themes", "wifi", "log", "settings"].forEach(n => $("p-" + n).classList.toggle("on", n === t));
  if (t === "log") logEl.scrollTop = logEl.scrollHeight;
  if (t === "settings" && !dirty()) { loadSettings(); loadSessions(); }
}
function goTab(t) {
  if (t === tab) return;
  if (tab === "settings" && dirty()) { pendingTab = t; $("modal2").classList.add("open"); return; }
  showTab(t);
}
let pendingTab = null;
document.querySelectorAll(".tab").forEach(b => b.onclick = () => goTab(b.dataset.tab));
$("u-stay").onclick = () => { pendingTab = null; $("modal2").classList.remove("open"); };
$("u-drop").onclick = () => { $("modal2").classList.remove("open"); resetForm(); const t = pendingTab; pendingTab = null; showTab(t); };
$("u-save").onclick = async () => { $("modal2").classList.remove("open"); const t = pendingTab; pendingTab = null; if (await save()) showTab(t); };

// ---- status
let lastStatus = null;
function dur(s) {
  if (s < 60) return L("dur.s", s);
  if (s < 3600) return L("dur.ms", Math.floor(s / 60), String(s % 60).padStart(2, "0"));
  return L("dur.hm", Math.floor(s / 3600), String(Math.floor(s / 60) % 60).padStart(2, "0"));
}
function card(id, cls, value, sub) {
  $("c-" + id).className = "card " + cls; $("c-" + id + "-v").textContent = value; $("c-" + id + "-s").textContent = sub;
  const d = $("d-" + id); d.className = "dotitem " + cls;
  setTip(d, L(DOT_KEY[id]) + ": " + value + (sub ? " (" + sub + ")" : ""));
}
function status(s) {
  lastStatus = s;
  localName = s.local_name || localName;
  $("ver").textContent = s.version;
  document.title = L("app.title") + " " + s.version;
  $("versions").textContent = L("ver.line", s.version, s.board_linked && s.board_fw ? s.board_fw : L("val.not_linked"), s.gateway_version || L("val.unknown"));
  if (s.crew === "connected") card("crew", "ok", L("val.connected"), L("val.readonly"));
  else if (s.crew === "connecting") card("crew", "warn", L("val.connecting"), L("val.readonly"));
  else card("crew", "bad", L("val.disconnected"), s.crew_error || L("val.readonly"));
  card("serial", s.serial ? "ok" : "bad", s.serial ? L("val.online") : L("val.offline"), s.serial || (s.serial_error ? L("val.not_open") + "：" + s.serial_error : L("val.not_open")));
  if (!s.board_linked) card("board", "bad", L("val.offline"), L("val.not_linked"));
  else if (s.board_crew_on === false) card("board", "warn", L("val.online"), L("card.board_off", s.board_fw));
  else card("board", "ok", L("val.online"), L("card.board_on", s.board_fw));
  const el = $("slots"); el.textContent = "";
  s.slots.forEach(x => {
    const idle = x.state === "off" && !x.offline && !x.missing;
    const r = document.createElement("div"); r.className = "slot" + (idle ? " off" : "");
    const sw = document.createElement("span"); sw.className = "sw"; if (x.rgb) sw.style.background = x.rgb;
    const f = document.createElement("span"); f.className = "fish"; f.textContent = FISH(COLORS[s.slots.indexOf(x)]);
    const m = document.createElement("span"); m.className = "smode m-" + x.mode; m.textContent = MODE_KEY[x.mode] ? L(MODE_KEY[x.mode]) : "";
    const t = document.createElement("span"); t.className = "stitle";
    if (idle) t.textContent = "-";
    else {
      const i = document.createElement("span"); i.className = "inst"; i.textContent = x.instance || localName; if (i.textContent) t.append(i);
      t.append((x.title || L("slot.untitled")) + (x.state === "tool" && x.tool ? "  [" + x.tool + "]" : ""));
    }
    const b = document.createElement("span");
    b.className = "badge st-" + (x.offline ? "offline" : (x.missing ? "missing" : x.state));
    b.textContent = x.offline ? L("badge.offline") : (x.missing ? L("badge.missing") : (x.state === "off" && x.mode === "off" ? L("mode.off") : (STATE_KEY[x.state] ? L(STATE_KEY[x.state]) : x.state)));
    const d = document.createElement("span"); d.className = "dur"; d.textContent = idle ? "" : dur(x.secs || 0);
    r.append(sw, f, m, t, b, d); el.append(r);
  });
  remotes(s);
  themes(s);
  wifiPage(s);
  $("cnt").textContent = L("cnt", s.tx, s.rx, s.acks);
}
// ---- themes: three cards (built-in, slot A, slot B). A pack file is chosen for one slot and written
// over the serial port by the program; the slot is always named here, the board never picks one.
const CLASSIC_COLORS = ["#FF9640", "#2F78EB", "#AAE65A", "#F06EC8", "#3CDCB4", "#9B7BFF"];
const KB = n => Math.round(n / 1024);
function themeName(zh, en) { return (lang === "en" ? en || zh : zh || en) || ""; }
const slotLabel = n => L(n === 0 ? "theme.builtin" : n === 1 ? "theme.slot_a" : "theme.slot_b");
let thSig = "", thFor = 0, thDlg = null, thErr = ""; // thErr: why the last request was refused (shown until the next one)
// // thFor: the slot a file is being chosen for; thDlg: {kind, n, b64?} while the confirm box is open
const thFail = e => { thErr = String(e); if (lastStatus) themes(lastStatus); };
function thSay(msg, cls) { const st = $("th-state"); st.textContent = msg; st.className = cls || "err"; }
function themeCard(n, c, t, busy, linked) {
  const on = t.known && t.active === n, ok = c.state === "ok";
  const el = document.createElement("div"); el.className = "thcard" + (on ? " use" : "");
  const head = document.createElement("div"); head.className = "thhead";
  const lb = document.createElement("span"); lb.textContent = slotLabel(n);
  const tag = document.createElement("span");
  if (on) { tag.className = "tag use"; tag.textContent = L("theme.in_use"); }
  else if (c.state === "bad") { tag.className = "tag bad"; tag.textContent = L("theme.bad"); }
  else if (c.state === "old") { tag.className = "tag bad"; tag.textContent = L("theme.old"); }
  else if (c.state === "empty") { tag.className = "tag"; tag.textContent = L("theme.empty"); }
  head.append(lb, tag);
  let img;
  if (c.preview) { img = document.createElement("img"); img.className = "thimg"; img.src = c.preview; img.alt = ""; }
  else { img = document.createElement("div"); img.className = "thimg none"; img.textContent = L(ok ? "theme.no_preview" : "theme.no_pack"); }
  const nm = document.createElement("div"); nm.className = "thname";
  nm.textContent = ok ? themeName(c.name_zh, c.name_en) : L(c.state === "bad" ? "theme.bad_hint" : c.state === "old" ? "theme.old_hint" : c.state === "empty" ? "theme.empty_hint" : "theme.unknown");
  const meta = document.createElement("div"); meta.className = "dim small thhint";
  if (ok) {
    const both = c.name_zh && c.name_en && c.name_zh !== c.name_en ? (lang === "en" ? c.name_zh : c.name_en) : "";
    meta.textContent = (both ? both + "　" : "") + L("theme.author", c.author || "-");
  }
  const sw = document.createElement("span"); sw.className = "swrow";
  (ok ? c.colors : []).forEach((x, i) => { const e = document.createElement("span"); e.className = "sw"; e.style.background = x; e.title = L("slot.n", i + 1) + " " + x; sw.append(e); });
  if (!ok) { const e = document.createElement("span"); e.className = "sw none"; sw.append(e); }
  const btns = document.createElement("div"); btns.className = "thbtns";
  const mk = (key, fn, off) => { const b = document.createElement("button"); b.textContent = L(key); b.disabled = off; b.onclick = fn; btns.append(b); return b; };
  const idle = linked && !busy;
  if (n > 0) mk("theme.write", () => { thFor = n; $("th-file").click(); }, !idle);
  mk(on ? "theme.in_use" : "theme.use", () => (thErr = "", invoke("theme_use", { n }).catch(thFail)), on || !ok || !idle);
  if (n > 0) mk("theme.delete", () => openThDlg({ kind: "delete", n, name: ok ? themeName(c.name_zh, c.name_en) : "", on }), !idle || c.state === "empty" || c.state === "unknown");
  el.append(head, img, nm, meta, sw, btns);
  return el;
}
function themes(s) {
  const t = s.theme, ins = s.install, busy = ins.phase === "running", linked = s.board_linked;
  const sig = JSON.stringify([t, busy, linked, lang]);
  if (sig !== thSig) {
    thSig = sig;
    const el = $("th-cards"); el.textContent = "";
    const builtin = { state: "ok", name_zh: "经典", name_en: "Classic", author: "Ki-board", colors: CLASSIC_COLORS, preview: "builtin-preview.png" };
    el.append(themeCard(0, builtin, t, busy, linked));
    t.slots.forEach((c, i) => el.append(themeCard(i + 1, c, t, busy, linked)));
  }
  if (busy) thSay(L(STEP_KEY[ins.step] || "theme.step.begin") + "　" + L("theme.progress", "", ins.percent, ins.kbps, ins.baud).trim(), "dim");
  else if (thErr) thSay(thErr, "err");
  else if (ins.phase === "done") thSay(L("theme.done", ins.slot === 1 ? "A" : "B") + "　" + L("theme.done_baud", ins.baud) + (ins.note ? "　" + L("theme.baud_note", ins.note) : ""), ins.note ? "dim" : "good");
  else if (ins.phase === "failed") thSay(L("theme.failed", ins.error), "err");
  else if (t.use_failed) thSay(L("theme.use_failed"), "err");
  else if (!linked) thSay(L("theme.not_known"), "dim");
  else thSay("", "dim");
  $("th-bar").hidden = !busy; $("th-bar-i").style.width = ins.percent + "%";
  $("th-cancel").hidden = !busy;
}
// the confirm box: writing a pack (shows the pack and what it replaces) and deleting a slot
function openThDlg(d) {
  thDlg = d;
  const slot = slotLabel(d.n), cur = lastStatus && lastStatus.theme.slots[d.n - 1], use = lastStatus && lastStatus.theme.active === d.n;
  $("th-dlg-pack").hidden = d.kind !== "write";
  if (d.kind === "write") {
    const i = d.info;
    $("th-dlg-title").textContent = L("theme.dlg.write_title", slot);
    $("th-dlg-prev").src = i.preview; $("th-dlg-prev").hidden = !i.preview;
    $("th-dlg-info").textContent = L("theme.file_info", themeName(i.name_zh, i.name_en), d.file, i.author || "-", i.license || "-", KB(i.size));
    let body = L("theme.dlg.write_body", slot);
    if (cur && cur.state === "ok") body += "\n" + L("theme.dlg.replaces", themeName(cur.name_zh, cur.name_en));
    if (use) body += "\n" + L("theme.dlg.write_in_use", slot);
    $("th-dlg-body").textContent = body;
    $("th-dlg-yes").textContent = L("theme.dlg.write_yes", slot);
  } else {
    $("th-dlg-title").textContent = L("theme.dlg.del_title", slot);
    let body = L("theme.dlg.del_body", slot, d.name || "-");
    if (use) body += "\n" + L("theme.dlg.del_in_use");
    $("th-dlg-body").textContent = body;
    $("th-dlg-yes").textContent = L("theme.dlg.del_yes", slot);
  }
  $("th-dlg-body").style.whiteSpace = "pre-line";
  $("modal5").classList.add("open"); $("th-dlg-no").focus();
}
function closeThDlg() { thDlg = null; $("modal5").classList.remove("open"); }
$("th-dlg-no").onclick = closeThDlg;
$("th-dlg-yes").onclick = async () => {
  const d = thDlg; closeThDlg();
  if (!d) return;
  thErr = "";
  try {
    if (d.kind === "write") await invoke("theme_install", { data: d.b64, slot: d.n });
    else await invoke("theme_delete", { n: d.n });
  } catch (err) { thFail(err); }
};
$("th-file").onchange = async e => {
  const f = e.target.files[0]; e.target.value = "";
  if (!f || !thFor) return;
  const n = thFor;
  try {
    const b64 = await new Promise((ok, no) => { const r = new FileReader(); r.onload = () => ok(String(r.result).split(",")[1] || ""); r.onerror = () => no(r.error); r.readAsDataURL(f); });
    const info = await invoke("theme_inspect", { data: b64 });
    openThDlg({ kind: "write", n, b64, info, file: f.name });
  } catch (err) { thFail(err); }
};
$("th-cancel").onclick = () => invoke("theme_cancel");
// ---- Wi-Fi (firmware 0.4.2, docs/crew-link-protocol.md): the board's state, a scan, joining a network, the saved list.
// The password lives in the dialog's input for as long as the dialog is open; it goes to the program in one call and the input is cleared.
const SVG = "http://www.w3.org/2000/svg";
function sigIcon(rssi) {
  const n = rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -75 ? 2 : 1;
  const s = document.createElementNS(SVG, "svg"); s.setAttribute("viewBox", "0 0 18 14"); s.setAttribute("width", "18"); s.setAttribute("height", "14");
  s.setAttribute("class", "sig" + (n <= 1 ? " weak" : "")); s.setAttribute("role", "img"); s.setAttribute("aria-label", L("wifi.signal", rssi));
  for (let i = 0; i < 4; i++) { const r = document.createElementNS(SVG, "rect"); r.setAttribute("class", "b" + (i < n ? " on" : "")); r.setAttribute("x", String(i * 4.6)); r.setAttribute("y", String(12 - 3.4 * (i + 1) + 1.6)); r.setAttribute("width", "3.2"); r.setAttribute("height", String(3.4 * (i + 1) - 1.6)); r.setAttribute("rx", "0.8"); s.append(r); }
  return s;
}
function lockIcon(secure) {
  const s = document.createElementNS(SVG, "svg"); s.setAttribute("viewBox", "0 0 14 14"); s.setAttribute("class", "lock" + (secure ? "" : " open")); s.setAttribute("role", "img"); s.setAttribute("aria-label", L(secure ? "wifi.secured" : "wifi.open_net"));
  const b = document.createElementNS(SVG, "rect"); b.setAttribute("x", "2.5"); b.setAttribute("y", "6.5"); b.setAttribute("width", "9"); b.setAttribute("height", "6"); b.setAttribute("rx", "1.2"); b.setAttribute("fill", "currentColor");
  const a = document.createElementNS(SVG, "path"); a.setAttribute("d", secure ? "M4.6 6.5V4.6a2.4 2.4 0 0 1 4.8 0v1.9" : "M4.6 6.5V4.6a2.4 2.4 0 0 1 4.6-.9"); a.setAttribute("fill", "none"); a.setAttribute("stroke", "currentColor"); a.setAttribute("stroke-width", "1.5"); a.setAttribute("stroke-linecap", "round");
  s.append(a, b); return s;
}
let wifiSig = "";
function wifiTime(utc) { try { return new Date(utc * 1000).toLocaleString(lang === "en" ? "en-GB" : "zh-CN", { hour12: false }); } catch (e) { return String(utc); } }
const WREASON = { password: "wifi.reason.password", not_found: "wifi.reason.not_found", timeout: "wifi.reason.timeout", ntp: "wifi.reason.ntp", busy: "wifi.reason.busy", args: "wifi.reason.args", nolink: "wifi.reason.nolink" };
const wreason = r => L(WREASON[r] || WREASON.timeout);
function wifiPage(s) {
  const w = s.wifi;
  if (!w) return;
  const sig = JSON.stringify([w, s.board_linked, lang, wifiDlgOpen()]);
  if (sig === wifiSig) return;
  wifiSig = sig;
  const joining = w.join_phase === "running", ok = s.board_linked && w.supported;
  // state
  const st = $("wf-state"); st.textContent = "";
  const line = (t, cls) => { const d = document.createElement("div"); if (cls) d.className = cls; d.textContent = t; st.append(d); };
  if (!ok || !w.known) line(L(s.board_linked && !w.supported ? "wifi.err.fw" : "wifi.not_known"), "dim");
  else {
    line(w.link ? L("wifi.link_on", w.ssid || "-", w.rssi, w.ip || "-") : L("wifi.link_off"), w.link ? "good" : "");
    if (w.ssid && !w.link) line(L("wifi.last_net", w.ssid), "dim");
    line(w.last_sync ? L("wifi.last_sync", wifiTime(w.last_sync)) : L("wifi.never_sync"), "dim");
    line(L("wifi.counts", w.syncs, w.fails), "dim");
    if (w.reason && !w.busy) line(L("wifi.last_fail", wreason(w.reason)), "err");
  }
  $("wf-off").disabled = !ok || !w.known || joining;
  // scan
  const sc = $("wf-scan");
  sc.textContent = L(w.scan_phase === "running" ? "wifi.scanning" : "wifi.scan"); sc.disabled = !ok || w.scan_phase === "running" || joining;
  $("wf-manual").disabled = !ok || joining;
  const list = $("wf-list"); list.textContent = "";
  const note = t => { const d = document.createElement("div"); d.className = "note"; d.textContent = t; list.append(d); };
  if (w.scan_phase === "failed") note(L("wifi.scan_failed"));
  else if (w.scan_phase === "idle") note(L("wifi.scan_none"));
  else if (w.scan_phase === "done" && !w.scan.length) note(L("wifi.scan_empty"));
  w.scan.forEach(a => {
    const r = document.createElement("div"); r.className = "wf-row";
    const nm = document.createElement("span"); nm.className = "nm"; nm.textContent = a.ssid; nm.title = a.ssid;
    const ch = document.createElement("span"); ch.className = "m"; ch.textContent = L("wifi.channel", a.channel);
    const rs = document.createElement("span"); rs.className = "m"; rs.textContent = a.rssi + " dBm";
    const tag = document.createElement("span"); tag.className = "tag up"; tag.textContent = L("wifi.saved_tag"); tag.style.visibility = a.saved ? "visible" : "hidden"; // always takes its column, so the rows line up
    const b = document.createElement("button"); b.textContent = L("wifi.connect"); b.disabled = joining || !ok;
    b.onclick = () => openWifiDlg({ ssid: a.ssid, secure: a.secure, manual: false });
    r.append(sigIcon(a.rssi), lockIcon(a.secure), nm, ch, rs, tag, b); list.append(r);
  });
  // join progress
  const j = $("wf-join");
  if (joining) { j.textContent = L("wifi.join.running", w.join_ssid); j.className = "dim"; }
  else if (w.join_phase === "ok") { j.textContent = L(w.join_reason === "ntp" ? "wifi.join.ok_ntp" : "wifi.join.ok", w.join_ssid); j.className = "good"; }
  else if (w.join_phase === "failed") { j.textContent = L("wifi.join.failed", w.join_ssid, wreason(w.join_reason || "timeout")); j.className = "err"; }
  else { j.textContent = ""; j.className = "dim"; }
  $("wf-bar").hidden = !joining && w.scan_phase !== "running";
  // saved
  const sv = $("wf-saved"); sv.textContent = "";
  $("wf-saved-n").textContent = w.known ? L("wifi.saved_count", w.saved.length, w.max || 8) : "";
  if (!w.saved.length) { const d = document.createElement("div"); d.className = "note"; d.textContent = L("wifi.saved_none"); sv.append(d); }
  w.saved.forEach((name, i) => {
    const r = document.createElement("div"); r.className = "wf-row wf-saved";
    const nm = document.createElement("span"); nm.className = "nm"; nm.textContent = name; nm.title = name;
    const b = document.createElement("button"); b.textContent = L("wifi.delete"); b.disabled = !ok || joining;
    b.onclick = () => invoke("wifi_delete", { n: i }).catch(e => wifiSay(e));
    r.append(nm, b); sv.append(r);
  });
  $("wf-forget").disabled = !ok || joining || !w.saved.length;
}
function wifiSay(e) { const j = $("wf-join"); j.textContent = String(e); j.className = "err"; }
$("wf-scan").onclick = () => invoke("wifi_scan").catch(wifiSay);
$("wf-off").onclick = () => invoke("wifi_off").catch(wifiSay);
// the connect dialog: a scanned network (name fixed, password only when it is secured) or a typed one (hidden network)
let dlg = null;
const wifiDlgOpen = () => !!dlg;
function dlgSync() {
  const open = $("wf-open").checked;
  $("wf-ssid").readOnly = !dlg.manual;
  $("wf-open-row").hidden = !dlg.manual;
  $("wf-pw").disabled = open || (!dlg.manual && !dlg.secure);
  $("wf-pw-row").hidden = !dlg.manual && !dlg.secure;
  if ($("wf-pw").disabled) $("wf-pw").value = "";
  $("wf-note").textContent = L(!dlg.manual && !dlg.secure ? "wifi.dlg.open_note" : "wifi.dlg.note");
}
function openWifiDlg(d) {
  dlg = d;
  $("wf-ssid").value = d.ssid || ""; $("wf-open").checked = false; $("wf-pw").value = ""; $("wf-pw").type = "password";
  $("wf-eye").textContent = L("wifi.dlg.show"); $("wf-err").textContent = "";
  dlgSync(); $("modal3").classList.add("open");
  (d.manual ? $("wf-ssid") : ($("wf-pw").disabled ? $("wf-go") : $("wf-pw"))).focus();
}
function closeWifiDlg() { $("wf-pw").value = ""; $("wf-pw").type = "password"; dlg = null; $("modal3").classList.remove("open"); wifiSig = ""; }
$("wf-manual").onclick = () => openWifiDlg({ ssid: "", secure: true, manual: true });
$("wf-open").onchange = dlgSync;
$("wf-eye").onclick = () => { const p = $("wf-pw"), show = p.type === "password"; p.type = show ? "text" : "password"; $("wf-eye").textContent = L(show ? "wifi.dlg.hide" : "wifi.dlg.show"); };
$("wf-cancel").onclick = closeWifiDlg;
$("wf-form").onsubmit = async e => {
  e.preventDefault();
  const ssid = $("wf-ssid").value, enc = new TextEncoder();
  const pw = $("wf-pw").disabled ? "" : $("wf-pw").value;
  if (!ssid || enc.encode(ssid).length > 32) { $("wf-err").textContent = L("wifi.err.ssid"); return; }
  if (enc.encode(pw).length > 63) { $("wf-err").textContent = L("wifi.err.password"); return; }
  try { await invoke("wifi_join", { ssid, password: pw }); closeWifiDlg(); }
  catch (err) { $("wf-err").textContent = String(err); }
};
$("modal3").addEventListener("keydown", e => { if (e.key === "Escape") closeWifiDlg(); });
$("wf-forget").onclick = () => { $("wf-forget-body").textContent = L("wifi.forget_body", lastStatus && lastStatus.wifi ? lastStatus.wifi.saved.length : 0); $("modal4").classList.add("open"); $("wf-forget-no").focus(); };
$("wf-forget-no").onclick = () => $("modal4").classList.remove("open");
$("wf-forget-yes").onclick = () => { $("modal4").classList.remove("open"); invoke("wifi_forget").catch(wifiSay); };
// The instance list: this machine's Kiro Crew first (its real name), then the remote instances the gateway reports.
function remotes(s) {
  const el = $("remotes"); el.textContent = "";
  const row = (name, online, text) => {
    const d = document.createElement("div"); d.className = "rem";
    const n = document.createElement("span"); n.textContent = name;
    const g = document.createElement("span"); g.className = "tag " + (online ? "up" : "down"); g.textContent = online ? L("val.online") : L("val.offline");
    const v = document.createElement("span"); v.className = "rv"; v.textContent = text;
    d.append(n, g, v); el.append(d);
  };
  const line = t => { const d = document.createElement("div"); d.className = "note"; d.textContent = t; el.append(d); };
  row(s.local_name || "-", s.crew === "connected", L("rem.gwver", s.gateway_version || L("val.unknown")));
  if (!s.remote_enabled) return line(L("rem.disabled"));
  if (s.remote_note) return line(L("rem.note", s.remote_note));
  if (!s.remotes.length) return line(L("rem.none"));
  s.remotes.forEach(r => row(r.name, r.online, L("rem.gwver", r.version || L("val.unknown")) + (r.online ? "" : "  ·  " + r.offline)));
}
$("reconnect").onclick = async () => { try { await invoke("reconnect"); $("r-msg").textContent = L("msg.reconnecting"); } catch (e) { $("r-msg").textContent = L("msg.reconnect_fail"); } setTimeout(() => $("r-msg").textContent = "", 3000); };

// ---- log
function matches(d) { return !query || d.textContent.toLowerCase().includes(query); }
function render(e) {
  const d = document.createElement("div");
  d.className = "l c-" + e.cat;
  const ts = document.createElement("span"); ts.className = "ts"; ts.textContent = e.ts + " ";
  const c = document.createElement("span"); c.className = "cat"; c.textContent = e.cat;
  d.append(ts, c, document.createTextNode(" " + e.text));
  if (!matches(d)) d.classList.add("hide");
  logEl.append(d);
  lines.push(d);
  while (lines.length > 2000) lines.shift().remove();
}
async function poll() {
  try {
    const j = await invoke("get_log", { since: last, cats: cats() });
    status(j.status);
    if (!paused) {
      j.entries.forEach(render);
      last = j.last_id;
      if (j.entries.length) logEl.scrollTop = logEl.scrollHeight;
    }
  } catch (e) { /* the program is shutting down */ }
  setTimeout(poll, 500);
}
document.querySelectorAll(".cat-f").forEach(c => c.addEventListener("change", () => { logEl.textContent = ""; lines = []; last = 0; }));
$("q").addEventListener("input", e => { query = e.target.value.trim().toLowerCase(); lines.forEach(d => d.classList.toggle("hide", !matches(d))); });
$("pause").onclick = () => { paused = !paused; $("pause").textContent = L(paused ? "log.resume" : "log.pause"); };
$("clear").onclick = async () => { await invoke("clear_log"); logEl.textContent = ""; lines = []; };
$("copy").onclick = async () => {
  const shown = lines.filter(d => !d.classList.contains("hide"));
  const text = shown.map(d => d.textContent).join("\n"), m = $("msg");
  try { await navigator.clipboard.writeText(text); m.textContent = L("log.copied", shown.length); return; } catch (e) { /* try the old way */ }
  const t = document.createElement("textarea");
  t.value = text; document.body.append(t); t.select();
  let ok = false;
  try { ok = document.execCommand("copy"); } catch (e) { ok = false; }
  t.remove();
  m.textContent = ok ? L("log.copied", shown.length) : L("log.copy_fail");
};
// The program writes the (redacted) log to a file next to the settings and says where.
$("export").onclick = async () => {
  try { $("msg").textContent = L("log.exported", await invoke("export_log", { cats: cats() })); } catch (e) { $("msg").textContent = L("log.export_fail", e); }
};

// ---- settings. `cfg` is what is saved; `form` is what the page shows now.
// Six slots, each {mode: "auto"|"off"|"fixed", instance, key}; instance "" is this machine. `slotKey(w)` identifies a session.
let groups = [], cfg = null, form = null, ports = [], remoteNote = "", logPath = "", cfgPath = "";
const SLOTS = 6;
const slotKey = w => (w.instance || "") + "\u001f" + w.key;
const normSlot = s => s && s.mode === "fixed" ? { mode: "fixed", instance: s.instance || "", key: s.key || "" } : { mode: s && s.mode === "off" ? "off" : "auto" };
const normSlots = list => Array.from({ length: SLOTS }, (_, i) => normSlot(list && list[i]));
function say(t, bad) { const e = $("s-msg"); e.textContent = t; e.className = bad ? "err" : "good"; }
function dirty() {
  if (!cfg || !form) return false;
  return form.serial !== cfg.serial || JSON.stringify(form.slots) !== JSON.stringify(normSlots(cfg.slots)) || form.board_raw !== cfg.board_raw || form.log_file !== cfg.log_file || form.close_to_tray !== cfg.close_to_tray
    || form.include_remote !== cfg.include_remote || form.instance_prefix !== cfg.instance_prefix;
}
function touch() { $("dirty").hidden = !dirty(); const n = form.slots.filter(s => s.mode === "fixed").length; $("s-count").textContent = L("set.count", n, form.slots.filter(s => s.mode === "auto").length, form.slots.filter(s => s.mode === "off").length); if (dirty()) say(""); }
function resetForm() {
  form = { serial: cfg.serial, slots: normSlots(cfg.slots), board_raw: cfg.board_raw, log_file: cfg.log_file, close_to_tray: cfg.close_to_tray, include_remote: cfg.include_remote, instance_prefix: cfg.instance_prefix };
  drawPorts(); drawSessions(); drawBools(); touch();
}
function drawBools() {
  $("s-raw").checked = form.board_raw; $("s-file").checked = form.log_file; $("s-tray").checked = form.close_to_tray;
  $("s-remote").checked = form.include_remote; $("s-prefix").checked = form.instance_prefix; $("s-prefix").disabled = !form.include_remote;
}
function drawPorts() {
  const sel = $("s-serial"); sel.textContent = "";
  const add = (v, t) => { const o = document.createElement("option"); o.value = v; o.textContent = t; sel.append(o); };
  add("auto", L("set.serial_auto"));
  ports.forEach(p => add(p.name, p.name + "  " + p.desc));
  if (form.serial !== "auto" && !ports.some(p => p.name === form.serial)) add(form.serial, form.serial + "  " + L("set.not_plugged"));
  sel.value = form.serial;
}
// The sessions the gateway gave, grouped by instance, plus fixed sessions that are not in them (an unreported instance, a closed session).
function sessionGroups() {
  const gs = groups.map(g => ({ ...g, sessions: g.sessions.filter(s => !s.worker) }));
  form.slots.forEach(w => {
    if (w.mode !== "fixed" || !w.key) return;
    let g = gs.find(g => g.id === w.instance);
    if (!g) { g = { id: w.instance, name: w.instance, online: false, error: L("set.inst_missing"), sessions: [] }; gs.push(g); }
    if (!g.sessions.some(s => s.key === w.key)) g.sessions.push({ key: w.key, title: L("set.not_in_list", w.key.slice(0, 12)), running: false });
  });
  return gs;
}
// ---- slot cards and the session list. Ticking a session fixes it in the lowest-numbered slot that is automatic.
let sq = "", cur = 0, rows = [];
const slotOf = w => form.slots.findIndex(s => s.mode === "fixed" && slotKey(s) === slotKey(w));
function titleOf(w, gs) {
  const g = gs.find(g => g.id === w.instance), s = g && g.sessions.find(s => s.key === w.key);
  return s ? (s.title || s.key.slice(0, 12)) : w.key.slice(0, 12);
}
function drawSlotCards(gs) {
  const el = $("slotcards"); el.textContent = "";
  form.slots.forEach((sl, i) => {
    const b = document.createElement("button"); b.type = "button"; b.className = "scard m-" + sl.mode;
    const sw = document.createElement("span"); sw.className = "sw"; paint(sw, i);
    const nm = document.createElement("span"); nm.className = "fish"; nm.textContent = FISH(COLORS[i]);
    const st = document.createElement("span"); st.className = "scfg";
    st.textContent = sl.mode === "fixed" ? L("set.fixed_prefix", titleOf(sl, gs)) : L(MODE_KEY[sl.mode]);
    b.dataset.tip = L(sl.mode === "fixed" ? "tip.card_fixed" : (sl.mode === "auto" ? "tip.card_auto" : "tip.card_off"));
    b.append(sw, nm, st);
    b.onclick = () => { form.slots[i] = { mode: sl.mode === "auto" ? "off" : "auto" }; drawSessions(); touch(); };
    el.append(b);
  });
}
function hl(parent, text, idx) {
  const hit = new Set(idx || []);
  Array.from(text).forEach((c, k) => {
    if (!hit.has(k)) return parent.append(document.createTextNode(c));
    const m = document.createElement("mark"); m.textContent = c; parent.append(m);
  });
}
function toggleRow(r) {
  if (r.slot >= 0) form.slots[r.slot] = { mode: "auto" };
  else {
    const i = form.slots.findIndex(s => s.mode === "auto");
    if (i < 0) { say(L("set.no_free_slot"), true); return; }
    form.slots[i] = { mode: "fixed", instance: r.w.instance, key: r.w.key };
  }
  drawSessions(true); touch();
}
function drawSessions(focus) {
  const el = $("sess"), top = el.scrollTop;
  el.textContent = "";
  const gs = sessionGroups(), q = sq.trim();
  drawSlotCards(gs);
  const full = form.slots.every(s => s.mode !== "auto");
  const total = gs.reduce((n, g) => n + g.sessions.length, 0);
  let hidden = 0, shown = 0;
  rows = [];
  gs.forEach(g => {
    const gname = g.name || localName || "-", mi = q ? fuzzyMatch(q, gname) : null, items = [];
    g.sessions.forEach(s => {
      const w = { instance: g.id, key: s.key }, slot = slotOf(w), title = s.title || s.key.slice(0, 12), mt = q ? fuzzyMatch(q, title) : { score: 0, idx: [] };
      if (q && !mt && !mi) { if (slot < 0) { hidden++; return; } }
      items.push({ w, s, slot, title, mt, matched: !q || !!mt || !!mi, score: mt ? mt.score : (mi ? 500 : 5000) });
    });
    if (q) items.sort((a, b) => ((b.slot >= 0) - (a.slot >= 0)) || (a.score - b.score)); // ticked ones stay on top, then the best matches
    if (!items.length) return;
    const h = document.createElement("div"); h.className = "grp";
    const tag = document.createElement("span"); tag.className = "tag " + (g.online ? "up" : "down"); tag.textContent = g.online ? L("val.online") : L("val.offline");
    hl(h, gname, mi && mi.idx); h.append(tag);
    if (g.error) { const e = document.createElement("span"); e.className = "dim small"; e.textContent = "  " + g.error; h.append(e); }
    el.append(h);
    items.forEach(it => {
      const r = { w: it.w, slot: it.slot }, n = rows.length;
      rows.push(r); shown++;
      const l = document.createElement("label"); l.className = "srow2" + (n === cur ? " cur" : "") + (it.matched ? "" : " dim") + (it.slot < 0 && full ? " off" : "");
      l.setAttribute("role", "option"); l.setAttribute("aria-selected", it.slot >= 0 ? "true" : "false");
      const c = document.createElement("input"); c.type = "checkbox"; c.tabIndex = -1; c.checked = it.slot >= 0; c.disabled = it.slot < 0 && full;
      c.onchange = () => { cur = n; toggleRow(r); };
      const sw = document.createElement("span"); sw.className = "sw" + (it.slot >= 0 ? "" : " none"); if (it.slot >= 0) paint(sw, it.slot);
      const t = document.createElement("span"); t.className = "stitle"; hl(t, it.title, it.mt && it.mt.idx);
      l.append(c, sw, t);
      if (it.s.running) { const g2 = document.createElement("span"); g2.className = "tag run"; g2.textContent = L("state.running"); l.append(g2); }
      el.append(l);
    });
  });
  const nfix = form.slots.filter(s => s.mode === "fixed").length;
  $("sq-note").textContent = q ? L("set.note_filter", shown, total, nfix) + (hidden ? L("set.note_hidden", hidden) : "") : L("set.note_all", total, nfix);
  if (remoteNote) { const n = document.createElement("div"); n.className = "dim small"; n.textContent = L("set.remote_unreadable", remoteNote); el.append(n); }
  else if (form.include_remote && gs.length === 1 && gs[0].id === "") { const n = document.createElement("div"); n.className = "dim small"; n.textContent = L("set.no_remote"); el.append(n); }
  if (!shown) { const n = document.createElement("div"); n.className = "dim"; n.textContent = q ? L("set.no_match") : L("set.no_sessions"); el.append(n); }
  el.scrollTop = top;
  if (focus) el.focus({ preventScroll: true });
}
function moveCursor(d) {
  if (!rows.length) return;
  cur = Math.max(0, Math.min(rows.length - 1, cur + d));
  const els = $("sess").querySelectorAll(".srow2");
  els.forEach((e, k) => e.classList.toggle("cur", k === cur));
  if (els[cur]) els[cur].scrollIntoView({ block: "nearest" });
}
$("sess").addEventListener("keydown", e => {
  if (e.key === "ArrowDown") { e.preventDefault(); moveCursor(1); }
  else if (e.key === "ArrowUp") { e.preventDefault(); moveCursor(-1); }
  else if (e.key === " " || e.key === "Enter") { e.preventDefault(); if (rows[cur] && !(rows[cur].slot < 0 && form.slots.every(s => s.mode !== "auto"))) toggleRow(rows[cur]); }
});
function setQuery(v) { sq = v; $("sq").value = v; cur = 0; if (form) drawSessions(); }
$("sq").addEventListener("input", e => setQuery(e.target.value));
$("sq").addEventListener("keydown", e => {
  if (e.key === "Escape") { e.preventDefault(); setQuery(""); }
  else if (e.key === "ArrowDown") { e.preventDefault(); $("sess").focus(); }
});
$("sq-x").onclick = () => { setQuery(""); $("sq").focus(); };
// The saved settings, the text table and the paths. Theme and language come from here too.
async function loadSettings() {
  const j = await invoke("get_settings");
  I18N = j.i18n; ports = j.ports; logPath = j.log_path; cfgPath = j.config_path;
  const keep = form && dirty() ? form : null;
  cfg = j.config;
  theme = cfg.theme; lang = cfg.lang;
  applyTheme(); applyStatic();
  if (keep) { form = keep; drawPorts(); touch(); } else resetForm();
  $("s-path").textContent = L("set.logpath", logPath);
  $("s-cfg").textContent = L("set.cfgpath", cfgPath);
}
async function loadSessions() {
  try { const j = await invoke("get_sessions", { remote: form ? form.include_remote : null }); groups = j.groups; remoteNote = j.remote_note || ""; localName = j.local_name || localName; } catch (e) { say(L("err.read_sessions", e), true); return; }
  if (form) drawSessions();
}
$("s-ports").onclick = loadSettings;
$("s-sess").onclick = loadSessions;
$("s-serial").onchange = e => { form.serial = e.target.value; touch(); };
for (const [el, k] of [["s-raw", "board_raw"], ["s-file", "log_file"], ["s-tray", "close_to_tray"], ["s-prefix", "instance_prefix"]]) $(el).onchange = e => { form[k] = e.target.checked; touch(); };
// Switching remote instances on or off changes which sessions can be offered: read the list again (off: this machine only).
$("s-remote").onchange = async e => { form.include_remote = e.target.checked; drawBools(); touch(); await loadSessions(); };
async function save() {
  const config = { serial: form.serial, slots: form.slots, include_remote: form.include_remote, instance_prefix: form.instance_prefix, board_raw: form.board_raw, log_file: form.log_file, close_to_tray: form.close_to_tray };
  const seen = new Set();
  for (let i = 0; i < SLOTS; i++) {
    const s = form.slots[i];
    if (s.mode !== "fixed") continue;
    if (!s.key) { say(L("set.fixed_without_session", FISH(COLORS[i])), true); return false; }
    if (seen.has(slotKey(s))) { say(L("set.dup_session"), true); return false; }
    seen.add(slotKey(s));
  }
  try { const j = await invoke("save_settings", { config }); cfg = { ...config, theme, lang }; touch(); say(L(j.restarted ? "msg.saved_restart" : "msg.saved")); return true; }
  catch (e) { say(String(e) || L("msg.save_fail"), true); return false; }
}
$("s-save").onclick = save;

// The first time the window is closed the program asks once whether to shrink to the tray.
window.__TAURI__.event.listen("close-hint", () => $("modal").classList.add("open"));
$("h-cancel").onclick = () => $("modal").classList.remove("open");
for (const [id, choice] of [["h-tray", "tray"], ["h-exit", "exit"]]) {
  $(id).onclick = async () => { $("modal").classList.remove("open"); await invoke("answer_close_hint", { choice }); };
}
(async () => {
  try { await loadSettings(); } catch (e) { /* the program is shutting down */ }
  const saved = store.get("aq-tab");
  showTab(["status", "themes", "wifi", "log", "settings"].includes(saved) ? saved : "status");
  poll();
})();
