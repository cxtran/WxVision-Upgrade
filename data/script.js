// Small helper UI notifiers (non-blocking)
function setMsg(id, text, ok) {
  if (ok === void 0) ok = true;
  var el = document.getElementById(id);
  if (!el) return;
  el.textContent = text || '';
  el.classList.remove('ok','err');
  el.classList.add(ok ? 'ok' : 'err');
  setTimeout(function(){ el.textContent=''; el.classList.remove('ok','err'); }, 2500);
}
function pad2(n){ return (n<10?'0':'')+n; }
var elementCache = Object.create(null);

function byId(id){
  if (!id) return null;
  if (Object.prototype.hasOwnProperty.call(elementCache, id)) {
    return elementCache[id];
  }
  var el = document.getElementById(id);
  elementCache[id] = el || null;
  return elementCache[id];
}

var pendingDeviceFetches = 0;

function ensureWaitIndicator(){
  var el = document.getElementById('netWaitIndicator');
  if (el) return el;
  el = document.createElement('div');
  el.id = 'netWaitIndicator';
  el.className = 'wait-indicator';
  el.setAttribute('aria-live', 'polite');
  el.innerHTML = '<span class="spinner" aria-hidden="true"></span><span>Waiting...</span>';
  document.body.appendChild(el);
  return el;
}

function setWaitIndicatorVisible(visible){
  var el = ensureWaitIndicator();
  if (!el) return;
  el.classList.toggle('active', !!visible);
  if (document.body) {
    document.body.classList.toggle('is-waiting', !!visible);
  }
}

function beginDeviceFetch(){
  pendingDeviceFetches++;
  if (pendingDeviceFetches > 0) {
    setWaitIndicatorVisible(true);
  }
}

function endDeviceFetch(){
  if (pendingDeviceFetches > 0) {
    pendingDeviceFetches--;
  }
  if (pendingDeviceFetches <= 0) {
    pendingDeviceFetches = 0;
    setWaitIndicatorVisible(false);
  }
}

function shouldTrackDeviceFetch(input, init){
  var url = '';
  if (typeof input === 'string') {
    url = input;
  } else if (input && typeof input.url === 'string') {
    url = input.url;
  }
  if (!url) return false;
  if (init && init.wxvSkipWait) return false;
  // Track same-origin/device endpoints.
  return url[0] === '/' || url.indexOf(window.location.origin) === 0;
}

if (typeof window.fetch === 'function' && !window.__wxvFetchWrapped) {
  var _nativeFetch = window.fetch.bind(window);
  window.fetch = function(input, init){
    var track = shouldTrackDeviceFetch(input, init);
    if (track) beginDeviceFetch();
    return _nativeFetch(input, init)
      .finally(function(){
        if (track) endDeviceFetch();
      });
  };
  window.__wxvFetchWrapped = true;
}

function minutesToTimeString(mins){
  var value = Number(mins);
  if (!isFinite(value)) value = 0;
  value = ((value % 1440) + 1440) % 1440;
  var h = Math.floor(value / 60);
  var m = value % 60;
  return pad2(h) + ':' + pad2(m);
}

var alarmClockIs24 = true;
var settingsLoadToken = 0;

function clamp(value, min, max){
  var v = Number(value);
  if (!isFinite(v)) v = min;
  if (v < min) v = min;
  if (v > max) v = max;
  return v;
}

function isClock24Selected(){
  var el = document.getElementById('uClock');
  var val = parseInt(el && el.value, 10);
  if (!isFinite(val)) val = 1;
  return val === 1;
}

function setAlarmHourInputs(idx, hour24, targetClock24h){
  var hourEl = document.getElementById('alarm' + idx + 'Hour');
  var periodEl = document.getElementById('alarm' + idx + 'Period');

  var showPeriod = !targetClock24h;
  if (periodEl) periodEl.style.display = showPeriod ? '' : 'none';

  if (!hourEl) return;

  if (targetClock24h){
    var h24 = clamp(hour24, 0, 23);
    hourEl.min = 0;
    hourEl.max = 23;
    hourEl.placeholder = 'Hour (0-23)';
    hourEl.value = h24;
    return;
  }

  var h = ((hour24 % 24) + 24) % 24;
  var period = (h >= 12) ? 'pm' : 'am';
  var h12 = h % 12;
  if (h12 === 0) h12 = 12;
  hourEl.min = 1;
  hourEl.max = 12;
  hourEl.placeholder = 'Hour (1-12)';
  hourEl.value = h12;
  if (periodEl) periodEl.value = period;
}

function readAlarmHourFromInputs(idx, sourceClock24h){
  var hourEl = document.getElementById('alarm' + idx + 'Hour');
  var raw = parseInt(hourEl && hourEl.value, 10);
  if (!isFinite(raw)) raw = sourceClock24h ? 0 : 12;

  if (sourceClock24h){
    var h24 = clamp(raw, 0, 23);
    if (hourEl) hourEl.value = h24;
    return h24;
  }

  var periodEl = document.getElementById('alarm' + idx + 'Period');
  var period = (periodEl && periodEl.value === 'pm') ? 'pm' : 'am';
  var h12 = clamp(raw, 1, 12);
  if (hourEl) hourEl.value = h12;
  if (period === 'pm') return (h12 === 12) ? 12 : (h12 + 12);
  return (h12 === 12) ? 0 : h12;
}

function readAlarmMinute(idx){
  var minuteEl = document.getElementById('alarm' + idx + 'Minute');
  var raw = parseInt(minuteEl && minuteEl.value, 10);
  var minute = clamp(raw, 0, 59);
  if (minuteEl) minuteEl.value = minute;
  return minute;
}

function applyAlarmHourFormat(targetClock24h){
  [1,2,3].forEach(function(idx){
    var hour24 = readAlarmHourFromInputs(idx, alarmClockIs24);
    setAlarmHourInputs(idx, hour24, targetClock24h);
  });
  alarmClockIs24 = targetClock24h;
}

function timeStringToMinutes(str, fallback){
  if (fallback === undefined) fallback = 0;
  if (typeof str !== 'string') str = '';
  var parts = str.split(':');
  var h = parseInt(parts[0], 10);
  var m = parseInt(parts[1], 10);
  if (!isFinite(h)) h = Math.floor(fallback / 60);
  if (!isFinite(m)) m = fallback % 60;
  h = Math.min(23, Math.max(0, h));
  m = Math.min(59, Math.max(0, m));
  return h * 60 + m;
}

function applyLocationModeUI(){
  var modeEl = byId('deviceLocationMode');
  if (!modeEl) return;
  var mode = parseInt(modeEl.value, 10);
  if (!isFinite(mode) || mode < 0 || mode > 2) mode = 2;
  var activeToken = mode === 0 ? 'city' : (mode === 1 ? 'zip' : 'latlon');
  var modeRows = document.querySelectorAll('[data-location-mode]');
  var latEl = byId('deviceLat');
  var lonEl = byId('deviceLon');

  Array.prototype.forEach.call(modeRows, function(row){
    var tokens = String(row.getAttribute('data-location-mode') || '')
      .split(/\s+/)
      .filter(function(token){ return !!token; });
    row.style.display = (tokens.indexOf(activeToken) >= 0) ? '' : 'none';
  });
  if (latEl) latEl.disabled = mode !== 2;
  if (lonEl) lonEl.disabled = mode !== 2;
}

function clearLocationFormForModeChange(){
  var ids = [
    'deviceLocationCountry',
    'deviceLocationCity',
    'deviceLocationPostal',
    'deviceLat',
    'deviceLon',
    'deviceResolvedName',
    'deviceParsedLocality',
    'devicePostalLabelLocality',
    'deviceReverseLocality',
    'deviceResolverSource',
    'deviceResolverStage',
    'deviceResolverRawLabel'
  ];
  ids.forEach(function(id){
    var el = byId(id);
    if (!el) return;
    el.value = '';
  });
  setMsg('saveLocationMsg', '', true);
}

function applyLocationSettingsToForm(s){
  if (!s || typeof s !== 'object') return;
  var modeEl = byId('deviceLocationMode');
  if (modeEl && typeof s.mode !== 'undefined') modeEl.value = String(s.mode);
  var countryEl = byId('deviceLocationCountry');
  if (countryEl && typeof s.country !== 'undefined') countryEl.value = s.country || '';
  var cityEl = byId('deviceLocationCity');
  if (cityEl && typeof s.city !== 'undefined') cityEl.value = s.city || '';
  var postalEl = byId('deviceLocationPostal');
  if (postalEl && typeof s.postalCode !== 'undefined') postalEl.value = s.postalCode || '';
  var latEl = byId('deviceLat');
  if (latEl && typeof s.latitude !== 'undefined' && s.latitude !== null) latEl.value = s.latitude;
  var lonEl = byId('deviceLon');
  if (lonEl && typeof s.longitude !== 'undefined' && s.longitude !== null) lonEl.value = s.longitude;
  var elevEl = byId('deviceElevationM');
  if (elevEl && typeof s.elevationM !== 'undefined' && s.elevationM !== null) elevEl.value = s.elevationM;
  var resolvedEl = byId('deviceResolvedName');
  if (resolvedEl && typeof s.resolvedName !== 'undefined') resolvedEl.value = s.resolvedName || '';
  var parsedEl = byId('deviceParsedLocality');
  if (parsedEl && typeof s.parsedLocality !== 'undefined') parsedEl.value = s.parsedLocality || '';
  var postalLabelEl = byId('devicePostalLabelLocality');
  if (postalLabelEl && typeof s.postalLabelLocality !== 'undefined') postalLabelEl.value = s.postalLabelLocality || '';
  var reverseEl = byId('deviceReverseLocality');
  if (reverseEl && typeof s.reverseLocality !== 'undefined') reverseEl.value = s.reverseLocality || '';
  var resolverSourceEl = byId('deviceResolverSource');
  if (resolverSourceEl && typeof s.resolverSource !== 'undefined') resolverSourceEl.value = s.resolverSource || '';
  var resolverStageEl = byId('deviceResolverStage');
  if (resolverStageEl && typeof s.resolverStage !== 'undefined') resolverStageEl.value = s.resolverStage || '';
  var resolverRawLabelEl = byId('deviceResolverRawLabel');
  if (resolverRawLabelEl && typeof s.resolverRawLabel !== 'undefined') resolverRawLabelEl.value = s.resolverRawLabel || '';
  applyLocationModeUI();
}

function sendRemoteCommand(action, attempt){
  if (attempt === void 0) attempt = 0;
  if (!action) return;
  if (action === 'screen') {
    toggleScreenRemote();
    return;
  }
  fetch('/ir?btn=' + encodeURIComponent(action), { cache: 'no-store', wxvSkipWait: true })
    .then(function(r){
      if (!r.ok) {
        if (r.status === 503) {
          throw new Error('busy');
        }
        throw new Error('Failed');
      }
    })
    .then(function(){
      setMsg('remoteMsg','Command sent.', true);
    })
    .catch(function(err){
      if (err && err.message === 'busy' && attempt < 1) {
        setTimeout(function(){ sendRemoteCommand(action, attempt + 1); }, 30);
        return;
      }
      setMsg('remoteMsg','Command failed.', false);
    });
}

function toggleScreenRemote(){
  fetch('/screen?toggle=1', { cache: 'no-store', wxvSkipWait: true })
    .then(function(r){
      if (!r.ok) throw new Error('Failed');
      return r.json().catch(function(){ return null; });
    })
    .then(function(payload){
      if (!payload || typeof payload !== 'object') throw new Error('Bad response');
      var msg = (payload.state === 'off') ? 'Screen turned off.' : 'Screen turned on.';
      setMsg('remoteMsg', msg, true);
      if (typeof loadIndexStatus === 'function') {
        loadIndexStatus(true);
      }
      if (typeof loadFullStatus === 'function') {
        loadFullStatus(true);
      }
    })
    .catch(function(){
      setMsg('remoteMsg','Screen toggle failed.', false);
    });
}

function setupRemoteControls(){
  var buttons = document.querySelectorAll('[data-remote]');
  if (!buttons || buttons.length === 0) return;
  Array.prototype.forEach.call(buttons, function(btn){
    function triggerRemote(ev){
      ev.preventDefault();
      btn.__wxvLastRemoteTriggerAt = Date.now();
      var action = btn.getAttribute('data-remote');
      sendRemoteCommand(action);
    }
    btn.addEventListener('pointerdown', function(ev){
      if (ev.pointerType === 'mouse' && ev.button !== 0) return;
      triggerRemote(ev);
    });
    btn.addEventListener('click', function(ev){
      var lastTriggerAt = btn.__wxvLastRemoteTriggerAt || 0;
      if (lastTriggerAt && (Date.now() - lastTriggerAt) < 450) {
        ev.preventDefault();
        return;
      }
      triggerRemote(ev);
    });
  });
}

function toDisplayText(value){
  if (value === undefined || value === null || value === '') return '--';
  return String(value);
}

function setText(id, value){
  var el = document.getElementById(id);
  if (!el) return;
  var next = toDisplayText(value);
  if (el.textContent === next) return;
  el.textContent = next;
}

function formatTempValue(value){
  if (value === undefined || value === null || value === '' || value === '--') return '--';
  return String(value);
}

function formatHumidityValue(value){
  if (value === undefined || value === null || value === '' || value === '--') return '--';
  value = String(value);
  if (value.indexOf('%') === -1) value += '%';
  return value;
}

function formatBytes(value){
  var num = Number(value);
  if (!isFinite(num) || num < 0) return null;
  var units = ['B','KB','MB','GB'];
  var idx = 0;
  while (num >= 1024 && idx < units.length - 1){
    num /= 1024;
    idx++;
  }
  var precision;
  if (idx === 0 || num >= 100) {
    precision = 0;
  } else if (num >= 10) {
    precision = 1;
  } else {
    precision = 2;
  }
  return num.toFixed(precision) + ' ' + units[idx];
}

function formatCapacity(total, free){
  var totalStr = formatBytes(total);
  var freeStr = formatBytes(free);
  if (!totalStr || !freeStr) return null;
  return freeStr + ' free / ' + totalStr;
}

function formatUsage(used, percent){
  var usedStr = formatBytes(used);
  if (!usedStr) return null;
  var pct = Number(percent);
  if (isFinite(pct)) {
    return usedStr + ' (' + pct + '% used)';
  }
  return usedStr;
}

function describeTempC(value){
  var temp = Number(value);
  if (!isFinite(temp)) return null;
  if (temp < 18) return 'Cool';
  if (temp < 25) return 'Comfortable';
  if (temp < 30) return 'Warm';
  return 'Hot';
}

function describeHumidityPct(value){
  var hum = Number(value);
  if (!isFinite(hum)) return null;
  if (hum < 30) return 'Dry';
  if (hum <= 60) return 'Comfortable';
  if (hum <= 70) return 'Humid';
  return 'Very humid';
}

function describeCo2(ppm){
  var value = Number(ppm);
  if (!isFinite(value) || value <= 0) return null;
  if (value <= 600) return 'Fresh air';
  if (value <= 800) return 'Comfortable';
  if (value <= 1000) return 'Slightly elevated';
  if (value <= 1200) return 'Ventilate soon';
  if (value <= 2000) return 'Stale air';
  return 'Vent now';
}

function describePressure(value){
  var press = Number(value);
  if (!isFinite(press)) return null;
  if (press < 1000) return 'Low';
  if (press <= 1020) return 'Normal';
  if (press <= 1030) return 'High';
  return 'Very high';
}

var wifiScanBusy = false;

function wifiScanSetStatus(text, ok){
  var el = document.getElementById('wifiScanStatus');
  if (!el) return;
  el.textContent = text || '';
  el.classList.remove('ok','err');
  if (!text) return;
  el.classList.add(ok ? 'ok' : 'err');
}

