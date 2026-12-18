// Runs the built console in a real browser against a stand-in for the board, and
// fails if part of the page's scripts never ran.
import { after, afterEach, before, beforeEach, test } from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import http from 'node:http';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { gunzipSync } from 'node:zlib';
import MCR from 'monocart-coverage-reports';
import { chromium } from 'playwright';

const web = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const tmp = mkdtempSync(path.join(tmpdir(), 'console-'));
const htmlFile = path.join(tmp, 'page.html');
execFileSync('python3', [path.join(web, 'build.py'), '--html', htmlFile]);
const html = readFileSync(htmlFile, 'utf8');
// Served apart from the page, so coverage maps to the file itself.
const script = readFileSync(path.join(web, 'src', 'console.js'), 'utf8');
const served = html.replace(`<script>\n${script}</script>`, () => '<script src="/console.js"></script>');
assert.notEqual(served, html);
const coverage = MCR({
  name: 'console', outputDir: path.join(web, 'coverage'), reports: ['v8', 'console-details'], cleanCache: true,
});

const DEVICE = {
  heapFree: 223232, heapTotal: 327680, heapMin: 186368, psramFree: 0, psramTotal: 0,
  appSize: 3342336, sketchSize: 1131072, otaSize: 3342336, flashSize: 16777216,
  chip: 'ESP32-S3', cpuMHz: 240, rssi: -58, fs: { total: 1572864, used: 8192 },
};
const KEYS = ['home', 'payment', 'paid', 'place', 'weigh_initial', 'ready_fill', 'dispensing', 'weigh_final', 'remove',
              'reset', 'expired', 'pause', 'device_error'];
const HOME = {
  sim: true, state: 0, key: 'home', title: 'Dispenser siap digunakan', text: 'Pilih channel dan volume, lalu mulai transaksi.',
  step: 0, channel: 'normal', target: 300, price: 2000, ir: false, payment: '—', gross: 0, water: 0, pwm: 0, valve: 'STOP',
  action: 'Mulai transaksi', command: 'start', alt: '', altCommand: '',
};
let board;
const reset = () => {
  board = {
    boot: 1, mode: 'auto', posts: [], polls: 0, lost: 0,
    status: {},           // fields that replace the normal answer
    statusCode: 200, logsCode: 200, txCode: 200,
    tx: { ...HOME },
    after: {},            // what a press changes in the transaction
    press: 'ok',          // or 409, or 'drop'
    upload: [200, 'Layar sudah diupdate'],  // or 'drop' to cut the connection, 'hold' to never answer
    lines: [
      [1, 1000, 'INFO', 'SYSTEM', 'ESP32 boot'],
      [2, 3000, 'WARN', 'NEXTION', 'Respons terlambat'],
      [3, 82000, 'ERROR', 'UART', '<img src=x onerror="window.hacked=1">'],
    ],
  };
};

const server = http.createServer((q, r) => {
  const url = new URL(q.url, 'http://board');
  const json = value => r.end(JSON.stringify(value));
  if (q.method === 'GET') {
    if (url.pathname === '/') { r.setHeader('content-type', 'text/html; charset=utf-8'); return r.end(served); }
    if (url.pathname === '/console.js') { r.setHeader('content-type', 'text/javascript; charset=utf-8'); return r.end(script); }
    if (url.pathname === '/status') {
      board.polls++;
      r.statusCode = board.statusCode;
      return json({ model: 'NX8048P050_011R', baud: 9600, online: true, ssid: 'Lab WiFi', ip: '192.168.137.106',
                    button: '', mode: board.mode, uptime: 140, device: { ...DEVICE, ...(board.fs && { fs: board.fs }) },
                    ...board.status });
    }
    if (url.pathname === '/tx') { r.statusCode = board.txCode; return json(board.tx); }
    r.statusCode = board.logsCode;
    const since = Number(url.searchParams.get('since'));
    const lines = board.lines.filter(l => l[0] >= since).slice(0, 40);
    return json({ boot: board.boot, next: lines.length ? lines.at(-1)[0] + 1 : since, lost: board.lost, lines });
  }
  if (q.headers['x-fullfill'] !== '1') { r.statusCode = 403; return r.end('Ditolak'); }
  if (url.pathname === '/tx' && board.press === 'drop') return q.socket.destroy();
  let bytes = 0;
  q.on('data', d => { bytes += d.length; });
  q.on('end', () => {
    board.posts.push({ path: url.pathname, query: Object.fromEntries(url.searchParams), bytes });
    if (url.pathname === '/tx') {
      if (board.press === 409) { r.statusCode = 409; return r.end('Tidak berlaku'); }
      board.tx = { ...board.tx, ...board.after };
      return json(board.tx);
    }
    if (board.upload === 'hold') return;
    if (board.upload === 'drop') return q.socket.destroy();
    r.statusCode = board.upload[0];
    r.end(board.upload[1]);
  });
});

