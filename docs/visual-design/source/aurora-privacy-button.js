// Visual prototype only. Keep transient feedback inside the action button.
function privacyButtonFeedback(button) {
  const label = button.textContent;
  let timer;
  function clear() {
    clearTimeout(timer);
    button.textContent = label;
    button.removeAttribute('aria-busy');
  }
  function show(success) {
    clear();
    button.textContent = '保存中…';
    button.setAttribute('aria-busy', 'true');
    timer = setTimeout(() => {
      button.removeAttribute('aria-busy');
      button.textContent = success ? '已应用' : '重试';
      timer = setTimeout(clear, 1500);
    }, 500);
  }
  return { clear, show };
}
