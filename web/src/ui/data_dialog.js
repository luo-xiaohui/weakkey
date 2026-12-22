import {
  encodeV2CompatBackup,
  exportBackupVolumes,
  exportKeystrokesCsv,
  exportSummaryJson,
  parseBackupJson,
  previewV2CompatExport,
} from '../storage/backup_codec.js';
import { t } from '../i18n/index.js';

function triggerDownload(filename, content, mime) {
  const blob = new Blob([content], { type: mime });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

function dateStamp() {
  const d = new Date();
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`;
}

export function buildBackup(sessions, settings, version, extras) {
  const volumes = exportBackupVolumes(sessions, settings, version, extras);
  return volumes.map((json, i) => ({
    name: `weakkey-backup-${dateStamp()}${volumes.length > 1 ? `-${i + 1}of${volumes.length}` : ''}.json`, json, saved: false,
  }));
}
export function saveBackupFile(file) {
  triggerDownload(file.name, file.json, 'application/json');
  file.saved = true;
}

export class DataDialog {
  constructor(dialogEl, callbacks) {
    this.el = dialogEl;
    this.onImportAtomic = callbacks.onImportAtomic;
    this.onClearSessions = callbacks.onClearSessions || callbacks.onClearAll;
    this.onClearAll = callbacks.onClearAll;
    this.onMarkBackedUp = callbacks.onMarkBackedUp;
    this.onStartDemo = callbacks.onStartDemo;
    this.onExitDemo = callbacks.onExitDemo;
    this.getState = callbacks.getState;
    this.armedMode = null; // null | 'sessions' | 'all'
    this.statusMsg = '';
    this.statusError = false;
    this.v2PreviewOpen = false;
    this.volumes = null; // Parts of a split backup waiting for their own click.
  }

  get reportText() { return this.statusMsg; }
  get reportError() { return this.statusError; }

  _handleFile(file) { return this._handleFiles(file ? [file] : []); }

  // Read every file before the first write: a damaged volume must not leave a partial restore.
  async _handleFiles(files) {
    const { demoMode } = this.getState();
    if (!files.length || demoMode) return;
    let committed = 0;
    try {
      const batch = [];
      for (const file of files) {
        const fail = msg => Error(files.length > 1 && file.name ? `${file.name}: ${msg}` : msg);
        if(file.size>64*1024*1024)throw fail('Backup exceeds 64 MiB');
        const one = parseBackupJson(file.arrayBuffer?await file.arrayBuffer():await file.text());
        if (!one.ok) throw fail(one.errorMessage || t('data.invalid'));
        batch.push(one);
      }
      const parsed = { invalidSkipped: 0, unknownTracksSkipped: 0 };
      let added = 0, dup = 0, conflicts = 0, banksImported = 0;
      for (const one of batch) {
        const res = await this.onImportAtomic(one.sessions, one.preferences, {
          wordBanks: one.wordBanks || [],
          extensions: one.extensions || {},
          clockWatermarks: one.clockWatermarks || {},
        });
        committed++;
        added += Array.isArray(res?.inserted) ? res.inserted.length : (res?.added || 0);
        dup += (res?.skippedDuplicate || 0) + one.duplicatesInFile;
        conflicts += (res?.conflicts || 0) + one.conflictsInFile;
        banksImported += res?.banksAdded ?? (one.wordBanks || []).length;
        parsed.invalidSkipped += one.invalidSkipped || 0;
        parsed.unknownTracksSkipped += one.unknownTracksSkipped || 0;
      }
      if (added === 0 && banksImported > 0) {
        this.statusMsg = t('data.import_decks', { banks: banksImported });
      } else if (banksImported > 0) {
        this.statusMsg = t('data.import_ok_decks', {
          added, banks: banksImported, dup, inv: parsed.invalidSkipped || 0,
        });
      } else if (added === 0 && dup > 0) {
        this.statusMsg = t('data.import_none', { dup });
      } else {
        this.statusMsg = t('data.import_ok', {
          added, dup, inv: parsed.invalidSkipped || 0,
        });
      }
      if(dup||parsed.invalidSkipped||parsed.unknownTracksSkipped)
        this.statusMsg+=' '+t('data.details',{dup,conflicts,invalid:parsed.invalidSkipped,unknown:parsed.unknownTracksSkipped});
      this.statusError = false;
      this.render();
    } catch (err) {
      const message = String(err?.message || err);
      this.statusMsg = committed
        ? t('data.import_partial', { done: committed, n: files.length, file: files[committed]?.name || '', msg: message }) : message;
      this.statusError = true;
      this.render();
    }
  }

  // Browsers may silently block every download after the first one of a click, so each part of a
  // split backup gets its own button. History counts as backed up once all parts were saved.
  offerVolumes(files) {
    this.volumes = files;
    this.statusMsg = t('data.export_volumes', { n: files.length });
    this.statusError = false;
    this.render();
  }

  open() {
    this.volumes = null;
    this.armedMode = null;
    this.statusMsg = '';
    this.statusError = false;
    this.v2PreviewOpen = false;
    this.render();
    if (!this.el.open) this.el.showModal();
  }

  close() { if (this.el.open) this.el.close(); }

  render() {
    const {
      sessions, summaries, agg, impact, settings, demoMode, version, extras, customDecks,
    } = this.getState();
    const deckList = Array.isArray(customDecks) ? customDecks : (extras?.wordBanks || []);
    const sCount = sessions.length;
    const dCount = deckList.length;

    const frag = document.createDocumentFragment();
    const h2 = document.createElement('h2');
    h2.textContent = t('data.title');
    frag.appendChild(h2);

    const pInfo = document.createElement('p');
    const lastBk = settings.backupTs ? new Date(settings.backupTs).toLocaleDateString() : t('data.never_backed_up');
    pInfo.textContent = t('data.stored_count', { n: sCount, last: lastBk });
    frag.appendChild(pInfo);

    if (settings.backupDirty && dCount > 0) {
      const dirty = document.createElement('p');
      dirty.style.color = 'var(--accent-text)';
      dirty.textContent = t('data.backup_dirty');
      frag.appendChild(dirty);
    }

    // Export section
    const hExp = document.createElement('h4');
    hExp.textContent = t('data.export');
    frag.appendChild(hExp);

    const expRow = document.createElement('div');
    expRow.className = 'row2';
    const bBackup = document.createElement('button');
    bBackup.type = 'button';
    bBackup.className = 'btn primary';
    bBackup.textContent = t('data.export_backup');
    bBackup.disabled = sCount === 0 && dCount === 0;
    bBackup.addEventListener('click', () => {
      let files;
      try {files=buildBackup(sessions,settings,version,extras);}
      catch(e){this.statusMsg=e.message;this.statusError=true;this.render();return;}
      if (files.length > 1) { this.offerVolumes(files); return; }
      this.volumes = null;
      saveBackupFile(files[0]);
      this.onMarkBackedUp();
      this.statusMsg = t('data.export_started');
      this.statusError = false;
      this.render();
    });

    const bCsv = document.createElement('button');
    bCsv.type = 'button';
    bCsv.className = 'btn';
    bCsv.textContent = t('data.export_csv');
    bCsv.disabled = sCount === 0;
    bCsv.addEventListener('click', () => {
      triggerDownload(`weakkey-keystrokes-${dateStamp()}.csv`, exportKeystrokesCsv(sessions), 'text/csv;charset=utf-8');
      this.statusMsg = t('data.export_started');
      this.statusError = false;
      this.render();
    });

    const bSummary = document.createElement('button');
    bSummary.type = 'button';
    bSummary.className = 'btn';
    bSummary.textContent = t('data.export_summary');
    bSummary.disabled = sCount === 0;
    bSummary.addEventListener('click', () => {
      triggerDownload(`weakkey-summary-${dateStamp()}.json`, exportSummaryJson(settings, sessions, summaries, agg, impact, version), 'application/json');
      this.statusMsg = t('data.export_started');
      this.statusError = false;
      this.render();
    });
    expRow.append(bBackup, bCsv, bSummary);
    frag.appendChild(expRow);

    if (this.volumes) {
      const parts = document.createElement('div');
      parts.className = 'row2 backup-parts';
      this.volumes.forEach((file, i) => {
        const b = document.createElement('button');
        b.type = 'button';
        b.className = `btn${file.saved ? '' : ' primary'}`;
        b.textContent = t(file.saved ? 'data.volume_saved' : 'data.volume_save', { i: i + 1, n: this.volumes.length });
        b.addEventListener('click', () => {
          saveBackupFile(file);
          if (this.volumes.every((f) => f.saved)) {
            this.onMarkBackedUp();
            this.statusMsg = t('data.volumes_done', { n: this.volumes.length });
          }
          this.render();
        });
        parts.appendChild(b);
      });
      frag.appendChild(parts);
    }

    // Secondary v2 compat export
    const v2Wrap = document.createElement('div');
    v2Wrap.className = 'v2-compat-wrap';
    const bV2 = document.createElement('button');
    bV2.type = 'button';
    bV2.className = 'btn btn-sm v2-compat-trigger';
    bV2.textContent = t('data.v2_compat_btn');
    bV2.disabled = sCount === 0;
    bV2.addEventListener('click', () => { this.v2PreviewOpen = !this.v2PreviewOpen; this.render(); });
    v2Wrap.appendChild(bV2);

    if (this.v2PreviewOpen && sCount > 0) {
      const pv = previewV2CompatExport(sessions);
      const pvBox = document.createElement('div');
      pvBox.className = 'v2-compat-preview';
      const pvMsg = document.createElement('div');
      pvMsg.textContent = pv.included > 0
        ? t('data.v2_compat_preview', {
          inc: pv.included, exc: pv.excluded, zh: pv.excludedZh,
          custom: pv.excludedCustom, sandbox: pv.excludedSandbox, other: pv.excludedOther,
        })
        : t('data.v2_compat_none');
      pvBox.appendChild(pvMsg);
      const pvBtns = document.createElement('div');
      pvBtns.className = 'row2';
      if (pv.included > 0) {
        const bGo = document.createElement('button');
        bGo.type = 'button';
        bGo.className = 'btn btn-sm primary';
        bGo.textContent = t('data.v2_compat_confirm');
        bGo.addEventListener('click', () => {
          const { payload } = encodeV2CompatBackup(sessions, version);
          triggerDownload(`weakkey-v2-compat-${dateStamp()}.json`, payload, 'application/json');
          this.v2PreviewOpen = false;
          this.statusMsg = t('data.v2_compat_done');
          this.statusError = false;
          this.render();
        });
        pvBtns.appendChild(bGo);
      }
      const bCancel = document.createElement('button');
      bCancel.type = 'button';
      bCancel.className = 'btn btn-sm';
      bCancel.textContent = t('data.v2_compat_cancel');
      bCancel.addEventListener('click', () => { this.v2PreviewOpen = false; this.render(); });
      pvBtns.appendChild(bCancel);
      pvBox.appendChild(pvBtns);
      v2Wrap.appendChild(pvBox);
    }
    frag.appendChild(v2Wrap);

    // Import section
    const hImp = document.createElement('h4');
    hImp.textContent = t('data.import');
    frag.appendChild(hImp);

    const drop = document.createElement('div');
    drop.className = `dropzone${demoMode ? ' disabled' : ''}`;
    if (demoMode) drop.dataset.demoDisabled = 'true';
    drop.textContent = demoMode ? t('data.demo_import_disabled') : t('data.import_drop');
    const fileInput = document.createElement('input');
    fileInput.type = 'file';
    fileInput.multiple = true;
    fileInput.accept = '.json,application/json';
    fileInput.hidden = true;
    if (!demoMode) {
      drop.addEventListener('click', () => fileInput.click());
      drop.addEventListener('dragover', (e) => { e.preventDefault(); drop.classList.add('over'); });
      drop.addEventListener('dragleave', () => drop.classList.remove('over'));
      drop.addEventListener('drop', (e) => { e.preventDefault(); drop.classList.remove('over'); this._handleFiles([...(e.dataTransfer?.files || [])]); });
      fileInput.addEventListener('change', () => { this._handleFiles([...(fileInput.files || [])]); fileInput.value = ''; });
    }
    frag.append(drop, fileInput);

    // Demo mode
    const hDemo = document.createElement('h4');
    hDemo.textContent = t('data.demo');
    frag.appendChild(hDemo);
    const demoBtn = document.createElement('button');
    demoBtn.type = 'button';
    demoBtn.className = 'btn';
    demoBtn.textContent = demoMode ? t('demo.exit') : t('data.try_demo');
    demoBtn.addEventListener('click', () => {
      if (demoMode) this.onExitDemo(); else this.onStartDemo();
      this.close();
    });
    frag.appendChild(demoBtn);

    // Danger zone — split clear sessions vs reset all local data (P0-20 / P1-62)
    const hDanger = document.createElement('h4');
    hDanger.textContent = t('data.danger');
    frag.appendChild(hDanger);

    const dangerRow = document.createElement('div');
    dangerRow.className = 'row2';
    const bClearSess = document.createElement('button');
    bClearSess.type = 'button';
    bClearSess.className = `btn danger${this.armedMode === 'sessions' ? ' armed' : ''}`;
    bClearSess.disabled = demoMode || sCount === 0;
    bClearSess.textContent = this.armedMode === 'sessions'
      ? t('data.clear_sessions_confirm', { sessions: sCount, decks: dCount })
      : t('data.clear_sessions');
    bClearSess.addEventListener('click', async () => {
      if (this.armedMode !== 'sessions') { this.armedMode = 'sessions'; this.render(); return; }
      try {if(await this.onClearSessions()===false)throw Error(t('storage.unavailable'));}
      catch(e){this.armedMode=null;this.statusMsg=e.message;this.statusError=true;this.render();return;}
      this.armedMode = null;
      this.statusMsg = t('data.cleared');
      this.statusError = false;
      this.render();
    });

    const bResetAll = document.createElement('button');
    bResetAll.type = 'button';
    bResetAll.className = `btn danger${this.armedMode === 'all' ? ' armed' : ''}`;
    bResetAll.disabled = demoMode || (sCount === 0 && dCount === 0);
    bResetAll.textContent = this.armedMode === 'all'
      ? t('data.reset_all_confirm', { sessions: sCount, decks: dCount })
      : t('data.reset_all');
    bResetAll.addEventListener('click', async () => {
      if (this.armedMode !== 'all') { this.armedMode = 'all'; this.render(); return; }
      try {if(await this.onClearAll()===false)throw Error(t('storage.unavailable'));}
      catch(e){this.armedMode=null;this.statusMsg=e.message;this.statusError=true;this.render();return;}
      this.armedMode = null;
      this.statusMsg = t('data.cleared');
      this.statusError = false;
      this.render();
    });
    dangerRow.append(bClearSess, bResetAll);
    frag.appendChild(dangerRow);

    if (this.statusMsg) {
      const msg = document.createElement('p');
      msg.style.marginTop = '10px';
      msg.style.color = this.statusError ? 'var(--err)' : 'var(--ok)';
      msg.textContent = this.statusMsg;
      frag.appendChild(msg);
    }

    const about = document.createElement('div');
    about.className = 'dlg-about';
    about.textContent = t('data.about_line', { version });
    frag.appendChild(about);

    const foot = document.createElement('div');
    foot.className = 'row2';
    foot.style.justifyContent = 'flex-end';
    foot.style.marginTop = '14px';
    const bClose = document.createElement('button');
    bClose.type = 'button';
    bClose.className = 'btn';
    bClose.textContent = t('dlg.close');
    bClose.addEventListener('click', () => this.close());
    foot.appendChild(bClose);
    frag.appendChild(foot);

    this.el.replaceChildren(frag);
  }
}
