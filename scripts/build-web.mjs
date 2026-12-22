#!/usr/bin/env node
// Zero-dependency bundler for WeakKey Web Edition.
// Bundles web/styles CSS + web/src JS modules + resources/AppIcon.png +
// tests/fixtures/ui_demo.json into self-contained single-file HTML.
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const ROOT = path.resolve(__dirname, '..');
const WEB_DIR = path.join(ROOT, 'web');
const SRC_DIR = path.join(WEB_DIR, 'src');
const DIST_DIR = path.join(WEB_DIR, 'dist');

const CSS_FILES = [
  'styles/tokens.css',
  'styles/base.css',
  'styles/views.css',
];

const JS_MODULES = [
  'core/constants.js',
  'core/canonical_v3.js',
  'core/code_packs.js',
  'core/keyboard_layout.js',
  'core/key_domain.js',
  'core/deterministic_math.js',
  'core/word_bank.js',
  'core/pinyin_tables.js',
  'core/zh_word_bank.js',
  'core/zh_fmm_annotator.js',
  'core/zh_error_classifier.js',
  'core/wordlist_codec.js',
  'core/metrics_engine.js',
  'core/adaptive_engine.js',
  'core/session_gen.js',
  'core/typing_engine.js',
  'storage/idb_repo.js',
  'storage/settings.js',
  'storage/backup_codec.js',
  'i18n/en.js',
  'i18n/zh.js',
  'i18n/index.js',
  'ui/unit_label.js',
  'ui/keyboard_widget.js',
  'ui/trend_chart.js',
  'ui/scatter_plot.js',
  'ui/detail_dialog.js',
  'ui/data_dialog.js',
  'ui/custom_text_dialog.js',
  'ui/popover_focus.js',
  'ui/deck_picker.js',
  'ui/lexicon_dialog.js',
  'ui/typing_motion.js',
  'ui/practice_view.js',
  'ui/stats_shared.js',
  'ui/stats_overview.js',
  'ui/stats_weakness.js',
  'ui/stats_errors.js',
  'ui/stats_records.js',
  'ui/stats_view.js',
  'ui/app.js',
];

function resolveModuleId(fromId, spec) {
  const fromDir = path.posix.dirname(fromId);
  const resolved = path.posix.normalize(path.posix.join(fromDir, spec));
  return resolved;
}

/**
 * Transform an ES module file into a CJS-style factory body with zero
 * remaining `import` or `export` statements.
 */
