import {
  COLD_SESSIONS,
  LAYOUT_IDS,
  MAX_MANUAL_FOCUS,
  FOCUS_STRENGTHS,
  isAdaptiveSession,
  isEnBaselineSession,
  modesForTrack,
} from '../core/constants.js';
import {
  TRACKS,capabilities,isTrack,defaultSchemeForTrack,
  isValidTrackScheme,
  isShuangpinSchemeId,
} from '../core/canonical_v3.js';
import {
  HistoryCache,
  computeImpact,
  computeSummary,
  heatmapV3,recordScope,unitExcess,
} from '../core/metrics_engine.js';
import {
  TrainingEngineV3,
  computeAutoPace,
  rankImpact,
  selectAutoFocus,
  selectFocusV3Filtered,validFocus,
} from '../core/adaptive_engine.js';
import {
  generateCustomSession,prepareCodeText,
  generateDrill,generateDrillV3,
  generateAffixRound,
  generatePractice,
  generateStandardTest,
  nextSessionV3,
} from '../core/session_gen.js';
import { TypingEngine } from '../core/typing_engine.js';
import { IdbRepo } from '../storage/idb_repo.js';
import { formatV3UnitLabel, modeLabelForTrack } from './unit_label.js';
import { loadSettings, restorablePreferences, saveSettings,updateTrackSettings,bankKey,clockKey,focusScope,targetFor } from '../storage/settings.js';
import { parseBackupJson } from '../storage/backup_codec.js';
import { getLang, setLanguage, t } from '../i18n/index.js';
import { KeyboardWidget } from './keyboard_widget.js';
import { PracticeView } from './practice_view.js';
import { StatsView } from './stats_view.js';
import { DetailDialog } from './detail_dialog.js';
import { DataDialog, buildBackup, saveBackupFile } from './data_dialog.js';
import { CustomTextDialog } from './custom_text_dialog.js';
import { DeckPicker } from './deck_picker.js';
import { LexiconDialog } from './lexicon_dialog.js';
import { focusFirst, rebuildKeepingFocus } from './popover_focus.js';

export class WeakKeyApp {
  constructor() {
    this.repo = new IdbRepo();
    this.settings = loadSettings();
    this.engine = new TypingEngine();

    this.realSessions = [];
    this.customDecks = [];
    this.demoMode = false;
    this.demoSessions = [];
    this.realSettingsSnapshot = null;
    this.realCustomSnapshot = null;
    this.realCustomDecksSnapshot = null;
    this.realRepoExtrasSnapshot = null;
    this.storageAlertReason = null;
    this.currentSessionOrigin = 'real';
    this.customSessions = new Map();

    this.historyCache = new HistoryCache();
    this.v3Histories = new Map();
    this.summaries = this.historyCache.summaries;
    this.aggCache = null;
    this.impactCache = null;
    this.view = 'practice'; // 'practice' | 'stats'
    this.tickTimer = null;
    this.toastTimer = null;
    this.undoState = null;

    this.dom = this._bindDom();
    this.keyboard = new KeyboardWidget({
      wrapEl: this.dom.kbdWrap,
      gridEl: this.dom.kbdGrid,
      fingerHintEl: this.dom.fingerHint,
      legendEl: this.dom.kbdLegend,
      legendLabelEl: this.dom.kbdLegendLabel,
      legendHighEl: this.dom.kbdLegendHigh,
      showTip: (ev, text) => this._showTip(ev, text),
      hideTip: () => this._hideTip(),
    });

    this.detailDialog = new DetailDialog(this.dom.detailDialog, {
      getSessions: () => this.activeSessions(),
      getEnglishModel: (layout) => this._englishModel(layout),
      getLayout: () => this.settings.layout,
      getTrack: () => this.settings.track || 'en',
      getSchemeId: () => this.settings.schemeId || defaultSchemeForTrack(this.settings.track || 'en'),
      getV3Engine: (scopeOverride) => this._buildV3Engine(scopeOverride),
      getShuangpinMasteryLevel: (key, spKey, v3Impact) => this._getShuangpinMasteryLevel(key, spKey, v3Impact),
      getManualList: (mode,scope) => this._manual(mode,scope),
      onTogglePin: (mode, key,scope) => {
        this.toggleManualFocus(mode, key,scope);
      },
      onResetShuangpinMastery: (key,scope) => this.resetShuangpinMastery(key,scope),
    });

    this.dataDialog = new DataDialog(this.dom.dataDialog, {
      getState: () => ({
        sessions: this.activeSessions(),
        settings: this.settings,
        summaries: this.summaries,
        agg: this.aggCache,
        impact: this.impactCache,
        version: (typeof window !== 'undefined' && window.__WEAKKEY_VERSION__) || '3.0.0',
        extras: this._getBackupExtras(),
        customDecks: this.customDecks,
        pendingCount: this.repo.getPendingCount(),
        demoMode: this.demoMode,
      }),
      onStartDemo: () => this.enterDemoMode(),
      onExitDemo: () => this.exitDemoMode(),
      onImportAtomic: async (records, preferences, extras) => {
        if (this.demoMode) {
          return { inserted: [], skippedDuplicate: records.length, banksAdded: 0 };
        }
        const wasEmpty = this.realSessions.length === 0;
        const prevBankKeys = new Set(this.customDecks.map((d) => `${d.id}::${d.hash || ''}`));
        const existingIds = new Set(this.realSessions.map((s) => s.id));
        const res = await this.repo.importSessionsAtomic(records, existingIds, extras);
        this.customDecks = Array.isArray(this.repo.extras?.wordBanks)
          ? this.repo.extras.wordBanks.slice()
          : this.customDecks;
        const banksAdded = this.customDecks.filter((d) => !prevBankKeys.has(`${d.id}::${d.hash || ''}`)).length;
        const banksChanged = banksAdded > 0 || Boolean(extras?.wordBanks?.length);

        let prefsApplied = false;
        if (wasEmpty && preferences && typeof preferences === 'object') {
          const patch = restorablePreferences(preferences, this.settings);
          if (preferences.manual && typeof preferences.manual === 'object') {
            if (Array.isArray(preferences.manual.letter)) patch.manualLetter = preferences.manual.letter.slice(0, MAX_MANUAL_FOCUS);
            if (Array.isArray(preferences.manual.bigram)) patch.manualBigram = preferences.manual.bigram.slice(0, MAX_MANUAL_FOCUS);
          }
          if (Array.isArray(preferences.manualLetter)) patch.manualLetter = preferences.manualLetter.slice(0, MAX_MANUAL_FOCUS);
          if (Array.isArray(preferences.manualBigram)) patch.manualBigram = preferences.manualBigram.slice(0, MAX_MANUAL_FOCUS);

          const nextTrack = isTrack(patch.track)
            ? patch.track
            : (this.settings.track || 'en');
          patch.track = nextTrack;
          if (!isValidTrackScheme(nextTrack, patch.schemeId ?? this.settings.schemeId)) {
            patch.schemeId = defaultSchemeForTrack(nextTrack);
          }
          const candBankId = patch.activeBankId !== undefined ? patch.activeBankId : this.settings.activeBankId;
          if (candBankId) {
            const matchedBank = this._findBank(candBankId,patch.activeBankHash);
            const expectedLang = capabilities(nextTrack).isChinese?'zh':nextTrack;
            patch.activeBankId = matchedBank && matchedBank.lang === expectedLang ? matchedBank.id : '';
          } else {
            patch.activeBankId = '';
          }
          patch.activeBankHash=patch.activeBankId?this._findBank(candBankId,patch.activeBankHash).hash:'';
          this._updateSettings(patch);
          setLanguage(this.settings.lang);
          this._applyTheme();
          this.keyboard.renderLayout(this.settings.layout);
          this.keyboard.setDisplayMode(this.settings.kbMode);
          this._syncShuangpinKeyboard();
          prefsApplied = true;
        }

        if ((res.inserted && res.inserted.length) || banksChanged || prefsApplied) {
          if (res.inserted && res.inserted.length) {
            this.realSessions.push(...res.inserted);
            this.realSessions.sort((a, b) => {
              const ta = a.startedAt || 0;
              const tb = b.startedAt || 0;
              if (ta !== tb) return ta - tb;
              return String(a.id || '') < String(b.id || '') ? -1 : String(a.id || '') > String(b.id || '') ? 1 : 0;
            });
          }
          this._rebuildCaches();
          this._syncShuangpinKeyboard();
          this._refreshChrome();
          if(prefsApplied||banksChanged)this._applyNextSettings();
          if (this.view === 'stats') this.statsView.render();
        }
        return { ...res, banksAdded };
      },
      onMarkBackedUp: () => {
        this._updateSettings({ backupTs: Date.now(), backupDirty: false });
        this._refreshChrome();
      },
      onClearSessions: async () => {
        if (this.demoMode) return;
        if(!await this.repo.clearSessions())throw Error(t('storage.unavailable'));
        this.realSessions = [];
        this.practiceView.setColdReveal(null);
        this._updateSettings({ spMasteryResets:{} });
        this._syncShuangpinKeyboard();
        this._rebuildCaches();
        this._refreshChrome();
        this.startNewSession();
        if (this.view === 'stats') this.statsView.render();
      },
      onClearAll: async () => {
        if (this.demoMode) return;
        if(!await this.repo.clearAll())throw Error(t('storage.unavailable'));
        this.realSessions = [];
        this.practiceView.setColdReveal(null);
        this.customDecks = [];
        this.repo.extras = { wordBanks: [], extensions: {}, clockWatermarks: {} };
        this._updateSettings({ backupTs: 0, backupDirty: false, activeBankId: '',activeBankHash:'',spMasteryResets:{} });
        this._rebuildCaches();
        this._refreshChrome();
        this.startNewSession();
        if (this.view === 'stats') this.statsView.render();
      },
    });

    this.customDialog = new CustomTextDialog(this.dom.customDialog, {
      getSettings: () => this.settings,
      getKey: () => this._customSessionKey(),
      onUpdateSettings: (patch) => this._updateSettings(patch),
      onStartCustom: (rawText, opts) => {
        this.startCustomSession(rawText, opts);
      },
      onOpenLexicon: (mode) => this.openLexiconDialog(mode),
    });

    this.practiceView = new PracticeView(this.dom, {
      engine: this.engine,
      keyboard: this.keyboard,
      getSettings: () => this.settings,
      getAdaptiveCount: () => this._currentScopeAdaptiveCount(),
      onOpenDetail: (isLetter,key,rec=this.engine.record) => {
        const scope=recordScope(rec||this.settings);
        this.detailDialog.open(isLetter,key,{scope,track:scope.track});
      },
      getProgress: rec=>{
        // renderResult precedes _addRecord; a later redraw already includes rec.
        const rows=this.activeSessions();
        return this._buildV3Engine(recordScope(rec),rows.some(s=>s.id===rec.id)?rows:[...rows,rec]);
      },
      onClearManual: (rec) => this.clearManualFocus(rec.mode, recordScope(rec)),
      onApplyPending: () => this.startNewSession(),
      onStartDrill: (rec, sum) => this.startDrillSession(rec, sum),
      onRestart: () => this.restartCurrentSession(),
      onNext: () => this.startNewSession(),
      onSaveCustom: (rec) => this._saveCustom(rec),
      onEditCustom: () => this.customDialog.open(),
      onToggleSessionHeatmap: (rec) => this._updateSessionHeatmap(rec),
      showTip: (ev, text) => this._showTip(ev, text),
      hideTip: () => this._hideTip(),
    });

    this.statsView = new StatsView(this.dom.statsView, {
      getSessions: () => this.activeSessions(),
      getSummaries: () => this.summaries,
      getSettings: () => this.settings,
      getCustomDecks: () => this.customDecks,
      getV3Engine: (scopeOverride, sessionsOverride) => this._buildV3Engine(scopeOverride, sessionsOverride),
      historyCache: this.historyCache,
      getGlobalImpact: () => this.impactCache,
      getActiveFocus: (mode,scope) => this._getActiveFocus(mode,scope),
      getManualList: (mode, scope) => this._manual(mode, scope),
      isDemoMode: () => this.demoMode,
      onUpdateSettings: (patch) => this._updateSettings(patch),
      onTogglePin: (mode, key, scope) => this.toggleManualFocus(mode, key, scope),
      onClearPins: (mode, scope) => this.clearManualFocus(mode, scope),
      onOpenDetail: (isLetter, key, snapshot) => this.detailDialog.open(isLetter, key, snapshot),
      onStartDrill: (rec, sum) => {
        this.setView('practice');
        this.startDrillSession(rec, sum);
      },
      onDeleteSession: async (id, nextSel) => {
        await this.deleteSessionById(id, nextSel);
      },
      onEnterDemo: () => this.enterDemoMode(),
      onBackToPractice: () => this.setView('practice'),
      showTip: (ev, text) => this._showTip(ev, text),
      hideTip: () => this._hideTip(),
    });

    this.deckPicker = this.dom.bDeck && this.dom.deckMenu
      ? new DeckPicker({
          btnEl: this.dom.bDeck,
          menuEl: this.dom.deckMenu,
          onSelectTrack: (track) => this.selectTrack(track),
          onSelectScheme: (schemeId) => this.selectScheme(schemeId),
          onSelectDeck: (...args) => this.selectDeck(...args),
          onOpenLexicon: (mode) => this.openLexiconDialog(mode),
        })
      : null;

    this.lexiconDialog = this.dom.lexiconDialog
      ? new LexiconDialog(this.dom.lexiconDialog, {
          getState: () => ({
            ...this.settings, customDecks:this.customDecks,demoMode:this.demoMode,
            activeBankId:this._getActiveBank()?bankKey(this._getActiveBank()):'',
          }),
          onSaveDeck: rec=>this._saveCustomDeck(rec),
          onDeleteDeck: (id,hash)=>this._deleteCustomDeck(id,hash),
          onSelectDeck: (...args)=>this.selectDeck(...args),
          onSetFreqMode: freqMode=>this._updateSettings({freqMode}),
        })
      : null;
  }

