// How often each unit turns up in untargeted text, in keystrokes per completed word, syllable or character.
// It comes from the built-in material, so practising a unit cannot make it look more important.
import { WORDS } from './word_bank.js';
import { ZH_WORDS } from './zh_word_bank.js';
import { CODE_PACKS } from './code_packs.js';
import { prepareText } from './prepare_text.js';

const tables = new Map();

// Lines of code have no order of importance. Words are listed by how common they are.
export const materialWeight = (track, i) => (track === 'code' ? 1 : 1 / Math.sqrt(i + 15));

export function referenceFrequency(track, schemeId, channelsAt) {
  if (track === 'keys') return null;
  const key = `${track}|${schemeId}`;
  let table = tables.get(key);
  if (table) return table;
  const rows = track === 'code' ? CODE_PACKS[schemeId].map((word) => ({ word }))
    : track === 'en' ? WORDS.map((word) => ({ word })) : ZH_WORDS;
  table = new Map();
  let total = 0;
  rows.forEach((row, i) => {
    const prepared = prepareText([row], schemeId), text = prepared.targetKeys, w = materialWeight(track, i);
    if (!text) return;
    total += w * (track === 'en' ? 1 : track === 'code' ? text.length : prepared.units.length);
    for (let p = 0; p < text.length; p++)
      for (const id of channelsAt(track, text, p, prepared.units[prepared.keyToUnit[p]])) table.set(id, (table.get(id) || 0) + w);
  });
  for (const [id, n] of table) table.set(id, n / total);
  tables.set(key, table);
  return table;
}
