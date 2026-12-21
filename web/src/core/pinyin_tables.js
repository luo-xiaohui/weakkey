// AUTO-GENERATED from spec/pinyin-schemes.json via scripts/generate-pinyin-tables.mjs — DO NOT EDIT DIRECTLY
export const PINYIN_TABLES_HASH = "99ccb21578d1fec6";
export const KEY_ROLE = Object.freeze({ INITIAL: 0, FINAL: 1, ZERO_LEAD: 2, ZERO_FINAL: 3 });
export const ZERO_INITIAL_ID = 23;
export const INITIALS_23 = Object.freeze("b p m f d t n l g k h j q x zh ch sh r z c s y w".split(' '));
export const FINALS_34 = Object.freeze("a o e i u v ai ei ui ao ou iu ie ue ve er an en in un ang eng ing ong ia iao ian iang iong ua uo uai uan uang".split(' '));
export const SYLLABLES = Object.freeze("a ai an ang ao ba bai ban bang bao bei ben beng bi bian biao bie bin bing bo bu ca cai can cang cao ce cen ceng cha chai chan chang chao che chen cheng chi chong chou chu chua chuai chuan chuang chui chun chuo ci cong cou cu cuan cui cun cuo da dai dan dang dao de dei den deng di dia dian diao die ding diu dong dou du duan dui dun duo e ei en eng er fa fan fang fei fen feng fo fou fu ga gai gan gang gao ge gei gen geng gong gou gu gua guai guan guang gui gun guo ha hai han hang hao he hei hen heng hong hou hu hua huai huan huang hui hun huo ji jia jian jiang jiao jie jin jing jiong jiu ju juan jue jun ka kai kan kang kao ke kei ken keng kong kou ku kua kuai kuan kuang kui kun kuo la lai lan lang lao le lei leng li lia lian liang liao lie lin ling liu lo long lou lu luan lun luo lv lve ma mai man mang mao me mei men meng mi mian miao mie min ming miu mo mou mu na nai nan nang nao ne nei nen neng ni nian niang niao nie nin ning niu nong nou nu nuan nuo nv nve o ou pa pai pan pang pao pei pen peng pi pian piao pie pin ping po pou pu qi qia qian qiang qiao qie qin qing qiong qiu qu quan que qun ran rang rao re ren reng ri rong rou ru rua ruan rui run ruo sa sai san sang sao se sen seng sha shai shan shang shao she shei shen sheng shi shou shu shua shuai shuan shuang shui shun shuo si song sou su suan sui sun suo ta tai tan tang tao te tei teng ti tian tiao tie ting tong tou tu tuan tui tun tuo wa wai wan wang wei wen weng wo wu xi xia xian xiang xiao xie xin xing xiong xiu xu xuan xue xun ya yan yang yao ye yi yin ying yo yong you yu yuan yue yun za zai zan zang zao ze zei zen zeng zha zhai zhan zhang zhao zhe zhei zhen zheng zhi zhong zhou zhu zhua zhuai zhuan zhuang zhui zhun zhuo zi zong zou zu zuan zui zun zuo".split(' '));
export const SHUANGPIN_SCHEMES = Object.freeze(["xiaohe","ziranma","microsoft","sogou","abc"]);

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

const _RULES = {"xiaohe":{"sc":0,"i":{"zh":"v","ch":"i","sh":"u"},"f":{"a":"a","o":"o","e":"e","i":"i","u":"u","v":"v","iu":"q","ei":"w","uan":"r","ue":"t","ve":"t","un":"y","uo":"o","ie":"p","ong":"s","iong":"s","ing":"k","uai":"k","ai":"d","en":"f","eng":"g","iang":"l","uang":"l","ang":"h","ian":"m","an":"j","ou":"z","ia":"x","ua":"x","iao":"n","ao":"c","ui":"v","in":"b"},"z":{"a":"aa","o":"oo","e":"ee","ai":"ai","an":"an","ao":"ao","ei":"ei","en":"en","er":"er","ou":"ou","ang":"ah","eng":"eg"},"a":{"ai":["ad"],"an":["aj"],"ao":["ac"],"ei":["ew"],"en":["ef"],"ou":["oz"]}},"ziranma":{"sc":0,"i":{"zh":"v","ch":"i","sh":"u"},"f":{"a":"a","o":"o","e":"e","i":"i","u":"u","v":"v","iu":"q","ia":"w","ua":"w","uan":"r","ue":"t","ve":"t","ing":"y","uai":"y","uo":"o","un":"p","ong":"s","iong":"s","iang":"d","uang":"d","en":"f","eng":"g","ang":"h","an":"j","ao":"k","ai":"l","ei":"z","ie":"x","iao":"c","ui":"v","ou":"b","in":"n","ian":"m"},"z":{"a":"aa","o":"oo","e":"ee","ai":"ai","an":"an","ao":"ao","ei":"ei","en":"en","er":"er","ou":"ou","ang":"ah","eng":"eg"},"a":{"ai":["al"],"an":["aj"],"ao":["ak"],"ei":["ez"],"en":["ef"],"ou":["ob"]}},"microsoft":{"sc":1,"i":{"zh":"v","ch":"i","sh":"u"},"f":{"a":"a","o":"o","e":"e","i":"i","u":"u","iu":"q","ia":"w","ua":"w","er":"r","uan":"r","ue":"t","v":"y","uai":"y","uo":"o","un":"p","ong":"s","iong":"s","iang":"d","uang":"d","en":"f","eng":"g","ang":"h","an":"j","ao":"k","ai":"l","ing":";","ei":"z","ie":"x","iao":"c","ui":"v","ve":"v","ou":"b","in":"n","ian":"m"},"z":{"a":"oa","o":"oo","e":"oe","ai":"ol","an":"oj","ang":"oh","ao":"ok","ei":"oz","en":"of","eng":"og","er":"or","ou":"ob"},"a":{"lve":["lt"],"nve":["nt"]}},"sogou":{"sc":1,"i":{"zh":"v","ch":"i","sh":"u"},"f":{"a":"a","o":"o","e":"e","i":"i","u":"u","iu":"q","ia":"w","ua":"w","er":"r","uan":"r","ue":"t","ve":"t","v":"y","uai":"y","uo":"o","un":"p","ong":"s","iong":"s","iang":"d","uang":"d","en":"f","eng":"g","ang":"h","an":"j","ao":"k","ai":"l","ing":";","ei":"z","ie":"x","iao":"c","ui":"v","ou":"b","in":"n","ian":"m"},"z":{"a":"oa","o":"oo","e":"oe","ai":"ol","an":"oj","ang":"oh","ao":"ok","ei":"oz","en":"of","eng":"og","er":"or","ou":"ob"},"a":{}},"abc":{"sc":0,"i":{"zh":"a","ch":"e","sh":"v"},"f":{"a":"a","o":"o","e":"e","i":"i","u":"u","v":"v","ei":"q","ian":"w","er":"r","iu":"r","iang":"t","uang":"t","ing":"y","uo":"o","uan":"p","ong":"s","iong":"s","ia":"d","ua":"d","en":"f","eng":"g","ang":"h","an":"j","ao":"k","ai":"l","iao":"z","ie":"x","in":"c","uai":"c","ou":"b","un":"n","ue":"m","ve":"m","ui":"m"},"z":{"a":"oa","o":"oo","e":"oe","ai":"ol","an":"oj","ang":"oh","ao":"ok","ei":"oq","en":"of","eng":"og","er":"or","ou":"ob"},"a":{}}};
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
