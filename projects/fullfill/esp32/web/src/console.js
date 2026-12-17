const $=id=>document.getElementById(id), all=q=>[...document.querySelectorAll(q)];
const KEEP=500;                      // log lines the page holds; the board holds 128
const POST={method:'POST',headers:{'X-FullFill':'1'}};
let busy=false, follow=true, since=0, boot=null;

function setTheme(name){
  document.documentElement.dataset.theme=name;
  all('[data-theme-set]').forEach(b=>b.setAttribute('aria-pressed',b.dataset.themeSet===name));
}
all('[data-theme-set]').forEach(b=>b.onclick=()=>{
  setTheme(b.dataset.themeSet);
  try{localStorage.setItem('fullfill-theme',b.dataset.themeSet)}catch(e){}
});
setTheme(document.documentElement.dataset.theme);

function net(color,text){$('netbox').style.color=`var(--${color})`;$('net').textContent=text}

async function get(path){
  const r=await fetch(path,{cache:'no-store',signal:AbortSignal.timeout(6000)});
  if(!r.ok)throw new Error(r.status);
  return r.json();
}

/* ── status and device figures ─────────────────────────────────────── */
const decimal=(n,digits)=>n.toLocaleString('id-ID',{minimumFractionDigits:digits,maximumFractionDigits:digits});
const kib=n=>decimal(n/1024,0)+' KiB', mib=n=>decimal(n/1048576,1)+' MiB';

// A meter shows what is free; without a total there is nothing to measure.
function meter(id,free,total,format,of,note){
  const percent=total?Math.round(100*free/total):0;
  $(id+'Free').textContent=total?format(free):'N/A';
  $(id+'Of').textContent=of;
  $(id+'Note').textContent=note;
  $(id+'Bar').style.width=percent+'%';
  $(id+'Bar').parentElement.setAttribute('aria-valuenow',percent);
}

function device(d){
  meter('ram',d.heapFree,d.heapTotal,kib,`dari ${kib(d.heapTotal)} heap internal`,
        `Minimum bebas: ${kib(d.heapMin)}`+(d.psramTotal?` · PSRAM ${mib(d.psramFree)}`:''));
  meter('app',d.appSize-d.sketchSize,d.appSize,mib,`dari ${mib(d.appSize)} partisi`,`Firmware: ${mib(d.sketchSize)}`);
  if(!d.fs)meter('fs',0,0,mib,'tidak ada','Tanpa partisi data');
  else if(d.fs.used===null)meter('fs',0,0,mib,`dari ${mib(d.fs.total)} partisi`,'Berisi data lain, tidak disentuh');
  else meter('fs',d.fs.total-d.fs.used,d.fs.total,mib,`dari ${mib(d.fs.total)} volume`,`Terpakai: ${kib(d.fs.used)}`);
  $('soc').textContent=d.chip;
  $('cpu').textContent=d.cpuMHz+' MHz';
  $('flash').textContent=d.flashSize?decimal(d.flashSize/1048576,0)+' MiB':'N/A';
  $('rssi').textContent=d.rssi===null?'—':d.rssi+' dBm';
}

async function status(){
  try{
    const s=await get('/status');
    $('model').textContent=s.model||'Tidak terdeteksi';
    $('baudnow').textContent=s.model?s.baud+' baud':'cek kabel dan daya';
    $('ssid').textContent=s.online?s.ssid:'Hotspot FullFill-S3';
    $('ip').textContent=$('ip2').textContent=s.ip;
    $('button').textContent=s.button||'—';
    const t=s.uptime;
    $('uptime').textContent=t<600?t+' s':t<3600?Math.floor(t/60)+' mnt':Math.floor(t/3600)+' j '+Math.floor(t%3600/60)+' mnt';
    all('[data-screen]').forEach(b=>b.setAttribute('aria-pressed',b.dataset.screen===s.mode));
    if(s.device)device(s.device);
    s.online?net('primary','Terhubung'):net('amber','Mode hotspot');
    return true;
  }catch(e){net('coral','Tidak terjangkau');return false}
}

/* ── log ───────────────────────────────────────────────────────────── */
const two=n=>String(n).padStart(2,'0');
const clock=ms=>{const s=Math.floor(ms/1000);return `${two(Math.floor(s/3600))}:${two(Math.floor(s/60)%60)}:${two(s%60)}`};
const visible=()=>all('#lines .line').filter(l=>$('log').dataset.filter==='ALL'||l.dataset.level===$('log').dataset.filter);

