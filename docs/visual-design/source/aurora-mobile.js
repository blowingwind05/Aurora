const app = document.querySelector('.mobile-app');
const panels = [...app.querySelectorAll('[data-view-panel]')];
const tabs = [...app.querySelectorAll('.tab-bar button')];
const sheet = app.querySelector('.sheet-frame');
const sheetCard = sheet.querySelector('.mobile-sheet');
const sheetHeader = sheet.querySelector('.sheet-header');
const sheetBody = sheet.querySelector('.sheet-body');
const sheetPanels = [...sheet.querySelectorAll('[data-sheet-panel]')];
const sheetBack = sheet.querySelector('[data-sheet-back]');
const toast = app.querySelector('.toast');
const image = app.querySelector('.stream-stage img');
const stream = app.querySelector('.stream');
const accountList = app.querySelector('[data-account-list]');

const orb = app.querySelector('[data-orb]');
const streamStage = app.querySelector('[data-stream-stage]');
const remoteCursor = app.querySelector('[data-remote-cursor]');
const drawerBackdrop = app.querySelector('[data-drawer-backdrop]');
const drawer = app.querySelector('[data-drawer]');
const drawerHeader = drawer.querySelector('[data-drawer-header]');
const drawerTitle = app.querySelector('[data-drawer-title]');
const drawerBack = app.querySelector('[data-drawer-back]');
const drawerPages = [...app.querySelectorAll('[data-drawer-page]')];
const kbdDock = app.querySelector('[data-keyboard-dock]');
const displayChips = app.querySelector('[data-display-chips]');
const audioSync = drawer.querySelector('[data-sync-audio]');
const remoteMute = drawer.querySelector('[data-remote-mute]');
const captureVolume = drawer.querySelector('#capture-volume');
const volumeOutput = drawer.querySelector('[data-volume-value]');
const passwordInput = sheet.querySelector('[data-unlock-input]');
const savePassword = sheet.querySelector('[data-save-unlock]');
const autoUnlock = drawer.querySelector('[data-auto-unlock]');
const unlockOnce = stream.querySelector('[data-manual-unlock]');
const demoLock = document.querySelector('[data-demo-lock]');
const showPassword = sheet.querySelector('[data-unlock-visibility]');
let enableOnSave = false;
let unlockTimer;
let draggedOrb = false;
let dockSide;
let dockPosition;
const orbSize = 44;

const profiles = [
  { name: '博丽灵梦', photo: 'assets/demo/reimu.png', login: 'reimu@github', network: 'aurora-demo', address: '100.100.0.18' },
  { name: '周青', login: 'qing@example.com', network: 'lab-demo', address: '100.100.0.24' }
];
const devices = {
  study: {
    name: '书房主机',
    lan: '192.168.1.36',
    tailscale: '100.100.0.36',
    ipv6: '2001:da8:d800:4a4d::9b21',
    online: true,
    hasUnlock: true, autoUnlock: false, locked: false
  },
  living: {
    name: '客厅电脑',
    tailscale: '100.100.0.56',
    online: false,
    hasUnlock: false, autoUnlock: false, locked: false
  }
};
const wallpapers = [
  ['aurora-gradient', '极光蓝 · A'], ['aurora-black', '纯黑 · A'],
  ['aurora-gradient-icon', '极光蓝 · B'], ['aurora-black-icon', '纯黑 · B'],
  ['aurora-gradient-caps', '极光蓝 · C'], ['aurora-black-caps', '纯黑 · C'],
  ['aurora-paper', '极光浅灰'], ['aurora-blue', '蓝屏蓝']
].map(([id, title]) => ({ id, title, url: 'assets/wallpapers/screensavers/' + id + '.webp' }));
const sheetTitles = {
  feedback: '反馈', 'device-copy-ip': '复制 IP 地址', 'device-unlock': '自动解锁',
  input: '默认输入方式', 'add-account': '添加 Tailscale 账户', logout: '退出登录'
};

let signedIn = true;
let activeProfile = profiles[0];
let accountSwitchTimer;
let selectedDevice = 'study';
let powerAction;
let toastTimer;
let savedWallpaper = wallpapers[0];
let draftWallpaper = savedWallpaper;
let sheetDrag;
let sheetCloseTimer;

// Stream session state
let streamDisplays = [
  { id: 'main', name: '主显示器', virtual: false, photo: 'assets/wallpapers/default/kirkjufell-aurora.webp' },
  { id: 'ext', name: '显示器 2', virtual: false, photo: 'assets/wallpapers/default/mount-fuji.webp' }
];
let activeDisplayId = 'main';
let virtualSeq = 0;
let streamRes = '1080p';
let streamFps = '60';
let streamBitrate = 25;
let streamInput = '触控板';
let virtualControls = '关闭';
const previewHost = new URLSearchParams(location.hash.slice(1));
let nativeTouch;
const hostPicker = document.querySelector('[data-preview-host]');
const remoteKeys = createKeyboard(kbdDock, () => { if (orb.dataset.dock) parkOrb(); });
hostPicker.addEventListener('change', () => {
  const params = new URLSearchParams(location.hash.slice(1));
  params.set('host', hostPicker.value);
  applyHostKeyboard(params);
  if (!nativeTouch && streamInput === '原生触控') setStreamInputMode('直接触控');
});
function applyHostKeyboard(params) {
  const host = (params.get('host') || 'windows').toLowerCase();
  const mac = ['mac', 'macos', 'darwin'].includes(host);
  nativeTouch = host === 'windows' && params.get('touch') !== '0';
  app.querySelector('[data-stream-input="原生触控"]').hidden = !nativeTouch;
  hostPicker.value = mac ? 'mac' : host;
  remoteKeys.setHost(host);
}
applyHostKeyboard(previewHost);
let streamPrivacy = '关闭';
let drawerPage = 'main';
let drawerCloseTimer;
let drawerDrag;
let orbStowTimer;
let orbDrag;
let cursorPos = { x: 0.52, y: 0.46 };

const startupScreen = stream.querySelector('[data-startup-screen]');
const startupSteps = ['正在选择线路…', '正在验证设备…', '正在启动远程桌面…', '正在接收画面…'];
let startupTimer;
function connectPreview(step = null) {
  navigate('stream');
  clearTimeout(orbStowTimer);
  startupScreen.hidden = false;
  startupScreen.querySelector('strong').textContent = '正在连接「' + (previewHost.get('name') || '书房主机') + '」';
  const label = startupScreen.querySelector('[data-startup-label]');
  let i = Math.max(0, Math.min(3, Number(step) || 0));
  label.textContent = startupSteps[i];
  if (step === null) startupTimer = setInterval(() => {
    if (++i < startupSteps.length) label.textContent = startupSteps[i];
    else { clearInterval(startupTimer); startupScreen.hidden = true; resetOrbPosition(); }
  }, 1400);
}
startupScreen.querySelector('button').addEventListener('click', () => navigate('devices'));

function navigate(view) {
  if (!kbdDock.hidden) toggleKeyboardDock(false);
  clearInterval(startupTimer);
  startupScreen.hidden = true;
  closeSheet();
  closeDrawer(true);
  clearTimeout(toastTimer);
  toast.hidden = true;
  app.dataset.view = view;
  document.body.dataset.previewStream = String(view === 'stream');
  panels.forEach(panel => { panel.hidden = panel.dataset.viewPanel !== view; });
  tabs.forEach(tab => {
    if (tab.dataset.nav === view) tab.setAttribute('aria-current', 'page');
    else if ((tab.dataset.nav === 'more' && ['settings', 'about'].includes(view)) ||
      (tab.dataset.nav === 'account' && view === 'accounts')) tab.setAttribute('aria-current', 'true');
    else tab.removeAttribute('aria-current');
  });
  app.querySelector('.mobile-content').scrollTop = 0;
  if (view === 'stream') {
    selectedDevice = 'study';
    app.querySelector('[data-stream-clipboard]').checked = !!devices[selectedDevice].clipboardSync;
    stream.focus({ preventScroll: true });
    updateLock(devices.study.locked);
    resetOrbPosition();
  } else {
    clearTimeout(orbStowTimer);
    clearTimeout(unlockTimer);
    unlockTimer = undefined;
    unlockOnce.disabled = false;
    unlockOnce.querySelector('span').textContent = '一键解锁';
  }
  if (view === 'accounts' || view === 'about') {
    app.querySelector('[data-view-panel="' + view + '"] h1').focus();
  }
}

