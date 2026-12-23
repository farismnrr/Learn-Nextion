const $=id=>document.getElementById(id), all=q=>[...document.querySelectorAll(q)];
const KEEP=500, SHOWN=6;             // log lines the page holds, and the ones it shows
const POST={method:'POST',headers:{'X-FullFill':'1'}};
const SCENES=JSON.parse($('scenes').textContent);   // {theme: {state key: svg}}
let busy=false, page='air', since=0, boot=null, bootAt=null, sceneKey='';
const lines=[];

/* ── theme ─────────────────────────────────────────────────────────── */
function setTheme(name){
  document.documentElement.dataset.theme=name;
  // the button offers the other theme
  $('themeLabel').textContent=name==='dark'?'Light':'Dark';
  $('themeIcon').setAttribute('href',name==='dark'?'#sun':'#moon');
  if(last)showScene(last);
}
$('theme').onclick=()=>{
  const name=document.documentElement.dataset.theme==='dark'?'light':'dark';
  setTheme(name);
  try{localStorage.setItem('fullfill-theme',name)}catch(e){}
};

/* ── pages ─────────────────────────────────────────────────────────── */
function route(){
  page=location.hash==='#device'?'device':'air';
  for(const name of ['air','device']){
    $(name).hidden=name!==page;
    if(name===page)$('tab-'+name).setAttribute('aria-current','page');else $('tab-'+name).removeAttribute('aria-current');
  }
  poll();
}
addEventListener('hashchange',route);

function net(color,text){$('netbox').style.color=`var(--${color})`;$('net').textContent=text}

async function get(path){
  const r=await fetch(path,{cache:'no-store',signal:AbortSignal.timeout(6000)});
  if(!r.ok)throw new Error(r.status);
  return r.json();
}

/* ── device information ────────────────────────────────────────────── */
const decimal=(n,digits)=>n.toLocaleString('id-ID',{minimumFractionDigits:digits,maximumFractionDigits:digits});
const kib=n=>decimal(n/1024,0)+' KiB', mib=n=>decimal(n/1048576,1)+' MiB';
const RESOLUTION={NX8048:'800 × 480',NX4827:'480 × 272'};

function device(d){
  $('heapV').textContent=kib(d.heapFree);
  $('heapN').textContent=`Total ${kib(d.heapTotal)} / minimum ${kib(d.heapMin)}`+(d.psramTotal?` · PSRAM ${mib(d.psramFree)}`:'');
  $('appV').textContent=mib(d.appSize-d.sketchSize);
  $('appN').textContent=`Firmware ${mib(d.sketchSize)} / partisi ${mib(d.appSize)}`;
  if(!d.fs){$('fsV').textContent='N/A';$('fsN').textContent='Tanpa partisi data'}
  else if(d.fs.used===null){$('fsV').textContent=mib(d.fs.total);$('fsN').textContent='Berisi data lain, tidak disentuh'}
  else{$('fsV').textContent=mib(d.fs.total-d.fs.used);$('fsN').textContent=`Kapasitas ${mib(d.fs.total)} / terpakai ${kib(d.fs.used)}`}
  const flash=d.flashSize?Math.round(d.flashSize/1048576):0, psram=d.psramTotal?Math.round(d.psramTotal/1048576):0;
  $('flashV').textContent=flash?flash+' MB':'N/A';
  $('flashN').textContent=flash?`Konfigurasi board N${flash}`+(psram?`R${psram}`:''):'Ukuran tidak terbaca';
  $('soc').textContent=d.chip+' · '+d.cpuMHz+' MHz';
  $('rssi').textContent=d.rssi===null?'—':d.rssi+' dBm';
}

function uptime(t){return t<600?t+' s':t<3600?Math.floor(t/60)+' mnt':Math.floor(t/3600)+' j '+Math.floor(t%3600/60)+' mnt'}

async function status(){
  try{
    const s=await get('/status');
    $('model').textContent=s.model||'Tidak terdeteksi';
    $('baud').textContent=s.model?s.baud:'—';
    $('resolution').textContent=RESOLUTION[s.model.slice(0,6)]||'—';
    $('uptime').textContent=uptime(s.uptime);
    $('ip').textContent=s.ip;
    if(bootAt===null)bootAt=Date.now()-s.uptime*1000;   // log lines count from boot
    if(s.device)device(s.device);
    s.online?net('green','Terhubung'):net('amber','Mode hotspot');
    return true;
  }catch(e){net('coral','Tidak terjangkau');return false}
}

