#!/usr/bin/env node
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '..');
const SPEC_PATH = path.join(ROOT, 'spec', 'pinyin-schemes.json');
const CPP_HPP_OUT = path.join(ROOT, 'src', 'core', 'pinyin_tables.hpp');
const CPP_CPP_OUT = path.join(ROOT, 'src', 'core', 'pinyin_tables.cpp');
const JS_OUT = path.join(ROOT, 'web', 'src', 'core', 'pinyin_tables.js');

const MAX_JS_BYTES = 10000;
const SCHEME_ORDER = ['xiaohe', 'ziranma', 'microsoft', 'sogou', 'abc'];
const FORBIDDEN_SYLLABLES = new Set(['n', 'ng', 'm', 'hm', 'hng']);
const REQUIRED_SYLLABLES = ['er', 'yo', 'lo'];

// 25 mandatory boundary syllables across all 5 frozen Shuangpin schemes.
const BOUNDARY_EXPECTED = {
  a:    { xiaohe: 'aa', ziranma: 'aa', microsoft: 'oa', sogou: 'oa', abc: 'oa' },
  o:    { xiaohe: 'oo', ziranma: 'oo', microsoft: 'oo', sogou: 'oo', abc: 'oo' },
  e:    { xiaohe: 'ee', ziranma: 'ee', microsoft: 'oe', sogou: 'oe', abc: 'oe' },
  ai:   { xiaohe: 'ai', ziranma: 'ai', microsoft: 'ol', sogou: 'ol', abc: 'ol' },
  an:   { xiaohe: 'an', ziranma: 'an', microsoft: 'oj', sogou: 'oj', abc: 'oj' },
  ang:  { xiaohe: 'ah', ziranma: 'ah', microsoft: 'oh', sogou: 'oh', abc: 'oh' },
  ao:   { xiaohe: 'ao', ziranma: 'ao', microsoft: 'ok', sogou: 'ok', abc: 'ok' },
  ei:   { xiaohe: 'ei', ziranma: 'ei', microsoft: 'oz', sogou: 'oz', abc: 'oq' },
  en:   { xiaohe: 'en', ziranma: 'en', microsoft: 'of', sogou: 'of', abc: 'of' },
  eng:  { xiaohe: 'eg', ziranma: 'eg', microsoft: 'og', sogou: 'og', abc: 'og' },
  er:   { xiaohe: 'er', ziranma: 'er', microsoft: 'or', sogou: 'or', abc: 'or' },
  ou:   { xiaohe: 'ou', ziranma: 'ou', microsoft: 'ob', sogou: 'ob', abc: 'ob' },
  lv:   { xiaohe: 'lv', ziranma: 'lv', microsoft: 'ly', sogou: 'ly', abc: 'lv' },
  nv:   { xiaohe: 'nv', ziranma: 'nv', microsoft: 'ny', sogou: 'ny', abc: 'nv' },
  lve:  { xiaohe: 'lt', ziranma: 'lt', microsoft: 'lv', sogou: 'lt', abc: 'lm' },
  nve:  { xiaohe: 'nt', ziranma: 'nt', microsoft: 'nv', sogou: 'nt', abc: 'nm' },
  ju:   { xiaohe: 'ju', ziranma: 'ju', microsoft: 'ju', sogou: 'ju', abc: 'ju' },
  jue:  { xiaohe: 'jt', ziranma: 'jt', microsoft: 'jt', sogou: 'jt', abc: 'jm' },
  juan: { xiaohe: 'jr', ziranma: 'jr', microsoft: 'jr', sogou: 'jr', abc: 'jp' },
  jun:  { xiaohe: 'jy', ziranma: 'jp', microsoft: 'jp', sogou: 'jp', abc: 'jn' },
  zhi:  { xiaohe: 'vi', ziranma: 'vi', microsoft: 'vi', sogou: 'vi', abc: 'ai' },
  chi:  { xiaohe: 'ii', ziranma: 'ii', microsoft: 'ii', sogou: 'ii', abc: 'ei' },
  shi:  { xiaohe: 'ui', ziranma: 'ui', microsoft: 'ui', sogou: 'ui', abc: 'vi' },
  ling: { xiaohe: 'lk', ziranma: 'ly', microsoft: 'l;', sogou: 'l;', abc: 'ly' },
  kuai: { xiaohe: 'kk', ziranma: 'ky', microsoft: 'ky', sogou: 'ky', abc: 'kc' },
};