function message(text, duration = 1800) {
  clearTimeout(toastTimer);
  toast.textContent = text;
  toast.hidden = false;
  toastTimer = setTimeout(() => { toast.hidden = true; }, duration);
}

function renderAvatar(container, profile) {
  const initial = profile.name[0];
  container.textContent = initial;
  if (!profile.photo) return;
  const photo = new Image();
  photo.alt = '';
  photo.onerror = () => { if (photo.parentNode === container) container.textContent = initial; };
  photo.src = profile.photo;
  container.replaceChildren(photo);
}

function renderAccount() {
  const hasDemoDevices = activeProfile === profiles[0];
  app.querySelector('[data-device-list]').hidden = !signedIn || !hasDemoDevices;
  app.querySelector('[data-devices-empty]').hidden = !signedIn || hasDemoDevices;
  app.querySelector('[data-signed-out]').hidden = signedIn;
  app.querySelector('[data-account-details]').hidden = !signedIn;
  app.querySelector('[data-account-signin]').hidden = signedIn;
  app.querySelector('.tab-bar .avatar').hidden = !signedIn;
  app.querySelector('[data-signed-out-mark]').hidden = signedIn;
  app.querySelectorAll('[data-account-initial]').forEach(label => renderAvatar(label, activeProfile));
  for (const key of ['name', 'login', 'network', 'address']) {
    app.querySelector('[data-account-' + key + ']').textContent = activeProfile[key];
  }
  renderAccountList();
}

function renderAccountList() {
  const rows = profiles.map(profile => {
    const row = document.createElement('li');
    const button = document.createElement('button');
    button.type = 'button';
    button.className = 'account-option';
    button.innerHTML = '<span class="avatar" aria-hidden="true"></span><span class="account-profile"><strong></strong><small></small></span><i class="icon check" aria-hidden="true" hidden></i>';
    renderAvatar(button.querySelector('.avatar'), profile);
    button.querySelector('strong').textContent = profile.name;
    button.querySelector('small').textContent = profile.login + ' · ' + profile.network;
    if (profile === activeProfile) {
      button.setAttribute('aria-current', 'true');
      button.querySelector('.check').hidden = false;
    } else {
      button.addEventListener('click', () => switchAccount(profile, button));
    }
    row.append(button);
    return row;
  });
  accountList.replaceChildren(...rows);
}

function switchAccount(profile, button) {
  if (accountSwitchTimer) return;
  const marker = button.querySelector('.check');
  marker.className = 'spinner';
  marker.hidden = false;
  accountList.setAttribute('aria-busy', 'true');
  accountSwitchTimer = setTimeout(() => {
    accountSwitchTimer = undefined;
    accountList.removeAttribute('aria-busy');
    if (app.dataset.view === 'accounts') activateProfile(profile, '已切换至');
    else {
      activeProfile = profile;
      renderAccount();
      message('已切换至' + profile.name);
    }
  }, 450);
}

function activateProfile(profile, feedback) {
  activeProfile = profile;
  renderAccount();
  navigate('account');
  app.querySelector('[data-nav="accounts"]').focus();
  message(feedback + profile.name);
}

/* =====================================================================
   PORTRAIT CENTERED SHEET (Home / Account / More)
   ===================================================================== */
function showSheet(name) {
  resetSheetDrag();
  const device = devices[selectedDevice];
  let title = sheetTitles[name];
  if (name !== 'device-unlock') resetPasswordField();
  const isSub = name === 'device-copy-ip' || (name === 'device-unlock' && app.dataset.view !== 'stream');
  sheetBack.hidden = !isSub;

  if (name === 'device-remove') {
    if (device.online) return;
    title = '要移除「' + device.name + '」吗？';
  }
  if (name === 'device-more') {
    title = device.name;
    sheet.querySelector('.device-remove-row').hidden = device.online;
    const count = [device.lan, device.tailscale, device.ipv6].filter(Boolean).length;
    sheet.querySelector('[data-ip-count]').textContent = count + ' 个';
    sheet.querySelector('[data-unlock-state]').textContent = device.hasUnlock ? '已保存' : '未设置';
    sheet.querySelectorAll('[data-power]').forEach(button => { button.disabled = !device.online; });
  }
  if (name === 'device-copy-ip') {
    for (const key of ['lan', 'tailscale', 'ipv6']) {
      const btn = sheet.querySelector('[data-copy="' + key + '"]');
      btn.hidden = !device[key];
      if (device[key]) btn.querySelector('[data-ip-val="' + key + '"]').textContent = device[key];
    }
  }
  if (name === 'device-unlock') {
    const inStream = app.dataset.view === 'stream';
    title = inStream ? (device.hasUnlock ? '更新解锁密码' : '设置解锁密码') : '自动解锁';
    sheet.querySelector('[data-device-auto-row]').hidden = inStream;
    sheet.querySelector('[data-device-auto]').checked = device.autoUnlock;
    sheet.querySelector('[data-clear-unlock]').hidden = !device.hasUnlock;
    passwordInput.placeholder = device.hasUnlock ? (inStream ? '输入新密码' : '留空保留原密码') : '输入锁屏密码或 PIN';
    resetPasswordField();
    updatePasswordSave();
  }
  if (name === 'device-power') {
    title = '要' + powerAction + '「' + device.name + '」吗？';
    sheet.querySelector('[data-power-note]').textContent = powerAction === '锁屏'
      ? '远端设备将进入锁屏状态。'
      : powerAction === '关机'
      ? '关机将断开当前连接。重新开机后才能再次连接，请先保存远端工作。'
      : '重启将断开当前连接，请先保存远端工作。';
    sheet.querySelector('[data-power-confirm]').textContent = '确认' + powerAction;
  }
  sheet.querySelector('h2').textContent = title;
  sheetPanels.forEach(panel => { panel.hidden = panel.dataset.sheetPanel !== name; });
  sheetBody.scrollTop = 0;
  if (!sheet.open) {
    syncSheetFrame();
    sheet.showModal();
  }
  if (name === 'device-unlock') {
    if (app.dataset.view === 'stream') passwordInput.focus();
    else {
      const heading = sheet.querySelector('h2');
      heading.tabIndex = -1;
      heading.focus({preventScroll:true});
    }
  }
  if (name === 'device-power' || name === 'device-remove')
    sheet.querySelector('[data-sheet-panel="' + name + '"] [data-cancel]').focus();
}

// A modal dialog lives in the browser top layer, outside the device's clipping box.
function syncSheetFrame() {
  const frame = app.getBoundingClientRect();
  Object.assign(sheet.style, {
    left: frame.left + app.clientLeft + 'px',
    top: frame.top + app.clientTop + 'px',
    width: app.clientWidth + 'px',
    height: app.clientHeight + 'px',
    borderRadius: getComputedStyle(app).borderRadius,
  });
}

function syncOpenSheet() {
  if (sheet.open) syncSheetFrame();
}
new ResizeObserver(syncOpenSheet).observe(app);
window.addEventListener('resize', syncOpenSheet);
window.addEventListener('scroll', syncOpenSheet, { passive: true });
sheet.addEventListener('click', event => {
  if (event.target === sheet) closeSheet();
});

function closeSheet() {
  resetSheetDrag();
  if (sheet.open) sheet.close();
}

function resetSheetDrag() {
  clearTimeout(sheetCloseTimer);
  sheetCloseTimer = undefined;
  sheetDrag = undefined;
  delete sheet.dataset.dragging;
  sheet.style.removeProperty('--sheet-offset');
}