/* ── the transaction ───────────────────────────────────────────────── */
let last=null;
const rupiah=n=>'Rp '+n.toLocaleString('id-ID');

// A new scene fades in over the old one, which goes once it is covered. The ids in each
// drawing get their own prefix, so the two never share a gradient.
let layers=0;
const prefixed=(svg,prefix)=>svg.replace(/(id="|url\(#)/g,'$1'+prefix);
const colors=(layer,cls)=>{const e=layer.querySelectorAll(cls);return [e[0].getAttribute('fill'),e[1].getAttribute('fill')]};
function mount(svg){
  const host=$('scene'), old=[...host.children], layer=document.createElement('div');
  layer.className='layer';
  layer.innerHTML=prefixed(svg,'s'+(++layers)+'-');   // our own artwork
  // [off, on] of the lit-channel parts, as the drawing has them (the middle channel is lit in it)
  layer.lit={label:colors(layer,'.ch-label'),led:colors(layer,'.ch-led')};
  host.append(layer);
  if(!old.length)return;   // the first scene has nothing to fade over
  layer.classList.add('enter');
  requestAnimationFrame(()=>requestAnimationFrame(()=>layer.classList.remove('enter')));
  setTimeout(()=>old.forEach(o=>o.remove()),650);
}

// The lit channel: its label, light and tap dot, the box around its slot, and the tumbler in it.
const CHANNELS=['panas','normal','dingin'];
function channel(layer,name){
  const at=Math.max(0,CHANNELS.indexOf(name)), shift=at-1;
  for(const [cls,key] of [['.ch-label','label'],['.ch-led','led']])
    layer.querySelectorAll(cls).forEach((e,i)=>{e.style.fill=layer.lit[key][+(i===at)]});
  layer.querySelectorAll('.ch-ring').forEach(e=>{e.style.transform=`translateX(${67*shift}px)`});
  layer.querySelectorAll('.slot').forEach(e=>{e.style.transform=`translateX(${77.7*shift}px)`});   // 1.16 × 67: the cabinet is drawn at 1.16
}

/* ── the small screen: the display's, drawn from what the display is shown ─────── */
const MINI=JSON.parse($('mini').textContent);
let live={id:0,url:'',rows:[]};   // the real payment code, once the board has made it
let qrErr=false, lastQrId=0;
const INK={
  dark:{text:'#F5F7FA',muted:'#A7B0B7',green:'#40D99A',amber:'#E6BA6B',coral:'#E46D70',card:'#1B1F24',tile:'#20343D',yes:'#60D5EF',onYes:'#08090B'},
  light:{text:'#152A3B',muted:'#526575',green:'#168457',amber:'#B7791F',coral:'#D04449',card:'#DFE8EE',tile:'#D2E7F1',yes:'#087EA4',onYes:'#FFFFFF'}};
const esc=s=>s.replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));
const say=(x,y,size,fill,text,weight=400,anchor='start')=>text?`<text x="${x}" y="${y}" font-size="${size}" font-weight="${weight}" fill="${fill}" text-anchor="${anchor}">${esc(text)}</text>`:'';
// the display breaks a heading at spaces, 17 characters to a line
function wrapped(text,limit=17){
  const out=[];let line='';
  for(const word of text.split(' ').filter(Boolean)){
    if(line&&line.length+1+word.length>limit){out.push(line);line=word}else line=line?line+' '+word:word;
  }
  return [...out,line].filter(Boolean);
}
// The payment code on its white tile, laid out as the display lays it: modules as big as fit, at least 3 px
function qr(rows){
  const n=rows.length, px=n?Math.max(3,Math.min(12,Math.floor(260/(n+6)))):0, side=Math.max(240,(n+6)*px);
  const x0=476+(284-side)/2, y0=84+(304-side)/2, ox=476+(284-n*px)/2, oy=84+(304-n*px)/2;
  let s=`<rect x="${x0}" y="${y0}" width="${side}" height="${side}" rx="14" fill="#fff"/>`;
  rows.forEach((row,y)=>{for(const m of row.matchAll(/1+/g))s+=`<rect x="${ox+m.index*px}" y="${oy+y*px}" width="${m[0].length*px}" height="${px}" fill="#0A1620"/>`});
  return s;
}
function qrSvg(rows){
  const n=rows.length, q=4, side=n+2*q;
  let s=`<rect width="${side}" height="${side}" fill="#fff"/>`;
  rows.forEach((row,y)=>{for(const m of row.matchAll(/1+/g))s+=`<rect x="${q+m.index}" y="${q+y}" width="${m[0].length}" height="1" fill="#000"/>`});
  return [side,s];
}
function miniQr(t,c){
  if(t.sim===false&&live.id===t.qrid&&live.rows.length)return qr(live.rows);
  const err=qrErr||t.sim!==false;
  const stroke=err?'#E46D70':c.muted, label=err?'QR tidak tersedia':'Menyiapkan QR…';
  return `<rect x="498" y="116" width="240" height="240" rx="14" fill="${c.tile}" stroke="${stroke}" stroke-width="2" stroke-dasharray="${err?'0':'6 6'}"/>`
    +say(618,244,20,stroke,label,600,'middle');
}
function orb(percent,theme){
  const top=348-224*percent/100, water=theme==='dark'?['#68D2EA','#2F9DBE']:['#3BAFD1','#0E7FA3'];
  return `<image href="${MINI[theme].orb}" x="476" y="84" width="284" height="304"/>
<defs><clipPath id="orbclip"><circle cx="622" cy="236" r="111"/></clipPath>
<linearGradient id="orbwater" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="${water[0]}"/><stop offset="1" stop-color="${water[1]}"/></linearGradient></defs>
<g clip-path="url(#orbclip)"><rect x="510" y="${top}" width="224" height="${360-top}" fill="url(#orbwater)"/>
<path d="M508 ${top}Q536 ${top-9} 564 ${top}T620 ${top}T676 ${top}T732 ${top}" fill="none" stroke="#D5F4FB" stroke-width="3"/></g>`;
}
function miniScreen(t,theme,now){
  const m=MINI[theme], c=INK[theme], hhmm=now.toLocaleTimeString('id-ID',{hour:'2-digit',minute:'2-digit',hour12:false}).replace('.',':');
  let s=`<image href="${m.bg}" width="800" height="480"/>`;
  // wifi, as the display shows it (the console is reaching the board, so it is on)
  s+=`<g fill="none" stroke="${c.muted}" stroke-width="3" stroke-linecap="round"><path d="M727 38Q741 26 755 38M732 44Q741 36 750 44"/><circle cx="741" cy="51" r="2" fill="${c.muted}"/></g>`;
  if(t.art==='none'){   // ready: date, the big clock and the sentence
    s+=say(48,131,27,c.muted,now.toLocaleDateString('id-ID',{weekday:'long',day:'numeric',month:'long',year:'numeric'}));
    s+=say(43,246,108,c.text,hhmm,300);
    s+=say(48,379,23,c.text,t.body);
    s+=`<circle cx="664" cy="44" r="19" fill="${c.tile}"/>`+(theme==='dark'
      ?`<circle cx="664" cy="44" r="5.5" fill="none" stroke="#60D5EF" stroke-width="2.5"/>`
      :`<path d="M668 33a11 11 0 1 0 8 15a9 9 0 0 1-8-15z" fill="#087EA4"/>`);
    return s;
  }
  s+=say(712,53,22,c.muted,hhmm,400,'end');
  if(t.art==='fill'){
    s+=orb(t.percent,theme)+say(48,131,27,c.muted,t.label)+say(43,246,108,c.text,t.percent+'%',300);
    s+=`<rect x="48" y="285" width="392" height="8" rx="4" fill="${c.card}"/>`;
    s+=`<rect x="48" y="285" width="${392*t.percent/100}" height="8" rx="4" fill="${t.percent<=50?c.coral:t.percent<=75?c.amber:c.green}"/>`;
    return s+say(48,379,23,c.text,t.body)+say(48,408,23,c.muted,t.body2);
  }
  s+=t.art==='qr'?miniQr(t,c):`<image href="${m[t.art]}" x="476" y="84" width="284" height="304"/>`;
  const done=t.key==='remove';
  s+=say(48,131,27,done?c.green:c.muted,t.label);
  const head=t.key==='weigh_final'?[t.head.split(' ')[0],t.head.split(' ').slice(1).join(' ')]:wrapped(t.head);
  head.forEach((line,i)=>{s+=say(48,209+58*i,48,c.text,line)});
  if(t.value)s+=`<text x="43" y="246" font-size="91" font-weight="300" fill="${c.text}">${esc(t.value.split(' ')[0])}<tspan font-size="34"> ${esc(t.value.split(' ').slice(1).join(' '))}</tspan></text>`;
  s+=say(48,287,23,c.muted,t.detail)+say(48,379,23,c.text,t.body)+say(48,408,23,c.muted,t.body2);
  if(t.key==='pause'){   // Tidak / Ya, the display's two buttons
    s+=`<rect x="48" y="343" width="174" height="65" rx="6" fill="${c.card}"/>`+say(135,386,27,c.text,'Tidak',400,'middle');
    s+=`<rect x="238" y="343" width="202" height="65" rx="6" fill="${c.yes}"/>`+say(339,386,27,c.onYes,'Ya',700,'middle');
  }
  return s;
}
function screen(layer,t){
  const theme=document.documentElement.dataset.theme, now=new Date();
  const sig=[t.key,t.percent,t.body,t.body2,t.value,theme,t.qrid,live.id,qrErr,t.sim,now.getHours()*60+now.getMinutes()].join('|');
  if(layer.sig===sig)return;
  layer.sig=sig;
  layer.querySelector('.mini').innerHTML=miniScreen(t,theme,now);   // our own pieces, texts escaped
}

