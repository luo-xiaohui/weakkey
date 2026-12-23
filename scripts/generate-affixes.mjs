#!/usr/bin/env node
// Builds the affix lists of both clients from spec/en-affixes.tsv.
import fs from 'node:fs';
const root = new URL('../', import.meta.url);
const kinds = { prefix: (w, a) => w.startsWith(a), suffix: (w, a) => w.endsWith(a), root: (w, a) => w.includes(a) };
const seen = new Set();
const rows = fs.readFileSync(new URL('spec/en-affixes.tsv', root), 'utf8').trimEnd().split('\n')
  .filter(line => !line.startsWith('#')).map(line => {
    const [kind, affix, list, ...rest] = line.split('\t'), words = list?.split(' ') ?? [];
    const id = kind + ':' + affix;
    if (rest.length || !kinds[kind] || !/^[a-z]{2,6}$/.test(affix) || seen.has(id)) throw Error('row ' + line);
    seen.add(id);
    if (words.length < 6 || new Set(words).size !== words.length) throw Error(id + ' needs six distinct words');
    for (const w of words) if (!/^[a-z]{4,16}$/.test(w) || !kinds[kind](w, affix) || w === affix) throw Error(id + ' ' + w);
    return [kind, affix, list];
  });
const header = '// Generated from spec/en-affixes.tsv by scripts/generate-affixes.mjs\n';
const js = header + 'export const AFFIXES = Object.freeze(' + JSON.stringify(rows) + "\n  .map(([kind, affix, words]) => Object.freeze({ kind, affix, words: words.split(' ') })));\n";
const cpp = '#pragma once\n' + header + `#include <array>
#include <string_view>

namespace weakkey::core {
struct AffixRow {
  std::string_view kind, affix, words;
};
inline constexpr std::array<AffixRow, ${rows.length}> kAffixes{{
${rows.map(r => '    {' + r.map(x => JSON.stringify(x)).join(', ') + '},').join('\n')}
}};
}  // namespace weakkey::core
`;
for (const [file, data] of [['web/src/core/affixes.js', js], ['src/core/generated_affixes.hpp', cpp]]) {
  const path = new URL(file, root);
  if (process.argv.includes('--check')) {
    if (fs.readFileSync(path, 'utf8') !== data) throw Error('stale ' + file);
  } else fs.writeFileSync(path, data);
}
console.log('Affixes OK', rows.length, 'lists');
