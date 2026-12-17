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
let board;
const reset = () => {
  board = {
    boot: 1, mode: 'auto', posts: [], polls: 0, lost: 0,
    status: {},           // fields that replace the normal answer
    statusCode: 200, logsCode: 200,
    upload: [200, 'Layar sudah diupdate'],  // or 'drop' to cut the connection, 'hold' to never answer
    screen: 'ok',         // or 'drop'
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
    r.statusCode = board.logsCode;
    const since = Number(url.searchParams.get('since'));
    const lines = board.lines.filter(l => l[0] >= since).slice(0, 40);
    return json({ boot: board.boot, next: lines.length ? lines.at(-1)[0] + 1 : since, lost: board.lost, lines });
  }
  if (q.headers['x-fullfill'] !== '1') { r.statusCode = 403; return r.end('Ditolak'); }
  if (url.pathname === '/screen' && board.screen === 'drop') return q.socket.destroy();
  let bytes = 0;
  q.on('data', d => { bytes += d.length; });
  q.on('end', () => {
    board.posts.push({ path: url.pathname, query: Object.fromEntries(url.searchParams), bytes });
    if (url.pathname === '/screen') { board.mode = url.searchParams.get('name'); return r.end('ok'); }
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
  for (const page of pages.splice(0)) {
    await coverage.add(await page.coverage.stopJSCoverage());
    }
});

async function open(width = 1176, colorScheme = 'dark', { prepare, waitForLog = true } = {}) {
  const page = await browser.newPage({ viewport: { width, height: 900 }, colorScheme, acceptDownloads: true });
  page.on('pageerror', e => errors.push(e.message));
  if (prepare) await page.addInitScript(prepare);
  await page.coverage.startJSCoverage({ resetOnNavigation: false });
  pages.push(page);
  await page.goto(base);
  if (waitForLog) await page.waitForFunction(() => document.querySelectorAll('#lines .line').length > 0);
  return page;
}
const waitText = (page, id, wanted) =>
  page.waitForFunction(([i, w]) => document.getElementById(i).textContent === w, [id, wanted]);
// Makes the page poll now instead of in two seconds.
const pollNow = page => page.evaluate(() => poll());
const text = (page, id) => page.textContent('#' + id);
const shownLines = page => page.locator('#lines .line:visible').count();

test('the theme follows the system, can be switched and is remembered', async () => {
  const page = await open(1176, 'light');
  assert.equal(await page.getAttribute('html', 'data-theme'), 'light');
  await page.click('[data-theme-set=dark]');
  await page.reload();
  assert.equal(await page.getAttribute('html', 'data-theme'), 'dark');
});

test('device figures are shown', async () => {
  const page = await open();
  assert.equal(await text(page, 'ramFree'), '218 KiB');
  assert.equal(await text(page, 'ramOf'), 'dari 320 KiB heap internal');
  assert.equal(await text(page, 'appFree'), '2,1 MiB');
  assert.equal(await text(page, 'fsFree'), '1,5 MiB');
  assert.equal(await text(page, 'fsOf'), 'dari 1,5 MiB volume');
  assert.equal(await text(page, 'fsNote'), 'Terpakai: 8 KiB');
  assert.equal(await text(page, 'soc'), 'ESP32-S3');
  assert.equal(await text(page, 'cpu'), '240 MHz');
  assert.equal(await text(page, 'flash'), '16 MiB');
  assert.equal(await text(page, 'rssi'), '-58 dBm');
  assert.equal(await page.getAttribute('#ramBar >> xpath=..', 'aria-valuenow'), '68');
});

test('a data partition that is not mounted shows its size only', async () => {
  board.fs = { total: 1572864, used: null };
  const page = await open();
  assert.equal(await text(page, 'fsFree'), 'N/A');
  assert.equal(await text(page, 'fsOf'), 'dari 1,5 MiB partisi');
});

test('every id is used once, so scripts and icons find the right element', async () => {
  const page = await open();
  const repeated = await page.$$eval('[id]', all => all.map(e => e.id).filter((id, i, ids) => ids.indexOf(id) !== i));
  assert.deepEqual(repeated, []);
  assert.equal(await page.$$eval('use', uses => uses.every(u => document.querySelector(u.getAttribute('href'))?.childElementCount > 0)), true);
});

test('log messages are shown as text and can be filtered', async () => {
  const page = await open();
  assert.equal(await shownLines(page), 3);
  assert.equal(await page.locator('#lines img').count(), 0);
  assert.equal(await page.evaluate(() => window.hacked), undefined);
  assert.match(await page.locator('#lines .line').last().textContent(), /00:01:22ERRORUART<img/);
  await page.click('button[data-level=WARN]');
  assert.equal(await shownLines(page), 1);
  assert.equal(await text(page, 'logcount'), '1 baris · Ring buffer');
  assert.deepEqual(errors, []);
});

test('only new lines are added, follow keeps the newest in view, a reboot starts over', async () => {
  const page = await open();
  for (let n = 4; n <= 100; n++) board.lines.push([n, n * 1000, 'INFO', 'DEMO', 'baris ' + n]);
  await page.waitForFunction(() => document.querySelectorAll('#lines .line').length === 100);
  const atEnd = () => page.$eval('#log', l => l.scrollHeight - l.scrollTop - l.clientHeight < 2);
  assert.equal(await atEnd(), true);
  await page.click('#follow');
  assert.equal(await text(page, 'follow'), 'Ikuti: mati');
  await page.$eval('#log', l => { l.scrollTop = 0; });
  board.lines.push([101, 101000, 'INFO', 'DEMO', 'terbaru']);
  await page.waitForFunction(() => document.querySelectorAll('#lines .line').length === 101);
  assert.equal(await page.$eval('#log', l => l.scrollTop), 0);

  board.boot = 2;
  board.lines = [[1, 500, 'INFO', 'SYSTEM', 'boot baru']];
  await page.waitForFunction(() => document.querySelectorAll('#lines .line').length === 1);
});

test('download saves the lines of the chosen level', async () => {
  const page = await open();
  await page.click('button[data-level=ERROR]');
  const [download] = await Promise.all([page.waitForEvent('download'), page.click('#download')]);
  assert.match(download.suggestedFilename(), /^fullfill-log-\d{8}-\d{4}\.txt$/);
  const saved = readFileSync(await download.path(), 'utf8').trim().split('\n');
  assert.equal(saved.length, 1);
  assert.match(saved[0], /^00:01:22\tERROR\tUART\t/);
  await page.waitForTimeout(1100);  // the temporary link is released a second later
  assert.deepEqual(errors, []);
});

test('screen buttons and uploads send the console header', async () => {
  const page = await open();
  await page.click('[data-screen=quota]');
  await page.waitForSelector('[data-screen=quota][aria-pressed=true]');
  assert.equal(await page.isDisabled('.upload[data-kind=firmware]'), true);
  await page.setInputFiles('#firmware', { name: 'a.bin', mimeType: 'application/octet-stream', buffer: Buffer.alloc(5000) });
  await page.click('.upload[data-kind=firmware]');
  await page.waitForSelector('#foot.ok');
  assert.equal(await text(page, 'pct'), '100%');
  const [screen, firmware] = board.posts;
  assert.equal(screen.query.name, 'quota');
  assert.deepEqual([firmware.path, firmware.bytes], ['/firmware', 5000]);  // the file itself, no form around it
});

test('nothing overflows sideways on phone or desktop, in both themes', async () => {
  for (const width of [360, 390, 768, 1176]) {
    for (const scheme of ['dark', 'light']) {
      const page = await open(width, scheme);
      assert.equal(await page.evaluate(() => document.documentElement.scrollWidth - innerWidth), 0, `${width} ${scheme}`);
        }
  }
});

test('the meters cope with a board that cannot tell everything', async () => {
  const page = await open();
  board.status = {
    model: '', online: false, button: 'Ya', uptime: 700,
    device: { ...DEVICE, psramTotal: 8388608, psramFree: 8000000, flashSize: 0, rssi: null, fs: null },
  };
  await pollNow(page);
  assert.equal(await text(page, 'model'), 'Tidak terdeteksi');
  assert.equal(await text(page, 'baudnow'), 'cek kabel dan daya');
  assert.equal(await text(page, 'ssid'), 'Hotspot FullFill-S3');
  assert.equal(await text(page, 'net'), 'Mode hotspot');
  assert.equal(await text(page, 'button'), 'Ya');
  assert.equal(await text(page, 'uptime'), '11 mnt');
  assert.match(await text(page, 'ramNote'), /· PSRAM 7,6 MiB$/);
  assert.equal(await text(page, 'flash'), 'N/A');
  assert.equal(await text(page, 'rssi'), '—');
  assert.equal(await text(page, 'fsOf'), 'tidak ada');
  board.status = { uptime: 7500, device: undefined };
  await pollNow(page);
  assert.equal(await text(page, 'uptime'), '2 j 5 mnt');
});

test('a board that does not answer is shown as unreachable', async () => {
  const page = await open();
  board.statusCode = 500;
  await pollNow(page);
  assert.equal(await text(page, 'net'), 'Tidak terjangkau');
  board.statusCode = 200;
  board.logsCode = 500;  // the log alone failing changes nothing on screen
  await pollNow(page);
  assert.equal(await text(page, 'net'), 'Terhubung');
  assert.equal(await shownLines(page), 3);
  assert.deepEqual(errors, []);
});

test('lost lines are announced and the page keeps a limited number', async () => {
  const page = await open();
  board.lost = 7;
  await pollNow(page);
  assert.match(await page.textContent('#lines'), /7 baris terlewat/);
  board.lost = 0;
  for (let n = 4; n <= 700; n++) board.lines.push([n, n * 1000, 'INFO', 'DEMO', 'baris ' + n]);
  await page.waitForFunction(() => document.querySelector('#lines').lastChild?.textContent.endsWith('baris 700'), null, { timeout: 20000 });
  assert.equal(await page.locator('#lines .line').count(), 500);
  await page.click('#follow');
  await page.click('#follow');
  assert.equal(await text(page, 'follow'), 'Ikuti: aktif');
});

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

test('a screen button survives a dropped connection', async () => {
  const page = await open();
  board.screen = 'drop';
  await page.click('[data-screen=fill]');
  await page.waitForTimeout(300);
  assert.deepEqual(errors, []);
});

const tft = { name: 'screen.tft', mimeType: 'application/octet-stream', buffer: Buffer.alloc(3000) };

test('a display file is sent at the chosen speed', async () => {
  const page = await open();
  await page.selectOption('#baud', '115200');
  await page.setInputFiles('#tft', tft);
  await page.click('.upload[data-kind=tft]');
  await page.waitForSelector('#foot.ok');
  assert.deepEqual(board.posts[0], { path: '/tft', query: { baud: '115200' }, bytes: 3000 });
});

test('a failed upload says why', async () => {
  const page = await open();
  const answers = [[[500, 'Gagal: layar diam'], 'Gagal: layar diam'], [[502, ''], 'Gagal (502)'], ['drop', 'Koneksi putus saat upload.']];
  for (const [answer, message] of answers) {
    board.upload = answer;
    await page.setInputFiles('#tft', tft);
    await page.click('.upload[data-kind=tft]');
    await waitText(page, 'msg', message);
    assert.equal(await page.getAttribute('#foot', 'class'), 'foot bad');
    assert.equal(await page.isDisabled('.upload[data-kind=tft]'), false);
  }
});

test('the wrong kind of file is not sent', async () => {
  const page = await open();
  await page.setInputFiles('#firmware', tft);
  await page.click('.upload[data-kind=firmware]');
  assert.equal(await text(page, 'msg'), 'Jenis file tidak cocok.');
  assert.equal(board.posts.length, 0);
  await page.setInputFiles('#firmware', []);
  assert.match(await page.textContent('label[for=firmware]'), /Belum ada file/);
  assert.equal(await page.isDisabled('.upload[data-kind=firmware]'), true);
});

test('during an upload the page is locked and warns before closing', async () => {
  const page = await open();
  const blocked = () => page.evaluate(() => !window.dispatchEvent(new Event('beforeunload', { cancelable: true })));
  assert.equal(await blocked(), false);
  board.upload = 'hold';
  await page.setInputFiles('#tft', tft);
  await page.click('.upload[data-kind=tft]');
  assert.equal(await page.isDisabled('[data-screen=quota]'), true);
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

test('a browser that refuses storage still switches themes', async () => {
  const page = await open(1176, 'dark', {
    prepare: () => Object.defineProperty(window, 'localStorage', { get() { throw new Error('denied'); } }),
  });
  await page.click('[data-theme-set=light]');
  assert.equal(await page.getAttribute('html', 'data-theme'), 'light');
  assert.deepEqual(errors, []);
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