// The water in the tumbler follows the readings, a second at a time, and the jet runs into it.
const calm=matchMedia('(prefers-reduced-motion: reduce)');
let shown=null, frame=0;
const SURFACE=p=>467.08-73.32*p;   // the water line in the tumbler in the bay, for a level of 0 to 1
function fillTo(p){
  const layer=$('scene').lastElementChild, rect=layer.querySelector('.lvl-rect');
  const height=94*p, y=-14-height;   // the inside of the tumbler is 94 high
  rect.setAttribute('y',y);rect.setAttribute('height',height);
  layer.querySelector('.lvl-wave').setAttribute('d',`M-15 ${y}Q-5 ${y-4} 2 ${y}T15 ${y}`);
  const jet=layer.querySelector('.jet');
  if(jet){
    const at=SURFACE(p);
    jet.querySelector('.inflow').setAttribute('y2',at);
    jet.querySelectorAll('.foam,.spray').forEach(e=>e.setAttribute('cy',at));
    jet.querySelector('.bubbles').setAttribute('transform',`translate(0 ${at})`);
  }
}
function pour(t){
  const layer=$('scene').lastElementChild;
  if(!layer.querySelector('.lvl-rect')){shown=null;return}
  const to=t.water/t.target;   // only the pouring and paused scenes get here, and they have a target
  cancelAnimationFrame(frame);
  if(shown===null||calm.matches){shown=to;return fillTo(to)}
  const from=shown, start=performance.now();
  const step=now=>{
    const k=Math.min(1,(now-start)/1000);
    shown=from+(to-from)*k;fillTo(shown);
    if(k<1)frame=requestAnimationFrame(step);
  };
  frame=requestAnimationFrame(step);
}

