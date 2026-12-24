import { targetFor } from '../storage/settings.js';
import {capabilities} from '../core/canonical_v3.js';
import { COLD_SESSIONS, LATENCY_CAP_MS, isAccOk } from '../core/constants.js';
import { visibleChar } from '../core/keyboard_layout.js';
import { completedUnits, computeSummary, computeTrackBaseStats, extractDrillWords, recordScope, roundStats, unitExcess, zhErrorCounts } from '../core/metrics_engine.js';
import { affixStats, generateDrillV3 } from '../core/session_gen.js';
import { TypingMotion } from './typing_motion.js';
import { getLang, t } from '../i18n/index.js';
import { drillLabelKey, formatV3UnitLabel } from './unit_label.js';

const REPLAY_SPEEDS = [0.5, 1, 2, 4];


function setText(el, value) {
  if (el.textContent !== value) el.textContent = value;
}

const slowestFive = groups => [...groups].sort((a, b) => b[1].sum / b[1].n - a[1].sum / a[1].n).slice(0, 5);
const addLatency = (groups, key, ms) => {
  const v = groups.get(key) || { sum: 0, n: 0 };
  v.sum += ms;
  v.n++;
  groups.set(key, v);
};
const isTimed = ev => ev.ft && !ev.bs && ev.ok && ev.lat > 0 && ev.lat < LATENCY_CAP_MS;

function slowestSyllables(record) {
  const groups = new Map();
  for (const ev of record.events) {
    if (!isTimed(ev)) continue;
    const unit = record.units.find(u => u.start <= ev.p && ev.p < (u.start + u.length || u.end));
    if (unit?.syllable) addLatency(groups, unit.syllable, ev.lat);
  }
  return slowestFive(groups);
}

function symbolStats(record) {
  const groups = new Map();
  let n = 0, ok = 0;
  for (const ev of record.events) {
    const ch = record.text[ev.p] || '';
    if (!ev.ft || ev.bs || !(ch > ' ' && ch <= '~') || /[a-z]/i.test(ch)) continue;
    n++;
    if (ev.ok) ok++;
    if (isTimed(ev)) addLatency(groups, ch, ev.lat);
  }
  return { n, ok, slow: slowestFive(groups) };
}

export class PracticeView {
  constructor(
    dom,
    {
      engine,
      keyboard,
      getSettings,
      getAdaptiveCount,
      onOpenDetail,getProgress,
      onClearManual,
      onApplyPending,
      onStartDrill,
      onRestart,
      onNext,
      onToggleSessionHeatmap,
      onSaveCustom,
      onEditCustom,
      showTip,
      hideTip,
    }
  ) {
    this.dom = dom;
    this.engine = engine;
    this.keyboard = keyboard;
    this.getSettings = getSettings;
    this.getAdaptiveCount = getAdaptiveCount;
    this.onOpenDetail = onOpenDetail;
    this.getProgress=getProgress;
    this.onClearManual = onClearManual;
    this.onApplyPending = onApplyPending;
    this.onStartDrill = onStartDrill;
    this.onRestart = onRestart;
    this.onSaveCustom = onSaveCustom;
    this.onEditCustom = onEditCustom;
    this.onNext = onNext;
    this.onToggleSessionHeatmap = onToggleSessionHeatmap || (() => {});
    this.showTip = showTip;
    this.hideTip = hideTip;

    this.charEls = [];
    this.rbChars = [];
    this.rbCharByPos = [];
    this.isRubySession = false;
    this.lastRenderedPos = -1;
    this.motion = new TypingMotion(dom.textCanvas);
    this.metricSlots = new Map();
    this.savedCustomId = null;
    this.lastSummary = null;
    this.hasPendingChanges = false;
    this.coldRevealData = null;
    this.sessionHeatmapOpen = false;

    // Replay state
    this.replay = {
      active: false,
      playing: false,
      mode: 'realtime', // 'fast' | 'realtime'
      speed: 1,
      index: 0,
      timerId: null,
      record: null,
    };

    // Adaptive keyboard collapse on done state via ResizeObserver + window.resize (RAF-coalesced)
    this._kbdResizeObserver = null;
    this._kbdResizeRaf = null;
    this._scheduleDoneKbdSync = () => {
      if (this.engine.state !== 'done' || this._kbdResizeRaf != null) return;
      const raf = typeof requestAnimationFrame === 'function' ? requestAnimationFrame : (fn) => fn();
      this._kbdResizeRaf = raf(() => {
        this._kbdResizeRaf = null;
        if (this.engine.state === 'done') {
          this._syncDoneKeyboardVisibility();
        }
      });
    };
    if (typeof ResizeObserver !== 'undefined' && this.dom.practiceView) {
      this._kbdResizeObserver = new ResizeObserver(() => this._scheduleDoneKbdSync());
      this._kbdResizeObserver.observe(this.dom.practiceView);
    }
    if (typeof window !== 'undefined' && typeof window.addEventListener === 'function') {
      window.addEventListener('resize', this._scheduleDoneKbdSync);
    }
  }

  _setKeyboardCollapsed(collapsed) {
    this._kbdCollapsed = Boolean(collapsed);
    const kbdFoot = this.dom.kbdWrap && this.dom.kbdWrap.nextElementSibling;
    if (this.dom.kbdWrap) this.dom.kbdWrap.classList.toggle('collapsed', this._kbdCollapsed);
    if (kbdFoot && kbdFoot.classList.contains('kbdfoot')) {
      kbdFoot.classList.toggle('collapsed', this._kbdCollapsed);
    }
  }

  _syncDoneKeyboardVisibility() {
    if (this.sessionHeatmapOpen) {
      this._setKeyboardCollapsed(false);
      return;
    }
    const MIN_KBD_H = 246;
    const HYSTERESIS_PX = 12;
    const vh = typeof window !== 'undefined' && Number.isFinite(window.innerHeight) ? window.innerHeight : 900;
    const bottomOf = (el) => {
      if (!el || el.hidden || typeof el.getBoundingClientRect !== 'function') return 0;
      const r = el.getBoundingClientRect();
      return r && Number.isFinite(r.bottom) && r.bottom > 0 ? r.bottom : 0;
    };
    const resBottom = bottomOf(this.dom.resultPanel);
    const hintBottom = bottomOf(this.dom.practiceHint);
    const anchorBottom = Math.max(resBottom, hintBottom);
    const kbdFoot = this.dom.kbdWrap && this.dom.kbdWrap.nextElementSibling;
    const footH =
      kbdFoot && kbdFoot.classList?.contains('kbdfoot') && !kbdFoot.hidden && Number.isFinite(kbdFoot.offsetHeight) && kbdFoot.offsetHeight > 0
        ? kbdFoot.offsetHeight
        : 22;
    const kbdMarginTop = 16;
    const bottomPad = 16;
    let avail;
    if (anchorBottom > 0) {
      avail = vh - anchorBottom - kbdMarginTop - footH - bottomPad;
    } else {
      avail = vh - 580 - kbdMarginTop - footH - bottomPad;
    }
    const threshold = this._kbdCollapsed ? MIN_KBD_H + HYSTERESIS_PX : MIN_KBD_H - HYSTERESIS_PX;
    this._setKeyboardCollapsed(avail < threshold);
  }

