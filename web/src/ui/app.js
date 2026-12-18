import {
  COLD_SESSIONS,
  LAYOUT_IDS,
  MAX_MANUAL_FOCUS,
  isAdaptiveSession,
} from '../core/constants.js';
import {
  aggregate,
  computeImpact,
  computeSummary,
} from '../core/metrics_engine.js';
import { computeAutoPace, rankImpact, selectAutoFocus } from '../core/adaptive_engine.js';
import {
  generateCustomSession,
  generateDrill,
  generatePractice,
  generateStandardTest,
} from '../core/session_gen.js';
import { TypingEngine } from '../core/typing_engine.js';
import { IdbRepo } from '../storage/idb_repo.js';
import { loadSettings, saveSettings } from '../storage/settings.js';
import { exportBackupJson, parseBackupJson } from '../storage/backup_codec.js';
import { getLang, setLanguage, t } from '../i18n/index.js';
import { KeyboardWidget } from './keyboard_widget.js';
import { PracticeView } from './practice_view.js';
import { StatsView } from './stats_view.js';
import { DetailDialog } from './detail_dialog.js';
import { DataDialog } from './data_dialog.js';
import { CustomTextDialog } from './custom_text_dialog.js';

export class WeakKeyApp {
  constructor() {
    this.repo = new IdbRepo();
    this.settings = loadSettings();
    this.engine = new TypingEngine();

    this.realSessions = [];
    this.demoMode = false;
    this.demoSessions = [];
    this.realSettingsSnapshot = null;
    this.currentSessionOrigin = 'real';
    this.currentCustomSaveHistory = false;

    this.summaries = new Map();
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
    });

    this.detailDialog = new DetailDialog(this.dom.detailDialog, {
      getSessions: () => this.activeSessions(),
      getImpact: () => this.impactCache,
      getManualList: (mode) =>
        mode === 'letter' ? this.settings.manualLetter : this.settings.manualBigram,
      onTogglePin: (mode, key) => {
        this.toggleManualFocus(mode, key);
      },
    });

    this.dataDialog = new DataDialog(this.dom.dataDialog, {
      getSessions: () => this.activeSessions(),
      getSettings: () => this.settings,
      getSummaries: () => this.summaries,
      getAggregate: () => this.aggCache,
      getImpact: () => this.impactCache,
      getAppVersion: () => window.__WEAKKEY_VERSION__ || '2.0.0',
      getPendingCount: () => this.repo.getPendingCount(),
      isDemoMode: () => this.demoMode,
      onImportAtomic: async (records) => {
        if (this.demoMode) {
          return { inserted: [], skippedDuplicate: records.length };
        }
        const existingIds = new Set(this.realSessions.map((s) => s.id));
        const res = await this.repo.importSessionsAtomic(records, existingIds);
        if (res.inserted && res.inserted.length) {
          this.realSessions.push(...res.inserted);
          this.realSessions.sort((a, b) => {
            const ta = a.startedAt || 0;
            const tb = b.startedAt || 0;
            if (ta !== tb) return ta - tb;
            return String(a.id || '') < String(b.id || '') ? -1 : String(a.id || '') > String(b.id || '') ? 1 : 0;
          });
          this._rebuildCaches();
          this._refreshChrome();
          if (this.view === 'stats') this.statsView.render();
        }
        return res;
      },
      onBackupCompleted: () => {
        this._updateSettings({ backupTs: Date.now() });
        this._refreshChrome();
      },
      onClearAll: async () => {
        if (this.demoMode) return;
        await this.repo.clearAll();
        this.realSessions = [];
        this._updateSettings({ backupTs: 0, coldRevealShown: false });
        this._rebuildCaches();
        this._refreshChrome();
        this.startNewSession();
        if (this.view === 'stats') this.statsView.render();
      },
    });

    this.customDialog = new CustomTextDialog(this.dom.customDialog, {
      getSettings: () => this.settings,
      onUpdateSettings: (patch) => this._updateSettings(patch),
      onStartCustom: (rawText, opts) => {
        this.startCustomSession(rawText, opts);
      },
    });

    this.practiceView = new PracticeView(this.dom, {
      engine: this.engine,
      keyboard: this.keyboard,
      getSettings: () => this.settings,
      getAdaptiveCount: () => this.activeSessions().filter((s) => isAdaptiveSession(s) && !s.drill).length,
      onOpenDetail: (isLetter, key) => this.detailDialog.open(isLetter, key),
      onClearManual: (mode) => this.clearManualFocus(mode),
      onApplyPending: () => this.startNewSession(),
      onStartDrill: (rec, sum) => this.startDrillSession(rec, sum),
      onRestart: () => this.restartCurrentSession(),
      onNext: () => this.startNewSession(),
      onDismissColdReveal: () => this._updateSettings({ coldRevealShown: true }),
      onToggleSessionHeatmap: (rec) => this._updateSessionHeatmap(rec),
      showTip: (ev, text) => this._showTip(ev, text),
      hideTip: () => this._hideTip(),
    });

    this.statsView = new StatsView(this.dom.statsView, {
      getSessions: () => this.activeSessions(),
      getSummaries: () => this.summaries,
      getSettings: () => this.settings,
      getActiveFocus: (mode) => this._getActiveFocus(mode),
      isDemoMode: () => this.demoMode,
      onUpdateSettings: (patch) => this._updateSettings(patch),
      onTogglePin: (mode, key) => this.toggleManualFocus(mode, key),
      onClearPins: (mode) => this.clearManualFocus(mode),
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
  }

  _bindDom() {
    const $ = (id) => document.getElementById(id);
    return {
      demoBanner: $('demoBanner'),
      demoBannerText: $('demoBannerText'),
      bExitDemo: $('bExitDemo'),
      toolbar: $('toolbar'),
      brandHome: $('brandHome'),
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
    try {
      this.realSessions = await this.repo.loadAllSessions();
    } catch {
      this.realSessions = [];
    }

    this._rebuildCaches();
    this._bindEvents();
    this.keyboard.renderLayout(this.settings.layout);
    this.keyboard.setDisplayMode(this.settings.kbMode);
    this._refreshChrome();
    this.startNewSession();
    this._startTickLoop();
  }

  _updateSettings(patch) {
    this.settings = { ...this.settings, ...patch };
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
    this.summaries = new Map();
    for (const s of list) {
      this.summaries.set(s.id, computeSummary(s));
    }
    this.aggCache = aggregate(list);
    this.impactCache = computeImpact(list);
    this._updateKeyboardHeatmap();
  }

  _updateKeyboardHeatmap() {
    const focusSet = new Set(
      this.engine.record && this.engine.record.mode === 'letter' ? this.engine.record.focus || [] : []
    );
    this.keyboard.updateHeatmap(this.settings.heatMode, this.aggCache, focusSet);
  }

  _updateSessionHeatmap(record) {
    if (!record) {
      this._updateKeyboardHeatmap();
      return;
    }
    const mode = this.settings.heatMode === 'off' ? 'lat' : this.settings.heatMode;
    const focusSet = new Set(record.mode === 'letter' ? record.focus || [] : []);
    this.keyboard.updateHeatmap(mode, aggregate([record]), focusSet);
  }

  _getActiveFocus(mode) {
    const manual = mode === 'letter' ? this.settings.manualLetter : this.settings.manualBigram;
    if (manual && manual.length) return manual.slice();
    const sessions = this.activeSessions();
    const adaptiveNormal = sessions.filter((s) => isAdaptiveSession(s) && !s.drill).length;
    if (adaptiveNormal < COLD_SESSIONS) return [];
    return selectAutoFocus(mode, sessions, this.impactCache);
  }

  async deleteSessionById(id, nextSel) {
    if (this.demoMode || !id) return;
    await this.repo.deleteSession(id);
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
    for (const m of ['letter', 'bigram', 'test', 'custom']) {
      const opt = document.createElement('option');
      opt.value = m;
      opt.textContent = t(`mode.${m}`);
      opt.selected = this.settings.mode === m;
      sel.appendChild(opt);
    }

    this.dom.wrapLen.hidden = this.settings.mode === 'test' || this.settings.mode === 'custom';
    this.dom.inpLen.value = String(this.settings.len);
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
    this.dom.bNavPractice.setAttribute('aria-selected', String(this.view === 'practice'));
    this.dom.bNavStats.setAttribute('aria-selected', String(this.view === 'stats'));

    this.dom.bData.textContent = t('nav.data');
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

  _renderDisplayMenu() {
    const menu = this.dom.dispMenu;
    menu.replaceChildren();

    const addSwitch = (lblKey, checked, onToggle) => {
      const row = document.createElement('div');
      row.className = 'mrow';
      const lbl = document.createElement('span');
      lbl.textContent = t(lblKey);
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
      row.appendChild(lbl);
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

    // 1. Highlight focus
    addSwitch('disp.highlight_focus', this.settings.highlightFocus, (next) => {
      this._updateSettings({ highlightFocus: next });
      this.practiceView._buildTextCanvas();
      this.practiceView.updateLive();
    });

    // 2. Lookahead
    addSwitch('disp.lookahead', this.settings.lookahead, (next) => {
      this._updateSettings({ lookahead: next });
      this.practiceView.updateLive();
    });

    // 3. Pacer switch + speed stepper
    addSwitch('disp.pace', this.settings.paceOn, (next) => {
      this._updateSettings({ paceOn: next });
      if (this.engine.state === 'ready') {
        this.startNewSession();
      } else {
        if (this.engine.state === 'running') {
          this.practiceView.setPendingChanges(true);
        }
        this.practiceView.renderStatusHeader();
        this.practiceView.updateLive();
      }
    });

    if (this.settings.paceOn) {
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
        if (this.engine.state === 'ready') {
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

    // 4. Screen keyboard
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

    // 5. Keyboard layout
    addGroup(
      'layout.label',
      LAYOUT_IDS.map((id) => [id, `layout.${id.replace('-', '_')}`]),
      this.settings.layout,
      (v) => {
        this._updateSettings({ layout: v });
        this.keyboard.renderLayout(v);
        this._updateKeyboardHeatmap();
        if (this.engine.state === 'ready') {
          this.startNewSession();
        } else {
          this.practiceView.setPendingChanges(true);
        }
      }
    );

    // 6. Heatmap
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

    // 7. Theme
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

    // 8. Language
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

    // 9. Focus fade
    addSwitch('disp.focus_fade', this.settings.focusFade, (next) => {
      this._updateSettings({ focusFade: next });
      if (!next) this._setTypingFocusMode(false);
    });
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
    this.dom.dispMenu.hidden = true;
    this.dom.bDisp.setAttribute('aria-expanded', 'false');
    this._setTypingFocusMode(false);
    this._refreshChrome();
    if (nextView === 'stats') {
      this.statsView.render();
    }
  }

  startNewSession() {
    const mode = this.settings.mode;
    if (mode === 'custom') {
      this.customDialog.open();
      return;
    }

    const sessions = this.activeSessions();
    let gen;
    if (mode === 'test') {
      gen = generateStandardTest();
    } else {
      gen = generatePractice(mode, {
        sessions,
        settings: this.settings,
        aggregate: this.aggCache,
        impact: this.impactCache,
        lang: getLang(),
      });
    }

    const paceWpm =
      this.settings.paceOn && mode !== 'test'
        ? computeAutoPace(mode, this.settings, sessions, this.summaries)
        : null;

    this.currentSessionOrigin = this.demoMode ? 'demo' : 'real';
    this.currentCustomSaveHistory = false;
    this.engine.startNewSession(gen, paceWpm, this.settings.layout);
    this._setTypingFocusMode(false);
    this.practiceView.setPendingChanges(false);
    this.practiceView.renderSession();
    this._updateKeyboardHeatmap();
  }

  startCustomSession(rawText, opts) {
    const gen = generateCustomSession(rawText, opts);
    if (!gen.text) return;
    this.currentSessionOrigin = this.demoMode ? 'demo' : 'real';
    this.currentCustomSaveHistory = Boolean(opts && opts.saveHistory);
    this.engine.startNewSession(gen, null, this.settings.layout);
    this._setTypingFocusMode(false);
    this.practiceView.setPendingChanges(false);
    this.practiceView.renderSession();
    this._updateKeyboardHeatmap();
  }

  startDrillSession(sourceRecord, sourceSummary) {
    const sessions = this.activeSessions();
    const gen = generateDrill(sourceRecord, sourceSummary, sourceRecord.mode, {
      sessions,
      aggregate: this.aggCache,
      impact: this.impactCache,
      lang: getLang(),
    });
    this.currentSessionOrigin = this.demoMode ? 'demo' : 'real';
    this.currentCustomSaveHistory = false;
    this.engine.startNewSession(gen, null, this.settings.layout);
    this._setTypingFocusMode(false);
    this.practiceView.setPendingChanges(false);
    this.practiceView.renderSession();
    this._updateKeyboardHeatmap();
  }

  restartCurrentSession() {
    if (!this.engine.generated) {
      this.startNewSession();
      return;
    }
    this.currentSessionOrigin = this.demoMode ? 'demo' : 'real';
    const gen = this.engine.generated;
    const pace =
      this.settings.paceOn && gen.mode !== 'test' && gen.mode !== 'custom' && !gen.drill
        ? computeAutoPace(gen.mode, this.settings, this.activeSessions(), this.summaries)
        : null;
    const layout = (this.engine.record && this.engine.record.layout) || this.settings.layout;
    this.engine.startNewSession(gen, pace, layout);
    this._setTypingFocusMode(false);
    this.practiceView.setPendingChanges(false);
    this.practiceView.renderSession();
  }

  async _onSessionFinished() {
    this._setTypingFocusMode(false);
    if (this.engine.state !== 'done') return;
    const rec = this.engine.finalizeRecord();
    if (!rec) return;

    const origin = this.currentSessionOrigin;
    const shouldSave = rec.mode !== 'custom' || this.currentCustomSaveHistory;
    const summary = computeSummary(rec);

    if (shouldSave) {
      if (origin === 'demo') {
        if (this.demoMode) {
          this.demoSessions.push(rec);
        }
      } else if (origin === 'real') {
        this.realSessions.push(rec);
        await this.repo.saveSession(rec);
      }
      this._rebuildCaches();
      this._refreshChrome();

      // Cold-start 3rd-session reveal card
      const adaptiveNormal = this.activeSessions().filter((s) => isAdaptiveSession(s) && !s.drill).length;
      if (!this.settings.coldRevealShown && adaptiveNormal === COLD_SESSIONS) {
        const letters = rankImpact('letter', this.impactCache).slice(0, 3);
        const bigrams = rankImpact('bigram', this.impactCache).slice(0, 3);
        if (letters.length || bigrams.length) {
          this.practiceView.setColdReveal({ letters, bigrams });
        }
      }
    }

    this.practiceView.renderResult(rec, summary);
  }

  _rebuildEngineForModeSwitch() {
    this.engine = new TypingEngine();
    this.practiceView.engine = this.engine;
    this.currentSessionOrigin = this.demoMode ? 'demo' : 'real';
    this.currentCustomSaveHistory = false;
    if (this.settings.mode === 'custom' && this.view === 'stats') {
      const gen = generatePractice('letter', {
        sessions: this.activeSessions(),
        settings: this.settings,
        aggregate: this.aggCache,
        impact: this.impactCache,
        lang: getLang(),
      });
      this.engine.startNewSession(gen, null, this.settings.layout);
      this.practiceView.renderSession();
    } else {
      this.startNewSession();
    }
  }

  enterDemoMode() {
    const fixture = window.__WEAKKEY_DEMO_FIXTURE__;
    if (!fixture) return;
    const parsed = parseBackupJson(typeof fixture === 'string' ? fixture : JSON.stringify(fixture));
    if (!parsed.ok) return;
    this._clearToast();
    if (!this.demoMode) {
      this.realSettingsSnapshot = JSON.parse(JSON.stringify(this.settings));
    }
    this.demoMode = true;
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
    if (this.realSettingsSnapshot) {
      this.settings = this.realSettingsSnapshot;
      this.realSettingsSnapshot = null;
      setLanguage(this.settings.lang);
      this._applyTheme();
      this.keyboard.renderLayout(this.settings.layout);
      this.keyboard.setDisplayMode(this.settings.kbMode);
    }
    this._rebuildCaches();
    this._refreshChrome();
    this._rebuildEngineForModeSwitch();
    if (this.view === 'stats') {
      this.statsView.render();
    }
  }

  toggleManualFocus(mode, key) {
    const prop = mode === 'letter' ? 'manualLetter' : 'manualBigram';
    const prev = this.settings[prop].slice();
    let next = prev.slice();
    let msg = '';

    const idx = next.indexOf(key);
    if (idx >= 0) {
      next.splice(idx, 1);
      msg = t('scatter.toast_removed', { k: key });
    } else if (next.length >= MAX_MANUAL_FOCUS) {
      const evicted = next.shift();
      next.push(key);
      msg = t('scatter.toast_evicted', { k: key, old: evicted });
    } else {
      next.push(key);
      msg = t('scatter.toast_added', { k: key });
    }

    this._updateSettings({ [prop]: next });
    if (this.view === 'stats') {
      if (this.statsView.refreshFocusState) this.statsView.refreshFocusState(mode);
      else this.statsView.render();
    }
    const originDemo = this.demoMode;
    this._showToast(msg, () => {
      if (this.demoMode !== originDemo) return;
      this._updateSettings({ [prop]: prev });
      if (this.view === 'stats') {
        if (this.statsView.refreshFocusState) this.statsView.refreshFocusState(mode);
        else this.statsView.render();
      } else if (this.engine.state === 'ready') {
        this.startNewSession();
      } else if (this.engine.state === 'running') {
        this.practiceView.setPendingChanges(true);
      }
    });

    if (this.engine.state === 'running') {
      this.practiceView.setPendingChanges(true);
    } else if (this.view === 'practice') {
      this.startNewSession();
    }
  }

  clearManualFocus(mode) {
    const prop = mode === 'letter' ? 'manualLetter' : 'manualBigram';
    const prev = this.settings[prop].slice();
    if (!prev.length) return;
    this._updateSettings({ [prop]: [] });
    if (this.view === 'stats') {
      if (this.statsView.refreshFocusState) this.statsView.refreshFocusState(mode);
      else this.statsView.render();
    }
    if (this.engine.state === 'running') {
      this.practiceView.setPendingChanges(true);
    } else if (this.view === 'practice') {
      this.startNewSession();
    }
  }

  _setTypingFocusMode(active) {
    const on = Boolean(active && this.settings.focusFade && this.view === 'practice');
    this.dom.toolbar.classList.toggle('typing-fade', on);
  }

  _exportQuickBackup() {
    const sessions = this.activeSessions();
    if (!sessions.length) return;
    const json = exportBackupJson(sessions, this.settings, window.__WEAKKEY_VERSION__ || '2.0.0');
    const dateStr = new Date().toISOString().slice(0, 10);
    const blob = new Blob([json], { type: 'application/json' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = `weakkey-backup-${dateStr}.json`;
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
    if (!this.demoMode) {
      this._updateSettings({ backupTs: Date.now() });
      this._refreshChrome();
    }
    this._showToast(t('data.backup_started'));
  }

  _renderStorageBanner(pendingCount) {
    const banner = this.dom.storageBanner;
    if (!pendingCount || this.demoMode) {
      banner.hidden = true;
      return;
    }
    banner.hidden = false;
    banner.replaceChildren();
    const span = document.createElement('span');
    span.textContent = t('practice.storage_warn', { n: pendingCount });
    const actRow = document.createElement('div');
    actRow.className = 'row2';
    const btnExport = document.createElement('button');
    btnExport.type = 'button';
    btnExport.className = 'btn btn-sm primary';
    btnExport.textContent = t('practice.export_backup');
    btnExport.addEventListener('click', () => this._exportQuickBackup());
    const btnRetry = document.createElement('button');
    btnRetry.type = 'button';
    btnRetry.className = 'btn btn-sm';
    btnRetry.textContent = t('practice.retry_save');
    btnRetry.addEventListener('click', () => this.repo.retryPending());
    actRow.appendChild(btnExport);
    actRow.appendChild(btnRetry);
    banner.appendChild(span);
    banner.appendChild(actRow);
  }

  _showImeWarning() {
    this.dom.imeBanner.hidden = false;
    this.dom.imeBanner.textContent = t('practice.ime_warn');
  }

  _hideImeWarning() {
    this.dom.imeBanner.hidden = true;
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
      if (this.view !== 'practice' || this.engine.state !== 'running') return;
      if (this.engine.checkTestTimeout()) {
        if (this.engine.state === 'done') {
          this._onSessionFinished();
        } else {
          this._setTypingFocusMode(false);
          this.practiceView.renderSession();
          this._showToast(t('practice.test_too_short'));
        }
        return;
      }
      this.practiceView.updateLive();
    }, 100);
  }

  _anyDialogOpen() {
    return (
      this.dom.detailDialog.open ||
      this.dom.dataDialog.open ||
      this.dom.customDialog.open
    );
  }

  _bindEvents() {
    this.dom.brandHome.addEventListener('click', () => {
      this.dom.brandHome.blur();
      this.setView('practice');
    });
    this.dom.bExitDemo.addEventListener('click', () => this.exitDemoMode());

    this.dom.selMode.addEventListener('change', () => {
      const nextMode = this.dom.selMode.value;
      if (nextMode === 'custom') {
        this.customDialog.open();
        this.dom.selMode.value = this.settings.mode;
        return;
      }
      this._updateSettings({ mode: nextMode });
      this._refreshChrome();
      this.startNewSession();
    });

    this.dom.inpLen.addEventListener('change', () => {
      const val = Math.max(10, Math.min(200, Math.round(Number(this.dom.inpLen.value) || 40)));
      this._updateSettings({ len: val });
      this.dom.inpLen.value = String(val);
      if (this.engine.state === 'running') {
        this.practiceView.setPendingChanges(true);
      } else {
        this.startNewSession();
      }
    });

    this.dom.selTarget.addEventListener('change', () => {
      const val = Math.max(90, Math.min(99, Math.round(Number(this.dom.selTarget.value) || 96)));
      this._updateSettings({ targetAcc: val });
      if (this.engine.state === 'done' && this.engine.record) {
        this.practiceView.renderResult(this.engine.record, this.practiceView.lastSummary);
      }
    });

    this.dom.bRestart.addEventListener('click', () => this.restartCurrentSession());
    this.dom.bNext.addEventListener('click', () => this.startNewSession());

    this.dom.bDisp.addEventListener('click', (ev) => {
      ev.stopPropagation();
      const willOpen = this.dom.dispMenu.hidden;
      this.dom.dispMenu.hidden = !willOpen;
      this.dom.bDisp.setAttribute('aria-expanded', String(willOpen));
      if (willOpen) {
        const rect = this.dom.bDisp.getBoundingClientRect();
        const menuW = this.dom.dispMenu.offsetWidth || 340;
        this.dom.dispMenu.style.top = `${rect.bottom + 6}px`;
        this.dom.dispMenu.style.left = `${Math.max(8, Math.min(window.innerWidth - menuW - 8, rect.left))}px`;
      }
    });

    document.addEventListener('click', (ev) => {
      const path = ev.composedPath ? ev.composedPath() : [];
      if (
        !this.dom.dispMenu.hidden &&
        !path.includes(this.dom.dispMenu) &&
        !path.includes(this.dom.bDisp)
      ) {
        this.dom.dispMenu.hidden = true;
        this.dom.bDisp.setAttribute('aria-expanded', 'false');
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

    window.addEventListener('keydown', (ev) => {
      if (this._anyDialogOpen()) return;

      if (ev.key === 'Escape') {
        if (!this.dom.dispMenu.hidden) {
          this.dom.dispMenu.hidden = true;
          this.dom.bDisp.setAttribute('aria-expanded', 'false');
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

      const tag = ev.target && ev.target.tagName;
      if (tag === 'INPUT' || tag === 'SELECT' || tag === 'TEXTAREA') return;

      if (ev.key === 'Tab') {
        ev.preventDefault();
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
            this._setTypingFocusMode(false);
            this.practiceView.renderSession();
            this._showToast(t('practice.test_too_short'));
          } else {
            this._onSessionFinished();
          }
        } else if (out.accepted) {
          this.practiceView.updateLive();
        }
        return;
      }

      if (ev.isComposing || ev.key === 'Process') {
        this._showImeWarning();
        return;
      }

      if (ev.key.length === 1) {
        const code = ev.key.charCodeAt(0);
        if (code > 126) {
          this._showImeWarning();
          return;
        }
        this._hideImeWarning();
        ev.preventDefault();
        const out = this.engine.handlePrintableKey(ev.key);
        if (out.accepted) {
          this._setTypingFocusMode(true);
          this.keyboard.flashKey(ev.key, out.correct);
          this.practiceView.updateLive();
        }
        if (out.finished) {
          if (out.discardedTooShort) {
            this._setTypingFocusMode(false);
            this.practiceView.renderSession();
            this._showToast(t('practice.test_too_short'));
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