function showScene(t){
  const theme=document.documentElement.dataset.theme, key=theme+'/'+t.key;
  if(key!==sceneKey){
    mount(SCENES[theme][t.key]);
    sceneKey=key;shown=null;
  }
  const layer=$('scene').lastElementChild;
  channel(layer,t.channel);
  screen(layer,t);
  $('scene').style.setProperty('--pwm',Math.max(t.pwm,60)/255);   // a slower pump, a slower stream
  pour(t);
}

function transaction(t){
  last=t;
  if(t.state!==1||t.qrid!==lastQrId){qrErr=false;lastQrId=t.qrid}
  showScene(t);
  liveCode(t);
  all('#steps li').forEach((li,i)=>{
    const state=i+1<t.step?'done':i+1===t.step?'active':'todo';
    li.dataset.state=state;
    li.querySelector('.n').textContent=state==='done'?'✓':i+1;
  });
  $('price').textContent=rupiah(t.price);
  const idle=t.state===0;
  all('[data-channel]').forEach(b=>{b.setAttribute('aria-pressed',b.dataset.channel===t.channel);b.disabled=!idle});
  $('ir').textContent=t.ir?'Terdeteksi':'Kosong';
  $('payment').textContent=t.payment;
  // while a real payment waits: 3-state QR card (loading / ready / error), no fallback dummy QR
  const onPay=t.state===1;
  $('qrBox').hidden=!onPay;
  if(onPay){
    const ready=t.sim===false&&live.id===t.qrid&&live.rows.length>0;
    const state=ready?'ready':t.sim===false&&!qrErr?'loading':'error';
    $('qrBox').dataset.state=state;
    $('qrCode').hidden=!ready;
    $('qrLoad').hidden=state!=='loading';
    $('qrFail').hidden=state!=='error';
    $('qrRetry').hidden=!(t.sim===false&&qrErr);
    if(ready){
      if($('qrCode').dataset.id!==String(live.id)){
        const [side,body]=qrSvg(live.rows);
        $('qrCode').setAttribute('viewBox',`0 0 ${side} ${side}`);
        $('qrCode').innerHTML=body;
        $('qrCode').dataset.id=String(live.id);
      }
      $('qrTag').textContent='Siap dipindai';
      $('qrHead').textContent='QR pembayaran';
      $('qrNote').textContent='Sama persis dengan QR di layar Nextion — pindai langsung dari sini atau layar.';
    }else if(state==='loading'){
      $('qrTag').textContent='Memuat';
      $('qrHead').textContent='Menyiapkan QR pembayaran…';
      $('qrNote').textContent='Menunggu kode QR dari server pembayaran.';
    }else{
      $('qrTag').textContent='Gagal';
      $('qrHead').textContent='QR tidak tersedia';
      $('qrNote').textContent=qrErr?'Gagal mengambil kode QR dari perangkat. Periksa koneksi lalu coba lagi.':'Server pembayaran tidak aktif (mode simulasi). Tidak ada QR pembayaran.';
    }
    const address=ready?live.url:'';
    $('qrUrl').value=address;$('qrUrlBox').hidden=!address;
  }
  $('gross').textContent=t.gross+' g';
  $('waterMl').textContent=t.water+' ml';
  $('valve').textContent=t.valve;
  $('valve').classList.toggle('run',t.valve!=='STOP');
  all('#profiles li').forEach(li=>{if(li.dataset.profile===t.valve)li.setAttribute('aria-current','true');else li.removeAttribute('aria-current')});
  // what the display says: the last two of its label, heading and sentence (a screen with just one has no second)
  const said=[t.label,t.head,t.body].filter(Boolean).slice(-2);
  const [title,sentence]=[...said,'',''];
  $('stTitle').textContent=title;
  $('stText').textContent=sentence;
  for(const [id,label,cmd] of [['primary',t.action,t.command],['alt',t.alt,t.altCommand]]){
    $(id).hidden=!label;$(id).textContent=label;$(id).dataset.cmd=cmd;
  }
  // what can be tried: a payment can lapse, a running step can fail
  all('.try [data-cmd]').forEach(b=>b.disabled=b.dataset.cmd==='expire'?t.state!==1:!((t.state>=2&&t.state<=8)||t.state===11));
}

