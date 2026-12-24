import { extractDrillWords } from '../core/metrics_engine.js';
import { capabilities, defaultSchemeForTrack } from '../core/canonical_v3.js';
import { generateDrillV3 } from '../core/session_gen.js';
import { t } from '../i18n/index.js';
import { schemeLabel } from './deck_picker.js';
import { drillLabelKey, formatV3UnitLabel, modeLabelForTrack } from './unit_label.js';

const REPLAY_SPEEDS = [0.5, 1, 2, 4];
const RECORD_OVERSCAN = 8;

function formatDateTime(ms) {
  if (!ms) return '\u2014';
  const d = new Date(ms);
  const pad = (n) => String(n).padStart(2, '0');
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())} ${pad(d.getHours())}:${pad(d.getMinutes())}`;
}

// Records page: virtual list, inline replay and deletion.
// Mixed into StatsView, so `this` is the view.
export const recordsPage = {
  _renderRecords(container, sessions, summaries) {
    const list = sessions.slice().reverse();
    if (!this.selectedRecordId || !list.some((s) => s.id === this.selectedRecordId)) {
      this.selectedRecordId = list.length ? list[0].id : null;
    }
    const shell = document.createElement('div');
    shell.className = 'box rec-shell';
    const vscroll = document.createElement('div');
    vscroll.className = 'rec-vscroll';
    const tbl = document.createElement('table');
    tbl.className = 'rec-tbl';
    const colWidths = ['13%', '17%', '20%', '11%', '9%', '14%', '16%'];
    const colgroup = document.createElement('colgroup');
    for (const w of colWidths) {
      const col = document.createElement('col');
      col.style.width = w;
      colgroup.appendChild(col);
    }
    tbl.appendChild(colgroup);
    const speedUnits = new Set(list.map((s) => capabilities(s.track || 'en').speedUnit));
    const speedHeader = speedUnits.size === 1
      ? (speedUnits.has('CpmHanzi') ? t('metric.cpm') : speedUnits.has('CpmChars') ? t('metric.cpm_chars') : t('col.wpm'))
      : (list.length > 0 ? t('col.speed') : t('col.wpm'));
    const thead = document.createElement('thead');
    const htr = document.createElement('tr');
    for (const label of [
      t('col.mode'),
      t('col.date'),
      t('col.focus_btn'),
      speedHeader,
      t('col.acc'),
      t('col.rhythm'),
      t('col.tag'),
    ]) {
      const th = document.createElement('th');
      th.textContent = label;
      htr.appendChild(th);
    }
    thead.appendChild(htr);
    tbl.appendChild(thead);
    const tbody = document.createElement('tbody');
    tbl.appendChild(tbody);
    vscroll.appendChild(tbl);
    shell.appendChild(vscroll);
    const replayDrawer = document.createElement('div');
    replayDrawer.className = 'rec-replay-drawer';
    replayDrawer.hidden = true;
    shell.appendChild(replayDrawer);
    const foot = document.createElement('div');
    foot.className = 'rec-foot';
    const footLeft = document.createElement('div');
    footLeft.className = 'rec-foot-left';
    const replayBtn = document.createElement('button');
    replayBtn.type = 'button';
    replayBtn.className = 'btn btn-sm';
    replayBtn.textContent = t('result.replay');
    const drillBtn = document.createElement('button');
    drillBtn.type = 'button';
    drillBtn.className = 'btn btn-sm';
    const delBtn = document.createElement('button');
    delBtn.type = 'button';
    delBtn.className = 'btn btn-sm';
    const hintSpan = document.createElement('span');
    hintSpan.className = 'sub';
    hintSpan.textContent = t('records.dblclick_hint');
    footLeft.appendChild(replayBtn);
    footLeft.appendChild(drillBtn);
    if (!this.isDemoMode() && this.onDeleteSession) {
      footLeft.appendChild(delBtn);
    }
    footLeft.appendChild(hintSpan);
    const footRight = document.createElement('span');
    footRight.className = 'sub tnum';
    footRight.textContent = t('records.count', { n: list.length });
    foot.appendChild(footLeft);
    foot.appendChild(footRight);
    shell.appendChild(foot);
    container.appendChild(shell);
    const getSelected = () => list.find((s) => s.id === this.selectedRecordId) || null;
    const updateFooter = () => {
      const sel = getSelected();
      const sum = sel ? summaries.get(sel.id) : null;
      replayBtn.disabled = !sel;
      if (sel && sum && sel.mode !== 'custom' && sel.mode !== 'affix') {
        const useV3Drill = (sel.track || 'en') !== 'en' || Boolean(sel.bankId);
        const words = useV3Drill
          ? (generateDrillV3(sel, sum).drillWords || [])
          : extractDrillWords(sel, sum);
        if (words.length > 0) {
          drillBtn.hidden = false;
          drillBtn.textContent = t(drillLabelKey(sel.track), { n: words.length });
        } else {
          drillBtn.hidden = true;
        }
      } else {
        drillBtn.hidden = true;
      }
      if (!this.isDemoMode() && this.onDeleteSession) {
        delBtn.disabled = !sel;
        const armed = sel && this.pendingDeleteId === sel.id;
        delBtn.className = armed ? 'btn btn-sm danger' : 'btn btn-sm';
        delBtn.textContent = armed ? t('records.delete_armed') : t('rec.delete');
      }
    };
    const openReplayFor = (record) => {
      if (!record) return;
      this._openInlineRecordReplay(record, replayDrawer);
    };
    replayBtn.addEventListener('click', () => {
      const sel = getSelected();
      if (!sel) return;
      if (!replayDrawer.hidden && replayDrawer.dataset.recordId === sel.id) {
        this._stopRecordReplay();
        replayDrawer.hidden = true;
        replayDrawer.replaceChildren();
        delete replayDrawer.dataset.recordId;
        return;
      }
      openReplayFor(sel);
    });
    drillBtn.addEventListener('click', () => {
      const sel = getSelected();
      if (!sel) return;
      const sum = summaries.get(sel.id);
      if (sum) this.onStartDrill(sel, sum);
    });
    delBtn.addEventListener('click', async () => {
      if (this.deleting) return;
      const sel = getSelected();
      if (!sel) return;
      if (this.pendingDeleteId === sel.id) {
        const selIdx = list.findIndex((s) => s.id === sel.id);
        const nextSel =
          selIdx >= 0 && selIdx + 1 < list.length
          ? list[selIdx + 1].id
          : selIdx > 0
          ? list[selIdx - 1].id
          : null;
        this.deleting = true;
        delBtn.disabled = true;
        this.pendingScrollTop = vscroll.scrollTop;
        this.pendingDeleteId = null;
        try {
          await this.onDeleteSession(sel.id, nextSel);
        } finally {
          this.deleting = false;
          delBtn.disabled = false;
        }
      } else {
        this.pendingDeleteId = sel.id;
        updateFooter();
      }
    });
    const renderVisibleSlice = () => {
      const total = list.length;
      const scrollTop = vscroll.scrollTop || 0;
      const viewH = vscroll.clientHeight || 420;
      const startIdx = Math.max(0, Math.floor(scrollTop / this.recordRowHeight) - RECORD_OVERSCAN);
      const endIdx = Math.min(total, Math.ceil((scrollTop + viewH) / this.recordRowHeight) + RECORD_OVERSCAN);
      const frag = document.createDocumentFragment();
      if (startIdx > 0) {
        const topTr = document.createElement('tr');
        topTr.className = 'rec-spacer';
        const topTd = document.createElement('td');
        topTd.colSpan = 7;
        topTd.style.height = `${startIdx * this.recordRowHeight}px`;
        topTr.appendChild(topTd);
        frag.appendChild(topTr);
      }
      for (let i = startIdx; i < endIdx; i++) {
        const s = list[i];
        const sum = summaries.get(s.id);
        const tr = document.createElement('tr');
        tr.className = `rec-vrow${s.id === this.selectedRecordId ? ' sel' : ''}`;
        tr.dataset.id = s.id;
        const trTrack = s.track || 'en';
        const rowUnit = capabilities(trTrack).speedUnit;
        const focusText = Array.isArray(s.focus) && s.focus.length ? s.focus.map(k=>formatV3UnitLabel(k,trTrack)).join(' · ') : '\u2014';
        let speedText = '\u2014';
        if (rowUnit === 'CpmHanzi') {
          const cpm = sum?.speed;
          speedText = cpm != null ? `${cpm.toFixed(1)} ${t('metric.cpm')}` : '\u2014';
        } else if (rowUnit === 'CpmChars') {
          const cpm = sum?.speed;
          speedText = cpm != null ? `${cpm.toFixed(1)} ${t('metric.cpm_chars')}` : '\u2014';
        } else if (sum) {
          speedText = `${sum.wpm.toFixed(1)} WPM`;
        }
        if (speedUnits.size === 1) speedText = speedText.split(' ')[0]; // The header names the unit.
        const accText = sum ? `${(sum.acc * 100).toFixed(1)}%` : '\u2014';
        const iqrPct = sum && sum.rhythmIqr > 0 ? `${Math.round(sum.rhythmIqr * 100)}%` : '\u2014';
        const hesText = sum ? String(sum.hesitations) : '0';
        const tagParts = [];
        if (trTrack === 'zh-quanpin') tagParts.push(t('track.zh-quanpin'));
        else if (trTrack === 'zh-shuangpin') {
          tagParts.push(t('track.zh-shuangpin'));
          tagParts.push(schemeLabel(s.schemeId || defaultSchemeForTrack(trTrack)));
        } else if (trTrack === 'code' || trTrack === 'keys') {
          tagParts.push(t(`track.${trTrack}`));
          tagParts.push(schemeLabel(s.schemeId || defaultSchemeForTrack(trTrack)));
        } else tagParts.push(t('track.en'));
        if (s.source === 'sandbox') tagParts.push(t('badge.sandbox'));
        if (s.tag || (s.layout && s.layout !== 'qwerty')) tagParts.push(s.tag || t(`layout.${s.layout.replace('-', '_')}`));
        const tagText = tagParts.join(' · ');
        const values = [
          modeLabelForTrack(s.mode, trTrack),
          formatDateTime(s.startedAt),
          focusText,
          speedText,
          accText,
          `${iqrPct} / ${hesText}`,
          tagText,
        ];
        for (let c = 0; c < values.length; c++) {
          const td = document.createElement('td');
          if (c === 0) {
            const tag = document.createElement('span');
            tag.className = 'tag';
            tag.textContent = values[c];
            td.appendChild(tag);
          } else {
            if (c === 1 || c === 6) td.className = 'sub';
            td.textContent = values[c];
          }
          tr.appendChild(td);
        }
        tr.addEventListener('click', () => {
          if (this.selectedRecordId !== s.id) {
            this.selectedRecordId = s.id;
            this.pendingDeleteId = null;
            for (const row of tbody.querySelectorAll('tr.rec-vrow')) {
              row.classList.toggle('sel', row.dataset.id === s.id);
            }
            updateFooter();
          }
        });
        tr.addEventListener('dblclick', () => {
          this.selectedRecordId = s.id;
          this.pendingDeleteId = null;
          for (const row of tbody.querySelectorAll('tr.rec-vrow')) {
            row.classList.toggle('sel', row.dataset.id === s.id);
          }
          updateFooter();
          openReplayFor(s);
        });
        frag.appendChild(tr);
      }
      if (endIdx < total) {
        const botTr = document.createElement('tr');
        botTr.className = 'rec-spacer';
        const botTd = document.createElement('td');
        botTd.colSpan = 7;
        botTd.style.height = `${(total - endIdx) * this.recordRowHeight}px`;
        botTr.appendChild(botTd);
        frag.appendChild(botTr);
      }
      tbody.replaceChildren(frag);
    };
    let scrollRaf = false;
    vscroll.addEventListener('scroll', () => {
      if (scrollRaf) return;
      scrollRaf = true;
      requestAnimationFrame(() => {
        scrollRaf = false;
        renderVisibleSlice();
      });
    });
    updateFooter();
    renderVisibleSlice();
    if (this.pendingScrollTop != null) {
      const target = this.pendingScrollTop;
      this.pendingScrollTop = null;
      vscroll.scrollTop = Math.max(0, Math.min(target, vscroll.scrollHeight - vscroll.clientHeight));
      renderVisibleSlice();
    }
    if (typeof ResizeObserver !== 'undefined') {
      const ro = new ResizeObserver(() => renderVisibleSlice());
      ro.observe(vscroll);
      this.activeDisposers.push(() => ro.disconnect());
    }
  },

  _openInlineRecordReplay(record, host) {
    this._stopRecordReplay();
    host.hidden = false;
    host.dataset.recordId = record.id;
    host.replaceChildren();
    const state = {
      playing: true,
      mode: 'realtime',
      speed: 2,
      index: 0,
    };
    const titleEl = document.createElement('div');
    titleEl.className = 'sub';
    titleEl.style.marginBottom = '6px';
    titleEl.textContent = t('records.replay_title', {
      mode: modeLabelForTrack(record.mode, record.track || 'en'),
      date: formatDateTime(record.startedAt),
    });
    host.appendChild(titleEl);
    const textBox = document.createElement('div');
    textBox.className = 'rec-replay-text';
    const charEls = [];
    for (let i = 0; i < record.text.length; i++) {
      const sp = document.createElement('span');
      sp.className = 'ch';
      sp.textContent = record.text[i];
      charEls.push(sp);
      textBox.appendChild(sp);
    }
    host.appendChild(textBox);
    const bar = document.createElement('div');
    bar.className = 'replay-bar';
    host.appendChild(bar);
    const applyFrame = (count) => {
      const ft = new Array(record.text.length).fill(null);
      let pos = 0;
      let wrong = false;
      for (let i = 0; i < count && i < record.events.length; i++) {
        const ev = record.events[i];
        if (ev.bs) continue;
        if (ev.p >= 0 && ev.p < ft.length && ft[ev.p] === null) ft[ev.p] = Boolean(ev.ok);
        if (ev.ok) {
          pos = Math.max(pos, ev.p + 1);
          wrong = false;
        } else {
          wrong = true;
        }
      }
      for (let i = 0; i < charEls.length; i++) {
        const el = charEls[i];
        el.classList.toggle('cur', i === pos && pos < record.text.length);
        el.classList.toggle('wrong', i === pos && wrong);
        if (i < pos) {
          el.classList.toggle('ok', ft[i] === true);
          el.classList.toggle('err', ft[i] === false);
        } else {
          el.classList.remove('ok', 'err');
        }
      }
    };
    const drawBar = () => {
      bar.replaceChildren();
      const playBtn = document.createElement('button');
      playBtn.type = 'button';
      playBtn.className = 'btn btn-sm primary';
      playBtn.textContent = state.playing ? t('replay.pause') : t('replay.play');
      playBtn.addEventListener('click', () => {
        if (state.playing) {
          state.playing = false;
          this._stopRecordReplay();
          drawBar();
        } else {
          if (state.index >= record.events.length) state.index = 0;
          state.playing = true;
          drawBar();
          tick();
        }
      });
      bar.appendChild(playBtn);
      for (const [mk, ml] of [
        ['realtime', t('replay.realtime')],
        ['fast', t('replay.fast')],
      ]) {
        const b = document.createElement('button');
        b.type = 'button';
        b.className = `btn btn-sm${state.mode === mk ? ' on' : ''}`;
        b.textContent = ml;
        b.addEventListener('click', () => {
          state.mode = mk;
          drawBar();
        });
        bar.appendChild(b);
      }
      const sel = document.createElement('select');
      sel.className = 'sel-sm';
      for (const sp of REPLAY_SPEEDS) {
        const opt = document.createElement('option');
        opt.value = String(sp);
        opt.textContent = `${sp}\u00d7`;
        opt.selected = state.speed === sp;
        sel.appendChild(opt);
      }
      sel.addEventListener('change', () => {
        state.speed = Number(sel.value) || 1;
      });
      bar.appendChild(sel);
      const prog = document.createElement('div');
      prog.className = 'replay-prog';
      const fill = document.createElement('i');
      fill.style.width = `${((state.index / Math.max(1, record.events.length)) * 100).toFixed(1)}%`;
      prog.appendChild(fill);
      prog.addEventListener('click', (ev) => {
        const rect = prog.getBoundingClientRect();
        const r = Math.max(0, Math.min(1, (ev.clientX - rect.left) / Math.max(1, rect.width)));
        state.index = Math.round(r * record.events.length);
        applyFrame(state.index);
        fill.style.width = `${((state.index / Math.max(1, record.events.length)) * 100).toFixed(1)}%`;
      });
      bar.appendChild(prog);
      const closeBtn = document.createElement('button');
      closeBtn.type = 'button';
      closeBtn.className = 'btn btn-sm';
      closeBtn.textContent = t('replay.close');
      closeBtn.addEventListener('click', () => {
        this._stopRecordReplay();
        host.hidden = true;
        host.replaceChildren();
        delete host.dataset.recordId;
      });
      bar.appendChild(closeBtn);
    };
    const tick = () => {
      if (!state.playing) return;
      if (state.index >= record.events.length) {
        state.playing = false;
        drawBar();
        return;
      }
      const ev = record.events[state.index];
      state.index++;
      applyFrame(state.index);
      const fill = bar.querySelector('.replay-prog i');
      if (fill) {
        fill.style.width = `${((state.index / Math.max(1, record.events.length)) * 100).toFixed(1)}%`;
      }
      const nextEv = record.events[state.index];
      let delay = 25;
      if (nextEv && state.mode === 'realtime') {
        delay = Math.min(900, Math.max(12, ((nextEv.ts - ev.ts) || 60) / state.speed));
      } else {
        delay = Math.max(8, 36 / state.speed);
      }
      this.activeReplayTimer = setTimeout(tick, delay);
    };
    applyFrame(0);
    drawBar();
    tick();
  },

  _stopRecordReplay() {
    if (this.activeReplayTimer != null) {
      clearTimeout(this.activeReplayTimer);
      this.activeReplayTimer = null;
    }
  },
};