function startSheetDrag(point, id) {
  if (sheetDrag || sheetCloseTimer) return false;
  sheetDrag = { id, x: point.clientX, y: point.clientY, start: performance.now(), distance: 0 };
  return true;
}

function moveSheetDrag(point, id) {
  if (sheetDrag?.id !== id) return false;
  const rotated = app.dataset.view === 'stream' && rotatedStream();
  const dx = rotated ? point.clientY - sheetDrag.y : point.clientX - sheetDrag.x;
  const dy = rotated ? sheetDrag.x - point.clientX : point.clientY - sheetDrag.y;
  if (!sheetDrag.distance) {
    if (Math.max(Math.abs(dy), Math.abs(dx)) < 8) return false;
    if (dy <= Math.abs(dx)) { resetSheetDrag(); return false; }
  }
  sheetDrag.distance = Math.max(0, dy);
  sheet.dataset.dragging = '';
  sheet.style.setProperty('--sheet-offset', sheetDrag.distance + 'px');
  return true;
}

function finishSheetDrag(id, cancelled = false) {
  if (sheetDrag?.id !== id) return;
  const { distance, start } = sheetDrag;
  sheetDrag = undefined;
  delete sheet.dataset.dragging;
  const fastSwipe = distance >= 36 && distance / Math.max(1, performance.now() - start) >= 0.55;
  if (cancelled || (distance < 84 && !fastSwipe)) {
    sheet.style.removeProperty('--sheet-offset');
    return;
  }
  if (window.matchMedia('(prefers-reduced-motion: reduce)').matches) { closeSheet(); return; }
  const bounds = sheetCard.getBoundingClientRect();
  const frame = sheet.getBoundingClientRect();
  const remaining = app.dataset.view === 'stream' && rotatedStream()
    ? bounds.right - frame.left : frame.bottom - bounds.top;
  sheet.style.setProperty('--sheet-offset', (distance + remaining + 2) + 'px');
  sheetCloseTimer = setTimeout(closeSheet, 180);
}

sheet.addEventListener('close', () => { if (!sheet.open) resetSheetDrag(); });
sheetHeader.addEventListener('pointerdown', event => {
  if (!event.isPrimary || event.button !== 0 || event.target.closest('button')) return;
  if (startSheetDrag(event, event.pointerId)) sheetHeader.setPointerCapture(event.pointerId);
});
sheetHeader.addEventListener('pointermove', event => moveSheetDrag(event, event.pointerId));
sheetHeader.addEventListener('pointerup', event => finishSheetDrag(event.pointerId));
sheetHeader.addEventListener('lostpointercapture', event => finishSheetDrag(event.pointerId, true));
sheetBody.addEventListener('touchstart', event => {
  if (event.touches.length !== 1 || sheetBody.scrollTop > 0 || event.target.closest('textarea, input')) return;
  startSheetDrag(event.changedTouches[0], event.changedTouches[0].identifier);
}, { passive: true });
sheetBody.addEventListener('touchmove', event => {
  const [touch] = event.changedTouches;
  if (event.touches.length !== 1) { finishSheetDrag(touch.identifier, true); return; }
  if (event.cancelable && moveSheetDrag(touch, touch.identifier)) event.preventDefault();
}, { passive: false });
sheetBody.addEventListener('touchend', event => finishSheetDrag(event.changedTouches[0].identifier));
sheetBody.addEventListener('touchcancel', event => finishSheetDrag(event.changedTouches[0].identifier, true));

/* =====================================================================
   FLOATING ORB (44px touch target, 20px stowed handle)
   ===================================================================== */
function rotatedStream() {
  return getComputedStyle(stream).getPropertyValue('--rotated').trim() === '1';
}

// Map touch points to landscape coordinates even when the preview is rotated in CSS.
function streamPoint(event, element = stream) {
  const bounds = element.getBoundingClientRect();
  return rotatedStream()
    ? { x: event.clientY - bounds.top, y: bounds.right - event.clientX }
    : { x: event.clientX - bounds.left, y: event.clientY - bounds.top };
}

function placeOrb(x, y) {
  orb.style.left = x + 'px';
  orb.style.top = y + 'px';
}

function parkOrb() {
  const width = stream.clientWidth;
  const height = stream.clientHeight;
  if (!width || !height || orbDrag) return;
  const side = dockSide || 'right';
  const keyboardHeight = kbdDock.hidden ? 0 : kbdDock.offsetHeight + 12;
  const game = stream.hasAttribute('data-game-controls');
  // Keep both upper shoulder keys and the lower control clusters accessible.
  const minY = game ? 90 : 12;
  const maxY = Math.max(minY, height - orbSize - Math.max(game ? 158 : 12, keyboardHeight));
  const y = Math.max(minY, Math.min(maxY, dockPosition ?? minY));
  const x = Math.max(12, Math.min(width - orbSize - 12, dockPosition ?? width / 2));
  orb.style.removeProperty('right');
  if (side === 'bottom' && !game && !keyboardHeight) {
    orb.style.removeProperty('top');
    orb.style.left = x + 'px';
    orb.dataset.dock = 'bottom';
  } else {
    orb.style.removeProperty('left');
    orb.style.top = y + 'px';
    orb.dataset.dock = side === 'left' ? 'left' : 'right';
  }
}

function resetOrbPosition() {
  clearTimeout(orbStowTimer);
  dockSide = null;
  dockPosition = null;
  orbDrag = undefined;
  for (const name of ['dock', 'peek', 'dragging']) delete orb.dataset[name];
  orb.style.removeProperty('left');
  orb.style.removeProperty('right');
  orb.style.top = stream.hasAttribute('data-game-controls') ? '90px' : '12px';
  scheduleOrbAutoDock();
}

function scheduleOrbAutoDock() {
  clearTimeout(orbStowTimer);
  orbStowTimer = setTimeout(() => {
    if (!drawerBackdrop.hidden || orbDrag || app.dataset.view !== 'stream') return;
    parkOrb();
    delete orb.dataset.peek;
  }, 2200);
}

orb.addEventListener('pointerdown', event => {
  if (!event.isPrimary || event.button !== 0) return;
  clearTimeout(orbStowTimer);
  for (const animation of orb.getAnimations()) animation.cancel();
  draggedOrb = false;
  const point = streamPoint(event);
  orbDrag = { id: event.pointerId, ...point, left: orb.offsetLeft, top: orb.offsetTop };
  orb.setPointerCapture(event.pointerId);
});

orb.addEventListener('pointermove', event => {
  if (orbDrag?.id !== event.pointerId) return;
  const point = streamPoint(event);
  const dx = point.x - orbDrag.x;
  const dy = point.y - orbDrag.y;
  if (!draggedOrb && Math.hypot(dx, dy) < 6) return;
  draggedOrb = true;
  delete orb.dataset.dock;
  orb.dataset.dragging = '';
  placeOrb(
    Math.max(0, Math.min(stream.clientWidth - orbSize, orbDrag.left + dx)),
    Math.max(0, Math.min(stream.clientHeight - orbSize, orbDrag.top + dy))
  );
});

function endOrbDrag(event) {
  if (orbDrag?.id !== event.pointerId) return;
  orbDrag = undefined;
  delete orb.dataset.dragging;
  if (!draggedOrb) {
    scheduleOrbAutoDock();
    return;
  }
  const x = orb.offsetLeft;
  const y = orb.offsetTop;
  const right = stream.clientWidth - x - orbSize;
  const bottom = stream.clientHeight - y - orbSize;
  const canDockBelow = !stream.hasAttribute('data-game-controls') && kbdDock.hidden;
  if (canDockBelow && bottom < Math.min(x, right)) {
    dockSide = 'bottom';
    dockPosition = x;
  } else {
    dockSide = x < right ? 'left' : 'right';
    dockPosition = y;
  }
  orb.dataset.peek = '';
  parkOrb();
  const target = { x: orb.offsetLeft, y: orb.offsetTop };
  if (!matchMedia('(prefers-reduced-motion: reduce)').matches) {
    orb.animate([{ transform: 'translate(' + (x - target.x) + 'px,' + (y - target.y) + 'px)' },
      { transform: 'translate(0,0)' }], { duration: 180, easing: 'ease-out' });
  }
  scheduleOrbAutoDock();
}
orb.addEventListener('pointerup', endOrbDrag);
orb.addEventListener('lostpointercapture', endOrbDrag);
orb.addEventListener('click', event => {
  if (draggedOrb && event.detail > 0) return;
  openDrawer('menu');
});

