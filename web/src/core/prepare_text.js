import {encodeShuangpin,lookupSyllable} from './pinyin_tables.js';
import {isValidTrackScheme} from './canonical_v3.js';

export function prepareCodeText(text,autoSkipIndent=false) {
  const p={displayText:'',targetKeys:'',units:[],keyToUnit:[],unitToWord:[],skippedIndent:[],skippedWords:0};
  let word=0,leading=true;
  for(const c of text) {
    if(p.targetKeys.length>=10000)break;
    if(c==='\r') continue;
    if(!/^[ -~\t\n]$/.test(c)) {p.skippedWords++;continue;}
    p.displayText+=c;
    if(autoSkipIndent&&leading&&(c===' '||c==='\t')) {
      p.skippedIndent.push(p.displayText.length-1);
      continue;
    }
    for(const k of c==='\t'?'    ':c) {
      if(p.targetKeys.length>=10000)break;
      const start=p.targetKeys.length;
      p.keyToUnit.push(p.units.length);
      p.unitToWord.push(word);
      p.units.push({start,length:1,end:start+1,word,syllable:''});
      p.targetKeys+=k;
    }
    if(c!==' '&&c!=='\t') leading=c==='\n';
    if(c==='\n') word++;
  }
  if(text && !/\S/.test(p.targetKeys))return prepareCodeText('');
  return p;
}
export function prepareText(words,schemeId='none',autoSkipIndent=false) {
  if(!Array.isArray(words)) words=[];
  if(isValidTrackScheme('code',schemeId)) return prepareCodeText(words.map(w=>w?.word??'').join('\n'),autoSkipIndent);
  const p={displayText:'',targetKeys:'',units:[],keyToUnit:[],unitToWord:[],skippedWords:0};
  if(isValidTrackScheme('keys',schemeId)) schemeId='none';
  let i=0;
  for(const row of words) {
    const {word,syllables}=row||{};
    const readings=schemeId==='none'?[word]:syllables;
    let keys;
    try {
      keys=Array.isArray(readings)&&readings.map(s=>schemeId==='none'?s:
        typeof s==='string'&&lookupSyllable(s)&&(schemeId==='quanpin'?s:encodeShuangpin(schemeId,s)?.keys));
    } catch {keys=null;}
    if(typeof word!=='string'||!word||!keys?.length||keys.some(k=>!k)||(schemeId!=='none'&&[...word].length!==keys.length)) {p.skippedWords++;continue;}
    if(i) {p.targetKeys+=' ';p.displayText+=' ';p.keyToUnit.push(-1);}
    p.displayText+=word;
    keys.forEach((k,j)=>{
      const start=p.targetKeys.length;
      for(const ch of k) p.keyToUnit.push(p.units.length);
      p.units.push({start,length:k.length,end:start+k.length,word:i,syllable:schemeId==='none'?'':readings[j]});
      p.unitToWord.push(i);
      p.targetKeys+=k;
    });
    i++;
  }
  return p;
}
