"use strict";
// Fuzzy filter of the session list: case-insensitive subsequence match (the typed characters appear in order, so "sync"
// matches "优化sync-mw" and also "s-y-n-c"). A contiguous substring ranks before a scattered match.
// Returns null (no match) or { score, idx } where idx are the matched character positions in `text` (for highlighting).
// Lower score = better. Plain JS, no dependencies; `node companion/frontend/fuzzy.test.js` runs its tests.
function fuzzyMatch(query, text) {
  const q = Array.from(String(query || "").toLowerCase().replace(/\s+/g, ""));
  const t = Array.from(String(text || "").toLowerCase());
  if (!q.length) return { score: 0, idx: [] };
  // 1. a contiguous substring (the first occurrence)
  for (let s = 0; s + q.length <= t.length; s++) {
    let ok = true;
    for (let k = 0; k < q.length; k++) if (t[s + k] !== q[k]) { ok = false; break; }
    if (ok) return { score: s, idx: q.map((_, k) => s + k) };
  }
  // 2. a subsequence (greedy, leftmost); worse than any substring, fewer gaps first
  const idx = [];
  let from = 0;
  for (const c of q) {
    const p = t.indexOf(c, from);
    if (p < 0) return null;
    idx.push(p);
    from = p + 1;
  }
  return { score: 1000 + (idx[idx.length - 1] - idx[0]), idx };
}

if (typeof module !== "undefined" && module.exports) module.exports = { fuzzyMatch };
