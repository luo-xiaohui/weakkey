import {
  DONE_GUARD_MS,
  LATENCY_CAP_MS,
  TEST_DURATION_MS,
  normalizeLayout,
} from './constants.js';

import {completedUnits} from './metrics_engine.js';
import {capabilities} from './canonical_v3.js';
let idSeq = 0;
const sessionNonce = Math.floor(Math.random() * 0xffffffff).toString(36);

export function makeSessionId() {
  return `${Date.now().toString(36)}-${sessionNonce}-${(idSeq++).toString(36)}`;
}

function recordedMs(ms) {
  return Math.round(ms * 10) / 10;
}

function paceAt(activeMs, wpm) {
  return Math.max(0, Math.floor((activeMs * wpm * 5) / 60000));
}

export class TypingEngine {
  constructor(nowFn = () => performance.now()) {
    this.nowFn = nowFn;
    this.generated = null;
    this.record = null;
    this.state = 'ready'; // 'ready' | 'running' | 'done'
    this.pos = 0;
    this.lastKeyWrong = false;
    this.lastWrongChar = '';
    this.streak = 0;
    this.keyCount = 0;
    this.okCount = 0;
    this.correctLatencyMs = 0;
    this.paceCheckCount = 0;
    this.paceOnTargetCount = 0;
    this.activeMs = 0;
    this.hasStart = false;
    this.hasLastOk = false;
    this.t0 = 0;
    this.lastEventTime = 0;
    this.lastOkTime = 0;
    this.doneAt = 0;
    this.firstTry = [];
  }

  get preparedText() { return this.generated?.prepared??null; }

  startNewSession(gen, paceWpm = null, layoutId = 'qwerty') {
    this.generated = gen;
    const layout = normalizeLayout(gen.prepared ? gen.layout ?? layoutId : layoutId);
    const usePace =
      gen.mode !== 'test' &&
      gen.mode !== 'custom' &&
      !gen.drill &&
      paceWpm != null &&
      Number.isFinite(paceWpm) &&
      paceWpm > 0;

    this.record = {
      id: makeSessionId(),
      mode: gen.mode,
      layout,
      startedAt: 0,
      track: gen.track ?? 'en',
      schemeId: gen.schemeId ?? 'none',
      ...(gen.prepared ? {
        displayText:gen.prepared.displayText,units:gen.prepared.units,
        partitionId:gen.partitionId,policyVersion:3,probeVersion:3,probePlan:gen.probePlan,seed:gen.seed,
        schemeVersion:1,utcOffsetMin:0,bankId:gen.bankId??null,bankHash:gen.bankHash??null,source:gen.source,
      } : {}),
      text: gen.prepared?.targetKeys ?? gen.text,
      parts: gen.parts,
      focus: (gen.focus || []).slice(),
      cold: Boolean(gen.cold),
      manual: Boolean(gen.manual),
      drill: Boolean(gen.drill),
      pace: usePace ? paceWpm : null,
      paceKeep: null,
      pos: 0,
      events: [],
    };

    this.state = 'ready';
    this.pos = 0;
    this.lastKeyWrong = false;
    this.lastWrongChar = '';
    this.streak = 0;
    this.keyCount = 0;
    this.okCount = 0;
    this.correctLatencyMs = 0;
    this.paceCheckCount = 0;
    this.paceOnTargetCount = 0;
    this.activeMs = 0;
    this.hasStart = false;
    this.hasLastOk = false;
    this.t0 = 0;
    this.lastEventTime = 0;
    this.lastOkTime = 0;
    this.doneAt = 0;
    this.firstTry = new Array(this.record.text.length).fill(null);
  }

  restartSameText() {
    if (!this.generated || !this.record) return;
    this.startNewSession(this.generated, this.record.pace, this.record.layout);
  }

  _isTestExpired(now) {
    return (
      this.state === 'running' &&
      this.record &&
      this.record.mode === 'test' &&
      now - this.t0 >= TEST_DURATION_MS
    );
  }

