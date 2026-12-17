// Runs the built console in a real browser against a stand-in for the board.
import { after, before, beforeEach, test } from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import http from 'node:http';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { gunzipSync } from 'node:zlib';
import { chromium } from 'playwright';

const web = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const tmp = mkdtempSync(path.join(tmpdir(), 'console-'));
const htmlFile = path.join(tmp, 'page.html');
execFileSync('python3', [path.join(web, 'build.py'), '--html', htmlFile]);
const html = readFileSync(htmlFile, 'utf8');

const DEVICE = {
  heapFree: 223232, heapTotal: 327680, heapMin: 186368, psramFree: 0, psramTotal: 0,
  appSize: 3342336, sketchSize: 1131072, otaSize: 3342336, flashSize: 16777216,
  chip: 'ESP32-S3', cpuMHz: 240, rssi: -58, fs: { total: 1572864, used: 8192 },
};
let board;
const reset = () => {
  board = {
    boot: 1, mode: 'auto', posts: [],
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
    if (url.pathname === '/') { r.setHeader('content-type', 'text/html; charset=utf-8'); return r.end(html); }
    if (url.pathname === '/status') {
      return json({ model: 'NX8048P050_011R', baud: 9600, online: true, ssid: 'Lab WiFi', ip: '192.168.137.106',
                    button: '', mode: board.mode, uptime: 140, device: { ...DEVICE, ...(board.fs && { fs: board.fs }) } });
    }
    const since = Number(url.searchParams.get('since'));
    const lines = board.lines.filter(l => l[0] >= since).slice(0, 40);
    return json({ boot: board.boot, next: lines.length ? lines.at(-1)[0] + 1 : since, lost: 0, lines });
  }
  if (q.headers['x-fullfill'] !== '1') { r.statusCode = 403; return r.end('Ditolak'); }
  let bytes = 0;
  q.on('data', d => { bytes += d.length; });
  q.on('end', () => {
    board.posts.push({ path: url.pathname, query: Object.fromEntries(url.searchParams), bytes });
    if (url.pathname === '/screen') board.mode = url.searchParams.get('name');
    r.end('Layar sudah diupdate');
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
  server.close();
  rmSync(tmp, { recursive: true, force: true });
});
beforeEach(() => { reset(); errors.length = 0; });

async function open(width = 1176, colorScheme = 'dark') {
  const page = await browser.newPage({ viewport: { width, height: 900 }, colorScheme, acceptDownloads: true });
  page.on('pageerror', e => errors.push(e.message));
  await page.goto(base);
  await page.waitForFunction(() => document.querySelectorAll('#lines .line').length > 0);
  return page;
}
const text = (page, id) => page.textContent('#' + id);
const shownLines = page => page.locator('#lines .line:visible').count();

test('the theme follows the system, can be switched and is remembered', async () => {
  const page = await open(1176, 'light');
  assert.equal(await page.getAttribute('html', 'data-theme'), 'light');
  await page.click('[data-theme-set=dark]');
  await page.reload();
  assert.equal(await page.getAttribute('html', 'data-theme'), 'dark');
  await page.close();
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
  await page.close();
});

test('a data partition that is not mounted shows its size only', async () => {
  board.fs = { total: 1572864, used: null };
  const page = await open();
  assert.equal(await text(page, 'fsFree'), 'N/A');
  assert.equal(await text(page, 'fsOf'), 'dari 1,5 MiB partisi');
  await page.close();
});

test('every id is used once, so scripts and icons find the right element', async () => {
  const page = await open();
  const repeated = await page.$$eval('[id]', all => all.map(e => e.id).filter((id, i, ids) => ids.indexOf(id) !== i));
  assert.deepEqual(repeated, []);
  assert.equal(await page.$$eval('use', uses => uses.every(u => document.querySelector(u.getAttribute('href'))?.childElementCount > 0)), true);
  await page.close();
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
  await page.close();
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
  await page.close();
});

test('download saves the lines of the chosen level', async () => {
  const page = await open();
  await page.click('button[data-level=ERROR]');
  const [download] = await Promise.all([page.waitForEvent('download'), page.click('#download')]);
  assert.match(download.suggestedFilename(), /^fullfill-log-\d{8}-\d{4}\.txt$/);
  const saved = readFileSync(await download.path(), 'utf8').trim().split('\n');
  assert.equal(saved.length, 1);
  assert.match(saved[0], /^00:01:22\tERROR\tUART\t/);
  await page.close();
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
  assert.deepEqual([firmware.path, firmware.query.size], ['/firmware', '5000']);
  assert.ok(firmware.bytes > 5000);
  await page.close();
});

test('nothing overflows sideways on phone or desktop, in both themes', async () => {
  for (const width of [360, 390, 768, 1176]) {
    for (const scheme of ['dark', 'light']) {
      const page = await open(width, scheme);
      assert.equal(await page.evaluate(() => document.documentElement.scrollWidth - innerWidth), 0, `${width} ${scheme}`);
      await page.close();
    }
  }
});

test('the header the board serves is this page, gzipped', () => {
  execFileSync('python3', [path.join(web, 'build.py')]);
  const header = readFileSync(path.join(web, '..', 'src', 'web_page.h'), 'utf8');
  const bytes = header.slice(header.indexOf('PROGMEM = {') + 11, header.lastIndexOf('}')).split(',').map(Number);
  assert.equal(gunzipSync(Buffer.from(bytes)).toString(), html);
});