// A payment made by the real server: its code comes apart from the state, once per order.
let asking=0;   // the order whose code is on its way
async function liveCode(t){
  if(t.sim!==false||!t.qrid||live.id===t.qrid||asking===t.qrid||qrErr)return;
  asking=t.qrid;
  try{
    const next=await get('/qr');
    if(!next.rows||!next.rows.length)throw 0;
    live=next;qrErr=false;
  }catch(e){qrErr=true}
  asking=0;
  transaction(last);
}

async function tx(){
  try{transaction(await get('/tx'));return true}
  catch(e){net('coral','Tidak terjangkau');return false}
}

async function press(path){
  try{
    const r=await fetch(path,POST);
    if(r.ok)transaction(await r.json());
  }catch(e){}
  poll();
}
$('qrUrl').onclick=e=>e.target.select();   // one click, then copy
$('qrRetry').onclick=()=>{qrErr=false;transaction(last)};
all('[data-cmd]').forEach(b=>b.onclick=()=>press('/tx?cmd='+b.dataset.cmd));
all('[data-channel]').forEach(b=>b.onclick=()=>press('/tx?channel='+b.dataset.channel));

/* ── log ───────────────────────────────────────────────────────────── */
const two=n=>String(n).padStart(2,'0');
const clock=ms=>{const d=new Date(bootAt===null?ms:bootAt+ms);return bootAt===null?`${two(Math.floor(ms/3600000))}:${two(Math.floor(ms/60000)%60)}:${two(Math.floor(ms/1000)%60)}`:`${two(d.getHours())}:${two(d.getMinutes())}:${two(d.getSeconds())}`};

