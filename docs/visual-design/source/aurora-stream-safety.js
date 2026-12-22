(() => {
  const scenario = preview.querySelector('[data-preview-safety]');
  const switches = [...menu.querySelectorAll('[data-safety-option]')];
  const legacyMute = menu.querySelector('[data-safety-legacy-mute]');
  const defaults = { 'lock-on-end': false, mute: false, 'restore-audio': true };
  const notes = {
    'lock-on-end': '被控端暂不支持结束后锁屏。',
    mute: '即时静音不可用，可在「声音」中设置下次连接。',
    'restore-audio': '被控端暂不支持在远控结束后保持静音。'
  };
  const groupNote = menu.querySelector('[data-safety-feedback]');
  const pending = new Map();
  const errors = new Set();
  let confirmed = { ...defaults };

  function show(element, text = '', state = '') {
    element.textContent = text;
    element.dataset.state = state;
    element.hidden = !text;
  }

  function render() {
    const active = !session.hidden && session.dataset.phase === 'connected';
    const legacy = scenario.value === 'legacy';
    const unconfirmed = scenario.value === 'unconfirmed';
    for (const input of switches) {
      const option = input.dataset.safetyOption;
      const request = pending.get(option);
      const unavailable = legacy || (option === 'restore-audio' && scenario.value === 'limited');
      input.checked = request?.value ?? confirmed[option];
      input.disabled = !active || unavailable || unconfirmed;
      const note = menu.querySelector('#' + input.getAttribute('aria-describedby'));
      if (unavailable) show(note, notes[option], 'info');
      else if (errors.has(option)) show(note, '设置未生效，已恢复原值。', 'error');
      else show(note);
    }
    legacyMute.hidden = !legacy;
    show(groupNote);
  }

  function reset() {
    for (const request of pending.values()) clearTimeout(request.timer);
    pending.clear();
    errors.clear();
    confirmed = { ...defaults };
    render();
  }

  for (const input of switches) {
    input.addEventListener('change', () => {
      const option = input.dataset.safetyOption;
      const value = input.checked;
      clearTimeout(pending.get(option)?.timer);
      errors.delete(option);
      const timer = setTimeout(() => {
        pending.delete(option);
        if (scenario.value === 'failed') errors.add(option);
        else confirmed[option] = value;
        render();
      }, 950);
      pending.set(option, { value, timer });
      render();
    });
  }

  scenario.addEventListener('change', reset);
  new MutationObserver(() => {
    if (!session.hidden && session.dataset.phase === 'connected') render();
    else reset();
  }).observe(session, { attributes: true, attributeFilter: ['hidden', 'data-phase'] });
  render();
})();