function formatWifiRssi(value){
  var rssi = Number(value);
  if (!isFinite(rssi)) return '--';
  var quality;
  if (rssi >= -55) quality = 'Excellent';
  else if (rssi >= -65) quality = 'Good';
  else if (rssi >= -75) quality = 'Fair';
  else quality = 'Weak';
  return rssi + ' dBm (' + quality + ')';
}

function applyWifiSelection(ssid){
  if (!ssid) return;
  var input = document.getElementById('wifiSSID');
  if (input) {
    input.value = ssid;
    input.focus();
  }
  wifiScanSetStatus('SSID set to "' + ssid + '". Enter the password and save.', true);
}

function renderWifiScanResults(payload){
  var list = document.getElementById('wifiScanList');
  if (!list) return;
  list.innerHTML = '';
  var networks = (payload && Array.isArray(payload.networks)) ? payload.networks.slice() : [];
  var seen = {};
  var filtered = [];
  networks.forEach(function(net, idx){
    if (!net) return;
    var ssid = (net.ssid || '').trim();
    if (!ssid) return;
    if (seen[ssid]) return;
    seen[ssid] = true;
    filtered.push(net);
  });
  filtered.sort(function(a, b){
    var ar = Number(a && a.rssi);
    var br = Number(b && b.rssi);
    if (!isFinite(ar)) ar = -999;
    if (!isFinite(br)) br = -999;
    return br - ar;
  });

  if (filtered.length === 0) {
    var empty = document.createElement('li');
    empty.className = 'wifi-scan-empty';
    empty.textContent = 'No WiFi networks found.';
    list.appendChild(empty);
    return;
  }

  filtered.forEach(function(net){
    var li = document.createElement('li');
    li.className = 'wifi-scan-item';
    var info = document.createElement('div');
    info.className = 'wifi-scan-info';
    var title = document.createElement('strong');
    title.textContent = net.ssid || '(hidden)';
    info.appendChild(title);
    var meta = document.createElement('div');
    meta.className = 'meta';
    if (net.security) {
      var secSpan = document.createElement('span');
      secSpan.textContent = net.security;
      meta.appendChild(secSpan);
    }
    var rssiSpan = document.createElement('span');
    rssiSpan.textContent = formatWifiRssi(net.rssi);
    meta.appendChild(rssiSpan);
    info.appendChild(meta);

    var actions = document.createElement('div');
    actions.className = 'wifi-scan-actions';
    if (payload && payload.connected && payload.connectedSSID && net.ssid &&
        payload.connectedSSID === net.ssid) {
      li.classList.add('current');
      var badge = document.createElement('span');
      badge.className = 'tag';
      badge.textContent = 'Connected';
      actions.appendChild(badge);
    }
    var btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'btn small';
    btn.textContent = 'Use';
    btn.addEventListener('click', function(){
      applyWifiSelection(net.ssid);
    });
    actions.appendChild(btn);

    li.appendChild(info);
    li.appendChild(actions);
    list.appendChild(li);
  });
}

function startWifiScan(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  if (wifiScanBusy) return;
  var btn = document.getElementById('wifiScanBtn');
  wifiScanBusy = true;
  if (btn) btn.disabled = true;
  wifiScanSetStatus('Scanning for WiFi...', true);
  fetch('/wifi/scan?ts=' + Date.now(), { cache: 'no-store' })
    .then(function(r){
      if (!r.ok) throw new Error('Scan failed');
      return r.json();
    })
    .then(function(data){
      renderWifiScanResults(data);
      var count = (data && typeof data.count === 'number') ? data.count : 0;
      if (data && data.scanning) {
        wifiScanSetStatus('Scanning for WiFi... (working)', true);
        setTimeout(function(){ startWifiScan(); }, 450);
        return;
      }
      wifiScanSetStatus(count > 0 ? ('Found ' + count + ' network' + (count === 1 ? '' : 's') + '.') : 'No WiFi networks detected.', count > 0);
    })
    .catch(function(err){
      console.warn('WiFi scan failed', err);
      wifiScanSetStatus('WiFi scan failed. Ensure the radio is enabled.', false);
    })
    .finally(function(){
      wifiScanBusy = false;
      if (btn) btn.disabled = false;
    });
}

function initWifiScanUI(){
  var btn = document.getElementById('wifiScanBtn');
  if (!btn) return;
  btn.addEventListener('click', startWifiScan);
}

var storageCurrentPath = '/';
var storageEntriesCache = [];
var storagePlayingPath = '';

function storageSetMsg(text, ok){
  var el = document.getElementById('storageMsg');
  if (!el) return;
  el.textContent = text || '';
  el.classList.remove('ok','err');
  if (!text) return;
  el.classList.add(ok ? 'ok' : 'err');
}

function storageSetProgress(pct, label){
  var wrap = document.getElementById('storageProgressWrap');
  var bar = document.getElementById('storageProgressBar');
  var textEl = document.getElementById('storageProgressText');
  var safe = Math.max(0, Math.min(100, Math.round(Number(pct) || 0)));
  if (wrap) wrap.style.display = '';
  if (bar) bar.style.width = safe + '%';
  if (textEl) textEl.textContent = label || (safe + '%');
}

function storageResetProgress(){
  var wrap = document.getElementById('storageProgressWrap');
  var bar = document.getElementById('storageProgressBar');
  var textEl = document.getElementById('storageProgressText');
  if (wrap) wrap.style.display = 'none';
  if (bar) bar.style.width = '0%';
  if (textEl) textEl.textContent = '';
}

function storageParentPath(path){
  if (!path || path === '/') return '/';
  var idx = path.lastIndexOf('/');
  return idx <= 0 ? '/' : path.slice(0, idx);
}

function formatPercent(value){
  var num = Number(value);
  if (!isFinite(num)) return '--';
  return Math.round(num) + '%';
}

function storageTypeLabel(entry){
  if (!entry) return '--';
  if (entry.isDir) return 'Folder';
  var name = String(entry.name || '');
  var dot = name.lastIndexOf('.');
  if (dot < 0 || dot === name.length - 1) return 'File';
  return name.substring(dot + 1).toUpperCase();
}

function isPlayableAudioEntry(entry){
  if (!entry || entry.isDir) return false;
  var name = String(entry.name || '').toLowerCase();
  return name.endsWith('.mp3') || name.endsWith('.wav') || name.endsWith('.ogg') || name.endsWith('.m4a') || name.endsWith('.aac');
}

function storageFileUrl(path){
  return '/api/app/storage/file?path=' + encodeURIComponent(path || '');
}

function updateStoragePlayButtons(){
  var buttons = document.querySelectorAll('[data-storage-play-path]');
  Array.prototype.forEach.call(buttons, function(btn){
    var path = btn.getAttribute('data-storage-play-path') || '';
    var active = !!storagePlayingPath && path === storagePlayingPath;
    btn.classList.toggle('storage-action-active', active);
    btn.textContent = active ? 'Playing' : 'Play';
  });
}

function stopStoragePlayback(){
  var player = document.getElementById('storageAudioPlayer');
  if (!player) return;
  player.pause();
  player.removeAttribute('src');
  player.load();
  storagePlayingPath = '';
  updateStoragePlayButtons();
}

function playStorageEntry(entry){
  if (!entry || !entry.path || !isPlayableAudioEntry(entry)) return;
  var playerCard = document.getElementById('storagePlayerCard');
  var player = document.getElementById('storageAudioPlayer');
  var fileLabel = document.getElementById('storagePlayerFile');
  if (!player || !playerCard || !fileLabel) return;

  var nextPath = String(entry.path || '');
  if (storagePlayingPath === nextPath) {
    if (!player.paused) {
      player.pause();
      updateStoragePlayButtons();
      return;
    }
    player.play().then(function(){
      updateStoragePlayButtons();
    }).catch(function(){
      storageSetMsg('Playback failed.', false);
    });
    return;
  }

  storagePlayingPath = nextPath;
  playerCard.style.display = '';
  player.src = storageFileUrl(nextPath);
  fileLabel.textContent = entry.name || nextPath;
  player.play().then(function(){
    updateStoragePlayButtons();
  }).catch(function(){
    storageSetMsg('Playback failed.', false);
    stopStoragePlayback();
  });
  updateStoragePlayButtons();
}

function updateStorageSelectionSummary(){
  var input = document.getElementById('storageUploadFiles');
  var label = document.getElementById('storageSelectedFiles');
  if (!label || !input || !input.files) return;
  if (input.files.length === 0) {
    label.textContent = 'No files selected.';
    return;
  }
  if (input.files.length === 1) {
    label.textContent = input.files[0].name;
    return;
  }
  label.textContent = input.files.length + ' files selected';
}

function renderStorageBreadcrumbs(path){
  var wrap = document.getElementById('storageBreadcrumbs');
  if (!wrap) return;
  wrap.innerHTML = '';

  var rootBtn = document.createElement('button');
  rootBtn.type = 'button';
  rootBtn.className = 'storage-breadcrumb' + (path === '/' ? ' current' : '');
  rootBtn.textContent = 'Root';
  rootBtn.addEventListener('click', function(){
    loadStorageDirectory('/');
  });
  wrap.appendChild(rootBtn);

  if (!path || path === '/') return;
  var parts = path.split('/').filter(Boolean);
  var built = '';
  parts.forEach(function(part, idx){
    built += '/' + part;
    var btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'storage-breadcrumb' + (idx === parts.length - 1 ? ' current' : '');
    btn.textContent = part;
    btn.addEventListener('click', function(){
      loadStorageDirectory(built);
    });
    wrap.appendChild(btn);
  });
}

function updateStorageCapacity(totalBytes, usedBytes){
  var total = Number(totalBytes);
  var used = Number(usedBytes);
  var fill = document.getElementById('storageCapacityFill');
  var textEl = document.getElementById('storageCapacityText');
  var freeEl = document.getElementById('storageFreeSpace');
  if (!isFinite(total) || total <= 0 || !isFinite(used) || used < 0) {
    if (fill) fill.style.width = '0%';
    if (textEl) textEl.textContent = '--';
    if (freeEl) freeEl.textContent = '--';
    return;
  }
  var free = Math.max(0, total - used);
  var pct = Math.max(0, Math.min(100, (used / total) * 100));
  if (fill) fill.style.width = pct + '%';
  if (textEl) textEl.textContent = formatBytes(used) + ' used of ' + formatBytes(total) + ' (' + formatPercent(pct) + ')';
  if (freeEl) freeEl.textContent = formatBytes(free);
}

function updateStorageListSummary(entries, filterValue){
  var el = document.getElementById('storageListSummary');
  if (!el) return;
  var total = Array.isArray(storageEntriesCache) ? storageEntriesCache.length : 0;
  var visible = Array.isArray(entries) ? entries.length : 0;
  var folders = 0;
  var files = 0;
  (entries || []).forEach(function(entry){
    if (entry && entry.isDir) folders++;
    else files++;
  });
  var summary = visible + ' item' + (visible === 1 ? '' : 's') + ' shown';
  if (total !== visible) summary += ' of ' + total;
  summary += ' | ' + folders + ' folder' + (folders === 1 ? '' : 's');
  summary += ' | ' + files + ' file' + (files === 1 ? '' : 's');
  if (filterValue) summary += ' | filter: ' + filterValue;
  el.textContent = summary;
}

function applyStorageFilter(){
  var input = document.getElementById('storageFilterInput');
  var filterValue = input ? String(input.value || '').trim().toLowerCase() : '';
  var entries = storageEntriesCache.slice();
  if (filterValue) {
    entries = entries.filter(function(entry){
      var name = String((entry && entry.name) || '').toLowerCase();
      var path = String((entry && entry.path) || '').toLowerCase();
      return name.indexOf(filterValue) >= 0 || path.indexOf(filterValue) >= 0;
    });
  }
  renderStorageEntries(entries);
  updateStorageListSummary(entries, filterValue);
}

function escapeHtml(value){
  return String(value).replace(/[&<>"]/g, function(ch){
    return ({ '&':'&amp;', '<':'&lt;', '>':'&gt;', '"':'&quot;' })[ch];
  });
}

function renderStorageEntries(entries){
  var list = document.getElementById('storageEntries');
  if (!list) return;
  list.innerHTML = '';
  entries = Array.isArray(entries) ? entries.slice() : [];
  entries.sort(function(a, b){
    if (!!(a && a.isDir) !== !!(b && b.isDir)) return a.isDir ? -1 : 1;
    return String((a && a.name) || '').localeCompare(String((b && b.name) || ''));
  });

  if (entries.length === 0) {
    var empty = document.createElement('li');
    empty.className = 'wifi-scan-empty';
    empty.textContent = 'Directory is empty.';
    list.appendChild(empty);
    return;
  }

  entries.forEach(function(entry){
    var li = document.createElement('li');
    li.className = 'storage-item';

    var info = document.createElement('div');
    info.className = 'storage-info';
    var openHref = entry.isDir ? '#' : '/api/app/storage/file?path=' + encodeURIComponent(entry.path || '') + '&download=1';
    info.innerHTML = '<a class="storage-open-link" href="' + openHref + '"><strong>' + escapeHtml(entry.name || '--') + '</strong>' +
      '<div class="meta"><span>' + escapeHtml(entry.path || '--') + '</span></div></a>';
    if (entry.isDir) {
      info.querySelector('a').addEventListener('click', function(ev){
        ev.preventDefault();
        loadStorageDirectory(entry.path);
      });
    }

    var type = document.createElement('div');
    type.className = 'storage-type';
    type.textContent = storageTypeLabel(entry);

    var size = document.createElement('div');
    size.className = 'storage-size';
    size.textContent = entry.isDir ? '--' : (formatBytes(entry.size) || '--');

    var actions = document.createElement('div');
    actions.className = 'storage-actions';

    if (entry.isDir) {
      var openBtn = document.createElement('button');
      openBtn.type = 'button';
      openBtn.className = 'btn small';
      openBtn.textContent = 'Open';
      openBtn.addEventListener('click', function(){
        loadStorageDirectory(entry.path);
      });
      actions.appendChild(openBtn);
    } else {
      var down = document.createElement('a');
      down.className = 'btn small';
      down.href = storageFileUrl(entry.path) + '&download=1';
      down.textContent = 'Download';
      actions.appendChild(down);
      if (isPlayableAudioEntry(entry)) {
        var playBtn = document.createElement('button');
        playBtn.type = 'button';
        playBtn.className = 'btn small';
        playBtn.setAttribute('data-storage-play-path', entry.path || '');
        playBtn.textContent = 'Play';
        playBtn.addEventListener('click', function(){
          playStorageEntry(entry);
        });
        actions.appendChild(playBtn);
      }
    }

    var del = document.createElement('button');
    del.type = 'button';
    del.className = 'btn small warn';
    del.textContent = 'Delete';
    del.addEventListener('click', function(){
      deleteStorageEntry(entry);
    });
    actions.appendChild(del);

    li.appendChild(info);
    li.appendChild(type);
    li.appendChild(size);
    li.appendChild(actions);
    list.appendChild(li);
  });
  updateStoragePlayButtons();
}

async function loadStorageDirectory(path){
  var target = path || storageCurrentPath || '/';
  try {
    const res = await fetch('/api/app/storage/list?path=' + encodeURIComponent(target), { cache: 'no-store' });
    const data = await res.json().catch(function(){ return {}; });
    if (!res.ok || data.ok === false) {
      throw new Error(data.error || 'Unable to load storage.');
    }

    storageCurrentPath = data.path || '/';
    setText('storageCurrentPath', storageCurrentPath);
    renderStorageBreadcrumbs(storageCurrentPath);
    setText('storageCardType', data.cardType || '--');
    setText('storageTotalSpace', formatBytes(data.totalBytes) || '--');
    setText('storageUsedSpace', formatBytes(data.usedBytes) || '--');
    updateStorageCapacity(data.totalBytes, data.usedBytes);
    storageEntriesCache = Array.isArray(data.entries) ? data.entries.slice() : [];
    applyStorageFilter();
    storageSetMsg('', true);
  } catch (err) {
    storageEntriesCache = [];
    renderStorageBreadcrumbs('/');
    updateStorageCapacity(NaN, NaN);
    renderStorageEntries([]);
    updateStorageListSummary([], '');
    storageSetMsg((err && err.message) ? err.message : 'Unable to load storage.', false);
  }
}

