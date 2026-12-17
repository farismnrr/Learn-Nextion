#pragma once
#include <Arduino.h>

// Device console, following the fullfill_device_console design. Self-contained on
// purpose: in access-point mode there is no internet for fonts or libraries.
const char WEB_PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="id"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>FullFill Device Console</title>
<link rel="icon" href="data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='42 18 24 30'%3E%3Cpath d='M54 19C51 24 44 30 44 36a10 10 0 0 0 20 0C64 30 57 24 54 19Z' fill='none' stroke='%2340D99A' stroke-width='2.5'/%3E%3C/svg%3E">
<style>
:root{--bg:#0D0E10;--card:#131517;--raised:#1B1E21;--line:#282B2F;--text:#F4F5F6;--muted:#9A9FA7;--green:#40D99A;--amber:#E6BA6B;--coral:#E46D70;--mono:"DejaVu Sans Mono",ui-monospace,Consolas,monospace}
*{box-sizing:border-box;margin:0;padding:0}
body{background:var(--bg);color:var(--text);font:13px/1.45 Inter,system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
svg.i{width:18px;height:18px;flex:none;fill:none;stroke:currentColor;stroke-width:1.6;stroke-linecap:round;stroke-linejoin:round}
header{display:flex;align-items:center;gap:22px;height:64px;padding:0 40px;border-bottom:1px solid var(--line)}
.brand{display:flex;align-items:center;gap:9px;font-size:21px;font-weight:600}
.brand svg{width:24px;height:30px;fill:none;stroke:var(--green);stroke-width:1.7}
.crumb{color:var(--muted)}
.net{margin-left:auto;display:flex;align-items:center;gap:9px;font-weight:500}
.dot{width:8px;height:8px;border-radius:50%;background:var(--muted)}
main{max-width:1040px;margin:0 auto;padding:18px 20px 20px}
.title{display:flex;justify-content:space-between;align-items:center;gap:12px}
h1{font-size:29px;font-weight:600;letter-spacing:-.01em}
h2{font-size:18px;font-weight:600;margin-top:24px}
h3{font-size:17px;font-weight:600}
.sub{color:var(--muted)}
.ip{font-family:var(--mono);color:var(--muted)}
.card{background:var(--card);border:1px solid var(--line);border-radius:10px;margin-top:14px}
.card>.head{padding:13px 22px;border-bottom:1px solid var(--line);font-size:15px;font-weight:600}
.stats{display:grid;grid-template-columns:repeat(4,1fr);padding:16px 0 18px}
.stat{padding:0 22px;min-width:0}.stat+.stat{border-left:1px solid var(--line)}
.label{display:flex;align-items:center;gap:9px;color:var(--muted);font-size:12px}
.value{font-size:16px;font-weight:500;margin-top:12px;overflow-wrap:anywhere}
.value.mono{font-family:var(--mono)}
.note{font:12px var(--mono);color:var(--muted);margin-top:3px;min-height:17px}
button{font:inherit;color:var(--text);cursor:pointer;background:var(--raised);border:1px solid var(--line);border-radius:7px}
button:hover:not(:disabled){border-color:#3A3F45}
button:disabled,select:disabled,input:disabled+.file{opacity:.45;cursor:default}
:focus-visible,input:focus-visible+.file{outline:2px solid var(--green);outline-offset:2px}
.demo{display:grid;grid-template-columns:repeat(6,1fr);gap:8px;padding:9px 11px 11px}
.demo button{height:39px;display:flex;align-items:center;justify-content:center;gap:8px;font-weight:500}
.demo button[aria-pressed=true]{background:#20362E;border-color:#416B57;color:var(--green);font-weight:600}
.updates{display:grid;grid-template-columns:1fr 1fr;gap:16px}
.updates .card{padding:19px;display:flex;flex-direction:column}
.cardtitle{display:flex;align-items:center;gap:12px}.cardtitle svg{width:23px;height:23px}
.cardtitle span{margin-left:auto;font:12px var(--mono);color:var(--muted)}
.updates .sub{margin-top:5px}
.field{font-size:12px;font-weight:500;margin:16px 0 4px}
input[type=file]{position:absolute;opacity:0;width:1px;height:1px}
.file{display:flex;align-items:center;gap:8px;height:43px;padding:0 4px 0 12px;background:var(--bg);border:1px solid var(--line);border-radius:6px;cursor:pointer;color:var(--muted)}
.file .name{flex:1;overflow:hidden;white-space:nowrap;text-overflow:ellipsis}
.file.on .name{color:var(--text)}
.file b{font-size:12px;font-weight:500;color:var(--text);background:var(--raised);border:1px solid var(--line);border-radius:5px;padding:6px 24px}
.actions{display:flex;justify-content:space-between;align-items:flex-end;gap:12px;margin-top:14px;min-height:58px;flex:1}
.actions label{display:block;color:var(--muted);font-size:12px;margin-bottom:5px}
.actions .fmt{color:var(--muted);font-size:12px;padding-bottom:10px}
select{appearance:none;width:145px;height:39px;padding:0 32px 0 12px;color:var(--text);font:13px var(--mono);border:1px solid var(--line);border-radius:6px;cursor:pointer;background:var(--bg) url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='15' height='15' viewBox='0 0 24 24' fill='none' stroke='%239A9FA7' stroke-width='1.8'%3E%3Cpath d='m7 10 5 5 5-5'/%3E%3C/svg%3E") no-repeat right 10px center}
.upload{display:flex;align-items:center;gap:12px;width:132px;height:39px;padding:0 13px;background:#E9ECEB;color:#202423;border:0;border-radius:6px;font-weight:600}
.upload:disabled{background:#3A3E40;color:#9A9FA7;opacity:1}
.bar{height:4px;background:var(--line);border-radius:2px;margin-top:18px;overflow:hidden}
.bar i{display:block;height:100%;width:0;background:var(--green);transition:width .2s}
.foot{display:flex;align-items:center;gap:8px;margin-top:10px;color:var(--muted);font-size:12px}
.foot svg{width:15px;height:15px}.foot .pct{margin-left:auto;font-family:var(--mono)}
.foot.ok{color:var(--green)}.foot.bad{color:var(--coral)}
@media(max-width:760px){
header{padding:0 20px;gap:16px}.net{gap:0}.net span{font-size:0}
h1{font-size:24px}.ip{display:none}
.stats{grid-template-columns:1fr;padding:0 16px 6px}
.stat{display:grid;grid-template-columns:1fr auto;column-gap:12px;padding:12px 0;text-align:right}
.stat+.stat{border-left:0;border-top:1px solid var(--line)}
.stat .label{grid-row:span 2;align-self:start;text-align:left}.value{margin-top:0;font-size:13px}.note{min-height:0}
.demo{grid-template-columns:repeat(3,1fr)}
.updates{grid-template-columns:1fr;gap:0}
}
</style></head><body>
<svg style="display:none">
<symbol id="screen" viewBox="0 0 24 24"><rect x="3" y="4" width="18" height="13" rx="2"/><path d="M8 21h8m-4-4v4"/></symbol>
<symbol id="wifi" viewBox="0 0 24 24"><path d="M3 9a14 14 0 0 1 18 0M6 13a9 9 0 0 1 12 0m-9 4a4.5 4.5 0 0 1 6 0"/><circle cx="12" cy="20" r=".7"/></symbol>
<symbol id="push" viewBox="0 0 24 24"><rect x="4" y="8" width="16" height="12" rx="3"/><path d="M8 8V5h8v3"/></symbol>
<symbol id="clock" viewBox="0 0 24 24"><circle cx="12" cy="12" r="9"/><path d="M12 7v5l3 2"/></symbol>
<symbol id="loop" viewBox="0 0 24 24"><path d="M20 11a8 8 0 1 0-2 6m2-12v6h-6"/></symbol>
<symbol id="doc" viewBox="0 0 24 24"><path d="M6 3h8l4 4v14H6zM14 3v5h4"/></symbol>
<symbol id="up" viewBox="0 0 24 24"><path d="M12 16V4m-5 5 5-5 5 5M4 16v3a1 1 0 0 0 1 1h14a1 1 0 0 0 1-1v-3"/></symbol>
<symbol id="chip" viewBox="0 0 24 24"><rect x="6" y="6" width="12" height="12" rx="2"/><path d="M9 3v3m6-3v3M9 18v3m6-3v3M3 9h3m-3 6h3m12-6h3m-3 6h3"/><rect x="10" y="10" width="4" height="4" rx=".5"/></symbol>
<symbol id="info" viewBox="0 0 24 24"><circle cx="12" cy="12" r="9"/><path d="M12 11v5m0-8v.5"/></symbol>
</svg>
<header>
<div class="brand"><svg viewBox="42 18 24 30"><path d="M54 19C51 24 44 30 44 36a10 10 0 0 0 20 0C64 30 57 24 54 19Z"/><path d="M48 37q6-5 12 0"/></svg>fullfill</div>
<div class="crumb">/ Device console</div>
<div class="net" role="status"><i class="dot" id="dot"></i><span id="net">Menghubungkan…</span></div>
</header>
<main>
<div class="title"><div><h1>Manajemen perangkat</h1><p class="sub">Pantau koneksi, uji layar, dan perbarui perangkat.</p></div><span class="ip" id="ip"></span></div>

<section class="card"><div class="head">Status perangkat</div><div class="stats">
<div class="stat"><div class="label"><svg class="i"><use href="#screen"/></svg>Layar</div><div class="value mono" id="model">—</div><div class="note" id="baudnow"></div></div>
<div class="stat"><div class="label"><svg class="i"><use href="#wifi"/></svg>Wi-Fi</div><div class="value" id="ssid">—</div><div class="note" id="ip2"></div></div>
<div class="stat"><div class="label"><svg class="i"><use href="#push"/></svg>Tombol</div><div class="value" id="button">—</div><div class="note"></div></div>
<div class="stat"><div class="label"><svg class="i"><use href="#clock"/></svg>Uptime</div><div class="value" id="uptime">—</div><div class="note"></div></div>
</div></section>

<h2>Layar demo</h2><p class="sub">Pilih state untuk menguji tampilan Nextion.</p>
<div class="card demo">
<button data-screen="auto" aria-pressed="false"><svg class="i"><use href="#loop"/></svg>Auto</button>
<button data-screen="ready" aria-pressed="false">Ready</button>
<button data-screen="quota" aria-pressed="false">Kuota</button>
<button data-screen="fill" aria-pressed="false">Mengalir</button>
<button data-screen="confirm" aria-pressed="false">Konfirmasi</button>
<button data-screen="offline" aria-pressed="false">Gangguan</button>
</div>

<h2>Pembaruan perangkat</h2><p class="sub">Pilih file lokal sesuai target pembaruan.</p>
<div class="updates">
<section class="card">
<div class="cardtitle"><svg class="i"><use href="#screen"/></svg><h3>Layar Nextion</h3><span>.tft</span></div>
<p class="sub">Ganti antarmuka yang tersimpan pada layar.</p>
<p class="field">File .tft</p>
<input type="file" id="tft" accept=".tft">
<label class="file" for="tft"><svg class="i"><use href="#doc"/></svg><span class="name">Belum ada file dipilih</span><b>Pilih file</b></label>
<div class="actions">
<div><label for="baud">Baud rate upload</label><select id="baud"><option selected>512000</option><option>921600</option><option>230400</option><option>115200</option></select></div>
<button class="upload" data-kind="tft" disabled><svg class="i"><use href="#up"/></svg>Upload</button>
</div></section>
<section class="card">
<div class="cardtitle"><svg class="i"><use href="#chip"/></svg><h3>Firmware ESP32</h3><span>.bin</span></div>
<p class="sub">Perbarui firmware pada perangkat ESP32.</p>
<p class="field">File .bin</p>
<input type="file" id="firmware" accept=".bin">
<label class="file" for="firmware"><svg class="i"><use href="#doc"/></svg><span class="name">Belum ada file dipilih</span><b>Pilih file</b></label>
<div class="actions"><span class="fmt">Format: BIN</span><button class="upload" data-kind="firmware" disabled><svg class="i"><use href="#up"/></svg>Upload</button></div>
</section>
</div>
<div class="bar" role="progressbar" aria-label="Progres upload" aria-valuemin="0" aria-valuemax="100"><i id="fill"></i></div>
<div class="foot" id="foot" aria-live="polite"><svg class="i"><use href="#info"/></svg><span id="msg">Jangan cabut daya selama upload.</span><span class="pct" id="pct">0%</span></div>
</main>
<script>
const $=id=>document.getElementById(id), all=q=>[...document.querySelectorAll(q)];
let busy=false;

function net(color,text){$('dot').style.background=`var(--${color})`;$('net').textContent=text}

async function status(){
  if(busy)return;
  try{
    const r=await fetch('/status',{cache:'no-store',signal:AbortSignal.timeout(6000)});
    if(!r.ok)throw 0;
    const s=await r.json();
    $('model').textContent=s.model||'Tidak terdeteksi';
    $('baudnow').textContent=s.model?s.baud+' baud':'cek kabel dan daya';
    $('ssid').textContent=s.online?s.ssid:'Hotspot FullFill-S3';
    $('ip').textContent=$('ip2').textContent=s.ip;
    $('button').textContent=s.button||'—';
    const t=s.uptime;
    $('uptime').textContent=t<600?t+' s':t<3600?Math.floor(t/60)+' mnt':Math.floor(t/3600)+' j '+Math.floor(t%3600/60)+' mnt';
    all('[data-screen]').forEach(b=>b.setAttribute('aria-pressed',b.dataset.screen===s.mode));
    s.online?net('green','Wi-Fi terhubung'):net('amber','Mode hotspot');
  }catch(e){net('coral','Perangkat tidak terjangkau')}
}

all('[data-screen]').forEach(b=>b.onclick=async()=>{
  try{await fetch('/screen?name='+b.dataset.screen,{method:'POST'})}catch(e){}
  status();
});

function lock(on){
  busy=on;
  all('[data-screen],select,input[type=file]').forEach(e=>e.disabled=on);
  all('.upload').forEach(b=>b.disabled=on||!$(b.dataset.kind).files.length);
}

function progress(percent){
  $('fill').style.width=percent+'%';$('pct').textContent=percent+'%';
  $('fill').parentElement.setAttribute('aria-valuenow',percent);
}

function result(text,kind){$('msg').textContent=text;$('foot').className='foot '+(kind||'')}

all('input[type=file]').forEach(input=>input.onchange=()=>{
  const label=document.querySelector(`label[for=${input.id}]`), file=input.files[0];
  label.classList.toggle('on',!!file);
  label.querySelector('.name').textContent=file?`${file.name} (${(file.size/1048576).toFixed(2)} MB)`:'Belum ada file dipilih';
  progress(0);result('Jangan cabut daya selama upload.');
  lock(false);
});

all('.upload').forEach(button=>button.onclick=()=>{
  const kind=button.dataset.kind, file=$(kind).files[0];
  if(!file||busy)return;
  if(!file.name.toLowerCase().endsWith(kind==='tft'?'.tft':'.bin'))return result('Jenis file tidak cocok.','bad');
  const x=new XMLHttpRequest(), data=new FormData();
  data.append('file',file);
  lock(true);progress(0);result('Mengirim file… jangan cabut daya.');
  // Bytes sent is not bytes written, so hold at 99% until the device confirms.
  x.upload.onprogress=e=>{if(e.lengthComputable)progress(Math.min(99,Math.floor(100*e.loaded/e.total)))};
  x.onload=()=>{
    lock(false);
    if(x.status===200){progress(100);result(x.responseText,'ok')}else result(x.responseText||'Gagal ('+x.status+')','bad');
    status();
  };
  x.onerror=()=>{lock(false);result('Koneksi putus saat upload.','bad')};
  x.open('POST',kind==='tft'?`/tft?size=${file.size}&baud=${$('baud').value}`:'/firmware');
  x.send(data);
});

onbeforeunload=e=>{if(busy)e.preventDefault()};
status();setInterval(status,2000);
</script></body></html>)HTML";