  _bindDom() {
    const $ = (id) => document.getElementById(id);
    return {
      demoBanner: $('demoBanner'),
      demoBannerText: $('demoBannerText'),
      bExitDemo: $('bExitDemo'),
      toolbar: $('toolbar'),
      brandHome: $('brandHome'),
      wrapDeck: $('wrapDeck'),
      bDeck: $('bDeck'),
      deckMenu: $('deckMenu'),
      selMode: $('selMode'),
      wrapLen: $('wrapLen'),
      inpLen: $('inpLen'),
      selTarget: $('selTarget'),
      bRestart: $('bRestart'),
      bNext: $('bNext'),
      bDisp: $('bDisp'),
      bNavPractice: $('bNavPractice'),
      bNavStats: $('bNavStats'),
      bData: $('bData'),
      dispMenu: $('dispMenu'),
      practiceView: $('practiceView'),
      statusLeft: $('statusLeft'),
      liveMetrics: $('liveMetrics'),
      pendingHintBar: $('pendingHintBar'),
      storageBanner: $('storageBanner'),
      imeBanner: $('imeBanner'),
      coldRevealCard: $('coldRevealCard'),
      textCanvas: $('textCanvas'),
      resultPanel: $('resultPanel'),
      practiceHint: $('practiceHint'),
      touchHint: $('touchHint'),
      kbdWrap: $('kbdWrap'),
      kbdGrid: $('kbdGrid'),
      fingerHint: $('fingerHint'),
      kbdLegend: $('kbdLegend'),
      kbdLegendLabel: $('kbdLegendLabel'),
      kbdLegendHigh: $('kbdLegendHigh'),
      statsView: $('statsView'),
      detailDialog: $('detailDialog'),
      dataDialog: $('dataDialog'),
      customDialog: $('customDialog'),
      lexiconDialog: $('lexiconDialog'),
      tooltip: $('tooltip'),
      toast: $('toast'),
    };
  }

  activeSessions() {
    return this.demoMode ? this.demoSessions : this.realSessions;
  }

  async init() {
    setLanguage(this.settings.lang);
    this._applyTheme();

    this.repo.onPendingChange = (count) => this._renderStorageBanner(count);
    this.repo.onBlocked = () => {
      this.storageAlertReason = 'blocked';
      this._renderStorageBanner(this.repo.getPendingCount());
    };
    this.repo.onVersionChange = () => {
      this.storageAlertReason = 'version_change';
      this._renderStorageBanner(this.repo.getPendingCount());
    };
    try {
      this.realSessions = await this.repo.loadAllSessions();
    } catch {
      this.realSessions = [];
    }
    this.customDecks = await this._loadCustomDecks();
    const active=this._getActiveBank();
    if(active&&!this.settings.activeBankHash)this._updateSettings({activeBankHash:active.hash});
    if (this.repo.unavailable && !this.storageAlertReason) {
      this.storageAlertReason = 'unavailable';
    }
    this._renderStorageBanner(this.repo.getPendingCount());

    this._rebuildCaches();
    this._bindEvents();
    this.keyboard.renderLayout(this.settings.layout);
    this.keyboard.setDisplayMode(this.settings.kbMode);
    this._syncShuangpinKeyboard();
    this._refreshChrome();
    this.startNewSession();
    this._startTickLoop();
  }

  async _loadCustomDecks() {
    if (Array.isArray(this.repo.extras?.wordBanks) && this.repo.extras.wordBanks.length) {
      return this.repo.extras.wordBanks.slice();
    }
    try {
      const db = await this.repo.open();
      if (!db || !db.objectStoreNames?.contains('word_banks')) return [];
      const rows = await new Promise((resolve, reject) => {
        const tx = db.transaction('word_banks', 'readonly');
        const req = tx.objectStore('word_banks').getAll();
        req.onsuccess = () => resolve(req.result || []);
        req.onerror = () => reject(req.error);
      });
      this.repo.extras.wordBanks = rows;
      return rows.slice();
    } catch {
      return [];
    }
  }

  async _changeDeck(puts,deletes) {
    try {
      if(!this.demoMode && !await this.repo.writeWordBanks(puts,deletes)) throw Error('Bank transaction failed');
    } catch {
      this.storageAlertReason ||= 'unavailable';
      this._renderStorageBanner(this.repo.getPendingCount());
      this._showToast(t('storage.deck_save_failed'));
      return false;
    }
    const before=this._getActiveBank();
    const changed=[...puts,...deletes];
    this.customDecks=this.customDecks.filter(d=>!changed.some(v=>v.id===d.id&&v.hash===d.hash)).concat(puts);
    this.repo.extras.wordBanks=this.customDecks.slice();
    const removed=before&&deletes.some(d=>bankKey(d)===bankKey(before));
    this._updateSettings({backupDirty:true,...(removed&&{activeBankId:'',activeBankHash:''})});
    const after=this._getActiveBank();
    const config=d=>d&&JSON.stringify([d.id,d.hash,d.sandbox,d.freqMode]);
    if(config(before)!==config(after))this._applyNextSettings();
    this._refreshChrome();
    if(this.view==='stats')this.statsView.render();
    return true;
  }
  _findBank(id,hash) {
    const matches=this.customDecks.filter(d=>d.id===id&&(!hash||d.hash===hash));
    return matches.length===1?matches[0]:null;
  }
  async _saveCustomDeck(rec) {
    const old=this._findBank(rec.id,rec.hash);
    if(old) {
      if(old.revision>=2147483647)return false;
      rec={...old,name:rec.name,sandbox:rec.sandbox,freqMode:rec.freqMode,
        revision:Math.max((old.revision??0)+1,rec.revision||0)};
    }
    if(!Number.isInteger(rec.revision)||rec.revision<0||rec.revision>2147483647)return false;
    return this._changeDeck([rec],[]);
  }
  async _updateCustomDeck(id,patch,hash) {
    const d=this._findBank(id,hash);
    return d?this._saveCustomDeck({...d,...patch}):false;
  }
  async _deleteCustomDeck(id,hash) {
    const d=this._findBank(id,hash);
    return d?this._changeDeck([],[d]):false;
  }

  _getActiveBank() {
    const id = this.settings.activeBankId;
    const cap=capabilities(this.settings.track);
    if(!id||!cap.supportsWordBank)return null;
    const deck=this._findBank(id,this.settings.activeBankHash);
    return deck?.lang===(cap.isChinese?'zh':'en')?deck:null;
  }