new ResizeObserver(() => {
  if (app.dataset.view === 'stream' && !orbDrag && orb.dataset.dock) parkOrb();
}).observe(stream);

/* =====================================================================
   COMPACT RIGHT-SLIDE DRAWER (All Stream Controls Live Here Directly)
   ===================================================================== */
function openDrawer(page = 'menu', immediate = false) {
  if (!kbdDock.hidden) toggleKeyboardDock(false);
  clearTimeout(orbStowTimer);
  clearTimeout(drawerCloseTimer);
  drawerPage = page === 'main' ? 'menu' : page;
  for (const element of stream.children) {
    if (element !== drawerBackdrop) element.inert = true;
  }
  drawerBackdrop.hidden = false;
  drawer.style.removeProperty('--drawer-drag');
  delete drawer.dataset.dragging;
  orb.setAttribute('aria-expanded', 'true');
  orb.dataset.peek = '';
  syncDrawerPage();
  drawer.focus({ preventScroll: true });
  if (immediate) {
    drawerBackdrop.classList.add('is-open');
  } else {
    requestAnimationFrame(() => drawerBackdrop.classList.add('is-open'));
  }
}

function closeDrawer(immediate = false) {
  clearTimeout(drawerCloseTimer);
  drawerBackdrop.classList.remove('is-open');
  drawer.style.removeProperty('--drawer-drag');
  delete drawer.dataset.dragging;
  orb.setAttribute('aria-expanded', 'false');
  for (const element of stream.children) element.inert = false;
  if (drawer.contains(document.activeElement)) orb.focus({ preventScroll: true });
  delete orb.dataset.peek;
  if (immediate) {
    drawerBackdrop.hidden = true;
  } else {
    drawerCloseTimer = setTimeout(() => { drawerBackdrop.hidden = true; }, 220);
  }
  if (app.dataset.view === 'stream') scheduleOrbAutoDock();
}

/* Swipe right on drawer to dismiss (mirrors native drawer gesture) */
drawer.addEventListener('pointerdown', event => {
  if (!event.isPrimary || event.button !== 0 || event.target.closest('input[type="range"], .ss-strip, .ss-preview-frame.is-custom')) return;
  drawerDrag = { id: event.pointerId, ...streamPoint(event), start: performance.now(), dx: 0, locked: false };
});
drawer.addEventListener('pointermove', event => {
  if (drawerDrag?.id !== event.pointerId) return;
  const point = streamPoint(event);
  const dx = point.x - drawerDrag.x;
  const dy = point.y - drawerDrag.y;
  if (!drawerDrag.locked) {
    if (Math.max(Math.abs(dx), Math.abs(dy)) < 10) return;
    if (dx <= Math.abs(dy)) { drawerDrag = undefined; return; }
    drawerDrag.locked = true;
    try { drawer.setPointerCapture(event.pointerId); } catch {}
  }
  drawerDrag.dx = Math.max(0, dx);
  drawer.dataset.dragging = '';
  drawer.style.setProperty('--drawer-drag', drawerDrag.dx + 'px');
});
function finishDrawerDrag(event) {
  if (drawerDrag?.id !== event.pointerId) return;
  const { dx, start, locked } = drawerDrag;
  drawerDrag = undefined;
  delete drawer.dataset.dragging;
  if (!locked) return;
  const fast = dx >= 32 && dx / Math.max(1, performance.now() - start) >= 0.45;
  if (dx >= 76 || fast) closeDrawer();
  else drawer.style.removeProperty('--drawer-drag');
}
drawer.addEventListener('pointerup', finishDrawerDrag);
drawer.addEventListener('pointercancel', () => {
  drawerDrag = undefined;
  delete drawer.dataset.dragging;
  drawer.style.removeProperty('--drawer-drag');
});

/* Interactive Remote Cursor (Trackpad relative drag vs Direct Touch absolute tap) */
function positionCursor() {
  remoteCursor.style.left = (cursorPos.x * 100) + '%';
  remoteCursor.style.top = (cursorPos.y * 100) + '%';
}
function spawnRipple(px, py) {
  const r = document.createElement('span');
  r.className = 'touch-ripple';
  r.style.left = px + 'px';
  r.style.top = py + 'px';
  streamStage.append(r);
  setTimeout(() => r.remove(), 360);
}
let stageTouch;
streamStage.addEventListener('pointerdown', event => {
  if (streamInput === '原生触控') {
    const point = streamPoint(event, streamStage);
    spawnRipple(point.x, point.y);
    return;
  }
  if (!event.isPrimary || event.button !== 0) return;
  streamStage.setPointerCapture(event.pointerId);
  const point = streamPoint(event, streamStage);
  stageTouch = { id: event.pointerId, ...point, startX: point.x, startY: point.y, moved: false };
  if (streamInput === '直接触控') {
    updateDirectCursor(point);
    spawnRipple(point.x, point.y);
  }
});

function updateDirectCursor(point) {
  cursorPos.x = Math.max(0, Math.min(1, point.x / streamStage.clientWidth));
  cursorPos.y = Math.max(0, Math.min(1, point.y / streamStage.clientHeight));
  positionCursor();
}

streamStage.addEventListener('pointermove', event => {
  if (stageTouch?.id !== event.pointerId) return;
  const point = streamPoint(event, streamStage);
  const dx = point.x - stageTouch.x;
  const dy = point.y - stageTouch.y;
  stageTouch.x = point.x;
  stageTouch.y = point.y;
  if (Math.hypot(point.x - stageTouch.startX, point.y - stageTouch.startY) > 4) stageTouch.moved = true;
  if (streamInput === '触控板') {
    cursorPos.x = Math.max(0, Math.min(1, cursorPos.x + dx * 1.25 / streamStage.clientWidth));
    cursorPos.y = Math.max(0, Math.min(1, cursorPos.y + dy * 1.25 / streamStage.clientHeight));
    positionCursor();
  } else if (streamInput === '直接触控') updateDirectCursor(point);
});

function endStageTouch(event) {
  if (stageTouch?.id !== event.pointerId) return;
  if (!stageTouch.moved && streamInput === '触控板') {
    spawnRipple(cursorPos.x * streamStage.clientWidth, cursorPos.y * streamStage.clientHeight);
  }
  stageTouch = undefined;
}
streamStage.addEventListener('pointerup', endStageTouch);
streamStage.addEventListener('lostpointercapture', endStageTouch);

/* Interactive Analog / WASD Stick Physics */
app.querySelectorAll('.stick-ring').forEach(ring => {
  const knob = ring.querySelector('.stick-knob');
  const maxR = 34;
  let stickId = null;
  function updateStick(clientX, clientY) {
    const point = streamPoint({clientX, clientY}, ring);
    let dx = point.x - ring.clientWidth / 2;
    let dy = point.y - ring.clientHeight / 2;
    const dist = Math.hypot(dx, dy);
    if (dist > maxR) { dx = dx * maxR / dist; dy = dy * maxR / dist; }
    knob.style.transform = `translate(${dx}px, ${dy}px)`;
    ring.querySelector('.dir-n')?.classList.toggle('lit', dy < -12);
    ring.querySelector('.dir-s')?.classList.toggle('lit', dy > 12);
    ring.querySelector('.dir-w')?.classList.toggle('lit', dx < -12);
    ring.querySelector('.dir-e')?.classList.toggle('lit', dx > 12);
  }
  ring.addEventListener('pointerdown', e => {
    stickId = e.pointerId; ring.setPointerCapture(e.pointerId);
    ring.classList.add('is-active'); updateStick(e.clientX, e.clientY);
  });
  ring.addEventListener('pointermove', e => { if (stickId === e.pointerId) updateStick(e.clientX, e.clientY); });
  function resetStick(e) {
    if (stickId !== e.pointerId) return;
    stickId = null; ring.classList.remove('is-active');
    knob.style.transform = '';
    ring.querySelectorAll('span').forEach(s => s.classList.remove('lit'));
  }
  ring.addEventListener('pointerup', resetStick);
  ring.addEventListener('lostpointercapture', resetStick);
});

