import {
  encodeV2CompatBackup,
  exportBackupJson,
  exportKeystrokesCsv,
  exportSummaryJson,
  parseBackupJson,
  previewV2CompatExport,
} from '../storage/backup_codec.js';
import { t } from '../i18n/index.js';

const SEVEN_DAYS_MS = 7 * 24 * 60 * 60 * 1000;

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

export class DataDialog {
  constructor(
    dialogEl,
    {
      getSessions,
      getSettings,
      getSummaries,
      getAggregate,
      getImpact,
      getAppVersion,
      getBackupExtras,
      getPendingCount,
      onImportAtomic,
      onBackupCompleted,
      onClearAll,
      isDemoMode,
    }
  ) {
    this.el = dialogEl;
    this.getSessions = getSessions;
    this.getSettings = getSettings;
    this.getSummaries = getSummaries;
    this.getAggregate = getAggregate;
    this.getImpact = getImpact;
    this.getAppVersion = getAppVersion;
    this.getBackupExtras = getBackupExtras || (() => ({}));
    this.getPendingCount = getPendingCount || (() => 0);
    this.onImportAtomic = onImportAtomic;
    this.onBackupCompleted = onBackupCompleted;
    this.onClearAll = onClearAll;
    this.isDemoMode = isDemoMode;
    this.clearArmed = false;
    this.v2PreviewOpen = false;
    this.reportText = '';
    this.reportError = false;
  }

  open() {
    this.clearArmed = false;
    this.v2PreviewOpen = false;
    this.reportText = '';
    this.reportError = false;
    this._render();
    if (!this.el.open) this.el.showModal();
  }

  _needsBackup() {
    if (this.getPendingCount() > 0) return true;
    const sessions = this.getSessions();
    const settings = this.getSettings();
    if (!sessions.length) return false;
    const now = Date.now();
    const latest = sessions[sessions.length - 1].startedAt || 0;
    if (settings.backupTs) {
      return latest > settings.backupTs && now - settings.backupTs >= SEVEN_DAYS_MS;
    }
    const earliest = sessions[0].startedAt || latest;
    return now - earliest >= SEVEN_DAYS_MS;
  }

  async _handleFile(file) {
    if (!file || this.isDemoMode()) return;
    try {
      const text = await file.text();
      const parsed = parseBackupJson(text);
      if (!parsed.ok) {
        this.reportError = true;
        this.reportText = parsed.errorMessage;
        this._render();
        return;
      }

      const res = await this.onImportAtomic(
        parsed.sessions,
        parsed.preferences,
        {
          wordBanks: parsed.wordBanks || [],
          extensions: parsed.extensions || {},
          clockWatermarks: parsed.clockWatermarks || {},
        }
      );
      const inserted = res?.inserted || [];
      const skippedDuplicate = res?.skippedDuplicate || 0;
      const banksAdded = res?.banksAdded || 0;
      const totalDup = skippedDuplicate + parsed.duplicatesInFile;
      this.reportError = false;
      if (inserted.length && banksAdded) {
        this.reportText = t('data.import_ok_decks', {
          added: inserted.length,
          banks: banksAdded,
          dup: totalDup,
          inv: parsed.invalidSkipped,
        });
      } else if (inserted.length) {
        this.reportText = t('data.import_ok', {
          added: inserted.length,
          dup: totalDup,
          inv: parsed.invalidSkipped,
        });
      } else if (banksAdded) {
        this.reportText = t('data.import_decks', { banks: banksAdded });
      } else {
        this.reportText = t('data.import_none', { dup: totalDup });
      }
      this._render();
    } catch (err) {
      this.reportError = true;
      this.reportText = String(err && err.message ? err.message : err);
      this._render();
    }
  }