  // Replaying a long history on every round is slow, so each scope keeps its engine and appends what is new.
  // Any other change (delete, import, demo data, a filtered list) no longer matches and is replayed.
  _v3History(scope, sessions) {
    const inScope = rows => rows.filter(s => {
      if (!s || s.mode === 'custom') return false;
      const track = s.track || 'en';
      return track === scope.track && (s.schemeId || defaultSchemeForTrack(track)) === scope.schemeId &&
        (s.layout || 'qwerty') === scope.layout && recordScope(s).partitionId === scope.partitionId;
    });
    const startsWith = (list, head) => head.length <= list.length && head.every((s, i) => s === list[i]);
    const list = inScope(sessions);
    const id = JSON.stringify([scope.track, scope.schemeId, scope.layout, scope.partitionId]);
    const cached = this.v3Histories.get(id);
    const reuse = cached && startsWith(list, cached.list);
    const engine = reuse ? cached.engine : new TrainingEngineV3(scope);
    for (const s of reuse ? list.slice(cached.list.length) : list) {
      try {
        engine.append(s);
      } catch {
        // Skip malformed or out-of-scope records
      }
    }
    // A statistics filter leaves rounds out. Keep the full history for the next round instead.
    if (reuse || sessions === this.activeSessions() || startsWith(list, inScope(this.activeSessions())))
      this.v3Histories.set(id, { engine, list });
    return engine;
  }

  _buildV3Engine(scopeOverride = null, sessionsOverride = null) {
    const activeBank = this._getActiveBank();
    const track = scopeOverride?.track || this.settings.track || 'en';
    const schemeId = scopeOverride?.schemeId || (isValidTrackScheme(track, this.settings.schemeId)
      ? this.settings.schemeId
      : defaultSchemeForTrack(track));
    const layout = scopeOverride?.layout || this.settings.layout || 'qwerty';
    const partitionId = scopeOverride?.partitionId !== undefined
      ? scopeOverride.partitionId
      : (activeBank?.sandbox ? activeBank.hash : '');
    const base = this._v3History({ layout, track, schemeId, partitionId }, sessionsOverride || this.activeSessions());
    const key=clockKey(base.metrics.scope);
    const saved=this.repo.extras.clockWatermarks?.[key];
    const now=Date.now(),day=Math.floor((now-new Date(now).getTimezoneOffset()*60000)/86400000);
    const n=(x,max=8640000000000000)=>Number.isSafeInteger(x)&&x>=0&&x<=max?x:0;
    const eng=base.at(Math.max(now,n(saved?.maxTs??saved)),Math.max(day,n(saved?.day,100000001)));
    const h=eng.metrics.health;
    if(!this.demoMode&&!sessionsOverride&&this.repo.db&&
       (saved?.day!==h.maxObservedDay||saved?.maxTs!==h.maxObservedTsMs))
      this.repo.saveClock(key,{maxTs:h.maxObservedTsMs,day:h.maxObservedDay}).catch(()=>{
        this.storageAlertReason='unavailable';this._renderStorageBanner(this.repo.getPendingCount());
      });
    return eng;
  }

  _spScope(scope) {
    return scope||{...this.settings,partitionId:this._getActiveBank()?.sandbox?this._getActiveBank().hash:''};
  }
  _regularShuangpinSessions(scope) {
    return this._sessionsForScope(this._spScope(scope)).filter(s=>!s.drill&&s.mode!=='custom');
  }

  _isShuangpinResetActive(key,scope) {
    if (!key) return false;
    const entry = this.settings.spMasteryResets?.[clockKey(this._spScope(scope))+'|'+key];
    if (entry == null) return false;
    const spSessions = this._regularShuangpinSessions(scope);
    if (typeof entry === 'number') {
      const roundsAfter = spSessions.filter((s) => (s.startedAt || 0) > entry).length;
      return roundsAfter < 3;
    }
    if (typeof entry === 'object' && Number.isFinite(entry.seq)) {
      return spSessions.length - entry.seq < 3;
    }
    return false;
  }

  _getShuangpinMasteryLevel(key, spKey, v3Impact) {
    const slot = spKey || (key && key.startsWith('final:') ? key.split(':')[1] : key);
    if (slot && this._isShuangpinResetActive(slot,v3Impact?.scope)) return 0;
    // Only physical keys have an effective keyboard hint level.
    if(slot?.length!==1)return null;
    const mode=this._spHintMode();
    if(mode==='always')return 0;
    if(mode==='error_only')return 3;
    const levels=(v3Impact?.scope?this._buildV3Engine(v3Impact.scope).metrics.impact():v3Impact)?.mastery?.levels;
    if(!levels)return null;
    let best = null;
    for (const [uid, lvl] of Object.entries(levels)) {
      if (uid === key || (slot && uid.startsWith(`final:${slot}:`))) {
        best = best == null ? lvl : Math.min(best, lvl);
      }
    }
    return best??0;
  }

  _spHintMode() {
    return this.settings.track==='zh-shuangpin'?this.settings.hintMode:this.settings.trackPrefs?.zh?.spHintMode||'always';
  }

  _syncShuangpinKeyboard(record=null) {
    const track = record?.track || this.settings.track || 'en';
    const schemeId = record?.schemeId || this.settings.schemeId || defaultSchemeForTrack(track);
    this.keyboard.setCodeShiftGuide(capabilities(track).isCode && this.settings.codeShiftGuide !== false);
    if (track === 'zh-shuangpin' && isShuangpinSchemeId(schemeId) && this.settings.spKeycapHint !== false) {
      const eng = this._buildV3Engine(record?recordScope(record):{track,schemeId,layout:this.settings.layout});
      const levels = eng.metrics.impact().mastery?.levels || {};
      const resets = this.settings.spMasteryResets || {};
      const hm=this._spHintMode();
      const masteryMap = {};
      for (const [uid, lvl] of Object.entries(levels)) {
        const key = uid.startsWith('final:') ? uid.split(':')[1] : uid;
        if (!key) continue;
        const nextLvl = this._isShuangpinResetActive(key,eng.metrics.scope)||hm==='always'
          ? 0 : hm==='error_only'?3:lvl;
        masteryMap[key] = masteryMap[key] == null ? nextLvl : Math.min(masteryMap[key], nextLvl);
      }
      for (const k of Object.keys(resets)) {
        const slot=k.split('|').at(-1);
        if(k===clockKey(eng.metrics.scope)+'|'+slot&&this._isShuangpinResetActive(slot,eng.metrics.scope))masteryMap[slot]=0;
      }
      const defaultLvl = hm === 'error_only' ? 3 : 0;
      this.keyboard.setShuangpinScheme(schemeId, masteryMap, defaultLvl);
    } else {
      this.keyboard.setShuangpinScheme(null);
    }
  }

  resetShuangpinMastery(key,scope) {
    if (!key) return;
    const seq = this._regularShuangpinSessions(scope).length;
    const resets = {
      ...(this.settings.spMasteryResets || {}),
      [clockKey(this._spScope(scope))+'|'+key]: { seq, ts: Date.now() },
    };
    this._updateSettings({ spMasteryResets: resets });
    this._syncShuangpinKeyboard(this.engine.record?.drill?this.engine.record:null);
    this._showToast(t('detail.sp_reset_done'));
  }

  // The keyboard hints belong to the text on screen until that round ends.
  _roundInProgress() {
    return this.engine.state === 'running' ? this.engine.record : null;
  }

  selectTrack(track) {
    if (!isTrack(track)) return;
    const prevTrack = this.settings.track || 'en';
    const prevScheme = this.settings.schemeId || defaultSchemeForTrack(prevTrack);
    const schemeId = isValidTrackScheme(track, this.settings.schemeId)
      ? this.settings.schemeId
      : defaultSchemeForTrack(track);
    const activeBank = this._getActiveBank();
    const expectedLang = capabilities(track).isChinese?'zh':track;
    const nextBankId = activeBank && activeBank.lang === expectedLang ? activeBank.id : '';
    this._updateSettings({ track, schemeId, activeBankHash:nextBankId?activeBank.hash:'',activeBankId: nextBankId });
    this.statsView?.syncPracticeScope?.(prevTrack, prevScheme, track, schemeId);
    this._syncShuangpinKeyboard(this._roundInProgress());
    this._refreshChrome();
    this._applyNextSettings();
    if (this.view === 'stats') this.statsView.render();
  }

  selectScheme(schemeId) {
    const track = TRACKS.find((tr) => isValidTrackScheme(tr, schemeId)) || 'en';
    if (!isValidTrackScheme(track, schemeId)) return;
    const prevTrack = this.settings.track || 'en';
    const prevScheme = this.settings.schemeId || defaultSchemeForTrack(prevTrack);
    this._updateSettings({ track, schemeId });
    this.statsView?.syncPracticeScope?.(prevTrack, prevScheme, track, schemeId);
    this._syncShuangpinKeyboard(this._roundInProgress());
    this._refreshChrome();
    this._applyNextSettings();
    if (this.view === 'stats') this.statsView.render();
  }

  selectDeck(bankId, langHint = null, hash) {
    const deck = bankId ? this._findBank(bankId,hash) : null;
    const lang = deck?.lang || langHint;
    const patch = { activeBankId: deck ? deck.id : '',activeBankHash:deck?.hash||'' };
    if (lang === 'zh' && !capabilities(this.settings.track).isChinese) {
      patch.track = 'zh-quanpin';
      patch.schemeId = 'quanpin';
    } else if (lang === 'en' && (this.settings.track || 'en') !== 'en') {
      patch.track = 'en';
      patch.schemeId = 'none';
    }
    this._updateSettings(patch);
    // Standard tests and pasted prompts cannot consume an installed deck.
    if(deck&&['affix','test','custom'].includes(this.settings.mode))this._updateSettings({mode:'letter'});
    this._syncShuangpinKeyboard(this._roundInProgress());
    this._refreshChrome();
    this._applyNextSettings();
    if (this.view === 'stats') this.statsView.render();
  }

  openLexiconDialog(mode = 'manage') {
    if (!this.lexiconDialog) return;
    if(!this.demoMode||mode!=='import')this.lexiconDialog.open(mode);
  }

