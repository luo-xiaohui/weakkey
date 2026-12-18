import { COLD_SESSIONS } from '../core/constants.js';
import { extractDrillWords, computeSummary } from '../core/metrics_engine.js';
import { t } from '../i18n/index.js';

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
    this.showTip = showTip;
    this.hideTip = hideTip;

    this.charEls = [];
    this.lastRenderedPos = -1;
    this.lastPacePos = -1;
    this.lastSummary = null;
    this.hasPendingChanges = false;
    this.coldRevealData = null;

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

    if (rec.pace != null) {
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

    const frag = document.createDocumentFragment();
    for (let i = 0; i < text.length; i++) {
      const span = document.createElement('span');
      span.className = 'ch';
      span.textContent = text[i];

      if (highlightFocus) {
        if (isLetter && focusSet.has(text[i])) {
          span.classList.add('focus');
        } else if (isBigram) {
          const prevBg = i > 0 ? text.slice(i - 1, i + 1) : '';
          const nextBg = i + 1 < text.length ? text.slice(i, i + 2) : '';
          if (focusSet.has(prevBg) || focusSet.has(nextBg)) {
            span.classList.add('focus');
          }
        }
      }
      this.charEls.push(span);
      frag.appendChild(span);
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
      settings.paceOn && rec.pace != null && this.engine.state === 'running'
        ? this.engine.paceTargetPos()
        : -1;

    for (let i = 0; i < this.charEls.length; i++) {
      const el = this.charEls[i];
      el.classList.toggle('cur', i === pos && this.engine.state !== 'done');
      el.classList.toggle('wrong', i === pos && this.engine.lastKeyWrong && this.engine.state !== 'done');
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
    const pct =
      rec.mode === 'test'
        ? m.remainingSec != null
          ? Math.max(0, Math.min(100, ((60 - m.remainingSec) / 60) * 100))
          : 0
        : m.totalChars > 0
          ? Math.max(0, Math.min(100, (m.completedChars / m.totalChars) * 100))
          : 0;
    this.dom.progBar.style.width = `${pct.toFixed(1)}%`;

    const host = this.dom.liveMetrics;
    host.replaceChildren();

    const addMetric = (label, value, cls = '') => {
      const box = document.createElement('span');
      box.className = `lm ${cls}`.trim();
      const valEl = document.createElement('b');
      valEl.textContent = value;
      const lblEl = document.createElement('small');
      lblEl.textContent = label;
      box.appendChild(valEl);
      box.appendChild(lblEl);
      host.appendChild(box);
    };

    if (rec.mode === 'test') {
      addMetric('s', m.remainingSec != null ? `${m.remainingSec}s` : '60s');
    }
    addMetric(t('metric.wpm'), m.wpm > 0 ? m.wpm.toFixed(0) : '0');
    addMetric(t('metric.acc'), `${(m.acc * 100).toFixed(1)}%`);
    addMetric(t('metric.streak'), String(m.streak));

    if (m.paceDeltaChars != null) {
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
    this.dom.practiceHint.textContent = t('practice.done_hint');
    this._renderResultPanel(record, this.lastSummary);
  }

  _renderResultPanel(record, summary) {
    const panel = this.dom.resultPanel;
    panel.hidden = false;
    panel.replaceChildren();

    const settings = this.getSettings();
    const accPct = summary.acc * 100;
    const accPass = accPct >= settings.targetAcc;

    const kpis = document.createElement('div');
    kpis.className = 'res-grid';

    const addKpi = (label, val, sub = '', cls = '') => {
      const card = document.createElement('div');
      card.className = 'res-kpi';
      const l = document.createElement('div');
      l.className = 'sub';
      l.textContent = label;
      const v = document.createElement('div');
      v.className = `res-val ${cls}`.trim();
      v.textContent = val;
      card.appendChild(l);
      card.appendChild(v);
      if (sub) {
        const s = document.createElement('div');
        s.className = `sub ${cls}`.trim();
        s.textContent = sub;
        card.appendChild(s);
      }
      kpis.appendChild(card);
    };

    addKpi(t('metric.wpm'), summary.wpm.toFixed(1));
    addKpi(
      t('metric.acc'),
      `${accPct.toFixed(1)}%`,
      accPass ? t('result.acc_pass') : t('result.acc_miss', { t: settings.targetAcc }),
      accPass ? 'good' : 'bad'
    );
    const avgLatMs =
      summary.inLat != null && Number.isFinite(summary.inLat)
        ? summary.inLat
        : Number.isFinite(summary.meanLat)
          ? summary.meanLat
          : 0;
    addKpi(t('metric.avg_lat'), `${Math.round(avgLatMs)}ms`);
    addKpi(t('metric.streak'), String(summary.maxStreak));
    addKpi(t('metric.hesitations'), String(summary.hesitations));
    addKpi(t('metric.backspaces'), String(summary.backspaces));
    if (summary.rhythmIqr > 0) {
      addKpi(t('metric.rhythm_iqr'), summary.rhythmIqr.toFixed(2));
    }
    panel.appendChild(kpis);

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

    const replayHost = document.createElement('div');
    panel.appendChild(replayHost);
  }

  _toggleReplay(record, host) {
    if (this.replay.active) {
      this.stopReplay();
      host.replaceChildren();
      this._syncCursorAndLookahead();
      return;
    }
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
    for (let i = 0; i < eventCount && i < rec.events.length; i++) {
      const ev = rec.events[i];
      if (ev.bs) continue;
      if (ev.p >= 0 && ev.p < firstTry.length && firstTry[ev.p] === null) {
        firstTry[ev.p] = Boolean(ev.ok);
      }
      if (ev.ok) {
        pos = Math.max(pos, ev.p + 1);
        lastWrong = false;
      } else {
        lastWrong = true;
      }
    }

    for (let i = 0; i < this.charEls.length; i++) {
      const el = this.charEls[i];
      el.classList.toggle('cur', i === pos && pos < rec.text.length);
      el.classList.toggle('wrong', i === pos && lastWrong);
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
