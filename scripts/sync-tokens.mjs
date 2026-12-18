#!/usr/bin/env node
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '..');
const TOKENS_PATH = path.join(ROOT, 'spec', 'ui-tokens.json');
const WEB_CSS_OUT = path.join(ROOT, 'web', 'styles', 'tokens.css');
const CPP_HPP_OUT = path.join(ROOT, 'src', 'ui', 'generated_tokens.hpp');

function parseColorToCpp(val) {
  const hex = /^#([0-9a-fA-F]{6})$/.exec(val.trim());
  if (hex) {
    return `QColor(QStringLiteral("#${hex[1].toLowerCase()}"))`;
  }
  const rgba = /^rgba\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*([0-9.]+)\s*\)$/.exec(val.trim());
  if (rgba) {
    const a = Math.round(parseFloat(rgba[4]) * 255);
    return `QColor(${rgba[1]}, ${rgba[2]}, ${rgba[3]}, ${a})`;
  }
  throw new Error(`Unsupported color token format: ${val}`);
}

function cssBlock(t, indent) {
  const p = indent;
  return [
    `${p}--bg: ${t.bg};`,
    `${p}--card: ${t.surface};`,
    `${p}--text: ${t.text};`,
    `${p}--text2: ${t.text2};`,
    `${p}--muted: ${t.textMuted};`,
    `${p}--done: ${t.textFaint};`,
    `${p}--border: ${t.border};`,
    `${p}--hair: ${t.hair};`,
    `${p}--soft: ${t.surfaceAlt};`,
    `${p}--pill: ${t.pill};`,
    `${p}--key: ${t.keyBg};`,
    `${p}--key-border: ${t.keyBorder};`,
    `${p}--key-ink: ${t.keyInk};`,
    `${p}--accent: ${t.accent};`,
    `${p}--accent-ink: ${t.accentInk};`,
    `${p}--accent-text: ${t.accentText};`,
    `${p}--accent-hover: ${t.accentHover};`,
    `${p}--accent-pressed: ${t.accentPressed};`,
    `${p}--accent-soft: ${t.accentSoft};`,
    `${p}--err: ${t.err};`,
    `${p}--err-soft: ${t.errSoft};`,
    `${p}--focus-soft: ${t.focusSoft};`,
    `${p}--heat: ${t.heat};`,
    `${p}--good: ${t.ok};`,
    `${p}--good-soft: ${t.okSoft};`,
    `${p}--toolbar: ${t.toolbar};`,
    `${p}--grid: ${t.grid};`,
    `${p}--axis: ${t.axis};`,
    `${p}--dot: ${t.dot};`,
    `${p}--series: ${t.series};`,
    `${p}--series-soft: ${t.seriesSoft};`,
    `${p}--bar: ${t.bar};`,
    `${p}--bar-track: ${t.barTrack};`,
    `${p}--tip: ${t.tooltipBg};`,
    `${p}--tip-ink: ${t.tooltipText};`,
    `${p}--sel: ${t.sel};`,
    `${p}--shadow: ${t.shadow};`,
  ].join('\n');
}

function generateWebCss(spec) {
  const m = spec.metrics;
  return `/* AUTO-GENERATED from spec/ui-tokens.json via scripts/sync-tokens.mjs — DO NOT EDIT DIRECTLY */
:root {
  --toolbar-h: ${m.toolbarHeight}px;
  --ctl-h: ${m.controlHeight}px;
  --ctl-sm-h: ${m.compactControlHeight}px;
  --practice-max-w: ${m.practiceMaxWidth}px;
  --stats-max-w: ${m.statsMaxWidth}px;
  --stats-nav-w: ${m.statsNavWidth}px;
  --radius-card: ${m.cardRadius}px;
  --radius-practice: ${m.practiceCardRadius}px;
  --radius-sub: ${m.subCardRadius}px;
  --radius-ctl: ${m.controlRadius}px;
  --radius-chip: ${m.chipRadius}px;
  --scatter-head-h: ${m.scatterHeaderHeight}px;
  --record-row-h: ${m.recordRowHeight}px;
  --bar-h: ${m.barHeight}px;
${cssBlock(spec.light, '  ')}
  color-scheme: light dark;
}

:root[data-theme="light"] {
  color-scheme: light;
}

@media (prefers-color-scheme: dark) {
  :root:not([data-theme="light"]) {
${cssBlock(spec.dark, '    ')}
    color-scheme: dark;
  }
}

:root[data-theme="dark"] {
${cssBlock(spec.dark, '  ')}
  color-scheme: dark;
}
`;
}