  _updateSettings(patch) {
    this.settings = updateTrackSettings(this.settings,patch);
    if (!this.demoMode) {
      saveSettings(this.settings);
    }
  }

  _applyTheme() {
    const root = document.documentElement;
    if (this.settings.theme === 'light' || this.settings.theme === 'dark') {
      root.setAttribute('data-theme', this.settings.theme);
    } else {
      root.removeAttribute('data-theme');
    }
  }

  _rebuildCaches() {
    const list = this.activeSessions();
    this.historyCache.setLayout(this.settings.layout || 'qwerty');
    this.otherModel = null;
    this.impactCache = computeImpact(list, this.historyCache);
    this.summaries = this.historyCache.summaries;
    this.aggCache = this.historyCache.aggregate();
    this._updateKeyboardHeatmap();
  }

  _updateKeyboardHeatmap() {
    const focusSet = new Set(
      this.engine.record && this.engine.record.mode === 'letter' ? this.engine.record.focus || [] : []
    );
    if (this.practiceView.sessionHeatmapOpen && this.engine.state === 'done') {
      this._updateSessionHeatmap(this.engine.record);
      return;
    }
    const bank=this._getActiveBank();
    const scope=this.engine.record?.drill?recordScope(this.engine.record):{...this.settings,partitionId:bank?.sandbox?bank.hash:''};
    this.keyboard.updateHeatmap(this.settings.heatMode,{letters:heatmapV3(this.activeSessions(),scope)},focusSet);
  }

  _updateSessionHeatmap(record) {
    if (!record) {
      this._updateKeyboardHeatmap();
      return;
    }
    const focusSet = new Set(record.mode === 'letter' ? record.focus || [] : []);
    this.keyboard.updateHeatmap('err', {letters:heatmapV3([record],{...record,partitionId:record.partitionId??(record.source==='sandbox'?record.bankHash:'')})}, focusSet, true);
  }

  _getActiveFocus(mode,scope) {
    const manual = this._manual(mode,scope);
    if (manual && manual.length) return manual.slice();
    if(scope?scope.track!=='en'||scope.partitionId:this.settings.track!=='en'||this._getActiveBank()){
      const eng=this._buildV3Engine(scope);
      return eng.metrics.health.regularSeq<COLD_SESSIONS?[]:selectFocusV3Filtered(eng.metrics.impact(),eng.states,mode);
    }
    const sessions = this.activeSessions();
    const { cache, impact } = this._englishModel(scope?.layout);
    if (sessions.filter((s) => cache.covers(s) && !s.drill).length < COLD_SESSIONS) return [];
    return selectAutoFocus(mode, sessions, impact, cache);
  }

  // The English model of one layout. The shared cache knows the layout being practised.
  _englishModel(layout = this.historyCache.layout) {
    if (layout === this.historyCache.layout) return { cache: this.historyCache, impact: this.impactCache };
    if (this.otherModel?.cache.layout !== layout) {
      const cache = new HistoryCache(layout);
      this.otherModel = { cache, impact: computeImpact(this.activeSessions(), cache) };
    }
    return this.otherModel;
  }

  async deleteSessionById(id, nextSel) {
    if (this.demoMode || !id) return;
    try {
      if(!await this.repo.deleteSession(id))throw Error(t('storage.unavailable'));
    } catch(e){this._showToast(e.message);return false;}
    this.realSessions = this.realSessions.filter((s) => s.id !== id);
    this._rebuildCaches();
    this._refreshChrome();
    if (nextSel !== undefined) {
      this.statsView.selectedRecordId = nextSel || null;
    }
    if (this.view === 'stats') this.statsView.render();
    this._showToast(t('records.deleted'));
  }

  _refreshChrome() {
    // Demo banner
    this.dom.demoBanner.hidden = !this.demoMode;
    this.dom.demoBannerText.textContent = t('demo.banner');
    this.dom.bExitDemo.textContent = t('demo.exit');

    // Mode select
    const sel = this.dom.selMode;
    sel.replaceChildren();
    for (const m of modesForTrack(this.settings.track)) {
      const opt = document.createElement('option');
      opt.value = m;
      opt.textContent = modeLabelForTrack(m, this.settings.track);
      opt.selected = this.settings.mode === m;
      sel.appendChild(opt);
    }

    this.dom.wrapLen.hidden = this.settings.mode === 'test' || this.settings.mode === 'custom';
    this.dom.inpLen.value = String(this.settings.len);
    const track = this.settings.track || 'en';
    const schemeId = this.settings.schemeId || defaultSchemeForTrack(track);
    const activeBank = this._getActiveBank();
    if (this.dom.wrapLen) {
      let unitEl = this.dom.wrapLen.querySelector?.('.len-unit');
      if (!unitEl) {
        unitEl = document.createElement('span');
        unitEl.className = 'sub len-unit';
        this.dom.wrapLen.appendChild(unitEl);
      }
      unitEl.textContent = t(track === 'en' ? 'toolbar.unit_words' : track === 'code' ? 'toolbar.unit_code_chars'
        : track === 'keys' ? 'toolbar.unit_groups' : 'toolbar.unit_chars');
    }
    if (this.deckPicker) {
      this.deckPicker.updateState({
        track,
        schemeId,
        demoMode:this.demoMode,activeBankId:activeBank?bankKey(activeBank):'',
        layout: this.settings.layout || 'qwerty',
        customDecks: this.customDecks,
        sandboxActive: Boolean(activeBank?.sandbox),
      });
    }
    this.dom.selTarget.value = String(this.settings.targetAcc);

    const setKeyBtn = (btn, rawLabel, kbdTxt) => {
      btn.replaceChildren();
      const lblText = rawLabel.replace(/\s*(Esc|Tab|Enter)$/i, '').trim();
      const sp = document.createElement('span');
      sp.className = 'btn-lbl';
      sp.textContent = lblText;
      const kb = document.createElement('kbd');
      kb.textContent = kbdTxt;
      btn.appendChild(sp);
      btn.appendChild(kb);
    };
    setKeyBtn(this.dom.bRestart, t('toolbar.restart'), 'Esc');
    setKeyBtn(this.dom.bNext, t('toolbar.next'), 'Tab');
    this.dom.bDisp.textContent = t('nav.display');
    this.dom.bNavPractice.textContent = t('nav.practice');
    this.dom.bNavStats.textContent = t('nav.stats');
    this.dom.bNavPractice.classList.toggle('on', this.view === 'practice');
    this.dom.bNavStats.classList.toggle('on', this.view === 'stats');
    this.dom.bNavPractice.setAttribute('aria-pressed', String(this.view === 'practice'));
    this.dom.bNavStats.setAttribute('aria-pressed', String(this.view === 'stats'));

    this.dom.bData.textContent = t('nav.data');
    this.dom.touchHint.textContent = t('practice.touch_hint');
    this.dom.bData.title = this.settings.backupTs
      ? t('data.last_backup', { time: new Date(this.settings.backupTs).toLocaleString() })
      : t('data.never_backed_up');

    // Hide/show practice-only toolbar controls
    const pracEls = this.dom.toolbar.querySelectorAll('[data-prac]');
    for (const el of pracEls) {
      el.hidden = this.view !== 'practice' || (el.id === 'wrapLen' && (this.settings.mode === 'test' || this.settings.mode === 'custom'));
    }

    this._renderDisplayMenu();
  }

  _closeDisplayMenu(restoreFocus = false) {
    this.dom.dispMenu.hidden = true;
    this.dom.bDisp.setAttribute('aria-expanded', 'false');
    if (restoreFocus) this.dom.bDisp.focus({ preventScroll: true });
  }

  _renderDisplayMenu() {
    rebuildKeepingFocus(this.dom.dispMenu, () => this._buildDisplayMenu());
  }

