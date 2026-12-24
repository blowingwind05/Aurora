const editor = document.querySelector('.privacy-editor');
const scenario = preview.querySelector('[data-preview-privacy]');
const safety = menu.querySelector('[data-control-view="safety"]');
const modeButtons = [...safety.querySelectorAll('[data-privacy-mode]')];
const openEditor = safety.querySelector('[data-privacy-open]');
const presetList = editor.querySelector('[data-privacy-presets]');
const upload = editor.querySelector('[data-privacy-file]');
const chooseFile = editor.querySelector('[data-privacy-import]');
const artBoard = editor.querySelector('[data-art-board]');
const artStrip = editor.querySelector('[data-art-strip]');
const artManage = editor.querySelector('[data-art-manage]');
const artTools = editor.querySelector('[data-art-tools]');
const artScale = editor.querySelector('[data-art-scale]');
const localArt = [];
const savedCrops = new Map();
let activeDrag;
let noticeTimer;
const save = editor.querySelector('[data-privacy-save]');
const closeEditor = editor.querySelector('[data-privacy-close]');
const feedback = editor.querySelector('[data-art-import-error]');
const saveFeedback = privacyButtonFeedback(save);
const choices = [
  ['aurora-gradient', '极光蓝 · A'], ['aurora-black', '纯黑 · A'],
  ['aurora-gradient-icon', '极光蓝 · B'], ['aurora-black-icon', '纯黑 · B'],
  ['aurora-gradient-caps', '极光蓝 · C'], ['aurora-black-caps', '纯黑 · C'],
  ['aurora-paper', '极光浅灰'], ['aurora-blue', '蓝屏蓝']
].map(([id, title]) => ({ id, title, url: 'assets/wallpapers/screensavers/' + id + '.webp' }));
const defaultChoice = choices[0];
const modeLabels = { off: '关闭', 'display-off': '显示器已关闭', screensaver: '隐私屏保已开启' };

let saved = defaultChoice;
let editorTrigger;
let draft = defaultChoice;
let mode = 'off';
let requestedMode = null;
let switching = null;
let modeFailed = false;

for (const choice of choices) {
  const button = document.createElement('button');
  button.type = 'button';
  button.className = 'privacy-preset';
  const picture = document.createElement('img');
  picture.src = choice.url;
  picture.alt = '';
  const title = document.createElement('span');
  title.textContent = choice.title;
  button.append(picture, title);
  button.addEventListener('click', () => select(choice));
  presetList.append(button);
}

function renderSafety() {
  const supported = scenario.value !== 'unsupported';
  const editable = supported && scenario.value !== 'legacy';
  const active = !session.hidden && session.dataset.phase === 'connected';
  const showDisplayOff = scenario.value !== 'no-display-off';
  for (const button of modeButtons) {
    button.hidden = button.dataset.privacyMode === 'display-off' && !showDisplayOff;
    button.disabled = !active || !supported;
    button.setAttribute('aria-pressed', String(supported && button.dataset.privacyMode === (requestedMode ?? mode)));
  }
  openEditor.disabled = !active || !editable || switching !== null;
  const state = safety.querySelector('[data-privacy-state]');
  state.textContent = modeFailed ? '未能切换，已保留当前模式。可重试。' : '';
  state.dataset.state = switching !== null ? 'pending' : modeFailed ? 'error' : '';
  state.hidden = !state.textContent;
  const capability = safety.querySelector('[data-privacy-capability]');
  capability.textContent = !supported ? '当前被控端不支持隐私保护。'
    : !editable ? '被控端仅支持默认屏保。' : '';
  capability.hidden = !capability.textContent;
  menu.querySelector('[data-control-summary="safety"]').textContent = !supported ? '隐私保护不可用'
    : mode === 'off' ? '隐私保护已关闭' : modeLabels[mode];
}

function notice(message = '', error = false) {
  clearTimeout(noticeTimer);
  if (message) noticeTimer = setTimeout(() => notice(), 3600);
  feedback.hidden = !message;
  feedback.textContent = message;
  feedback.classList.toggle('is-error', error);
}