function transformModule(moduleId, source) {
  const exportedNames = new Set();
  let code = source;

  // 1. Transform multiline or single-line `import { ... } from '...';`
  code = code.replace(
    /^import\s*\{([\s\S]*?)\}\s*from\s*['"]([^'"]+)['"];?/gm,
    (_, specifiers, relPath) => {
      const targetId = resolveModuleId(moduleId, relPath);
      const mapped = specifiers
        .split(',')
        .map((s) => s.trim())
        .filter(Boolean)
        .map((s) => {
          const m = s.match(/^(\w+)\s+as\s+(\w+)$/);
          return m ? `${m[1]}: ${m[2]}` : s;
        })
        .join(', ');
      return `const { ${mapped} } = __require(${JSON.stringify(targetId)});`;
    }
  );

  // 2. Transform `import * as ns from '...';`
  code = code.replace(
    /^import\s+\*\s+as\s+(\w+)\s+from\s*['"]([^'"]+)['"];?/gm,
    (_, ns, relPath) => {
      const targetId = resolveModuleId(moduleId, relPath);
      return `const ${ns} = __require(${JSON.stringify(targetId)});`;
    }
  );

  // 3. Transform `export function name(` / `export async function name(`
  code = code.replace(
    /^export\s+(async\s+)?function\s+(\w+)\s*\(/gm,
    (_, asyncKw, name) => {
      exportedNames.add(name);
      return `${asyncKw || ''}function ${name}(`;
    }
  );

  // 4. Transform `export class Name`
  code = code.replace(/^export\s+class\s+(\w+)/gm, (_, name) => {
    exportedNames.add(name);
    return `class ${name}`;
  });

  // 5. Transform `export const|let|var NAME =`
  code = code.replace(/^export\s+(const|let|var)\s+(\w+)/gm, (_, kind, name) => {
    exportedNames.add(name);
    return `${kind} ${name}`;
  });

  // 6. Transform `export { a, b as c };`
  code = code.replace(/^export\s*\{([\s\S]*?)\};?/gm, (_, list) => {
    const assigns = list
      .split(',')
      .map((s) => s.trim())
      .filter(Boolean)
      .map((s) => {
        const m = s.match(/^(\w+)\s+as\s+(\w+)$/);
        return m
          ? `__exports.${m[2]} = ${m[1]};`
          : `__exports.${s} = ${s};`;
      });
    return assigns.join('\n');
  });

  // Append collected named exports
  if (exportedNames.size > 0) {
    const exportLines = Array.from(exportedNames).map(
      (name) => `__exports.${name} = ${name};`
    );
    code += `\n${exportLines.join('\n')}\n`;
  }

  return code;
}

// Modules containing raw multiline template literals whose line breaks/indentation are data.
const RAW_TEMPLATE_MODULES = new Set([
  'core/word_bank.js',
  'core/zh_word_bank.js',
  'core/zh_fmm_annotator.js',
  'storage/backup_codec.js',
]);

export function hasMultilineTemplateLiteral(code) {
  let state = 'code'; // 'code' | 'sq' | 'dq' | 'line' | 'block' | 'tpl'
  const exprBraces = [];
  for (let i = 0; i < code.length; i++) {
    const ch = code[i];
    const next = code[i + 1];
    if (state === 'line') {
      if (ch === '\n' || ch === '\r') state = 'code';
      continue;
    }
    if (state === 'block') {
      if (ch === '*' && next === '/') { state = 'code'; i++; }
      continue;
    }
    if (state === 'sq' || state === 'dq') {
      if (ch === '\\') { i++; continue; }
      if ((state === 'sq' && ch === "'") || (state === 'dq' && ch === '"')) state = 'code';
      continue;
    }
    if (state === 'tpl') {
      if (ch === '\\') { i++; continue; }
      if (ch === '\n' || ch === '\r') return true;
      if (ch === '`') { state = 'code'; continue; }
      if (ch === '$' && next === '{') { exprBraces.push(1); state = 'code'; i++; continue; }
      continue;
    }
    if (ch === '/' && next === '/') { state = 'line'; i++; continue; }
    if (ch === '/' && next === '*') { state = 'block'; i++; continue; }
    if (ch === "'") { state = 'sq'; continue; }
    if (ch === '"') { state = 'dq'; continue; }
    if (ch === '`') { state = 'tpl'; continue; }
    if (exprBraces.length) {
      if (ch === '{') exprBraces[exprBraces.length - 1]++;
      else if (ch === '}') {
        if (--exprBraces[exprBraces.length - 1] === 0) {
          exprBraces.pop();
          state = 'tpl';
        }
      }
    }
  }
  return false;
}

function compactCodeLine(line) {
  let out = '';
  let q = '';
  let esc = false;
  let tplDepth = 0;
  for (let i = 0; i < line.length; i++) {
    const ch = line[i];
    if (q) {
      out += ch;
      if (esc) { esc = false; continue; }
      if (ch === '\\') { esc = true; continue; }
      if (ch === q) q = '';
      continue;
    }
    if (ch === '`' || ch === "'" || ch === '"') {
      if (ch === '`') return line;
      q = ch;
      out += ch;
      continue;
    }
    if (ch === '/' && line[i + 1] === '/') break;
    if (ch === '/') return line;
    if (ch === ' ' || ch === '\t') {
      let j = i + 1;
      while (j < line.length && (line[j] === ' ' || line[j] === '\t')) j++;
      const prev = out[out.length - 1] || '';
      const next = line[j] || '';
      if (!prev || !next) { i = j - 1; continue; }
      const noSpaceAround = '{}()[];,';
      if (noSpaceAround.includes(prev) || noSpaceAround.includes(next)) {
        i = j - 1;
        continue;
      }
      if ((prev === '=' || prev === ':' || prev === '?') && next !== '=') {
        i = j - 1;
        continue;
      }
      if ((next === '=' || next === ':' || next === '?') && prev !== '=' && prev !== '!' && prev !== '<' && prev !== '>') {
        i = j - 1;
        continue;
      }
      out += ' ';
      i = j - 1;
      continue;
    }
    out += ch;
  }
  return out.trim();
}

function compactJsLines(code) {
  const out = [];
  let inBlock = false;
  for (const raw of code.split(/\r?\n/)) {
    const line = raw.trim();
    if (!line) continue;
    if (inBlock) {
      const end = line.indexOf('*/');
      if (end >= 0) {
        inBlock = false;
        const rest = line.slice(end + 2).trim();
        if (rest && !rest.startsWith('//')) out.push(compactCodeLine(rest));
      }
      continue;
    }
    if (line.startsWith('//')) continue;
    if (line.startsWith('/*')) {
      const end = line.indexOf('*/', 2);
      if (end >= 0) {
        const rest = line.slice(end + 2).trim();
        if (rest && !rest.startsWith('//')) out.push(compactCodeLine(rest));
      } else {
        inBlock = true;
      }
      continue;
    }
    const c = compactCodeLine(line);
    if (c) out.push(c);
  }
  return out.join('\n');
}

export function compactModuleBody(modId, transformed) {
  return RAW_TEMPLATE_MODULES.has(modId) || hasMultilineTemplateLiteral(transformed)
    ? transformed
    : compactJsLines(transformed);
}

function buildBundleJs() {
  const parts = [];
  parts.push('(function () {');
  parts.push("  'use strict';");
  parts.push('  const __modules = Object.create(null);');
  parts.push('  const __cache = Object.create(null);');
  parts.push('  function __require(id) {');
  parts.push('    if (__cache[id]) return __cache[id].exports;');
  parts.push('    if (!__modules[id]) throw new Error("Missing module: " + id);');
  parts.push('    const mod = { exports: {} };');
  parts.push('    __cache[id] = mod;');
  parts.push('    __modules[id](mod.exports, __require, mod);');
  parts.push('    return mod.exports;');
  parts.push('  }');

  for (const modId of JS_MODULES) {
    const filePath = path.join(SRC_DIR, modId);
    const raw = fs.readFileSync(filePath, 'utf8');
    const transformed = transformModule(modId, raw);
    const body = compactModuleBody(modId, transformed);
    parts.push(`__modules[${JSON.stringify(modId)}]=function(__exports,__require,__module){`);
    parts.push(body);
    parts.push('};');
  }

  parts.push("  __require('ui/app.js');");
  parts.push('})();');

  const bundled = parts.join('\n');

  // Verify no stray top-level import/export statements
  if (/^\s*(import|export)\s+/m.test(bundled)) {
    throw new Error('Bundled JS still contains top-level import/export statements.');
  }

  // Verify syntax via Node vm.Script
  new vm.Script(bundled, { filename: 'weakkey-bundle.js' });
  return bundled;
}

function buildOgCoverSvg(version) {
  return `<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" width="1200" height="630" viewBox="0 0 1200 630">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#141416"/>
      <stop offset="100%" stop-color="#1e1c19"/>
    </linearGradient>
    <linearGradient id="accent" x1="0" y1="0" x2="1" y2="0">
      <stop offset="0%" stop-color="#e8892f"/>
      <stop offset="100%" stop-color="#f0953a"/>
    </linearGradient>
  </defs>
  <rect width="1200" height="630" fill="url(#bg)"/>
  <rect x="80" y="90" width="96" height="96" rx="22" fill="url(#accent)"/>
  <text x="128" y="156" text-anchor="middle" font-family="system-ui,-apple-system,sans-serif" font-size="54" font-weight="800" fill="#141416">W</text>
  <text x="204" y="154" font-family="system-ui,-apple-system,sans-serif" font-size="60" font-weight="700" fill="#f5f5f7">WeakKey</text>
  <text x="206" y="196" font-family="ui-monospace,SFMono-Regular,monospace" font-size="22" fill="#e8892f">v${version} · Adaptive Touch-Typing Trainer</text>
  <text x="80" y="310" font-family="system-ui,-apple-system,sans-serif" font-size="34" fill="#d1d1d6">Find your real weak keys and bigrams.</text>
  <text x="80" y="362" font-family="system-ui,-apple-system,sans-serif" font-size="34" fill="#d1d1d6">100% local, offline, zero dependencies.</text>
  <g transform="translate(80,435)" font-family="ui-monospace,SFMono-Regular,monospace" font-size="22">
    <rect x="0" y="0" width="160" height="52" rx="12" fill="#2c241c" stroke="#e8892f" stroke-width="2"/>
    <text x="80" y="33" text-anchor="middle" fill="#f0953a">QWERTY</text>
    <rect x="180" y="0" width="175" height="52" rx="12" fill="#242428" stroke="#3a3a40"/>
    <text x="267" y="33" text-anchor="middle" fill="#a1a1aa">Colemak-DH</text>
    <rect x="375" y="0" width="145" height="52" rx="12" fill="#242428" stroke="#3a3a40"/>
    <text x="447" y="33" text-anchor="middle" fill="#a1a1aa">Dvorak</text>
    <rect x="540" y="0" width="230" height="52" rx="12" fill="#242428" stroke="#3a3a40"/>
    <text x="655" y="33" text-anchor="middle" fill="#a1a1aa">Backup v3 · EN/ZH</text>
  </g>
</svg>
`;
}

function escapeInlineScript(str) {
  return str.replace(/<\/script>/gi, '<\\/script>');
}

function minifyCss(css) {
  return css
    .replace(/\/\*[\s\S]*?\*\//g, '')
    .replace(/\r\n/g, '\n')
    .replace(/[ \t]+/g, ' ')
    .replace(/\s*([{};,])\s*/g, '$1')
    .replace(/:\s+/g, ':')
    .replace(/;\}/g, '}')
    .replace(/\n+/g, '')
    .trim();
}

function main() {
  const version = fs.readFileSync(path.join(ROOT, 'VERSION'), 'utf8').trim();
  const iconBuf = fs.readFileSync(path.join(ROOT, 'resources', 'AppIcon.png'));
  const iconDataUri = `data:image/png;base64,${iconBuf.toString('base64')}`;

  const fixtureRaw = fs.readFileSync(
    path.join(ROOT, 'tests', 'fixtures', 'ui_demo.json'),
    'utf8'
  );
  // Factor the repeated event field names out of the offline demo.
  const demo = JSON.parse(fixtureRaw);
  const fields = Object.keys(demo.sessions[0].events[0]);
  for (const s of demo.sessions) s.events = s.events.map(e => {
    if (Object.keys(e).join() !== fields.join()) throw Error('Unexpected demo event schema');
    return fields.map(k => e[k]);
  });
  const fixtureJson = escapeInlineScript(
    '((d,k)=>{for(const s of d.sessions)s.events=s.events.map(a=>Object.fromEntries(k.map((f,i)=>[f,a[i]])));return d})(' +
    JSON.stringify(demo) + ',' + JSON.stringify(fields) + ')');

  const inlineCss = minifyCss(
    CSS_FILES.map((rel) => fs.readFileSync(path.join(WEB_DIR, rel), 'utf8')).join('\n')
  );

  const inlineJs = escapeInlineScript(buildBundleJs());

  const template = fs.readFileSync(
    path.join(WEB_DIR, 'index.template.html'),
    'utf8'
  );

  let html = template
    .replace('/*__APP_ICON_DATA_URI__*/', () => iconDataUri)
    .replace('/*__INLINE_CSS__*/', () => inlineCss)
    .replace('/*__APP_VERSION_JSON__*/ "2.0.0"', () => JSON.stringify(version))
    .replace('/*__DEMO_FIXTURE_JSON__*/ null', () => fixtureJson)
    .replace('<script type="module">', '<script>')
    .replace('/*__INLINE_JS__*/', () => inlineJs);

  fs.mkdirSync(path.join(DIST_DIR, 'assets'), { recursive: true });

  const indexPath = path.join(DIST_DIR, 'index.html');
  const offlinePath = path.join(DIST_DIR, `WeakKey-${version}-web-offline.html`);
  const manifestOut = path.join(DIST_DIR, 'manifest.webmanifest');
  const ogOut = path.join(DIST_DIR, 'assets', 'og-cover.svg');

  fs.writeFileSync(indexPath, html, 'utf8');
  fs.writeFileSync(offlinePath, html, 'utf8');
  fs.copyFileSync(path.join(WEB_DIR, 'manifest.webmanifest'), manifestOut);
  fs.writeFileSync(ogOut, buildOgCoverSvg(version), 'utf8');

  const stat = fs.statSync(indexPath);
  const MAX_WEB_BUNDLE_BYTES = 1_300_000;
  console.log(`Built WeakKey v${version} Web Edition:`);
  console.log(`  - ${path.relative(ROOT, indexPath)} (${stat.size} bytes / budget ${MAX_WEB_BUNDLE_BYTES} bytes)`);
  console.log(`  - ${path.relative(ROOT, offlinePath)} (${stat.size} bytes)`);
  console.log(`  - ${path.relative(ROOT, manifestOut)} (${fs.statSync(manifestOut).size} bytes)`);
  console.log(`  - ${path.relative(ROOT, ogOut)} (${fs.statSync(ogOut).size} bytes)`);
  if (stat.size > MAX_WEB_BUNDLE_BYTES) {
    throw new Error(
      `Web single-file bundle exceeded hard budget: ${stat.size} > ${MAX_WEB_BUNDLE_BYTES} bytes`
    );
  }
}

if (process.argv[1] && path.resolve(process.argv[1]) === __filename) {
  main();
}
