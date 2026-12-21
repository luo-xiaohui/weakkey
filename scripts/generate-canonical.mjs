#!/usr/bin/env node
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '..');
const SPEC_PATH = path.join(ROOT, 'spec', 'canonical-v3.json');
const CPP_OUT = path.join(ROOT, 'src', 'core', 'canonical_v3.hpp');
const JS_OUT = path.join(ROOT, 'web', 'src', 'core', 'canonical_v3.js');

function toPascal(str) {
  return str
    .split(/[-_]/)
    .filter(Boolean)
    .map((part) => part[0].toUpperCase() + part.slice(1))
    .join('');
}

function toUpperSnake(str) {
  return str
    .replace(/([a-z0-9])([A-Z])/g, '$1_$2')
    .replace(/-/g, '_')
    .toUpperCase();
}

function validateSpec(spec) {
  const asciiLowerRe = /^[a-z0-9_-]+$/;
  for (const [enumName, values] of Object.entries(spec.enums)) {
    if (!Array.isArray(values) || values.length === 0) {
      throw new Error(`Enum ${enumName} must be a non-empty array`);
    }
    const seen = new Set();
    for (const v of values) {
      if (typeof v !== 'string' || !asciiLowerRe.test(v)) {
        throw new Error(`Invalid canonical enum value in ${enumName}: ${JSON.stringify(v)}`);
      }
      if (seen.has(v)) {
        throw new Error(`Duplicate canonical enum value in ${enumName}: ${v}`);
      }
      seen.add(v);
    }
  }
  const trackSet = new Set(spec.enums.track);
  const schemeSet = new Set(spec.enums.schemeId);
  for (const t of spec.enums.track) {
    const schemes = spec.validTrackSchemes[t];
    if (!Array.isArray(schemes) || schemes.length === 0) {
      throw new Error(`Missing validTrackSchemes for track: ${t}`);
    }
    for (const s of schemes) {
      if (!schemeSet.has(s)) {
        throw new Error(`Unknown scheme ${s} in validTrackSchemes[${t}]`);
      }
    }
    const def = spec.defaultSchemeByTrack[t];
    if (!schemes.includes(def)) {
      throw new Error(`Invalid defaultSchemeByTrack[${t}]: ${def}`);
    }
    const subTabs = spec.weaknessSubTab[t];
    if (!Array.isArray(subTabs) || subTabs.length === 0) {
      throw new Error(`Missing weaknessSubTab for track: ${t}`);
    }
    for (const tab of subTabs) {
      if (typeof tab !== 'string' || !asciiLowerRe.test(tab)) {
        throw new Error(`Invalid weaknessSubTab value for ${t}: ${JSON.stringify(tab)}`);
      }
    }
  }
  for (const t of Object.keys(spec.validTrackSchemes)) {
    if (!trackSet.has(t)) throw new Error(`Unknown track in validTrackSchemes: ${t}`);
  }
  for (const t of Object.keys(spec.weaknessSubTab)) {
    if (!trackSet.has(t)) throw new Error(`Unknown track in weaknessSubTab: ${t}`);
  }
}

function getAllWeaknessSubTabs(spec) {
  const out = [];
  const seen = new Set();
  for (const t of spec.enums.track) {
    for (const tab of spec.weaknessSubTab[t]) {
      if (!seen.has(tab)) {
        seen.add(tab);
        out.push(tab);
      }
    }
  }
  return out;
}