function renderEditor() {
  const image = editor.querySelector('[data-privacy-image]');
  if (image.getAttribute('src') !== draft.url) image.src = draft.url;
  editor.dataset.custom = String(!!draft.custom);
  artTools.hidden = !draft.custom;
  artManage.hidden = !localArt.length;
  if (!localArt.length) manageArt(false);
  for (const item of localArt) {
    item.tile.setAttribute('aria-pressed', String(item === draft));
  }
  renderCrop();
  const locked = session.hidden;
  [...presetList.children].forEach((button, index) => {
    button.disabled = locked;
    button.setAttribute('aria-pressed', String(choices[index] === draft));
  });
  chooseFile.disabled = locked;
  save.disabled = locked || (draft === saved && !cropChanged());
}

function select(choice) {
  saveFeedback.clear();
  draft = choice;
  manageArt(false);
  notice();
  renderEditor();
}

for (const button of modeButtons) {
  button.addEventListener('click', () => {
    const next = button.dataset.privacyMode;
    if ((requestedMode ?? mode) === next) return;
    clearTimeout(switching);
    requestedMode = next;
    modeFailed = false;
    switching = setTimeout(() => {
      modeFailed = scenario.value === 'mode-failed';
      if (!modeFailed) mode = next;
      requestedMode = null;
      switching = null;
      renderSafety();
    }, 500);
    renderSafety();
  });
}

openEditor.addEventListener('click', () => {
  editorTrigger = openPopover?.trigger;
  closePopover();
  select(saved);
  editor.showModal();
});

closeEditor.addEventListener('click', () => editor.close());
editor.addEventListener('close', () => {
  if (saved.custom) saved.crop = JSON.parse(savedCrops.get(saved));
  select(saved);
  if (session.hidden) {
    reopen.querySelector('button').focus({ preventScroll: true });
  } else {
    restoreSafetyEntry(editorTrigger, openEditor);
  }
});

function cropChanged() {
  return draft.custom && JSON.stringify(draft.crop) !== savedCrops.get(draft);
}