const drawerPageTitles = {
  video: '画面', input: '输入', audio: '声音', safety: '安全', stats: '性能统计',
  screensaver: '设置隐私屏保'
};

function updateMenuSummaries() {
  const sVideo = app.querySelector('[data-summary-video]');
  const sInput = app.querySelector('[data-summary-input]');
  const sAudio = app.querySelector('[data-summary-audio]');
  const sSafety = app.querySelector('[data-summary-safety]');
  if (sVideo) sVideo.textContent = streamRes + ' · ' + streamFps + ' FPS';
  if (sInput) sInput.textContent = virtualControls === '关闭' ? streamInput : streamInput + ' · ' + virtualControls;
  const audible = audioSync.checked;
  const playback = remoteMute.checked ? '远端静音' : '同步播放';
  const silent = remoteMute.checked ? '全部静音' : '仅远端播放';
  sAudio.textContent = audible ? playback : silent;
  if (sSafety) {
    const auto = app.querySelector('[data-auto-unlock]')?.checked;
    const lock = app.querySelector('[data-lock-on-end]')?.checked;
    sSafety.textContent = streamPrivacy !== '关闭' ? streamPrivacy : auto ? '自动解锁已开' : lock ? '结束时锁屏' : '';
  }
}

function syncDrawerPage() {
  clearTimeout(toastTimer);
  toast.hidden = true;
  const isMenu = drawerPage === 'menu';
  drawer.dataset.wide = String(drawerPage === 'screensaver');
  drawerHeader.hidden = isMenu;
  if (drawerPage === 'stats') updatePerfText();
  if (!isMenu) drawerTitle.textContent = drawerPageTitles[drawerPage] || '';
  drawer.setAttribute('aria-label', isMenu ? '远控菜单' : drawerTitle.textContent);
  drawerPages.forEach(p => { p.hidden = p.dataset.drawerPage !== drawerPage; });
  updateMenuSummaries();
  if (drawerPage === 'screensaver') {
    if (savedWallpaper.custom) Object.assign(savedWallpaper, savedCrop);
    setPictureManagement(false);
    selectWallpaper(savedWallpaper);
  }
  drawer.querySelector('[data-drawer-page]:not([hidden])')?.scrollTo(0, 0);
}

if (previewHost.get('displays') === 'demo') {
  streamDisplays[0].name = 'Q24T09';
  streamDisplays[1].name = 'Dell UltraSharp 32 4K Thunderbolt Hub Monitor';
  streamDisplays.push({ id: 'v1', name: 'Aurora Virtual Display 1', virtual: true, photo: 'assets/wallpapers/default/vernazza-harbour.webp' });
  virtualSeq = 1;
}
const displayNameObserver = new ResizeObserver(entries => {
  for (const {target} of entries) {
    target.toggleAttribute('data-fade', target.scrollWidth > target.clientWidth);
  }
});

function renderDisplayChips() {
  displayNameObserver.disconnect();
  const addBtn = app.querySelector('[data-add-virtual]');
  const locked = streamPrivacy === '关闭显示器';
  addBtn.disabled = locked || streamDisplays.filter(d => d.virtual).length >= 2;
  const list = locked
    ? [{ id: 'privacy-v', name: 'Aurora Virtual Display', virtual: true, photo: 'assets/wallpapers/default/kirkjufell-aurora.webp' }]
    : streamDisplays;
  displayChips.replaceChildren(...list.map(d => {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'chip';
    const isActive = locked || d.id === activeDisplayId;
    btn.setAttribute('aria-pressed', String(isActive));
    const icon = document.createElement('i');
    icon.className = 'icon monitor';
    icon.setAttribute('aria-hidden', 'true');
    const label = document.createElement('span');
    label.className = 'display-name';
    label.textContent = d.name;
    btn.title = d.name;
    btn.append(icon, label);
    displayNameObserver.observe(label);
    const choice = document.createElement('div');
    choice.className = 'display-choice';
    choice.append(btn);
    if (d.virtual && !locked) {
      const del = document.createElement('button');
      del.type = 'button';
      del.setAttribute('aria-label', '关闭' + d.name);
      del.className = 'chip-del';
      del.innerHTML = '<i class="icon close" aria-hidden="true"></i>';
      del.addEventListener('click', event => {
        event.stopPropagation();
        streamDisplays = streamDisplays.filter(item => item.id !== d.id);
        if (isActive) {
          activeDisplayId = streamDisplays[0].id;
          image.src = streamDisplays[0].photo;
        }
        renderDisplayChips();
        message('已关闭' + d.name);
      });
      choice.append(del);
    }
    btn.addEventListener('click', () => {
      if (locked || d.id === activeDisplayId) return;
      activeDisplayId = d.id;
      image.src = d.photo;
      renderDisplayChips();
      message('已切换至' + d.name);
    });
    return choice;
  }));
}

// Illustrative RTT in milliseconds. Native clients read the actual receive window.
const latencyHistory = [5,4,6,5,4,7,6,6,7,6,9,8,6,9,12,7,10,9,13,10,23,14,9,10,7,9,7,12,9,7,8];
const trend = latencyHistory.map((ms, index) => (index ? 'L' : 'M') + (index * 10.13) + ' ' + (44 - ms * 1.5)).join(' ');
drawer.querySelector('[data-trend-line]').setAttribute('d', trend);
drawer.querySelector('[data-trend-fill]').setAttribute('d', trend + 'V58H0Z');

function updatePerfText() {
  const slider = drawer.querySelector('[data-bitrate-slider]');
  slider.style.setProperty('--fill', (streamBitrate - slider.min) / (slider.max - slider.min) * 100 + '%');
  const sizes = { '跟随主机':'2560 × 1440', '720p':'1280 × 720', '1080p':'1920 × 1080', '2K':'2560 × 1440' };
  drawer.querySelector('[data-stat-size]').textContent = sizes[streamRes];
  drawer.querySelector('[data-stat-fps]').textContent = (streamFps * .999).toFixed(1);
  drawer.querySelector('[data-stat-rate]').textContent = (streamBitrate * .768).toFixed(2);
}

function setStreamInputMode(mode) {
  if (mode === '原生触控' && !nativeTouch) mode = '直接触控';
  if (!['触控板', '直接触控', '原生触控'].includes(mode)) return;
  streamInput = mode;
  stream.toggleAttribute('data-native-touch', mode === '原生触控');
  app.querySelectorAll('[data-stream-input]').forEach(b => b.setAttribute('aria-pressed', String(b.dataset.streamInput === mode)));
  updateMenuSummaries();
}

function setVirtualControls(mode) {
  if (!['关闭', '游戏键位', '虚拟手柄'].includes(mode)) return;
  virtualControls = mode;
  stream.toggleAttribute('data-game-controls', mode !== '关闭');
  app.querySelectorAll('[data-stream-controls]').forEach(b => b.setAttribute('aria-pressed', String(b.dataset.streamControls === mode)));
  app.querySelector('[data-overlay="gaming"]').hidden = mode !== '游戏键位';
  app.querySelector('[data-overlay="gamepad"]').hidden = mode !== '虚拟手柄';
  if (app.dataset.view === 'stream') {
    if (orb.dataset.dock) parkOrb();
    else resetOrbPosition();
  }
  updateMenuSummaries();
}