let browser, base;
const errors = [];
before(async () => {
  await new Promise(done => server.listen(0, '127.0.0.1', done));
  base = `http://127.0.0.1:${server.address().port}/`;
  browser = await chromium.launch();
});
after(async () => {
  await browser.close();
  server.closeAllConnections();
  server.close();
  rmSync(tmp, { recursive: true, force: true });
});
beforeEach(() => { reset(); errors.length = 0; });


const pages = [];
afterEach(async () => {
  for (const page of pages.splice(0)) await coverage.add(await page.coverage.stopJSCoverage());
});

async function open(width = 1440, colorScheme = 'dark', { prepare, hash = '', waitForLog = true } = {}) {
  const page = await browser.newPage({ viewport: { width, height: 900 }, colorScheme, acceptDownloads: true });
  page.on('pageerror', e => errors.push(e.message));
  if (prepare) await page.addInitScript(prepare);
  await page.coverage.startJSCoverage({ resetOnNavigation: false });
  pages.push(page);
  // WSL sometimes reports a network change while the page loads from the local server: load again
  for (let attempt = 1; ; attempt++) {
    try { await page.goto(base + hash); break; }
    catch (e) { if (attempt === 3 || !/ERR_NETWORK_CHANGED/.test(e.message)) throw e; }
  }
  if (waitForLog && !hash) await page.waitForFunction(() => document.querySelectorAll('#lines li').length > 0);
  return page;
}
const openDevice = (width, scheme, options) => open(width, scheme, { ...options, hash: '#device' });
const waitText = (page, id, wanted) =>
  page.waitForFunction(([i, w]) => document.getElementById(i).textContent === w, [id, wanted]);
// Makes the page poll now instead of in a second.
const pollNow = page => page.evaluate(() => poll());
const text = (page, id) => page.textContent('#' + id);
const state = (n, extra = {}) => ({ ...HOME, state: n, key: KEYS[n], title: 'Tahap ' + n, ...extra });
const show = async (page, tx) => { board.tx = tx; await pollNow(page); await waitText(page, 'stTitle', tx.title); };

/* ── theme and pages ─────────────────────────────────────────────── */

test('the theme follows the system, is switched by one button and remembered', async () => {
  const page = await open(1440, 'light');
  assert.equal(await page.getAttribute('html', 'data-theme'), 'light');
  assert.equal(await text(page, 'themeLabel'), 'Dark');
  assert.equal(await page.getAttribute('#themeIcon', 'href'), '#moon');
  await page.click('#theme');
  assert.equal(await text(page, 'themeLabel'), 'Light');
  assert.equal(await page.getAttribute('#themeIcon', 'href'), '#sun');
  await page.reload();
  assert.equal(await page.getAttribute('html', 'data-theme'), 'dark');
});

test('a browser that refuses storage still switches themes', async () => {
  const page = await open(1440, 'dark', {
    prepare: () => Object.defineProperty(window, 'localStorage', { get() { throw new Error('denied'); } }),
  });
  await page.click('#theme');
  assert.equal(await page.getAttribute('html', 'data-theme'), 'light');
  assert.deepEqual(errors, []);
});