function renderCrop() {
  saveFeedback.clear();
  const image = artBoard.querySelector('img');
  if (!draft.custom) {
    image.style.cssText = '';
    return;
  }
  const {scale, x, y} = draft.crop;
  const w = Math.max(1, draft.ratio * 9/16) * scale / 100;
  const h = Math.max(1, 16/9 / draft.ratio) * scale / 100;
  image.style.width = w * 100 + '%';
  image.style.height = h * 100 + '%';
  image.style.left = (1-w) * x * 100 + '%';
  image.style.top = (1-h) * y * 100 + '%';
  artScale.value = scale;
  artScale.style.setProperty('--range-progress', ((scale - 100) / 2) + '%');
  artTools.querySelector('output').textContent = scale + '%';
  save.disabled = session.hidden || (draft === saved && !cropChanged());
}
function zoomArt(value) {
  if (!draft.custom) return;
  draft.crop.scale = Math.max(100, Math.min(300, value));
  renderCrop();
}
artScale.addEventListener('input', () => zoomArt(+artScale.value));
editor.querySelector('[data-art-minus]').onclick = () => zoomArt(+artScale.value-10);
editor.querySelector('[data-art-plus]').onclick = () => zoomArt(+artScale.value+10);
editor.querySelector('[data-art-center]').onclick = () => {
  draft.crop = {scale:100, x:0.5, y:0.5};
  renderCrop();
};
artBoard.onpointerdown = e => {
  if (!draft.custom || e.button !== 0) return;
  artBoard.setPointerCapture(e.pointerId);
  activeDrag = {left:e.clientX, top:e.clientY, ...draft.crop};
};
artBoard.onpointermove = e => {
  if (!activeDrag || !artBoard.hasPointerCapture(e.pointerId) || !draft.custom) return;
  const image = artBoard.querySelector('img');
  const dx = image.clientWidth - artBoard.clientWidth;
  const dy = image.clientHeight - artBoard.clientHeight;
  if (dx>0) draft.crop.x = Math.max(0,Math.min(1,activeDrag.x-(e.clientX-activeDrag.left)/dx));
  if (dy>0) draft.crop.y = Math.max(0,Math.min(1,activeDrag.y-(e.clientY-activeDrag.top)/dy));
  renderCrop();
};
artBoard.onlostpointercapture = () => { activeDrag = null; };
function manageArt(on) {
  artStrip.toggleAttribute('data-managing', on);
  artManage.textContent = on ? '完成' : '管理';
  for (const a of localArt) a.tile.setAttribute('aria-label', (on ? '移除 ' : '') + a.title);
}
artManage.onclick = () => manageArt(!artStrip.hasAttribute('data-managing'));
function addArt(file, url, image) {
  const tile = document.createElement('button');
  const item = {custom:true, title:file.name, ratio:image.naturalWidth/image.naturalHeight,
    url, tile, crop:{scale:100,x:0.5,y:0.5}};
  tile.type='button';
  image.alt='';
  const remove = document.createElement('span');
  remove.className = 'art-remove';
  const icon = new Image();
  icon.src = 'assets/icons/lucide/x.svg';
  icon.alt = '';
  remove.append(icon);
  tile.append(image, remove);
  tile.onclick = () => {
    if (!artStrip.hasAttribute('data-managing')) return select(item);
    localArt.splice(localArt.indexOf(item),1);
    tile.remove();
    if (draft === item) draft = item === saved ? defaultChoice : saved;
    if (item !== saved) {
      savedCrops.delete(item);
      URL.revokeObjectURL(url);
    }
    renderEditor();
  };
  localArt.push(item);
  artStrip.append(tile);
  return item;
}
async function importArt(files) {
  if (!files.length) return;
  let first;
  for (const file of files) {
    const url = URL.createObjectURL(file);
    const image = new Image();
    image.src = url;
    try {
      await image.decode();
      if (editor.open && !session.hidden) {
        const item = addArt(file, url, image);
        if (!first) first = item;
        continue;
      }
    } catch { /* Keep the previous selection on decode errors. */ }
    URL.revokeObjectURL(url);
  }
  if (!first) return notice('无法读取图片，请重新选择。',true);
  select(first);
  first.tile.scrollIntoView({block:'nearest',inline:'nearest'});
}
chooseFile.onclick = () => upload.click();
upload.onchange = () => {
  const files = [...upload.files];
  upload.value = '';
  importArt(files);
};
editor.ondragover = e => {e.preventDefault(); editor.dataset.dropping='';};
editor.ondragleave = e => {if (!editor.contains(e.relatedTarget)) delete editor.dataset.dropping;};
editor.ondrop = e => {e.preventDefault();delete editor.dataset.dropping;importArt([...e.dataTransfer.files]);};

save.addEventListener('click', () => {
  if (scenario.value === 'offline') {
    hideWindow();
    return;
  }
  if (scenario.value === 'failed') return saveFeedback.show(false);
  const previous = saved;
  saved = draft;
  if (saved.custom) savedCrops.set(saved, JSON.stringify(saved.crop));
  if (previous.custom && previous !== saved && !localArt.includes(previous)) {
    savedCrops.delete(previous);
    URL.revokeObjectURL(previous.url);
  }
  renderEditor();
  saveFeedback.show(true);
  renderSafety();
});

scenario.addEventListener('change', () => {
  clearTimeout(switching);
  requestedMode = null;
  switching = null;
  mode = 'off';
  modeFailed = false;
  renderSafety();
});
session.addEventListener('preview-session-closed', () => {
  clearTimeout(switching);
  requestedMode = null;
  switching = null;
  mode = 'off';
  modeFailed = false;
  renderSafety();
});
if (startupPreview.get('editor') === 'privacy') {
  window.addEventListener('load', () => {
    controls.click();
    menu.querySelector('[data-control-page="safety"]').click();
    openEditor.click();
  }, {once:true});
}
new MutationObserver(renderSafety).observe(session, { attributes: true, attributeFilter: ['hidden', 'data-phase'] });
renderSafety();
