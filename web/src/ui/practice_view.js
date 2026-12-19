import { COLD_SESSIONS, isAccOk } from '../core/constants.js';
import { visibleChar } from '../core/keyboard_layout.js';
import { aggregate, computeSummary, extractDrillWords } from '../core/metrics_engine.js';
import { getLang, t } from '../i18n/index.js';

const REPLAY_SPEEDS = [0.5, 1, 2, 4];

function findWordBounds(text, pos) {
  let start = pos;
  while (start > 0 && text[start - 1] !== ' ') start--;
  let end = pos;
  while (end < text.length && text[end] !== ' ') end++;
  return [start, end];
}

function findNextWordBounds(text, pos) {
  const [, curEnd] = findWordBounds(text, pos);
  if (curEnd >= text.length) return [-1, -1];
  let start = curEnd + 1;
  while (start < text.length && text[start] === ' ') start++;
  if (start >= text.length) return [-1, -1];
  let end = start;
  while (end < text.length && text[end] !== ' ') end++;
  return [start, end];
}

export class PracticeView {
  constructor(
    dom,
    {
      engine,
      keyboard,
      getSettings,
      getAdaptiveCount,
      onOpenDetail,
      onClearManual,
      onApplyPending,
      onStartDrill,
      onRestart,
      onNext,
      onDismissColdReveal,
      onToggleSessionHeatmap,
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
    this.onClearManual = onClearManual;
    this.onApplyPending = onApplyPending;
    this.onStartDrill = onStartDrill;
    this.onRestart = onRestart;
    this.onNext = onNext;
    this.onDismissColdReveal = onDismissColdReveal;
    this.onToggleSessionHeatmap = onToggleSessionHeatmap || (() => {});
    this.showTip = showTip;
    this.hideTip = hideTip;

    this.charEls = [];
    this.lastRenderedPos = -1;
    this.lastPacePos = -1;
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

    // Adaptive keyboard collapse on done state via ResizeObserver
    this._kbdResizeObserver = null;
    if (typeof ResizeObserver !== 'undefined' && this.dom.practiceView) {
      this._kbdResizeObserver = new ResizeObserver(() => {
        if (this.engine.state === 'done') {
          this._syncDoneKeyboardVisibility();
        }
      });
      this._kbdResizeObserver.observe(this.dom.practiceView);
    }
  }

  _setKeyboardCollapsed(collapsed) {
    const kbdFoot = this.dom.kbdWrap && this.dom.kbdWrap.nextElementSibling;
    if (this.dom.kbdWrap) this.dom.kbdWrap.classList.toggle('collapsed', collapsed);
    if (kbdFoot && kbdFoot.classList.contains('kbdfoot')) {
      kbdFoot.classList.toggle('collapsed', collapsed);
    }
  }

  _syncDoneKeyboardVisibility() {
    if (this.sessionHeatmapOpen) {
      this._setKeyboardCollapsed(false);
      return;
    }
    const vh = typeof window !== 'undefined' ? window.innerHeight : 900;
    const compact = vh < 880;
    this._setKeyboardCollapsed(compact);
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
    if (!this.hasPendingChanges || this.engine.state !== 'running') {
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
      this.hasPendingChanges = false;
      bar.hidden = true;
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

    const head = document.createElement('div');
    head.className = 'row2';
    head.style.justifyContent = 'space-between';

    const title = document.createElement('strong');
    title.textContent = t('focus.cold_reveal_title');
    head.appendChild(title);

    const dismiss = document.createElement('button');
    dismiss.type = 'button';
    dismiss.className = 'btn btn-sm';
    dismiss.textContent = '×';
    dismiss.addEventListener('click', () => {
      this.coldRevealData = null;
      card.hidden = true;
      this.onDismissColdReveal();
    });
    head.appendChild(dismiss);
    card.appendChild(head);

    const desc = document.createElement('div');
    desc.className = 'sub';
    desc.style.margin = '4px 0 8px';
    desc.textContent = t('focus.cold_reveal_desc');
    card.appendChild(desc);

    const chips = document.createElement('div');
    chips.className = 'row2';
    for (const item of this.coldRevealData.letters || []) {
      const chip = document.createElement('button');
      chip.type = 'button';
      chip.className = 'focus-chip';
      chip.textContent = `${item.key} (+${Math.round(item.excess)}ms)`;
      chip.addEventListener('click', () => this.onOpenDetail(true, item.key));
      chips.appendChild(chip);
    }
    for (const item of this.coldRevealData.bigrams || []) {
      const chip = document.createElement('button');
      chip.type = 'button';
      chip.className = 'focus-chip';
      chip.textContent = `${item.key} (+${Math.round(item.excess)}ms)`;
      chip.addEventListener('click', () => this.onOpenDetail(false, item.key));
      chips.appendChild(chip);
    }
    card.appendChild(chips);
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
    this._renderPendingBar();
    this._renderColdReveal();
    this.renderStatusHeader();
    this._buildTextCanvas();
    this.updateLive();
    this.dom.practiceHint.textContent = t('practice.start_hint');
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
      const count = Math.min(COLD_SESSIONS, this.getAdaptiveCount());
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
      left.appendChild(lbl);
      return;
    }

    if (gen.focus && gen.focus.length) {
      const tag = document.createElement('span');
      tag.className = 'sub';
      tag.textContent = gen.manual ? t('focus.manual') : t('focus.auto');
      left.appendChild(tag);

      const isLetter = rec.mode === 'letter';
      for (const fk of gen.focus) {
        const chip = document.createElement('button');
        chip.type = 'button';
        chip.className = 'focus-chip';
        chip.textContent = fk;
        const why = gen.why && gen.why[fk] ? gen.why[fk] : '';
        chip.addEventListener('click', () => this.onOpenDetail(isLetter, fk));
        if (why) {
          chip.addEventListener('mouseenter', (ev) => this.showTip(ev, `${fk}: ${why}`));
          chip.addEventListener('mousemove', (ev) => this.showTip(ev, `${fk}: ${why}`));
          chip.addEventListener('mouseleave', () => this.hideTip());
        }
        left.appendChild(chip);
      }

      if (gen.manual) {
        const backBtn = document.createElement('button');
        backBtn.type = 'button';
        backBtn.className = 'btn btn-sm';
        backBtn.textContent = t('focus.back_to_auto');
        backBtn.addEventListener('click', () => this.onClearManual(rec.mode));
        left.appendChild(backBtn);
      }
    } else {
      const idle = document.createElement('span');
      idle.className = 'sub';
      idle.textContent = t('focus.idle_desc');
      left.appendChild(idle);
    }

    if (this.getSettings().paceOn && rec.pace != null) {
      const paceBadge = document.createElement('span');
      paceBadge.className = 'tag';
      paceBadge.textContent = `${t('metric.pacer')} ${rec.pace} WPM`;
      left.appendChild(paceBadge);
    }
  }

  _buildTextCanvas() {
    const canvas = this.dom.textCanvas;
    const rec = this.engine.record;
    const settings = this.getSettings();
    this.charEls = [];
    this.lastRenderedPos = -1;
    this.lastPacePos = -1;
    if (!rec) {
      canvas.replaceChildren();
      return;
    }

    const text = rec.text;
    const focusSet = new Set(rec.focus || []);
    const isLetter = rec.mode === 'letter';
    const isBigram = rec.mode === 'bigram';
    const highlightFocus = Boolean(settings.highlightFocus && focusSet.size);

    const focusMask = new Array(text.length).fill(false);
    if (highlightFocus) {
      for (let i = 0; i < text.length; i++) {
        if (text[i] === ' ') continue;
        if (isLetter && focusSet.has(text[i])) {
          focusMask[i] = true;
        } else if (isBigram) {
          const prevBg = i > 0 ? text.slice(i - 1, i + 1) : '';
          const nextBg = i + 1 < text.length ? text.slice(i, i + 2) : '';
          if (focusSet.has(prevBg) || focusSet.has(nextBg)) {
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
      }
      const span = document.createElement('span');
      span.className = 'ch';
      span.textContent = ch === ' ' ? '\u00a0' : ch;

      if (focusMask[i]) {
        span.classList.add('focus');
        if (i > 0 && focusMask[i - 1] && text[i - 1] !== ' ') {
          span.classList.add('focus-join-l');
        }
        if (i + 1 < text.length && focusMask[i + 1] && text[i + 1] !== ' ') {
          span.classList.add('focus-join-r');
        }
      }
      this.charEls.push(span);
      wordEl.appendChild(span);

      if (ch === ' ') {
        wordEl = null;
        frag.appendChild(document.createElement('wbr'));
      }
    }
    canvas.replaceChildren(frag);
    this._syncCursorAndLookahead();
  }

  _syncCursorAndLookahead() {
    const rec = this.engine.record;
    if (!rec) return;
    const settings = this.getSettings();
    const pos = this.engine.pos;
    const text = rec.text;

    const [nextStart, nextEnd] =
      settings.lookahead && this.engine.state !== 'done'
        ? findNextWordBounds(text, pos)
        : [-1, -1];

    const pacePos =
      settings.paceOn && settings.paceCaret && rec.pace != null && this.engine.state === 'running'
        ? this.engine.paceTargetPos()
        : -1;

    for (let i = 0; i < this.charEls.length; i++) {
      const el = this.charEls[i];
      const isCur = i === pos && this.engine.state !== 'done';
      const isWrong = isCur && this.engine.lastKeyWrong;
      el.classList.toggle('cur', isCur);
      el.classList.toggle('wrong', isWrong);
      if (isWrong && this.engine.lastWrongChar) {
        el.dataset.typed = this.engine.lastWrongChar === ' ' ? '␣' : this.engine.lastWrongChar;
      } else {
        delete el.dataset.typed;
      }
      el.classList.toggle('pace', i === pacePos && pacePos !== pos);
      el.classList.toggle('next-word', i >= nextStart && i < nextEnd);
      if (i < pos) {
        const ft = this.engine.firstTry[i];
        el.classList.toggle('ok', ft === true);
        el.classList.toggle('err', ft === false);
      } else {
        el.classList.remove('ok', 'err');
      }
    }

    if (pos < this.charEls.length && this.engine.state !== 'done') {
      const curEl = this.charEls[pos];
      if (curEl && typeof curEl.scrollIntoView === 'function') {
        curEl.scrollIntoView({ block: 'nearest', inline: 'nearest' });
      }
      this.keyboard.highlightNext(text[pos]);
    } else {
      this.keyboard.highlightNext('');
    }
    this.lastRenderedPos = pos;
    this.lastPacePos = pacePos;
  }

  updateLive() {
    const rec = this.engine.record;
    if (!rec) return;
    this._syncCursorAndLookahead();
    this._renderPendingBar();

    const m = this.engine.liveMetrics();
    if (this.engine.state === 'running') {
      this.dom.practiceHint.textContent = t('practice.typing_hint');
    } else if (this.engine.state === 'ready') {
      this.dom.practiceHint.textContent = t('practice.start_hint');
    }

    const settings = this.getSettings();
    const host = this.dom.liveMetrics;
    host.replaceChildren();

    const addMetric = (label, value, cls = '') => {
      const box = document.createElement('span');
      box.className = `lm ${cls}`.trim();
      const valEl = document.createElement('b');
      valEl.textContent = value;
      box.appendChild(valEl);
      if (label) {
        const lblEl = document.createElement('small');
        lblEl.textContent = label;
        box.appendChild(lblEl);
      }
      host.appendChild(box);
    };

    if (rec.mode === 'test') {
      const sec = m.remainingSec != null ? m.remainingSec : 60;
      addMetric('', `${sec}s`, sec <= 10 ? 'warn' : '');
    }
    addMetric(t('metric.wpm'), m.wpm > 0 ? m.wpm.toFixed(0) : '0');
    addMetric(t('metric.acc'), `${(m.acc * 100).toFixed(1)}%`);
    addMetric(t('metric.streak'), String(m.streak));

    if (settings.paceOn && m.paceDeltaChars != null) {
      const txt =
        m.paceDeltaChars >= 0
          ? t('result.pace_ahead', { n: m.paceDeltaChars })
          : t('result.pace_behind', { n: m.paceDeltaChars });
      addMetric(t('metric.pacer'), txt, m.paceDeltaChars >= 0 ? 'good' : 'bad');
    }
  }

  renderResult(record, summary) {
    this.lastSummary = summary || computeSummary(record);
    this.updateLive();
    this.dom.textCanvas.hidden = true;
    this.dom.practiceHint.textContent = t('practice.done_hint');
    this._renderResultPanel(record, this.lastSummary);
    this._syncDoneKeyboardVisibility();
  }

  _buildSessionWeakItems(record) {
    const agg = aggregate([record]);
    const isBigram = record.mode === 'bigram';
    const src = isBigram ? agg.bigrams : agg.letters;
    return Object.entries(src || {})
      .map(([key, item]) => {
        const lat = item.latN > 0 ? item.latSum / item.latN : null;
        const errRate = item.n > 0 ? (item.err / item.n) * 100 : 0;
        const score = (lat || 0) + errRate * 12;
        return { key, n: item.n, lat, errRate, score, isLetter: !isBigram };
      })
      .filter((x) => x.n > 0)
      .sort((a, b) => b.score - a.score)
      .slice(0, 5);
  }

  _renderResultPanel(record, summary) {
    const panel = this.dom.resultPanel;
    panel.hidden = false;
    panel.replaceChildren();

    const settings = this.getSettings();
    const accPct = summary.acc * 100;
    const accPass = isAccOk(summary.acc, settings.targetAcc);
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

    addKpi(t('metric.wpm'), summary.wpm.toFixed(1));
    addKpi(
      t('metric.acc'),
      `${accPct.toFixed(1)}%`,
      accPass ? t('result.acc_pass') : t('result.acc_miss', { t: settings.targetAcc }),
      accPass ? 'ok' : 'no'
    );
    addKpi(t('metric.hesitations'), String(summary.hesitations));
    addKpi(t('metric.errors'), String(summary.errors));
    body.appendChild(kpis);

    // 2. Single-line secondary metrics note
    const iqrPct = Math.round((summary.rhythmIqr || 0) * 100);
    const note = document.createElement('div');
    note.className = 'res-note';
    note.textContent = t('result.note_line', {
      awpm: (summary.activeWpm || summary.wpm).toFixed(1),
      chars: summary.chars,
      err: summary.errors,
      bs: summary.backspaces,
      streak: summary.maxStreak,
      iqr: iqrPct,
    });
    body.appendChild(note);

    // 3. 3 concise borderless advice cards
    const agg = aggregate([record]);
    const weakItems = this._buildSessionWeakItems(record);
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
    };

    if (!accPass) {
      addAdvice(
        t('result.advice_acc_title'),
        t('result.advice_acc_body', { t: settings.targetAcc })
      );
    } else {
      addAdvice(
        t('result.advice_acc_ok_title'),
        t('result.advice_acc_ok_body', {
          t: settings.targetAcc,
          err: summary.errors,
          bs: summary.backspaces,
        })
      );
    }

    if (topWeak) {
      addAdvice(
        t('result.advice_bottleneck_title', { k: visibleChar(topWeak.key, getLang()) }),
        t('result.advice_bottleneck_body', {
          lat: topWeak.lat != null ? Math.round(topWeak.lat) : '\u2014',
          err: topWeak.errRate.toFixed(1),
        })
      );
    } else {
      addAdvice(t('result.advice_clean_title'), t('result.advice_clean_body'));
    }

    addAdvice(
      t('result.advice_rhythm_title'),
      t('result.advice_rhythm_body', {
        hes: summary.hesitations,
        iqr: iqrPct,
        start: startDelta,
      })
    );
    body.appendChild(adviceGrid);

    // 4. 4-column hairline mini-lists (always 4 columns matching Desktop)
    const hasFocus =
      (record.mode === 'letter' || record.mode === 'bigram') &&
      Array.isArray(record.focus) &&
      record.focus.length > 0;
    const colsWrap = document.createElement('div');
    colsWrap.className = 'res-cols';

    const buildMiniCol = (title, rows) => {
      const col = document.createElement('div');
      col.className = 'res-col';
      const head = document.createElement('div');
      head.className = 'res-col-head';
      head.textContent = title;
      col.appendChild(head);

      if (!rows.length) {
        const empty = document.createElement('div');
        empty.className = 'res-mini-empty';
        empty.textContent = t('result.none_short');
        col.appendChild(empty);
      } else {
        for (const r of rows) {
          const row = document.createElement('div');
          row.className = `res-mini-row${r.onClick ? ' click' : ''}`;
          if (r.onClick) row.addEventListener('click', r.onClick);
          const left = document.createElement('span');
          left.className = 'mono';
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
    buildMiniCol(t('result.col_bigrams'), slowBigrams);

    const wrongKeys = Object.entries(agg.letters || {})
      .filter(([, it]) => it.err > 0)
      .map(([k, it]) => ({ key: k, err: it.err, rate: it.n ? (it.err / it.n) * 100 : 0 }))
      .sort((a, b) => b.err - a.err || b.rate - a.rate)
      .slice(0, 5)
      .map((it) => ({
        left: visibleChar(it.key, getLang()),
        right: `${it.err}\u00d7 (${it.rate.toFixed(0)}%)`,
        onClick: () => this.onOpenDetail(true, it.key),
      }));
    buildMiniCol(t('result.col_wrong'), wrongKeys);

    const confPairs = Object.entries(agg.confusions || {})
      .sort((a, b) => b[1] - a[1])
      .slice(0, 5)
      .map(([pair, cnt]) => {
        const [exp, typed] = pair.split('>');
        return {
          left: `${visibleChar(exp, getLang())}\u2192${visibleChar(typed, getLang())}`,
          right: `${cnt}\u00d7`,
          onClick: exp && exp.length === 1 ? () => this.onOpenDetail(true, exp) : null,
        };
      });
    buildMiniCol(t('result.col_confusions'), confPairs);

    if (hasFocus) {
      const isLetter = record.mode === 'letter';
      const src = isLetter ? agg.letters : agg.bigrams;
      const focusRows = record.focus.slice(0, 5).map((fk) => {
        const st = src && src[fk];
        const latTxt = st && st.latN > 0 ? `${Math.round(st.latSum / st.latN)}ms` : '\u2014';
        const errTxt = st && st.n > 0 ? `${((st.err / st.n) * 100).toFixed(0)}%` : '0%';
        return {
          left: fk,
          right: `${latTxt} \u00b7 ${errTxt}`,
          onClick: () => this.onOpenDetail(isLetter, fk),
        };
      });
      buildMiniCol(t('result.col_focus'), focusRows);
    } else {
      buildMiniCol(t('result.col_focus'), []);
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

    const drillWords = extractDrillWords(record, summary);
    if (drillWords.length > 0 && record.mode !== 'custom') {
      const drillBtn = document.createElement('button');
      drillBtn.type = 'button';
      drillBtn.className = 'btn';
      drillBtn.textContent = t('result.drill_btn', { n: drillWords.length });
      drillBtn.addEventListener('click', () => this.onStartDrill(record, summary));
      actions.appendChild(drillBtn);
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

  _toggleReplay(record, host) {
    if (this.replay.active) {
      this.stopReplay();
      host.replaceChildren();
      if (this.engine.state === 'done') {
        this.dom.textCanvas.hidden = true;
      }
      this._syncCursorAndLookahead();
      return;
    }
    this.dom.textCanvas.hidden = false;
    this.replay.active = true;
    this.replay.playing = false;
    this.replay.index = 0;
    this.replay.record = record;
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
      this._syncCursorAndLookahead();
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
    const firstTry = new Array(rec.text.length).fill(null);
    let pos = 0;
    let lastWrong = false;
    let lastWrongChar = '';
    for (let i = 0; i < eventCount && i < rec.events.length; i++) {
      const ev = rec.events[i];
      if (ev.bs) continue;
      if (ev.p >= 0 && ev.p < firstTry.length && firstTry[ev.p] === null) {
        firstTry[ev.p] = Boolean(ev.ok);
      }
      if (ev.ok) {
        pos = Math.max(pos, ev.p + 1);
        lastWrong = false;
        lastWrongChar = '';
      } else {
        lastWrong = true;
        lastWrongChar = ev.k || '';
      }
    }

    for (let i = 0; i < this.charEls.length; i++) {
      const el = this.charEls[i];
      const isCur = i === pos && pos < rec.text.length;
      const isWrong = isCur && lastWrong;
      el.classList.toggle('cur', isCur);
      el.classList.toggle('wrong', isWrong);
      if (isWrong && lastWrongChar) {
        el.dataset.typed = lastWrongChar === ' ' ? '␣' : lastWrongChar;
      } else {
        delete el.dataset.typed;
      }
      el.classList.remove('pace', 'next-word');
      if (i < pos) {
        el.classList.toggle('ok', firstTry[i] === true);
        el.classList.toggle('err', firstTry[i] === false);
      } else {
        el.classList.remove('ok', 'err');
      }
    }
    if (pos < this.charEls.length) {
      this.charEls[pos].scrollIntoView({ block: 'nearest', inline: 'nearest' });
      this.keyboard.highlightNext(rec.text[pos]);
    }
  }
}
