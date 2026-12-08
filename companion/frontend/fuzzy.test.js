"use strict";
// node companion/frontend/fuzzy.test.js
const assert = require("assert");
const { fuzzyMatch } = require("./fuzzy.js");

assert.deepStrictEqual(fuzzyMatch("", "anything"), { score: 0, idx: [] });
// subsequence, case-insensitive, Chinese mixed with ASCII
assert.deepStrictEqual(fuzzyMatch("sync", "优化sync-mw").idx, [2, 3, 4, 5]);
assert.deepStrictEqual(fuzzyMatch("SYNC", "优化sync-mw").idx, [2, 3, 4, 5]);
assert.ok(fuzzyMatch("snc", "优化sync-mw"));
assert.deepStrictEqual(fuzzyMatch("snc", "优化sync-mw").idx, [2, 4, 5]);
assert.strictEqual(fuzzyMatch("cns", "优化sync-mw"), null); // order matters
assert.strictEqual(fuzzyMatch("xyz", "优化sync-mw"), null);
// a contiguous substring ranks before a scattered match, an earlier one before a later one
assert.ok(fuzzyMatch("ab", "xxab").score < fuzzyMatch("ab", "a-b").score);
assert.ok(fuzzyMatch("ab", "abxx").score < fuzzyMatch("ab", "xxab").score);
// spaces in the query are ignored, Chinese characters match
assert.deepStrictEqual(fuzzyMatch("登录 重构", "重构登录模块"), fuzzyMatch("登录重构", "重构登录模块")); // both null: order matters
assert.deepStrictEqual(fuzzyMatch("重构 模块", "重构登录模块").idx, [0, 1, 4, 5]);
// characters outside the BMP count as one
assert.deepStrictEqual(fuzzyMatch("b", "😀b").idx, [1]);
console.log("fuzzy tests passed");