function generateCpp(spec, hash) {
  const allSubTabs = getAllWeaknessSubTabs(spec);
  const enumDefs = [
    ['Track', spec.enums.track],
    ['SchemeId', spec.enums.schemeId],
    ['Source', spec.enums.source],
    ['FocusState', spec.enums.focusState],
    ['FreqMode', spec.enums.freqMode],
    ['LexiconKind', spec.enums.lexiconKind],
    ['RubyLayout', spec.enums.rubyLayout],
    ['HintMode', spec.enums.hintMode],
    ['StatsTab', spec.enums.statsTab],
    ['WeaknessSubTab', allSubTabs],
  ];

  const lines = [];
  lines.push('#pragma once');
  lines.push('// AUTO-GENERATED from spec/canonical-v3.json via scripts/generate-canonical.mjs — DO NOT EDIT DIRECTLY');
  lines.push('');
  lines.push('#include <array>');
  lines.push('#include <cstddef>');
  lines.push('#include <cstdint>');
  lines.push('#include <optional>');
  lines.push('#include <span>');
  lines.push('#include <string_view>');
  lines.push('');
  lines.push('namespace weakkey::v3 {');
  lines.push('');
  lines.push(`inline constexpr std::string_view kCanonicalVersion = "${spec.version}";`);
  lines.push(`inline constexpr std::string_view kCanonicalSpecHash = "${hash}";`);
  lines.push('');

  for (const [cppName, values] of enumDefs) {
    lines.push(`enum class ${cppName} : std::uint8_t {`);
    values.forEach((v, idx) => {
      const comma = idx + 1 < values.length ? ',' : '';
      lines.push(`  ${toPascal(v)} = ${idx}${comma}`);
    });
    lines.push('};');
    lines.push('');
    lines.push(`inline constexpr std::array<${cppName}, ${values.length}> kAll${cppName}s = {`);
    lines.push(`  ${values.map((v) => `${cppName}::${toPascal(v)}`).join(', ')}`);
    lines.push('};');
    lines.push('');
    lines.push(`constexpr std::string_view toString(${cppName} value) noexcept {`);
    lines.push('  switch (value) {');
    for (const v of values) {
      lines.push(`    case ${cppName}::${toPascal(v)}: return "${v}";`);
    }
    lines.push('  }');
    lines.push('  return "";');
    lines.push('}');
    lines.push('');
    lines.push(`constexpr std::optional<${cppName}> parse${cppName}(std::string_view raw) noexcept {`);
    for (const v of values) {
      lines.push(`  if (raw == "${v}") return ${cppName}::${toPascal(v)};`);
    }
    lines.push('  return std::nullopt;');
    lines.push('}');
    lines.push('');
  }

  lines.push(`enum class SpeedUnit { Wpm, CpmHanzi, CpmChars };
enum class LengthUnit { Words, Hanzi, Chars };
enum class KeyDomainId { En26, Sp27, CodeAscii95 };
struct TrackCapabilities {
  bool usesRuby, usesShift, isChinese, isCode, supportsWordBank;
  SpeedUnit speedUnit;
  LengthUnit lengthUnit;
  KeyDomainId keyDomain;
};
constexpr TrackCapabilities capabilities(Track track) noexcept {
  switch (track) {`);
  for (const t of spec.enums.track) {
    const c = spec.capabilities[t];
    lines.push(`    case Track::${toPascal(t)}: return {${c.usesRuby}, ${c.usesShift}, ${c.isChinese}, ${c.isCode}, ${c.supportsWordBank}, SpeedUnit::${c.speedUnit}, LengthUnit::${c.lengthUnit}, KeyDomainId::${c.keyDomain}};`);
  }
  lines.push(`  }
  return {};
}
constexpr TrackCapabilities capabilities(std::string_view raw) noexcept {
  auto t = parseTrack(raw);
  return t ? capabilities(*t) : TrackCapabilities{};
}`);
  lines.push('constexpr bool isShuangpinScheme(SchemeId scheme) noexcept {');
  const spSchemes = spec.validTrackSchemes['zh-shuangpin'];
  lines.push(`  return ${spSchemes.map((s) => `scheme == SchemeId::${toPascal(s)}`).join(' || ')};`);
  lines.push('}');
  lines.push('');

  lines.push('constexpr bool isValidTrackScheme(Track track, SchemeId scheme) noexcept {');
  lines.push('  switch (track) {');
  for (const t of spec.enums.track) {
    const allowed = spec.validTrackSchemes[t];
    const cond = allowed.map((s) => `scheme == SchemeId::${toPascal(s)}`).join(' || ');
    lines.push(`    case Track::${toPascal(t)}: return ${cond};`);
  }
  lines.push('  }');
  lines.push('  return false;');
  lines.push('}');
  lines.push('');

  lines.push('constexpr bool isValidTrackScheme(std::string_view trackRaw, std::string_view schemeRaw) noexcept {');
  lines.push('  const auto track = parseTrack(trackRaw);');
  lines.push('  const auto scheme = parseSchemeId(schemeRaw);');
  lines.push('  return track.has_value() && scheme.has_value() && isValidTrackScheme(*track, *scheme);');
  lines.push('}');
  lines.push('');

  lines.push('constexpr SchemeId defaultSchemeForTrack(Track track) noexcept {');
  lines.push('  switch (track) {');
  for (const t of spec.enums.track) {
    lines.push(`    case Track::${toPascal(t)}: return SchemeId::${toPascal(spec.defaultSchemeByTrack[t])};`);
  }
  lines.push('  }');
  lines.push('  return SchemeId::None;');
  lines.push('}');
  lines.push('');

  for (const t of spec.enums.track) {
    const tabs = spec.weaknessSubTab[t];
    lines.push(`inline constexpr std::array<WeaknessSubTab, ${tabs.length}> kWeaknessSubTabs${toPascal(t)} = {`);
    lines.push(`  ${tabs.map((x) => `WeaknessSubTab::${toPascal(x)}`).join(', ')}`);
    lines.push('};');
  }
  lines.push('');

  lines.push('constexpr std::span<const WeaknessSubTab> weaknessSubTabsForTrack(Track track) noexcept {');
  lines.push('  switch (track) {');
  for (const t of spec.enums.track) {
    lines.push(`    case Track::${toPascal(t)}: return kWeaknessSubTabs${toPascal(t)};`);
  }
  lines.push('  }');
  lines.push('  return {};');
  lines.push('}');
  lines.push('');

  lines.push('constexpr bool isValidWeaknessSubTab(Track track, WeaknessSubTab tab) noexcept {');
  lines.push('  for (const auto allowed : weaknessSubTabsForTrack(track)) {');
  lines.push('    if (allowed == tab) return true;');
  lines.push('  }');
  lines.push('  return false;');
  lines.push('}');
  lines.push('');

  lines.push('constexpr bool isValidWeaknessSubTab(std::string_view trackRaw, std::string_view tabRaw) noexcept {');
  lines.push('  const auto track = parseTrack(trackRaw);');
  lines.push('  const auto tab = parseWeaknessSubTab(tabRaw);');
  lines.push('  return track.has_value() && tab.has_value() && isValidWeaknessSubTab(*track, *tab);');
  lines.push('}');
  lines.push('');
  lines.push('}  // namespace weakkey::v3');
  lines.push('');
  return lines.join('\n');
}

