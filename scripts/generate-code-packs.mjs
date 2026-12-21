#!/usr/bin/env node
import fs from 'node:fs';
const root = new URL('../', import.meta.url);
const read = name => JSON.parse(fs.readFileSync(new URL(name,root)));
const {license,packs} = read('spec/code-packs.json');
const schemes = read('spec/canonical-v3.json').validTrackSchemes.code;
if (license !== 'MIT' || Object.keys(packs).length !== schemes.length) throw Error('pack metadata');
const header = '// Generated from spec/code-packs.json (MIT)\n';
let cpp = '#pragma once\n'+header+'#include <span>\n#include <string_view>\nnamespace weakkey::core {\ninline std::span<const std::string_view> codePack(std::string_view scheme) {\n';
for (const id of schemes) {
  const rows = packs[id];
  if (!Array.isArray(rows) || rows.length<80 || rows.length>120 || new Set(rows).size!==rows.length) throw Error(id);
  for (const row of rows) if (!/^[ -~]{8,48}$/.test(row)) throw Error(id+' '+row);
  cpp += '  static constexpr std::string_view '+id+'[] = {\n    '+rows.map(x=>JSON.stringify(x).replaceAll('??','?\\?')).join(',\n    ')+'\n  };\n  if (scheme=="'+id+'") return '+id+';\n';
}
const js = header+'export const CODE_PACKS = '+JSON.stringify(packs)+';\n';
if (Buffer.byteLength(js)>22000) throw Error('pack budget');
for (const [file,data] of [['web/src/core/code_packs.js',js],['src/core/generated_code_packs.hpp',cpp+'  return {};\n}\n}\n']]) {
  const path = new URL(file,root);
  if (process.argv.includes('--check')) {
    if (fs.readFileSync(path,'utf8')!==data) throw Error('stale '+file);
  } else fs.writeFileSync(path,data);
}
console.log('Code packs OK', Buffer.byteLength(js), 'bytes');