  handlePrintableKey(ch,sh) {
    const outcome = {
      accepted: false,
      correct: false,
      finished: false,
      discardedTooShort: false,
      typed: ch,
      expected: '',
      pos: this.pos,
    };
    if (!this.record) return outcome;
    if (this.pos < this.record.text.length) {
      outcome.expected = this.record.text[this.pos];
    }

    const now = this.nowFn();
    if (this._isTestExpired(now)) {
      this._finishSession(true, now);
      outcome.finished = true;
      outcome.discardedTooShort = this.state === 'ready';
      return outcome;
    }

    if (
      this.state === 'done' ||
      !outcome.expected ||
      !ch ||
      ch.length !== 1 ||
      (ch.charCodeAt(0) < 32 && !(ch==='\n' && this.record.track==='code')) ||
      ch.charCodeAt(0) === 127 ||
      (this.state === 'ready' && (this.hasStart || (ch === ' ' && outcome.expected!==' ')))
    ) {
      return outcome;
    }

    const elapsed = this.hasStart ? Math.max(0, now - this.lastEventTime) : 0;
    if (!this.hasStart) {
      this.state = 'running';
      this.hasStart = true;
      this.t0 = now;
      this.record.startedAt = Date.now();
    }
    this.activeMs += Math.min(elapsed, LATENCY_CAP_MS);
    this.lastEventTime = now;

    outcome.accepted = true;
    outcome.correct = ch === outcome.expected;
    const isFirstTry = this.firstTry[this.pos] === null;
    if (isFirstTry) this.firstTry[this.pos] = outcome.correct;

    let latency = null;
    if (outcome.correct && this.hasLastOk) {
      latency = recordedMs(Math.max(0, now - this.lastOkTime));
    }

    const isFirstEvent = this.record.events.length === 0;
    this.record.events.push({
      p: this.pos,
      t: outcome.expected,
      k: ch,
      ok: outcome.correct ? 1 : 0,
      ...(sh && {sh}),
      ft: isFirstTry ? 1 : 0,
      bs: 0,
      dt: isFirstEvent ? null : recordedMs(elapsed),
      lat: latency,
      ts: recordedMs(Math.max(0, now - this.t0)),
    });

    this.keyCount++;
    this.lastKeyWrong = !outcome.correct;
    this.lastWrongChar = outcome.correct ? '' : ch;

    if (!outcome.correct) {
      this.streak = 0;
      return outcome;
    }

    this.streak++;
    this.okCount++;
    if (latency !== null) {
      this.correctLatencyMs += Math.min(latency, LATENCY_CAP_MS);
    }
    this.hasLastOk = true;
    this.lastOkTime = now;

    if (this.record.pace != null) {
      this.paceCheckCount++;
      if (this.pos + 1 >= paceAt(this.activeMs, this.record.pace)) {
        this.paceOnTargetCount++;
      }
      this.record.paceKeep = this.paceOnTargetCount / this.paceCheckCount;
    }

    this.pos++;
    this.record.pos = this.pos;
    outcome.pos = this.pos;

    if (this.pos === this.record.text.length) {
      this._finishSession(false, now);
      outcome.finished = true;
      outcome.discardedTooShort = this.state === 'ready';
    }
    return outcome;
  }

  handleBackspace() {
    const outcome = {
      accepted: false,
      correct: false,
      finished: false,
      discardedTooShort: false,
      typed: '\b',
      expected: '',
      pos: this.pos,
    };
    if (!this.record || this.state !== 'running') return outcome;
    if (this.pos >= this.record.text.length) return outcome;

    const now = this.nowFn();
    if (this._isTestExpired(now)) {
      this._finishSession(true, now);
      outcome.finished = true;
      outcome.discardedTooShort = this.state === 'ready';
      return outcome;
    }

    const elapsed = Math.max(0, now - this.lastEventTime);
    this.activeMs += Math.min(elapsed, LATENCY_CAP_MS);
    this.lastEventTime = now;
    outcome.accepted = true;
    outcome.expected = this.record.text[this.pos];

    this.record.events.push({
      p: this.pos,
      t: outcome.expected,
      k: '\b',
      ok: 0,
      ft: 0,
      bs: 1,
      dt: recordedMs(elapsed),
      lat: null,
      ts: recordedMs(Math.max(0, now - this.t0)),
    });
    return outcome;
  }