function generateJs(spec, hash) {
  const allSubTabs = getAllWeaknessSubTabs(spec);
  const lines = [];
  lines.push('// AUTO-GENERATED from spec/canonical-v3.json via scripts/generate-canonical.mjs — DO NOT EDIT DIRECTLY');
  lines.push('');
  lines.push(`export const CANONICAL_VERSION = ${JSON.stringify(spec.version)};`);
  lines.push(`export const CANONICAL_SPEC_HASH = ${JSON.stringify(hash)};`);
  lines.push('');

  const constMap = [
    ['TRACKS', spec.enums.track],
    ['SCHEME_IDS', spec.enums.schemeId],
    ['SHUANGPIN_SCHEME_IDS', spec.validTrackSchemes['zh-shuangpin']],
    ['SOURCES', spec.enums.source],
    ['FOCUS_STATES', spec.enums.focusState],
    ['FREQ_MODES', spec.enums.freqMode],
    ['LEXICON_KINDS', spec.enums.lexiconKind],
    ['RUBY_LAYOUTS', spec.enums.rubyLayout],
    ['HINT_MODES', spec.enums.hintMode],
    ['STATS_TABS', spec.enums.statsTab],
    ['WEAKNESS_SUB_TABS', allSubTabs],
  ];

  for (const [name, arr] of constMap) {
    lines.push(`export const ${name} = Object.freeze(${JSON.stringify(arr)});`);
  }
  lines.push('');

  lines.push('export const VALID_TRACK_SCHEMES = Object.freeze({');
  for (const t of spec.enums.track) {
    lines.push(`  ${JSON.stringify(t)}: Object.freeze(${JSON.stringify(spec.validTrackSchemes[t])}),`);
  }
  lines.push('});');
  lines.push('');

  lines.push('export const DEFAULT_SCHEME_BY_TRACK = Object.freeze({');
  for (const t of spec.enums.track) {
    lines.push(`  ${JSON.stringify(t)}: ${JSON.stringify(spec.defaultSchemeByTrack[t])},`);
  }
  lines.push('});');
  lines.push('');

  lines.push('export const WEAKNESS_SUB_TABS_BY_TRACK = Object.freeze({');
  for (const t of spec.enums.track) {
    lines.push(`  ${JSON.stringify(t)}: Object.freeze(${JSON.stringify(spec.weaknessSubTab[t])}),`);
  }
  lines.push('});');
  lines.push('');

  const sets = [
    ['Track', 'TRACKS'],
    ['SchemeId', 'SCHEME_IDS'],
    ['ShuangpinSchemeId', 'SHUANGPIN_SCHEME_IDS'],
    ['Source', 'SOURCES'],
    ['FocusState', 'FOCUS_STATES'],
    ['FreqMode', 'FREQ_MODES'],
    ['LexiconKind', 'LEXICON_KINDS'],
    ['RubyLayout', 'RUBY_LAYOUTS'],
    ['HintMode', 'HINT_MODES'],
    ['StatsTab', 'STATS_TABS'],
    ['WeaknessSubTab', 'WEAKNESS_SUB_TABS'],
  ];

  for (const [fnSuffix, constName] of sets) {
    const setVar = `_${toUpperSnake(fnSuffix)}_SET`;
    lines.push(`const ${setVar} = new Set(${constName});`);
    lines.push(`export function is${fnSuffix}(value) {`);
    lines.push(`  return typeof value === 'string' && ${setVar}.has(value);`);
    lines.push('}');
    lines.push(`export function parse${fnSuffix}(value) {`);
    lines.push(`  return is${fnSuffix}(value) ? value : null;`);
    lines.push('}');
    lines.push('');
  }

  lines.push('const trackCaps = '+JSON.stringify(spec.capabilities)+';');
  lines.push('for (const c of Object.values(trackCaps)) Object.freeze(c);');
  lines.push('export function capabilities(track) { return isTrack(track) ? trackCaps[track] : {}; }');
  lines.push('export function isValidTrackScheme(track, schemeId) {');
  lines.push('  const allowed = VALID_TRACK_SCHEMES[track];');
  lines.push('  return Array.isArray(allowed) && allowed.includes(schemeId);');
  lines.push('}');
  lines.push('');

  lines.push('export function defaultSchemeForTrack(track) {');
  lines.push('  return DEFAULT_SCHEME_BY_TRACK[track] ?? null;');
  lines.push('}');
  lines.push('');

  lines.push('export function weaknessSubTabsForTrack(track) {');
  lines.push('  return WEAKNESS_SUB_TABS_BY_TRACK[track] ?? Object.freeze([]);');
  lines.push('}');
  lines.push('');

  lines.push('export function isValidWeaknessSubTab(track, subTab) {');
  lines.push('  const allowed = WEAKNESS_SUB_TABS_BY_TRACK[track];');
  lines.push('  return Array.isArray(allowed) && allowed.includes(subTab);');
  lines.push('}');
  lines.push('');

  return lines.join('\n');
}

