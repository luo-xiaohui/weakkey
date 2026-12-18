import { buildItemDetail } from '../core/metrics_engine.js';
import { visibleChar } from '../core/keyboard_layout.js';
import { getLang, t } from '../i18n/index.js';

export class DetailDialog {
  constructor(dialogEl, { getSessions, getImpact, getManualList, onTogglePin }) {
    this.el = dialogEl;
    this.getSessions = getSessions;
    this.getImpact = getImpact;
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
    const detail = buildItemDetail(sessions, isLetter, key);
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

    if (!isLetter && impItem) {
      const catSpan = document.createElement('span');
      catSpan.className = 'pill mid';
      catSpan.textContent = t(`cat.${impItem.cat}`);
      left.appendChild(catSpan);
    }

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
        impItem ? `${(impItem.impact / 1000).toFixed(2)} ${t('metric.saved_per_1k')}` : '—',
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
        btn.textContent = `${bg} (${(imp / 1000).toFixed(2)}s)`;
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