  _buildDisplayMenu() {
    const menu = this.dom.dispMenu;
    menu.replaceChildren();

    const addSwitch = (lblKey, checked, onToggle, descKey = null) => {
      const row = document.createElement('div');
      row.className = 'mrow';
      if (descKey) {
        const textWrap = document.createElement('div');
        textWrap.className = 'mrow-text';
        const lbl = document.createElement('span');
        lbl.textContent = t(lblKey);
        const sub = document.createElement('span');
        sub.className = 'mrow-sub';
        sub.textContent = t(descKey);
        textWrap.appendChild(lbl);
        textWrap.appendChild(sub);
        row.appendChild(textWrap);
      } else {
        const lbl = document.createElement('span');
        lbl.textContent = t(lblKey);
        row.appendChild(lbl);
      }
      const sw = document.createElement('button');
      sw.type = 'button';
      sw.className = `switch${checked ? ' on' : ''}`;
      sw.setAttribute('role', 'switch');
      sw.setAttribute('aria-checked', String(Boolean(checked)));
      sw.setAttribute('aria-label', t(lblKey));
      const knob = document.createElement('i');
      sw.appendChild(knob);
      sw.addEventListener('click', () => {
        onToggle(!checked);
        this._renderDisplayMenu();
      });
      row.appendChild(sw);
      menu.appendChild(row);
    };

    const addGroup = (labelKey, options, current, onSelect) => {
      const grp = document.createElement('div');
      grp.className = 'mgrp';
      const lbl = document.createElement('div');
      lbl.className = 'mlbl';
      lbl.textContent = t(labelKey);
      grp.appendChild(lbl);

      const btns = document.createElement('div');
      btns.className = 'btns';
      for (const [val, txtKey] of options) {
        const b = document.createElement('button');
        b.type = 'button';
        b.className = `btn btn-sm${current === val ? ' on' : ''}`;
        b.textContent = t(txtKey);
        b.addEventListener('click', () => {
          onSelect(val);
          this._renderDisplayMenu();
        });
        btns.appendChild(b);
      }
      grp.appendChild(btns);
      menu.appendChild(grp);
    };

    // 1. Mode-specific options first (ZH / Code; none in EN)
    const curTrack = this.settings.track || 'en';
    const curCaps = capabilities(curTrack);
    if (curCaps.isChinese) {
      addGroup(
        'disp.ruby_layout',
        [
          ['pinyin_top', 'ruby.pinyin_top'],
          ['hanzi_top', 'ruby.hanzi_top'],
        ],
        this.settings.rubyLayout || 'pinyin_top',
        (v) => {
          this._updateSettings({ rubyLayout: v });
          this.practiceView.applyRubySettings();
        }
      );

      addGroup(
        'disp.hint_mode',
        [
          ['always', 'hint.always'],
          ['smart_fade', 'hint.smart_fade'],
          ['error_only', 'hint.error_only'],
        ],
        this.settings.hintMode || 'smart_fade',
        (v) => {
          this._updateSettings({ hintMode: v });
          this.practiceView.applyRubySettings();
          this._syncShuangpinKeyboard();
        }
      );

      if (curTrack === 'zh-shuangpin') {
        addSwitch('disp.sp_keycap_hint', this.settings.spKeycapHint !== false, (next) => {
          this._updateSettings({ spKeycapHint: next });
          this._syncShuangpinKeyboard();
        });
      }
    } else if (curCaps.isCode) {
      addSwitch('disp.code_shift_guide', this.settings.codeShiftGuide !== false, (next) => {
        this._updateSettings({ codeShiftGuide: next });
        this._syncShuangpinKeyboard();
        this.practiceView.updateLive();
      });

      addSwitch('disp.code_same_hand_warn', this.settings.codeSameHandWarn !== false, (next) => {
        this._updateSettings({ codeSameHandWarn: next });
        if (this.engine.state === 'done' && this.engine.record) {
          this.practiceView.renderResult(this.engine.record, this.practiceView.lastSummary);
        }
        if (this.view === 'stats') {
          this.statsView.render();
        }
      });

      addSwitch('disp.code_auto_skip_indent', Boolean(this.settings.codeAutoSkipIndent), (next) => {
        this._updateSettings({ codeAutoSkipIndent: next });
        // Only pasted code is prepared with this setting.
        const { state, record } = this.engine;
        if (record?.track !== 'code' || record.mode !== 'custom') return;
        if (state === 'running') this.practiceView.setPendingChanges(true);
        else if (state === 'ready') this.startNewSession();
      });
    }

    // 2. Focus: how much of it, then how it looks
    addGroup('disp.focus_strength', Object.keys(FOCUS_STRENGTHS).map((v) => [v, `strength.${v}`]),
      this.settings.focusStrength, (v) => {
        if (v === this.settings.focusStrength) return;
        this._updateSettings({ focusStrength: v });
        this._applyFocusChange();
      });
    addSwitch('disp.highlight_focus', this.settings.highlightFocus, (next) => {
      this._updateSettings({ highlightFocus: next });
      this.practiceView.refreshCanvas();
    });

    // 3. Lookahead (English only)
    if (!curCaps.isChinese && !curCaps.isCode) {
      addSwitch('disp.lookahead', this.settings.lookahead, (next) => {
        this._updateSettings({ lookahead: next });
        this.practiceView.updateLive();
      });
    }

    // 4. Pacer switch + speed stepper (code rounds have no pacer)
    if (!curCaps.isCode) addSwitch('disp.pace', this.settings.paceOn, (next) => {
      this._updateSettings({ paceOn: next });
      if (this.engine.state === 'ready' && !this.engine.record.drill) {
        this.startNewSession();
      } else {
        if (this.engine.state === 'running') {
          this.practiceView.setPendingChanges(true);
        }
        this.practiceView.renderStatusHeader();
        this.practiceView.updateLive();
      }
    });

    if (this.settings.paceOn && !curCaps.isCode) {
      const pRow = document.createElement('div');
      pRow.className = 'mrow';
      pRow.style.borderTop = '0';
      pRow.style.paddingTop = '0';
      const pLbl = document.createElement('span');
      pLbl.className = 'sub';
      pLbl.textContent = t('metric.pacer');
      const stepper = document.createElement('div');
      stepper.className = 'btns';

      const autoWpm = computeAutoPace(this.settings.mode, { ...this.settings, paceLock: null }, this.activeSessions(), this.summaries) || 60;
      const curLock = this.settings.paceLock;

      const applyPaceLock = (nextLock) => {
        this._updateSettings({ paceLock: nextLock });
        if (this.engine.state === 'ready' && !this.engine.record.drill) {
          this.startNewSession();
        } else if (this.engine.state === 'running') {
          this.practiceView.setPendingChanges(true);
          this.practiceView.renderStatusHeader();
          this.practiceView.updateLive();
        } else {
          this.practiceView.renderStatusHeader();
        }
        this._renderDisplayMenu();
      };

      const bMinus = document.createElement('button');
      bMinus.type = 'button';
      bMinus.className = 'btn btn-sm';
      bMinus.textContent = '\u2212';
      bMinus.addEventListener('click', () => {
        const base = curLock != null ? curLock : autoWpm;
        applyPaceLock(Math.max(20, Math.round(base) - 5));
      });

      const bAuto = document.createElement('button');
      bAuto.type = 'button';
      bAuto.className = `btn btn-sm${curLock == null ? ' on' : ''}`;
      bAuto.textContent = curLock == null ? t('pacer.auto') : `${curLock} WPM`;
      bAuto.addEventListener('click', () => {
        applyPaceLock(null);
      });

      const bPlus = document.createElement('button');
      bPlus.type = 'button';
      bPlus.className = 'btn btn-sm';
      bPlus.textContent = '+';
      bPlus.addEventListener('click', () => {
        const base = curLock != null ? curLock : autoWpm;
        applyPaceLock(Math.min(200, Math.round(base) + 5));
      });

      stepper.appendChild(bMinus);
      stepper.appendChild(bAuto);
      stepper.appendChild(bPlus);
      pRow.appendChild(pLbl);
      pRow.appendChild(stepper);
      menu.appendChild(pRow);

      addSwitch('disp.pace_caret', Boolean(this.settings.paceCaret), (next) => {
        this._updateSettings({ paceCaret: next });
        this.practiceView.updateLive();
      });
    }

    // 5. Screen keyboard
    addGroup(
      'kb.label',
      [
        ['show', 'kb.show'],
        ['dim', 'kb.dim'],
        ['hide', 'kb.hide'],
      ],
      this.settings.kbMode,
      (v) => {
        this._updateSettings({ kbMode: v });
        this.keyboard.setDisplayMode(v);
      }
    );

    // 6. Keyboard layout
    addGroup(
      'layout.label',
      LAYOUT_IDS.map((id) => [id, `layout.${id.replace('-', '_')}`]),
      this.settings.layout,
      (v) => {
        this._updateSettings({ layout: v });
        this._rebuildCaches();
        this._applyNextSettings();
        if (this.view === 'stats') this.statsView.render();
      }
    );

    // 7. Heatmap
    addGroup(
      'heat.label',
      [
        ['off', 'heat.off'],
        ['lat', 'heat.lat'],
        ['err', 'heat.err'],
      ],
      this.settings.heatMode,
      (v) => {
        this._updateSettings({ heatMode: v });
        this._updateKeyboardHeatmap();
      }
    );

    // 8. Theme
    addGroup(
      'theme.label',
      [
        ['auto', 'theme.auto'],
        ['light', 'theme.light'],
        ['dark', 'theme.dark'],
      ],
      this.settings.theme,
      (v) => {
        this._updateSettings({ theme: v });
        this._applyTheme();
        if (this.view === 'stats') this.statsView.render();
      }
    );

    // 9. Language
    addGroup(
      'lang.label',
      [
        ['system', 'lang.system'],
        ['en', 'lang.en'],
        ['zh', 'lang.zh'],
      ],
      this.settings.lang,
      (v) => {
        this._updateSettings({ lang: v });
        setLanguage(v);
        this._onLanguageChanged();
      }
    );

    // 10. Focus fade
    addSwitch('disp.focus_fade', this.settings.focusFade, (next) => {
      this._updateSettings({ focusFade: next });
      if (!next) this._setTypingFocusMode(false);
    });

    // 11. Wrong typed char hint
    addSwitch(
      'disp.wrong_char_hint',
      this.settings.wrongCharHint !== false,
      (next) => {
        this._updateSettings({ wrongCharHint: next });
        this.practiceView.applyWrongCharHint(next);
      },
      'disp.wrong_char_hint_desc'
    );

    // Popover footer: shortcuts & version
    const foot = document.createElement('div');
    foot.className = 'mfoot';
    const shortcuts = document.createElement('span');
    shortcuts.textContent = t('disp.shortcuts_hint');
    const verEl = document.createElement('span');
    verEl.textContent = t('disp.version', { ver: (typeof window !== 'undefined' && window.__WEAKKEY_VERSION__) || '3.0.0' });
    foot.appendChild(shortcuts);
    foot.appendChild(verEl);
    menu.appendChild(foot);
  }

  _onLanguageChanged() {
    this._refreshChrome();
    this.practiceView.renderStatusHeader();
    this.practiceView.updateLive();
    this._updateKeyboardHeatmap();
    if (this.engine.state === 'done' && this.engine.record) {
      this.practiceView.renderResult(this.engine.record, this.practiceView.lastSummary);
    }
    if (this.view === 'stats') {
      this.statsView.render();
    }
  }

  setView(nextView) {
    const prevView = this.view;
    if (prevView === 'stats' && nextView !== 'stats' && this.statsView.teardown) {
      this.statsView.teardown();
    }
    this.view = nextView;
    this.dom.practiceView.hidden = nextView !== 'practice';
    this.dom.statsView.hidden = nextView !== 'stats';
    this._closeDisplayMenu();
    this._setTypingFocusMode(false);
    this._refreshChrome();
    if (nextView === 'practice' && this.staleRound) this.startNewSession();
    if (prevView !== nextView) this.practiceView.setVisible(nextView === 'practice');
    if (nextView === 'stats') this.statsView.render();
  }

  // A new focus or strength reaches a round that has not started. A drill keeps the words it was made for,
  // a finished round keeps its result, and on the statistics page the change waits for the way back.
  _applyFocusChange() {
    const { state, record } = this.engine;
    if (!record || record.drill || !['letter', 'bigram'].includes(record.mode)) return;
    if (state === 'running') this.practiceView.setPendingChanges(true);
    else if (state === 'ready') {
      if (this.view === 'practice') this.startNewSession();
      else this.staleRound = true;
    }
  }

  _applyNextSettings() {
    if (this.engine.state === 'running') this.practiceView.setPendingChanges(true);
    else this.startNewSession();
  }