test('the water page is the first, and the tabs switch to the device page and back', async () => {
  const page = await open();
  assert.equal(await page.isVisible('#air'), true);
  assert.equal(await page.isVisible('#device'), false);
  assert.equal(await page.getAttribute('#tab-air', 'aria-current'), 'page');
  await page.click('#tab-device');
  await page.waitForSelector('#device', { state: 'visible' });
  assert.equal(await page.isVisible('#air'), false);
  assert.equal(await page.getAttribute('#tab-device', 'aria-current'), 'page');
  assert.equal(await page.getAttribute('#tab-air', 'aria-current'), null);
  await page.click('#tab-air');
  await page.waitForSelector('#air', { state: 'visible' });
  const direct = await openDevice();
  assert.equal(await direct.isVisible('#device'), true);
});

test('every id is used once, so scripts and icons find the right element', async () => {
  const page = await open();
  const repeated = await page.$$eval('[id]', all => all.map(e => e.id).filter((id, i, ids) => ids.indexOf(id) !== i));
  assert.deepEqual(repeated, []);
  assert.equal(await page.$$eval('use', uses => uses.every(u => document.querySelector(u.getAttribute('href'))?.childElementCount > 0)), true);
  await page.click('#theme');
  assert.equal(await page.$$eval('use', uses => uses.every(u => document.querySelector(u.getAttribute('href'))?.childElementCount > 0)), true);
});

/* ── device page ─────────────────────────────────────────────────── */

test('device figures are shown', async () => {
  const page = await openDevice();
  await waitText(page, 'heapV', '218 KiB');
  assert.equal(await text(page, 'heapN'), 'Total 320 KiB / minimum 182 KiB');
  assert.equal(await text(page, 'appV'), '2,1 MiB');
  assert.equal(await text(page, 'appN'), 'Firmware 1,1 MiB / partisi 3,2 MiB');
  assert.equal(await text(page, 'fsV'), '1,5 MiB');
  assert.equal(await text(page, 'fsN'), 'Kapasitas 1,5 MiB / terpakai 8 KiB');
  assert.equal(await text(page, 'flashV'), '16 MB');
  assert.equal(await text(page, 'flashN'), 'Konfigurasi board N16');
  assert.equal(await text(page, 'soc'), 'ESP32-S3 · 240 MHz');
  assert.equal(await text(page, 'rssi'), '-58 dBm');
  assert.equal(await text(page, 'uptime'), '140 s');
  assert.equal(await text(page, 'model'), 'NX8048P050_011R');
  assert.equal(await text(page, 'baud'), '9600');
  assert.equal(await text(page, 'resolution'), '800 × 480');
  assert.equal(await text(page, 'ip'), '192.168.137.106');
  assert.equal(await text(page, 'net'), 'Terhubung');
});

test('a data partition that is not mounted shows its size only', async () => {
  board.fs = { total: 1572864, used: null };
  const page = await openDevice();
  await waitText(page, 'fsV', '1,5 MiB');
  assert.equal(await text(page, 'fsN'), 'Berisi data lain, tidak disentuh');
});

test('the page copes with a board that cannot tell everything', async () => {
  const page = await openDevice();
  board.status = {
    model: '', online: false, uptime: 700,
    device: { ...DEVICE, psramTotal: 8388608, psramFree: 8000000, flashSize: 0, rssi: null, fs: null },
  };
  await pollNow(page);
  await waitText(page, 'model', 'Tidak terdeteksi');
  assert.equal(await text(page, 'baud'), '—');
  assert.equal(await text(page, 'resolution'), '—');
  assert.equal(await text(page, 'net'), 'Mode hotspot');
  assert.equal(await text(page, 'uptime'), '11 mnt');
  assert.match(await text(page, 'heapN'), /· PSRAM 7,6 MiB$/);
  assert.equal(await text(page, 'flashV'), 'N/A');
  assert.equal(await text(page, 'flashN'), 'Ukuran tidak terbaca');
  assert.equal(await text(page, 'rssi'), '—');
  assert.equal(await text(page, 'fsV'), 'N/A');
  assert.equal(await text(page, 'fsN'), 'Tanpa partisi data');
  board.status = { uptime: 7500, device: { ...DEVICE, psramTotal: 8388608, flashSize: 16777216 }, model: 'NX4827T043_011' };
  await pollNow(page);
  await waitText(page, 'uptime', '2 j 5 mnt');
  assert.equal(await text(page, 'flashN'), 'Konfigurasi board N16R8');
  assert.equal(await text(page, 'resolution'), '480 × 272');
  board.status = { uptime: 7500, device: undefined };
  await pollNow(page);
  assert.equal(await text(page, 'resolution'), '800 × 480');
});

