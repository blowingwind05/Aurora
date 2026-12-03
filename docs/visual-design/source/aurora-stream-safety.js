(() => {
  const scenario = document.querySelector('[data-preview-safety]');
  const session = document.querySelector('.session');
  const switches = [...session.querySelectorAll('[data-safety-option]')];
  const legacyMute = session.querySelector('[data-safety-legacy-mute]');
  const feedback = session.querySelector('[data-safety-feedback]');
  const lockNote = session.querySelector('#safety-lock-note');
  const muteNote = session.querySelector('#safety-mute-note');
  const restoreNote = session.querySelector('#safety-restore-note');
  const defaults = { 'lock-on-end': false, mute: false, 'restore-audio': true };

  let confirmed = { ...defaults };
  let request = null;
  let failed = false;

  function active() {
    return !session.hidden && session.dataset.phase === 'connected';
  }

  function render() {
    const legacy = scenario.value === 'legacy';
    const canKeepMuted = !legacy && scenario.value !== 'limited';
    const capabilities = { 'lock-on-end': !legacy, mute: !legacy, 'restore-audio': canKeepMuted };
    for (const input of switches) {
      const option = input.dataset.safetyOption;
      input.checked = confirmed[option];
      input.disabled = !active() || request !== null || !capabilities[option];
    }

    legacyMute.hidden = !legacy;
    lockNote.hidden = !legacy;
    muteNote.hidden = !legacy;
    muteNote.textContent = legacy
      ? '被控端暂不支持即时静音。可在「声音」中设置下次连接时静音。'
      : '';
    restoreNote.hidden = canKeepMuted;
    restoreNote.textContent = canKeepMuted ? '' : '被控端暂不支持在远控结束后保持静音。';
    feedback.textContent = request !== null ? '等待被控端确认…'
      : failed ? '被控端未能应用更改，请重试。' : '';
    feedback.classList.toggle('is-error', failed);
  }

  function reset() {
    clearTimeout(request);
    request = null;
    failed = false;
    confirmed = { ...defaults };
    render();
  }

  for (const input of switches) {
    input.addEventListener('click', event => {
      event.preventDefault();
      const option = input.dataset.safetyOption;
      failed = false;
      request = setTimeout(() => {
        request = null;
        failed = scenario.value === 'failed';
        if (!failed) confirmed[option] = !confirmed[option];
        render();
      }, 900);
      render();
    });
  }
  scenario.addEventListener('change', reset);
  new MutationObserver(() => {
    if (active()) render();
    else reset();
  }).observe(session, { attributes: true, attributeFilter: ['hidden', 'data-phase'] });
  render();
})();