async function deleteStorageEntry(entry){
  if (!entry || !entry.path) return;
  var kind = entry.isDir ? 'folder' : 'file';
  if (!window.confirm('Delete ' + kind + ' ' + entry.path + '?')) return;

  try {
    const res = await fetch('/api/app/storage/delete?path=' + encodeURIComponent(entry.path) + '&recursive=1', {
      method: 'POST'
    });
    const data = await res.json().catch(function(){ return {}; });
    if (!res.ok || data.ok === false) {
      throw new Error(data.error || 'Delete failed.');
    }
    storageSetMsg(data.message || 'Deleted.', true);
    loadStorageDirectory(storageCurrentPath);
  } catch (err) {
    storageSetMsg((err && err.message) ? err.message : 'Delete failed.', false);
  }
}

async function createStorageFolder(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  var input = document.getElementById('storageFolderName');
  var name = input ? String(input.value || '').trim() : '';
  if (!name) {
    storageSetMsg('Folder name required.', false);
    return;
  }

  var fullPath = storageCurrentPath === '/' ? ('/' + name) : (storageCurrentPath + '/' + name);
  try {
    const res = await fetch('/api/app/storage/mkdir?path=' + encodeURIComponent(fullPath), { method: 'POST' });
    const data = await res.json().catch(function(){ return {}; });
    if (!res.ok || data.ok === false) {
      throw new Error(data.error || 'Create folder failed.');
    }
    if (input) input.value = '';
    storageSetMsg(data.message || 'Folder created.', true);
    loadStorageDirectory(storageCurrentPath);
  } catch (err) {
    storageSetMsg((err && err.message) ? err.message : 'Create folder failed.', false);
  }
}

function uploadStorageFile(file, index, total){
  return new Promise(function(resolve, reject){
    var xhr = new XMLHttpRequest();
    xhr.open('POST', '/api/app/storage/upload?dir=' + encodeURIComponent(storageCurrentPath), true);
    xhr.upload.onprogress = function(ev){
      if (!ev.lengthComputable) return;
      var prefix = file && file.name ? file.name : 'Uploading';
      storageSetProgress((ev.loaded / ev.total) * 100, prefix + ' (' + index + '/' + total + ')');
    };
    xhr.onload = function(){
      var data = {};
      try { data = JSON.parse(xhr.responseText || '{}'); } catch (e) {}
      if (xhr.status >= 200 && xhr.status < 300 && data.ok !== false) {
        resolve(data);
      } else {
        reject(new Error(data.error || xhr.responseText || ('HTTP ' + xhr.status)));
      }
    };
    xhr.onerror = function(){
      reject(new Error('Upload failed.'));
    };
    var form = new FormData();
    form.append('file', file, file.name);
    xhr.send(form);
  });
}

async function uploadStorageFiles(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  var input = document.getElementById('storageUploadFiles');
  var btn = document.getElementById('storageUploadBtn');
  var uploadSucceeded = false;
  if (!input || !input.files || input.files.length === 0) {
    storageSetMsg('Choose one or more files first.', false);
    return;
  }

  if (btn) btn.disabled = true;
  storageResetProgress();
  try {
    for (var i = 0; i < input.files.length; i++) {
      await uploadStorageFile(input.files[i], i + 1, input.files.length);
    }
    storageSetProgress(100, 'Upload complete');
    storageSetMsg('Upload complete.', true);
    input.value = '';
    updateStorageSelectionSummary();
    uploadSucceeded = true;
    loadStorageDirectory(storageCurrentPath);
  } catch (err) {
    storageSetMsg((err && err.message) ? err.message : 'Upload failed.', false);
  } finally {
    if (btn) btn.disabled = false;
    if (!uploadSucceeded) {
      setTimeout(storageResetProgress, 800);
    }
  }
}

function initStorageManager(){
  if (!document.getElementById('storage-manager')) return;
  var player = document.getElementById('storageAudioPlayer');
  if (player) {
    player.addEventListener('ended', function(){
      storagePlayingPath = '';
      updateStoragePlayButtons();
    });
    player.addEventListener('pause', function(){
      updateStoragePlayButtons();
    });
    player.addEventListener('play', function(){
      updateStoragePlayButtons();
    });
  }
  var upBtn = document.getElementById('storageUpBtn');
  if (upBtn) {
    upBtn.addEventListener('click', function(){
      loadStorageDirectory(storageParentPath(storageCurrentPath));
    });
  }
  var refreshBtn = document.getElementById('storageRefreshBtn');
  if (refreshBtn) {
    refreshBtn.addEventListener('click', function(){
      loadStorageDirectory(storageCurrentPath);
    });
  }
  var createBtn = document.getElementById('storageCreateFolderBtn');
  if (createBtn) {
    createBtn.addEventListener('click', createStorageFolder);
  }
  var folderInput = document.getElementById('storageFolderName');
  if (folderInput) {
    folderInput.addEventListener('keydown', function(ev){
      if (ev.key === 'Enter') createStorageFolder(ev);
    });
  }
  var uploadBtn = document.getElementById('storageUploadBtn');
  if (uploadBtn) {
    uploadBtn.addEventListener('click', uploadStorageFiles);
  }
  var uploadInput = document.getElementById('storageUploadFiles');
  if (uploadInput) {
    uploadInput.addEventListener('change', updateStorageSelectionSummary);
  }
  var filterInput = document.getElementById('storageFilterInput');
  if (filterInput) {
    filterInput.addEventListener('input', applyStorageFilter);
  }
  updateStorageSelectionSummary();
  loadStorageDirectory('/');
}

var fullStatusPending = false;

function formatUptimeLocal(sec){
  sec = Number(sec);
  if (!isFinite(sec) || sec < 0) return '--';
  var days = Math.floor(sec / 86400);
  sec = sec % 86400;
  var hours = Math.floor(sec / 3600);
  sec = sec % 3600;
  var minutes = Math.floor(sec / 60);
  var seconds = Math.floor(sec % 60);
  var base = pad2(hours) + ':' + pad2(minutes) + ':' + pad2(seconds);
  return days > 0 ? (days + ' d ' + base) : base;
}

function titleCaseText(value){
  if (value === undefined || value === null || value === '') return '--';
  return String(value).replace(/\b\w/g, function(ch){ return ch.toUpperCase(); });
}

function renderFullStatus(st){
  setText("fs-wifi-status", st.wifiStatus || st.wifiSSID || "--");
  setText("fs-ssid", st.wifiSSID || "--");
  setText("fs-ip", st.ip || "--");
  setText("fs-mac", st.mac || "--");
  setText("fs-rssi", (typeof st.rssi === "number") ? st.rssi + " dBm" : "--");
  setText("fs-datasource", st.dataSourceLabel || (st.dataSource !== undefined ? st.dataSource : "--"));
  var screenLabel = st.screenOff ? "Screen Off" : (st.screenLabel || (st.screen !== undefined ? st.screen : "--"));
  setText("fs-screen", screenLabel);
  setText("fs-uptime", st.uptime || formatUptimeLocal(st.uptimeSec));
  if (typeof st.locationLat === 'number' && typeof st.locationLon === 'number') {
    setText("fs-location", st.locationLat.toFixed(4) + ", " + st.locationLon.toFixed(4));
  } else {
    setText("fs-location", "--");
  }
  setText("fs-weather-updated", st.weatherUpdated || "--");

  var heapTotal = st.heapTotal !== undefined ? Number(st.heapTotal) : undefined;
  var heapFree = st.heapFree !== undefined ? Number(st.heapFree) : (st.freeHeap !== undefined ? Number(st.freeHeap) : undefined);
  var heapUsed = st.heapUsed !== undefined ? Number(st.heapUsed) : (isFinite(heapTotal) && isFinite(heapFree) ? heapTotal - heapFree : undefined);
  var heapUsagePct = st.heapUsedPercent;
  setText("fs-ram", formatCapacity(heapTotal, heapFree));
  setText("fs-ram-usage", formatUsage(heapUsed, heapUsagePct));

  var storageTotal = st.fsTotal !== undefined ? Number(st.fsTotal) : undefined;
  var storageFree = st.fsFree !== undefined ? Number(st.fsFree) : (isFinite(storageTotal) && st.fsUsed !== undefined ? storageTotal - Number(st.fsUsed) : undefined);
  var storageUsed = st.fsUsed !== undefined ? Number(st.fsUsed) : (isFinite(storageTotal) && isFinite(storageFree) ? storageTotal - storageFree : undefined);
  var storageUsagePct = st.fsUsedPercent;
  setText("fs-storage", formatCapacity(storageTotal, storageFree));
  setText("fs-storage-usage", formatUsage(storageUsed, storageUsagePct));

  var flashTotal = st.flashTotal !== undefined ? Number(st.flashTotal) : undefined;
  var flashFree = st.flashFree !== undefined ? Number(st.flashFree) : (isFinite(flashTotal) && st.flashUsed !== undefined ? flashTotal - Number(st.flashUsed) : undefined);
  var flashUsed = st.flashUsed !== undefined ? Number(st.flashUsed) : (isFinite(flashTotal) && isFinite(flashFree) ? flashTotal - flashFree : undefined);
  var flashUsagePct = st.flashUsedPercent;
  setText("fs-flash", formatCapacity(flashTotal, flashFree));
  setText("fs-flash-usage", formatUsage(flashUsed, flashUsagePct));

  setText("fs-out-temp", formatTempValue(st.temp));
  var outHum = (window.DATA_SOURCE === 1) ? formatHumidityValue(st.humidity) : formatHumidityValue(st.humidity);
  setText("fs-out-hum", outHum);
  setText("fs-conditions", st.conditions || "--");
  setText("fs-indoor-temp", st.indoorTemp || "--");
  setText("fs-indoor-hum", formatHumidityValue(st.indoorHumidity));
  setText("fs-co2", (st.co2 !== undefined) ? st.co2 + " ppm" : "--");
  setText("fs-aht-temp", st.ahtTemp || "--");
  setText("fs-aht-hum", formatHumidityValue(st.ahtHumidity));
  setText("fs-pressure", st.pressure || "--");
  setText("fs-indoor-eqi", (typeof st.indoorEqi === 'number') ? st.indoorEqi : '--');
  setText("fs-indoor-band", titleCaseText(st.indoorBand));
  setText("fs-indoor-sensor", titleCaseText(st.indoorSensorStatus));
  var sensorAgeText = (typeof st.indoorSensorAgeSec === 'number') ? (st.indoorSensorAgeSec + ' sec old') : '--';
  if (st.indoorSensorDetail) {
    sensorAgeText = sensorAgeText === '--' ? st.indoorSensorDetail : (sensorAgeText + ' | ' + st.indoorSensorDetail);
  }
  setText("fs-indoor-sensor-age", sensorAgeText);
  setText("fs-indoor-freshness", titleCaseText(st.indoorFreshness));
  setText("fs-indoor-trend", titleCaseText(st.indoorTrend));
  setText("fs-indoor-summary", st.indoorSummary || "--");
  setText("fs-indoor-action", st.indoorAction || "--");

  var indoorTempDesc = describeTempC(st.indoorTempRaw);
  if (st.indoorTempSource) indoorTempDesc = indoorTempDesc + " | " + st.indoorTempSource;
  setText("fs-indoor-temp-desc", indoorTempDesc);
  var indoorHumDesc = describeHumidityPct(st.indoorHumidityRaw);
  if (st.indoorHumiditySource) indoorHumDesc = indoorHumDesc + " | " + st.indoorHumiditySource;
  setText("fs-indoor-hum-desc", indoorHumDesc);
  setText("fs-co2-desc", describeCo2(st.co2));
  setText("fs-aht-temp-desc", describeTempC(st.ahtTempRaw));
  setText("fs-aht-hum-desc", describeHumidityPct(st.ahtHumidityRaw));
  setText("fs-pressure-desc", describePressure(st.pressureRaw));
}


function loadFullStatus(background){
  if (fullStatusPending) return;
  fullStatusPending = true;
  var fetchOpts = background ? { wxvSkipWait: true, cache: 'no-store' } : { cache: 'no-store' };
  fetch('/status.json', fetchOpts)
    .then(function(r){
      if (!r.ok) throw new Error('Request failed');
      return r.json();
    })
    .then(function(st){
      renderFullStatus(st);
      setMsg('fullStatusMsg','',true);
    })
    .catch(function(){
      setMsg('fullStatusMsg','Unable to load status',false);
    })
    .finally(function(){
      fullStatusPending = false;
    });
}

var tzList = [];
var worldTimeSelectedIds = [];
var worldTimeCustomCities = [];
var currentEpoch = 0;
var tzOffset = 0;
var tickTimer = null;
var startMs = Date.now();
var settingsTabPanels = [];
var settingsTabButtons = [];
var activeSettingsTabId = '';
var secondarySettingsLoaded = false;
var secondarySettingsLoading = false;
var lastSettingsTimeSnapshot = null;
var lastDateTimeSettingsSnapshot = null;

const COUNTRY_OPTIONS = [
  { label: 'Vietnam (VN)', code: 'VN' },
  { label: 'United States (US)', code: 'US' },
  { label: 'Japan (JP)', code: 'JP' },
  { label: 'Germany (DE)', code: 'DE' },
  { label: 'India (IN)', code: 'IN' },
  { label: 'France (FR)', code: 'FR' },
  { label: 'Canada (CA)', code: 'CA' },
  { label: 'United Kingdom (GB)', code: 'GB' },
  { label: 'Australia (AU)', code: 'AU' },
  { label: 'Brazil (BR)', code: 'BR' },
  { label: 'Custom', code: '' }
];

function populateCountryDropdown(selectEl) {
  if (!selectEl || selectEl.options.length > 0) return;
  COUNTRY_OPTIONS.forEach(function(option, index) {
    var opt = document.createElement('option');
    opt.value = String(index);
    opt.textContent = option.label;
    selectEl.appendChild(opt);
  });
}

function applyCountryCustomAvailability() {
  var selectEl = document.getElementById('owmCountryIndex');
  var customEl = document.getElementById('owmCountryCustom');
  if (!selectEl || !customEl) return;
  var idx = parseInt(selectEl.value, 10);
  if (!isFinite(idx)) idx = 0;
  var isCustom = idx === COUNTRY_OPTIONS.length - 1;
  customEl.disabled = !isCustom;
  customEl.title = isCustom ? '' : 'Selected country already provides its code';
  if (!isCustom) {
    customEl.placeholder = COUNTRY_OPTIONS[idx].code || 'Code';
  } else {
    customEl.placeholder = 'e.g. VN';
  }
}

function activateSettingsTab(targetId){
  if (!targetId) return;
  var panel = document.getElementById(targetId);
  if (!panel || panel.classList.contains('hidden')) return;
  activeSettingsTabId = targetId;
  settingsTabPanels.forEach(function(p){
    p.classList.toggle('tab-hidden', p.id !== targetId);
  });
  settingsTabButtons.forEach(function(btn){
    var active = btn.getAttribute('data-target') === targetId;
    btn.classList.toggle('active', active);
    btn.setAttribute('aria-selected', active ? 'true' : 'false');
  });
  try { localStorage.setItem('wxv.activeSettingsTab', targetId); } catch (e) {}
  if (targetId === 'card-time' || targetId === 'card-worldtime') {
    ensureSecondarySettingsData();
  }
}