test('a board that does not answer is shown as unreachable', async () => {
  const page = await open();
  board.statusCode = 500;
  await pollNow(page);
  await waitText(page, 'net', 'Tidak terjangkau');
  board.statusCode = 200;
  board.txCode = 500;
  await pollNow(page);
  await pollNow(page);
  await waitText(page, 'net', 'Tidak terjangkau');
  board.txCode = 200;
  board.logsCode = 500;  // the log alone failing changes nothing on screen
  await pollNow(page);
  await waitText(page, 'net', 'Terhubung');
  assert.equal(await page.locator('#lines li').count(), 3);
  assert.deepEqual(errors, []);
});

/* ── water page ──────────────────────────────────────────────────── */

const settled = page => page.waitForFunction(() => document.querySelectorAll('#scene .layer').length === 1);
const drawing = page => page.$eval('#scene', e => e.innerHTML.replace(/s\d+-/g, ''));   // without the per-mount id prefix

test('every state shows its own scene, in both themes, one at a time', async () => {
  for (const scheme of ['dark', 'light']) {
    const page = await open(1440, scheme);
    const seen = new Set();
    for (let n = 0; n < KEYS.length; n++) {
      await show(page, state(n));
      await settled(page);
      assert.equal(await page.locator('#scene > .layer > svg').count(), 1, `${scheme} ${KEYS[n]}`);
      seen.add(await drawing(page));
    }
    assert.equal(seen.size, KEYS.length, scheme);   // 13 different drawings
    await page.click('#theme');
    await settled(page);
    assert.equal(seen.has(await drawing(page)), false);            // the scene follows the theme
  }
});

test('a new scene fades in over the old one instead of replacing it at once', async () => {
  const page = await open();
  await show(page, state(6, { water: 100, target: 300, pwm: 255 }));
  await settled(page);
  await show(page, state(7));
  const during = await page.$$eval('#scene .layer', l => l.map(e => e.classList.contains('enter')));
  assert.equal(during.length >= 1, true);              // never an empty frame
  await settled(page);                                 // the old one goes once it is covered
  assert.equal(await page.locator('#scene .layer').count(), 1);
  assert.equal(await page.locator('#scene .layer.enter').count(), 0);
});

test('while pouring, the water rises, the stream runs and a slower pump slows it', async () => {
  const page = await open();
  await show(page, state(6, { water: 60, target: 300, pwm: 255, valve: 'NORMAL' }));
  await settled(page);
  const level = () => page.$eval('.lvl-rect', e => Number(e.getAttribute('height')));
  await page.waitForFunction(() => Math.abs(Number(document.querySelector('.lvl-rect').getAttribute('height')) - 94 * 0.2) < 0.5);
  assert.equal(await page.locator('.stream').count(), 1);
  assert.equal(await page.$eval('.scr-ml', e => e.textContent), '60 / 300 ml');
  await show(page, state(6, { water: 240, target: 300, pwm: 180, valve: 'SLOW' }));
  await page.waitForFunction(() => Math.abs(Number(document.querySelector('.lvl-rect').getAttribute('height')) - 94 * 0.8) < 0.5);
  assert.equal(await page.$eval('.scr-pct', e => e.textContent), '80%');
  assert.equal(await page.$eval('#scene', e => e.style.getPropertyValue('--pwm')), String(180 / 255));
  assert.ok(await level() > 70);
});