function showLog(){
  const rows=lines.slice(-SHOWN).reverse().map(l=>{
    const row=document.createElement('li');row.dataset.level=l.level;
    const dot=document.createElement('i');dot.className='d';
    // text only: a message may hold anything, such as a Wi-Fi name
    const time=document.createElement('time'), message=document.createElement('span'), source=document.createElement('em');
    time.textContent=l.time;message.textContent=l.message;source.textContent=l.source;
    row.append(dot,time,message,source);
    return row;
  });
  $('lines').replaceChildren(...rows);
}

async function logs(){
  try{
    let fresh=false;
    for(let n=0;n<4;n++){
      const r=await get('/logs?since='+since);
      if(boot!==null&&r.boot!==boot){boot=r.boot;since=0;bootAt=null;lines.length=0;continue}
      boot=r.boot;
      if(r.lost)lines.push({time:'—',level:'WARN',source:'CONSOLE',message:`${r.lost} baris terlewat`});
      for(const [,ms,level,source,message] of r.lines)lines.push({time:clock(ms),level,source,message});
      fresh=fresh||r.lost>0||r.lines.length>0;
      since=r.next;
      if(r.lines.length<40)break;
    }
    lines.splice(0,Math.max(0,lines.length-KEEP));
    if(fresh)showLog();
  }catch(e){}   // tx() already says the board is unreachable
}

$('download').onclick=()=>{
  const text=lines.map(l=>[l.time,l.level,l.source,l.message].join('\t')).join('\n')+'\n';
  const link=document.createElement('a'), now=new Date();
  link.href=URL.createObjectURL(new Blob([text],{type:'text/plain'}));
  link.download=`fullfill-log-${now.getFullYear()}${two(now.getMonth()+1)}${two(now.getDate())}-${two(now.getHours())}${two(now.getMinutes())}.txt`;
  link.click();
  setTimeout(()=>URL.revokeObjectURL(link.href),1000);
};

/* ── polling ───────────────────────────────────────────────────────── */
// One request at a time, and none during an upload or in a hidden tab: the board
// serves one client at a time and the link may be weak. The transaction moves
// every second; the device figures change slowly.
let timer, cycle=0, reachable=false;
async function poll(){
  clearTimeout(timer);
  if(!busy&&!document.hidden){
    if(page==='device'||!reachable||cycle%5===0)reachable=await status();
    if(reachable&&page==='air'&&await tx())await logs();
    cycle++;
  }
  clearTimeout(timer);
  timer=setTimeout(poll,page==='air'?1000:2000);
}
document.addEventListener('visibilitychange',()=>{if(!document.hidden)poll()});

/* ── updates ───────────────────────────────────────────────────────── */
function lock(on){
  busy=on;
  all('input[type=file],[data-cmd],[data-channel]').forEach(e=>e.disabled=on);
  all('.upload').forEach(b=>b.disabled=on||!$(b.dataset.kind).files.length);
}

function progress(percent){
  $('fill').style.width=percent+'%';$('pct').textContent=percent+'%';
  $('fill').parentElement.setAttribute('aria-valuenow',percent);
}

function result(text,kind){$('msg').textContent=text;$('foot').className='note '+(kind||'')}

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
  x.open('POST',kind==='tft'?'/tft':'/firmware');
  x.setRequestHeader('X-FullFill','1');
  x.setRequestHeader('Content-Type','application/octet-stream');
  x.send(file);
});

onbeforeunload=e=>{if(busy)e.preventDefault()};
setTheme(document.documentElement.dataset.theme);
route();