function splitSyllable(syl, initialIdMap, finalIdMap, zeroInitialId) {
  let initial = '';
  if (syl.startsWith('zh') || syl.startsWith('ch') || syl.startsWith('sh')) {
    initial = syl.slice(0, 2);
  } else if (syl.length > 0 && initialIdMap.has(syl[0])) {
    initial = syl[0];
  }
  const finalStr = syl.slice(initial.length);
  const initialId = initial === '' ? zeroInitialId : initialIdMap.get(initial);
  const finalId = finalIdMap.get(finalStr);
  if (initialId === undefined || finalId === undefined) {
    throw new Error(`Cannot decompose syllable "${syl}" -> initial="${initial}", final="${finalStr}"`);
  }
  return { syllable: syl, initial, final: finalStr, initialId, finalId };
}

function compileSpec(spec) {
  if (spec.initials_23.length !== 23) throw new Error('Expected 23 initials');
  if (spec.zero_initial_id !== 23) throw new Error('Expected zero_initial_id === 23');
  if (spec.finals_34.length !== 34) throw new Error('Expected 34 finals');

  const initialIdMap = new Map(spec.initials_23.map((s, i) => [s, i]));
  const finalIdMap = new Map(spec.finals_34.map((s, i) => [s, i]));

  const syls = spec.syllables;
  for (let i = 0; i < syls.length; i++) {
    const s = syls[i];
    if (!/^[a-z]+$/.test(s)) throw new Error(`Invalid syllable "${s}"`);
    if (FORBIDDEN_SYLLABLES.has(s)) throw new Error(`Forbidden syllable present: "${s}"`);
    if (i > 0 && !(syls[i - 1] < s)) {
      throw new Error(`Syllables not strictly sorted ascending: "${syls[i - 1]}" >= "${s}"`);
    }
  }
  for (const req of REQUIRED_SYLLABLES) {
    if (!syls.includes(req)) throw new Error(`Required syllable missing: "${req}"`);
  }

  const parsedSyllables = syls.map((s) =>
    splitSyllable(s, initialIdMap, finalIdMap, spec.zero_initial_id)
  );
  const syllableIndex = new Map(parsedSyllables.map((e, i) => [e.syllable, i]));

  const compiledSchemes = {};
  for (const schemeId of SCHEME_ORDER) {
    const sc = spec.schemes[schemeId];
    if (!sc) throw new Error(`Missing scheme: ${schemeId}`);

    const initialKey = new Array(23).fill('\0');
    const keyToInitials = new Map();
    for (let i = 0; i < 23; i++) {
      const ini = spec.initials_23[i];
      const k = sc.initials[ini] ?? ini;
      if (typeof k !== 'string' || k.length !== 1) {
        throw new Error(`Invalid initial key for ${schemeId}.${ini}: ${k}`);
      }
      initialKey[i] = k;
      if (!keyToInitials.has(k)) keyToInitials.set(k, []);
      keyToInitials.get(k).push(i);
    }

    const finalKey = new Array(34).fill('\0');
    const keyToFinals = new Map();
    for (let i = 0; i < 34; i++) {
      const fin = spec.finals_34[i];
      const k = sc.finals[fin] ?? '\0';
      if (k !== '\0' && (typeof k !== 'string' || k.length !== 1)) {
        throw new Error(`Invalid final key for ${schemeId}.${fin}: ${k}`);
      }
      finalKey[i] = k;
      if (k !== '\0') {
        if (!keyToFinals.has(k)) keyToFinals.set(k, []);
        keyToFinals.get(k).push(i);
      }
    }

    const encodings = parsedSyllables.map((entry) => {
      let key0;
      let key1;
      let role0;
      let role1;
      if (entry.initialId === spec.zero_initial_id) {
        const z = sc.zeroInitial[entry.syllable];
        if (typeof z !== 'string' || z.length !== 2) {
          throw new Error(`Missing/invalid zeroInitial for ${schemeId}.${entry.syllable}`);
        }
        key0 = z[0];
        key1 = z[1];
        role0 = 2; // ZeroLead
        role1 = 3; // ZeroFinal
      } else {
        key0 = initialKey[entry.initialId];
        key1 = finalKey[entry.finalId];
        if (!key0 || key0 === '\0' || !key1 || key1 === '\0') {
          throw new Error(`Missing key for ${schemeId}.${entry.syllable} (${entry.initial}+${entry.final})`);
        }
        role0 = 0; // Initial
        role1 = 1; // Final
      }
      const alts = (sc.alternates && sc.alternates[entry.syllable]) ? sc.alternates[entry.syllable] : [];
      for (const a of alts) {
        if (typeof a !== 'string' || a.length !== 2) {
          throw new Error(`Invalid alternate "${a}" for ${schemeId}.${entry.syllable}`);
        }
      }
      if (alts.length > 2) {
        throw new Error(`Too many alternates for ${schemeId}.${entry.syllable}`);
      }
      return { key0, key1, role0, role1, alternates: alts };
    });

    compiledSchemes[schemeId] = {
      usesSemicolon: Boolean(sc.usesSemicolon),
      initialKey,
      finalKey,
      keyToInitials,
      keyToFinals,
      encodings,
    };
  }

  // Mandatory 25-boundary-syllable self-check across all 5 schemes.
  const boundaryEntries = Object.entries(BOUNDARY_EXPECTED);
  if (boundaryEntries.length !== 25) throw new Error('Expected 25 boundary syllables');
  for (const [syl, expectedByScheme] of boundaryEntries) {
    const idx = syllableIndex.get(syl);
    if (idx === undefined) throw new Error(`Boundary syllable missing from table: "${syl}"`);
    const entry = parsedSyllables[idx];
    for (const schemeId of SCHEME_ORDER) {
      const enc = compiledSchemes[schemeId].encodings[idx];
      const got = enc.key0 + enc.key1;
      const exp = expectedByScheme[schemeId];
      if (got !== exp) {
        throw new Error(`Boundary check failed for ${schemeId}.${syl}: got "${got}", expected "${exp}"`);
      }
      if (entry.initialId === spec.zero_initial_id) {
        if (enc.role0 !== 2 || enc.role1 !== 3) {
          throw new Error(`Boundary role mismatch for zero-initial ${schemeId}.${syl}`);
        }
      } else {
        if (enc.role0 !== 0 || enc.role1 !== 1) {
          throw new Error(`Boundary role mismatch for ${schemeId}.${syl}`);
        }
      }
    }
  }

  // Deterministic content hash over all compiled encodings & mappings.
  const hashPayload = {
    initials_23: spec.initials_23,
    finals_34: spec.finals_34,
    syllables: parsedSyllables.map((e) => [e.syllable, e.initialId, e.finalId]),
    schemes: SCHEME_ORDER.map((id) => ({
      id,
      usesSemicolon: compiledSchemes[id].usesSemicolon,
      initialKey: compiledSchemes[id].initialKey,
      finalKey: compiledSchemes[id].finalKey,
      encodings: compiledSchemes[id].encodings.map((e) => [e.key0, e.key1, e.role0, e.role1, e.alternates]),
    })),
  };
  const hash = crypto.createHash('sha256').update(JSON.stringify(hashPayload)).digest('hex').slice(0, 16);

  return { parsedSyllables, compiledSchemes, hash };
}