function syncSettingsTabsVisibility(){
  if (!settingsTabButtons.length) return;
  var firstVisible = '';
  settingsTabButtons.forEach(function(btn){
    var targetId = btn.getAttribute('data-target');
    var panel = document.getElementById(targetId);
    var unavailable = !panel || panel.classList.contains('hidden');
    btn.classList.toggle('hidden', unavailable);
    btn.disabled = unavailable;
    if (!unavailable && !firstVisible) firstVisible = targetId;
  });
  if (activeSettingsTabId) {
    var activePanel = document.getElementById(activeSettingsTabId);
    if (activePanel && !activePanel.classList.contains('hidden')) {
      activateSettingsTab(activeSettingsTabId);
      return;
    }
  }
  activateSettingsTab(firstVisible);
}

function initSettingsTabs(){
  var tabsWrap = document.getElementById('settingsTabs');
  if (!tabsWrap) return;
  settingsTabPanels = Array.prototype.filter.call(
    document.querySelectorAll('main.container > section.card'),
    function(section){ return !!section; }
  );
  if (!settingsTabPanels.length) return;

  tabsWrap.innerHTML = '';
  settingsTabButtons = [];
  settingsTabPanels.forEach(function(section, idx){
    if (!section.id) section.id = 'settings-card-' + idx;
    section.classList.add('settings-tab-panel');
    var h2 = section.querySelector('h2');
    var label = (h2 && h2.textContent) ? h2.textContent.trim() : ('Section ' + (idx + 1));
    var btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'settings-tab-btn';
    btn.textContent = label;
    btn.setAttribute('role', 'tab');
    btn.setAttribute('aria-controls', section.id);
    btn.setAttribute('data-target', section.id);
    btn.addEventListener('click', function(){
      activateSettingsTab(section.id);
    });
    tabsWrap.appendChild(btn);
    settingsTabButtons.push(btn);
  });

  // Always default Settings page to Device tab when available.
  activeSettingsTabId = 'card-device';
  if (!document.getElementById(activeSettingsTabId)) {
    var preferred = '';
    try { preferred = localStorage.getItem('wxv.activeSettingsTab') || ''; } catch (e) {}
    activeSettingsTabId = preferred;
  }
  settingsTabPanels.forEach(function(section){
    section.classList.add('tab-hidden');
  });
  syncSettingsTabsVisibility();
}

function applyDataSourceVisibility() {
  var selectEl = document.getElementById('dataSource');
  if (!selectEl) return;
  var value = parseInt(selectEl.value, 10);
  if (!isFinite(value)) value = 0;
  var isOwm = value === 0;
  var isWeatherFlow = value === 1;
  var isOpenMeteo = value === 3;
  var isForecastModel = isWeatherFlow || isOpenMeteo;
  var isNone = value === 2;

    var owmCard = document.getElementById('card-owmap');
    if (owmCard) owmCard.classList.toggle('hidden', !isOwm);
    var wfCard = document.getElementById('card-tempest');
    if (wfCard) wfCard.classList.toggle('hidden', !isWeatherFlow);
    var forecastUiCard = document.getElementById('card-forecastui');
    if (forecastUiCard) forecastUiCard.classList.toggle('hidden', !isForecastModel);

  var toggleDisable = function(selector, disabled) {
    var nodes = document.querySelectorAll(selector);
    Array.prototype.forEach.call(nodes, function(el){
      el.disabled = !!disabled;
    });
  };

    toggleDisable('#card-owmap input, #card-owmap select, #card-owmap button', !isOwm);
    toggleDisable('#card-tempest input, #card-tempest select, #card-tempest button', !isWeatherFlow);
    toggleDisable('#card-forecastui input, #card-forecastui select, #card-forecastui button', !isForecastModel);

  if (isOwm) {
    applyCountryCustomAvailability();
  }
  syncSettingsTabsVisibility();
}

function fmtUtc(offsetMin){
  var sign = offsetMin >= 0 ? '+' : '-';
  var m = Math.abs(offsetMin);
  var h = Math.floor(m/60);
  var mi = m % 60;
  return 'UTC' + sign + pad2(h) + ':' + pad2(mi);
}

function applyTimezoneSelection(timeData){
  var t = timeData || lastSettingsTimeSnapshot || {};
  var tzSel = document.getElementById('tzSelect');
  if (!tzSel || !tzList.length) return;
  tzSel.innerHTML = '';
  tzList.forEach(function(z){
    var opt = document.createElement('option');
    opt.value = z.id || '';
    opt.textContent = z.label || (z.city + ' (' + fmtUtc(z.offset) + ')');
    opt.dataset.supportsDst = z.supportsDst ? '1' : '0';
    tzSel.appendChild(opt);
  });
  var tzName = t.tzName || '';
  var idx = -1;
  if (tzName) {
    var lower = tzName.toLowerCase();
    for (var i=0;i<tzList.length;i++){ if ((tzList[i].id || '').toLowerCase() === lower) { idx=i; break; } }
  }
  if (idx < 0) {
    for (var j=0;j<tzList.length;j++){ if (tzList[j].offset === tzOffset) { idx=j; break; } }
  }
  if (idx >= 0) tzSel.selectedIndex = idx;
}

function ensureSecondarySettingsData(forceReload){
  if (forceReload === void 0) forceReload = false;
  if (secondarySettingsLoading) return Promise.resolve();
  if (secondarySettingsLoaded && !forceReload) {
    applyTimezoneSelection(lastSettingsTimeSnapshot);
    applyAutoDstAvailability();
    return Promise.resolve();
  }
  secondarySettingsLoading = true;
  return fetch('/timezones.json', { wxvSkipWait: true, cache: 'no-store' })
    .then(function(r){ return r.ok ? r.json() : []; })
    .catch(function(){ return []; })
    .then(function(timezones){
      tzList = (timezones || []).map(function(item){
        if (!item) return item;
        item.supportsDst = !!item.supportsDst;
        return item;
      });
      populateWorldCustomTzSelect();
      applyTimezoneSelection(lastSettingsTimeSnapshot);
      return fetch('/worldtime.json', { wxvSkipWait: true, cache: 'no-store' })
        .then(function(r){ return r.ok ? r.json() : null; })
        .catch(function(){ return null; })
        .then(function(legacyWorldTime){
          return fetch('/api/app/settings/world-time', { wxvSkipWait: true, cache: 'no-store' })
            .then(function(r){ return r.ok ? r.json() : null; })
            .catch(function(){ return null; })
            .then(function(appWorldTime){
              return appWorldTime || legacyWorldTime || { ids: [] };
            });
        });
    })
    .then(function(worldtime){
      renderWorldTimeSettings(worldtime || { ids: [] });
      secondarySettingsLoaded = true;
      applyTimezoneModeUI();
      applyAutoDstAvailability();
    })
    .catch(function(err){
      console.warn('Secondary settings load failed:', err);
    })
    .finally(function(){
      secondarySettingsLoading = false;
    });
}

function formatDate(d, fmt){
  var y=d.getFullYear(), mo=pad2(d.getMonth()+1), da=pad2(d.getDate());
  if (fmt==1) return mo+'/'+da+'/'+y;
  if (fmt==2) return da+'/'+mo+'/'+y;
  return y+'-'+mo+'-'+da;
}
function renderClock(){
  var localMs = (currentEpoch + tzOffset*60) * 1000 + (Date.now() - startMs);
  var d = new Date(localMs);
  var hh = pad2(d.getHours()), mm = pad2(d.getMinutes()), ss = pad2(d.getSeconds());
  var fmtEl = document.getElementById('dateFmt');
  var fmt = fmtEl ? +fmtEl.value : 0;
  var el = document.getElementById('deviceTime');
  if (el) el.textContent = hh+':'+mm+':'+ss+'  '+formatDate(d, fmt);
}

function applyAutoBrightnessUI(){
  var abEl = document.getElementById('autoBrightness');
  var b = document.getElementById('brightness');
  if (!abEl || !b) return;
  var ab = +abEl.value;
  b.disabled = (ab === 1);
  b.title = (ab === 1) ? 'Disabled when Auto Brightness is ON' : '';
}

function applyTemperatureUnitUI(convertExisting){
  var tempUnitEl = byId('uTemp');
  var tempOffsetEl = byId('tempOffset');
  var tempAlertEl = byId('envAlertTempThreshold');
  var tempOffsetLabel = document.querySelector('label[for="tempOffset"]');
  var tempAlertLabel = document.querySelector('label[for="envAlertTempThreshold"]');
  if (!tempUnitEl) return;

  var nextUnit = +(tempUnitEl.value ?? 0);
  var currentOffsetUnit = tempOffsetEl ? +(tempOffsetEl.dataset.unit ?? nextUnit) : nextUnit;
  var currentAlertUnit = tempAlertEl ? +(tempAlertEl.dataset.unit ?? nextUnit) : nextUnit;

  if (tempOffsetLabel) tempOffsetLabel.innerHTML = nextUnit === 1 ? 'Temp Offset (&deg;F)' : 'Temp Offset (&deg;C)';
  if (tempAlertLabel) tempAlertLabel.innerHTML = nextUnit === 1 ? 'Temp Alert (&deg;F)' : 'Temp Alert (&deg;C)';

  if (tempOffsetEl) {
    var offsetVal = parseFloat(tempOffsetEl.value);
    if (!isFinite(offsetVal)) offsetVal = 0;
    if (convertExisting && currentOffsetUnit !== nextUnit) {
      offsetVal = (nextUnit === 1) ? (offsetVal * 9 / 5) : (offsetVal * 5 / 9);
    }
    var minOffset = nextUnit === 1 ? (-10 * 9 / 5) : -10;
    var maxOffset = nextUnit === 1 ? (10 * 9 / 5) : 10;
    tempOffsetEl.step = '0.1';
    tempOffsetEl.min = minOffset.toFixed(1);
    tempOffsetEl.max = maxOffset.toFixed(1);
    tempOffsetEl.value = clamp(offsetVal, minOffset, maxOffset).toFixed(1);
    tempOffsetEl.dataset.unit = String(nextUnit);
  }

  if (tempAlertEl) {
    var alertVal = parseFloat(tempAlertEl.value);
    if (!isFinite(alertVal)) alertVal = (nextUnit === 1 ? 79.7 : 26.5);
    if (convertExisting && currentAlertUnit !== nextUnit) {
      alertVal = (nextUnit === 1) ? ((alertVal * 9 / 5) + 32) : ((alertVal - 32) * 5 / 9);
    }
    var minAlert = nextUnit === 1 ? 50 : 10;
    var maxAlert = nextUnit === 1 ? 122 : 50;
    tempAlertEl.step = '0.1';
    tempAlertEl.min = minAlert.toFixed(1);
    tempAlertEl.max = maxAlert.toFixed(1);
    tempAlertEl.value = clamp(alertVal, minAlert, maxAlert).toFixed(1);
    tempAlertEl.dataset.unit = String(nextUnit);
  }
}

function applyAutoThemeUI(){
  var modeEl = document.getElementById('autoThemeSchedule');
  var dayEl = document.getElementById('dayThemeStart');
  var nightEl = document.getElementById('nightThemeStart');
  var luxEl = document.getElementById('themeLightThreshold');
  var themeEl = document.getElementById('theme');
  var rowManual = document.querySelectorAll('[data-theme-mode="manual"]');
  var rowScheduled = document.querySelectorAll('[data-theme-mode="scheduled"]');
  var rowAmbient = document.querySelectorAll('[data-theme-mode="ambient"]');
  if (!modeEl) return;
  var modeVal = parseInt(modeEl.value, 10);
  if (!isFinite(modeVal)) modeVal = 0;
  var scheduled = (modeVal === 1);
  var ambient = (modeVal === 2);
  var manual = (modeVal === 0);

  var toggleRows = function(nodes, show){
    Array.prototype.forEach.call(nodes, function(node){
      if (!node) return;
      node.classList.toggle('hidden', !show);
      var input = node.querySelector('input, select');
      if (input) {
        input.disabled = !show;
        input.title = show ? '' : 'Hidden for this Theme Mode';
      }
    });
  };

  toggleRows(rowManual, manual);
  toggleRows(rowScheduled, scheduled);
  toggleRows(rowAmbient, ambient);

  if (dayEl) {
    dayEl.disabled = !scheduled;
    dayEl.title = scheduled ? '' : 'Enable Theme Mode = Scheduled to edit times';
  }
  if (nightEl) {
    nightEl.disabled = !scheduled;
    nightEl.title = scheduled ? '' : 'Enable Theme Mode = Scheduled to edit times';
  }
  if (luxEl) {
    luxEl.disabled = !ambient;
    luxEl.title = ambient ? '' : 'Enable Theme Mode = Light Sensor to edit threshold';
  }
  if (themeEl) {
    themeEl.disabled = !manual;
    themeEl.title = manual ? '' : 'Theme is editable only in Manual mode (still shows current selection)';
  }
}

function applyAutoDstAvailability(){
  var tzModeEl = document.getElementById('tzMode');
  var autoMode = tzModeEl && parseInt(tzModeEl.value, 10) === 0;
  var tzSel = document.getElementById('tzSelect');
  var autoDstEl = document.getElementById('autoDst');
  var autoDstHelpEl = document.getElementById('autoDstHelp');
  if (!tzSel || !autoDstEl) return;
  if (autoMode){
    autoDstEl.disabled = true;
    autoDstEl.title = 'Managed automatically from Device Location';
    if (autoDstHelpEl) autoDstHelpEl.textContent = 'Timezone and DST are managed automatically from Device Location.';
    return;
  }
  var idx = tzSel.selectedIndex;
  var supports = false;
  if (idx >= 0 && idx < tzList.length){
    supports = !!tzList[idx].supportsDst;
  }
  if (!supports){
    autoDstEl.value = '0';
    autoDstEl.disabled = true;
    autoDstEl.title = 'DST not observed in this timezone';
    if (autoDstHelpEl) autoDstHelpEl.textContent = 'DST is not observed in this timezone.';
  } else {
    autoDstEl.disabled = false;
    autoDstEl.title = '';
    if (autoDstHelpEl) autoDstHelpEl.textContent = 'Automatically adjusts when the selected timezone observes DST.';
  }
}

var indexStatusPending = false;