  _render() {
    const sessions = this.getSessions();
    const settings = this.getSettings();
    const needsBackup = this._needsBackup();
    const demo = this.isDemoMode();

    this.el.replaceChildren();

    const head = document.createElement('div');
    head.className = 'row2';
    head.style.justifyContent = 'space-between';
    const h2 = document.createElement('h2');
    h2.textContent = t('data.title');
    const closeBtn = document.createElement('button');
    closeBtn.type = 'button';
    closeBtn.className = 'btn btn-sm';
    closeBtn.textContent = '×';
    closeBtn.addEventListener('click', () => this.el.close());
    head.appendChild(h2);
    head.appendChild(closeBtn);
    this.el.appendChild(head);

    const desc = document.createElement('p');
    desc.textContent = t('data.desc');
    this.el.appendChild(desc);

    const statusLine = document.createElement('p');
    statusLine.className = 'sub';
    statusLine.textContent = settings.backupTs
      ? t('data.last_backup', { time: new Date(settings.backupTs).toLocaleString() })
      : t('data.never_backed_up');
    this.el.appendChild(statusLine);

    // 1. Backup & Restore (first)
    const hBackup = document.createElement('h4');
    hBackup.textContent = t('data.section_backup');
    this.el.appendChild(hBackup);

    const backupRow = document.createElement('div');
    backupRow.className = 'row2';

    const backupExtras = this.getBackupExtras();
    const hasBackupData = sessions.length > 0 || Boolean(backupExtras?.wordBanks?.length);

    const btnBackup = document.createElement('button');
    btnBackup.type = 'button';
    btnBackup.className = `btn${needsBackup ? ' primary' : ''}`;
    btnBackup.textContent = t('data.export_backup');
    btnBackup.disabled = !hasBackupData;
    btnBackup.addEventListener('click', () => {
      const json = exportBackupJson(sessions, settings, this.getAppVersion(), this.getBackupExtras());
      const dateStr = new Date().toISOString().slice(0, 10);
      triggerDownload(`weakkey-backup-${dateStr}.json`, json, 'application/json');
      if (!demo) this.onBackupCompleted(Date.now());
      this.reportError = false;
      this.reportText = t('data.backup_started');
      this._render();
    });
    backupRow.appendChild(btnBackup);
    this.el.appendChild(backupRow);

    // Secondary v2 compatible export entry + inline preflight confirmation bar
    const v2Wrap = document.createElement('div');
    v2Wrap.className = 'v2-compat-wrap';

    const btnV2 = document.createElement('button');
    btnV2.type = 'button';
    btnV2.className = 'btn btn-sm v2-compat-trigger';
    btnV2.textContent = t('data.v2_compat_btn');
    btnV2.disabled = !sessions.length;
    btnV2.addEventListener('click', () => {
      this.v2PreviewOpen = !this.v2PreviewOpen;
      this._render();
    });
    v2Wrap.appendChild(btnV2);

    if (this.v2PreviewOpen && sessions.length) {
      const preview = previewV2CompatExport(sessions, this.getAppVersion());
      const bar = document.createElement('div');
      bar.className = 'v2-compat-preview';

      const summary = document.createElement('div');
      summary.textContent = preview.included > 0
        ? t('data.v2_compat_preview', {
            inc: preview.included,
            exc: preview.excluded,
            zh: preview.excludedZh,
            custom: preview.excludedCustom,
            sandbox: preview.excludedSandbox,
            other: preview.excludedOther,
          })
        : t('data.v2_compat_none');
      bar.appendChild(summary);

      const actRow = document.createElement('div');
      actRow.className = 'row2';

      const btnConfirm = document.createElement('button');
      btnConfirm.type = 'button';
      btnConfirm.className = 'btn btn-sm primary';
      btnConfirm.textContent = t('data.v2_compat_confirm');
      btnConfirm.disabled = preview.included === 0;
      btnConfirm.addEventListener('click', () => {
        const res = encodeV2CompatBackup(sessions, this.getAppVersion());
        const dateStr = new Date().toISOString().slice(0, 10);
        triggerDownload(`weakkey-backup-v2compat-${dateStr}.json`, res.payload, 'application/json');
        this.v2PreviewOpen = false;
        this.reportError = false;
        this.reportText = t('data.v2_compat_done');
        this._render();
      });

      const btnCancel = document.createElement('button');
      btnCancel.type = 'button';
      btnCancel.className = 'btn btn-sm';
      btnCancel.textContent = t('data.v2_compat_cancel');
      btnCancel.addEventListener('click', () => {
        this.v2PreviewOpen = false;
        this._render();
      });

      actRow.appendChild(btnConfirm);
      actRow.appendChild(btnCancel);
      bar.appendChild(actRow);
      v2Wrap.appendChild(bar);
    }
    this.el.appendChild(v2Wrap);

    // Drag & drop import zone
    const fileInput = document.createElement('input');
    fileInput.type = 'file';
    fileInput.accept = '.json,application/json';
    fileInput.hidden = true;
    fileInput.disabled = demo;
    fileInput.addEventListener('change', () => {
      if (!demo && fileInput.files && fileInput.files[0]) this._handleFile(fileInput.files[0]);
      fileInput.value = '';
    });

    const drop = document.createElement('div');
    drop.className = demo ? 'dropzone disabled' : 'dropzone';
    drop.dataset.demoDisabled = demo ? 'true' : 'false';
    drop.setAttribute('aria-disabled', demo ? 'true' : 'false');
    drop.textContent = demo ? t('data.demo_import_disabled') : t('data.import_drop');
    if (!demo) {
      drop.addEventListener('click', () => fileInput.click());
      drop.addEventListener('dragover', (ev) => {
        ev.preventDefault();
        drop.classList.add('dragover');
      });
      drop.addEventListener('dragleave', () => drop.classList.remove('dragover'));
      drop.addEventListener('drop', (ev) => {
        ev.preventDefault();
        drop.classList.remove('dragover');
        const file = ev.dataTransfer && ev.dataTransfer.files && ev.dataTransfer.files[0];
        if (file) this._handleFile(file);
      });
    }
    this.el.appendChild(fileInput);
    this.el.appendChild(drop);

    if (this.reportText) {
      const rep = document.createElement('div');
      rep.className = this.reportError ? 'banner' : 'pending-bar';
      rep.textContent = this.reportText;
      this.el.appendChild(rep);
    }

    // 2. Analysis Exports (second)
    const hExports = document.createElement('h4');
    hExports.textContent = t('data.section_exports');
    this.el.appendChild(hExports);

    const expRow = document.createElement('div');
    expRow.className = 'row2';

    const btnCsv = document.createElement('button');
    btnCsv.type = 'button';
    btnCsv.className = 'btn';
    btnCsv.textContent = t('data.export_csv');
    btnCsv.disabled = !sessions.length;
    btnCsv.addEventListener('click', () => {
      const rawCsv = exportKeystrokesCsv(sessions);
      const csv = rawCsv.startsWith('\uFEFF') ? rawCsv : '\uFEFF' + rawCsv;
      const dateStr = new Date().toISOString().slice(0, 10);
      triggerDownload(`weakkey-keystrokes-${dateStr}.csv`, csv, 'text/csv;charset=utf-8');
    });

    const btnSummary = document.createElement('button');
    btnSummary.type = 'button';
    btnSummary.className = 'btn';
    btnSummary.textContent = t('data.export_summary');
    btnSummary.disabled = !sessions.length;
    btnSummary.addEventListener('click', () => {
      const json = exportSummaryJson(
        settings,
        sessions,
        this.getSummaries(),
        this.getAggregate(),
        this.getImpact(),
        this.getAppVersion()
      );
      const dateStr = new Date().toISOString().slice(0, 10);
      triggerDownload(`weakkey-summary-${dateStr}.json`, json, 'application/json');
    });

    expRow.appendChild(btnCsv);
    expRow.appendChild(btnSummary);
    this.el.appendChild(expRow);

    // 3. About & Privacy
    const hAbout = document.createElement('h4');
    hAbout.textContent = t('data.section_about');
    this.el.appendChild(hAbout);

    const aboutBox = document.createElement('div');
    aboutBox.className = 'dlg-about';
    aboutBox.textContent = t('data.about_privacy', { ver: this.getAppVersion() });
    this.el.appendChild(aboutBox);

    // 4. Clear all local data (two-step arming)
    if (!demo && sessions.length) {
      const clearRow = document.createElement('div');
      clearRow.className = 'row2';
      clearRow.style.marginTop = '16px';
      clearRow.style.justifyContent = 'flex-end';

      const btnClear = document.createElement('button');
      btnClear.type = 'button';
      btnClear.className = `btn danger${this.clearArmed ? ' armed' : ''}`;
      btnClear.textContent = this.clearArmed ? t('data.clear_confirm') : t('data.clear_all');
      btnClear.addEventListener('click', async () => {
        if (!this.clearArmed) {
          this.clearArmed = true;
          this._render();
          return;
        }
        await this.onClearAll();
        this.clearArmed = false;
        this.el.close();
      });
      clearRow.appendChild(btnClear);
      this.el.appendChild(clearRow);
    }
  }
}
