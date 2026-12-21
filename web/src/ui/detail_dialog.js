import { buildItemDetail } from '../core/metrics_engine.js';
import { computeFocusStatus } from '../core/adaptive_engine.js';
import { fingerInfoOf, visibleChar } from '../core/keyboard_layout.js';
import { getLang, t } from '../i18n/index.js';

const SVG_NS = 'http://www.w3.org/2000/svg';

function svgEl(tag, attrs = {}) {
  const el = document.createElementNS(SVG_NS, tag);
  for (const [k, v] of Object.entries(attrs)) {
    el.setAttribute(k, String(v));
  }
  return el;
}

function buildSparklineSvg(values, { color, baseline = null, minFloor = 0, formatVal }) {
  const W = 220;
  const H = 68;
  const padL = 6;
  const padR = 6;
  const padT = 8;
  const padB = 10;
  const innerW = W - padL - padR;
  const innerH = H - padT - padB;

  const svg = svgEl('svg', {
    class: 'detail-spark-svg',
    viewBox: `0 0 ${W} ${H}`,
    preserveAspectRatio: 'none',
    role: 'img',
  });

  if (values.length < 2) return null;

  let lo = Math.min(...values);
  let hi = Math.max(...values);
  if (baseline != null && Number.isFinite(baseline)) {
    lo = Math.min(lo, baseline);
    hi = Math.max(hi, baseline);
  }
  const span = Math.max(hi - lo, 1);
  lo = Math.max(minFloor, lo - span * 0.14);
  hi = hi + span * 0.14;
  const ySpan = Math.max(1e-6, hi - lo);

  const xOf = (i) => padL + (i / (values.length - 1)) * innerW;
  const yOf = (v) => padT + innerH - ((v - lo) / ySpan) * innerH;

  if (baseline != null && Number.isFinite(baseline)) {
    const by = yOf(baseline);
    svg.appendChild(
      svgEl('line', {
        class: 'detail-spark-baseline',
        x1: padL,
        x2: W - padR,
        y1: by.toFixed(1),
        y2: by.toFixed(1),
        stroke: 'var(--ok)',
        'stroke-width': 1.2,
        'stroke-dasharray': '4 3',
        opacity: 0.85,
      })
    );
  }

  const pts = values.map((v, i) => `${xOf(i).toFixed(1)},${yOf(v).toFixed(1)}`).join(' ');
  svg.appendChild(
    svgEl('polyline', {
      points: pts,
      fill: 'none',
      stroke: color,
      'stroke-width': 1.8,
      'stroke-linecap': 'round',
      'stroke-linejoin': 'round',
    })
  );

  const lastIdx = values.length - 1;
  const lastDot = svgEl('circle', {
    cx: xOf(lastIdx).toFixed(1),
    cy: yOf(values[lastIdx]).toFixed(1),
    r: 2.8,
    fill: color,
  });
  if (formatVal) {
    const titleEl = svgEl('title');
    titleEl.textContent = formatVal(values[lastIdx]);
    lastDot.appendChild(titleEl);
  }
  svg.appendChild(lastDot);
  return svg;
}

export class DetailDialog {
  constructor(dialogEl, { historyCache, getSessions, getImpact, getLayout, getManualList, onTogglePin }) {
    this.el = dialogEl;
    this.historyCache = historyCache;
    this.getSessions = getSessions;
    this.getImpact = getImpact;
    this.getLayout = getLayout || (() => 'qwerty');
    this.getManualList = getManualList;
    this.onTogglePin = onTogglePin;
    this.stack = [];
    this.snapshot = null;

    this.el.addEventListener('keydown', (ev) => {
      if ((ev.key === 'Backspace' || (ev.altKey && ev.key === 'ArrowLeft')) && this.stack.length > 1) {
        ev.preventDefault();
        this.pop();
      }
    });
    this.el.addEventListener('close', () => {
      this.stack = [];
      this.snapshot = null;
    });
  }

  open(isLetter, key, snapshot = null) {
    this.snapshot = snapshot;
    this.stack = [{ isLetter, key }];
    this._render();
    if (!this.el.open) this.el.showModal();
  }

  push(isLetter, key) {
    this.stack.push({ isLetter, key });
    this._render();
  }

  pop() {
    if (this.stack.length > 1) {
      this.stack.pop();
      this._render();
    } else {
      this.el.close();
    }
  }