function loadIndexStatus(background){
  if (indexStatusPending) return;
  indexStatusPending = true;
  var fetchOpts = background ? { cache: 'no-store', wxvSkipWait: true } : { cache: 'no-store' };
  fetch('/status-brief.json', fetchOpts)
    .then(function(r){
      if (!r.ok) throw new Error("Status fetch failed");
      return r.json();
    })
    .then(function(st){
      var el;
      el = document.getElementById('st-ssid');
      if (el) el.innerText = st.wifiSSID || '--';
      el = document.getElementById('st-ip');
      if (el) el.innerText = st.ip || '--';
      el = document.getElementById('st-temp');
        if (el) el.innerText = formatTempValue(st.temp);
        el = document.getElementById('st-humd');
        if (el) el.innerText = formatHumidityValue(st.humidity);
      el = document.getElementById('st-time');
      if (el) el.innerText = st.time || '--';
      el = document.getElementById('st-loc');
      if (el) {
        if (typeof st.locationLat === 'number' && typeof st.locationLon === 'number') {
          el.innerText = st.locationLat.toFixed(4) + ', ' + st.locationLon.toFixed(4);
        } else {
          el.innerText = '--';
        }
      }
      el = document.getElementById('st-updated');
      if (el) el.innerText = st.weatherUpdated || '--';
      var tzEl = document.getElementById('st-tz');
      if (tzEl) {
        var name = st.tzLabel || st.tzName || '';
        var offset = (typeof st.tzOffset === 'number') ? fmtUtc(st.tzOffset) : '';
        tzEl.textContent = name ? (name + (offset ? ' (' + offset + ')' : '')) : (offset || '--');
      }
    })
    .catch(function(e){
      console.warn("Status load failed:", e);
    })
    .finally(function(){
      indexStatusPending = false;
    });
}
function loadAll(background){
  var fetchOpts = background ? { wxvSkipWait: true } : undefined;
  var loadToken = ++settingsLoadToken;
  secondarySettingsLoaded = false;
  fetch('/settings.json', fetchOpts)
  .then(function(r){ return r.json(); })
  .then(function(s){
    return fetch('/time.json', fetchOpts)
      .then(function(r){ return r.json(); })
      .catch(function(){ return {epoch:0,tzOffset:0,tzName:'Custom',dateFmt:0,ntpServer:'pool.ntp.org'}; })
      .then(function(t){
        return fetch('/api/app/settings/datetime', fetchOpts)
          .then(function(r){ return r.ok ? r.json() : null; })
          .catch(function(){ return null; })
          .then(function(dt){ return { s: s, t: t, dt: dt || {} }; });
      });
  })
  .then(function(results){
    if (loadToken !== settingsLoadToken) return;
    var s = results.s, t = results.t, dt = results.dt || {};
    lastSettingsTimeSnapshot = t;
    lastDateTimeSettingsSnapshot = dt;

    var wifiSSIDEl = document.getElementById('wifiSSID');
    if (wifiSSIDEl) wifiSSIDEl.value = s.wifiSSID || '';
    var wifiPassEl = document.getElementById('wifiPass');
    if (wifiPassEl) wifiPassEl.value = s.wifiPass || '';
    var dayFormatEl = document.getElementById('dayFormat');
    if (dayFormatEl) dayFormatEl.value = (typeof s.dayFormat !== 'undefined' ? s.dayFormat : 0);
    var dataSourceEl = document.getElementById('dataSource');
    if (dataSourceEl) {
      var dsValue = (typeof s.dataSource !== 'undefined')
        ? s.dataSource
        : (typeof s.forecastSrc !== 'undefined' ? s.forecastSrc : 0);
      dsValue = parseInt(dsValue, 10);
      if (!isFinite(dsValue)) dsValue = 0;
      if (dsValue < 0 || dsValue > 3) dsValue = 0;
      dataSourceEl.value = String(dsValue);
      applyDataSourceVisibility();
    }
    var autoRotateEl = document.getElementById('autoRotate');
    if (autoRotateEl) autoRotateEl.value = (typeof s.autoRotate !== 'undefined' ? s.autoRotate : 1);
    var autoRotateIntervalEl = document.getElementById('autoRotateInterval');
    if (autoRotateIntervalEl) {
      var autoRotateIntervalVal = parseInt(s.autoRotateInterval, 10);
      if (!isFinite(autoRotateIntervalVal)) {
        autoRotateIntervalVal = parseInt(autoRotateIntervalEl.getAttribute('placeholder') || '15', 10);
      }
      if (!isFinite(autoRotateIntervalVal)) autoRotateIntervalVal = 15;
      if (autoRotateIntervalVal < 5) autoRotateIntervalVal = 5;
      if (autoRotateIntervalVal > 300) autoRotateIntervalVal = 300;
      autoRotateIntervalEl.value = autoRotateIntervalVal;
    }
    var manualScreenEl = document.getElementById('manualScreen');
    if (manualScreenEl) manualScreenEl.value = (typeof s.manualScreen !== 'undefined' ? s.manualScreen : 0);

    if (s.units){
      var uTempEl = document.getElementById('uTemp');
      if (uTempEl) uTempEl.value = (typeof s.units.temp !== 'undefined' ? s.units.temp : 0);
      var uWindEl = document.getElementById('uWind');
      if (uWindEl) uWindEl.value = (typeof s.units.wind !== 'undefined' ? s.units.wind : 0);
      var uPressEl = document.getElementById('uPress');
      if (uPressEl) uPressEl.value = (typeof s.units.press !== 'undefined' ? s.units.press : 0);
      var uPrecipEl = document.getElementById('uPrecip');
      if (uPrecipEl) uPrecipEl.value = (typeof s.units.precip !== 'undefined' ? s.units.precip : 0);
      var uDistanceEl = document.getElementById('uDistance');
      if (uDistanceEl) uDistanceEl.value = (typeof s.units.distance !== 'undefined' ? s.units.distance : 1);
      var uClockEl = document.getElementById('uClock');
      if (uClockEl) uClockEl.value = (s.units.clock24h ? 1 : 0);
      alarmClockIs24 = !!s.units.clock24h;
      applyAlarmHourFormat(alarmClockIs24);
  }

  var themeEl = document.getElementById('theme');
  if (themeEl) themeEl.value = (typeof s.theme !== 'undefined' ? s.theme : 0);
  var autoThemeEl = document.getElementById('autoThemeSchedule');
  if (autoThemeEl) {
    var modeVal = (typeof s.autoThemeMode !== 'undefined') ? s.autoThemeMode : (s.autoThemeSchedule ? 1 : 0);
    modeVal = parseInt(modeVal, 10);
    if (!isFinite(modeVal) || modeVal < 0 || modeVal > 2) modeVal = 0;
    autoThemeEl.value = modeVal;
  }
  var dayThemeEl = document.getElementById('dayThemeStart');
  if (dayThemeEl) dayThemeEl.value = minutesToTimeString((typeof s.dayThemeStart !== 'undefined') ? s.dayThemeStart : 360);
  var nightThemeEl = document.getElementById('nightThemeStart');
  if (nightThemeEl) nightThemeEl.value = minutesToTimeString((typeof s.nightThemeStart !== 'undefined') ? s.nightThemeStart : 1200);
  var lightThrEl = document.getElementById('themeLightThreshold');
  if (lightThrEl) {
    var thr = (typeof s.themeLightThreshold !== 'undefined') ? s.themeLightThreshold : 20;
    lightThrEl.value = thr;
  }
  var luxLabel = document.getElementById('currentLuxLabel');
  setCurrentLuxLabel((s.currentLux !== undefined) ? s.currentLux : s.lux);
  var brightnessEl = document.getElementById('brightness');
  if (brightnessEl) brightnessEl.value = (typeof s.brightness !== 'undefined' ? s.brightness : 10);
    var autoBrightnessEl = document.getElementById('autoBrightness');
    if (autoBrightnessEl) autoBrightnessEl.value = (s.autoBrightness ? 1 : 0);
    var returnToDefaultEl = document.getElementById('returnToDefaultSec');
    if (returnToDefaultEl) {
      var returnToDefaultVal = parseInt(s.returnToDefaultSec, 10);
      if (!isFinite(returnToDefaultVal) || returnToDefaultVal < 0) returnToDefaultVal = 0;
      returnToDefaultEl.value = String(returnToDefaultVal);
      if (returnToDefaultEl.value !== String(returnToDefaultVal)) returnToDefaultEl.value = '0';
    }
    var splashDurationEl = document.getElementById('splashDuration');
    if (splashDurationEl) splashDurationEl.value = (typeof s.splashDuration !== 'undefined' ? s.splashDuration : 3);
    var scrollLevelEl = document.getElementById('scrollLevel');
    if (scrollLevelEl) scrollLevelEl.value = (typeof s.scrollLevel !== 'undefined' ? s.scrollLevel : 7);
    var customMsgEl = document.getElementById('customMsg');
    if (customMsgEl) customMsgEl.value = (typeof s.customMsg !== 'undefined' ? s.customMsg : '');
    applyAutoBrightnessUI();
    applyAutoThemeUI();

    var owmCityEl = document.getElementById('owmCity');
    if (owmCityEl) owmCityEl.value = s.owmCity || '';
    var owmApiKeyEl = document.getElementById('owmApiKey');
    if (owmApiKeyEl) owmApiKeyEl.value = s.owmApiKey || '';
    var owmCountryIndexEl = document.getElementById('owmCountryIndex');
    if (owmCountryIndexEl) {
      populateCountryDropdown(owmCountryIndexEl);
      var storedIndex = (typeof s.owmCountryIndex !== 'undefined' ? s.owmCountryIndex : 0);
      if (storedIndex < 0 || storedIndex >= COUNTRY_OPTIONS.length) storedIndex = 0;
      owmCountryIndexEl.value = String(storedIndex);
    }
    var owmCountryCustomEl = document.getElementById('owmCountryCustom');
    if (owmCountryCustomEl) owmCountryCustomEl.value = s.owmCountryCustom || '';
    applyCountryCustomAvailability();

    var wfTokenEl = document.getElementById('wfToken');
    if (wfTokenEl) wfTokenEl.value = s.wfToken || '';
    var wfStationIdEl = document.getElementById('wfStationId');
    if (wfStationIdEl) wfStationIdEl.value = s.wfStationId || '';

    if (s.forecastUi) {
      var fcLinesEl = document.getElementById('forecastLinesPerDay');
      if (fcLinesEl) fcLinesEl.value = (typeof s.forecastUi.linesPerDay !== 'undefined') ? String(s.forecastUi.linesPerDay) : '3';
      var fcPauseEl = document.getElementById('forecastPauseMs');
      if (fcPauseEl) fcPauseEl.value = (typeof s.forecastUi.pauseMs !== 'undefined') ? String(s.forecastUi.pauseMs) : '3000';
      var fcIconEl = document.getElementById('forecastIconSize');
      if (fcIconEl) fcIconEl.value = (typeof s.forecastUi.iconSize !== 'undefined') ? String(s.forecastUi.iconSize) : '16';
    }

    var tempOffsetEl = document.getElementById('tempOffset');
    var tempUnit = (s.units && typeof s.units.temp !== 'undefined') ? s.units.temp : 0;
    if (tempOffsetEl) {
      var displayOffset = (typeof s.tempOffset !== 'undefined') ? Number(s.tempOffset) : 0;
      tempOffsetEl.value = isFinite(displayOffset) ? displayOffset.toFixed(1) : '0.0';
      tempOffsetEl.dataset.unit = String(tempUnit);
    }
    var tempAlertEl = document.getElementById('envAlertTempThreshold');
    if (tempAlertEl) {
      var displayAlert = (typeof s.envAlertTempThreshold !== 'undefined') ? Number(s.envAlertTempThreshold) : (tempUnit === 1 ? 79.7 : 26.5);
      tempAlertEl.value = isFinite(displayAlert) ? displayAlert.toFixed(1) : (tempUnit === 1 ? '79.7' : '26.5');
      tempAlertEl.dataset.unit = String(tempUnit);
    }
    applyTemperatureUnitUI(false);
    var humOffsetEl = document.getElementById('humOffset');
    if (humOffsetEl) humOffsetEl.value = (typeof s.humOffset !== 'undefined' ? s.humOffset : 0);
    var lightGainEl = document.getElementById('lightGain');
    if (lightGainEl) lightGainEl.value = (typeof s.lightGain !== 'undefined' ? s.lightGain : 100);
    var co2AlertEl = document.getElementById('envAlertCo2Threshold');
    if (co2AlertEl) co2AlertEl.value = (typeof s.envAlertCo2Threshold !== 'undefined' ? s.envAlertCo2Threshold : 1200);
    var co2EnabledEl = document.getElementById('envAlertCo2Enabled');
    if (co2EnabledEl) co2EnabledEl.value = (s.envAlertCo2Enabled === false || s.envAlertCo2Enabled === 0) ? '0' : '1';
    var tempEnabledEl = document.getElementById('envAlertTempEnabled');
    if (tempEnabledEl) tempEnabledEl.value = (s.envAlertTempEnabled === false || s.envAlertTempEnabled === 0) ? '0' : '1';
    var humEnabledEl = document.getElementById('envAlertHumidityEnabled');
    if (humEnabledEl) humEnabledEl.value = (s.envAlertHumidityEnabled === false || s.envAlertHumidityEnabled === 0) ? '0' : '1';
    var humLowAlertEl = document.getElementById('envAlertHumidityLowThreshold');
    if (humLowAlertEl) humLowAlertEl.value = (typeof s.envAlertHumidityLowThreshold !== 'undefined' ? s.envAlertHumidityLowThreshold : 30);
    var humHighAlertEl = document.getElementById('envAlertHumidityHighThreshold');
    if (humHighAlertEl) humHighAlertEl.value = (typeof s.envAlertHumidityHighThreshold !== 'undefined' ? s.envAlertHumidityHighThreshold : 60);
    var speakerVolEl = document.getElementById('speakerVolume');
    if (speakerVolEl) speakerVolEl.value = (typeof s.speakerVolume !== 'undefined' ? s.speakerVolume : (typeof s.buzzerVolume !== 'undefined' ? s.buzzerVolume : 100));
    var notificationVolEl = document.getElementById('notificationVolume');
    if (notificationVolEl) notificationVolEl.value = (typeof s.notificationVolume !== 'undefined') ? s.notificationVolume : 50;
    // Alarms
    if (Array.isArray(s.alarms))
    {
      s.alarms.forEach(function(a, idx){
        if (!a) return;
        var i = idx + 1;
        var en = document.getElementById('alarm'+i+'Enabled');
        if (en) en.value = a.enabled ? '1' : '0';
        var hh = document.getElementById('alarm'+i+'Hour');
        var hourVal = (typeof a.hour === 'number') ? a.hour : 0;
        setAlarmHourInputs(i, hourVal, alarmClockIs24);
        var mm = document.getElementById('alarm'+i+'Minute');
        if (mm) mm.value = (typeof a.minute === 'number') ? a.minute : 0;
        var rep = document.getElementById('alarm'+i+'Repeat');
        if (rep) rep.value = (typeof a.repeat === 'number') ? a.repeat : 0;
        var wd = document.getElementById('alarm'+i+'Weekday');
        if (wd) wd.value = (typeof a.weekDay === 'number') ? a.weekDay : 0;
      });
    }
    var alarmSoundEl = document.getElementById('alarmSoundMode');
    if (alarmSoundEl) alarmSoundEl.value = (typeof s.alarmSound !== 'undefined') ? s.alarmSound : 0;
    var mp3VolumeEl = document.getElementById('mp3Volume');
    if (mp3VolumeEl) mp3VolumeEl.value = (typeof s.mp3Volume !== 'undefined') ? s.mp3Volume : 50;
    var alarmVolumeEl = document.getElementById('alarmVolume');
    if (alarmVolumeEl) alarmVolumeEl.value = (typeof s.alarmVolume !== 'undefined') ? s.alarmVolume : 50;
    var mp3ModeEl = document.getElementById('mp3Mode');
    if (mp3ModeEl) mp3ModeEl.value = (typeof s.mp3Mode !== 'undefined') ? s.mp3Mode : 0;
    // NOAA
    if (s.noaa) {
      var nEn = document.getElementById('noaaEnabled');
      if (nEn) nEn.value = s.noaa.enabled ? '1' : '0';
      var nSource = document.getElementById('noaaSource');
      if (nSource) nSource.value = (typeof s.noaa.source === 'number') ? String(s.noaa.source) : '0';
    }

    currentEpoch = t.epoch || Math.floor(Date.now()/1000);
    tzOffset = (typeof t.tzOffset !== 'undefined' ? t.tzOffset : 0);
    var dfEl = document.getElementById('dateFmt');
    if (dfEl) dfEl.value = (typeof dt.dateFormat !== 'undefined' ? dt.dateFormat : (typeof t.dateFmt !== 'undefined' ? t.dateFmt : 0));
    applyNtpFields(dt);
    setManualDateTimeFields(currentEpoch, tzOffset);

    var tzModeEl = document.getElementById('tzMode');
    if (tzModeEl) tzModeEl.value = (dt.autoByLocation || dt.timezoneMode === 0 || t.tzAutoByLocation) ? '0' : '1';
    applyTimezoneSelection({
      tzName: (typeof dt.timezone !== 'undefined') ? dt.timezone : t.tzName,
      tzOffset: (typeof dt.tzOffset !== 'undefined') ? dt.tzOffset : t.tzOffset
    });
    var tzNameTag = document.getElementById('tzNameTag');
    if (tzNameTag) { tzNameTag.textContent = 'TZ: ' + (t.tzLabel || dt.timezone || t.tzName || 'Custom'); }
    var tzOffsetTag = document.getElementById('tzOffsetTag');
    if (tzOffsetTag) tzOffsetTag.textContent = fmtUtc(tzOffset);
    var autoDstEl = document.getElementById('autoDst');
    if (autoDstEl) {
      autoDstEl.value = ((typeof dt.autoDst !== 'undefined' ? dt.autoDst : t.tzAutoDst) ? '1' : '0');
    }
    applyTimezoneModeUI();
    applyAutoDstAvailability();

    startMs = Date.now();
    if (tickTimer) clearInterval(tickTimer);
    tickTimer = setInterval(renderClock, 1000);
    renderClock();

    // OTA upload handler
    var otaBtn = document.getElementById('btnUploadOta');
    if (otaBtn) {
      otaBtn.addEventListener('click', uploadOtaFirmware);
    }
    if (activeSettingsTabId === 'card-time' || activeSettingsTabId === 'card-worldtime') {
      ensureSecondarySettingsData();
    }
    loadLocationSettings(loadToken, fetchOpts);
  });
}

