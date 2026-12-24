const fs = require('node:fs');
const path = require('node:path');
const sharp = require('sharp');

const master = fs.readFileSync(path.join(__dirname, 'aurora-gradient.svg'), 'utf8');
const colors = Array.from(master.matchAll(/stop-color="#([0-9a-f]{6})"/gi), m => Buffer.from(m[1], 'hex'));
const folders = ['docs/visual-design/assets/wallpapers/screensavers','desktop/Assets/Wallpapers', 'mobile/android/app/src/main/assets/wallpapers',
                 'mobile/ios/Sources/AuroraMobileKit/Resources'];
const root = path.resolve(__dirname, '../../../..');

// Balanced monochrome noise, tiled so that the lossless WebP stays small.
let seed = 307;
const tile = Array.from({length: 64 * 64}, (_, i) => (i + 0.5) * 2 / (64 * 64) - 1);
for (let i = tile.length - 1; i > 0; i--) {
  seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
  const j = Math.floor((i + 1) * seed / 4294967296);
  [tile[i], tile[j]] = [tile[j], tile[i]];
}

function save(filename, image) {
  for (const folder of folders) {
    const target = path.join(root, folder);
    fs.mkdirSync(target, {recursive: true});
    fs.writeFileSync(path.join(target, filename), image);
  }
}

const paper = fs.readFileSync(path.join(__dirname, 'aurora-paper.svg'), 'utf8');
const text = master.replace(/<rect id="background"[^>]*\/>/, '');
const caps = paper.replace(/<g id="background">[\s\S]*?(?=<g id="wordmark")/, '')
  .replace('fill="#000000"', 'fill="white"');
const logo = paper.match(/<g id="logo"[\s\S]*?(?=\s*<g fill="#000000")/)[0];
const icon = text.replace('</defs>', paper.match(/<linearGradient id="light"[\s\S]*?<\/defs>/)[0])
  .replace(/<path id="initial"[^>]*\/>/, '<g transform="translate(-4 12) scale(0.7272727272727273)">' + logo + '</g>');
if (text === master || colors.length !== 2 || caps.includes('id="background"') ||
    icon.includes('id="initial"')) throw Error('Invalid SVG master');

async function render(theme, svg, suffix = '') {
  const {data, info: {width, height}} = await sharp(Buffer.from(svg)).ensureAlpha().raw().toBuffer({resolveWithObject:true});
  const solid = {black: [0,0,0], blue: [0,120,215]}[theme];
  const [start,end] = colors;
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const offset = (y * width + x) * 4;
      const alpha = data[offset + 3] / 255;
      const noise = tile[(y & 63) * 64 + (x & 63)];
      for (let c = 0; c < 3; c++) {
        const background = solid ? solid[c] : start[c] + (end[c] - start[c]) * x / (width - 1) + noise;
        data[offset + c] = Math.round(background * (1 - alpha) + data[offset + c] * alpha);
      }
      data[offset + 3] = 255;
    }
  }
  const image = await sharp(data, {raw:{width,height,channels:4}}).removeAlpha().webp({lossless:true,effort:6}).toBuffer();
  save('aurora-' + theme + suffix + '.webp', image);
}

(async () => {
  for (const theme of ['gradient', 'black']) {
    await render(theme, text);
    await render(theme, icon, '-icon');
    await render(theme, caps, '-caps');
  }
  await render('blue', text);
  const light = await sharp(Buffer.from(paper))
    .removeAlpha().webp({lossless: true, effort: 6}).toBuffer();
  save('aurora-paper.webp', light);
})().catch(error => { console.error(error); process.exitCode = 1; });