  _render() {
    const current = this.stack[this.stack.length - 1];
    if (!current) return;
    const { isLetter, key } = current;
    const sessions = (this.snapshot && this.snapshot.sessions) || this.getSessions();
    const impact = (this.snapshot && this.snapshot.impact) || this.getImpact();
    const detail = buildItemDetail(sessions, isLetter, key, impact);
    const impItem = isLetter ? impact.letters[key] : impact.bigrams[key];
    const manualList = this.getManualList(isLetter ? 'letter' : 'bigram');
    const isPinned = manualList.includes(key);

    this.el.replaceChildren();

    // Header
    const head = document.createElement('div');
    head.className = 'row2';
    head.style.justifyContent = 'space-between';
    head.style.marginBottom = '10px';

    const left = document.createElement('div');
    left.className = 'row2';
    if (this.stack.length > 1) {
      const backBtn = document.createElement('button');
      backBtn.type = 'button';
      backBtn.className = 'btn btn-sm';
      backBtn.textContent = `← ${t('detail.back')}`;
      backBtn.addEventListener('click', () => this.pop());
      left.appendChild(backBtn);
    }

    const keyBadge = document.createElement('span');
    keyBadge.className = 'focus-chip';
    keyBadge.style.fontSize = '18px';
    keyBadge.style.padding = '2px 10px';
    keyBadge.textContent = key;
    left.appendChild(keyBadge);

    const badges = document.createElement('div');
    badges.className = 'detail-badges';
    if (isLetter) {
      const fInfo = fingerInfoOf(key, this.getLayout());
      if (fInfo) {
        const fBadge = document.createElement('span');
        fBadge.className = 'detail-badge';
        fBadge.textContent = t(`finger.${fInfo.finger}`);
        badges.appendChild(fBadge);
      }
    } else if (impItem) {
      const catSpan = document.createElement('span');
      catSpan.className = 'detail-badge';
      catSpan.textContent = t(`cat.${impItem.cat}`);
      badges.appendChild(catSpan);
    }
    const allSessions = this.getSessions();
    const allImpact = this.getImpact();
    const focusMap = computeFocusStatus(isLetter ? 'letter' : 'bigram', allSessions, allImpact, this.historyCache);
    const focusSt = focusMap && focusMap[key];
    if (focusSt && focusSt.status) {
      const stBadge = document.createElement('span');
      stBadge.className = `detail-badge ${focusSt.status}`;
      stBadge.textContent = t(`focus.${focusSt.status}`);
      badges.appendChild(stBadge);
    }
    if (badges.children.length) left.appendChild(badges);

    const right = document.createElement('div');
    right.className = 'row2';
    const pinBtn = document.createElement('button');
    pinBtn.type = 'button';
    pinBtn.className = `btn btn-sm${isPinned ? ' primary' : ''}`;
    pinBtn.textContent = isPinned
      ? t('detail.unpin', { n: manualList.length })
      : t('detail.pin', { n: manualList.length });
    pinBtn.addEventListener('click', () => {
      this.onTogglePin(isLetter ? 'letter' : 'bigram', key);
      this._render();
    });
    right.appendChild(pinBtn);

    const closeBtn = document.createElement('button');
    closeBtn.type = 'button';
    closeBtn.className = 'btn btn-sm';
    closeBtn.textContent = '×';
    closeBtn.addEventListener('click', () => this.el.close());
    right.appendChild(closeBtn);

    head.appendChild(left);
    head.appendChild(right);
    this.el.appendChild(head);

    // Metric cards including category expected baseline
    const grid = document.createElement('div');
    grid.className = 'dmetrics';
    const cards = [
      [
        t('metric.avg_lat'),
        impItem && impItem.lat != null ? `${Math.round(impItem.lat)} ms` : '—',
      ],
      [
        t('detail.baseline'),
        impItem && impItem.exp != null ? `${Math.round(impItem.exp)} ms` : '—',
      ],
      [
        t('metric.excess_lat'),
        impItem && impItem.exLatSigned != null
          ? `${impItem.exLatSigned >= 0 ? '+' : ''}${Math.round(impItem.exLatSigned)} ms`
          : '—',
      ],
      [
        t('metric.impact'),
        impItem ? `${(impItem.impact / 1000).toFixed(1)} ${t('metric.saved_per_1k')}` : '—',
      ],
    ];
    for (const [lbl, val] of cards) {
      const dm = document.createElement('div');
      dm.className = 'dm';
      const vEl = document.createElement('div');
      vEl.className = 'v';
      vEl.textContent = val;
      const lEl = document.createElement('div');
      lEl.className = 'l';
      lEl.textContent = lbl;
      dm.appendChild(vEl);
      dm.appendChild(lEl);
      grid.appendChild(dm);
    }
    this.el.appendChild(grid);

    // Dual side-by-side pure-SVG Sparklines (historical in-word latency + error rate)
    const sparksWrap = document.createElement('div');
    sparksWrap.className = 'detail-sparks';

    const latVals = detail.history
      .map((h) => h.meanLat)
      .filter((v) => v != null && Number.isFinite(v));
    const latBaseline = impItem && impItem.exp != null && Number.isFinite(impItem.exp) ? impItem.exp : null;
    const latCard = document.createElement('div');
    latCard.className = 'detail-spark-card';
    const latHead = document.createElement('div');
    latHead.className = 'detail-spark-head';
    const latTitle = document.createElement('span');
    latTitle.textContent = t('detail.spark_lat');
    latHead.appendChild(latTitle);
    if (latBaseline != null) {
      const baseLbl = document.createElement('span');
      baseLbl.className = 'sub tnum';
      baseLbl.textContent = t('detail.spark_baseline', { ms: Math.round(latBaseline) });
      latHead.appendChild(baseLbl);
    }
    latCard.appendChild(latHead);
    const latSvg = buildSparklineSvg(latVals, {
      color: 'var(--series)',
      baseline: latBaseline,
      minFloor: 0,
      formatVal: (v) => `${Math.round(v)} ms`,
    });
    if (latSvg) {
      latCard.appendChild(latSvg);
    } else {
      const ph = document.createElement('div');
      ph.className = 'sub';
      ph.textContent = t('detail.spark_need_more');
      latCard.appendChild(ph);
    }
    sparksWrap.appendChild(latCard);

    const errVals = detail.history.map((h) => (Number.isFinite(h.errRate) ? h.errRate * 100 : 0));
    const errCard = document.createElement('div');
    errCard.className = 'detail-spark-card';
    const errHead = document.createElement('div');
    errHead.className = 'detail-spark-head';
    const errTitle = document.createElement('span');
    errTitle.textContent = t('detail.spark_err');
    errHead.appendChild(errTitle);
    if (errVals.length) {
      const latestErr = document.createElement('span');
      latestErr.className = 'sub tnum';
      latestErr.textContent = `${errVals[errVals.length - 1].toFixed(1)}%`;
      errHead.appendChild(latestErr);
    }
    errCard.appendChild(errHead);
    const errSvg = buildSparklineSvg(errVals, {
      color: 'var(--err)',
      baseline: null,
      minFloor: 0,
      formatVal: (v) => `${v.toFixed(1)}%`,
    });
    if (errSvg) {
      errCard.appendChild(errSvg);
    } else {
      const ph = document.createElement('div');
      ph.className = 'sub';
      ph.textContent = t('detail.spark_need_more');
      errCard.appendChild(ph);
    }
    sparksWrap.appendChild(errCard);
    this.el.appendChild(sparksWrap);

    // Letter-only: slowest incoming bigrams (clickable to drill down on stack)
    if (isLetter && detail.topSlowBigrams.length) {
      const h4 = document.createElement('h4');
      h4.textContent = t('detail.slow_bigrams');
      this.el.appendChild(h4);

      const row = document.createElement('div');
      row.className = 'row2';
      for (const [bg, imp] of detail.topSlowBigrams) {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'focus-chip';
        btn.textContent = `${bg} (${(imp / 1000).toFixed(1)}s)`;
        btn.addEventListener('click', () => this.push(false, bg));
        row.appendChild(btn);
      }
      this.el.appendChild(row);
    }

    // Common Confusions
    const hConf = document.createElement('h4');
    hConf.textContent = t('detail.common_errors');
    this.el.appendChild(hConf);
    if (detail.confusions.length) {
      const row = document.createElement('div');
      row.className = 'row2';
      for (const c of detail.confusions) {
        const pill = document.createElement('span');
        pill.className = 'pill mid mono';
        pill.textContent = `${visibleChar(c.target, getLang())} → ${visibleChar(c.typed, getLang())} ×${c.count} (${t(`err.${c.kind}`)})`;
        row.appendChild(pill);
      }
      this.el.appendChild(row);
    } else {
      const p = document.createElement('p');
      p.textContent = t('detail.no_data');
      this.el.appendChild(p);
    }

    // Related Slow / Missed Words
    const hWords = document.createElement('h4');
    hWords.textContent = t('detail.slow_words');
    this.el.appendChild(hWords);
    if (detail.topSlowWords.length) {
      const row = document.createElement('div');
      row.className = 'row2';
      for (const w of detail.topSlowWords) {
        const pill = document.createElement('span');
        pill.className = 'pill mid mono';
        pill.textContent = `${w.word} · ${Math.round(w.meanLat)}ms${w.err ? ` · ${w.err} err` : ''}`;
        row.appendChild(pill);
      }
      this.el.appendChild(row);
    } else {
      const p = document.createElement('p');
      p.textContent = t('detail.no_data');
      this.el.appendChild(p);
    }

    // History table
    if (detail.history.length) {
      const hHist = document.createElement('h4');
      hHist.textContent = t('detail.history');
      this.el.appendChild(hHist);
      const tbl = document.createElement('table');
      tbl.className = 'tbl';
      const tbody = document.createElement('tbody');
      for (const h of detail.history.slice(-8).reverse()) {
        const tr = document.createElement('tr');
        const d = new Date(h.startedAt);
        const cells = [
          d.toLocaleDateString(),
          `${h.n}`,
          h.meanLat != null ? `${Math.round(h.meanLat)} ms` : '—',
          `${(h.errRate * 100).toFixed(1)}%`,
        ];
        for (const c of cells) {
          const td = document.createElement('td');
          td.textContent = c;
          tr.appendChild(td);
        }
        tbody.appendChild(tr);
      }
      tbl.appendChild(tbody);
      this.el.appendChild(tbl);
    }
  }
}