test('with reduced motion the water level jumps and nothing loops', async () => {
  const page = await open();
  await page.emulateMedia({ reducedMotion: 'reduce' });
  await show(page, state(6, { water: 150, target: 300, pwm: 255 }));
  await settled(page);
  assert.equal(await page.$eval('.lvl-rect', e => Number(e.getAttribute('height'))), 47);
  assert.equal(await page.$eval('.stream', e => getComputedStyle(e).animationName), 'none');
});

test('the steps show what is done, what is next and what is finished', async () => {
  const page = await open();
  const marks = () => page.$$eval('#steps li', li => li.map(e => e.dataset.state[0] + e.querySelector('.n').textContent));
  assert.deepEqual(await marks(), ['t1', 't2', 't3', 't4', 't5', 't6', 't7']);
  await show(page, state(6, { step: 5 }));
  assert.deepEqual(await marks(), ['d✓', 'd✓', 'd✓', 'd✓', 'a5', 't6', 't7']);
  await show(page, state(9, { step: 8 }));
  assert.deepEqual(await marks(), ['d✓', 'd✓', 'd✓', 'd✓', 'd✓', 'd✓', 'd✓']);
});

test('the device status follows the readings', async () => {
  const page = await open();
  await show(page, state(6, {
    step: 5, ir: true, payment: 'Settlement', gross: 420, water: 240, pwm: 227, valve: 'MEDIUM', target: 750, channel: 'dingin',
    title: 'Sedang mengisi', text: 'Jangan pindahkan tumbler.', price: 12500,
  }));
  assert.equal(await text(page, 'ir'), 'Terdeteksi');
  assert.equal(await text(page, 'payment'), 'Settlement');
  assert.equal(await text(page, 'gross'), '420 g');
  assert.equal(await text(page, 'waterMl'), '240 ml');
  assert.equal(await text(page, 'valve'), 'MEDIUM');
  assert.equal(await page.getAttribute('#valve', 'class'), 'run');
  assert.equal(await text(page, 'pwm'), 'PWM 227 / 255');
  assert.equal(await text(page, 'pwmPct'), '89%');
  assert.equal(await page.$eval('#pwmBar', e => e.style.width), '89%');
  assert.equal(await page.getAttribute('#pwmBar >> xpath=..', 'aria-valuenow'), '89');
  assert.equal(await page.getAttribute('[data-profile=MEDIUM]', 'aria-current'), 'true');
  assert.equal(await page.getAttribute('[data-profile=NORMAL]', 'aria-current'), null);
  assert.equal(await text(page, 'stText'), 'Jangan pindahkan tumbler.');
  assert.equal(await text(page, 'price'), 'Rp 12.500');
  assert.equal(await page.getAttribute('[data-channel=dingin]', 'aria-pressed'), 'true');
  assert.equal(await page.getAttribute('[data-target="750"]', 'aria-pressed'), 'true');
  await show(page, state(0, { title: 'Siaga' }));
  assert.equal(await text(page, 'ir'), 'Kosong');
  assert.equal(await page.getAttribute('#valve', 'class'), '');
});

test('choices can be changed only while idle', async () => {
  const page = await open();
  assert.equal(await page.isDisabled('[data-channel=panas]'), false);
  assert.equal(await page.isDisabled('[data-target="500"]'), false);
  await show(page, state(1, { step: 1 }));
  assert.equal(await page.isDisabled('[data-channel=panas]'), true);
  assert.equal(await page.isDisabled('[data-target="500"]'), true);
});

