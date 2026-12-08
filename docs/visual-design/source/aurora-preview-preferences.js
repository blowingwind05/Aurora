function createPreviewPreference(key) {
  const listeners = new Set();
  let enabled = true;
  try { enabled = localStorage.getItem(key) !== 'off'; } catch { /* Preview storage can be disabled. */ }

  function notify(value) {
    if (value === enabled) return;
    enabled = value;
    listeners.forEach(listener => listener(enabled));
  }

  window.addEventListener('storage', event => {
    if (event.key === key || event.key === null) notify(event.newValue !== 'off');
  });

  return {
    set(value) {
      try { localStorage.setItem(key, value ? 'on' : 'off'); } catch { /* Keep in-memory state. */ }
      notify(value);
    },
    subscribe(listener) {
      listeners.add(listener);
      listener(enabled);
    }
  };
}

const fullScreenTopBarPreference = createPreviewPreference('aurora.preview.fullScreenTopBarReveal');
const fullScreenOrbPreference = createPreviewPreference('aurora.preview.fullScreenOrbVisible');