function charLiteral(ch) {
  if (ch === '\0') return "'\\0'";
  if (ch === '\\' || ch === '\'') return `'\\${ch}'`;
  return `'${ch}'`;
}

function generateCppHpp(spec, compiled) {
  return `#pragma once
// AUTO-GENERATED from spec/pinyin-schemes.json via scripts/generate-pinyin-tables.mjs — DO NOT EDIT DIRECTLY

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "canonical_v3.hpp"

namespace weakkey::v3 {

enum class KeyRole : std::uint8_t {
  Initial = 0,
  Final = 1,
  ZeroLead = 2,
  ZeroFinal = 3
};

inline constexpr std::size_t kInitialCount = ${spec.initials_23.length};
inline constexpr std::uint8_t kZeroInitialId = ${spec.zero_initial_id};
inline constexpr std::size_t kFinalCount = ${spec.finals_34.length};
inline constexpr std::size_t kQuanpinDimCount = kInitialCount + 1 + kFinalCount;
inline constexpr std::size_t kSyllableCount = ${compiled.parsedSyllables.length};
inline constexpr std::size_t kShuangpinSchemeCount = ${SCHEME_ORDER.length};
inline constexpr std::string_view kPinyinTablesHash = "${compiled.hash}";

struct SyllableEntry {
  std::string_view syllable;
  std::uint8_t initialId;
  std::uint8_t finalId;
};

struct ShuangpinEncoding {
  char key0;
  char key1;
  KeyRole role0;
  KeyRole role1;
  std::uint8_t altCount;
  std::array<std::array<char, 2>, 2> alternates;
};

extern const std::array<std::string_view, kInitialCount> kInitials23;
extern const std::array<std::string_view, kFinalCount> kFinals34;
extern const std::array<SyllableEntry, kSyllableCount> kSyllables;
extern const std::array<std::array<ShuangpinEncoding, kSyllableCount>, kShuangpinSchemeCount> kShuangpinEncodings;

std::optional<std::size_t> shuangpinSchemeIndex(SchemeId scheme) noexcept;
std::optional<std::uint16_t> lookupSyllableId(std::string_view syllable) noexcept;
const SyllableEntry* lookupSyllable(std::string_view syllable) noexcept;
const ShuangpinEncoding* encodeShuangpin(SchemeId scheme, std::string_view syllable) noexcept;
const ShuangpinEncoding* encodeShuangpinById(SchemeId scheme, std::uint16_t syllableId) noexcept;

bool schemeUsesSemicolon(SchemeId scheme) noexcept;
char schemeInitialKey(SchemeId scheme, std::uint8_t initialId) noexcept;
char schemeInitialKey(SchemeId scheme, std::string_view initial) noexcept;
char schemeFinalKey(SchemeId scheme, std::uint8_t finalId) noexcept;
char schemeFinalKey(SchemeId scheme, std::string_view finalStr) noexcept;
std::span<const std::uint8_t> keyToFinals(SchemeId scheme, char key) noexcept;
std::span<const std::uint8_t> keyToInitials(SchemeId scheme, char key) noexcept;

}  // namespace weakkey::v3
`;
}