test('buttons send the console header and show the answer', async () => {
  const page = await open();
  board.after = { channel: 'dingin' };
  await page.click('[data-channel=dingin]');
  await page.waitForSelector('[data-channel=dingin][aria-pressed=true]');
  board.after = { target: 500 };
  await page.click('[data-target="500"]');
  await page.waitForSelector('[data-target="500"][aria-pressed=true]');
  board.after = { ...state(1, { step: 1, title: 'Pembayaran QRIS', action: 'Batalkan transaksi', command: 'cancel' }) };
  assert.equal(await text(page, 'primary'), 'Mulai transaksi');
  await page.click('#primary');
  await waitText(page, 'stTitle', 'Pembayaran QRIS');
  assert.equal(await text(page, 'primary'), 'Batalkan transaksi');
  assert.deepEqual(board.posts.map(p => p.query), [{ channel: 'dingin' }, { target: '500' }, { cmd: 'start' }]);
});

test('the footer shows one or two buttons, or none', async () => {
  const page = await open();
  await show(page, state(11, { action: 'Lanjutkan pengisian', command: 'resume', alt: 'Akhiri pengisian', altCommand: 'end' }));
  assert.equal(await page.isVisible('#alt'), true);
  assert.equal(await text(page, 'alt'), 'Akhiri pengisian');
  board.after = state(7, { action: '', command: '', alt: '', altCommand: '' });
  await page.click('#alt');
  await waitText(page, 'stTitle', 'Tahap 7');
  assert.equal(await page.isVisible('#primary'), false);
  assert.equal(await page.isVisible('#alt'), false);
  assert.deepEqual(board.posts.map(p => p.query), [{ cmd: 'end' }]);
});

test('a scenario can be tried only where it makes sense', async () => {
  const page = await open();
  const enabled = async () => [await page.isEnabled('[data-cmd=expire]'), await page.isEnabled('[data-cmd=fault]')];
  const expected = n => [n === 1, (n >= 2 && n <= 8) || n === 11];
  for (let n = 0; n < KEYS.length; n++) {
    await show(page, state(n));
    assert.deepEqual(await enabled(), expected(n), KEYS[n]);
  }
  await show(page, state(1));
  board.after = state(10, { title: 'Kedaluwarsa' });
  await page.click('[data-cmd=expire]');
  await waitText(page, 'stTitle', 'Kedaluwarsa');
  assert.deepEqual(board.posts.map(p => p.query), [{ cmd: 'expire' }]);
});

test('a refused or lost button press changes nothing and breaks nothing', async () => {
  const page = await open();
  board.press = 409;
  await page.click('#primary');
  await page.waitForTimeout(300);
  assert.equal(await text(page, 'stTitle'), 'Dispenser siap digunakan');
  board.press = 'drop';
  await page.click('[data-channel=panas]');
  await page.waitForTimeout(300);
  assert.deepEqual(errors, []);
});

/* ── log ─────────────────────────────────────────────────────────── */

test('log messages are shown newest first, as text', async () => {
  const page = await open();
  assert.equal(await page.locator('#lines li').count(), 3);
  assert.equal(await page.locator('#lines img').count(), 0);
  assert.equal(await page.evaluate(() => window.hacked), undefined);
  const first = await page.locator('#lines li').first().textContent();
  assert.match(first, /^\d\d:\d\d:\d\d<img src=x onerror="window.hacked=1">UART$/);
  assert.equal(await page.getAttribute('#lines li:nth-child(2)', 'data-level'), 'WARN');
  assert.equal(await page.getAttribute('#lines li:nth-child(1)', 'data-level'), 'ERROR');
  assert.deepEqual(errors, []);
});

test('only new lines are added, six are shown, a reboot starts over', async () => {
  const page = await open();
  for (let n = 4; n <= 100; n++) board.lines.push([n, n * 1000, 'INFO', 'TX', 'baris ' + n]);
  await page.waitForFunction(() => document.querySelector('#lines li span')?.textContent === 'baris 100');
  assert.equal(await page.locator('#lines li').count(), 6);
  board.lines.push([101, 101000, 'INFO', 'TX', 'terbaru']);
  await page.waitForFunction(() => document.querySelector('#lines li span')?.textContent === 'terbaru');

  board.boot = 2;
  board.lines = [[1, 500, 'INFO', 'SYSTEM', 'boot baru']];
  await page.waitForFunction(() => document.querySelectorAll('#lines li').length === 1);
  assert.equal(await page.locator('#lines time').textContent(), '00:00:00');  // no clock yet: counted from boot
});