function toggleKeyboardDock(force, tab = 'ime') {
  const next = force ?? kbdDock.hidden;
  if (next) closeDrawer(true);
  kbdDock.hidden = !next;
  if (next) {
    remoteKeys.select(tab);
    if (document.activeElement === orb && orb.matches(':focus-visible')) kbdDock.querySelector('[aria-selected="true"]').focus({ preventScroll: true });
  } else {
    remoteKeys.release();
    if (kbdDock.contains(document.activeElement)) orb.focus({ preventScroll: true });
    if (orb.dataset.dock) parkOrb();
  }
}

/* =====================================================================
   PRIVACY SCREENSAVER
   ============================================================ */
const strip = app.querySelector('.ss-strip');
const frame = app.querySelector('[data-screensaver-stage]');
const preview = frame.querySelector('img');
const zoom = app.querySelector('[data-zoom]');
const managePictures = app.querySelector('[data-manage-pictures]');
function setPictureManagement(active) {
  strip.toggleAttribute('data-managing', active);
  managePictures.textContent = active ? '完成' : '管理';
}
managePictures.onclick = () => setPictureManagement(!strip.hasAttribute('data-managing'));
const saveStyle = app.querySelector('[data-save]');
const saveFeedback = privacyButtonFeedback(saveStyle);
const pictures = [];
const initialCrop = { scale: 1, x: 0, y: 0 };
let savedCrop = { ...initialCrop };
let cropDrag;

function renderCrop() {
  saveFeedback.clear();
  const { scale, x, y } = draftWallpaper;
  // Store offsets in frame units so resizing preserves the composition.
  const ratio = draftWallpaper.aspect / (16 / 9);
  const w = Math.max(1, ratio) * scale;
  const h = Math.max(1, 1 / ratio) * scale;
  const limit = (value, size) => Math.min((size - 1) / 2, Math.max((1 - size) / 2, value));
  draftWallpaper.x = limit(x, w);
  draftWallpaper.y = limit(y, h);
  preview.style.width = w * 100 + '%';
  preview.style.height = h * 100 + '%';
  preview.style.left = (0.5 + draftWallpaper.x) * 100 + '%';
  preview.style.top = (0.5 + draftWallpaper.y) * 100 + '%';
  preview.style.transform = 'translate(-50%, -50%)';
  zoom.value = Math.round(scale * 100);
  zoom.style.setProperty('--fill', (zoom.value - 100) / 2 + '%');
  saveStyle.disabled = draftWallpaper === savedWallpaper &&
    Object.keys(initialCrop).every(key => draftWallpaper[key] === savedCrop[key]);
}

function selectWallpaper(choice) {
  saveFeedback.clear();
  cropDrag = null;
  draftWallpaper = choice;
  preview.src = choice.url;
  frame.classList.toggle('is-custom', !!choice.custom);
  app.querySelector('.ss-crop').hidden = !choice.custom;
  managePictures.hidden = pictures.length === 0;
  if (!pictures.length) setPictureManagement(false);
  [...presetGrid.children].forEach((button, index) => {
    button.setAttribute('aria-pressed', String(wallpapers[index] === choice));
  });
  for (const picture of pictures) picture.button.setAttribute('aria-pressed', String(picture === choice));
  saveStyle.disabled = choice === savedWallpaper;
  if (choice.custom) {
    renderCrop();
    const left = choice.tile.offsetLeft - strip.offsetLeft;
    if (left < strip.scrollLeft) strip.scrollLeft = left;
    else if (left + choice.button.offsetWidth > strip.scrollLeft + strip.clientWidth)
      strip.scrollLeft = left + choice.button.offsetWidth - strip.clientWidth;
  } else preview.removeAttribute('style');
}

const presetGrid = app.querySelector('[data-presets]');
for (const wallpaper of wallpapers) {
  const option = document.createElement('button');
  option.type = 'button';
  const picture = document.createElement('img');
  picture.src = wallpaper.url;
  picture.alt = '';
  option.append(picture, wallpaper.title);
  option.addEventListener('click', () => selectWallpaper(wallpaper));
  presetGrid.append(option);
}

// Keep a position cue even when the phone hides native scrollbars.
function updatePresetScroll() {
  const {clientHeight, scrollHeight, scrollTop} = presetGrid;
  const range = scrollHeight - clientHeight;
  const height = range > 0 ? Math.max(20, clientHeight * clientHeight / scrollHeight) : 0;
  const progress = range > 0 ? Math.max(0, Math.min(1, scrollTop / range)) : 0;
  const style = presetGrid.parentElement.style;
  style.setProperty('--thumb-height', height + 'px');
  style.setProperty('--thumb-offset', (height - clientHeight) * (1 - progress) + 'px');
}
presetGrid.addEventListener('scroll', updatePresetScroll, {passive:true});
const presetResize = new ResizeObserver(updatePresetScroll);
presetResize.observe(presetGrid);
presetResize.observe(presetGrid.firstElementChild);

/* =====================================================================
   WIRE UP EVENTS
   ===================================================================== */
document.querySelectorAll('button[data-form]').forEach(btn => btn.addEventListener('click', () => {
  app.dataset.form = btn.dataset.form;
  document.querySelectorAll('button[data-form]').forEach(b => b.setAttribute('aria-pressed', String(b === btn)));
  if (app.dataset.view === 'stream') resetOrbPosition();
}));

app.querySelectorAll('[data-nav]').forEach(button => button.addEventListener('click', () => navigate(button.dataset.nav)));
app.querySelector('[data-accounts-back]').addEventListener('click', () => { navigate('account'); app.querySelector('[data-nav="accounts"]').focus(); });
app.querySelectorAll('[data-back-to-more]').forEach(button => button.addEventListener('click', () => {
  navigate('more');
  app.querySelector('[data-view-panel="more"] [data-nav="' + button.dataset.backToMore + '"]').focus();
}));
app.querySelectorAll('[data-open]').forEach(button => button.addEventListener('click', () => {
  if (button.dataset.device) selectedDevice = button.dataset.device;
  showSheet(button.dataset.open);
}));
sheetBack.addEventListener('click', () => showSheet('device-more'));

app.querySelectorAll('[data-connect]').forEach(button => button.addEventListener('click', () => {
  if (!signedIn || activeProfile !== profiles[0]) return;
  connectPreview();
}));
app.querySelectorAll('[data-device-action]:enabled').forEach(button => button.addEventListener('click', () => {
  message(button.dataset.deviceAction + ' · 原型演示');
}));
app.querySelectorAll('[data-login]').forEach(button => button.addEventListener('click', () => {
  signedIn = true; renderAccount(); navigate('devices'); message('已登录 Tailscale');
}));
app.querySelector('[data-logout]').addEventListener('click', () => {
  signedIn = false; clearTimeout(accountSwitchTimer); accountSwitchTimer = undefined;
  accountList.removeAttribute('aria-busy'); closeSheet(); renderAccount(); navigate('devices'); message('已退出登录');
});
sheet.querySelector('.close-sheet').addEventListener('click', closeSheet);
sheet.querySelectorAll('[data-cancel]').forEach(button => button.addEventListener('click', closeSheet));
sheet.querySelector('[data-add-account]').addEventListener('click', () => {
  clearTimeout(accountSwitchTimer); accountSwitchTimer = undefined; accountList.removeAttribute('aria-busy');
  const number = profiles.length + 1;
  const profile = { name: number === 3 ? '陈宁' : '演示账户 ' + number, login: 'demo' + number + '@example.com', network: 'tailnet-demo-' + number, address: '100.100.1.' + number };
  profiles.push(profile); activateProfile(profile, '已添加');
});