  applyWrongCharHint(enabled) {
    if (this.dom.textCanvas) {
      this.dom.textCanvas.classList.toggle('no-wrong-hint', !enabled);
    }
  }

  applyRubySettings() {
    const settings = this.getSettings();
    const layout = settings.rubyLayout || 'pinyin_top';
    this.motion.setRubyMode({
      enabled: this.isRubySession,
      layout,
      visibleLines: 3,
    });
    if (this.isRubySession) {
      this._syncRubyVis(this.engine.pos || 0, this.engine.firstTry || [], this.engine.lastWrongChar || '');
    }
  }

  _syncRubyVis(pos, marks, wrongChar) {
    const hm = this.getSettings().hintMode || 'smart_fade';
    for (const rc of this.rbChars) {
      const done = pos >= rc.end;
      const active = pos >= rc.start && pos < rc.end;
      let hasErr = false;
      const limit = Math.min(pos, rc.end);
      for (let i = rc.start; i < limit; i++) {
        if (marks[i] === false) {
          hasErr = true;
          break;
        }
      }
      rc.el.classList.toggle('done', done && !hasErr);
      rc.el.classList.toggle('err', hasErr);
      let vis = 'show';
      if (hm === 'always') {
        vis = hasErr || (active && wrongChar) ? 'err' : 'show';
      } else if (hm === 'smart_fade') {
        vis = hasErr || (active && wrongChar) ? 'err' : done ? 'fade' : 'show';
      } else {
        vis = hasErr || (active && wrongChar) ? 'err' : 'hide';
      }
      if (rc.el.dataset.pyVis !== vis) rc.el.dataset.pyVis = vis;
    }
  }

  stopReplay() {
    if (this.replay.timerId != null) {
      clearTimeout(this.replay.timerId);
      this.replay.timerId = null;
    }
    this.replay.playing = false;
    this.replay.active = false;
    this.replay.index = 0;
    this.replay.record = null;
    this.replay.host = null;
    this.replay.progress = null;
  }

  setPendingChanges(flag) {
    this.hasPendingChanges = Boolean(flag);
    this._renderPendingBar();
  }

  setColdReveal(data) {
    this.coldRevealData = data;
    this._renderColdReveal();
  }

  _renderPendingBar() {
    const bar = this.dom.pendingHintBar;
    const visible = this.hasPendingChanges && this.engine.state === 'running';
    const state = visible ? getLang() : 'hidden';
    if (this.pendingState === state) return;
    this.pendingState = state;
    if (!visible) {
      bar.hidden = true;
      return;
    }
    bar.hidden = false;
    bar.replaceChildren();
    const span = document.createElement('span');
    span.textContent = t('focus.pending_hint');
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'btn btn-sm';
    btn.textContent = t('focus.apply_now');
    btn.addEventListener('click', () => {
      this.setPendingChanges(false);
      this.onApplyPending();
    });
    bar.appendChild(span);
    bar.appendChild(btn);
  }