function generateCppCpp(spec, compiled) {
  const lines = [];
  lines.push('// AUTO-GENERATED from spec/pinyin-schemes.json via scripts/generate-pinyin-tables.mjs — DO NOT EDIT DIRECTLY');
  lines.push('#include "pinyin_tables.hpp"');
  lines.push('');
  lines.push('#include <algorithm>');
  lines.push('');
  lines.push('namespace weakkey::v3 {');
  lines.push('');
  lines.push(`const std::array<std::string_view, kInitialCount> kInitials23 = {`);
  lines.push(`  ${spec.initials_23.map((s) => `"${s}"`).join(', ')}`);
  lines.push('};');
  lines.push('');
  lines.push(`const std::array<std::string_view, kFinalCount> kFinals34 = {`);
  lines.push(`  ${spec.finals_34.map((s) => `"${s}"`).join(', ')}`);
  lines.push('};');
  lines.push('');
  lines.push(`const std::array<SyllableEntry, kSyllableCount> kSyllables = {{`);
  for (let i = 0; i < compiled.parsedSyllables.length; i++) {
    const e = compiled.parsedSyllables[i];
    const comma = i + 1 < compiled.parsedSyllables.length ? ',' : '';
    lines.push(`  {"${e.syllable}", ${e.initialId}, ${e.finalId}}${comma}`);
  }
  lines.push('}};');
  lines.push('');

  lines.push(`const std::array<std::array<ShuangpinEncoding, kSyllableCount>, kShuangpinSchemeCount> kShuangpinEncodings = {{`);
  for (let sIdx = 0; sIdx < SCHEME_ORDER.length; sIdx++) {
    const schemeId = SCHEME_ORDER[sIdx];
    const sc = compiled.compiledSchemes[schemeId];
    lines.push(`  // [${sIdx}] ${schemeId}`);
    lines.push('  {{');
    for (let i = 0; i < sc.encodings.length; i++) {
      const e = sc.encodings[i];
      const a0 = e.alternates[0] ? `{${charLiteral(e.alternates[0][0])}, ${charLiteral(e.alternates[0][1])}}` : `{'\\0', '\\0'}`;
      const a1 = e.alternates[1] ? `{${charLiteral(e.alternates[1][0])}, ${charLiteral(e.alternates[1][1])}}` : `{'\\0', '\\0'}`;
      const comma = i + 1 < sc.encodings.length ? ',' : '';
      lines.push(
        `    {${charLiteral(e.key0)}, ${charLiteral(e.key1)}, static_cast<KeyRole>(${e.role0}), static_cast<KeyRole>(${e.role1}), ${e.alternates.length}, {{${a0}, ${a1}}}}${comma}`
      );
    }
    const sComma = sIdx + 1 < SCHEME_ORDER.length ? ',' : '';
    lines.push(`  }}${sComma}`);
  }
  lines.push('}};');
  lines.push('');

  lines.push('namespace {');
  lines.push('');
  lines.push(`constexpr std::array<bool, kShuangpinSchemeCount> kSchemeUsesSemicolon = {${SCHEME_ORDER.map((id) => compiled.compiledSchemes[id].usesSemicolon ? 'true' : 'false').join(', ')}};`);
  lines.push('');
  lines.push(`constexpr std::array<std::array<char, kInitialCount>, kShuangpinSchemeCount> kSchemeInitialKeys = {{`);
  for (let sIdx = 0; sIdx < SCHEME_ORDER.length; sIdx++) {
    const arr = compiled.compiledSchemes[SCHEME_ORDER[sIdx]].initialKey;
    const comma = sIdx + 1 < SCHEME_ORDER.length ? ',' : '';
    lines.push(`  {{${arr.map(charLiteral).join(', ')}}}${comma}`);
  }
  lines.push('}};');
  lines.push('');
  lines.push(`constexpr std::array<std::array<char, kFinalCount>, kShuangpinSchemeCount> kSchemeFinalKeys = {{`);
  for (let sIdx = 0; sIdx < SCHEME_ORDER.length; sIdx++) {
    const arr = compiled.compiledSchemes[SCHEME_ORDER[sIdx]].finalKey;
    const comma = sIdx + 1 < SCHEME_ORDER.length ? ',' : '';
    lines.push(`  {{${arr.map(charLiteral).join(', ')}}}${comma}`);
  }
  lines.push('}};');
  lines.push('');

  // Key -> Finals / Initials lookup indexed by key slot: 'a'..'z' => 0..25, ';' => 26.
  lines.push('constexpr int keyToSlot(char key) noexcept {');
  lines.push("  if (key >= 'a' && key <= 'z') return static_cast<int>(key - 'a');");
  lines.push("  if (key == ';') return 26;");
  lines.push('  return -1;');
  lines.push('}');
  lines.push('');
  lines.push('struct KeyList4 {');
  lines.push('  std::uint8_t count;');
  lines.push('  std::array<std::uint8_t, 4> ids;');
  lines.push('};');
  lines.push('');
  lines.push('struct KeyList2 {');
  lines.push('  std::uint8_t count;');
  lines.push('  std::array<std::uint8_t, 2> ids;');
  lines.push('};');
  lines.push('');

  const allKeys = [...'abcdefghijklmnopqrstuvwxyz', ';'];
  lines.push(`constexpr std::array<std::array<KeyList4, 27>, kShuangpinSchemeCount> kKeyToFinals = {{`);
  for (let sIdx = 0; sIdx < SCHEME_ORDER.length; sIdx++) {
    const m = compiled.compiledSchemes[SCHEME_ORDER[sIdx]].keyToFinals;
    const entries = allKeys.map((k) => {
      const list = m.get(k) || [];
      if (list.length > 4) throw new Error(`keyToFinals overflow on ${SCHEME_ORDER[sIdx]}:${k}`);
      const padded = [list[0] ?? 0, list[1] ?? 0, list[2] ?? 0, list[3] ?? 0];
      return `{${list.length}, {{${padded.join(', ')}}}}`;
    });
    const comma = sIdx + 1 < SCHEME_ORDER.length ? ',' : '';
    lines.push(`  {{${entries.join(', ')}}}${comma}`);
  }
  lines.push('}};');
  lines.push('');

  lines.push(`constexpr std::array<std::array<KeyList2, 27>, kShuangpinSchemeCount> kKeyToInitials = {{`);
  for (let sIdx = 0; sIdx < SCHEME_ORDER.length; sIdx++) {
    const m = compiled.compiledSchemes[SCHEME_ORDER[sIdx]].keyToInitials;
    const entries = allKeys.map((k) => {
      const list = m.get(k) || [];
      if (list.length > 2) throw new Error(`keyToInitials overflow on ${SCHEME_ORDER[sIdx]}:${k}`);
      const padded = [list[0] ?? 0, list[1] ?? 0];
      return `{${list.length}, {{${padded.join(', ')}}}}`;
    });
    const comma = sIdx + 1 < SCHEME_ORDER.length ? ',' : '';
    lines.push(`  {{${entries.join(', ')}}}${comma}`);
  }
  lines.push('}};');
  lines.push('');
  lines.push('}  // namespace');
  lines.push('');

  lines.push('std::optional<std::size_t> shuangpinSchemeIndex(SchemeId scheme) noexcept {');
  lines.push('  switch (scheme) {');
  lines.push('    case SchemeId::Xiaohe: return 0;');
  lines.push('    case SchemeId::Ziranma: return 1;');
  lines.push('    case SchemeId::Microsoft: return 2;');
  lines.push('    case SchemeId::Sogou: return 3;');
  lines.push('    case SchemeId::Abc: return 4;');
  lines.push('    default: return std::nullopt;');
  lines.push('  }');
  lines.push('}');
  lines.push('');

  lines.push('std::optional<std::uint16_t> lookupSyllableId(std::string_view syllable) noexcept {');
  lines.push('  const auto it = std::lower_bound(');
  lines.push('      kSyllables.begin(), kSyllables.end(), syllable,');
  lines.push('      [](const SyllableEntry& e, std::string_view key) { return e.syllable < key; });');
  lines.push('  if (it == kSyllables.end() || it->syllable != syllable) return std::nullopt;');
  lines.push('  return static_cast<std::uint16_t>(it - kSyllables.begin());');
  lines.push('}');
  lines.push('');

  lines.push('const SyllableEntry* lookupSyllable(std::string_view syllable) noexcept {');
  lines.push('  const auto id = lookupSyllableId(syllable);');
  lines.push('  if (!id.has_value()) return nullptr;');
  lines.push('  return &kSyllables[*id];');
  lines.push('}');
  lines.push('');

  lines.push('const ShuangpinEncoding* encodeShuangpinById(SchemeId scheme, std::uint16_t syllableId) noexcept {');
  lines.push('  const auto sIdx = shuangpinSchemeIndex(scheme);');
  lines.push('  if (!sIdx.has_value() || syllableId >= kSyllableCount) return nullptr;');
  lines.push('  return &kShuangpinEncodings[*sIdx][syllableId];');
  lines.push('}');
  lines.push('');

  lines.push('const ShuangpinEncoding* encodeShuangpin(SchemeId scheme, std::string_view syllable) noexcept {');
  lines.push('  const auto id = lookupSyllableId(syllable);');
  lines.push('  if (!id.has_value()) return nullptr;');
  lines.push('  return encodeShuangpinById(scheme, *id);');
  lines.push('}');
  lines.push('');

  lines.push('bool schemeUsesSemicolon(SchemeId scheme) noexcept {');
  lines.push('  const auto sIdx = shuangpinSchemeIndex(scheme);');
  lines.push('  return sIdx.has_value() ? kSchemeUsesSemicolon[*sIdx] : false;');
  lines.push('}');
  lines.push('');

  lines.push('char schemeInitialKey(SchemeId scheme, std::uint8_t initialId) noexcept {');
  lines.push('  const auto sIdx = shuangpinSchemeIndex(scheme);');
  lines.push('  if (!sIdx.has_value() || initialId >= kInitialCount) return \'\\0\';');
  lines.push('  return kSchemeInitialKeys[*sIdx][initialId];');
  lines.push('}');
  lines.push('');

  lines.push('char schemeInitialKey(SchemeId scheme, std::string_view initial) noexcept {');
  lines.push('  for (std::uint8_t i = 0; i < kInitialCount; ++i) {');
  lines.push('    if (kInitials23[i] == initial) return schemeInitialKey(scheme, i);');
  lines.push('  }');
  lines.push('  return \'\\0\';');
  lines.push('}');
  lines.push('');

  lines.push('char schemeFinalKey(SchemeId scheme, std::uint8_t finalId) noexcept {');
  lines.push('  const auto sIdx = shuangpinSchemeIndex(scheme);');
  lines.push('  if (!sIdx.has_value() || finalId >= kFinalCount) return \'\\0\';');
  lines.push('  return kSchemeFinalKeys[*sIdx][finalId];');
  lines.push('}');
  lines.push('');

  lines.push('char schemeFinalKey(SchemeId scheme, std::string_view finalStr) noexcept {');
  lines.push('  for (std::uint8_t i = 0; i < kFinalCount; ++i) {');
  lines.push('    if (kFinals34[i] == finalStr) return schemeFinalKey(scheme, i);');
  lines.push('  }');
  lines.push('  return \'\\0\';');
  lines.push('}');
  lines.push('');

  lines.push('std::span<const std::uint8_t> keyToFinals(SchemeId scheme, char key) noexcept {');
  lines.push('  const auto sIdx = shuangpinSchemeIndex(scheme);');
  lines.push('  const int slot = keyToSlot(key);');
  lines.push('  if (!sIdx.has_value() || slot < 0) return {};');
  lines.push('  const auto& entry = kKeyToFinals[*sIdx][static_cast<std::size_t>(slot)];');
  lines.push('  return std::span<const std::uint8_t>(entry.ids.data(), entry.count);');
  lines.push('}');
  lines.push('');

  lines.push('std::span<const std::uint8_t> keyToInitials(SchemeId scheme, char key) noexcept {');
  lines.push('  const auto sIdx = shuangpinSchemeIndex(scheme);');
  lines.push('  const int slot = keyToSlot(key);');
  lines.push('  if (!sIdx.has_value() || slot < 0) return {};');
  lines.push('  const auto& entry = kKeyToInitials[*sIdx][static_cast<std::size_t>(slot)];');
  lines.push('  return std::span<const std::uint8_t>(entry.ids.data(), entry.count);');
  lines.push('}');
  lines.push('');
  lines.push('}  // namespace weakkey::v3');
  lines.push('');
  return lines.join('\n');
}