test('download saves what the page holds, in order', async () => {
  const page = await open();
  const [download] = await Promise.all([page.waitForEvent('download'), page.click('#download')]);
  assert.match(download.suggestedFilename(), /^fullfill-log-\d{8}-\d{4}\.txt$/);
  const saved = readFileSync(await download.path(), 'utf8').trim().split('\n');
  assert.equal(saved.length, 3);
  assert.match(saved[0], /^\d\d:\d\d:\d\d\tINFO\tSYSTEM\tESP32 boot$/);
  assert.match(saved[2], /\tERROR\tUART\t<img/);
  await page.waitForTimeout(1100);  // the temporary link is released a second later
  assert.deepEqual(errors, []);
});

test('lost lines are announced and the page keeps a limited number', async () => {
  const page = await open();
  board.lost = 7;
  await pollNow(page);
  await page.waitForFunction(() => document.querySelector('#lines').textContent.includes('7 baris terlewat'));
  board.lost = 0;
  for (let n = 4; n <= 700; n++) board.lines.push([n, n * 1000, 'INFO', 'TX', 'baris ' + n]);
  await page.waitForFunction(() => document.querySelector('#lines li span')?.textContent === 'baris 700', null, { timeout: 30000 });
  const [download] = await Promise.all([page.waitForEvent('download'), page.click('#download')]);
  const saved = readFileSync(await download.path(), 'utf8').trim().split('\n');
  assert.equal(saved.length, 500);
  assert.match(saved.at(-1), /baris 700$/);
});

/* ── polling ─────────────────────────────────────────────────────── */

test('a hidden tab stops asking and resumes when shown', async () => {
  const page = await open();
  await page.evaluate(() => {
    Object.defineProperty(document, 'hidden', { configurable: true, get: () => window.away });
    window.away = true;
    document.dispatchEvent(new Event('visibilitychange'));
  });
  await page.waitForTimeout(500);  // let a request that is already out finish
  let asked = 0;
  page.on('request', () => asked++);
  await pollNow(page);
  await page.waitForTimeout(2500);
  assert.equal(asked, 0);
  await page.evaluate(() => { window.away = false; document.dispatchEvent(new Event('visibilitychange')); });
  await page.waitForTimeout(500);
  assert.ok(asked > 0);
});

test('the device page asks for the status only, the water page for the transaction too', async () => {
  const device = await openDevice();
  await waitText(device, 'soc', 'ESP32-S3 · 240 MHz');
  const paths = [];
  device.on('request', q => paths.push(new URL(q.url()).pathname));
  await device.waitForTimeout(2600);
  assert.ok(paths.includes('/status'));
  assert.equal(paths.includes('/tx'), false);
  assert.equal(paths.includes('/logs'), false);
  await device.click('#tab-air');
  await device.waitForTimeout(1500);
  assert.ok(paths.includes('/tx'));
});

/* ── updates ─────────────────────────────────────────────────────── */

const tft = { name: 'screen.tft', mimeType: 'application/octet-stream', buffer: Buffer.alloc(3000) };

test('a firmware file is sent as itself, with the console header', async () => {
  const page = await openDevice();
  assert.equal(await page.isDisabled('.upload[data-kind=firmware]'), true);
  await page.setInputFiles('#firmware', { name: 'a.bin', mimeType: 'application/octet-stream', buffer: Buffer.alloc(5000) });
  assert.match(await page.textContent('label[for=firmware]'), /a\.bin \(0\.00 MB\)/);
  await page.click('.upload[data-kind=firmware]');
  await page.waitForSelector('#foot.ok');
  assert.equal(await text(page, 'pct'), '100%');
  assert.deepEqual(board.posts.map(p => [p.path, p.bytes]), [['/firmware', 5000]]);  // no form around it
});