function setCurrentLuxLabel(value){
  var luxLabel = document.getElementById('currentLuxLabel');
  if (!luxLabel) return;
  var luxVal = Number(value);
  var luxText = (isFinite(luxVal)) ? luxVal.toFixed(1) : '--';
  luxLabel.textContent = 'Current: ' + luxText;
}

async function loadLocationSettings(loadToken, fetchOpts){
  try {
    var res = await fetch('/api/app/settings/location', fetchOpts);
    if (!res.ok) throw new Error('location unavailable');
    var s = await res.json();
    if (loadToken !== settingsLoadToken) return;
    applyLocationSettingsToForm(s);
  } catch (err) {
    console.warn('Unable to load location settings', err);
  }
}

function applyTimezoneModeUI(){
  var modeEl = document.getElementById('tzMode');
  if (!modeEl) return;
  var mode = parseInt(modeEl.value, 10);
  if (!isFinite(mode) || mode < 0 || mode > 1) mode = 1;
  var autoMode = mode === 0;
  var tzSel = document.getElementById('tzSelect');
  var autoDstEl = document.getElementById('autoDst');
  var statusEl = document.getElementById('tzAutoStatus');
  if (tzSel) {
    tzSel.disabled = autoMode;
    tzSel.title = autoMode ? 'Timezone is managed automatically from Device Location' : '';
  }
  if (statusEl) {
    statusEl.value = autoMode
      ? 'Auto mode uses resolved Device Location coordinates to select timezone.'
      : 'Manual mode uses the selected timezone from the list below.';
  }
  applyAutoDstAvailability();
}

function refreshCurrentLuxFromStatus(){
  fetch('/status.json')
    .then(function(r){ return r.ok ? r.json() : null; })
    .then(function(data){
      if (!data) return;
      if (data.lux !== undefined) setCurrentLuxLabel(data.lux);
    })
    .catch(function(){});
}

async function uploadOtaFirmware(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  var fileInput = document.getElementById('otaFile');
  if (!fileInput || !fileInput.files || fileInput.files.length === 0) {
    setMsg('otaMsg', 'Choose a firmware .bin file first.', false);
    return;
  }
  var file = fileInput.files[0];
  setMsg('otaMsg', 'Uploading...', true);
  var btn = document.getElementById('btnUploadOta');
  if (btn) btn.disabled = true;
  var progRow = document.getElementById('otaProgressRow');
  var progBar = document.getElementById('otaProgressBar');
  if (progRow) progRow.style.display = '';
  if (progBar) progBar.style.width = '0%';
  await new Promise(function(resolve){
    var uploaded = false;
    var xhr = new XMLHttpRequest();
    xhr.open('POST', '/update', true);
    xhr.upload.onprogress = function(ev){
      if (ev.lengthComputable && progBar){
        var pct = Math.min(100, Math.round(ev.loaded / ev.total * 100));
        progBar.style.width = pct + '%';
      }
    };
    xhr.upload.onload = function(){
      uploaded = true;
      if (progBar) progBar.style.width = '100%';
      setMsg('otaMsg', 'Upload sent. Waiting for device...', true);
    };
    xhr.onreadystatechange = function(){
      if (xhr.readyState !== 4) return;
      if (xhr.status >= 200 && xhr.status < 300){
        if (progBar) progBar.style.width = '100%';
        setMsg('otaMsg', 'Upload complete. Device will reboot shortly...', true);
        pollForOtaReturn(0, btn);
      } else if (uploaded && xhr.status === 0) {
        if (progBar) progBar.style.width = '100%';
        setMsg('otaMsg', 'Upload sent. Device is rebooting...', true);
        pollForOtaReturn(0, btn);
      } else {
        setMsg('otaMsg', 'OTA failed: ' + (xhr.responseText || xhr.statusText || xhr.status), false);
        if (btn) btn.disabled = false;
        if (progRow) progRow.style.display = 'none';
        if (progBar) progBar.style.width = '0%';
      }
      resolve();
    };
    xhr.onerror = function(){
      if (uploaded){
        if (progBar) progBar.style.width = '100%';
        setMsg('otaMsg', 'Upload sent. Device is rebooting...', true);
        pollForOtaReturn(0, btn);
      } else {
        setMsg('otaMsg', 'OTA failed: network error', false);
        if (btn) btn.disabled = false;
        if (progRow) progRow.style.display = 'none';
        if (progBar) progBar.style.width = '0%';
      }
      resolve();
    };
    var form = new FormData();
    form.append('firmware', file, file.name);
    xhr.send(form);
  });
}

function pollForOtaReturn(attempt, btn){
  if (attempt > 40){
    setMsg('otaMsg', 'Device did not come back. Power-cycle if needed.', false);
    if (btn) btn.disabled = false;
    return;
  }
  setTimeout(function(){
    fetch('/status.json', { cache: 'no-store' })
      .then(function(res){
        if (!res.ok) throw new Error('offline');
        return res.json();
      })
      .then(function(){
        setMsg('otaMsg', 'Upgrade complete. New firmware is running.', true);
      })
      .catch(function(){
        pollForOtaReturn(attempt + 1, btn);
      });
  }, 1000);
}


function readSettingsForm() {
  function getTimeMinutes(id, fallback){
    var el = byId(id);
    var value = el ? el.value : '';
    if (!value && el && el.getAttribute('value')) value = el.getAttribute('value');
    return timeStringToMinutes(value, fallback);
  }

  var autoRotateIntervalEl = byId('autoRotateInterval');
  var autoRotateInterval = parseInt(autoRotateIntervalEl && autoRotateIntervalEl.value, 10);
  if (!isFinite(autoRotateInterval)) autoRotateInterval = parseInt(autoRotateIntervalEl && autoRotateIntervalEl.getAttribute('placeholder') || '15', 10);
  if (!isFinite(autoRotateInterval)) autoRotateInterval = 15;
  autoRotateInterval = Math.min(300, Math.max(5, autoRotateInterval));
  if (autoRotateIntervalEl) autoRotateIntervalEl.value = autoRotateInterval;

  var splashDurationEl = byId('splashDuration');
  var splashDuration = parseInt(splashDurationEl && splashDurationEl.value, 10);
  if (!isFinite(splashDuration)) splashDuration = parseInt(splashDurationEl && splashDurationEl.getAttribute('placeholder') || '3', 10);
  if (!isFinite(splashDuration)) splashDuration = 3;
  splashDuration = Math.min(10, Math.max(1, splashDuration));
  if (splashDurationEl) splashDurationEl.value = splashDuration;

  return {
    wifiSSID: (byId('wifiSSID')?.value || '').trim(),
    wifiPass: byId('wifiPass')?.value || '',
    units: {
      temp:   +(byId('uTemp')?.value ?? 0),
      wind:   +(byId('uWind')?.value ?? 0),
      press:  +(byId('uPress')?.value ?? 0),
      precip: +(byId('uPrecip')?.value ?? 0),
      distance: +(byId('uDistance')?.value ?? 1),
      clock24h: +(byId('uClock')?.value ?? 1) === 1
    },
    dayFormat:   +(byId('dayFormat')?.value ?? 0),
    dataSource:  (function(){
      var val = parseInt(byId('dataSource')?.value, 10);
      if (!isFinite(val)) val = 0;
      if (val < 0 || val > 3) val = 0;
      return val;
    })(),
    autoRotate:  +(byId('autoRotate')?.value ?? 1),
    autoRotateInterval: autoRotateInterval,
    manualScreen:+(byId('manualScreen')?.value ?? 0),
    theme:       +(byId('theme')?.value ?? 0),
    autoThemeMode: +(byId('autoThemeSchedule')?.value ?? 0),
    autoThemeSchedule: (+(byId('autoThemeSchedule')?.value ?? 0) === 1) ? 1 : 0, // legacy fallback for older firmware
    themeLightThreshold: (function(){
      var thr = +(byId('themeLightThreshold')?.value ?? 20);
      if (!isFinite(thr)) thr = 20;
      thr = clamp(thr, 1, 5000);
      var el = byId('themeLightThreshold');
      if (el) el.value = thr;
      return thr;
    })(),
    dayThemeStart: getTimeMinutes('dayThemeStart', 360),
    nightThemeStart: getTimeMinutes('nightThemeStart', 1200),
    brightness:  +(byId('brightness')?.value ?? 10),
    autoBrightness: +(byId('autoBrightness')?.value ?? 0),
    returnToDefaultSec: (function(){
      var v = parseInt(byId('returnToDefaultSec')?.value ?? 0, 10);
      if (!isFinite(v)) v = 0;
      v = clamp(v, 0, 3600);
      var el = byId('returnToDefaultSec');
      if (el) el.value = String(v);
      return v;
    })(),
    splashDuration: splashDuration,
    scrollLevel: +(byId('scrollLevel')?.value ?? 7),
    customMsg:   byId('customMsg')?.value || '',
    owmCity:          (byId('owmCity')?.value || '').trim(),
    owmCountryIndex:  +(byId('owmCountryIndex')?.value ?? 0),
    owmCountryCustom: (byId('owmCountryCustom')?.value || '').trim(),
    owmApiKey:        (byId('owmApiKey')?.value || '').trim(),
    wfToken:          (byId('wfToken')?.value || '').trim(),
    wfStationId:      (byId('wfStationId')?.value || '').trim(),
    tempOffset:  +(byId('tempOffset')?.value ?? 0),
    humOffset:   +(byId('humOffset')?.value ?? 0),
    lightGain:   (function(){
      var lg = +(byId('lightGain')?.value ?? 100);
      if (!isFinite(lg)) lg = 100;
      lg = clamp(lg, 1, 300);
      var el = byId('lightGain');
      if (el) el.value = lg;
      return lg;
    })(),
    envAlertCo2Threshold: (function(){
      var v = +(byId('envAlertCo2Threshold')?.value ?? 1200);
      if (!isFinite(v)) v = 1200;
      v = clamp(Math.round(v / 50) * 50, 400, 5000);
      var el = byId('envAlertCo2Threshold');
      if (el) el.value = v;
      return v;
    })(),
    envAlertCo2Enabled: +(byId('envAlertCo2Enabled')?.value ?? 1) === 1,
    envAlertTempThreshold: (function(){
      var v = +(byId('envAlertTempThreshold')?.value ?? 26.5);
      if (!isFinite(v)) v = 26.5;
      var tempUnit = +(byId('uTemp')?.value ?? 0);
      var minV = tempUnit === 1 ? 50 : 10;
      var maxV = tempUnit === 1 ? 122 : 50;
      v = clamp(v, minV, maxV);
      v = Math.round(v * 10) / 10;
      var el = byId('envAlertTempThreshold');
      if (el) el.value = v.toFixed(1);
      return v;
    })(),
    envAlertTempEnabled: +(byId('envAlertTempEnabled')?.value ?? 1) === 1,
    envAlertHumidityLowThreshold: (function(){
      var v = +(byId('envAlertHumidityLowThreshold')?.value ?? 30);
      if (!isFinite(v)) v = 30;
      v = clamp(Math.round(v), 0, 100);
      return v;
    })(),
    envAlertHumidityEnabled: +(byId('envAlertHumidityEnabled')?.value ?? 1) === 1,
    envAlertHumidityHighThreshold: (function(){
      var v = +(byId('envAlertHumidityHighThreshold')?.value ?? 60);
      if (!isFinite(v)) v = 60;
      v = clamp(Math.round(v), 0, 100);
      return v;
    })(),
    speakerVolume: +(byId('speakerVolume')?.value ?? 100),
    notificationVolume: +(byId('notificationVolume')?.value ?? 50),
    mp3Volume: +(byId('mp3Volume')?.value ?? 50),
    alarmVolume: +(byId('alarmVolume')?.value ?? 50),
    mp3Mode: +(byId('mp3Mode')?.value ?? 0),
    alarmSound:  +(byId('alarmSoundMode')?.value ?? 0),
    alarms: [0,1,2].map(function(i){
      var idx = i + 1;
      return {
        enabled: +(byId('alarm'+idx+'Enabled')?.value ?? 0) === 1,
        hour: readAlarmHourFromInputs(idx, alarmClockIs24),
        minute: readAlarmMinute(idx),
        repeat: +(byId('alarm'+idx+'Repeat')?.value ?? 0),
        weekDay: +(byId('alarm'+idx+'Weekday')?.value ?? 0)
      };
    }),
      noaa: {
        enabled: +(byId('noaaEnabled')?.value ?? 0) === 1,
        source: +(byId('noaaSource')?.value ?? 0),
        lat: parseFloat(byId('deviceLat')?.value ?? 0) || 0,
        lon: parseFloat(byId('deviceLon')?.value ?? 0) || 0
      },
      location: {
        mode: +(byId('deviceLocationMode')?.value ?? 2),
        country: (byId('deviceLocationCountry')?.value || '').trim(),
        city: (byId('deviceLocationCity')?.value || '').trim(),
        postalCode: (byId('deviceLocationPostal')?.value || '').trim(),
        latitude: parseFloat(byId('deviceLat')?.value ?? 0) || 0,
        longitude: parseFloat(byId('deviceLon')?.value ?? 0) || 0,
        elevationM: parseFloat(byId('deviceElevationM')?.value ?? 0) || 0
      },
      forecastUi: {
        linesPerDay: (function(){
          var v = parseInt(byId('forecastLinesPerDay')?.value ?? 3, 10);
          if (!isFinite(v)) v = 3;
          v = clamp(v, 2, 3);
          var el = byId('forecastLinesPerDay');
          if (el) el.value = String(v);
          return v;
        })(),
        pauseMs: (function(){
          var v = parseInt(byId('forecastPauseMs')?.value ?? 3000, 10);
          if (!isFinite(v)) v = 3000;
          v = clamp(v, 0, 10000);
          var el = byId('forecastPauseMs');
          if (el) el.value = String(v);
          return v;
        })(),
        iconSize: (function(){
          var v = parseInt(byId('forecastIconSize')?.value ?? 16, 10);
          if (!isFinite(v)) v = 16;
          v = (v === 0) ? 0 : 16;
          var el = byId('forecastIconSize');
          if (el) el.value = String(v);
          return v;
        })()
      }
    };
  }

function pickSettings(all, keys) {
  var out = {};
  keys.forEach(function(key){
    if (Object.prototype.hasOwnProperty.call(all, key)) {
      out[key] = all[key];
    }
  });
  return out;
}

async function submitSettings(payload, msgId) {
  if (!payload || Object.keys(payload).length === 0) {
    setMsg(msgId, 'Nothing to save.', false);
    return false;
  }
  try {
    const res = await fetch('/settings', {
      method: 'POST',
      headers: { 'Content-Type':'application/json' },
      body: JSON.stringify(payload)
    });
    if (!res.ok) {
      const text = await res.text();
      setMsg(msgId, text || 'Save failed.', false);
      return false;
    }
    setMsg(msgId, 'Saved.', true);
    loadAll(true);
    return true;
  } catch (err) {
    console.error('Save failed', err);
    setMsg(msgId, 'Network error', false);
    return false;
  }
}