  _renderColdReveal() {
    const card = this.dom.coldRevealCard;
    if (!this.coldRevealData) {
      card.hidden = true;
      return;
    }
    card.hidden = false;
    card.replaceChildren();

    const { letters = [], bigrams = [], record } = this.coldRevealData;
    const title = document.createElement('strong');
    title.className = 'cold-reveal-title';
    title.textContent = t('focus.cold_reveal_title');

    const dismiss = document.createElement('button');
    dismiss.type = 'button';
    dismiss.className = 'cold-reveal-close';
    dismiss.textContent = '×';
    dismiss.setAttribute('aria-label', t('dlg.close'));
    dismiss.addEventListener('click', () => {
      this.coldRevealData = null;
      card.hidden = true;
    });

    const desc = document.createElement('div');
    desc.className = 'sub';
    desc.textContent = t('focus.cold_reveal_desc');

    const keys = document.createElement('div');
    keys.className = 'cold-reveal-keys';
    for (const item of [...letters, ...bigrams]) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'cold-reveal-key';
      const cap = document.createElement('kbd');
      cap.textContent = formatV3UnitLabel(item.key, record?.track);
      const cost = document.createElement('span');
      cost.className = 'tnum';
      cost.textContent = `+${Math.round(item.excess)} ms`;
      btn.append(cap, cost);
      btn.addEventListener('click', () => this.onOpenDetail(letters.includes(item), item.key, record));
      keys.appendChild(btn);
    }
    card.append(title, dismiss, desc, keys);
  }

  renderSession() {
    this.stopReplay();
    this.lastSummary = null;
    this.sessionHeatmapOpen = false;
    this.onToggleSessionHeatmap(null);
    this._setKeyboardCollapsed(false);
    this.dom.textCanvas.hidden = false;
    this.dom.resultPanel.hidden = true;
    this.dom.resultPanel.replaceChildren();
    this.coldRevealData = null; // Belongs to the result it was revealed with.
    this._renderColdReveal();
    this.renderStatusHeader();
    this.refreshCanvas();
  }

  // Code rounds show no pacer and no next-word lookahead: neither setting exists on that track.
  _isCode() {
    return this.engine.record?.track === 'code';
  }

  renderStatusHeader() {
    const left = this.dom.statusLeft;
    left.replaceChildren();
    const gen = this.engine.generated;
    const rec = this.engine.record;
    if (!gen || !rec) return;

    if (rec.mode === 'custom') {
      const badge = document.createElement('span');
      badge.className = 'tag';
      badge.textContent = t('mode.custom');
      left.appendChild(badge);
      const edit = document.createElement('button');
      edit.type = 'button';
      edit.className = 'btn btn-sm';
      edit.textContent = t('custom.edit');
      edit.addEventListener('click', this.onEditCustom);
      left.appendChild(edit);
      return;
    }

    if (rec.mode === 'test') {
      const badge = document.createElement('span');
      badge.className = 'tag';
      badge.textContent = t('mode.test');
      left.appendChild(badge);
      return;
    }

    if (rec.drill) {
      const badge = document.createElement('span');
      badge.className = 'tag';
      badge.textContent = t('mode.drill');
      left.appendChild(badge);
    }

    if (gen.cold) {
      const count = Math.min(COLD_SESSIONS, this.getAdaptiveCount() + 1);
      const dots = document.createElement('span');
      dots.className = 'cold-dots';
      for (let i = 0; i < COLD_SESSIONS; i++) {
        const dot = document.createElement('i');
        dot.className = i < count ? 'on' : '';
        dots.appendChild(dot);
      }
      left.appendChild(dots);

      const lbl = document.createElement('span');
      lbl.className = 'sub';
      lbl.textContent = `${t('focus.cold_title', { cur: count, total: COLD_SESSIONS })} · ${t('focus.cold_desc')}`;
      lbl.title = lbl.textContent; // single line, ellipsised on narrow windows
      left.appendChild(lbl);
    } else if (gen.focus && gen.focus.length) {
      const tag = document.createElement('span');
      tag.className = 'sub';
      tag.textContent = rec.mode === 'affix' ? t('focus.affix') : gen.manual ? t('focus.manual') : t('focus.auto');
      left.appendChild(tag);

      const isLetter = rec.mode === 'letter';
      for (const fk of gen.focus) {
        const chip = document.createElement('button');
        chip.type = 'button';
        chip.className = 'focus-chip';
        const label = formatV3UnitLabel(fk,rec.track);
        chip.textContent = label;
        const why = gen.why?.[fk]?.text ?? gen.why?.[fk] ?? '';
        if (rec.mode === 'affix') chip.disabled = true; // An affix has no page of its own.
        else chip.addEventListener('click', () => this.onOpenDetail(isLetter, fk));
        if (why) {
          chip.addEventListener('mouseenter', (ev) => this.showTip(ev, `${label}: ${why}`));
          chip.addEventListener('mousemove', (ev) => this.showTip(ev, `${label}: ${why}`));
          chip.addEventListener('mouseleave', () => this.hideTip());
        }
        left.appendChild(chip);
      }

      if (gen.manual) {
        const backBtn = document.createElement('button');
        backBtn.type = 'button';
        backBtn.className = 'btn btn-sm';
        backBtn.textContent = t('focus.back_to_auto');
        backBtn.addEventListener('click', () => this.onClearManual(rec));
        left.appendChild(backBtn);
      }
    } else {
      const idle = document.createElement('span');
      idle.className = 'sub';
      const names = keys => (keys || []).map(k => formatV3UnitLabel(k, rec.track)).join(getLang() === 'zh' ? '、' : ', ');
      const why = [
        gen.idle?.done?.length && t('focus.idle_done', { k: names(gen.idle.done) }),
        gen.idle?.rest?.length && t('focus.idle_rest', { k: names(gen.idle.rest) }),
      ].filter(Boolean);
      idle.textContent = why.length
        ? t('focus.idle_why', { why: why.join(getLang() === 'zh' ? '，' : '; ') }) : t('focus.idle_desc');
      idle.title = idle.textContent;
      left.appendChild(idle);
    }

    if (rec.source === 'sandbox') {
      const sb = document.createElement('span');
      sb.className = 'sandbox-pill';
      sb.textContent = t('sandbox.badge');
      left.appendChild(sb);
    }

    const activeLayout = rec.layout || this.getSettings().layout || 'qwerty';
    if (
      rec.track === 'zh-shuangpin' &&
      (rec.schemeId === 'microsoft' || rec.schemeId === 'sogou') &&
      activeLayout !== 'qwerty'
    ) {
      const warn = document.createElement('span');
      warn.className = 'tag';
      warn.textContent = t('deck.non_qwerty_semicolon_warn', {
        layout: t(`layout.${activeLayout.replace('-', '_')}`),
      });
      left.appendChild(warn);
    }

    if (!rec.cold && !this._isCode() && this.getSettings().paceOn && rec.pace != null) {
      const paceBadge = document.createElement('span');
      paceBadge.className = 'tag';
      paceBadge.textContent = `${t('metric.pacer')} ${rec.pace} WPM`;
      left.appendChild(paceBadge);
    }
  }

  refreshCanvas() {
    this._buildTextCanvas();
    if (this.replay.active) this._applyReplayFrame(this.replay.index);
    else this.updateLive();
  }

  setVisible(visible) {
    if (!visible) {
      this.motion.hide();
      if (this.replay.timerId != null) {
        clearTimeout(this.replay.timerId);
        this.replay.timerId = null;
        this.replay.playing = false;
      }
      return;
    }
    this.motion.invalidate();
    if (this.replay.active) {
      this._applyReplayFrame(this.replay.index);
      this._renderReplayBar(this.replay.host);
    } else {
      this.updateLive();
    }
  }

  _buildTextCanvas() {
    const canvas = this.dom.textCanvas;
    const rec = this.engine.record;
    const settings = this.getSettings();
    this.charEls = [];
    this.rbChars = [];
    this.rbCharByPos = [];
    this.isRubySession = false;
    this.lastRenderedPos = 0;
    this.cursorEl = null;
    this.nextWord = null;
    this.words = [];
    this.wordAt = [];
    if (!rec) {
      this.motion.setRubyMode({ enabled: false });
      canvas.replaceChildren();
      return;
    }

    const text = rec.text;
    const focusSet = new Set(rec.focus || []);
    const isLetter = rec.mode === 'letter';
    const isBigram = rec.mode === 'bigram';
    const highlightFocus = Boolean(settings.highlightFocus && focusSet.size);

    const isCode = rec.track === 'code';
    canvas.classList?.toggle('code-mode', isCode);
    const isRuby = Boolean(
      rec.track && capabilities(rec.track).usesRuby && Array.isArray(rec.units) && rec.units.length > 0 && rec.displayText
    );
    this.isRubySession = isRuby;
    this.motion.setRubyMode({
      enabled: isRuby,
      layout: settings.rubyLayout || 'pinyin_top',
      visibleLines: 3,
    });

    if (isRuby) {
      const frag = document.createDocumentFragment();
      const dispWords = rec.displayText.split(' ');
      const byWord = new Map();
      for (const u of rec.units) {
        if (!byWord.has(u.word)) byWord.set(u.word, []);
        byWord.get(u.word).push(u);
      }
      let cursor = 0;
      for (let wi = 0; wi < dispWords.length; wi++) {
        const wStr = dispWords[wi];
        const hzChars = Array.from(wStr);
        const wUnits = byWord.get(wi) || [];
        const wordEl = document.createElement('span');
        wordEl.className = 'rb-word';
        const wStart = wUnits.length ? wUnits[0].start : cursor;
        const wEnd = wUnits.length ? wUnits[wUnits.length - 1].end : cursor;
        const wordMeta = { el: wordEl, start: wStart, end: wEnd, index: this.words.length };
        this.words.push(wordMeta);

        for (let ui = 0; ui < wUnits.length; ui++) {
          const u = wUnits[ui];
          const rbChar = document.createElement('span');
          rbChar.className = 'rb-char';
          const pyEl = document.createElement('span');
          pyEl.className = 'rb-py';
          const hzEl = document.createElement('span');
          hzEl.className = 'rb-hz';
          hzEl.textContent = hzChars[ui] || u.syllable || '';
          const rcMeta = { el: rbChar, start: u.start, end: u.end, syllable: u.syllable };
          this.rbChars.push(rcMeta);

          for (let p = u.start; p < u.end; p++) {
            const span = document.createElement('span');
            span.className = 'ch';
            span.textContent = text[p] || '';
            if (highlightFocus && rec.parts?.[p] === 't') {
              if(this.engine.generated?.highlightMask?.[p]) span.classList.add('focus');
            }
            this.charEls[p] = span;
            this.wordAt[p] = wordMeta;
            this.rbCharByPos[p] = rcMeta;
            pyEl.appendChild(span);
          }
          rbChar.appendChild(pyEl);
          rbChar.appendChild(hzEl);
          wordEl.appendChild(rbChar);
          cursor = u.end;
        }
        frag.appendChild(wordEl);
        if (wi + 1 < dispWords.length && text[cursor] === ' ') {
          const sp = document.createElement('span');
          sp.className = 'ch';
          sp.textContent = '\u00a0';
          this.charEls[cursor] = sp;
          this.wordAt[cursor] = wordMeta;
          wordEl.appendChild(sp);
          frag.appendChild(document.createElement('wbr'));
          cursor++;
        }
      }
      this.motion.mount(frag, this.charEls);
      this._syncRubyVis(0, [], '');
      return;
    }

    const focusMask = new Array(text.length).fill(false);
    if (highlightFocus) {
      for (let i = 0; i < text.length; i++) {
        if (text[i] === ' ' || rec.parts?.[i] !== 't') continue;
        if (this.engine.generated?.highlightMask?.[i] || (isLetter && focusSet.has(text[i]))) {
          focusMask[i] = true;
        } else if (isBigram) {
          const prevBg = i > 0 ? text.slice(i - 1, i + 1) : '';
          const nextBg = i + 1 < text.length ? text.slice(i, i + 2) : '';
          if ((rec.parts[i - 1] === 't' && focusSet.has(prevBg)) ||
              (rec.parts[i + 1] === 't' && focusSet.has(nextBg))) {
            focusMask[i] = true;
          }
        }
      }
    }

    const frag = document.createDocumentFragment();
    let wordEl = null;
    for (let i = 0; i < text.length; i++) {
      const ch = text[i];
      if (!wordEl) {
        wordEl = document.createElement('span');
        wordEl.className = 'w';
        frag.appendChild(wordEl);
        this.words.push({ el: wordEl, start: i, end: text.length, index: this.words.length });
      }
      const word = this.words.at(-1);
      this.wordAt.push(word);
      const span = document.createElement('span');
      span.className = ch === '\n' ? 'ch nl' : 'ch';
      span.textContent = ch === ' ' ? '\u00a0' : ch === '\n' ? '↵' : ch;
      const genMask = this.engine.generated?.highlightMask;
      const isFocused = isCode && highlightFocus && Array.isArray(genMask) ? Boolean(genMask[i]) : focusMask[i];

      if (isFocused) {
        span.classList.add('focus');
        const prevF = isCode && Array.isArray(genMask) ? Boolean(genMask[i - 1]) : focusMask[i - 1];
        const nextF = isCode && Array.isArray(genMask) ? Boolean(genMask[i + 1]) : focusMask[i + 1];
        if (i > 0 && prevF && text[i - 1] !== ' ' && text[i - 1] !== '\n') {
          span.classList.add('focus-join-l');
        }
        if (i + 1 < text.length && nextF && text[i + 1] !== ' ' && text[i + 1] !== '\n') {
          span.classList.add('focus-join-r');
        }
      }
      this.charEls.push(span);
      wordEl.appendChild(span);

      if(ch==='\n') {
        word.end=i;
        wordEl=null;
        frag.appendChild(document.createElement('br'));
      } else if (ch === ' ') {
        word.end = i;
        wordEl = null;
        frag.appendChild(document.createElement('wbr'));
      }
    }
    this.motion.mount(frag, this.charEls);
  }

  // Normal input advances at most one cell. Only replay seeks can cross a longer range.
  _paintProgress(pos, marks, wrongChar, live, shake = false) {
    for (let i = this.lastRenderedPos; i < pos; i++) {
      this.charEls[i].classList.add(marks[i] ? 'ok' : 'err');
    }
    for (let i = pos; i < this.lastRenderedPos; i++) {
      this.charEls[i].classList.remove('ok', 'err');
    }
    this.lastRenderedPos = pos;
    const cur = this.charEls[pos] || null;
    if (cur !== this.cursorEl) {
      if (this.cursorEl) {
        this.cursorEl.classList.remove('cur', 'wrong');
        if (this.cursorEl.dataset.typed != null) delete this.cursorEl.dataset.typed;
      }
      this.cursorEl = cur;
      cur?.classList.add('cur');
    }
    if (cur) {
      const typed = wrongChar === ' ' ? '␣' : wrongChar;
      if (typed && typed !== cur.dataset.typed) {
        cur.dataset.typed = typed;
        cur.classList.add('wrong');
      } else if (!typed && cur.dataset.typed != null) {
        delete cur.dataset.typed;
        cur.classList.remove('wrong');
      }
    }
    const settings = this.getSettings();
    const word = this.wordAt[pos];
    const isCode = this._isCode();
    const isChinese = capabilities(this.engine.record.track || 'en').isChinese;
    const next = live && !isCode && !isChinese && settings.lookahead && word &&
      pos - word.start >= Math.floor((word.end - word.start) / 2)
      ? this.words[word.index + 1]?.el : null;
    if (this.nextWord !== next) {
      this.nextWord?.classList.remove('next-word');
      next?.classList.add('next-word');
      this.nextWord = next;
    }
    if (this.isRubySession) {
      this._syncRubyVis(pos, marks, wrongChar);
    }
    const pacer = live && !isCode && settings.paceOn && settings.paceCaret &&
      this.engine.state === 'running' && this.engine.record.pace != null ? this.engine : null;
    this.motion.target(pos, Boolean(wrongChar), pacer, shake);
    this.keyboard.highlightNext(this.engine.record.text[pos] || '');
  }

  updateLive(shake = false) {
    const engine = this.engine;
    if (!engine.record) return;
    this.applyWrongCharHint(this.getSettings().wrongCharHint !== false);
    if (engine.state !== this.lastHintState || getLang() !== this.hintLanguage) {
      this.lastHintState = engine.state;
      this.hintLanguage = getLang();
      this._renderPendingBar();
      if (engine.state !== 'done') {
        setText(this.dom.practiceHint, engine.state === 'running' ? t('practice.typing_hint') : t('practice.start_hint'));
      }
    }
    if (engine.state === 'done') {
      if (!this.replay.active) {
        this.motion.hide();
        this.keyboard.highlightNext('');
      }
      this.dom.liveMetrics.hidden = true;
      return;
    }
    this._paintProgress(engine.pos, engine.firstTry, engine.lastWrongChar, true, shake);
    this.updateMetrics();
  }

  tickMetrics() {
    const engine = this.engine;
    if (engine.record.mode === 'test' || (!this._isCode() && this.getSettings().paceOn && engine.record.pace != null &&
        engine.pos - engine.paceTargetPos() !== this.lastMetricPace)) {
      this.updateMetrics();
    }
  }

  updateMetrics() {
    const host = this.dom.liveMetrics;
    if (!this.metricSlots.size) {
      for (const key of ['time', 'wpm', 'acc', 'streak', 'pacer']) {
        const box = document.createElement('span');
        const value = document.createElement('b');
        const label = document.createElement('small');
        box.appendChild(value);
        if (key !== 'time') box.appendChild(label);
        host.appendChild(box);
        this.metricSlots.set(key, { box, value, label });
      }
    }
    if (host.hidden) host.hidden = false;
    const m = this.engine.liveMetrics();
    this.lastMetricPace = m.paceDeltaChars;
    const show = (key, text, cls = '') => {
      const { box, value, label } = this.metricSlots.get(key);
      if (box.hidden !== (text == null)) box.hidden = text == null;
      if (text == null) return;
      const name = cls ? 'lm ' + cls : 'lm';
      if (box.className !== name) box.className = name;
      setText(value, text);
      if (key !== 'time') setText(label, t(`metric.${key}`));
    };
    const sec = m.remainingSec ?? 60;
    const rec = this.engine.record;
    const speedUnit = m.speedUnit || (rec?.track ? capabilities(rec.track).speedUnit : 'Wpm');
    show('time', rec.mode === 'test' ? sec + 's' : null, sec <= 10 ? 'warn' : '');
    const guarded = m.elapsedMs < 300;
    if (speedUnit === 'CpmHanzi') {
      show('wpm', (guarded ? 0 : m.speed).toFixed(0));
      setText(this.metricSlots.get('wpm').label, t('metric.cpm'));
    } else if (speedUnit === 'CpmChars') {
      show('wpm', (guarded ? 0 : m.speed).toFixed(0));
      setText(this.metricSlots.get('wpm').label, t('metric.cpm_chars'));
    } else {
      show('wpm', (guarded ? 0 : m.wpm).toFixed(0));
    }
    show('acc', (m.acc * 100).toFixed(1) + '%');
    show('streak', String(m.streak));
    const delta = this.getSettings().paceOn && !this._isCode() ? m.paceDeltaChars : null;
    show('pacer', delta == null ? null : delta >= 0
      ? t('result.pace_ahead', { n: delta }) : t('result.pace_behind', { n: -delta }),
      delta >= 0 ? 'good' : 'bad');
  }

  renderResult(record, summary) {
    this.stopReplay();
    this.lastSummary = summary || computeSummary(record);
    this.updateLive();
    this.dom.textCanvas.hidden = true;
    this.dom.practiceHint.textContent = t('practice.done_hint');
    this._renderResultPanel(record, this.lastSummary);
    this._syncDoneKeyboardVisibility();
  }

  _buildSessionWeakItems(record, agg) {
    const isBigram = record.mode === 'bigram';
    const src = isBigram ? agg.bigrams : agg.letters;
    return Object.entries(src || {})
      .map(([key, item]) => {
        const lat = item.latN > 0 ? item.latSum / item.latN : null;
        const errRate = item.n > 0 ? (item.err / item.n) * 100 : 0;
        const score = (lat || 0) + errRate * 12;
        return { key, n: item.n, lat, errRate, score, isLetter: !isBigram };
      })
      .filter((x) => x.n > 0 && (x.lat != null || x.errRate > 0))
      .sort((a, b) => b.score - a.score)
      .slice(0, 5);
  }

  _renderResultPanel(record, summary) {
    const panel = this.dom.resultPanel;
    panel.hidden = false;
    panel.replaceChildren();

    const settings = this.getSettings();
    const accPct = summary.acc * 100;
    const targetAcc = targetFor(settings, record.track);
    const accPass = isAccOk(summary.acc, targetAcc);
    const avgLatMs =
      summary.inLat != null && Number.isFinite(summary.inLat)
        ? summary.inLat
        : Number.isFinite(summary.meanLat)
          ? summary.meanLat
          : 0;
    const startDelta =
      summary.startLat != null && summary.inLat != null
        ? Math.max(0, Math.round(summary.startLat - summary.inLat))
        : 0;

    // Scrollable body area (row 1 of .result CSS grid)
    const body = document.createElement('div');
    body.className = 'res-body';

    // 1. 4 core KPI cards (value + target-met pill on same line)
    const kpis = document.createElement('div');
    kpis.className = 'res-kpi-grid';

    const addKpi = (label, val, pillText = '', pillCls = '') => {
      const card = document.createElement('div');
      card.className = 'res-kpi';
      const l = document.createElement('div');
      l.className = 'sub';
      l.textContent = label;
      const head = document.createElement('div');
      head.className = 'res-kpi-head';
      const v = document.createElement('div');
      v.className = `res-val ${pillCls === 'ok' ? 'good' : pillCls === 'no' ? 'bad' : ''}`.trim();
      v.textContent = val;
      head.appendChild(v);
      if (pillText) {
        const pill = document.createElement('span');
        pill.className = `pill ${pillCls}`;
        pill.textContent = pillText;
        head.appendChild(pill);
      }
      card.appendChild(l);
      card.appendChild(head);
      kpis.appendChild(card);
    };

    const cap = capabilities(record.track || 'en');
    const isZh = Boolean(cap.isChinese && Array.isArray(record.units) && record.units.length > 0);
    const isCode = Boolean(cap.isCode);
    const isKeys = record.track === 'keys';
    if (isZh) {
      const cpm = summary.speed || 0;
      const kpc = summary.keysPerUnit || 0;
      addKpi(t('metric.cpm'), cpm.toFixed(1), `${kpc.toFixed(2)} ${t('metric.kpc')}`, 'note');
    } else if (isCode) {
      addKpi(t('metric.cpm_chars'), (summary.speed || 0).toFixed(1));
    } else {
      addKpi(t('metric.wpm'), summary.wpm.toFixed(1));
    }
    addKpi(
      t('metric.acc'),
      `${accPct.toFixed(1)}%`,
      accPass ? t('result.acc_pass') : t('result.acc_miss', { t: targetAcc }),
      accPass ? 'ok' : 'no'
    );
    const base=(isCode||isZh)?computeTrackBaseStats([record]):null;
    const codeShiftN=base?base.leftShift+base.rightShift:0,codeSameSh=base?.sameHandShift||0;
    const sym = isCode ? symbolStats(record) : null;
    if (isCode) {
      addKpi(t('result.code_sym_acc'), sym.n ? `${((sym.ok / sym.n) * 100).toFixed(1)}%` : '\u2014', sym.n ? `${sym.ok}/${sym.n}` : '', 'note');
      addKpi(t('result.code_same_hand'), codeShiftN ? `${Math.round((codeSameSh / codeShiftN) * 100)}%` : '\u2014', codeShiftN ? `${codeSameSh}/${codeShiftN}` : '', 'note');
    } else if (isZh) {
      addKpi(t('metric.hesitations'), String(summary.hesitations));
      addKpi(t('metric.errors'), String(summary.errors));
    } else {
      addKpi(t('metric.hesitations'), String(summary.hesitations));
      addKpi(t('metric.errors'), String(summary.errors));
    }
    body.appendChild(kpis);

    // 2. Single-line secondary metrics note
    const iqrPct = Math.round((summary.rhythmIqr || 0) * 100);
    const note = document.createElement('div');
    note.className = 'res-note';
    const phonetic = isZh ? Object.values(base.phonetic.counts).reduce((a, b) => a + b, 0) : 0;
    note.textContent = isZh || isCode
      ? [
        isZh ? t('result.note_hanzi', { n: completedUnits(record) }) : t('result.note_symbols', { n: sym.n }),
        isCode && `${t('metric.errors')} ${summary.errors}`,
        isCode && `${t('metric.hesitations')} ${summary.hesitations}`,
        phonetic > 0 && `${t('result.zh_phonetic')} ${phonetic}`,
        t('result.note_streak', { n: summary.maxStreak }),
        `${t('overview.rhythm_iqr')} ${iqrPct}%`,
      ].filter(Boolean).join(' \u00b7 ')
      : t('result.note_line', {
        awpm: (summary.activeWpm || summary.wpm).toFixed(1),
        chars: summary.chars,
        err: summary.errors,
        bs: summary.backspaces,
        streak: summary.maxStreak,
        iqr: iqrPct,
      });
    body.appendChild(note);

    // 3. 3 concise borderless advice cards
    const agg = roundStats(record);
    const weakItems = this._buildSessionWeakItems(record, agg);
    const topWeak = weakItems[0] || null;
    const adviceGrid = document.createElement('div');
    adviceGrid.className = 'res-advice-grid';

    const addAdvice = (titleText, bodyText) => {
      const c = document.createElement('div');
      c.className = 'res-advice-card';
      const ttl = document.createElement('div');
      ttl.className = 'res-advice-title';
      ttl.textContent = titleText;
      const bdy = document.createElement('div');
      bdy.className = 'res-advice-body';
      bdy.textContent = bodyText;
      c.appendChild(ttl);
      c.appendChild(bdy);
      adviceGrid.appendChild(c);
      return c;
    };

    if (!accPass) {
      addAdvice(
        t('result.advice_acc_title'),
        t('result.advice_acc_body', { t: targetAcc })
      );
    } else {
      addAdvice(
        t('result.advice_acc_ok_title'),
        t('result.advice_acc_ok_body', {
          t: targetAcc,
          err: summary.errors,
          bs: summary.backspaces,
        })
      );
    }

    if (isZh || isCode) {
      this._addSlipAdvice(addAdvice, summary, base, isCode);
    } else if (topWeak) {
      addAdvice(
        t('result.advice_bottleneck_title', { k: visibleChar(topWeak.key, getLang()) }),
        topWeak.lat != null
          ? t('result.advice_bottleneck_body', { lat: Math.round(topWeak.lat), err: topWeak.errRate.toFixed(1) })
          : t('result.advice_bottleneck_missed', { err: topWeak.errRate.toFixed(0) })
      );
    } else {
      addAdvice(t('result.advice_clean_title'), t('result.advice_clean_body'));
    }

    if (isCode && codeSameSh > 0 && settings.codeSameHandWarn !== false) {
      const warnCard = addAdvice(
        t('result.advice_same_hand_title'),
        t('result.advice_same_hand_body', { n: codeSameSh, total: codeShiftN })
      );
      warnCard.dataset.sameHandWarn = '1';
    } else {
      addAdvice(
        t('result.advice_rhythm_title'),
        [t('result.advice_rhythm_body', { hes: summary.hesitations, iqr: iqrPct }),
          startDelta > 0 && t('result.advice_word_start', { start: startDelta })].filter(Boolean).join(' \u00b7 ')
      );
    }
    body.appendChild(adviceGrid);

    // 4. 4-column hairline mini-lists (always 4 columns matching Desktop)
    const hasFocus =
      (record.mode === 'letter' || record.mode === 'bigram') &&
      Array.isArray(record.focus) &&
      record.focus.length > 0;
    const colsWrap = document.createElement('div');
    colsWrap.className = 'res-cols';

    const buildMiniCol = (title, rows, emptyText = t('result.none_short')) => {
      const col = document.createElement('div');
      col.className = 'res-col';
      const head = document.createElement('div');
      head.className = 'res-col-head';
      head.textContent = title;
      col.appendChild(head);

      if (!rows.length) {
        const empty = document.createElement('div');
        empty.className = 'res-mini-empty';
        empty.textContent = emptyText;
        col.appendChild(empty);
      } else {
        for (const r of rows) {
          const row = document.createElement('div');
          row.className = `res-mini-row${r.onClick ? ' click' : ''}`;
          if (r.onClick) row.addEventListener('click', r.onClick);
          const left = document.createElement('span');
          left.className = r.plain ? '' : 'mono';
          left.textContent = r.left;
          const right = document.createElement('span');
          right.className = 'sub';
          right.textContent = r.right;
          row.appendChild(left);
          row.appendChild(right);
          col.appendChild(row);
        }
      }
      colsWrap.appendChild(col);
    };

    const slowBigrams = Object.entries(agg.bigrams || {})
      .filter(([, it]) => it.latN > 0)
      .map(([k, it]) => ({ key: k, lat: it.latSum / it.latN, err: it.err, n: it.n }))
      .sort((a, b) => b.lat - a.lat)
      .slice(0, 5)
      .map((it) => ({
        left: it.key,
        right: `${Math.round(it.lat)}ms`,
        onClick: () => this.onOpenDetail(false, it.key),
      }));
    if (isZh) {
      buildMiniCol(t('result.col_syllables'), slowestSyllables(record).map(([syllable, v]) => ({
        left: syllable,
        right: t('result.lat_times', { ms: Math.round(v.sum / v.n), n: v.n }),
        onClick: record.track === 'zh-quanpin' ? () => this.onOpenDetail(false, `syl:${syllable}`, record) : null,
      })), t('result.none_data'));
      buildMiniCol(t('result.col_words'), [...zhErrorCounts([record])]
        .sort((a, b) => b[1] - a[1] || (a[0] < b[0] ? -1 : 1)).slice(0, 5)
        .map(([word, n]) => ({ left: word, right: `${n}\u00d7`, plain: true })), t('result.none_words'));
    } else if (isCode) {
      buildMiniCol(t('result.col_symbols'), sym.slow.map(([ch, v]) => ({
        left: ch,
        right: t('result.lat_times', { ms: Math.round(v.sum / v.n), n: v.n }),
        onClick: () => this.onOpenDetail(true, `sym:${ch}`, record),
      })), t('result.none_data'));
      buildMiniCol(t('result.col_shift'), [
        ['errors.shift_missed', base.shiftMissed], ['errors.shift_extra', base.shiftExtra],
        ['errors.bracket_mismatch', base.bracketMismatch], ['weakness.shift_same_hand', codeSameSh],
      ].filter(([, n]) => n > 0).map(([key, n]) => ({
        left: t(key), plain: true,
        right: key === 'weakness.shift_same_hand' ? `${n}/${codeShiftN}` : `${n}\u00d7`,
      })), t('result.none_shift'));
    } else if (isKeys) {
      buildMiniCol(t('result.col_slow_keys'), Object.entries(agg.letters)
        .filter(([, it]) => it.latN > 0)
        .sort((a, b) => b[1].latSum / b[1].latN - a[1].latSum / a[1].latN || (a[0] < b[0] ? -1 : 1))
        .slice(0, 5)
        .map(([key, it]) => ({
          left: key,
          right: t('result.lat_times', { ms: Math.round(it.latSum / it.latN), n: it.latN }),
          onClick: () => this.onOpenDetail(true, key, record),
        })), t('result.none_data'));
    } else {
      buildMiniCol(t('result.col_bigrams'), slowBigrams);
    }

    // The physical heatmap folds "!" into "1". Details need the original target.
    const targets=isCode?{}:agg.letters;
    if(isCode)for(const e of record.events) {
      const t=record.text[e.p];
      if(!e.ft||e.bs||!t)continue;
      const item=targets[t]??={n:0,err:0};
      item.n++;if(!e.ok)item.err++;
    }
    const openTarget=key=>isCode?(/^[^a-zA-Z\s]$/.test(key)?()=>this.onOpenDetail(true,'sym:'+key,record):null)
      : key?.length===1?()=>this.onOpenDetail(true,key,record):null;
    const wrongKeys = Object.entries(targets || {})
      .filter(([, it]) => it.err > 0)
      .map(([k, it]) => ({ key: k, err: it.err, rate: it.n ? (it.err / it.n) * 100 : 0 }))
      .sort((a, b) => b.err - a.err || b.rate - a.rate)
      .slice(0, 5)
      .map((it) => ({
        left: visibleChar(it.key, getLang()),
        right: `${it.err}\u00d7 (${it.rate.toFixed(0)}%)`,
        onClick: openTarget(it.key),
      }));
    if (!isZh && !isCode) buildMiniCol(t('result.col_wrong'), wrongKeys);

    const confPairs = (base?Object.entries(base.confusions).flatMap(([expected,typed])=>
      Object.entries(typed).map(([actual,n])=>[[expected,actual],n])):Object.entries(agg.confusions || {}))
      .sort((a, b) => b[1] - a[1])
      .slice(0, 5)
      .map(([pair, cnt]) => {
        const [exp, typed] = base?pair:pair.split('>');
        return {
          left: `${visibleChar(exp, getLang())}\u2192${visibleChar(typed, getLang())}`,
          right: `${cnt}\u00d7`,
          onClick: openTarget(exp),
        };
      });
    buildMiniCol(t(isZh || isCode ? 'result.col_wrong' : 'result.col_confusions'), confPairs, t('result.none_wrong'));

    if (record.mode === 'affix') {
      buildMiniCol(t('result.col_affixes'), [...affixStats(record)].map(([id, st]) => ({
        left: formatV3UnitLabel(id),
        right: `${st.latN ? `${Math.round(st.latSum / st.latN)} ms` : '\u2014'} \u00b7 ${t('result.affix_errors', { n: st.err })}`,
      })));
    } else if (hasFocus) {
      const isLetter = record.mode === 'letter';
      const src = isLetter ? agg.letters : agg.bigrams;
      const eng=(isZh||isCode||isKeys||record.source==='sandbox')?this.getProgress?.(record):null;
      const units=eng?.metrics.impact().units;
      const focusRows = record.focus.slice(0, 5).map((fk) => {
        const unit=units?.[fk];
        if(unit?.hasSamples) {
          const p=eng.progress(fk);
          return {left:formatV3UnitLabel(fk,record.track),
            right:(p?`${Math.round(p.from)} → ${Math.round(p.to)}`:Math.round(unitExcess(unit)))+' ms',
            onClick:()=>this.onOpenDetail(isLetter,fk,record)};
        }
        const st = src && src[fk];
        const latTxt = st && st.latN > 0 ? `${Math.round(st.latSum / st.latN)}ms` : '\u2014';
        const errTxt = st && st.n > 0 ? `${((st.err / st.n) * 100).toFixed(0)}%` : '0%';
        return {
          left: formatV3UnitLabel(fk,record.track),
          right: `${latTxt} \u00b7 ${errTxt}`,
          onClick: () => this.onOpenDetail(isLetter, fk,record),
        };
      });
      buildMiniCol(t('result.col_focus'), focusRows);
    } else {
      colsWrap.classList.add('cols-3');
    }

    body.appendChild(colsWrap);

    const replayHost = document.createElement('div');
    body.appendChild(replayHost);
    panel.appendChild(body);

    // 5. Fixed bottom action bar (row 2 of .result CSS grid)
    const actions = document.createElement('div');
    actions.className = 'res-actions';

    const replayBtn = document.createElement('button');
    replayBtn.type = 'button';
    replayBtn.className = 'btn';
    replayBtn.textContent = t('result.replay');
    replayBtn.addEventListener('click', () => this._toggleReplay(record, replayHost));
    actions.appendChild(replayBtn);

    const useV3Drill = (record.track || 'en') !== 'en' || Boolean(record.bankId);
    const drillWords = useV3Drill
      ? (generateDrillV3(record, summary).drillWords || [])
      : extractDrillWords(record, summary);
    if (drillWords.length > 0 && record.mode !== 'custom' && record.mode !== 'affix') {
      const drillBtn = document.createElement('button');
      drillBtn.type = 'button';
      drillBtn.className = 'btn';
      drillBtn.textContent = t(drillLabelKey(record.track), { n: drillWords.length });
      drillBtn.addEventListener('click', () => this.onStartDrill(record, summary));
      actions.appendChild(drillBtn);
    }

    if (record.mode === 'custom') {
      const save = document.createElement('button');
      save.type = 'button';
      save.className = 'btn';
      const refresh = () => {
        save.disabled = this.savedCustomId === record.id;
        save.textContent = save.disabled ? t('custom.saved') : t('custom.save_history');
      };
      refresh();
      save.addEventListener('click', () => {
        if (this.onSaveCustom(record)) {
          this.savedCustomId = record.id;
          refresh();
        }
      });
      actions.appendChild(save);
    }

    const heatBtn = document.createElement('button');
    heatBtn.type = 'button';
    heatBtn.className = `btn${this.sessionHeatmapOpen ? ' on' : ''}`;
    heatBtn.textContent = this.sessionHeatmapOpen
      ? t('result.heatmap_hide')
      : t('result.heatmap_toggle');
    heatBtn.addEventListener('click', () => {
      this.sessionHeatmapOpen = !this.sessionHeatmapOpen;
      heatBtn.classList.toggle('on', this.sessionHeatmapOpen);
      heatBtn.textContent = this.sessionHeatmapOpen
        ? t('result.heatmap_hide')
        : t('result.heatmap_toggle');
      this.onToggleSessionHeatmap(this.sessionHeatmapOpen ? record : null);
      this._syncDoneKeyboardVisibility();
    });
    actions.appendChild(heatBtn);

    const spacer = document.createElement('div');
    spacer.className = 'spacer';
    actions.appendChild(spacer);

    const restartBtn = document.createElement('button');
    restartBtn.type = 'button';
    restartBtn.className = 'btn';
    restartBtn.textContent = t('toolbar.restart');
    restartBtn.addEventListener('click', () => this.onRestart());
    actions.appendChild(restartBtn);

    const nextBtn = document.createElement('button');
    nextBtn.type = 'button';
    nextBtn.className = 'btn primary';
    nextBtn.textContent = t('toolbar.next');
    nextBtn.addEventListener('click', () => this.onNext());
    actions.appendChild(nextBtn);

    panel.appendChild(actions);
  }

  // The dominant slip of a Chinese or code round. These tracks have no letter-pair table to rank.
  _addSlipAdvice(addAdvice, summary, base, isCode) {
    const shift = base.shiftMissed + base.shiftExtra;
    if (isCode && Math.max(shift, base.bracketMismatch) >= 2) {
      const bracket = base.bracketMismatch > shift;
      addAdvice(
        t('result.advice_slip_title', { kind: t(bracket ? 'errors.bracket_mismatch' : base.shiftMissed >= base.shiftExtra ? 'errors.shift_missed' : 'errors.shift_extra') }),
        t(bracket ? 'result.advice_bracket_body' : 'result.advice_shift_body', { n: bracket ? base.bracketMismatch : shift })
      );
      return;
    }
    const kinds = Object.entries(summary.kinds || {}).sort((a, b) => b[1] - a[1]);
    const total = kinds.reduce((n, [, count]) => n + count, 0);
    if (total < 3) {
      addAdvice(t(total ? 'result.advice_few_title' : 'result.advice_none_title'),
        total ? t('result.advice_few_body', { n: total }) : t('result.advice_none_body'));
      return;
    }
    const [kind, count] = kinds[0];
    addAdvice(t('result.advice_slip_title', { kind: t(`err.${kind}`) }),
      `${t('result.advice_slip_share', { n: count, total })}${t(`err.tip.${kind}`)}`);
  }

  _toggleReplay(record, host) {
    if (this.replay.active) {
      this.stopReplay();
      host.replaceChildren();
      if (this.engine.state === 'done') {
        this.dom.textCanvas.hidden = true;
      }
      this.updateLive();
      return;
    }
    this.dom.textCanvas.hidden = false;
    this.motion.invalidate();
    this.replay.active = true;
    this.replay.playing = false;
    this.replay.index = 0;
    this.replay.record = record;
    this.replay.host = host;
    this._renderReplayBar(host);
    this._applyReplayFrame(0);
    this._playReplay(host);
  }

  _renderReplayBar(host) {
    host.replaceChildren();
    const rec = this.replay.record;
    if (!rec) return;

    const bar = document.createElement('div');
    bar.className = 'replay-bar';

    const playBtn = document.createElement('button');
    playBtn.type = 'button';
    playBtn.className = 'btn btn-sm primary';
    playBtn.textContent = this.replay.playing ? t('replay.pause') : t('replay.play');
    playBtn.addEventListener('click', () => {
      if (this.replay.playing) {
        this._pauseReplay(host);
      } else {
        if (this.replay.index >= rec.events.length) this.replay.index = 0;
        this._playReplay(host);
      }
    });
    bar.appendChild(playBtn);

    const resetBtn = document.createElement('button');
    resetBtn.type = 'button';
    resetBtn.className = 'btn btn-sm';
    resetBtn.textContent = t('replay.reset');
    resetBtn.addEventListener('click', () => {
      this._pauseReplay(host);
      this.replay.index = 0;
      this._applyReplayFrame(0);
      this._renderReplayBar(host);
    });
    bar.appendChild(resetBtn);

    const modeBtns = document.createElement('div');
    modeBtns.className = 'btns';
    for (const [mKey, mLabel] of [
      ['realtime', t('replay.realtime')],
      ['fast', t('replay.fast')],
    ]) {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = `btn btn-sm${this.replay.mode === mKey ? ' on' : ''}`;
      b.textContent = mLabel;
      b.addEventListener('click', () => {
        this.replay.mode = mKey;
        this._renderReplayBar(host);
      });
      modeBtns.appendChild(b);
    }
    bar.appendChild(modeBtns);

    const speedSel = document.createElement('select');
    speedSel.className = 'sel-sm';
    speedSel.setAttribute('aria-label', t('replay.speed'));
    for (const sp of REPLAY_SPEEDS) {
      const opt = document.createElement('option');
      opt.value = String(sp);
      opt.textContent = `${sp}×`;
      opt.selected = this.replay.speed === sp;
      speedSel.appendChild(opt);
    }
    speedSel.addEventListener('change', () => {
      this.replay.speed = Number(speedSel.value) || 1;
    });
    bar.appendChild(speedSel);

    const prog = document.createElement('div');
    prog.className = 'replay-prog';
    prog.style.flex = '1';
    prog.style.minWidth = '120px';
    prog.style.marginTop = '0';
    const fill = document.createElement('i');
    const total = Math.max(1, rec.events.length);
    fill.style.width = `${((this.replay.index / total) * 100).toFixed(1)}%`;
    prog.appendChild(fill);
    prog.addEventListener('click', (ev) => {
      const rect = prog.getBoundingClientRect();
      const ratio = Math.max(0, Math.min(1, (ev.clientX - rect.left) / Math.max(1, rect.width)));
      this.replay.index = Math.round(ratio * rec.events.length);
      this._applyReplayFrame(this.replay.index);
      fill.style.width = `${((this.replay.index / total) * 100).toFixed(1)}%`;
    });
    bar.appendChild(prog);

    const closeBtn = document.createElement('button');
    closeBtn.type = 'button';
    closeBtn.className = 'btn btn-sm';
    closeBtn.textContent = t('replay.close');
    closeBtn.addEventListener('click', () => {
      this.stopReplay();
      host.replaceChildren();
      if (this.engine.state === 'done') {
        this.dom.textCanvas.hidden = true;
      }
      this.updateLive();
    });
    bar.appendChild(closeBtn);

    host.appendChild(bar);
  }

  _pauseReplay(host) {
    if (this.replay.timerId != null) {
      clearTimeout(this.replay.timerId);
      this.replay.timerId = null;
    }
    this.replay.playing = false;
    this._renderReplayBar(host);
  }

  _playReplay(host) {
    const rec = this.replay.record;
    if (!rec || !rec.events.length) return;
    this.replay.playing = true;
    this._renderReplayBar(host);

    const step = () => {
      if (!this.replay.playing || !this.replay.active) return;
      if (this.replay.index >= rec.events.length) {
        this._pauseReplay(host);
        return;
      }
      const ev = rec.events[this.replay.index];
      this.replay.index++;
      this._applyReplayFrame(this.replay.index);
      if (ev && !ev.bs && ev.k) {
        this.keyboard.flashKey(ev.k, Boolean(ev.ok));
      }
      const progFill = host.querySelector('.replay-prog i');
      if (progFill) {
        progFill.style.width = `${((this.replay.index / Math.max(1, rec.events.length)) * 100).toFixed(1)}%`;
      }
      if (this.replay.index >= rec.events.length) {
        this._pauseReplay(host);
        return;
      }
      const nextEv = rec.events[this.replay.index];
      let delayMs = 65;
      if (this.replay.mode === 'realtime' && ev && nextEv && nextEv.ts != null && ev.ts != null) {
        delayMs = Math.max(16, Math.min(1200, nextEv.ts - ev.ts));
      } else if (this.replay.mode === 'fast') {
        delayMs = 45;
      }
      delayMs = Math.max(12, delayMs / this.replay.speed);
      this.replay.timerId = setTimeout(step, delayMs);
    };
    this.replay.timerId = setTimeout(step, 50);
  }

  _applyReplayFrame(eventCount) {
    const rec = this.replay.record;
    if (!rec) return;
    let state = this.replay.progress;
    if (!state || state.record !== rec || eventCount < state.count) {
      state = { record: rec, count: 0, marks: [], pos: 0, wrongChar: '' };
      this.replay.progress = state;
    }
    while (state.count < eventCount && state.count < rec.events.length) {
      const ev = rec.events[state.count++];
      if (ev.bs) continue;
      state.marks[ev.p] ??= Boolean(ev.ok);
      if (ev.ok) state.pos = Math.max(state.pos, ev.p + 1);
      state.wrongChar = ev.ok ? '' : ev.k;
    }
    this._paintProgress(state.pos, state.marks, state.wrongChar, false);
  }
}
