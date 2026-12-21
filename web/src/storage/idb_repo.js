import { attachBackupExtras, backupExtras, canonicalSession, upgradeSession } from './backup_codec.js';
import { migrateSettings } from './settings.js';

function canonical(value) {
  return JSON.stringify(value, (_, item) =>
    item && typeof item === 'object' && !Array.isArray(item)
      ? Object.fromEntries(Object.keys(item).sort().map(k => [k, item[k]])) : item);
}

function mergeBank(old, next) {
  if (!old) return next;
  if (old.lang !== next.lang || old.kind !== next.kind ||
      old.normalizerVersion !== next.normalizerVersion || old.tokenizerVersion !== next.tokenizerVersion ||
      canonical(old.entries) !== canonical(next.entries)) throw Error('Immutable bank conflict');
  return next.revision > old.revision ? next : old;
}

function mergeClock(old, next) {
  const object = v => v !== null && typeof v === 'object' && !Array.isArray(v);
  if (Number.isFinite(old) && Number.isFinite(next)) return Math.max(old, next);
  if (object(old) || object(next)) {
    const fields = v => Number.isFinite(v) ? { maxTs: v } : object(v) ? v : {};
    const previous = fields(old);
    const updates = Object.entries(fields(next)).map(([key, value]) =>
      [key, mergeClock(Object.hasOwn(previous, key) ? previous[key] : undefined, value)]);
    return { ...previous, ...Object.fromEntries(updates) };
  }
  return Number.isFinite(old) ? old : next;
}

export function upgradeDatabase(db, tx) {
  for (const [name, keyPath] of [
    ['sessions', 'id'], ['word_banks', ['id','hash']], ['settings','key'],
    ['derived_cache', ['scopeKey','algoVersion']], ['meta','key'],
  ]) {
    if (!db.objectStoreNames.contains(name)) db.createObjectStore(name, { keyPath });
  }
  // Only IDB requests inside the versionchange transaction. An exception
  // or failed cursor update aborts the entire upgrade.
  for (const name of ['sessions','settings']) {
    const request = tx.objectStore(name).openCursor();
    request.onsuccess = () => {
      const cursor = request.result;
      if (!cursor) return;
      const row = cursor.value;
      if (name === 'sessions') cursor.update(upgradeSession(row));
      else if (row.key === 'app') cursor.update({ ...row, value: migrateSettings(row.value) });
      cursor.continue();
    };
  }
}

const DB_NAME = 'typing-trainer';
export const DB_VERSION = 3;
const STORE_NAME = 'sessions';

export class IdbRepo {
  constructor() {
    this.db = null;
    this.unavailable = false;
    this.pendingQueue = new Map(); // id -> session
    this.onPendingChange = null;
    this._opening = null;
    this.extras = {};
  }

  async open() {
    if (this.db) return this.db;
    if (this._opening) return this._opening;
    if (typeof indexedDB === 'undefined') {
      this.unavailable = true;
      return null;
    }
    this._opening = (async () => {
      try {
        this.db = await new Promise((resolve, reject) => {
          const req = indexedDB.open(DB_NAME, DB_VERSION);
          let blocked = false;
          req.onblocked = () => {
            blocked = true;
            reject(new Error('Close other WeakKey tabs before upgrading'));
            this.onBlocked?.();
          };
          req.onupgradeneeded = () => {
            if (blocked) req.transaction.abort();
            else upgradeDatabase(req.result, req.transaction);
          };
          req.onsuccess = () => {
            const db = req.result;
            if (blocked) return db.close();
            db.onversionchange = () => {
              db.close();
              if (this.db === db) this.db = null;
              this.onVersionChange?.();
            };
            resolve(db);
          };
          req.onerror = () => reject(req.error || new Error('IndexedDB open failed'));
        });
        this.unavailable = false;
        return this.db;
      } catch {
        this.unavailable = true;
        return null;
      } finally {
        this._opening = null;
      }
    })();
    return this._opening;
  }

  _notifyPending() {
    if (typeof this.onPendingChange === 'function') {
      this.onPendingChange(this.pendingQueue.size);
    }
  }

  getPendingCount() {
    return this.pendingQueue.size;
  }