async function saveDeviceSettings(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  const payload = pickSettings(readSettingsForm(), [
    'wifiSSID','wifiPass','dayFormat','dataSource','autoRotate','autoRotateInterval','manualScreen'
  ]);
  await submitSettings(payload, 'saveDeviceMsg');
}

async function saveUnitsSettings(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  const payload = pickSettings(readSettingsForm(), ['units']);
  await submitSettings(payload, 'saveUnitsMsg');
}

async function saveDisplaySettings(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  const payload = pickSettings(readSettingsForm(), [
    'theme','autoThemeMode','themeLightThreshold','dayThemeStart','nightThemeStart','brightness','autoBrightness','returnToDefaultSec','splashDuration','scrollLevel','customMsg'
  ]);
  await submitSettings(payload, 'saveDisplayMsg');
}

async function saveOwmSettings(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  const payload = pickSettings(readSettingsForm(), [
    'owmCity','owmCountryIndex','owmCountryCustom','owmApiKey'
  ]);
  await submitSettings(payload, 'saveOWMMsg');
}

async function saveTempestSettings(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  const payload = pickSettings(readSettingsForm(), ['wfToken','wfStationId']);
  await submitSettings(payload, 'saveTempestMsg');
}

async function saveCalibrationSettings(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  const payload = pickSettings(readSettingsForm(), [
    'tempOffset',
    'humOffset',
    'lightGain',
    'envAlertCo2Enabled',
    'envAlertCo2Threshold',
    'envAlertTempEnabled',
    'envAlertTempThreshold',
    'envAlertHumidityEnabled',
    'envAlertHumidityLowThreshold',
    'envAlertHumidityHighThreshold'
  ]);
  if (payload.envAlertHumidityLowThreshold > payload.envAlertHumidityHighThreshold) {
    payload.envAlertHumidityLowThreshold = payload.envAlertHumidityHighThreshold;
    var lowEl = byId('envAlertHumidityLowThreshold');
    if (lowEl) lowEl.value = String(payload.envAlertHumidityLowThreshold);
  }
  await submitSettings(payload, 'saveCalibrationMsg');
}

async function saveAlarmSettingsWeb(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  const payload = pickSettings(readSettingsForm(), ['alarms','alarmSound']);
  await submitSettings(payload, 'saveAlarmsMsg');
}

async function saveSoundSettingsWeb(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  const payload = pickSettings(readSettingsForm(), [
    'speakerVolume',
    'notificationVolume',
    'mp3Volume',
    'alarmVolume',
    'mp3Mode'
  ]);
  await submitSettings(payload, 'saveSoundMsg');
}

async function saveNoaaSettingsWeb(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  const payload = pickSettings(readSettingsForm(), ['noaa']);
  await submitSettings(payload, 'saveNoaaMsg');
}

async function saveLocationSettingsWeb(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  const payload = pickSettings(readSettingsForm(), ['location']);
  try {
    var loc = payload.location || {};
    if (loc.mode === 0 || loc.mode === 1) {
      var resolved = await resolveLocationInBrowser(loc);
      loc.latitude = resolved.latitude;
      loc.longitude = resolved.longitude;
      loc.resolvedName = resolved.resolvedName;
      loc.skipResolve = true;
      if (loc.mode === 0) {
        loc.city = resolved.city || loc.city;
      } else if (loc.mode === 1) {
        loc.city = resolved.city || '';
      }
    }
    const res = await fetch('/api/app/settings/location', {
      method: 'POST',
      headers: { 'Content-Type':'application/json' },
      body: JSON.stringify(loc)
    });
    if (!res.ok) {
      let message = 'Save failed.';
      const resClone = res.clone();
      try {
        const err = await res.json();
        if (err && err.fieldErrors) {
          message =
            err.fieldErrors.resolve ||
            err.fieldErrors.city ||
            err.fieldErrors.postalCode ||
            err.fieldErrors.country ||
            err.fieldErrors.latitude ||
            err.error ||
            message;
        } else if (err && err.error) {
          message = err.error;
        }
      } catch (_) {
        const text = await resClone.text();
        if (text) message = text;
      }
      setMsg('saveLocationMsg', message, false);
      return false;
    }
    const result = await res.json().catch(function(){ return null; });
    if (result && result.data) {
      applyLocationSettingsToForm(result.data);
    }
    setMsg(
      'saveLocationMsg',
      (result && result.data && result.data.resolvedName)
        ? ('Resolved: ' + result.data.resolvedName)
        : 'Saved.',
      true
    );
    loadAll(true);
    window.setTimeout(function(){ loadAll(true); }, 1200);
    return true;
  } catch (err) {
    console.error('Location save failed', err);
    setMsg('saveLocationMsg', 'Network error', false);
    return false;
  }
}

async function resolveLocationInBrowser(loc){
  var mode = parseInt(loc && loc.mode, 10);
  var country = String((loc && loc.country) || '').trim();
  if (mode === 1) {
    var postal = String((loc && loc.postalCode) || '').trim();
    if (!postal) throw new Error('ZIP / postal code is required');
    var upperCountry = country.toUpperCase();
    if (upperCountry === 'US') {
      var zpUrl = 'https://api.zippopotam.us/us/' + encodeURIComponent(postal);
      var zpRes = await fetch(zpUrl, { cache: 'no-store' });
      if (!zpRes.ok) throw new Error('ZIP not found');
      var zpData = await zpRes.json();
      var zpPlaces = zpData && Array.isArray(zpData.places) ? zpData.places : [];
      var zpItem = zpPlaces.length ? zpPlaces[0] : null;
      if (!zpItem) throw new Error('ZIP not found');
      var zpCity = String(zpItem['place name'] || '').trim();
      return {
        latitude: Number(zpItem.latitude),
        longitude: Number(zpItem.longitude),
        city: zpCity,
        resolvedName: zpCity ? (zpCity + ', US') : 'US'
      };
    }

    var zipUrl = 'https://geocoding-api.open-meteo.com/v1/search?count=1&language=en&format=json&name=' + encodeURIComponent(postal);
    if (country) zipUrl += '&countryCode=' + encodeURIComponent(country);
    var zipRes = await fetch(zipUrl, { cache: 'no-store' });
    if (!zipRes.ok) throw new Error('ZIP resolve failed');
    var zipData = await zipRes.json();
    var zipItem = zipData && Array.isArray(zipData.results) ? zipData.results[0] : null;
    if (!zipItem) throw new Error('ZIP not found');
    var zipCity = String(zipItem.name || '').trim();
    var zipCountry = String(zipItem.country_code || country || '').trim().toUpperCase();
    return {
      latitude: Number(zipItem.latitude),
      longitude: Number(zipItem.longitude),
      city: zipCity,
      resolvedName: zipCity && zipCountry ? (zipCity + ', ' + zipCountry) : zipCity
    };
  }

  if (mode === 0) {
    var city = String((loc && loc.city) || '').trim();
    if (!city) throw new Error('City is required');
    var cityUrl = 'https://geocoding-api.open-meteo.com/v1/search?count=1&language=en&format=json&name=' + encodeURIComponent(city);
    if (country) cityUrl += '&countryCode=' + encodeURIComponent(country);
    var cityRes = await fetch(cityUrl, { cache: 'no-store' });
    if (!cityRes.ok) throw new Error('City resolve failed');
    var cityData = await cityRes.json();
    var cityItem = cityData && Array.isArray(cityData.results) ? cityData.results[0] : null;
    if (!cityItem) throw new Error('City not found');
    var resolvedCity = String(cityItem.name || city).trim();
    var resolvedCountry = String(cityItem.country_code || country || '').trim().toUpperCase();
    return {
      latitude: Number(cityItem.latitude),
      longitude: Number(cityItem.longitude),
      city: resolvedCity,
      resolvedName: resolvedCity && resolvedCountry ? (resolvedCity + ', ' + resolvedCountry) : resolvedCity
    };
  }

  return {
    latitude: Number(loc.latitude),
    longitude: Number(loc.longitude),
    city: String(loc.city || '').trim(),
    resolvedName: String(loc.resolvedName || '').trim()
  };
}

async function saveForecastUiSettingsWeb(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  const payload = pickSettings(readSettingsForm(), ['forecastUi']);
  await submitSettings(payload, 'saveForecastUiMsg');
}

async function saveWorldTimeSettingsWeb(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  var checked = Array.prototype.map.call(
    document.querySelectorAll('input[name="worldTimeTz"]:checked'),
    function(el){ return (el && el.value) ? String(el.value) : ''; }
  ).filter(function(v){ return v.length > 0; });
  var customPayload = (worldTimeCustomCities || []).map(function(c){
    return {
      name: c && c.name ? String(c.name) : '',
      lat: Number(c && c.lat),
      lon: Number(c && c.lon),
      tzId: c && c.tzId ? String(c.tzId) : '',
      enabled: !(c && c.enabled === false)
    };
  });

  try {
    var autoCycleEl = document.getElementById('worldTimeAutoCycle');
    var autoCycle = autoCycleEl ? (parseInt(autoCycleEl.value, 10) === 1) : true;
    const res = await fetch('/api/app/settings/world-time', {
      method: 'POST',
      headers: { 'Content-Type':'application/json' },
      body: JSON.stringify({
        items: checked.map(function(id){ return { timezone: id }; }),
        autoCycle: autoCycle,
        customCities: customPayload
      })
    });
    if (!res.ok) {
      setMsg('saveWorldTimeMsg', 'Save failed.', false);
      return;
    }
    setMsg('saveWorldTimeMsg', 'Saved.', true);
    loadAll();
  } catch (err) {
    setMsg('saveWorldTimeMsg', 'Network error', false);
  }
}

function clearWorldTimeSettingsWeb(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  document.querySelectorAll('input[name="worldTimeTz"]').forEach(function(el){
    el.checked = false;
  });
  worldTimeCustomCities = worldTimeCustomCities.map(function(c){
    c.enabled = false;
    return c;
  });
  renderWorldTimeItems();
  updateWorldTimeSelectedCount();
}

function populateWorldCustomTzSelect(){
  var sel = document.getElementById('worldCustomTz');
  if (!sel) return;
  sel.innerHTML = '';
  if (!Array.isArray(tzList) || tzList.length === 0) {
    var opt = document.createElement('option');
    opt.value = '';
    opt.textContent = 'No timezone list';
    sel.appendChild(opt);
    return;
  }
  tzList.forEach(function(z){
    var opt = document.createElement('option');
    opt.value = z.id || '';
    opt.textContent = z.label || z.city || z.id || '--';
    sel.appendChild(opt);
  });
}

function renderWorldTimeItems(){
  var listEl = document.getElementById('worldTimeItems');
  if (!listEl) return;
  listEl.innerHTML = '';

  if (!Array.isArray(tzList) || tzList.length === 0) {
    var empty = document.createElement('li');
    empty.className = 'wifi-scan-empty';
    empty.textContent = 'No timezone list available.';
    listEl.appendChild(empty);
    updateWorldTimeSelectedCount();
    return;
  }

  var selectedSet = new Set((worldTimeSelectedIds || []).map(function(v){ return String(v); }));

  tzList.forEach(function(z, idx){
    var li = document.createElement('li');
    var id = 'wt-' + idx;
    var checked = selectedSet.has(String(z.id || ''));
    var label = z.label || z.city || z.id || '--';
    li.innerHTML =
      '<label for="' + id + '" style="display:flex;align-items:center;gap:8px;width:100%;">' +
      '<input type="checkbox" id="' + id + '" name="worldTimeTz" value="' + (z.id || '') + '"' + (checked ? ' checked' : '') + '>' +
      '<span>' + label + '</span>' +
      '</label>';
    listEl.appendChild(li);
  });

  if (!Array.isArray(worldTimeCustomCities)) worldTimeCustomCities = [];
  worldTimeCustomCities.forEach(function(c, idx){
    var li = document.createElement('li');
    var id = 'wtc-' + idx;
    var tzLabel = c.tzLabel || c.tzId || '--';
    var lat = Number(c.lat);
    var lon = Number(c.lon);
    var latTxt = isFinite(lat) ? lat.toFixed(4) : '--';
    var lonTxt = isFinite(lon) ? lon.toFixed(4) : '--';
    var checked = !!c.enabled;
    li.innerHTML =
      '<div style="display:flex;justify-content:space-between;gap:8px;align-items:center;width:100%;">' +
      '<label for="' + id + '" style="display:flex;align-items:center;gap:8px;flex:1;">' +
      '<input type="checkbox" id="' + id + '" name="worldTimeCustom" data-world-custom-index="' + idx + '"' + (checked ? ' checked' : '') + '>' +
      '<span>' + (c.name || 'Custom City') + ' • ' + tzLabel + ' • ' + latTxt + ', ' + lonTxt + '</span>' +
      '</label>' +
      '<button class="btn ghost" data-world-custom-rm="' + idx + '">Remove</button>' +
      '</div>';
    listEl.appendChild(li);
  });

  listEl.querySelectorAll('input[name="worldTimeTz"]').forEach(function(el){
    el.addEventListener('change', updateWorldTimeSelectedCount);
  });
  listEl.querySelectorAll('input[name="worldTimeCustom"]').forEach(function(el){
    el.addEventListener('change', function(){
      var idx = parseInt(el.getAttribute('data-world-custom-index'), 10);
      if (!isFinite(idx) || idx < 0 || idx >= worldTimeCustomCities.length) return;
      worldTimeCustomCities[idx].enabled = !!el.checked;
      updateWorldTimeSelectedCount();
    });
  });
  listEl.querySelectorAll('button[data-world-custom-rm]').forEach(function(btn){
    btn.addEventListener('click', function(e){
      e.preventDefault();
      var idx = parseInt(btn.getAttribute('data-world-custom-rm'), 10);
      if (!isFinite(idx)) return;
      if (idx < 0 || idx >= worldTimeCustomCities.length) return;
      worldTimeCustomCities.splice(idx, 1);
      renderWorldTimeItems();
      updateWorldTimeSelectedCount();
    });
  });

  updateWorldTimeSelectedCount();
}

function renderWorldCustomCities(){
  var listEl = document.getElementById('worldCustomItems');
  if (!listEl) return;
  renderWorldTimeItems();
}

function haversineKm(lat1, lon1, lat2, lon2){
  var toRad = Math.PI / 180;
  var dLat = (lat2 - lat1) * toRad;
  var dLon = (lon2 - lon1) * toRad;
  var a = Math.sin(dLat / 2) * Math.sin(dLat / 2) +
          Math.cos(lat1 * toRad) * Math.cos(lat2 * toRad) *
          Math.sin(dLon / 2) * Math.sin(dLon / 2);
  var c = 2 * Math.atan2(Math.sqrt(a), Math.sqrt(1 - a));
  return 6371 * c;
}

function nearestTimezoneIdForCoords(lat, lon){
  var bestId = '';
  var bestDist = Infinity;
  (tzList || []).forEach(function(tz){
    var tzLat = Number(tz && tz.latitude);
    var tzLon = Number(tz && tz.longitude);
    if (!isFinite(tzLat) || !isFinite(tzLon)) return;
    var dist = haversineKm(lat, lon, tzLat, tzLon);
    if (dist < bestDist) {
      bestDist = dist;
      bestId = String(tz.id || '');
    }
  });
  return bestId;
}

async function resolveTimezoneIdForCoords(lat, lon){
  var url = 'https://api.open-meteo.com/v1/forecast?latitude=' + encodeURIComponent(String(lat)) +
            '&longitude=' + encodeURIComponent(String(lon)) +
            '&current=temperature_2m&timezone=auto';
  try {
    var res = await fetch(url, { cache: 'no-store' });
    if (res.ok) {
      var data = await res.json();
      var tzId = String((data && data.timezone) || '').trim();
      if (tzId) return tzId;
    }
  } catch (_) {}
  return nearestTimezoneIdForCoords(lat, lon);
}