  _beginSession(gen, pace, layout = this.settings.layout, pending = false) {
    this.currentSessionOrigin = this.demoMode ? 'demo' : 'real';
    this.engine.startNewSession(gen, pace, layout);
    this.tabArmedAt = null;
    this.staleRound = false;
    // The goal belongs to the round, like its layout and pace.
    this.practiceView.targetAcc = targetFor(this.settings, gen.track);
    if (this.engine.record) {
      this.engine.record.utcOffsetMin = -new Date().getTimezoneOffset();
    }
    if (this.keyboard.layoutId !== layout) this.keyboard.renderLayout(layout);
    this._syncShuangpinKeyboard(this.engine.record);
    if(gen.drill)this._updateKeyboardHeatmap();
    this._setTypingFocusMode(false);
    this.practiceView.setPendingChanges(pending);
    this.practiceView.renderSession();
  }

  _sessionsForScope(scopeOverride = null) {
    const sessions = this.activeSessions();
    const activeBank = this._getActiveBank();
    const track = scopeOverride?.track || this.settings.track || 'en';
    const schemeId = scopeOverride?.schemeId || (isValidTrackScheme(track, this.settings.schemeId)
      ? this.settings.schemeId
      : defaultSchemeForTrack(track));
    const layout = scopeOverride?.layout || this.settings.layout || 'qwerty';
    const partitionId = scopeOverride?.partitionId !== undefined
      ? scopeOverride.partitionId
      : (activeBank?.sandbox ? activeBank.hash : '');
    if (track === 'en' && !activeBank && !partitionId) {
      return sessions.filter((s) => isEnBaselineSession(s) && (s.layout || 'qwerty') === layout);
    }
    return sessions.filter((s) => {
      if (!s || s.mode === 'custom') return false;
      const st = s.track || 'en';
      const sc = s.schemeId || defaultSchemeForTrack(st);
      const sl = s.layout || 'qwerty';
      const sp=recordScope(s).partitionId;
      return st === track && sc === schemeId && sl === layout && sp === partitionId;
    });
  }

  _currentScopeAdaptiveCount() {
    return this._sessionsForScope().filter((s) => isAdaptiveSession(s) && !s.drill).length;
  }

  _customSessionKey() {
    const track = this.settings.track || 'en';
    const schemeId = isValidTrackScheme(track, this.settings.schemeId)
      ? this.settings.schemeId
      : defaultSchemeForTrack(track);
    return `${track}|${schemeId}`;
  }

  // Code is prepared anew, because layout and indent settings may have changed.
  _savedCustom() {
    const saved = this.customSessions.get(this._customSessionKey());
    const gen = saved?.rawText === undefined ? saved : this._customCode(saved.rawText, saved.schemeId);
    return gen?.text.length >= 10 ? gen : null;
  }

  startNewSession() {
    const mode = this.settings.mode;
    if (mode === 'custom') {
      const gen = this._savedCustom();
      if (gen) this._beginSession(gen, null);
      else this.customDialog.open();
      return;
    }

    const sessions = this.activeSessions();
    const track = this.settings.track || 'en';
    const schemeId = isValidTrackScheme(track, this.settings.schemeId)
      ? this.settings.schemeId
      : defaultSchemeForTrack(track);
    const activeBank = this._getActiveBank();
    const scopeSessions = this._sessionsForScope();
    const useV3 = track !== 'en' || Boolean(activeBank);

    let gen;
    if (mode === 'affix') {
      const seed = ((Date.now() ^ Math.floor(Math.random() * 0xffffffff)) >>> 0) || 1;
      gen = generateAffixRound({ seed, count: this.settings.len, impact: this.impactCache, sessions });
    } else if (useV3) {
      const v3Eng = this._buildV3Engine({
        track,
        schemeId,
        layout: this.settings.layout || 'qwerty',
        partitionId: activeBank?.sandbox ? activeBank.hash : '',
      });
      const manual = this._manual(mode);
      const seed = ((Date.now() ^ Math.floor(Math.random() * 0xffffffff)) >>> 0) || 1;
      gen = nextSessionV3(v3Eng, {
        mode,count:this.settings.len,
        strength: this.settings.focusStrength,
        bank: activeBank || undefined,
        seed,
        focus: manual && manual.length ? manual : undefined,
        autoSkipIndent: Boolean(this.settings.codeAutoSkipIndent),
      });
    } else if (mode === 'test') {
      gen = generateStandardTest();
    } else {
      // Pass the full history: the shared cache is keyed by it, and a filtered
      // list would evict the summaries of every other track.
      gen = generatePractice(mode, {
        sessions,
        settings: this.settings,
        aggregate: this.aggCache,
        cache: this.historyCache,
        impact: this.impactCache,
        lang: getLang(),
      });
    }

    const paceWpm =
      this.settings.paceOn && mode !== 'test'
        ? computeAutoPace(mode, this.settings, scopeSessions, this.summaries)
        : null;

    this._beginSession(gen, paceWpm);
    if(gen.warning&&activeBank)this._showToast(t(gen.bankId?'lex.skipped':'lex.fallback'));
  }

  startCustomSession(rawText, opts) {
    const track = this.settings.track || 'en';
    const schemeId = isValidTrackScheme(track, this.settings.schemeId)
      ? this.settings.schemeId
      : defaultSchemeForTrack(track);
    let gen;
    if(track==='code') {
      gen=this._customCode(rawText,schemeId);
    } else {
      gen=generateCustomSession(rawText,opts);
      gen.track='en';
      gen.schemeId='none';
    }
    if (gen.text.length < 10) return;
    if(track!==gen.track)this._updateSettings({track:'en',schemeId:'none',activeBankId:'',activeBankHash:''});
    this.customSessions.set(this._customSessionKey(), gen);
    this._updateSettings({ mode: 'custom' });
    this._refreshChrome();
    this._applyNextSettings();
  }

  _customCode(rawText,schemeId) {
    const prepared=prepareCodeText(rawText,Boolean(this.settings.codeAutoSkipIndent));
    return {mode:'custom',rawText,prepared,text:prepared.targetKeys,parts:'c'.repeat(prepared.targetKeys.length),
      track:'code',layout:this.settings.layout,schemeId,source:'temporary',probePlan:[],seed:0};
  }

  // A drill belongs to the round it came from, so it keeps that layout.
  startDrillSession(sourceRecord, sourceSummary) {
    if (sourceRecord?.mode === 'affix') return;
    const sessions = this.activeSessions();
    const srcTrack = sourceRecord?.track || 'en';
    if (srcTrack !== 'en' || Boolean(sourceRecord?.bankId)) {
      const gen=generateDrillV3(sourceRecord,sourceSummary);
      if(gen.text)this._beginSession(gen,null,gen.layout);
      return;
    }
    const gen = generateDrill(sourceRecord, sourceSummary, sourceRecord.mode, {
      sessions,
      aggregate: this.aggCache,
      cache: this.historyCache,
      impact: this.impactCache,
      lang: getLang(),
    });
    this._beginSession(gen, null, sourceRecord.layout || 'qwerty');
  }

  restartCurrentSession() {
    if (!this.engine.generated) {
      this.startNewSession();
      return;
    }
    const { layout, pace } = this.engine.record;
    this._beginSession(this.engine.generated, pace, layout, this.practiceView.hasPendingChanges);
  }

  _addRecord(rec) {
    this.activeSessions().push(rec);
    this._rebuildCaches();
    this._refreshChrome();
    if (this.currentSessionOrigin === 'real') return this.repo.saveSession(rec);
  }

  _saveCustom(rec) {
    if (this.engine.state !== 'done' || this.engine.record !== rec || rec.mode !== 'custom' ||
        this.activeSessions().some(s => s.id === rec.id)) return false;
    // Failed writes remain in the repository retry queue with a visible storage banner.
    this._addRecord(rec);
    return true;
  }

  async _onSessionFinished() {
    this._setTypingFocusMode(false);
    if (this.engine.state !== 'done') return;
    const rec = this.engine.finalizeRecord();
    if (!rec) return;
    rec.utcOffsetMin = -new Date().getTimezoneOffset();
    if(this.activeSessions().some(s=>s.id===rec.id))return;
    this.practiceView.renderResult(rec, computeSummary(rec));
    if (rec.mode === 'custom') return;

    // New sessions can use the updated history even when storage is still busy.
    const id = rec.id;
    await this._addRecord(rec);
    if (this.engine.record?.id !== id || this.engine.state !== 'done') return;
    this._syncShuangpinKeyboard(rec);
    const recScope=recordScope(rec);
    const adaptiveNormal = this._sessionsForScope(recScope).filter((s) => isAdaptiveSession(s) && !s.drill).length;
    if (rec.cold && isAdaptiveSession(rec) && !rec.drill && adaptiveNormal === COLD_SESSIONS) {
      if (recScope.track !== 'en' || recScope.partitionId) {
        const v3Eng = this._buildV3Engine(recScope);
        const v3Impact = v3Eng.metrics.impact();
        const mode=rec.mode==='bigram'?'bigram':'letter';
        const picked=selectFocusV3Filtered(v3Impact,v3Eng.states,mode).slice(0,3);
        const mapped=picked.map(key=>({key,excess:unitExcess(v3Impact.units[key])}));
        if(mapped.length)this.practiceView.setColdReveal({record:rec,[mode==='letter'?'letters':'bigrams']:mapped});
      } else {
        const { impact } = this._englishModel(recScope.layout);
        const letters = rankImpact('letter', impact).slice(0, 3);
        const bigrams = rankImpact('bigram', impact).slice(0, 3);
        if (letters.length || bigrams.length) this.practiceView.setColdReveal({record:rec,letters,bigrams});
      }
    }
  }

  _rebuildEngineForModeSwitch() {
    this.engine = new TypingEngine();
    this.practiceView.engine = this.engine;
    this.startNewSession();
  }

