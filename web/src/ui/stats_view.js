import { STATS_RANGES } from '../core/constants.js';
import {
  aggregate,
  computeImpact,
  extractDrillWords,
  filterSessions,
} from '../core/metrics_engine.js';
import { visibleChar } from '../core/keyboard_layout.js';
import { t } from '../i18n/index.js';
import { renderTrendView } from './trend_chart.js';
import { renderScatterSection } from './scatter_plot.js';

const TABS = ['overview', 'trend', 'letters', 'bigrams', 'errors', 'records'];
const MODE_FILTERS = ['all', 'letter', 'bigram', 'test', 'custom'];
const ERROR_KINDS = ['ahead', 'repeat', 'samefinger', 'adjacent', 'samehand', 'crosshand', 'other'];
const REPLAY_SPEEDS = [0.5, 1, 2, 4];

function formatDateTime(ms) {
  if (!ms) return '—';
  const d = new Date(ms);
  const pad = (n) => String(n).padStart(2, '0');
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())} ${pad(d.getHours())}:${pad(d.getMinutes())}`;
}

export class StatsView {
  constructor(
    rootEl,
    {
      getSessions,
      getSummaries,
      getSettings,
      isDemoMode,
      onUpdateSettings,
      onTogglePin,
      onClearPins,
      onOpenDetail,
      onStartDrill,
      onEnterDemo,
      onBackToPractice,
      showTip,
      hideTip,
    }
  ) {
    this.root = rootEl;
    this.getSessions = getSessions;
    this.getSummaries = getSummaries;
    this.getSettings = getSettings;
    this.isDemoMode = isDemoMode;
    this.onUpdateSettings = onUpdateSettings;
    this.onTogglePin = onTogglePin;
    this.onClearPins = onClearPins;
    this.onOpenDetail = onOpenDetail;
    this.onStartDrill = onStartDrill;
    this.onEnterDemo = onEnterDemo;
    this.onBackToPractice = onBackToPractice;
    this.showTip = showTip;
    this.hideTip = hideTip;

    this.activeReplayTimer = null;
  }

  _stopRecordReplay() {
    if (this.activeReplayTimer != null) {
      clearTimeout(this.activeReplayTimer);
      this.activeReplayTimer = null;
    }
  }

  render() {
    this._stopRecordReplay();
    const allSessions = this.getSessions();
    const summaries = this.getSummaries();
    const settings = this.getSettings();
    const filtered = filterSessions(allSessions, settings.statsRange, settings.statsMode);

    this.root.replaceChildren();

    // Top control bar
    const topBar = document.createElement('div');
    topBar.className = 'stats-head';

    const leftGrp = document.createElement('div');
    leftGrp.className = 'row2';

    const backBtn = document.createElement('button');
    backBtn.type = 'button';
    backBtn.className = 'btn';
    backBtn.textContent = `← ${t('nav.back_practice')}`;
    backBtn.addEventListener('click', () => {
      this._stopRecordReplay();
      this.onBackToPractice();
    });
    leftGrp.appendChild(backBtn);

    const rangeSel = document.createElement('select');
    rangeSel.setAttribute('aria-label', t('filter.range_label'));
    for (const r of STATS_RANGES) {
      const opt = document.createElement('option');
      opt.value = r;
      opt.textContent = t(`filter.${r}`);
      opt.selected = settings.statsRange === r;
      rangeSel.appendChild(opt);
    }
    rangeSel.addEventListener('change', () => {
      this.onUpdateSettings({ statsRange: rangeSel.value });
      this.render();
    });
    leftGrp.appendChild(rangeSel);

    const modeSel = document.createElement('select');
    modeSel.setAttribute('aria-label', t('filter.mode_label'));
    for (const m of MODE_FILTERS) {
      const opt = document.createElement('option');
      opt.value = m;
      opt.textContent = t(`mode.${m}`);
      modeSel.appendChild(opt);
      opt.selected = settings.statsMode === m;
    }
    modeSel.addEventListener('change', () => {
      this.onUpdateSettings({ statsMode: modeSel.value });
      this.render();
    });
    leftGrp.appendChild(modeSel);

    topBar.appendChild(leftGrp);
    this.root.appendChild(topBar);

    // Empty state
    if (!filtered.length) {
      const empty = document.createElement('div');
      empty.className = 'box empty-state';
      const h3 = document.createElement('h3');
      h3.textContent = t('stats.empty_title');
      const p = document.createElement('p');
      p.className = 'desc';
      p.textContent = t('stats.empty_desc');
      empty.appendChild(h3);
      empty.appendChild(p);

      if (!this.isDemoMode() && !allSessions.length) {
        const demoBtn = document.createElement('button');
        demoBtn.type = 'button';
        demoBtn.className = 'btn primary';
        demoBtn.textContent = t('demo.try_sample');
        demoBtn.addEventListener('click', () => this.onEnterDemo());
        empty.appendChild(demoBtn);
      }
      this.root.appendChild(empty);
      return;
    }

    // Tab bar
    const tabBar = document.createElement('div');
    tabBar.className = 'tabs';
    for (const tab of TABS) {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = `tab${settings.statsTab === tab ? ' on' : ''}`;
      b.textContent = t(`stats.tab.${tab}`);
      b.addEventListener('click', () => {
        this.onUpdateSettings({ statsTab: tab });
        this.render();
      });
      tabBar.appendChild(b);
    }
    this.root.appendChild(tabBar);

    const body = document.createElement('div');
    body.className = 'stats-body';
    this.root.appendChild(body);

    const agg = aggregate(filtered);
    const imp = computeImpact(filtered);

    if (settings.statsTab === 'overview') {
      this._renderOverview(body, filtered, summaries, agg, imp);
    } else if (settings.statsTab === 'trend') {
      renderTrendView(body, {
        sessions: filtered,
        summaries,
        basis: settings.basis,
        onBasisChange: (nextBasis) => {
          this.onUpdateSettings({ basis: nextBasis });
          this.render();
        },
        showTip: this.showTip,
        hideTip: this.hideTip,
      });
    } else if (settings.statsTab === 'letters') {
      this._renderScatterAndTable(body, true, agg, imp, settings.manualLetter);
    } else if (settings.statsTab === 'bigrams') {
      this._renderScatterAndTable(body, false, agg, imp, settings.manualBigram, settings.minBigramN);
    } else if (settings.statsTab === 'errors') {
      this._renderErrors(body, agg);
    } else if (settings.statsTab === 'records') {
      this._renderRecords(body, filtered, summaries);
    }
  }

  _renderOverview(container, sessions, summaries, agg, imp) {
    // Summary KPIs
    const getSumLat = (sum) => {
      if (!sum) return 0;
      if (sum.inLat != null && Number.isFinite(sum.inLat)) return sum.inLat;
      if (sum.meanLat != null && Number.isFinite(sum.meanLat)) return sum.meanLat;
      return 0;
    };
    let wpmSum = 0;
    let accSum = 0;
    let latSum = 0;
    let latCount = 0;
    for (const s of sessions) {
      const sum = summaries.get(s.id);
      if (!sum) continue;
      wpmSum += Number.isFinite(sum.wpm) ? sum.wpm : 0;
      accSum += Number.isFinite(sum.acc) ? sum.acc : 0;
      const latVal = getSumLat(sum);
      if (latVal > 0) {
        latSum += latVal;
        latCount++;
      }
    }
    const n = sessions.length;
    const avgWpm = n ? wpmSum / n : 0;
    const avgAcc = n ? (accSum / n) * 100 : 0;
    const avgLat = latCount ? latSum / latCount : 0;

    const kpiRow = document.createElement('div');
    kpiRow.className = 'kpi-grid';
    const addKpi = (lbl, val) => {
      const box = document.createElement('div');
      box.className = 'box kpi-card';
      const l = document.createElement('div');
      l.className = 'sub';
      l.textContent = lbl;
      const v = document.createElement('div');
      v.className = 'kpi-val';
      v.textContent = val;
      box.appendChild(l);
      box.appendChild(v);
      kpiRow.appendChild(box);
    };
    addKpi(t('overview.sessions'), String(n));
    addKpi(t('overview.avg_wpm'), avgWpm.toFixed(1));
    addKpi(t('overview.avg_acc'), `${avgAcc.toFixed(1)}%`);
    addKpi(t('metric.avg_lat'), `${Math.round(avgLat)}ms`);
    container.appendChild(kpiRow);

    // Recent vs Earlier Progress card
    if (sessions.length >= 2) {
      const half = Math.floor(sessions.length / 2);
      const earlier = sessions.slice(0, half);
      const recent = sessions.slice(half);
      const avgOf = (list, fn) => {
        let s = 0;
        let c = 0;
        for (const item of list) {
          const sum = summaries.get(item.id);
          if (!sum) continue;
          const v = fn(sum);
          if (Number.isFinite(v)) {
            s += v;
            c++;
          }
        }
        return c ? s / c : 0;
      };
      const wpmDelta = avgOf(recent, (s) => s.wpm) - avgOf(earlier, (s) => s.wpm);
      const accDelta = (avgOf(recent, (s) => s.acc) - avgOf(earlier, (s) => s.acc)) * 100;
      const latDelta = avgOf(recent, getSumLat) - avgOf(earlier, getSumLat);

      const progBox = document.createElement('div');
      progBox.className = 'box';
      const h = document.createElement('h4');
      h.textContent = t('overview.progress');
      progBox.appendChild(h);

      const row = document.createElement('div');
      row.className = 'row2';
      row.style.gap = '20px';

      const makeDelta = (lbl, val, unit, goodIfPositive) => {
        const d = document.createElement('div');
        const sign = val > 0 ? '+' : '';
        const isGood = goodIfPositive ? val >= 0 : val <= 0;
        const b = document.createElement('strong');
        b.className = isGood ? 'good' : 'bad';
        b.textContent = `${sign}${val.toFixed(1)}${unit}`;
        const s = document.createElement('span');
        s.className = 'sub';
        s.textContent = ` ${lbl}`;
        d.appendChild(b);
        d.appendChild(s);
        return d;
      };

      row.appendChild(makeDelta(t('metric.wpm'), wpmDelta, '', true));
      row.appendChild(makeDelta(t('metric.acc'), accDelta, '%', true));
      row.appendChild(makeDelta(t('metric.avg_lat'), latDelta, 'ms', false));
      progBox.appendChild(row);
      container.appendChild(progBox);
    }

    // Top bottlenecks: Letters & Bigrams side by side
    const grid = document.createElement('div');
    grid.className = 'two-col';

    const buildTopBox = (titleKey, isLetter, map, rawMap) => {
      const box = document.createElement('div');
      box.className = 'box';
      const h = document.createElement('h4');
      h.textContent = t(titleKey);
      box.appendChild(h);

      const ranked = Object.entries(map || {})
        .map(([key, item]) => ({ key, ...item }))
        .filter((x) => x.impact > 0)
        .sort((a, b) => b.impact - a.impact)
        .slice(0, 6);

      if (!ranked.length) {
        const empty = document.createElement('div');
        empty.className = 'sub';
        empty.textContent = t('detail.no_data');
        box.appendChild(empty);
        return box;
      }

      const tbl = document.createElement('table');
      tbl.className = 'tbl';
      for (const item of ranked) {
        const tr = document.createElement('tr');
        tr.style.cursor = 'pointer';
        tr.addEventListener('click', () => this.onOpenDetail(isLetter, item.key));

        const tdKey = document.createElement('td');
        const chip = document.createElement('span');
        chip.className = 'focus-chip';
        chip.textContent = item.key;
        tdKey.appendChild(chip);

        const raw = rawMap && rawMap[item.key];
        const errRate =
          raw && raw.n > 0
            ? raw.err / raw.n
            : item.n > 0 && Number.isFinite(item.err)
              ? item.err / item.n
              : 0;
        const safeExcess = Number.isFinite(item.excess) ? item.excess : 0;
        const safeImpact = Number.isFinite(item.impact) ? item.impact : 0;

        const tdLat = document.createElement('td');
        tdLat.textContent = `+${Math.round(safeExcess)}ms`;

        const tdErr = document.createElement('td');
        tdErr.textContent = `${(errRate * 100).toFixed(1)}%`;

        const tdImp = document.createElement('td');
        tdImp.className = 'sub';
        tdImp.textContent = `${(safeImpact / 1000).toFixed(2)} ${t('metric.saved_per_1k')}`;

        tr.appendChild(tdKey);
        tr.appendChild(tdLat);
        tr.appendChild(tdErr);
        tr.appendChild(tdImp);
        tbl.appendChild(tr);
      }
      box.appendChild(tbl);
      return box;
    };

    grid.appendChild(buildTopBox('overview.weakest_letters', true, imp.letters, agg.letters));
    grid.appendChild(buildTopBox('overview.weakest_bigrams', false, imp.bigrams, agg.bigrams));
    container.appendChild(grid);
  }

  _renderScatterAndTable(container, isLetter, agg, imp, manualList, minN = 3) {
    const mode = isLetter ? 'letter' : 'bigram';
    const impMap = isLetter ? imp.letters : imp.bigrams;
    const aggMap = isLetter ? agg.letters : agg.bigrams;

    const items = Object.entries(impMap || {})
      .map(([key, item]) => {
        const raw = aggMap[key];
        const n = raw ? raw.n : Math.round(item.n || 0);
        const errRate =
          raw && raw.n > 0
            ? raw.err / raw.n
            : item.n > 0 && Number.isFinite(item.err)
              ? item.err / item.n
              : 0;
        return {
          key,
          x: Number.isFinite(item.excess) ? item.excess : 0,
          y: Number.isFinite(errRate) ? errRate * 100 : 0,
          impact: Number.isFinite(item.impact) ? item.impact : 0,
          n,
          lat: item.lat != null && Number.isFinite(item.lat) ? item.lat : null,
        };
      })
      .filter((x) => x.n >= (isLetter ? 3 : minN))
      .sort((a, b) => b.impact - a.impact);

    renderScatterSection(container, {
      items,
      manualList,
      onTogglePin: (key) => {
        this.onTogglePin(mode, key);
        this.render();
      },
      onClearPins: () => {
        this.onClearPins(mode);
        this.render();
      },
      onOpenDetail: (key) => this.onOpenDetail(isLetter, key),
      showTip: this.showTip,
      hideTip: this.hideTip,
    });

    if (!items.length) return;

    const tblBox = document.createElement('div');
    tblBox.className = 'box';
    const tbl = document.createElement('table');
    tbl.className = 'tbl';

    const thead = document.createElement('thead');
    const htr = document.createElement('tr');
    for (const h of [
      isLetter ? t('mode.letter') : t('mode.bigram'),
      t('metric.samples'),
      t('metric.avg_lat'),
      t('metric.excess_lat'),
      t('metric.err_rate'),
      t('metric.impact'),
    ]) {
      const th = document.createElement('th');
      th.textContent = h;
      htr.appendChild(th);
    }
    thead.appendChild(htr);
    tbl.appendChild(thead);

    const tbody = document.createElement('tbody');
    for (const item of items.slice(0, 60)) {
      const tr = document.createElement('tr');
      tr.style.cursor = 'pointer';
      tr.addEventListener('click', () => this.onOpenDetail(isLetter, item.key));

      const cells = [
        item.key,
        String(item.n),
        item.lat != null && Number.isFinite(item.lat) ? `${Math.round(item.lat)}ms` : '—',
        `${item.x >= 0 ? '+' : ''}${Math.round(item.x)}ms`,
        `${item.y.toFixed(1)}%`,
        `${(item.impact / 1000).toFixed(2)} ${t('metric.saved_per_1k')}`,
      ];
      cells.forEach((txt, idx) => {
        const td = document.createElement('td');
        if (idx === 0) {
          const b = document.createElement('span');
          b.className = `focus-chip${manualList.includes(item.key) ? ' on' : ''}`;
          b.textContent = txt;
          td.appendChild(b);
        } else {
          td.textContent = txt;
        }
        tr.appendChild(td);
      });
      tbody.appendChild(tr);
    }
    tbl.appendChild(tbody);
    tblBox.appendChild(tbl);
    container.appendChild(tblBox);
  }

  _renderErrors(container, agg) {
    const kinds = agg.errorKinds || {};
    const totalErrs = Object.values(kinds).reduce((a, b) => a + b, 0);

    const kindBox = document.createElement('div');
    kindBox.className = 'box';
    const h = document.createElement('h4');
    h.textContent = t('stats.tab.errors');
    kindBox.appendChild(h);

    if (!totalErrs) {
      const p = document.createElement('div');
      p.className = 'sub';
      p.textContent = t('detail.no_data');
      kindBox.appendChild(p);
      container.appendChild(kindBox);
      return;
    }

    const sortedKinds = ERROR_KINDS.map((k) => ({
      kind: k,
      count: kinds[k] || 0,
    }))
      .filter((x) => x.count > 0)
      .sort((a, b) => b.count - a.count);

    for (const item of sortedKinds) {
      const pct = (item.count / totalErrs) * 100;
      const row = document.createElement('div');
      row.className = 'err-row';

      const top = document.createElement('div');
      top.className = 'row2';
      top.style.justifyContent = 'space-between';

      const name = document.createElement('strong');
      name.textContent = t(`err.${item.kind}`);
      const cnt = document.createElement('span');
      cnt.className = 'sub';
      cnt.textContent = `${item.count} (${pct.toFixed(1)}%)`;
      top.appendChild(name);
      top.appendChild(cnt);

      const bar = document.createElement('div');
      bar.className = 'bar-track';
      const fill = document.createElement('i');
      fill.style.width = `${Math.max(2, pct).toFixed(1)}%`;
      bar.appendChild(fill);

      const tip = document.createElement('div');
      tip.className = 'sub';
      tip.textContent = t(`err.tip.${item.kind}`);

      row.appendChild(top);
      row.appendChild(bar);
      row.appendChild(tip);
      kindBox.appendChild(row);
    }
    container.appendChild(kindBox);

    // Top confusion pairs
    const confs = Object.entries(agg.confusions || {})
      .map(([pair, count]) => {
        const [expected, typed] = pair.split('>');
        return { pair, expected, typed, count };
      })
      .sort((a, b) => b.count - a.count)
      .slice(0, 20);

    if (confs.length) {
      const cBox = document.createElement('div');
      cBox.className = 'box';
      const ch = document.createElement('h4');
      ch.textContent = t('detail.common_errors');
      cBox.appendChild(ch);

      const wrap = document.createElement('div');
      wrap.className = 'row2';
      wrap.style.flexWrap = 'wrap';
      for (const c of confs) {
        const chip = document.createElement('button');
        chip.type = 'button';
        chip.className = 'focus-chip';
        chip.textContent = `${visibleChar(c.expected)} → ${visibleChar(c.typed)} (${c.count})`;
        if (c.expected && c.expected.length === 1 && /^[a-z]$/.test(c.expected)) {
          chip.addEventListener('click', () => this.onOpenDetail(true, c.expected));
        }
        wrap.appendChild(chip);
      }
      cBox.appendChild(wrap);
      container.appendChild(cBox);
    }
  }

  _renderRecords(container, sessions, summaries) {
    const list = sessions.slice().reverse();
    const box = document.createElement('div');
    box.className = 'box';

    for (const s of list) {
      const sum = summaries.get(s.id);
      if (!sum) continue;

      const row = document.createElement('div');
      row.className = 'rec-row';

      const main = document.createElement('div');
      main.className = 'rec-main';

      const left = document.createElement('div');
      left.className = 'row2';
      const dt = document.createElement('span');
      dt.className = 'sub';
      dt.textContent = formatDateTime(s.startedAt);
      const modeTag = document.createElement('span');
      modeTag.className = 'tag';
      modeTag.textContent = t(`mode.${s.mode}`);
      const layTag = document.createElement('span');
      layTag.className = 'sub';
      layTag.textContent = (s.layout || 'qwerty').toUpperCase();
      left.appendChild(dt);
      left.appendChild(modeTag);
      left.appendChild(layTag);

      const metrics = document.createElement('div');
      metrics.className = 'row2';
      const wpm = document.createElement('strong');
      wpm.textContent = `${sum.wpm.toFixed(1)} WPM`;
      const acc = document.createElement('span');
      acc.textContent = `${(sum.acc * 100).toFixed(1)}%`;
      const lat = document.createElement('span');
      lat.className = 'sub';
      const latMs = sum.inLat != null && Number.isFinite(sum.inLat) ? sum.inLat : (sum.meanLat || 0);
      lat.textContent = `${Math.round(latMs)}ms`;
      metrics.appendChild(wpm);
      metrics.appendChild(acc);
      metrics.appendChild(lat);

      const actions = document.createElement('div');
      actions.className = 'row2';

      const replayHost = document.createElement('div');
      replayHost.hidden = true;

      const replayBtn = document.createElement('button');
      replayBtn.type = 'button';
      replayBtn.className = 'btn btn-sm';
      replayBtn.textContent = t('result.replay');
      replayBtn.addEventListener('click', () => {
        if (!replayHost.hidden) {
          this._stopRecordReplay();
          replayHost.hidden = true;
          replayHost.replaceChildren();
          return;
        }
        this._openInlineRecordReplay(s, replayHost);
      });
      actions.appendChild(replayBtn);

      const drillWords = extractDrillWords(s, sum);
      if (drillWords.length > 0 && s.mode !== 'custom') {
        const drillBtn = document.createElement('button');
        drillBtn.type = 'button';
        drillBtn.className = 'btn btn-sm';
        drillBtn.textContent = t('result.drill_btn', { n: drillWords.length });
        drillBtn.addEventListener('click', () => this.onStartDrill(s, sum));
        actions.appendChild(drillBtn);
      }

      main.appendChild(left);
      main.appendChild(metrics);
      main.appendChild(actions);
      row.appendChild(main);
      row.appendChild(replayHost);
      box.appendChild(row);
    }

    container.appendChild(box);
  }

  _openInlineRecordReplay(record, host) {
    this._stopRecordReplay();
    host.hidden = false;
    host.replaceChildren();

    const state = {
      playing: true,
      mode: 'realtime',
      speed: 2,
      index: 0,
    };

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
        opt.textContent = `${sp}×`;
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
      if (state.index >= record.events.length) {
        state.playing = false;
        drawBar();
        return;
      }
      const next = record.events[state.index];
      let ms = 55;
      if (state.mode === 'realtime' && ev && next && ev.ts != null && next.ts != null) {
        ms = Math.max(16, Math.min(1000, next.ts - ev.ts));
      } else if (state.mode === 'fast') {
        ms = 38;
      }
      this.activeReplayTimer = setTimeout(tick, Math.max(10, ms / state.speed));
    };

    applyFrame(0);
    drawBar();
    tick();
  }
}