// Text only: a message may hold anything, such as a Wi-Fi name.
function addLine(time,level,source,message){
  const line=document.createElement('div');
  line.className='line';line.dataset.level=level;
  for(const [tag,text] of [['span',time],['b',level],['span',source],['span',message]]){
    const cell=document.createElement(tag);cell.textContent=text;line.append(cell);
  }
  $('lines').append(line);
  while($('lines').childElementCount>KEEP)$('lines').firstChild.remove();
}

function showLog(){
  $('logcount').textContent=visible().length+' baris · Ring buffer';
  if(follow)$('log').scrollTop=$('log').scrollHeight;
}

async function logs(){
  try{
    for(let page=0;page<4;page++){
      const r=await get('/logs?since='+since);
      if(boot!==null&&r.boot!==boot){boot=r.boot;since=0;$('lines').replaceChildren();continue}
      boot=r.boot;
      if(r.lost)addLine('—','WARN','CONSOLE',`${r.lost} baris terlewat`);
      for(const [,ms,level,source,message] of r.lines)addLine(clock(ms),level,source,message);
      since=r.next;
      if(r.lines.length<40)break;
    }
    showLog();
  }catch(e){}   // status() already says the board is unreachable
}

all('[data-level]').filter(e=>e.tagName==='BUTTON').forEach(b=>b.onclick=()=>{
  $('log').dataset.filter=b.dataset.level;
  all('.chips button').forEach(c=>c.setAttribute('aria-pressed',c===b));
  showLog();
});
$('follow').onclick=()=>{
  follow=!follow;
  $('follow').setAttribute('aria-pressed',follow);
  $('follow').textContent=follow?'Ikuti: aktif':'Ikuti: mati';
  showLog();
};
$('download').onclick=()=>{
  const text=visible().map(l=>[...l.children].map(c=>c.textContent).join('\t')).join('\n')+'\n';
  const link=document.createElement('a'), now=new Date();
  link.href=URL.createObjectURL(new Blob([text],{type:'text/plain'}));
  link.download=`fullfill-log-${now.getFullYear()}${two(now.getMonth()+1)}${two(now.getDate())}-${two(now.getHours())}${two(now.getMinutes())}.txt`;
  link.click();
  setTimeout(()=>URL.revokeObjectURL(link.href),1000);
};

/* ── polling ───────────────────────────────────────────────────────── */
// One request at a time, and none during an upload or in a hidden tab: the board
// serves one client at a time and the link may be weak.
let timer;
async function poll(){
  clearTimeout(timer);
  if(!busy&&!document.hidden&&await status())await logs();
  clearTimeout(timer);
  timer=setTimeout(poll,2000);
}
document.addEventListener('visibilitychange',()=>{if(!document.hidden)poll()});

all('[data-screen]').forEach(b=>b.onclick=async()=>{
  try{await fetch('/screen?name='+b.dataset.screen,POST)}catch(e){}
  poll();
});

/* ── updates ───────────────────────────────────────────────────────── */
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
  label.querySelector('.name').textContent=file?`${file.name} (${(file.size/1048576).toFixed(2)} MB)`:'Belum ada file';
  progress(0);result('Jangan cabut daya selama upload.');
  lock(false);
});

all('.upload').forEach(button=>button.onclick=()=>{
  const kind=button.dataset.kind, file=$(kind).files[0];
  if(!file||busy)return;
  if(!file.name.toLowerCase().endsWith(kind==='tft'?'.tft':'.bin'))return result('Jenis file tidak cocok.','bad');
  const x=new XMLHttpRequest();
  lock(true);progress(0);result('Mengirim file… jangan cabut daya.');
  // Bytes sent is not bytes written, so hold at 99% until the device confirms.
  x.upload.onprogress=e=>{if(e.lengthComputable)progress(Math.min(99,Math.floor(100*e.loaded/e.total)))};
  x.onload=()=>{
    lock(false);
    if(x.status===200){progress(100);result(x.responseText,'ok')}else result(x.responseText||'Gagal ('+x.status+')','bad');
    poll();
  };
  x.onerror=()=>{lock(false);result('Koneksi putus saat upload.','bad');poll()};
  // The body is the file itself; the board takes its size from the request.
  x.open('POST',kind==='tft'?`/tft?baud=${$('baud').value}`:'/firmware');
  x.setRequestHeader('X-FullFill','1');
  x.setRequestHeader('Content-Type','application/octet-stream');
  x.send(file);
});

onbeforeunload=e=>{if(busy)e.preventDefault()};
poll();
