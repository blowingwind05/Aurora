// Design fixture only. A row represents an end-to-end format, not a product setting.
(() => {
  const q = new URLSearchParams(location.hash.slice(1));
  const scenario = q.get('caps') || 'mixed';
  const hdr = document.querySelector('[data-live-hdr]');
  const samples = Array.from(document.querySelectorAll('[data-live-chroma]'));
  const stats = document.querySelector('[data-video-result]');
  const scenarioPicker = document.querySelector('[data-preview-apply]');
  const variants = [
    { codec: 'AV1',  hdr: false, chroma: '4:2:0' },
    { codec: 'HEVC', hdr: false, chroma: '4:2:0' },
    { codec: 'H.264', hdr: false, chroma: '4:2:0' },
    { codec: 'HEVC', hdr: true, chroma: '4:2:0' },
    { codec: 'HEVC', hdr: false, chroma: '4:4:4' },
    { codec: 'H.264', hdr: false, chroma: '4:4:4' },
    { codec: 'HEVC', hdr: true, chroma: '4:4:4' }
  ].filter(v => {
    if (scenario === '420' && v.chroma === '4:4:4') return false;
    if (scenario === 'sdr' && v.hdr) return false;
    return !v.hdr || v.chroma === '4:2:0' || scenario === 'full';
  });
  let current = variants[0];
  let notice;
  function inform(text) {
    if (!scenarioPicker) return message(text);
    const line = document.querySelector('#quality-feedback');
    clearTimeout(notice);
    line.textContent = text;
    line.hidden = false;
    line.dataset.state = '';
    notice = setTimeout(() => {
      if (line.textContent === text) line.hidden = true;
    }, 2200);
  }

  function renderVideo() {
    hdr.checked = current.hdr;
    hdr.disabled = !variants.some(v => v.hdr);
    for (const item of samples) {
      const value = item.dataset.liveChroma;
      item.disabled = !variants.some(v => v.chroma === value);
      if (item.type === 'radio') item.checked = value === current.chroma;
      else item.setAttribute('aria-pressed', String(value === current.chroma));
    }
    stats.textContent = current.codec + ' · ' + current.chroma + (current.hdr ? ' · HDR' : '');
  }

  function change(field, value) {
    const other = field === 'hdr' ? 'chroma' : 'hdr';
    const candidates = variants.filter(v => v[field] === value);
    // Try all codecs for the requested combination before changing the other control.
    const ordered = [...candidates.filter(v => v[other] === current[other]),
                     ...candidates.filter(v => v[other] !== current[other])];
    const fail = scenario === 'failed' || ['failed', 'deferred'].includes(scenarioPicker?.value);
    const next = !fail && ordered.find(v => !(scenario === 'fallback' && v.codec === 'HEVC' && !v.hdr));
    if (!next) {
      renderVideo();
      inform('切换失败，已保留原画面');
      return;
    }
    const previous = current;
    current = next;
    renderVideo();
    if (previous.hdr && !current.hdr && field === 'chroma') inform('已关闭 HDR，以使用 4:4:4');
    if (previous.chroma !== current.chroma && field === 'hdr') inform('已切换至 4:2:0，以使用 HDR');
  }

  hdr.addEventListener('change', () => change('hdr', hdr.checked));
  for (const item of samples) {
    item.addEventListener(item.type === 'radio' ? 'change' : 'click', () => change('chroma', item.dataset.liveChroma));
  }
  renderVideo();
  if (scenarioPicker && q.get('panel') === 'quality') {
    document.querySelector('.session .controls').click();
    document.querySelector('[data-control-page="quality"]').click();
  }
})();