async function addWorldCustomCityWeb(event){
  if (event && typeof event.preventDefault === 'function') {
    event.preventDefault();
  }
  var modeEl = document.getElementById('worldResolveMode');
  var countryEl = document.getElementById('worldResolveCountry');
  var queryEl = document.getElementById('worldResolveQuery');
  var resultEl = document.getElementById('worldResolveResult');
  var mode = parseInt(modeEl && modeEl.value, 10);
  if (!isFinite(mode) || mode < 0 || mode > 1) mode = 0;
  var country = (countryEl && countryEl.value ? countryEl.value : '').trim();
  var query = (queryEl && queryEl.value ? queryEl.value : '').trim();
  if (!query) {
    setMsg('saveWorldTimeMsg', mode === 0 ? 'City is required.' : 'ZIP / postal code is required.', false);
    return;
  }

  try {
    var resolved = await resolveLocationInBrowser({
      mode: mode,
      country: country,
      city: mode === 0 ? query : '',
      postalCode: mode === 1 ? query : ''
    });
    var tzId = await resolveTimezoneIdForCoords(resolved.latitude, resolved.longitude);
    if (!tzId) {
      setMsg('saveWorldTimeMsg', 'Unable to determine timezone for resolved city.', false);
      return;
    }
    var tzLabel = tzId;
    for (var i = 0; i < tzList.length; i++) {
      if ((tzList[i].id || '') === tzId) {
        tzLabel = tzList[i].label || tzList[i].city || tzId;
        break;
      }
    }
    if (resultEl) {
      resultEl.value = (resolved.resolvedName || query) + ' • ' + tzLabel;
    }
    worldTimeCustomCities.push({
      name: String(resolved.resolvedName || query).trim(),
      lat: Number(resolved.latitude),
      lon: Number(resolved.longitude),
      tzId: tzId,
      tzLabel: tzLabel,
      enabled: true
    });
    renderWorldTimeItems();
    updateWorldTimeSelectedCount();
    setMsg('saveWorldTimeMsg', 'City resolved and added. Save World Time to persist it.', true);
  } catch (err) {
    setMsg('saveWorldTimeMsg', err && err.message ? err.message : 'City resolve failed.', false);
  }
}

async function runSystemAction(action, msgId){
  if (!action) return false;
  if (action === 'quick-restore') {
    if (!window.confirm('Reset settings to defaults and keep Wi-Fi + logs?')) return false;
  }
  if (action === 'factory-reset') {
    if (!window.confirm('Factory reset will erase Wi-Fi credentials and sensor logs. Continue?')) return false;
  }
  try {
    const res = await fetch('/action/' + encodeURIComponent(action), { method: 'POST' });
    let body = null;
    try { body = await res.json(); } catch (e) { body = null; }
    if (!res.ok || (body && body.ok === false)) {
      const errMsg = (body && body.error) ? body.error : 'Action failed.';
      setMsg(msgId, errMsg, false);
      return false;
    }
    const doneMsg = (body && body.message) ? body.message : 'Action started.';
    setMsg(msgId, doneMsg, true);
    if (action === 'reboot') {
      setTimeout(function(){ window.location.reload(); }, 3000);
    }
    return true;
  } catch (err) {
    setMsg(msgId, 'Network error', false);
    return false;
  }
}

function updateWorldTimeSelectedCount(){
  var countEl = document.getElementById('worldTimeSelectedCount');
  if (!countEl) return;
  var checkedBuiltIn = document.querySelectorAll('input[name="worldTimeTz"]:checked').length;
  var checkedCustom = document.querySelectorAll('input[name="worldTimeCustom"]:checked').length;
  countEl.textContent = 'Selected: ' + (checkedBuiltIn + checkedCustom);
}

function renderWorldTimeSettings(worldTimeData){
  var selectedSet = new Set();
  if (worldTimeData && Array.isArray(worldTimeData.ids)) {
    worldTimeData.ids.forEach(function(id){
      if (id) selectedSet.add(String(id));
    });
  }
  if (worldTimeData && Array.isArray(worldTimeData.items)) {
    worldTimeData.items.forEach(function(item){
      var id = item && (item.timezone || item.id);
      if (id) selectedSet.add(String(id));
    });
  }
  worldTimeSelectedIds = Array.from(selectedSet);
  worldTimeCustomCities = Array.isArray(worldTimeData && worldTimeData.customCities) ? worldTimeData.customCities.map(function(c){
    var tzId = c && (c.tzId || c.timezone) ? String(c.tzId || c.timezone) : '';
    var tzLabel = c && c.tzLabel ? String(c.tzLabel) : '';
    if (!tzLabel && tzId) {
      for (var i = 0; i < tzList.length; i++) {
        if ((tzList[i].id || '') === tzId) {
          tzLabel = tzList[i].label || tzList[i].city || tzId;
          break;
        }
      }
    }
    return {
      name: c && c.name ? String(c.name) : '',
      lat: (c && typeof c.lat !== 'undefined') ? Number(c.lat) : NaN,
      lon: (c && typeof c.lon !== 'undefined') ? Number(c.lon) : NaN,
      tzId: tzId,
      tzLabel: tzLabel,
      enabled: c && c.enabled === false ? false : true
    };
  }) : [];
  var autoCycleEl = document.getElementById('worldTimeAutoCycle');
  if (autoCycleEl) {
    autoCycleEl.value = (worldTimeData && worldTimeData.autoCycle === false) ? '0' : '1';
  }
  populateWorldCustomTzSelect();
  renderWorldTimeItems();
}

function formatLocalTime(epochSec, offsetMinutes){
  var ms = (epochSec + (offsetMinutes||0)*60) * 1000;
  var d = new Date(ms);
  if (isNaN(d.getTime())) return '--';
  return d.getFullYear() + '-' + pad2(d.getMonth()+1) + '-' + pad2(d.getDate()) +
         ' ' + pad2(d.getHours()) + ':' + pad2(d.getMinutes()) + ':' + pad2(d.getSeconds());
}
function setManualDateTimeFields(epochSec, offsetMinutes){
  var ms = (epochSec + (offsetMinutes || 0) * 60) * 1000;
  var d = new Date(ms);
  if (isNaN(d.getTime())) return;
  var dateEl = byId('manualDate');
  var timeEl = byId('manualTime');
  if (dateEl) dateEl.value = d.getFullYear() + '-' + pad2(d.getMonth() + 1) + '-' + pad2(d.getDate());
  if (timeEl) timeEl.value = pad2(d.getHours()) + ':' + pad2(d.getMinutes()) + ':' + pad2(d.getSeconds());
}
function applyNtpFields(settings){
  var presetEl = byId('ntpPreset');
  var customEl = byId('ntpCustom');
  if (!presetEl && !customEl) return;
  var server = (settings && settings.ntpServer) ? String(settings.ntpServer).trim() : 'pool.ntp.org';
  var matchedPreset = false;
  if (presetEl) {
    Array.prototype.forEach.call(presetEl.options || [], function(opt){
      if (String(opt.value || '').toLowerCase() === server.toLowerCase()) {
        presetEl.value = opt.value;
        matchedPreset = true;
      }
    });
    if (!matchedPreset && presetEl.options && presetEl.options.length) {
      presetEl.selectedIndex = 0;
    }
  }
  if (customEl) {
    customEl.value = matchedPreset ? '' : server;
  }
}
function parseManualToEpoch() {

  var d = document.getElementById('manualDate').value;
  var t = document.getElementById('manualTime').value;
  if (!d || !t) return null;
  var ts = t.length === 5 ? t + ':00' : t;

  // Construct local datetime
  var local = new Date(d + 'T' + ts);

  if (isNaN(local.getTime())) return null;

  // Convert to UTC epoch
  return Math.floor(local.getTime() / 1000);
}

function saveTimeSettings(opts){
  opts = opts || {};
  var withEpoch = opts.withEpoch || false;
  var tzModeEl = document.getElementById('tzMode');
  var timezoneMode = tzModeEl ? parseInt(tzModeEl.value, 10) : 1;
  if (!isFinite(timezoneMode) || timezoneMode < 0 || timezoneMode > 1) timezoneMode = 1;
  var tzSelect = document.getElementById('tzSelect');
  var tzName = tzSelect ? tzSelect.value : '';
  var dateFmt = +document.getElementById('dateFmt').value;
  var autoDstEl = document.getElementById('autoDst');
  var autoDstEnabled = !!(autoDstEl && !autoDstEl.disabled && autoDstEl.value === '1');
  var ntpPresetEl = document.getElementById('ntpPreset');
  var ntpCustomEl = document.getElementById('ntpCustom');
  var ntpServer = (ntpCustomEl && ntpCustomEl.value ? ntpCustomEl.value : '') || (ntpPresetEl ? ntpPresetEl.value : 'pool.ntp.org');
  var body = {
    timezoneMode: timezoneMode,
    timezone: timezoneMode === 1 ? tzName : '',
    dateFormat: dateFmt,
    autoDst: autoDstEnabled,
    ntpServer: ntpServer
  };
  if (withEpoch) {
    var epoch = parseManualToEpoch();
    if (!epoch) { setMsg('saveTimeMsg','Invalid manual date/time',false); return; }
    body.epoch = epoch;
  }
  fetch('/api/app/settings/datetime', {
    method:'POST',
    headers: { 'Content-Type':'application/json' },
    body: JSON.stringify(body)
  })
  .then(function(r){
    setMsg('saveTimeMsg', r.ok ? 'Time saved.' : 'Failed to save time.', r.ok);
    if (r.ok) loadAll();
  })
  .catch(function(){
    setMsg('saveTimeMsg','Network error',false);
  });
}


function syncNTP(){
  var custom = document.getElementById('ntpCustom').value.trim();
  var preset = document.getElementById('ntpPreset').value;
  var server = encodeURIComponent(custom || preset);
  fetch('/syncntp?server=' + server)
    .then(function(r){
      setMsg('timeMsg', r.ok ? 'NTP sync requested.' : 'NTP sync failed.', r.ok);
    })
    .catch(function(){
      setMsg('timeMsg','Network error',false);
    });
}

window.addEventListener('load', function(){
  if (document.getElementById('settingsTabs')) {
    initSettingsTabs();
    loadAll();
    var btn;
    btn = document.getElementById('btnSaveDevice');
    if (btn) btn.addEventListener('click', saveDeviceSettings);
    btn = document.getElementById('btnSaveUnits');
    if (btn) btn.addEventListener('click', saveUnitsSettings);
    btn = document.getElementById('btnSaveDisplay');
    if (btn) btn.addEventListener('click', saveDisplaySettings);
    btn = document.getElementById('btnSaveOWM');
    if (btn) btn.addEventListener('click', saveOwmSettings);
    btn = document.getElementById('btnSaveTempest');
    if (btn) btn.addEventListener('click', saveTempestSettings);
    btn = document.getElementById('btnSaveCalibration');
    if (btn) btn.addEventListener('click', saveCalibrationSettings);
    btn = document.getElementById('btnSaveAlarms');
    if (btn) btn.addEventListener('click', saveAlarmSettingsWeb);
    btn = document.getElementById('btnSaveNoaa');
    if (btn) btn.addEventListener('click', saveNoaaSettingsWeb);
    btn = document.getElementById('btnSaveLocation');
    if (btn) btn.addEventListener('click', saveLocationSettingsWeb);
    var locationModeEl = document.getElementById('deviceLocationMode');
    if (locationModeEl) locationModeEl.addEventListener('change', function(){
      clearLocationFormForModeChange();
      applyLocationModeUI();
    });
    btn = document.getElementById('btnSaveForecastUi');
    if (btn) btn.addEventListener('click', saveForecastUiSettingsWeb);
    btn = document.getElementById('btnSaveWorldTime');
    if (btn) btn.addEventListener('click', saveWorldTimeSettingsWeb);
    btn = document.getElementById('btnClearWorldTime');
    if (btn) btn.addEventListener('click', clearWorldTimeSettingsWeb);
    btn = document.getElementById('btnSaveSound');
    if (btn) btn.addEventListener('click', saveSoundSettingsWeb);
    btn = document.getElementById('btnAddWorldCustom');
    if (btn) btn.addEventListener('click', addWorldCustomCityWeb);
    btn = document.getElementById('btnActionWifiSignal');
    if (btn) btn.addEventListener('click', function(){ runSystemAction('wifi-signal-test', 'systemActionMsg'); });
    btn = document.getElementById('btnActionPreviewScreens');
    if (btn) btn.addEventListener('click', function(){ runSystemAction('preview-screens', 'systemActionMsg'); });
    btn = document.getElementById('btnActionLearnRemote');
    if (btn) btn.addEventListener('click', function(){ runSystemAction('learn-remote', 'systemActionMsg'); });
    btn = document.getElementById('btnActionClearRemote');
    if (btn) btn.addEventListener('click', function(){ runSystemAction('clear-learned-remote', 'systemActionMsg'); });
    btn = document.getElementById('btnActionQuickRestore');
    if (btn) btn.addEventListener('click', function(){ runSystemAction('quick-restore', 'systemActionMsg'); });
    btn = document.getElementById('btnActionFactoryReset');
    if (btn) btn.addEventListener('click', function(){ runSystemAction('factory-reset', 'systemActionMsg'); });
    btn = document.getElementById('btnActionReboot');
    if (btn) btn.addEventListener('click', function(){ runSystemAction('reboot', 'systemActionMsg'); });
    var tempUnitEl = document.getElementById('uTemp');
    if (tempUnitEl) tempUnitEl.addEventListener('change', function(){
      applyTemperatureUnitUI(true);
    });
    var clockFormatEl = document.getElementById('uClock');
    if (clockFormatEl) clockFormatEl.addEventListener('change', function(){
      applyAlarmHourFormat(isClock24Selected());
    });
    var autoBrightnessEl = document.getElementById('autoBrightness');
    if (autoBrightnessEl) autoBrightnessEl.addEventListener('change', applyAutoBrightnessUI);
    var autoThemeModeEl = document.getElementById('autoThemeSchedule');
    if (autoThemeModeEl) autoThemeModeEl.addEventListener('change', applyAutoThemeUI);
    var dataSourceEl = document.getElementById('dataSource');
    if (dataSourceEl) dataSourceEl.addEventListener('change', applyDataSourceVisibility);
    btn = document.getElementById('btnSaveTime');
    if (btn) btn.addEventListener('click', function(){saveTimeSettings({withEpoch:false});});
    btn = document.getElementById('btnSetManual');
    if (btn) btn.addEventListener('click', function(){saveTimeSettings({withEpoch:true});});
    btn = document.getElementById('btnSyncNTP');
    if (btn) btn.addEventListener('click', syncNTP);
    var tzModeEl = document.getElementById('tzMode');
    if (tzModeEl) tzModeEl.addEventListener('change', applyTimezoneModeUI);
    var tzSelectEl = document.getElementById('tzSelect');
    if (tzSelectEl) tzSelectEl.addEventListener('change', applyAutoDstAvailability);
    var countrySelectEl = document.getElementById('owmCountryIndex');
    if (countrySelectEl) countrySelectEl.addEventListener('change', applyCountryCustomAvailability);
    applyDataSourceVisibility();
    initWifiScanUI();
  }
});

// after loadIndexStatus() in script.js
window.addEventListener('load', function(){
  if (!document.getElementById('st-ssid')) {
    return;
  }
  loadIndexStatus();
  setupRemoteControls();
});


window.addEventListener('load', function(){
  var full = document.getElementById('full-status');
  if (!full) return;
  loadFullStatus();
});

window.addEventListener('load', function(){
  initStorageManager();
});