  async loadAllSessions() {
    const db = await this.open();
    if (!db) return [];
    const list = await new Promise((resolve, reject) => {
      const tx = db.transaction(STORE_NAME, 'readonly');
      const req = tx.objectStore(STORE_NAME).getAll();
      req.onsuccess = () => resolve(req.result || []);
      req.onerror = () => reject(req.error || new Error('IndexedDB read failed'));
    });
    list.sort((a, b) => {
      const ta = a.startedAt || 0;
      const tb = b.startedAt || 0;
      if (ta !== tb) return ta - tb;
      return String(a.id || '') < String(b.id || '') ? -1 : String(a.id || '') > String(b.id || '') ? 1 : 0;
    });
    try {
      Object.assign(this.extras, await this.loadBackupExtras());
    } catch {
      // Keep loaded sessions even if extras store read fails or connection closes
    }
    return attachBackupExtras(list, this.extras);
  }

  async saveSession(session) {
    const db = await this.open();
    if (!db) {
      this.pendingQueue.set(session.id, session);
      this._notifyPending();
      return false;
    }
    try {
      await new Promise((resolve, reject) => {
        const tx = db.transaction(STORE_NAME, 'readwrite');
        tx.objectStore(STORE_NAME).put(upgradeSession(session));
        tx.oncomplete = () => resolve();
        tx.onerror = () => reject(tx.error || new Error('IndexedDB write failed'));
        tx.onabort = () => reject(tx.error || new Error('IndexedDB transaction aborted'));
      });
      if (this.pendingQueue.delete(session.id)) this._notifyPending();
      return true;
    } catch {
      this.pendingQueue.set(session.id, session);
      this._notifyPending();
      return false;
    }
  }

  async retryPending() {
    if (!this.pendingQueue.size) return { flushed: 0, remaining: 0 };
    const items = Array.from(this.pendingQueue.values());
    const db = await this.open();
    if (!db) return { flushed: 0, remaining: this.pendingQueue.size };
    try {
      await new Promise((resolve, reject) => {
        const tx = db.transaction(STORE_NAME, 'readwrite');
        const store = tx.objectStore(STORE_NAME);
        for (const item of items) store.put(upgradeSession(item));
        tx.oncomplete = () => resolve();
        tx.onerror = () => reject(tx.error || new Error('Retry failed'));
        tx.onabort = () => reject(tx.error || new Error('Retry aborted'));
      });
      for (const item of items) this.pendingQueue.delete(item.id);
      this._notifyPending();
      return { flushed: items.length, remaining: this.pendingQueue.size };
    } catch {
      return { flushed: 0, remaining: this.pendingQueue.size };
    }
  }

  async writeWordBanks(puts=[],deletes=[]) {
    const db=await this.open();
    if(!db) throw Error('IndexedDB unavailable');
    await new Promise((resolve,reject)=>{
      const tx=db.transaction('word_banks','readwrite');
      tx.oncomplete=resolve;
      tx.onabort=tx.onerror=()=>reject(tx.error||Error('Bank transaction failed'));
      try {
        const store=tx.objectStore('word_banks');
        for(const v of deletes) store.delete([v.id,v.hash]);
        for(const v of puts) store.put(v);
      } catch(e) {tx.abort();reject(e);}
    });
    return true;
  }

  async loadBackupExtras() {
    const db = await this.open();
    if (!db) throw Error('IndexedDB unavailable');
    return new Promise((resolve, reject) => {
      const tx = db.transaction(['word_banks','meta'], 'readonly');
      const banks = tx.objectStore('word_banks').getAll();
      const meta = tx.objectStore('meta').get('backup');
      tx.oncomplete = () => resolve({ wordBanks: banks.result, ...meta.result?.value });
      tx.onabort = () => reject(tx.error || Error('Metadata read failed'));
    });
  }