function cppColorField(name, val) {
  return `  QColor ${name} = ${parseColorToCpp(val)};`;
}

function generateCppHpp(spec) {
  const m = spec.metrics;
  const colorKeys = Object.keys(spec.light).filter((k) => k !== 'shadow');
  const buildStruct = (fnName, obj) => {
    const lines = colorKeys.map((k) => `  t.${k} = ${parseColorToCpp(obj[k])};`);
    return `inline TokenColors ${fnName}() {\n  TokenColors t;\n${lines.join('\n')}\n  return t;\n}`;
  };
  const fields = colorKeys.map((k) => `  QColor ${k};`).join('\n');
  return `#pragma once
// AUTO-GENERATED from spec/ui-tokens.json via scripts/sync-tokens.mjs — DO NOT EDIT DIRECTLY

#include <QColor>
#include <QStringLiteral>

namespace weakkey::ui::tokens {

inline constexpr int kToolbarHeight = ${m.toolbarHeight};
inline constexpr int kControlHeight = ${m.controlHeight};
inline constexpr int kCompactControlHeight = ${m.compactControlHeight};
inline constexpr int kPracticeMaxWidth = ${m.practiceMaxWidth};
inline constexpr int kStatsMaxWidth = ${m.statsMaxWidth};
inline constexpr int kStatsNavWidth = ${m.statsNavWidth};
inline constexpr int kCardRadius = ${m.cardRadius};
inline constexpr int kPracticeCardRadius = ${m.practiceCardRadius};
inline constexpr int kSubCardRadius = ${m.subCardRadius};
inline constexpr int kControlRadius = ${m.controlRadius};
inline constexpr int kChipRadius = ${m.chipRadius};
inline constexpr int kScatterHeaderHeight = ${m.scatterHeaderHeight};
inline constexpr int kRecordRowHeight = ${m.recordRowHeight};
inline constexpr int kBarHeight = ${m.barHeight};

struct TokenColors {
${fields}
};

${buildStruct('light', spec.light)}

${buildStruct('dark', spec.dark)}

}  // namespace weakkey::ui::tokens
`;
}

function main() {
  const check = process.argv.includes('--check');
  const spec = JSON.parse(fs.readFileSync(TOKENS_PATH, 'utf8'));
  const css = generateWebCss(spec);
  const hpp = generateCppHpp(spec);

  if (check) {
    const curCss = fs.existsSync(WEB_CSS_OUT) ? fs.readFileSync(WEB_CSS_OUT, 'utf8') : '';
    const curHpp = fs.existsSync(CPP_HPP_OUT) ? fs.readFileSync(CPP_HPP_OUT, 'utf8') : '';
    if (curCss !== css || curHpp !== hpp) {
      console.error('Design tokens out of sync! Run: node scripts/sync-tokens.mjs');
      process.exit(1);
    }
    console.log('Design tokens in sync.');
    return;
  }

  fs.writeFileSync(WEB_CSS_OUT, css, 'utf8');
  fs.writeFileSync(CPP_HPP_OUT, hpp, 'utf8');
  console.log('Synced design tokens -> web/styles/tokens.css & src/ui/generated_tokens.hpp');
}

main();
