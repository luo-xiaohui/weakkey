const DB_NAME = 'typing-trainer';
const DB_VERSION = 1;
const STORE_NAME = 'sessions';

export class IdbRepo {
  constructor() {
    this.db = null;
    this.unavailable = false;
    this.pendingQueue = new Map(); // id -> session
    this.onPendingChange = null;
  }

  async open() {
    if (this.db) return this.db;
    if (typeof indexedDB === 'undefined') {
      this.unavailable = true;
      return null;
    }
    try {
      this.db = await new Promise((resolve, reject) => {
        const req = indexedDB.open(DB_NAME, DB_VERSION);
        req.onupgradeneeded = () => {
          const db = req.result;
          if (!db.objectStoreNames.contains(STORE_NAME)) {
            db.createObjectStore(STORE_NAME, { keyPath: 'id' });
          }
        };
        req.onsuccess = () => resolve(req.result);
        req.onerror = () => reject(req.error || new Error('IndexedDB open failed'));
      });
      this.unavailable = false;
      return this.db;
    } catch {
      this.unavailable = true;
      return null;
    }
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
    return list;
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
        tx.objectStore(STORE_NAME).put(session);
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
        for (const item of items) store.put(item);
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

  /**
   * Atomically imports new sessions into IndexedDB.
   * Deduplicates against existingIds, within the batch itself, AND against
   * IndexedDB inside the same readwrite transaction (never overwrites existing records).
   * Resolves ONLY after tx.oncomplete.
   */
  async importSessionsAtomic(records, existingIds = new Set()) {
    const seen = new Set(existingIds);
    const candidates = [];
    let skippedDuplicate = 0;

    for (const rec of records) {
      if (!rec || !rec.id) continue;
      if (seen.has(rec.id)) {
        skippedDuplicate++;
        continue;
      }
      seen.add(rec.id);
      candidates.push(rec);
    }

    if (!candidates.length) {
      return { inserted: [], skippedDuplicate };
    }

    const db = await this.open();
    if (!db) {
      throw new Error('IndexedDB unavailable');
    }

    const inserted = [];
    await new Promise((resolve, reject) => {
      const tx = db.transaction(STORE_NAME, 'readwrite');
      const store = tx.objectStore(STORE_NAME);
      for (const rec of candidates) {
        const checkReq = store.get(rec.id);
        checkReq.onsuccess = () => {
          if (checkReq.result === undefined) {
            store.add(rec);
            inserted.push(rec);
          } else {
            skippedDuplicate++;
          }
        };
      }
      tx.oncomplete = () => resolve();
      tx.onerror = () => reject(tx.error || new Error('Atomic import failed'));
      tx.onabort = () => reject(tx.error || new Error('Atomic import aborted'));
    });

    return { inserted, skippedDuplicate };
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

  async clearAll() {
    this.pendingQueue.clear();
    this._notifyPending();
    const db = await this.open();
    if (!db) return false;
    await new Promise((resolve, reject) => {
      const tx = db.transaction(STORE_NAME, 'readwrite');
      tx.objectStore(STORE_NAME).clear();
      tx.oncomplete = () => resolve();
      tx.onerror = () => reject(tx.error || new Error('Clear failed'));
      tx.onabort = () => reject(tx.error || new Error('Clear aborted'));
    });
    return true;
  }
}
