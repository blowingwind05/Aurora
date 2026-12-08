(() => {
  const applyScenario = preview.querySelector('[data-preview-apply]');
  const lockScene = preview.querySelector('[data-preview-remote-lock]');
  const manualUnlock = session.querySelector('[data-manual-unlock]');
  const unlockAction = manualUnlock.querySelector('[data-request-manual-unlock]');
  const unlockLabel = unlockAction.querySelector('span');
  const unlockFeedback = manualUnlock.querySelector('[data-manual-unlock-feedback]');
  const safetyScenario = preview.querySelector('[data-preview-safety]');
  const qualityView = menu.querySelector('[data-control-view="quality"]');
  const resolution = menu.querySelector('[data-control-setting="resolution"]');
  const bitrate = menu.querySelector('#control-bitrate');
  const gain = menu.querySelector('#capture-audio-gain');
  const channels = menu.querySelector('[data-control-setting="channels"]');
  const release = menu.querySelector('[data-release-mouse]');
  const keyHint = menu.querySelector('.key-hint');
  const modal = document.querySelector('.unlock-editor');
  const form = modal.querySelector('form');
  const password = modal.querySelector('#unlock-password');
  const reveal = modal.querySelector('[data-unlock-reveal]');
  const revealIcon = reveal.querySelector('img');
  const clearPassword = modal.querySelector('[data-unlock-clear]');
  const manage = menu.querySelector('[data-unlock-open]');
  const autoUnlock = menu.querySelector('[data-control-setting="unlock"]');
  const savePassword = modal.querySelector('[type="submit"]');
  const fields = [...menu.querySelectorAll('[data-control-setting], input[name="fps"]')];
  const values = new Map();
  const requests = new Map();
  const notices = new Map();
  const demoLock = new URLSearchParams(location.search).get('preview') === 'manual-unlock';
  let savedPassword = demoLock;
  let unlockRequest;
  let unlockFailed = false;
  if (demoLock) lockScene.value = 'locked';
  let passwordTrigger;
  let enableUnlockAfterSave = false;

  const key = field => field.dataset.controlSetting || field.name;
  const read = field => field.type === 'checkbox' ? field.checked : field.value;
  for (const field of fields) {
    if (field.type !== 'radio' || field.checked) values.set(key(field), read(field));
  }

  function feedback(name, text = '', state = '') {
    const line = menu.querySelector('[data-control-feedback="' + name + '"]');
    clearTimeout(notices.get(name));
    line.textContent = text;
    line.dataset.state = state;
    line.hidden = !text;
    if (state === 'success') notices.set(name, setTimeout(() => feedback(name), 2250));
  }

  function timing(element, text) {
    element.textContent = text;
    element.hidden = !text;
  }

  function summary(name, text) {
    menu.querySelector('[data-control-summary="' + name + '"]').textContent = text;
  }

  function updateRange(field) {
    menu.querySelector('output[for="' + field.id + '"]').value =
      field.value + (field === gain ? '%' : ' Mbps');
    const progress = (Number(field.value) - Number(field.min)) / (Number(field.max) - Number(field.min));
    field.style.setProperty('--range-progress', progress * 100 + '%');
  }

  function refreshUnlock() {
    manage.querySelector('span').textContent = savedPassword ? '更新解锁密码' : '设置解锁密码';
    if (values.get('unlock') && !savedPassword) {
      feedback('unlock', '请先保存此设备的解锁密码。', 'info');
    } else {
      feedback('unlock');
    }
  }

  function renderManualUnlock() {
    const locked = !session.hidden && session.dataset.phase === 'connected' && lockScene.value !== 'unlocked';
    const available = locked && savedPassword && !values.get('unlock');
    if (!available && unlockRequest) {
      clearTimeout(unlockRequest);
      unlockRequest = undefined;
    }
    session.dataset.previewRemoteLocked = String(locked);
    manualUnlock.hidden = !available;
    unlockLabel.textContent = unlockRequest ? '正在解锁…' : '一键解锁';
    unlockAction.setAttribute('aria-disabled', String(Boolean(unlockRequest)));
    manualUnlock.setAttribute('aria-busy', String(Boolean(unlockRequest)));
    unlockFeedback.textContent = unlockFailed ? '解锁失败，可重试。' : '';
    unlockFeedback.hidden = !unlockFailed;
  }

  function resetManualUnlock() {
    clearTimeout(unlockRequest);
    unlockRequest = undefined;
    unlockFailed = false;
    renderManualUnlock();
  }

  lockScene.addEventListener('change', resetManualUnlock);
  unlockAction.addEventListener('click', () => {
    if (manualUnlock.hidden || unlockRequest) return;
    unlockFailed = false;
    unlockRequest = setTimeout(() => {
      unlockRequest = undefined;
      unlockFailed = lockScene.value === 'failed';
      if (!unlockFailed) {
        lockScene.value = 'unlocked';
        if (document.activeElement === unlockAction) session.focus({ preventScroll: true });
      }
      renderManualUnlock();
    }, 680);
    renderManualUnlock();
  });

  function liveBitrateLimit() {
    return applyScenario.value === 'deferred' ? 0 : Number(bitrate.max);
  }

  function render() {
    const deferred = applyScenario.value === 'deferred';
    const gainAvailable = safetyScenario.value !== 'legacy';
    const adjustment = requests.get('adjustment');
    const pendingQuality = adjustment?.view === 'quality' ? adjustment : null;
    const displayValue = name => pendingQuality?.name === name ? pendingQuality.value : values.get(name);
    qualityView.setAttribute('aria-busy', String(Boolean(adjustment)));
    const liveLimit = liveBitrateLimit();
    const mouseImmediate = session.dataset.platform === 'macos';
    for (const field of fields) {
      const value = displayValue(key(field));
      if (field.type === 'radio') field.checked = field.value === value;
      else if (field.type === 'checkbox') field.checked = value;
      else if (field.value !== value) field.value = value;
      if (qualityView.contains(field) || field === channels) field.disabled = Boolean(adjustment);
    }
    updateRange(bitrate);
    updateRange(gain);
    menu.querySelector('[data-gain-group]').hidden = !gainAvailable;
    timing(menu.querySelector('[data-deferred="quality"]'), deferred ? '下次连接生效' : '');
    timing(menu.querySelector('[data-deferred="audio"]'), deferred ? '音频配置下次连接生效' : '');
    timing(menu.querySelector('#bitrate-note'), liveLimit ? '本次会话最高可即时调至 ' + liveLimit + ' Mbps' : '');
    menu.querySelector('#input-deferred').hidden = mouseImmediate;
    const relative = values.get('mouse') === 'relative';
    release.hidden = !mouseImmediate;
    keyHint.hidden = mouseImmediate || !relative;
    if (applyScenario.value === 'clipboard' && values.get('clipboard')) {
      feedback('clipboard', '剪贴板通道暂不可用。', 'info');
    } else feedback('clipboard');
    summary('quality', resolution.selectedOptions[0].textContent + ' · ' + displayValue('fps') + ' FPS');
    summary('audio', gainAvailable ? values.get('gain') + '%' : channels.selectedOptions[0].textContent);
    summary('input', relative ? '锁定鼠标' : '桌面指针');
    refreshUnlock();
    renderManualUnlock();
  }

  function request(field, value) {
    const name = key(field);
    const view = field.closest('[data-control-view]').dataset.controlView;
    const audioGain = field === gain;
    const domain = audioGain ? 'gain' : 'adjustment';
    const line = audioGain ? 'gain' : view;
    if (view === 'quality') {
      field.closest('.control-group').append(menu.querySelector('#quality-feedback'));
    }
    const deferred = !audioGain && (applyScenario.value === 'deferred' || name === 'legacy-mute');
    const liveBitrate = field === bitrate && Number(value) <= liveBitrateLimit();
    const fails = applyScenario.value === 'failed';
    const screensaver = menu.querySelector('[data-privacy-mode="screensaver"]').getAttribute('aria-pressed') === 'true';
    if (!deferred && !audioGain && !liveBitrate && screensaver) {
      render();
      feedback(line, '请先关闭隐私屏保，再应用串流设置。', 'info');
      return;
    }
    if (requests.has(domain)) {
      if (!audioGain) return;
      clearTimeout(requests.get(domain).timer);
    }
    if (domain === 'adjustment' && requests.has('gain')) {
      render();
      feedback(line, '等待采集音量确认后重试。', 'info');
      return;
    }
    const message = deferred ? '正在保存…'
      : audioGain || liveBitrate ? '正在应用…' : '正在应用，等待新画面…';
    if (view === 'quality') feedback(line);
    else feedback(line, message, 'pending');
    const timer = setTimeout(() => {
      requests.delete(domain);
      if (!fails) values.set(name, value);
      render();
      if (view === 'quality') {
        const error = deferred ? '保存失败，已恢复原设置。' : '应用失败，已恢复原设置。请重试。';
        if (fails) feedback(line, error, 'error');
        else feedback(line);
        return;
      }
      feedback(line, fails ? (deferred ? '保存失败，已保留原设置。' : '应用失败，已保留原设置。请重试。')
        : deferred ? '已保存，下次连接生效。' : '已应用。', fails ? 'error' : 'success');
    }, audioGain || deferred || liveBitrate ? 460 : 1050);
    requests.set(domain, { timer, view, name, value });
    render();
    if (audioGain) {
      gain.value = value;
      updateRange(gain);
    }
  }

  bitrate.addEventListener('input', () => updateRange(bitrate));
  gain.addEventListener('input', () => updateRange(gain));
  menu.addEventListener('change', event => {
    const field = event.target;
    if (!fields.includes(field) || field.disabled) return;
    const name = key(field);
    const value = read(field);
    if (value === values.get(name) && !(field === gain && requests.has('gain'))) return;
    if (['quality', 'audio'].includes(field.closest('[data-control-view]').dataset.controlView)) {
      request(field, value);
      return;
    }
    if (field === autoUnlock && value && !savedPassword) {
      openPasswordEditor(true);
      return;
    }
    if (applyScenario.value === 'failed' && (name === 'clipboard' || name === 'unlock')) {
      render();
      feedback(name, '保存失败，已保留原设置。', 'error');
      return;
    }
    values.set(name, value);
    render();
    if ((name === 'swap' || name === 'reverse') && session.dataset.platform === 'windows') {
      feedback('input', '已保存。', 'success');
    }
  });

  release.addEventListener('click', () => {
    closePopover(true);
    session.classList.add('reveal-bar');
  });

  function resetPending() {
    for (const request of requests.values()) clearTimeout(request.timer);
    requests.clear();
    for (const name of ['quality', 'audio', 'gain', 'input']) feedback(name);
    render();
  }

  applyScenario.addEventListener('change', resetPending);
  safetyScenario.addEventListener('change', resetPending);
  session.addEventListener('preview-session-closed', () => {
    values.set('mouse', 'desktop');
    if (modal.open) modal.close();
    lockScene.value = 'unlocked';
    resetManualUnlock();
    resetPending();
  });
  new MutationObserver(records => {
    if (session.dataset.phase !== 'connected') {
      if (session.dataset.phase === 'connecting') values.set('mouse', 'desktop');
      lockScene.value = 'unlocked';
      resetManualUnlock();
      if (modal.open) modal.close();
      resetPending();
    } else if (records.some(record => record.attributeName === 'data-platform')) {
      resetPending();
    } else render();
  }).observe(session, { attributes: true, attributeFilter: ['data-phase', 'data-platform'] });

  function setPasswordVisible(visible) {
    password.type = visible ? 'text' : 'password';
    revealIcon.src = visible ? 'assets/icons/lucide/eye-off.svg' : 'assets/icons/lucide/eye.svg';
    reveal.setAttribute('aria-label', visible ? '隐藏密码' : '显示密码');
    reveal.setAttribute('aria-pressed', String(visible));
  }

  function openPasswordEditor(enableAfterSave = false) {
    if (modal.open) return;
    passwordTrigger = openPopover?.trigger;
    enableUnlockAfterSave = enableAfterSave;
    closePopover();
    if (enableAfterSave) render();
    form.reset();
    setPasswordVisible(false);
    modal.querySelector('h2').textContent = savedPassword ? '更新解锁密码' : '设置解锁密码';
    clearPassword.hidden = !savedPassword;
    savePassword.disabled = true;
    modal.showModal();
  }

  manage.addEventListener('click', () => openPasswordEditor());
  password.addEventListener('input', () => { savePassword.disabled = password.value.length === 0; });
  reveal.addEventListener('click', () => setPasswordVisible(password.type === 'password'));
  modal.querySelector('[data-unlock-cancel]').addEventListener('click', () => modal.close());
  clearPassword.addEventListener('click', () => {
    if (applyScenario.value !== 'failed') {
      savedPassword = false;
      values.set('unlock', false);
    }
    render();
    modal.close();
    feedback('unlock', applyScenario.value === 'failed' ? '清除失败，请重试。' : '已清除密码并关闭自动解锁。',
      applyScenario.value === 'failed' ? 'error' : 'success');
  });
  form.addEventListener('submit', event => {
    event.preventDefault();
    if (password.value.length === 0) return;
    if (applyScenario.value !== 'failed') {
      savedPassword = true;
      if (enableUnlockAfterSave) values.set('unlock', true);
    }
    render();
    modal.close();
    if (applyScenario.value === 'failed') feedback('unlock', '密码保存失败，请重试。', 'error');
  });
  modal.addEventListener('close', () => {
    form.reset();
    setPasswordVisible(false);
    const entry = enableUnlockAfterSave ? autoUnlock : manage;
    enableUnlockAfterSave = false;
    restoreSafetyEntry(passwordTrigger, entry);
  });
  render();
})();