  enterDemoMode() {
    const fixture = window.__WEAKKEY_DEMO_FIXTURE__;
    if (!fixture) return;
    const parsed = parseBackupJson(typeof fixture === 'string' ? fixture : JSON.stringify(fixture));
    if (!parsed.ok) return;
    this._clearToast();
    if (!this.demoMode) {
      this.realSettingsSnapshot = JSON.parse(JSON.stringify(this.settings));
      this.realCustomSnapshot = { sessions: new Map(this.customSessions), drafts: this.customDialog.drafts };
      this.realCustomDecksSnapshot = JSON.parse(JSON.stringify(this.customDecks || []));
      this.realRepoExtrasSnapshot = JSON.parse(JSON.stringify(this.repo.extras || {}));
      this.customSessions = new Map();
      this.customDialog.drafts = {};
    }
    this.demoMode = true;
    this.customDecks = [];
    this.repo.extras = { wordBanks: [], extensions: {}, clockWatermarks: {} };
    this.settings = {
      ...this.settings,
      mode: this.settings.mode === 'custom' ? 'letter' : this.settings.mode,
      track: 'en',
      schemeId: 'none',
      layout: 'qwerty',
      activeBankId: '',
    };
    const cloned = parsed.sessions.map((s) => ({ ...s }));
    if (cloned.length) {
      let maxEnd = 0;
      for (const s of cloned) {
        const lastTs = s.events && s.events.length ? (s.events[s.events.length - 1].ts || 0) : 0;
        const end = (s.startedAt || 0) + lastTs;
        if (end > maxEnd) maxEnd = end;
      }
      if (maxEnd > 0) {
        const targetEnd = Date.now() - 25 * 60 * 1000;
        const delta = targetEnd - maxEnd;
        for (const s of cloned) {
          if (typeof s.startedAt === 'number') {
            s.startedAt = Math.round(s.startedAt + delta);
          }
        }
      }
    }
    this.demoSessions = cloned;
    this._rebuildCaches();
    this._syncShuangpinKeyboard();
    this._refreshChrome();
    this._rebuildEngineForModeSwitch();
    if (this.view === 'stats') {
      this.statsView.render();
    }
  }

  exitDemoMode() {
    if (!this.demoMode) return;
    this._clearToast();
    this.demoMode = false;
    this.demoSessions = [];
    if (this.realCustomDecksSnapshot) {
      this.customDecks = JSON.parse(JSON.stringify(this.realCustomDecksSnapshot));
      this.realCustomDecksSnapshot = null;
    }
    if (this.realRepoExtrasSnapshot) {
      this.repo.extras = JSON.parse(JSON.stringify(this.realRepoExtrasSnapshot));
      this.realRepoExtrasSnapshot = null;
    }
    if (this.realSettingsSnapshot) {
      this.settings = this.realSettingsSnapshot;
      this.realSettingsSnapshot = null;
      this.customSessions = new Map(this.realCustomSnapshot?.sessions || []);
      this.customDialog.drafts = this.realCustomSnapshot?.drafts || {};
      this.realCustomSnapshot = null;
      setLanguage(this.settings.lang);
      this._applyTheme();
      this.keyboard.renderLayout(this.settings.layout);
      this.keyboard.setDisplayMode(this.settings.kbMode);
    }
    this._syncShuangpinKeyboard();
    this._rebuildCaches();
    this._refreshChrome();
    this._rebuildEngineForModeSwitch();
    if (this.view === 'stats') {
      this.statsView.render();
    }
  }

  _manualKey(mode,scope) {
    if(scope) return scope.track==='en'&&!scope.partitionId&&scope.layout==='qwerty'?'':focusScope(scope,mode,scope.partitionId);
    const b=this._getActiveBank();
    const partition=b?.sandbox?b.hash||b.id:'';
    return this.settings.track==='en'&&!partition&&this.settings.layout==='qwerty'?'':focusScope(this.settings,mode,partition);
  }
  _manual(mode,source) {
    const key=this._manualKey(mode,source);
    const list=key?this.settings.manualFocusByScope?.[key]:this.settings[mode==='letter'?'manualLetter':'manualBigram'];
    return (list||[]).filter(k=>validFocus(source?.track||this.settings.track,mode,k));
  }
  _setManual(scope,prop,keys) {
    this._updateSettings(scope?{manualFocusByScope:{...this.settings.manualFocusByScope,[scope]:keys}}:{[prop]:keys});
  }
  toggleManualFocus(mode, key,source) {
    const track=source?.track||this.settings.track;
    if(!validFocus(track,mode,key))return false;
    const label=formatV3UnitLabel(key,track);
    const prop = mode === 'letter' ? 'manualLetter' : 'manualBigram';
    const scope=this._manualKey(mode,source);
    const prev=this._manual(mode,source).slice();
    let next = prev.slice();
    let msg = '';

    const idx = next.indexOf(key);
    if (idx >= 0) {
      next.splice(idx, 1);
      msg = t('scatter.toast_removed', { k: label });
    } else if (next.length >= MAX_MANUAL_FOCUS) {
      const evicted = next.shift();
      next.push(key);
      msg = t('scatter.toast_evicted', { k: label, old: formatV3UnitLabel(evicted,track) });
    } else {
      next.push(key);
      msg = t('scatter.toast_added', { k: label });
    }

    this._setManual(scope,prop,next);
    if (this.view === 'stats') {
      if (this.statsView.refreshFocusState) this.statsView.refreshFocusState(mode);
      else this.statsView.render();
    }
    const originDemo = this.demoMode;
    this._showToast(msg, () => {
      if (this.demoMode !== originDemo) return;
      this._setManual(scope,prop,prev);
      if (this.view === 'stats') {
        if (this.statsView.refreshFocusState) this.statsView.refreshFocusState(mode);
        else this.statsView.render();
      }
      if (this._concernsRound(mode, source)) this._applyFocusChange();
    });
    if (this._concernsRound(mode, source)) this._applyFocusChange();
  }

  clearManualFocus(mode, source) {
    const prop = mode === 'letter' ? 'manualLetter' : 'manualBigram';
    const scope = this._manualKey(mode, source);
    const prev = this._manual(mode, source).slice();
    if (!prev.length) return;
    this._setManual(scope,prop,[]);
    if (this.view === 'stats') {
      if (this.statsView.refreshFocusState) this.statsView.refreshFocusState(mode);
      else this.statsView.render();
    }
    if (this._concernsRound(mode, source)) this._applyFocusChange();
  }

  // Pins of another mode, track, layout or deck do not touch the round on screen.
  _concernsRound(mode, source) {
    const { record } = this.engine;
    return record?.mode === mode && (!source || this._manualKey(mode, source) === this._manualKey(mode, recordScope(record)));
  }

  _setTypingFocusMode(active) {
    const on = Boolean(active && this.settings.focusFade && this.view === 'practice');
    this.dom.toolbar.classList.toggle('typing-fade', on);
  }

  _getBackupExtras() {
    if (this.demoMode) return { wordBanks: [], extensions: {}, clockWatermarks: {} };
    return {
      wordBanks: this.customDecks.slice(),
      extensions: this.repo.extras?.extensions ? { ...this.repo.extras.extensions } : {},
      clockWatermarks: this.repo.extras?.clockWatermarks ? { ...this.repo.extras.clockWatermarks } : {},
    };
  }

  _exportQuickBackup() {
    const sessions = this.activeSessions();
    if (!sessions.length&&!this.customDecks.length) return;
    let files;
    try {
      files = buildBackup(sessions, this.settings, window.__WEAKKEY_VERSION__ || '3.0.0', this._getBackupExtras());
    } catch (e) {
      this._showToast(e.message);
      return;
    }
    if (files.length > 1) {
      this.dataDialog.open();
      this.dataDialog.offerVolumes(files);
      return;
    }
    saveBackupFile(files[0]);
    if (!this.demoMode) {
      this._updateSettings({ backupTs: Date.now(), backupDirty: false });
      this._refreshChrome();
    }
    this._showToast(t('data.backup_started'));
  }

  _renderStorageBanner(pendingCount) {
    const banner = this.dom.storageBanner;
    const alertReason = this.storageAlertReason || (this.repo.unavailable ? 'unavailable' : null);
    if ((!pendingCount && !alertReason) || this.demoMode) {
      banner.hidden = true;
      return;
    }
    banner.hidden = false;
    banner.replaceChildren();
    const span = document.createElement('span');
    if (pendingCount > 0) {
      span.textContent = t('practice.storage_warn', { n: pendingCount });
    } else if (alertReason === 'blocked') {
      span.textContent = t('storage.blocked');
    } else if (alertReason === 'version_change') {
      span.textContent = t('storage.version_change');
    } else {
      span.textContent = t('storage.unavailable');
    }
    const actRow = document.createElement('div');
    actRow.className = 'row2';
    const btnExport = document.createElement('button');
    btnExport.type = 'button';
    btnExport.className = 'btn btn-sm primary';
    btnExport.textContent = t('practice.export_backup');
    btnExport.addEventListener('click', () => this._exportQuickBackup());
    actRow.appendChild(btnExport);
    if (pendingCount > 0) {
      const btnRetry = document.createElement('button');
      btnRetry.type = 'button';
      btnRetry.className = 'btn btn-sm';
      btnRetry.textContent = t('practice.retry_save');
      btnRetry.addEventListener('click', () => this.repo.retryPending());
      actRow.appendChild(btnRetry);
    }
    banner.appendChild(span);
    banner.appendChild(actRow);
  }

  _showImeWarning() {
    this.dom.imeBanner.hidden = false;
    this.dom.imeBanner.textContent = t('practice.ime_warn');
  }

  _hideImeWarning() {
    this.dom.imeBanner.hidden = !this.capsWarning;
    if (this.capsWarning) this.dom.imeBanner.textContent = t('practice.caps_warn');
  }

  // Browsers report the lock only with an input event, so it follows the last key. The banner waits
  // until the lock blocks a key: macOS turns the lock on for a moment when Caps Lock switches the
  // input source, and warning right away would flash.
  _syncCapsLock(ev) {
    const on = ev.getModifierState?.('CapsLock') === true;
    if (on === Boolean(this.capsLock)) return;
    this.capsLock = on;
    if (on || !this.capsWarning) return;
    this.capsWarning = false;
    this._hideImeWarning();
  }

  _showTip(ev, text) {
    const tip = this.dom.tooltip;
    tip.textContent = text;
    tip.hidden = false;
    const x = Math.min(window.innerWidth - 260, ev.clientX + 12);
    const y = Math.min(window.innerHeight - 80, ev.clientY + 12);
    tip.style.left = `${Math.max(8, x)}px`;
    tip.style.top = `${Math.max(8, y)}px`;
  }

