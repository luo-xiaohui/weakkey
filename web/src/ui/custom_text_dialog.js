import { normalizeCustomText } from '../core/session_gen.js';
import { t } from '../i18n/index.js';

export class CustomTextDialog {
  constructor(dialogEl, { getSettings, onUpdateSettings, onStartCustom }) {
    this.el = dialogEl;
    this.getSettings = getSettings;
    this.onUpdateSettings = onUpdateSettings;
    this.onStartCustom = onStartCustom;
    this.draftText = '';
  }

  open() {
    this._render();
    if (!this.el.open) this.el.showModal();
  }

  _render() {
    const settings = this.getSettings();
    this.el.replaceChildren();

    const title = document.createElement('h3');
    title.textContent = t('custom.title');
    this.el.appendChild(title);

    const desc = document.createElement('p');
    desc.className = 'desc';
    desc.textContent = t('custom.desc');
    this.el.appendChild(desc);

    const textarea = document.createElement('textarea');
    textarea.className = 'custom-ta';
    textarea.rows = 6;
    textarea.placeholder = t('custom.placeholder');
    textarea.value = this.draftText;
    this.el.appendChild(textarea);

    const optsWrap = document.createElement('div');
    optsWrap.className = 'custom-opts';

    const makeCheck = (key, labelKey, checked) => {
      const lbl = document.createElement('label');
      lbl.className = 'chk-row';
      const inp = document.createElement('input');
      inp.type = 'checkbox';
      inp.checked = Boolean(checked);
      inp.dataset.opt = key;
      const span = document.createElement('span');
      span.textContent = t(labelKey);
      lbl.appendChild(inp);
      lbl.appendChild(span);
      return { lbl, inp };
    };

    const cCase = makeCheck('customKeepCase', 'custom.keep_case', settings.customKeepCase);
    const cPunct = makeCheck('customKeepPunct', 'custom.keep_punct', settings.customKeepPunct);
    const cSave = makeCheck('customSaveHistory', 'custom.save_history', settings.customSaveHistory);

    optsWrap.appendChild(cCase.lbl);
    optsWrap.appendChild(cPunct.lbl);
    optsWrap.appendChild(cSave.lbl);
    this.el.appendChild(optsWrap);

    const previewHeader = document.createElement('div');
    previewHeader.className = 'sub';
    previewHeader.style.marginTop = '10px';
    this.el.appendChild(previewHeader);

    const previewBox = document.createElement('div');
    previewBox.className = 'custom-preview';
    this.el.appendChild(previewBox);

    const actions = document.createElement('div');
    actions.className = 'dlg-actions';

    const cancelBtn = document.createElement('button');
    cancelBtn.type = 'button';
    cancelBtn.className = 'btn';
    cancelBtn.textContent = t('custom.cancel');
    cancelBtn.addEventListener('click', () => this.el.close());

    const startBtn = document.createElement('button');
    startBtn.type = 'button';
    startBtn.className = 'btn primary';
    startBtn.textContent = t('custom.start');

    actions.appendChild(cancelBtn);
    actions.appendChild(startBtn);
    this.el.appendChild(actions);

    const updatePreview = () => {
      this.draftText = textarea.value;
      const normalized = normalizeCustomText(this.draftText, {
        keepCase: cCase.inp.checked,
        keepPunct: cPunct.inp.checked,
      });
      const words = normalized ? normalized.split(' ').filter(Boolean).length : 0;
      const chars = normalized.length;
      previewHeader.textContent = t('custom.preview', { words, chars });
      previewBox.textContent = normalized || '—';
      startBtn.disabled = chars < 5;
    };

    const onOptChange = () => {
      this.onUpdateSettings({
        customKeepCase: cCase.inp.checked,
        customKeepPunct: cPunct.inp.checked,
        customSaveHistory: cSave.inp.checked,
      });
      updatePreview();
    };

    textarea.addEventListener('input', updatePreview);
    cCase.inp.addEventListener('change', onOptChange);
    cPunct.inp.addEventListener('change', onOptChange);
    cSave.inp.addEventListener('change', onOptChange);

    startBtn.addEventListener('click', () => {
      const normalized = normalizeCustomText(this.draftText, {
        keepCase: cCase.inp.checked,
        keepPunct: cPunct.inp.checked,
      });
      if (normalized.length < 5) return;
      this.el.close();
      this.onStartCustom(this.draftText, {
        keepCase: cCase.inp.checked,
        keepPunct: cPunct.inp.checked,
        saveHistory: cSave.inp.checked,
      });
    });

    updatePreview();
    setTimeout(() => textarea.focus(), 0);
  }
}
