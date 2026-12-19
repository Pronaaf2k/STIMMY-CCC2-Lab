(() => {
  'use strict';
  const $ = id => document.getElementById(id);
  const zones = ['A', 'B'];
  const number = value => value == null ? '—' : String(value);
  const colors = { a:'#126c58', b:'#216eae', temp:'#b56720', humidity:'#216eae' };
  let state = null, samples = [], requestPending = false, ownCommand = null;
  let keypadZone = 'A';
  let audio = null, soundEnabled = false, priorAlarms = [false, false, false], lastEventKey = '';
  const dirty = { A:false, B:false, tempLimit:false, humLimit:false };
  const profiles = ['Custom','Perimeter security','Parking assistant','Desk posture','Doorway traffic','Storage occupancy','Climate monitor','Range / level gauge'];

  function elapsed(seconds) {
    if (seconds == null) return '—';
    const h = Math.floor(seconds / 3600), m = Math.floor(seconds / 60) % 60, s = seconds % 60;
    return (h ? `${h}:` : '') + `${String(m).padStart(2,'0')}:${String(s).padStart(2,'0')}`;
  }

  async function fetchJSON(url, options = {}) {
    const controller = new AbortController();
    const timer = setTimeout(() => controller.abort(), 3000);
    try {
      const response = await fetch(url, { cache:'no-store', ...options, signal:controller.signal });
      const data = await response.json();
      if (!response.ok) throw new Error(data.error || 'Request failed');
      return data;
    } finally { clearTimeout(timer); }
  }

  function feedback(text, kind = '') {
    for (const id of ['control-feedback', 'keypad-feedback']) {
      const node = $(id);
      node.textContent = text;
      node.className = kind ? `feedback-${kind}` : '';
    }
  }

  function controls() {
    const disabled = !state?.online || requestPending || !!ownCommand || state?.command?.status === 'waiting';
    document.querySelectorAll('.threshold-form').forEach(form => {
      form.querySelector('input').disabled = disabled;
      form.querySelector('button').disabled = disabled;
    });
    zones.forEach(zone => { $(`armed-${zone}`).disabled = disabled; });
    $('count-mode').disabled = disabled;
    $('reset-counts').disabled = disabled;
    $('reset-stats').disabled = disabled;
    $('climate-arm').disabled = disabled;
    document.querySelectorAll('[data-profile]').forEach(button=>button.disabled=disabled);
    document.querySelectorAll('[data-key], #show-screen, #replay-intro, #hold-a').forEach(button=>button.disabled=disabled);
  }

  function finishCommand() {
    if (!ownCommand) return;
    const command = state?.command;
    if (command?.id === ownCommand.id && ['applied','rejected','timeout'].includes(command.status)) {
      if (command.status === 'applied') {
        if (ownCommand.action === 'threshold') dirty[ownCommand.zone] = false;
        if (ownCommand.action === 'tempLimit' || ownCommand.action === 'humLimit') dirty[ownCommand.action] = false;
        if (ownCommand.action === 'profile') dirty.A = dirty.B = false;
        feedback('Updated on STM32.', 'success');
      } else feedback(command.status === 'timeout' ? 'STM32 did not confirm the command.' : 'STM32 rejected the command.', 'error');
      ownCommand = null;
    } else if (Date.now() - ownCommand.started > 5000) {
      feedback('No acknowledgement received. Check the current setting before retrying.', 'error');
      ownCommand = null;
    }
  }

  async function command(action, zone, value) {
    if (!state?.online || requestPending || ownCommand || state.command?.status === 'waiting') return;
    requestPending = true; controls(); feedback('Sending command to STM32…');
    try {
      const body = new URLSearchParams({action, zone:zone || '', value:String(value)});
      const accepted = await fetchJSON('/api/command', {method:'POST', body});
      ownCommand = {id:accepted.id, action, zone, started:Date.now()};
      feedback('Waiting for STM32 confirmation…');
    } catch (error) { feedback(error.message || 'Could not send command.', 'error'); }
    finally { requestPending = false; controls(); }
  }

  function chime() {
    if (!audio || !soundEnabled || audio.state !== 'running') return;
    [0,.18,.36].forEach((delay,index) => {
      const start = audio.currentTime + delay, oscillator = audio.createOscillator(), gain = audio.createGain();
      oscillator.frequency.value = index === 1 ? 880 : 660;
      gain.gain.setValueAtTime(.075,start); gain.gain.exponentialRampToValueAtTime(.001,start+.14);
      oscillator.connect(gain).connect(audio.destination); oscillator.start(start); oscillator.stop(start+.15);
    });
  }

  $('sound').addEventListener('click', async () => {
    if (soundEnabled) soundEnabled = false;
    else {
      try {
        const AudioContext = window.AudioContext || window.webkitAudioContext;
        audio ||= new AudioContext(); await audio.resume(); soundEnabled = true; chime();
      } catch (_) { feedback('This browser could not start sound alerts.', 'error'); }
    }
    $('sound').textContent = soundEnabled ? 'Sound on' : 'Sound off';
    $('sound').setAttribute('aria-pressed', String(soundEnabled));
  });

  function renderConnection(live, reachable) {
    const connection = $('connection');
    connection.className = `connection ${live ? 'online' : 'offline'}`;
    const dot = document.createElement('span');
    connection.replaceChildren(dot, document.createTextNode(live ? 'STM32 online' : reachable ? 'STM32 offline' : 'Wi-Fi disconnected'));
  }

  function renderState(next, reachable = true) {
    state = next;
    const live = !!next?.online, data = next || {zones:[]};
    renderConnection(live, reachable);
    finishCommand();
    $('uptime').textContent = live ? elapsed(data.uptime) : '—';
    const activeZones = zones.filter((name,i) => live && data.zones[i]?.alarm);
    const climateAlert = live && !!data.climate?.alarm;
    const alerts = activeZones.map(zone => `Zone ${zone}`);
    if (climateAlert) alerts.push('Climate');
    const missingEcho = zones.filter((name,i) => live && data.zones[i]?.armed && data.zones[i]?.distance == null);
    const missingClimate = live && data.climate?.armed && data.climate.temperature == null;
    const anyArmed = live && (data.zones.some(zone => zone.armed) || data.climate?.armed);
    const alarmBand = $('alarm-band');
    alarmBand.className = `alarm-band ${alerts.length ? 'active' : !live || missingEcho.length || missingClimate || !anyArmed ? 'waiting' : ''}`;
    $('alarm-symbol').textContent = alerts.length ? '!' : !live || missingEcho.length || missingClimate || !anyArmed ? '·' : '✓';
    $('alarm-title').textContent = !live ? 'Waiting for STM32' : alerts.length ? `Alert · ${alerts.join(' + ')}` : missingEcho.length ? `No valid echo · Zone ${missingEcho.join(' + ')}` : missingClimate ? 'Climate sensor unavailable' : anyArmed ? 'Monitoring · no active alerts' : 'Alerts disabled';
    $('alarm-detail').textContent = !live ? reachable ? 'Check the STM32 power and the three UART link wires.' : 'Reconnect to the STIMMY-LAB Wi-Fi network.' : alerts.length ? 'A configured proximity or environmental limit was exceeded.' : missingEcho.length ? 'No valid distance is available for the indicated zone.' : missingClimate ? 'Check the DHT11 connection before relying on environmental alerts.' : anyArmed ? 'Local sensor monitoring and configurable alarms are active.' : 'Live measurements continue with alarms disabled.';
    $('alarm-tag').textContent = !live ? 'OFFLINE' : alerts.length ? 'ALARM ON' : missingEcho.length ? 'CHECK ECHO' : missingClimate ? 'CHECK DHT' : anyArmed ? 'MONITORING' : 'DISARMED';
    const nowAlarms = [...zones.map((_,i) => live && !!data.zones[i]?.alarm),climateAlert];
    if (nowAlarms.some((alarming,i) => alarming && !priorAlarms[i])) chime();
    priorAlarms = nowAlarms;

    zones.forEach((zone,i) => {
      const reading = data.zones?.[i] || {}, distance = live ? reading.distance : null;
      const threshold = reading.threshold, armed = !!reading.armed;
      $(`distance-${zone}`).textContent = number(distance);
      $(`range-${zone}`).style.width = `${distance == null ? 0 : Math.min(distance/4,100)}%`;
      $(`marker-${zone}`).style.left = `${(threshold ?? 25)/4}%`;
      const status = $(`status-${zone}`);
      status.className = 'zone-status';
      if (!live) status.textContent = 'Offline';
      else if (distance == null) status.textContent = 'No echo';
      else if (reading.alarm) { status.textContent = 'Alarm'; status.classList.add('alarm'); }
      else if (reading.near) { status.textContent = armed ? 'Near' : 'Near · disarmed'; status.classList.add('near'); }
      else { status.textContent = armed ? 'Clear' : 'Disarmed'; status.classList.add('clear'); }
      const speed = live ? reading.speed : null;
      $(`motion-${zone}`).textContent = speed == null ? '—' : speed < -15 ? 'Approaching' : speed > 15 ? 'Moving away' : 'Steady';
      $(`speed-${zone}`).textContent = speed == null ? '—' : `${speed > 0 ? '+' : speed < 0 ? '−' : ''}${Math.abs(speed)} cm/s`;
      $(`min-${zone}`).textContent = reading.minimum == null ? '—' : `${reading.minimum} cm`;
      $(`hits-${zone}`).textContent = number(reading.hits);
      $(`near-time-${zone}`).textContent = elapsed(reading.nearSeconds);
      $(`limit-${zone}`).textContent = threshold == null ? '—' : `Current ${threshold} cm`;
      const input = $(`threshold-${zone}`);
      if (!dirty[zone] && document.activeElement !== input && threshold != null) input.value = threshold;
      const arm = $(`armed-${zone}`);
      arm.textContent = armed ? 'Armed · disarm' : 'Arm zone';
      arm.setAttribute('aria-pressed', String(armed));
    });

    const temperature = live ? data.climate?.temperature : null, humidity = live ? data.climate?.humidity : null;
    $('temperature').textContent = number(temperature); $('humidity').textContent = number(humidity);
    $('temperature-note').textContent = data.climate?.tempMin == null ? 'Awaiting DHT11 data' : `Session ${data.climate.tempMin}–${data.climate.tempMax} °C`;
    $('humidity-note').textContent = data.climate?.humMin == null ? 'Awaiting DHT11 data' : `Session ${data.climate.humMin}–${data.climate.humMax}%`;
    let dewPoint = null;
    if (temperature != null && humidity > 0) {
      const gamma = Math.log(humidity/100) + (17.62 * temperature)/(243.12+temperature);
      dewPoint = Math.round(243.12 * gamma/(17.62-gamma));
    }
    $('dew-point').textContent = number(dewPoint);
    const climate = data.climate || {};
    $('climate-status').textContent = !live ? 'Offline' : climateAlert ? 'Alert' : !climate.armed ? 'Disabled' : temperature == null ? 'No data' : 'Normal';
    $('climate-note').textContent = climate.tempLimit == null ? 'Configurable upper limits' : `Limits ${climate.tempLimit}°C / ${climate.humLimit}% RH`;
    $('climate-arm').textContent = climate.armed ? 'Disable alerts' : 'Enable alerts';
    $('climate-arm').setAttribute('aria-pressed',String(!!climate.armed));
    for (const [action,id,value] of [['tempLimit','temp-limit',climate.tempLimit],['humLimit','hum-limit',climate.humLimit]]) {
      const input=$(id); if (!dirty[action] && document.activeElement!==input && value!=null) input.value=value;
      $(id==='temp-limit'?'temp-current':'hum-current').textContent=value==null?'—':`Current ${value}${id==='temp-limit'?'°C':'%'}`;
    }
    $('profile-active').textContent = data.profile == null ? 'Current mode: —' : `Current mode: ${profiles[data.profile] || 'Custom'}`;
    document.querySelectorAll('[data-profile]').forEach(button=>button.setAttribute('aria-pressed',String(Number(button.dataset.profile)===data.profile)));
    updateGauge();
    $('entries').textContent = number(data.entries); $('exits').textContent = number(data.exits);
    $('inside').textContent = data.entries == null || data.exits == null ? '—' : String(Math.max(0,data.entries-data.exits));
    $('count-mode').textContent = data.countMode ? 'Pause counting' : 'Enable';
    $('count-mode').setAttribute('aria-pressed', String(!!data.countMode));
    controls();
  }

  zones.forEach(zone => {
    $(`threshold-${zone}`).addEventListener('input', () => { dirty[zone] = true; });
    document.querySelector(`form[data-zone="${zone}"]`).addEventListener('submit', event => {
      event.preventDefault(); const input = $(`threshold-${zone}`);
      if (input.reportValidity()) command('threshold',zone, Number(input.value));
    });
    $(`armed-${zone}`).addEventListener('click', () => command('armed',zone,state.zones[zones.indexOf(zone)].armed ? 0 : 1));
  });
  $('count-mode').addEventListener('click', () => command('countMode','',state.countMode ? 0 : 1));
  $('reset-counts').addEventListener('click', () => command('resetCounts','',0));
  $('reset-stats').addEventListener('click', () => command('resetStats','',0));
  $('climate-arm').addEventListener('click',()=>command('climateArmed','',state.climate.armed?0:1));
  document.querySelectorAll('[data-profile]').forEach(button=>button.addEventListener('click',()=>command('profile','',Number(button.dataset.profile))));
  document.querySelectorAll('[data-keypad-zone]').forEach(button=>button.addEventListener('click',()=>{
    keypadZone = button.dataset.keypadZone;
    document.querySelectorAll('[data-keypad-zone]').forEach(zone=>zone.setAttribute('aria-pressed',String(zone.dataset.keypadZone===keypadZone)));
  }));
  function sendKey(key, held = false) {
    command('keypad', keypadZone, key.charCodeAt(0) | (held ? 0x100 : 0));
  }
  document.querySelectorAll('[data-key]').forEach(button=>{
    const key = button.dataset.key;
    let pressedAt = null, held = false;
    if (key === 'A' || key === '#') {
      button.addEventListener('pointerdown',()=>{pressedAt=performance.now();held=false;});
      button.addEventListener('pointerup',()=>{held=pressedAt!==null && performance.now()-pressedAt>=900;pressedAt=null;});
      button.addEventListener('pointercancel',()=>{pressedAt=null;held=false;});
      button.addEventListener('contextmenu',event=>event.preventDefault());
    }
    button.addEventListener('click',event=>{sendKey(key,event.detail!==0 && held);held=false;pressedAt=null;});
  });
  $('hold-a').addEventListener('click',()=>sendKey('A',true));
  $('replay-intro').addEventListener('click',()=>sendKey('#',true));
  $('show-screen').addEventListener('click',()=>command('screen','',Number($('screen-select').value)));
  document.querySelectorAll('.climate-form').forEach(form=>{
    const input=form.querySelector('input'),action=form.dataset.action;
    input.addEventListener('input',()=>dirty[action]=true);
    form.addEventListener('submit',event=>{event.preventDefault();if(input.reportValidity())command(action,'',Number(input.value));});
  });

  function updateGauge(){
    const index=Number($('gauge-zone').value),empty=Number($('gauge-empty').value),full=Number($('gauge-full').value);
    const reading=state?.online?state.zones[index]?.distance:null;
    const valid=empty>=2&&empty<=400&&full>=2&&full<=400&&Math.abs(full-empty)>=2;
    const progress=valid&&reading!=null?Math.max(0,Math.min(100,(reading-empty)/(full-empty)*100)):null;
    $('gauge-percent').textContent=progress==null?'—':Math.round(progress);
    $('gauge-bar').style.width=`${progress??0}%`;
    $('gauge-info').textContent=!valid?'Enter two different reference distances between 2 and 400 cm.':reading==null?'Waiting for a valid distance reading.':`Measured ${reading} cm · ${Math.round(Math.abs(full-empty)*(progress/100))} cm from start`;
  }
  ['gauge-zone','gauge-empty','gauge-full'].forEach(id=>$(id).addEventListener('input',updateGauge));

  const chartSpecs = [
    {id:'distance',series:[{index:1,color:colors.a},{index:2,color:colors.b}],max:400},
    {id:'temperature',series:[{index:3,color:colors.temp}],max:60},
    {id:'humidity',series:[{index:4,color:colors.humidity}],max:100}
  ];

  function drawChart(spec) {
    const canvas = $(`chart-${spec.id}`), ctx = canvas.getContext('2d');
    const rect = canvas.getBoundingClientRect(), dpr = Math.min(window.devicePixelRatio || 1,2);
    const w = rect.width, h = rect.height;
    if (!w || !h) return;
    if (canvas.width !== Math.round(w*dpr) || canvas.height !== Math.round(h*dpr)) {
      canvas.width = Math.round(w*dpr); canvas.height = Math.round(h*dpr);
    }
    ctx.setTransform(dpr,0,0,dpr,0,0); ctx.clearRect(0,0,w,h);
    const left = 36, right = w-14, top = 13, bottom = h-24;
    const windowSeconds = Number($('range-select').value), last = samples.at(-1)?.[0] ?? windowSeconds;
    const since = Math.max(last-windowSeconds, samples[0]?.[0] ?? 0), end = Math.max(last,since+10);
    const recent = samples.filter(sample => sample[0] >= since);
    const hasData = recent.some(sample => spec.series.some(series => sample[series.index] != null));
    $(`empty-${spec.id}`).hidden = hasData;
    ctx.font = '11px Segoe UI, sans-serif'; ctx.textAlign = 'right'; ctx.textBaseline = 'middle';
    ctx.strokeStyle = '#dfe8e2'; ctx.fillStyle = '#627977'; ctx.lineWidth = 1;
    for (let i=0;i<=4;i++) {
      const y = bottom-(bottom-top)*i/4;
      ctx.beginPath(); ctx.moveTo(left,y); ctx.lineTo(right,y); ctx.stroke(); ctx.fillText(String(Math.round(spec.max*i/4)),left-7,y);
    }
    ctx.textAlign='center'; ctx.textBaseline='top';
    for(let i=0;i<=4;i++){const x=left+(right-left)*i/4;ctx.fillText(elapsed(Math.round(since+(end-since)*i/4)),x,bottom+7);}
    const xAt=t=>left+(t-since)/(end-since)*(right-left), yAt=v=>bottom-Math.max(0,Math.min(spec.max,v))/spec.max*(bottom-top);
    ctx.lineWidth=2.1;ctx.lineJoin='round';ctx.lineCap='round';
    spec.series.forEach(series=>{
      ctx.strokeStyle=series.color;ctx.fillStyle=series.color;ctx.beginPath();let previous=null;
      recent.forEach(sample=>{const v=sample[series.index];if(v==null){previous=null;return;}const x=xAt(sample[0]),y=yAt(v);if(previous&&sample[0]-previous[0]<=3)ctx.lineTo(x,y);else ctx.moveTo(x,y);previous=sample;});ctx.stroke();
      const latest=recent.at(-1);if(latest&&latest[series.index]!=null){ctx.beginPath();ctx.arc(xAt(latest[0]),yAt(latest[series.index]),3,0,Math.PI*2);ctx.fill();}
    });
  }
  function drawCharts(){chartSpecs.forEach(drawChart);}
  $('range-select').addEventListener('change',drawCharts);
  if (window.ResizeObserver) new ResizeObserver(drawCharts).observe($('chart-distance').parentElement);
  else window.addEventListener('resize',drawCharts);

  function renderOled(screens = []) {
    zones.forEach((zone,index)=>{
      const screen = screens[index];
      const canvas = $(`oled-${zone}`), context = canvas.getContext('2d');
      const valid = typeof screen?.pixels === 'string' && /^[0-9A-F]{2048}$/i.test(screen.pixels);
      const empty = $(`oled-empty-${zone}`);
      empty.hidden = valid;
      $(`oled-status-${zone}`).textContent = valid ? (screen.present ? 'Live' : 'Virtual preview') : 'Waiting';
      if (!valid) { context.clearRect(0,0,128,64); return; }
      const image = context.createImageData(128,64);
      for (let page=0;page<8;page++) {
        for (let x=0;x<128;x++) {
          const offset=(page*128+x)*2;
          const byte=parseInt(screen.pixels.slice(offset,offset+2),16);
          for (let bit=0;bit<8;bit++) {
            const pixel=((page*8+bit)*128+x)*4, lit=(byte & (1<<bit))!==0;
            image.data[pixel]=lit?173:7;
            image.data[pixel+1]=lit?238:19;
            image.data[pixel+2]=lit?255:19;
            image.data[pixel+3]=255;
          }
        }
      }
      context.putImageData(image,0,0);
    });
  }

  function renderEvents(events) {
    const key = `${events[0]?.id || 0}:${events.length}`;
    if (key === lastEventKey) return;
    lastEventKey = key;
    const list=$('event-list');
    if (!events.length) { list.innerHTML='<p class="empty-events">Events will appear here when the STM32 connects.</p>'; return; }
    const fragment=document.createDocumentFragment();
    events.forEach(event=>{
      const row=document.createElement('div');row.className='event-row';row.dataset.kind=event.kind;
      const dot=document.createElement('span');dot.className='event-dot';
      const time=document.createElement('time');time.className='event-time';time.textContent=elapsed(event.time);
      const detail=document.createElement('div');detail.className='event-message';
      const label=document.createElement('strong');label.textContent=event.zone==='-' ? event.kind.toUpperCase() : `ZONE ${event.zone} · ${event.kind.toUpperCase()}`;
      const message=document.createElement('span');message.textContent=event.message;detail.append(label,message);row.append(dot,time,detail);fragment.append(row);
    });
    list.replaceChildren(fragment);
  }

  $('export').addEventListener('click',()=>{
    const rows=['esp32_uptime_seconds,zone_a_cm,zone_b_cm,temperature_c,humidity_percent',...samples.map(sample=>sample.map(value=>value ?? '').join(','))];
    const url=URL.createObjectURL(new Blob([rows.join('\r\n')],{type:'text/csv;charset=utf-8'}));
    const link=document.createElement('a');link.href=url;link.download='stimmy-session.csv';link.click();setTimeout(()=>URL.revokeObjectURL(url),1000);
  });

  async function pollState(){
    try { renderState(await fetchJSON('/api/state')); }
    catch (_) { renderState(null,false); }
    setTimeout(pollState,500);
  }
  async function pollHistory(){
    try { const history=await fetchJSON('/api/history');samples=history.samples;renderEvents(history.events);$('export').disabled=!samples.length;drawCharts(); }
    catch (_) { /* Keep the existing session history visible during a disconnection. */ }
    setTimeout(pollHistory,1800);
  }
  async function pollOled(){
    try { const data=await fetchJSON('/api/oled');renderOled(data.screens); }
    catch (_) { renderOled(); }
    setTimeout(pollOled,550);
  }
  drawCharts(); pollState(); pollHistory(); pollOled();
})();