  async importSessionsAtomic(records, existingIds = new Set(), extras = backupExtras(records)) {
    const db = await this.open();
    if (!db) throw Error('IndexedDB unavailable');
    const result = { inserted: [], skippedDuplicate: 0, identicalSkipped: 0, conflicts: 0 };
    const incoming = new Map();
    const duplicate = (a,b) => {
      result.skippedDuplicate++;
      if (canonicalSession(a) === canonicalSession(b)) result.identicalSkipped++;
      else result.conflicts++;
    };
    for (const record of records) {
      if (!record?.id) continue;
      const row = upgradeSession(record);
      if (incoming.has(row.id)) duplicate(incoming.get(row.id), row);
      else incoming.set(row.id, row);
    }
    const banks = new Map();
    for (const bank of Array.isArray(extras) ? extras : extras.wordBanks ?? []) {
      const key = JSON.stringify([bank.id,bank.hash]);
      banks.set(key, mergeBank(banks.get(key), bank));
    }
    let committedMeta;
    await new Promise((resolve, reject) => {
      const tx = db.transaction([STORE_NAME,'word_banks','meta'], 'readwrite');
      const sessions = tx.objectStore(STORE_NAME);
      const words = tx.objectStore('word_banks');
      let failure;
      tx.oncomplete = resolve;
      tx.onabort = () => reject(failure || tx.error || Error('Atomic import aborted'));
      try {
        for (const row of incoming.values()) {
          const req = sessions.get(row.id);
          req.onsuccess = () => {
            if (req.result) duplicate(upgradeSession(req.result), row);
            else if (existingIds.has(row.id)) result.skippedDuplicate++;
            else {
              sessions.add(row);
              result.inserted.push(row);
            }
          };
        }
        for (const [key, bank] of banks) {
          const req = words.get([bank.id,bank.hash]);
          req.onsuccess = () => {
            try {
              const winner = mergeBank(req.result, bank);
              if (winner !== req.result) words.put(winner);
              banks.set(key, winner);
            } catch (err) {
              failure = err;
              tx.abort();
            }
          };
        }
        const meta = tx.objectStore('meta');
        const read = meta.get('backup');
        read.onsuccess = () => {
          const value = read.result?.value ?? {};
          if (extras.extensions) value.extensions = { ...value.extensions, ...extras.extensions };
          if (extras.clockWatermarks) value.clockWatermarks = mergeClock(value.clockWatermarks, extras.clockWatermarks);
          committedMeta = value;
          meta.put({ key: 'backup', value });
        };
      } catch (err) {
        failure = err;
        tx.abort();
      }
    });
    // Keep arrays already handed to the UI in sync only after commit.
    const combined = new Map((this.extras.wordBanks ?? []).map(b => [JSON.stringify([b.id,b.hash]), b]));
    for (const [key,bank] of banks) combined.set(key,bank);
    this.extras.wordBanks = [...combined.values()];
    Object.assign(this.extras, committedMeta);
    attachBackupExtras(result.inserted, this.extras);
    return result;
  }

  async deleteSession(id) {
    this.pendingQueue.delete(id);
    this._notifyPending();
    const db = await this.open();
    if (!db) return false;
    await new Promise((resolve, reject) => {
      const tx = db.transaction(STORE_NAME, 'readwrite');
      tx.objectStore(STORE_NAME).delete(id);
      tx.oncomplete = () => resolve();
      tx.onerror = () => reject(tx.error || new Error('Delete failed'));
      tx.onabort = () => reject(tx.error || new Error('Delete aborted'));
    });
    return true;
  }

  async clearSessions() {
    this.pendingQueue.clear();
    this._notifyPending();
    const db = await this.open();
    if (!db) return false;
    await new Promise((resolve, reject) => {
      const stores = [STORE_NAME, 'derived_cache'];
      const tx = db.transaction(stores, 'readwrite');
      for (const name of stores) tx.objectStore(name).clear();
      tx.oncomplete = () => resolve();
      tx.onerror = () => reject(tx.error || new Error('Clear sessions failed'));
      tx.onabort = () => reject(tx.error || new Error('Clear sessions aborted'));
    });
    return true;
  }

  async clearAll() {
    this.pendingQueue.clear();
    this._notifyPending();
    this.extras = { wordBanks: [], extensions: {}, clockWatermarks: {} };
    const db = await this.open();
    if (!db) return false;
    await new Promise((resolve, reject) => {
      const stores = [STORE_NAME,'word_banks','derived_cache','meta'];
      const tx = db.transaction(stores, 'readwrite');
      for (const name of stores) tx.objectStore(name).clear();
      tx.oncomplete = () => resolve();
      tx.onerror = () => reject(tx.error || new Error('Clear failed'));
      tx.onabort = () => reject(tx.error || new Error('Clear aborted'));
    });
    return true;
  }
}
