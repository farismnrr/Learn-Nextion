// Recolour the design SVGs for light mode and render them to PNG.
//   PLAYWRIGHT=<path to the playwright module> node render_light.js <design folder> <out folder>
// The out folder mirrors the design folder, so make_assets.py can read either one.
const fs = require('fs'), path = require('path');
const { chromium } = require(process.env.PLAYWRIGHT || 'playwright');

const [src, out] = process.argv.slice(2);

// dark -> light
const COLORS = {
  '08090B': 'F4F6F7', 'F5F7FA': '14181C', 'A7B0B7': '5E6872', '1B1F24': 'E3E8EB',
  '60D5EF': '0E93AE', '40D99A': '12A36D',
  '132C33': 'D3EBF0', '0C1519': 'E8F2F4',                                  // halo
  '21363C': 'FFFFFF', '102126': 'EAF5F7', '0B1014': 'D7E9ED',              // lens
  '9BD2DF': '6BB9CB', '344F58': 'B5D4DB', '101D23': 'DCEAED', '5295A4': '57A6B9', // ring
  '142D35': 'CFE8EC', '6FA8B5': '8FCDD9', 'B4DCE1': 'F7FDFE', '34616C': 'A7D4DD', '14252B': 'DEEFF2', // silk
  '0D191E': 'E6F3F5', '26505A': 'BEE0E7', '152C34': 'D6EBEF',              // silk2
  'A7D6DF': '3E9DB1', '70A7B4': '4F98A7', 'B0DCE5': '3F8FA0', '24353D': 'C6DBE0', 'B8EFF5': '1E94AC',
};
// The water keeps its blue: it needs contrast against the pale glass, not inversion.
const LIQUID = { '60D5EF': '5CCFE8', '319AB1': '2FA3BE', '174751': '1C7C93' };

const recolor = (text, table) =>
  text.replace(/#([0-9A-Fa-f]{6})\b/g, (all, hex) => '#' + (table[hex.toUpperCase()] || hex));

function light(svg) {
  // The water keeps its own table, and the glass shine stays white instead of turning dark.
  const keep = /<linearGradient id="(?:liquid|shine)"[\s\S]*?<\/linearGradient>/g;
  const kept = (svg.match(keep) || []).map(g =>
    recolor(g, g.includes('id="shine"') ? { 'F5F7FA': 'FFFFFF' } : LIQUID));
  let n = 0;
  return recolor(svg.replace(keep, '@@KEEP@@'), COLORS).replace(/@@KEEP@@/g, () => kept[n++]);
}

(async () => {
  const fonts = [['Regular', 400], ['Light', 300]].map(([name, weight]) =>
    `@font-face{font-family:Lato;font-weight:${weight};src:url(data:font/ttf;base64,${
      fs.readFileSync(path.join(__dirname, 'fonts', `Lato-${name}.ttf`)).toString('base64')})}`).join('');
  const files = ['', 'fill_frames'].flatMap(dir =>
    fs.readdirSync(path.join(src, dir)).filter(f => f.endsWith('.svg')).map(f => path.join(dir, f)));
  const browser = await chromium.launch(), page = await browser.newPage();
  for (const file of files) {
    const svg = light(fs.readFileSync(path.join(src, file), 'utf8'));
    const [, w, h] = svg.match(/<svg[^>]*?width="(\d+)"[^>]*?height="(\d+)"/);
    await page.setViewportSize({ width: +w, height: +h });
    await page.setContent(`<style>${fonts}body{margin:0}svg{display:block}</style>${svg}`);
    await page.evaluate(() => document.fonts.ready);
    const target = path.join(out, file.replace(/\.svg$/, '.png'));
    fs.mkdirSync(path.dirname(target), { recursive: true });
    await page.screenshot({ path: target });
  }
  await browser.close();
  console.log(files.length, 'light renders in', out);
})();