function main() {
  const check = process.argv.includes('--check');
  const raw = fs.readFileSync(SPEC_PATH, 'utf8');
  const spec = JSON.parse(raw);
  validateSpec(spec);

  const hash = crypto.createHash('sha256').update(JSON.stringify(spec)).digest('hex').slice(0, 16);
  const cpp = generateCpp(spec, hash);
  const js = generateJs(spec, hash);

  if (check) {
    const curCpp = fs.existsSync(CPP_OUT) ? fs.readFileSync(CPP_OUT, 'utf8') : '';
    const curJs = fs.existsSync(JS_OUT) ? fs.readFileSync(JS_OUT, 'utf8') : '';
    if (curCpp !== cpp || curJs !== js) {
      console.error('Canonical v3 files out of sync! Run: node scripts/generate-canonical.mjs');
      process.exit(1);
    }
    console.log(`Canonical v3 in sync (hash=${hash}).`);
    return;
  }

  fs.mkdirSync(path.dirname(CPP_OUT), { recursive: true });
  fs.mkdirSync(path.dirname(JS_OUT), { recursive: true });
  fs.writeFileSync(CPP_OUT, cpp, 'utf8');
  fs.writeFileSync(JS_OUT, js, 'utf8');
  console.log(`Generated canonical v3 (hash=${hash}) -> src/core/canonical_v3.hpp & web/src/core/canonical_v3.js`);
}

main();