app.querySelector('[data-account-refresh]').addEventListener('click', event => refreshStatus(event.currentTarget, 'Tailscale 状态已刷新'));
app.querySelector('[data-refresh]').addEventListener('click', event => refreshStatus(event.currentTarget, '设备列表已刷新'));
function refreshStatus(button, done) {
  button.disabled = true; button.querySelector('.icon').classList.add('is-refreshing');
  setTimeout(() => { button.disabled = false; button.querySelector('.icon').classList.remove('is-refreshing'); message(done); }, 450);
}

app.querySelector('[data-account-copy]').addEventListener('click', event => copyAddress(event.currentTarget.previousElementSibling.textContent));
sheet.querySelectorAll('[data-copy]').forEach(button => button.addEventListener('click', () => {
  const address = devices[selectedDevice][button.dataset.copy];
  closeSheet(); copyAddress(address);
}));
async function copyAddress(address) {
  try { await navigator.clipboard.writeText(address); message('已复制地址'); } catch { message(address); }
}

function renderLock() {
  const device = devices.study;
  autoUnlock.checked = device.autoUnlock;
  demoLock.checked = device.locked;
  stream.toggleAttribute('data-locked', device.locked);
  drawer.querySelector('[data-manage-password] strong').textContent = device.hasUnlock ? '更新解锁密码' : '设置解锁密码';
  unlockOnce.hidden = !device.locked || !device.hasUnlock || device.autoUnlock;
  updateMenuSummaries();
}

function updateLock(locked) {
  clearTimeout(unlockTimer);
  unlockOnce.disabled = false;
  unlockOnce.querySelector('span').textContent = '一键解锁';
  devices.study.locked = locked && !(devices.study.autoUnlock && devices.study.hasUnlock);
  renderLock();
}

function resetPasswordField() {
  passwordInput.value = '';
  passwordInput.type = 'password';
  showPassword.querySelector('img').src = 'assets/icons/lucide/eye.svg';
  showPassword.setAttribute('aria-label', '显示密码');
}

function updatePasswordSave() {
  const canKeep = app.dataset.view !== 'stream' && devices[selectedDevice].hasUnlock;
  savePassword.disabled = !passwordInput.value && !canKeep;
}

sheet.addEventListener('close', () => {
  resetPasswordField();
  enableOnSave = false;
});
passwordInput.addEventListener('input', updatePasswordSave);
showPassword.addEventListener('click', () => {
  const visible = passwordInput.type === 'password';
  passwordInput.type = visible ? 'text' : 'password';
  showPassword.querySelector('img').src = 'assets/icons/lucide/' + (visible ? 'eye-off' : 'eye') + '.svg';
  showPassword.setAttribute('aria-label', visible ? '隐藏密码' : '显示密码');
});
savePassword.addEventListener('click', () => {
  const device = devices[selectedDevice];
  device.hasUnlock = true;
  device.autoUnlock = app.dataset.view === 'stream'
    ? enableOnSave || device.autoUnlock : sheet.querySelector('[data-device-auto]').checked;
  if (selectedDevice === 'study') updateLock(device.locked);
  closeSheet();
  message('已保存解锁设置');
});
sheet.querySelector('[data-clear-unlock]').addEventListener('click', () => {
  const device = devices[selectedDevice];
  device.hasUnlock = false;
  device.autoUnlock = false;
  if (selectedDevice === 'study') updateLock(device.locked);
  closeSheet();
  message('已清除密码并关闭自动解锁');
});
sheet.querySelector('[data-remove-confirm]').addEventListener('click', () => {
  const opener = app.querySelector('[data-open="device-more"][data-device="' + selectedDevice + '"]');
  closeSheet();
  if (opener && !devices[selectedDevice].online) opener.closest('.device-card').hidden = true;
  app.querySelector('[data-refresh]').focus({preventScroll:true});
});
sheet.querySelectorAll('[data-power]').forEach(button => button.addEventListener('click', () => {
  powerAction = button.dataset.power; showSheet('device-power');
}));
sheet.querySelector('[data-power-confirm]').addEventListener('click', () => {
  if (powerAction === '锁屏') devices[selectedDevice].locked = true;
  closeSheet(); message('已发送「' + devices[selectedDevice].name + '」' + powerAction + '请求 · 原型演示');
});

app.querySelector('[data-check-update]').addEventListener('click', event => {
  const button = event.currentTarget; const label = button.querySelector('span'); const icon = button.querySelector('.icon');
  button.disabled = true; label.textContent = '正在检查…'; icon.classList.add('is-refreshing');
  setTimeout(() => { label.textContent = '检查更新'; icon.classList.remove('is-refreshing'); button.disabled = false; message('当前已是最新版本', 3000); }, 600);
});

sheet.querySelectorAll('[data-input]').forEach(button => button.addEventListener('click', () => {
  sheet.querySelectorAll('[data-input]').forEach(option => option.setAttribute('aria-pressed', String(option === button)));
  app.querySelector('[data-input-value]').textContent = button.dataset.input;
  setStreamInputMode(button.dataset.input);
  closeSheet();
}));

// Stream Drawer Events
document.addEventListener('keydown', event => {
  if (event.key !== 'Escape' || sheet.open || app.dataset.view !== 'stream') return;
  if (!drawerBackdrop.hidden) {
    if (drawerPage !== 'menu') goBackDrawer();
    else {
      closeDrawer();
      orb.focus({ preventScroll: true });
    }
  } else if (!kbdDock.hidden) toggleKeyboardDock(false);
});
drawerBackdrop.addEventListener('click', event => { if (event.target === drawerBackdrop) closeDrawer(); });
function goBackDrawer() {
  drawerPage = drawerPage === 'screensaver' ? 'safety' : 'menu';
  syncDrawerPage();
}
app.querySelectorAll('[data-drawer-back]').forEach(btn => btn.addEventListener('click', goBackDrawer));
app.querySelectorAll('[data-drawer-go]').forEach(btn => btn.addEventListener('click', () => { drawerPage = btn.dataset.drawerGo; syncDrawerPage(); }));
app.querySelector('[data-disconnect]').addEventListener('click', () => {
  toggleKeyboardDock(false);
  if (drawer.querySelector('[data-lock-on-end]').checked) devices.study.locked = true;
  navigate('devices');
  message('已断开远控');
});

app.querySelector('[data-add-virtual]').addEventListener('click', () => {
  virtualSeq++;
  const name = '虚拟显示器 ' + virtualSeq;
  streamDisplays.push({ id: 'v' + virtualSeq, name, virtual: true, photo: 'assets/wallpapers/default/vernazza-harbour.webp' });
  renderDisplayChips();
  message('已新增' + name);
});
app.querySelectorAll('[data-res]').forEach(btn => btn.addEventListener('click', () => {
  streamRes = btn.dataset.res;
  app.querySelectorAll('[data-res]').forEach(b => b.setAttribute('aria-pressed', String(b === btn)));
  updatePerfText(); updateMenuSummaries();
}));
app.querySelectorAll('[data-fps]').forEach(btn => btn.addEventListener('click', () => {
  streamFps = btn.dataset.fps;
  app.querySelectorAll('[data-fps]').forEach(b => b.setAttribute('aria-pressed', String(b === btn)));
  updatePerfText(); updateMenuSummaries();
}));
app.querySelector('[data-bitrate-slider]').addEventListener('input', event => {
  streamBitrate = Number(event.target.value);
  app.querySelector('[data-bitrate-value]').textContent = streamBitrate + ' Mbps';
  updatePerfText();
});
app.querySelectorAll('[data-stream-input]').forEach(btn => btn.addEventListener('click', () => {
  setStreamInputMode(btn.dataset.streamInput);
}));
app.querySelectorAll('[data-stream-controls]').forEach(btn => btn.addEventListener('click', () => {
  setVirtualControls(btn.dataset.streamControls);
}));
app.querySelectorAll('[data-toggle-keyboard]').forEach(btn => btn.addEventListener('click', () => toggleKeyboardDock()));
app.querySelector('[data-close-keyboard]').addEventListener('click', () => toggleKeyboardDock(false));
app.querySelector('[data-stream-clipboard]').addEventListener('change', event => {
  devices[selectedDevice].clipboardSync = event.target.checked;
});