test('a display file is sent at the board default speed', async () => {
  const page = await openDevice();
  await page.setInputFiles('#tft', tft);
  await page.click('.upload[data-kind=tft]');
  await page.waitForSelector('#foot.ok');
  assert.deepEqual(board.posts[0], { path: '/tft', query: {}, bytes: 3000 });
});

test('a failed upload says why', async () => {
  const page = await openDevice();
  const answers = [[[500, 'Gagal: layar diam'], 'Gagal: layar diam'], [[502, ''], 'Gagal (502)'], ['drop', 'Koneksi putus saat upload.']];
  for (const [answer, message] of answers) {
    board.upload = answer;
    await page.setInputFiles('#tft', tft);
    await page.click('.upload[data-kind=tft]');
    await waitText(page, 'msg', message);
    assert.equal(await page.getAttribute('#foot', 'class'), 'note bad');
    assert.equal(await page.isDisabled('.upload[data-kind=tft]'), false);
  }
});

test('the wrong kind of file is not sent', async () => {
  const page = await openDevice();
  await page.setInputFiles('#firmware', tft);
  await page.click('.upload[data-kind=firmware]');
  assert.equal(await text(page, 'msg'), 'Jenis file tidak cocok.');
  assert.equal(board.posts.length, 0);
  await page.setInputFiles('#firmware', []);
  assert.match(await page.textContent('label[for=firmware]'), /Belum ada file/);
  assert.equal(await page.isDisabled('.upload[data-kind=firmware]'), true);
});

test('during an upload the page is locked and warns before closing', async () => {
  const page = await openDevice();
  const blocked = () => page.evaluate(() => !window.dispatchEvent(new Event('beforeunload', { cancelable: true })));
  assert.equal(await blocked(), false);
  board.upload = 'hold';
  await page.setInputFiles('#tft', tft);
  await page.click('.upload[data-kind=tft]');
  assert.equal(await page.isDisabled('[data-channel=panas]'), true);
  assert.equal(await blocked(), true);
  await page.waitForTimeout(500);  // let a request that is already out finish
  let asked = 0;
  page.on('request', q => { if (q.url().includes('/status')) asked++; });
  await pollNow(page);
  await page.waitForTimeout(300);
  assert.equal(asked, 0);  // the board is busy taking the file
  await page.evaluate(() => document.querySelector('.upload[data-kind=tft]').onclick());  // a second press is ignored
  await page.waitForTimeout(300);
  assert.equal(board.posts.length, 1);
});

/* ── layout, build ───────────────────────────────────────────────── */

test('nothing overflows sideways on phone or desktop, in both themes', async () => {
  for (const width of [360, 390, 768, 1100, 1440]) {
    for (const scheme of ['dark', 'light']) {
      for (const hash of ['', '#device']) {
        const page = await open(width, scheme, { hash });
        await page.waitForTimeout(250);
        assert.equal(await page.evaluate(() => document.documentElement.scrollWidth - innerWidth), 0, `${width} ${scheme} ${hash}`);
      }
    }
  }
});

test('the header the board serves is this page, gzipped', () => {
  execFileSync('python3', [path.join(web, 'build.py')]);
  const header = readFileSync(path.join(web, '..', 'src', 'web_page.h'), 'utf8');
  const bytes = header.slice(header.indexOf('PROGMEM = {') + 11, header.lastIndexOf('}')).split(',').map(Number);
  assert.equal(gunzipSync(Buffer.from(bytes)).toString(), html);
});

// Keep last: it judges what all the tests above made the page run.
test('the tests run every line and function of the page', async () => {
  for (const page of pages.splice(0)) await coverage.add(await page.coverage.stopJSCoverage());
  const { summary } = await coverage.generate();
  for (const metric of ['bytes', 'functions', 'lines']) assert.equal(summary[metric].pct, 100, metric);
  assert.ok(summary.branches.pct >= 98, `branches ${summary.branches.pct}%`);
});