function generateJs(spec, compiled) {
  // Compact rule representation expanded at module init into O(1) Maps, strictly <= 10,000 B.
  const compactSchemes = {};
  for (const id of SCHEME_ORDER) {
    const sc = spec.schemes[id];
    compactSchemes[id] = {
      sc: sc.usesSemicolon ? 1 : 0,
      i: sc.initials,
      f: sc.finals,
      z: sc.zeroInitial,
      a: sc.alternates || {},
    };
  }

  return `// AUTO-GENERATED from spec/pinyin-schemes.json via scripts/generate-pinyin-tables.mjs — DO NOT EDIT DIRECTLY
export const PINYIN_TABLES_HASH = ${JSON.stringify(compiled.hash)};
export const KEY_ROLE = Object.freeze({ INITIAL: 0, FINAL: 1, ZERO_LEAD: 2, ZERO_FINAL: 3 });
export const ZERO_INITIAL_ID = ${spec.zero_initial_id};
export const INITIALS_23 = Object.freeze(${JSON.stringify(spec.initials_23.join(' '))}.split(' '));
export const FINALS_34 = Object.freeze(${JSON.stringify(spec.finals_34.join(' '))}.split(' '));
export const SYLLABLES = Object.freeze(${JSON.stringify(spec.syllables.join(' '))}.split(' '));
export const SHUANGPIN_SCHEMES = Object.freeze(${JSON.stringify(SCHEME_ORDER)});

const _INI_ID = new Map(INITIALS_23.map((s, i) => [s, i]));
const _FIN_ID = new Map(FINALS_34.map((s, i) => [s, i]));
const _SYL_INFO = new Map();
const _SYL_LIST = [];

for (let id = 0; id < SYLLABLES.length; id++) {
  const s = SYLLABLES[id];
  let ini = '';
  if (s.startsWith('zh') || s.startsWith('ch') || s.startsWith('sh')) ini = s.slice(0, 2);
  else if (_INI_ID.has(s[0])) ini = s[0];
  const fin = s.slice(ini.length);
  const info = Object.freeze({
    id,
    syllable: s,
    initial: ini,
    final: fin,
    initialId: ini === '' ? ZERO_INITIAL_ID : _INI_ID.get(ini),
    finalId: _FIN_ID.get(fin),
  });
  _SYL_INFO.set(s, info);
  _SYL_LIST.push(info);
}

const _RULES = ${JSON.stringify(compactSchemes)};
const _TABLES = Object.create(null);

for (const id of SHUANGPIN_SCHEMES) {
  const r = _RULES[id];
  const iniKey = new Map();
  const keyIni = new Map();
  for (const ini of INITIALS_23) {
    const k = r.i[ini] || ini;
    iniKey.set(ini, k);
    if (!keyIni.has(k)) keyIni.set(k, []);
    keyIni.get(k).push(ini);
  }
  const finKey = new Map();
  const keyFin = new Map();
  for (const fin of FINALS_34) {
    const k = r.f[fin];
    if (k) {
      finKey.set(fin, k);
      if (!keyFin.has(k)) keyFin.set(k, []);
      keyFin.get(k).push(fin);
    }
  }
  const bySyl = new Map();
  for (const info of _SYL_LIST) {
    let key0, key1, role0, role1;
    if (info.initialId === ZERO_INITIAL_ID) {
      const z = r.z[info.syllable];
      key0 = z[0];
      key1 = z[1];
      role0 = KEY_ROLE.ZERO_LEAD;
      role1 = KEY_ROLE.ZERO_FINAL;
    } else {
      key0 = iniKey.get(info.initial);
      key1 = finKey.get(info.final);
      role0 = KEY_ROLE.INITIAL;
      role1 = KEY_ROLE.FINAL;
    }
    const alts = Object.freeze((r.a[info.syllable] || []).slice());
    bySyl.set(info.syllable, Object.freeze({ key0, key1, keys: key0 + key1, role0, role1, alternates: alts }));
  }
  for (const [k, v] of keyFin) keyFin.set(k, Object.freeze(v));
  for (const [k, v] of keyIni) keyIni.set(k, Object.freeze(v));
  _TABLES[id] = { usesSemicolon: Boolean(r.sc), iniKey, finKey, keyIni, keyFin, bySyl };
}

const _EMPTY = Object.freeze([]);
export function lookupSyllable(syllable) { return _SYL_INFO.get(syllable) || null; }
export function encodeShuangpin(schemeId, syllable) { const t = _TABLES[schemeId]; return t ? (t.bySyl.get(syllable) || null) : null; }
export function schemeUsesSemicolon(schemeId) { const t = _TABLES[schemeId]; return Boolean(t && t.usesSemicolon); }
export function schemeInitialKey(schemeId, initial) { const t = _TABLES[schemeId]; return t ? (t.iniKey.get(initial) || null) : null; }
export function schemeFinalKey(schemeId, finalStr) { const t = _TABLES[schemeId]; return t ? (t.finKey.get(finalStr) || null) : null; }
export function keyToFinals(schemeId, key) { const t = _TABLES[schemeId]; return t ? (t.keyFin.get(key) || _EMPTY) : _EMPTY; }
export function keyToInitials(schemeId, key) { const t = _TABLES[schemeId]; return t ? (t.keyIni.get(key) || _EMPTY) : _EMPTY; }
`;
}