remoteMute.addEventListener('change', event => {
  updateMenuSummaries();
  message(event.target.checked ? '已静音被控端' : '已恢复被控端声音');
});
function renderVolume() {
  const percent = captureVolume.value + '%';
  captureVolume.style.setProperty('--fill', percent);
  captureVolume.setAttribute('aria-valuetext', percent);
  volumeOutput.value = percent;
  updateMenuSummaries();
}

audioSync.addEventListener('change', renderVolume);
captureVolume.addEventListener('input', renderVolume);
autoUnlock.addEventListener('change', () => {
  if (autoUnlock.checked && !devices.study.hasUnlock) {
    autoUnlock.checked = false;
    enableOnSave = true;
    showSheet('device-unlock');
    return;
  }
  devices.study.autoUnlock = autoUnlock.checked;
  updateLock(devices.study.locked);
});
drawer.querySelector('[data-manage-password]').addEventListener('click', () => showSheet('device-unlock'));
demoLock.addEventListener('change', () => updateLock(demoLock.checked));
app.querySelector('[data-lock-on-end]').addEventListener('change', updateMenuSummaries);
app.querySelectorAll('[data-privacy]').forEach(btn => btn.addEventListener('click', () => {
  streamPrivacy = btn.dataset.privacy;
  app.querySelectorAll('[data-privacy]').forEach(b => b.setAttribute('aria-pressed', String(b === btn)));
  renderDisplayChips(); updateMenuSummaries();
  message(streamPrivacy === '关闭' ? '已关闭隐私保护' : '已开启' + streamPrivacy);
}));
unlockOnce.addEventListener('click', () => {
  if (unlockOnce.hidden || unlockOnce.disabled) return;
  unlockOnce.disabled = true;
  unlockOnce.querySelector('span').textContent = '正在解锁…';
  unlockTimer = setTimeout(() => updateLock(false), 650);
});

// Screensaver editor events
const upload = app.querySelector('[data-picture-file]');
app.querySelector('[data-import]').addEventListener('click', () => upload.click());
upload.addEventListener('change', async () => {
  const files = [...upload.files];
  upload.value = '';
  const batch = [];
  for (const file of files) {
    const image = new Image();
    image.src = URL.createObjectURL(file);
    try { await image.decode(); }
    catch {
      URL.revokeObjectURL(image.src);
      message('无法预览这张图片');
      continue;
    }
    const button = document.createElement('button');
    button.type = 'button';
    image.alt = file.name;
    image.draggable = false;
    button.append(image);
    const tile = document.createElement('div');
    tile.className = 'ss-picture';
    const remove = document.createElement('button');
    remove.type = 'button';
    remove.className = 'ss-remove';
    remove.setAttribute('aria-label', '移除 ' + file.name);
    const cross = new Image();
    cross.src = 'assets/icons/lucide/x.svg';
    cross.alt = '';
    remove.append(cross);
    tile.append(button, remove);
    const picture = { tile, button, custom: true, title: file.name, url: image.src,
      aspect: image.naturalWidth / image.naturalHeight, ...initialCrop };
    button.addEventListener('click', () => selectWallpaper(picture));
    remove.onclick = () => removePicture(picture);
    batch.push(picture);
  }
  if (!batch.length) return;
  pictures.unshift(...batch);
  setPictureManagement(false);
  upload.after(...batch.map(picture => picture.tile));
  strip.scrollLeft = 0;
  selectWallpaper(batch[0]);
});

function removePicture(item) {
  const index = pictures.indexOf(item);
  if (index < 0) return;
  pictures.splice(index, 1);
  item.tile.remove();
  if (item !== savedWallpaper) URL.revokeObjectURL(item.url);
  if (item === draftWallpaper)
    selectWallpaper(pictures[index] || pictures.at(-1) || (item === savedWallpaper ? wallpapers[0] : savedWallpaper));
  if (!pictures.length) {
    managePictures.hidden = true;
    setPictureManagement(false);
  }
}

zoom.addEventListener('input', () => {
  draftWallpaper.scale = zoom.value / 100;
  renderCrop();
});
app.querySelector('[data-reset-crop]').addEventListener('click', () => {
  Object.assign(draftWallpaper, initialCrop);
  renderCrop();
});
frame.addEventListener('pointerdown', event => {
  if (!draftWallpaper.custom || !event.isPrimary || event.button !== 0) return;
  frame.setPointerCapture(event.pointerId);
  cropDrag = { id: event.pointerId, start: streamPoint(event, frame), x: draftWallpaper.x, y: draftWallpaper.y };
});
frame.addEventListener('pointermove', event => {
  if (cropDrag?.id !== event.pointerId) return;
  const point = streamPoint(event, frame);
  draftWallpaper.x = cropDrag.x + (point.x - cropDrag.start.x) / frame.clientWidth;
  draftWallpaper.y = cropDrag.y + (point.y - cropDrag.start.y) / frame.clientHeight;
  renderCrop();
});
frame.addEventListener('lostpointercapture', () => { cropDrag = null; });

saveStyle.addEventListener('click', () => {
  setPictureManagement(false);
  if (savedWallpaper.custom && !pictures.includes(savedWallpaper) && draftWallpaper !== savedWallpaper)
    URL.revokeObjectURL(savedWallpaper.url);
  savedWallpaper = draftWallpaper;
  const { scale, x, y } = savedWallpaper;
  savedCrop = { scale, x, y };
  app.querySelector('[data-screensaver-summary]').textContent = savedWallpaper.title;
  saveStyle.disabled = true;
  saveFeedback.show(true);
});

// Initialize
renderVolume();
selectWallpaper(savedWallpaper);
renderDisplayChips();
updatePerfText();
renderAccount();

// Preview specific scenarios, e.g. #view=stream&drawer=video or #view=stream&locked=1.
function applyHash() {
  const hash = location.hash.slice(1);
  if (!hash) return;
  const params = new URLSearchParams(hash);
  applyHostKeyboard(params);
  if (!nativeTouch && streamInput === '原生触控') setStreamInputMode('直接触控');
  if (params.get('form')) {
    app.dataset.form = params.get('form');
    document.querySelectorAll('button[data-form]').forEach(b => b.setAttribute('aria-pressed', String(b.dataset.form === app.dataset.form)));
  }
  const view = params.get('view');
  if (panels.some(panel => panel.dataset.viewPanel === view)) navigate(view);
  if (view === 'stream' && params.has('step')) connectPreview(params.get('step'));
  if (params.has('locked')) updateLock(params.get('locked') === '1');
  if (params.get('orb') === 'stowed') {
    clearTimeout(orbStowTimer);
    orb.dataset.dock = 'right';
    delete orb.dataset.peek;
    parkOrb();
  }
  if (params.get('drawer')) {
    const requested = params.get('tab') || params.get('drawer');
    const target = requested === 'privacy' ? 'safety' : requested;
    openDrawer(drawerPages.some(panel => panel.dataset.drawerPage === target) ? target : 'menu', true);
  }
  if (params.get('kbd') === '1') toggleKeyboardDock(true, params.get('keys'));
  const mode = params.get('mode');
  if (mode === '游戏键位' || mode === '虚拟手柄') setVirtualControls(mode);
  else if (mode) setStreamInputMode(mode);
  if (params.has('controls')) setVirtualControls(params.get('controls'));
  if (params.get('sheet') === 'device-more' || params.get('sheet') === 'device-remove')
    selectedDevice = params.get('device') === 'living' ? 'living' : 'study';
  if (params.get('sheet') && sheetPanels.some(panel => panel.dataset.sheetPanel === params.get('sheet'))) {
    showSheet(params.get('sheet'));
    if (selectedDevice === 'living') document.activeElement?.blur();
  }
}
applyHash();
window.addEventListener('hashchange', applyHash);

document.querySelector('[data-export-logs]').addEventListener('click', () => {
  openExportPreview();
});