  _hideTip() {
    this.dom.tooltip.hidden = true;
  }

  _clearToast() {
    if (this.toastTimer != null) {
      clearTimeout(this.toastTimer);
      this.toastTimer = null;
    }
    if (this.dom && this.dom.toast) {
      this.dom.toast.hidden = true;
      this.dom.toast.replaceChildren();
    }
  }

  _showToast(message, onUndo = null) {
    this._clearToast();
    const el = this.dom.toast;
    const span = document.createElement('span');
    span.textContent = message;
    el.appendChild(span);
    if (onUndo) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'btn btn-sm';
      btn.textContent = t('scatter.undo');
      btn.addEventListener('click', () => {
        this._clearToast();
        onUndo();
      });
      el.appendChild(btn);
    }
    el.hidden = false;
    this.toastTimer = setTimeout(() => {
      this._clearToast();
    }, 2500);
  }

  _startTickLoop() {
    if (this.tickTimer != null) clearInterval(this.tickTimer);
    this.tickTimer = setInterval(() => {
      if(this.engine.state!=='running')return;
      if (this.engine.checkTestTimeout()) {
        if (this.engine.state === 'done') {
          this._onSessionFinished();
        } else {
          this._discardShortTest();
        }
        return;
      }
      if(this.view==='practice')this.practiceView.tickMetrics();
    }, 100);
  }

  // Settings may have changed during the minute, so the next test is made from scratch.
  _discardShortTest() {
    this.startNewSession();
    this._showToast(t('practice.test_too_short'));
  }

  _anyDialogOpen() {
    return (
      this.dom.detailDialog.open ||
      this.dom.dataDialog.open ||
      this.dom.customDialog.open ||
      Boolean(this.dom.lexiconDialog?.open)
    );
  }

  _bindEvents() {
    this.dom.brandHome.addEventListener('click', () => {
      this.dom.brandHome.blur();
      this.setView('practice');
    });
    this.dom.bExitDemo.addEventListener('click', () => this.exitDemoMode());

    this.dom.customDialog.addEventListener('close', () => {
      // The mode persists but the private text does not, and every scheme has its own. Cancel returns to practice.
      if (this.settings.mode === 'custom' && !this._savedCustom()) {
        this._updateSettings({ mode: 'letter' });
        this._refreshChrome();
        this.startNewSession();
      }
    });

    this.dom.selMode.addEventListener('change', () => {
      const nextMode = this.dom.selMode.value;
      this.dom.selMode.blur();
      if (nextMode === 'custom') {
        this.customDialog.open();
        this.dom.selMode.value = this.settings.mode;
        return;
      }
      this._updateSettings({ mode: nextMode });
      this._refreshChrome();
      this._applyNextSettings();
    });

    this.dom.inpLen.addEventListener('change', () => {
      const val = Math.max(10, Math.min(200, Math.round(Number(this.dom.inpLen.value) || 40)));
      this._updateSettings({ len: val });
      this.dom.inpLen.value = String(val);
      this._applyNextSettings();
    });

    this.dom.selTarget.addEventListener('change', () => {
      const val = Math.max(90, Math.min(99, Math.round(Number(this.dom.selTarget.value) || 96)));
      this._updateSettings({ targetAcc: val });
    });

    this.dom.bRestart.addEventListener('click', () => this.restartCurrentSession());
    this.dom.bNext.addEventListener('click', () => this.startNewSession());

    const positionDisplayMenu = () => {
      const rect = this.dom.bDisp.getBoundingClientRect();
      const menuW = this.dom.dispMenu.offsetWidth || 340;
      const topPx = Math.max(8, Math.round(rect.bottom + 6));
      const vw = typeof window !== 'undefined' && Number.isFinite(window.innerWidth) ? window.innerWidth : 1280;
      const vhUnit = typeof CSS !== 'undefined' && CSS.supports && CSS.supports('max-height', '100dvh') ? '100dvh' : '100vh';
      this.dom.dispMenu.style.top = `${topPx}px`;
      this.dom.dispMenu.style.left = `${Math.max(8, Math.min(vw - menuW - 8, rect.left))}px`;
      this.dom.dispMenu.style.maxHeight = `calc(${vhUnit} - ${topPx}px - 8px)`;
    };

    this.dom.bDisp.addEventListener('click', (ev) => {
      ev.stopPropagation();
      const willOpen = this.dom.dispMenu.hidden;
      this.dom.dispMenu.hidden = !willOpen;
      this.dom.bDisp.setAttribute('aria-expanded', String(willOpen));
      if (willOpen) {
        positionDisplayMenu();
        focusFirst(this.dom.dispMenu);
      }
    });

    window.addEventListener('resize', () => {
      if (!this.dom.dispMenu.hidden) {
        positionDisplayMenu();
      }
    });

    document.addEventListener('click', (ev) => {
      const path = ev.composedPath ? ev.composedPath() : [];
      if (
        !this.dom.dispMenu.hidden &&
        !path.includes(this.dom.dispMenu) &&
        !path.includes(this.dom.bDisp)
      ) {
        this._closeDisplayMenu();
      }
    });

    this.dom.bNavPractice.addEventListener('click', () => {
      this.setView('practice');
    });

    this.dom.bNavStats.addEventListener('click', () => {
      this.setView('stats');
    });

    this.dom.bData.addEventListener('click', () => {
      this.dataDialog.open();
    });

    window.addEventListener('mousemove', () => {
      this._setTypingFocusMode(false);
    });

    window.addEventListener('compositionstart', () => {
      if (this.view === 'practice' && !this._anyDialogOpen()) {
        this._showImeWarning();
      }
    });

    window.addEventListener('compositionend', () => {
      this._hideImeWarning();
    });

    let shiftSide='Unknown';
    window.addEventListener('keyup',ev=>{
      if(ev.key==='Shift') shiftSide='Unknown';
      this._syncCapsLock(ev);
    });
    window.addEventListener('blur',()=>{shiftSide='Unknown';});
    document.addEventListener('visibilitychange',()=>{if(document.hidden) shiftSide='Unknown';});
    window.addEventListener('keydown', (ev) => {
      this._syncCapsLock(ev);
      if(ev.key==='Shift') shiftSide=ev.code==='ShiftLeft'?'L':ev.code==='ShiftRight'?'R':'Unknown';
      if (this._anyDialogOpen()) return;
      const tag = ev.target?.tagName;
      const editing = ['INPUT', 'SELECT', 'TEXTAREA'].includes(tag) || ev.target?.isContentEditable;
      if (ev.isComposing || ev.keyCode === 229 || ev.key === 'Process') {
        if (!editing && this.view === 'practice') this._showImeWarning();
        return;
      }
      if (ev.repeat && !editing && this.view === 'practice' &&
          (ev.key.length === 1 || ['Escape', 'Enter', 'Backspace'].includes(ev.key))) {
        ev.preventDefault();
        return;
      }

      if (ev.key === 'Escape') {
        if (this.deckPicker && this.deckPicker.isOpen()) {
          ev.preventDefault();
          this.deckPicker.close(true);
          return;
        }
        if (!this.dom.dispMenu.hidden) {
          ev.preventDefault();
          this._closeDisplayMenu(true);
          return;
        }
        if (this.view === 'stats') {
          ev.preventDefault();
          this.setView('practice');
          return;
        }
        if (this.view === 'practice') {
          ev.preventDefault();
          this.restartCurrentSession();
        }
        return;
      }

      if (this.view !== 'practice') return;
      if (ev.metaKey || ev.ctrlKey || ev.altKey) return;

      if (editing || ev.defaultPrevented) return;
      const control = ev.target?.closest?.('button, a, [role="switch"], [role="button"]');
      if ((control || ['BUTTON', 'A'].includes(tag)) && ['Tab', 'Enter', ' '].includes(ev.key)) return;

      if (ev.key === 'Tab') {
        ev.preventDefault();
        if (ev.repeat) return; // A held key is one press.
        // Tab is an indent reflex in code. Do not throw away a running round on one press.
        if (this.engine.state === 'running' && this.engine.record.track === 'code' &&
            this.tabArmedAt !== this.engine.record.events.length) {
          this.tabArmedAt = this.engine.record.events.length;
          this._showToast(t('practice.tab_again'));
          return;
        }
        this.startNewSession();
        return;
      }

      if (ev.key === 'Enter' && this.engine.state === 'done') {
        if (this.engine.canAdvanceAfterDone()) {
          ev.preventDefault();
          this.startNewSession();
        }
        return;
      }

      if (ev.key === 'Backspace') {
        ev.preventDefault();
        const out = this.engine.handleBackspace();
        if (out.finished) {
          if (out.discardedTooShort) {
            this._discardShortTest();
          } else {
            this._onSessionFinished();
          }
        } else if (out.accepted) {
          this.practiceView.updateLive();
        }
        return;
      }

      const codeTrack=this.engine.record?.track==='code';
      if (ev.key.length === 1 || (codeTrack&&ev.key==='Enter')) {
        // An inverted letter case is the lock, not a typing error.
        if (this.capsLock && /^[a-z ]$/i.test(ev.key)) {
          this.capsWarning = true;
          this._hideImeWarning();
          ev.preventDefault();
          return;
        }
        const code = ev.key.charCodeAt(0);
        if (code > 126) {
          this._showImeWarning();
          return;
        }
        this._hideImeWarning();
        ev.preventDefault();
        const out = this.engine.handlePrintableKey(ev.key==='Enter'?'\n':ev.key,codeTrack&&ev.shiftKey?shiftSide:undefined);
        if (out.accepted) {
          if (control) this.dom.textCanvas.focus({ preventScroll: true });
          this._setTypingFocusMode(true);
          this.keyboard.flashKey(ev.key, out.correct);
          if (!out.finished) this.practiceView.updateLive(!out.correct);
        }
        if (out.finished) {
          if (out.discardedTooShort) {
            this._discardShortTest();
          } else {
            this._onSessionFinished();
          }
        }
      }
    });
  }
}

export function bootWeakKey() {
  const app = new WeakKeyApp();
  app.init();
  return app;
}

if (typeof window !== 'undefined' && typeof document !== 'undefined') {
  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', () => bootWeakKey());
  } else {
    bootWeakKey();
  }
}