  checkTestTimeout() {
    const now = this.nowFn();
    if (!this._isTestExpired(now)) return false;
    this._finishSession(true, now);
    return true;
  }

  canAdvanceAfterDone() {
    return this.state === 'done' && this.nowFn() - this.doneAt >= DONE_GUARD_MS;
  }

  paceVisualPosition(now = this.nowFn()) {
    if (!this.hasStart || this.record?.pace == null) return 0;
    const time = this.state === 'done' ? this.doneAt : now;
    const pending = Math.max(0, Math.min(time - this.lastEventTime, LATENCY_CAP_MS));
    return Math.min(this.record.text.length, (this.activeMs + pending) * this.record.pace * 5 / 60000);
  }

  paceTargetPos() {
    if (!this.hasStart || !this.record || this.record.pace == null) return 0;
    const now = this.state === 'done' ? this.doneAt : this.nowFn();
    const pending = Math.max(0, Math.min(now - this.lastEventTime, LATENCY_CAP_MS));
    return Math.min(this.record.text.length, paceAt(this.activeMs + pending, this.record.pace));
  }

  liveMetrics() {
    const metrics = {
      elapsedMs:0,completedUnits:0,speed:0,speedUnit:capabilities(this.record?.track??'en').speedUnit,
      completedChars: this.pos,
      totalChars: this.record ? this.record.text.length : 0,
      streak: this.streak,
      acc: this.keyCount > 0 ? this.okCount / this.keyCount : 1,
      wpm: 0,
      remainingSec: null,
      paceDeltaChars: null,
    };
    if (!this.record) return metrics;

    if (this.record.mode === 'test' && this.hasStart) {
      const elapsed =
        this.state === 'running'
          ? Math.max(0, Math.min(this.nowFn() - this.t0, TEST_DURATION_MS))
          : TEST_DURATION_MS;
      metrics.remainingSec = Math.ceil((TEST_DURATION_MS - elapsed) / 1000);
      const raw = (this.okCount / 5) / (Math.max(2000, elapsed) / 60000);
      metrics.wpm = Number.isFinite(raw) ? raw : 0;
    } else if (this.correctLatencyMs > 0) {
      const raw = ((this.okCount - 1) / 5) / (this.correctLatencyMs / 60000);
      metrics.wpm = Number.isFinite(raw) && raw > 0 ? raw : 0;
    }

    if (this.state === 'running' && this.record.pace != null) {
      metrics.paceDeltaChars = this.pos - this.paceTargetPos();
    }
    metrics.elapsedMs=this.hasStart?Math.max(0,(this.state==='done'?this.doneAt:this.nowFn())-this.t0):0;
    if(this.record.mode==='test') metrics.elapsedMs=this.state==='done'?TEST_DURATION_MS:Math.min(TEST_DURATION_MS,metrics.elapsedMs);
    metrics.completedUnits=completedUnits(this.record);
    metrics.speed=metrics.speedUnit==='Wpm'?metrics.wpm:metrics.elapsedMs?metrics.completedUnits*60000/metrics.elapsedMs:0;
    return metrics;
  }

  finalizeRecord() {
    return this.record;
  }

  _finishSession(forceTestComplete, now) {
    if (this.state !== 'running') return;
    if (forceTestComplete || this.pos === this.record.text.length) {
      if (this.record.mode === 'test' && this.pos < 10) {
        this.restartSameText();
        return;
      }
      if(this.record.mode==='test'&&this.record.units){
        const r=this.record,last=r.events.at(-1).p;
        let n=0;
        while(r.units[n]?.start<=last)n++;
        if(capabilities(r.track).isChinese)while(n&&n<r.units.length&&r.units[n].word===r.units[n-1].word)n++;
        r.units=r.units.slice(0,n);
        r.probePlan=(r.probePlan||[]).filter(v=>v.start<=last);
      }
      this.state = 'done';
      this.doneAt = now;
    }
  }
}