function main() {
  const check = process.argv.includes('--check');
  const spec = JSON.parse(fs.readFileSync(SPEC_PATH, 'utf8'));
  const compiled = compileSpec(spec);

  const hpp = generateCppHpp(spec, compiled);
  const cpp = generateCppCpp(spec, compiled);
  const js = generateJs(spec, compiled);
  const jsBytes = Buffer.byteLength(js, 'utf8');

  if (jsBytes > MAX_JS_BYTES) {
    console.error(`web/src/core/pinyin_tables.js exceeds hard budget: ${jsBytes} B > ${MAX_JS_BYTES} B`);
    process.exit(1);
  }

  if (check) {
    const curHpp = fs.existsSync(CPP_HPP_OUT) ? fs.readFileSync(CPP_HPP_OUT, 'utf8') : '';
    const curCpp = fs.existsSync(CPP_CPP_OUT) ? fs.readFileSync(CPP_CPP_OUT, 'utf8') : '';
    const curJs = fs.existsSync(JS_OUT) ? fs.readFileSync(JS_OUT, 'utf8') : '';
    if (curHpp !== hpp || curCpp !== cpp || curJs !== js) {
      console.error('Pinyin tables out of sync! Run: node scripts/generate-pinyin-tables.mjs');
      process.exit(1);
    }
    console.log(
      `Pinyin tables in sync (syllables=${compiled.parsedSyllables.length}, boundary=25/25, hash=${compiled.hash}, jsBytes=${jsBytes}).`
    );
    return;
  }

  fs.mkdirSync(path.dirname(CPP_HPP_OUT), { recursive: true });
  fs.mkdirSync(path.dirname(JS_OUT), { recursive: true });
  fs.writeFileSync(CPP_HPP_OUT, hpp, 'utf8');
  fs.writeFileSync(CPP_CPP_OUT, cpp, 'utf8');
  fs.writeFileSync(JS_OUT, js, 'utf8');
  console.log(
    `Generated pinyin tables (syllables=${compiled.parsedSyllables.length}, boundary=25/25, hash=${compiled.hash}, jsBytes=${jsBytes}).`
  );
}

main();
