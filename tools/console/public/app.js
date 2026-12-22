/* Copyright (c) 2026 by Joerg 'PD8JO' Stephan — UniversalMesh (https://github.com/johestephan/UniversalMesh) */
'use strict';

let fleetData = null;
let loadedConfig = null;
let map = null;
let mapLayer = null;
let mapFittedOnce = false;

// High Contrast Visual Aid Slider (persisted in localStorage)
function applyContrast(pct) {
  const val = Math.max(100, Math.min(175, parseInt(pct, 10) || 100));
  document.documentElement.style.setProperty('--hc-scale', (val / 100).toFixed(2));
  document.documentElement.dataset.hc = val >= 130 ? 'high' : 'normal';
  const slider = document.getElementById('contrastSlider');
  const label = document.getElementById('contrastVal');
  if (slider && slider.value !== String(val)) slider.value = String(val);
  if (label) label.textContent = `${val}%`;
  try { localStorage.setItem('um_contrast', String(val)); } catch (_) {}
}

const contrastSlider = document.getElementById('contrastSlider');
if (contrastSlider) {
  const savedHc = (() => { try { return localStorage.getItem('um_contrast'); } catch (_) { return null; } })();
  applyContrast(savedHc || 100);
  contrastSlider.addEventListener('input', (e) => applyContrast(e.target.value));
}

// Right-Side Collapsible Sidebar Toggle
function toggleSidebar(forceCollapsed = null) {
  const shell = document.getElementById('appShell');
  const btn = document.getElementById('sidebarToggleBtn');
  if (!shell) return;
  const collapsed = forceCollapsed !== null ? forceCollapsed : !shell.classList.contains('nav-collapsed');
  shell.classList.toggle('nav-collapsed', collapsed);
  if (btn) btn.setAttribute('aria-expanded', String(!collapsed));
  try { localStorage.setItem('um_nav_collapsed', collapsed ? '1' : '0'); } catch (_) {}
  if (map) setTimeout(() => map.invalidateSize(), 120);
}

const sidebarToggleBtn = document.getElementById('sidebarToggleBtn');
const sidebarCloseBtn = document.getElementById('sidebarCloseBtn');
if (sidebarToggleBtn) sidebarToggleBtn.addEventListener('click', () => toggleSidebar());
if (sidebarCloseBtn) sidebarCloseBtn.addEventListener('click', () => toggleSidebar(true));
try {
  if (localStorage.getItem('um_nav_collapsed') === '1') toggleSidebar(true);
} catch (_) {}

function esc(s) {
  return String(s ?? '').replace(/[&<>"']/g, (m) => ({
    '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;',
  }[m]));
}

function toast(msg, isErr = false) {
  const el = document.getElementById('toast');
  el.textContent = msg;
  el.classList.toggle('err', isErr);
  el.classList.remove('hidden');
  clearTimeout(el._t);
  el._t = setTimeout(() => el.classList.add('hidden'), 3600);
}

async function api(url, opts = {}) {
  const res = await fetch(url, opts);
  const data = await res.json().catch(() => ({}));
  if (res.status === 401 && !url.startsWith('/api/auth/')) {
    showAuthGate(true);
    throw new Error('Authentication required');
  }
  if (!res.ok || data.ok === false) {
    throw new Error(data.error || `HTTP ${res.status}`);
  }
  return data;
}

function showAuthGate(locked) {
  const gate = document.getElementById('authGate');
  const logoutBtn = document.getElementById('logoutBtn');
  if (gate) gate.classList.toggle('hidden', !locked);
  if (logoutBtn) logoutBtn.classList.toggle('hidden', locked);
  if (locked) {
    const inp = document.getElementById('loginSecret');
    if (inp) setTimeout(() => inp.focus(), 50);
  }
}

document.getElementById('loginForm')?.addEventListener('submit', async (e) => {
  e.preventDefault();
  const errEl = document.getElementById('loginErr');
  errEl.textContent = '';
  try {
    await api('/api/auth/login', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ secret: document.getElementById('loginSecret').value }),
    });
    document.getElementById('loginSecret').value = '';
    showAuthGate(false);
    toast('Fleet Console unlocked');
    await refreshFleet();
  } catch (err) {
    errEl.textContent = err.message;
  }
});

document.getElementById('logoutBtn')?.addEventListener('click', async () => {
  await fetch('/api/auth/logout', { method: 'POST' });
  fleetData = null;
  showAuthGate(true);
  toast('Fleet Console locked');
});

// Tab switching
document.querySelectorAll('#navTabs .tab').forEach((btn) => {
  btn.addEventListener('click', () => {
    document.querySelectorAll('#navTabs .tab').forEach((b) => b.classList.remove('active'));
    document.querySelectorAll('.pane').forEach((p) => p.classList.remove('active'));
    btn.classList.add('active');
    const tab = btn.dataset.tab;
    document.getElementById(`tab-${tab}`).classList.add('active');
    if (tab === 'map') {
      initMap();
      setTimeout(() => {
        if (map) map.invalidateSize();
        renderMap();
      }, 60);
    } else if (tab === 'telemetry') {
      loadTelemetryPreview();
    }
  });
});

function roleBadge(role) {
  if (role === 3) return '<span class="badge b-warn">WTW-RPT</span>';
  if (role === 2) return '<span class="badge b-info">WTW-GW</span>';
  if (role === 1) return '<span class="badge b-ok">COORD</span>';
  return '<span class="badge">NODE</span>';
}

function bandLabel(b) {
  return b === 2 ? '868 MHz' : b === 1 ? '433 HAM' : 'ESP-NOW';
}

function renderFleet() {
  if (!fleetData) return;

  // mDNS discovered list
  const mdnsEl = document.getElementById('mdnsList');
  if (!fleetData.discovered.length) {
    mdnsEl.innerHTML = '<span class="muted">No unmanaged Coordinators discovered via mDNS right now.</span>';
  } else {
    mdnsEl.innerHTML = fleetData.discovered.map((d) => `
      <div class="row-gap" style="justify-content:space-between;padding:4px 0;border-bottom:1px solid #30363d">
        <div><strong>${esc(d.name)}</strong> <span class="mono">${esc(d.ip)}</span> <span class="muted">${esc(d.mac)} v${esc(d.ver)}</span></div>
        <button class="btn-primary btn-sm" onclick="quickAddMdns('${esc(d.ip)}','${esc(d.name)}','${esc(d.mac)}')">+ Add</button>
      </div>
    `).join('');
  }

  // Managed fleet table
  const tbl = document.getElementById('fleetTable');
  if (!fleetData.nodes.length) {
    tbl.innerHTML = '<div class="muted">No Coordinators added yet. Add one by IP above or click + Add on an mDNS discovery.</div>';
  } else {
    tbl.innerHTML = `<table>
      <tr>
        <th>Status</th><th>Name / MAC</th><th>Host</th><th>Role / Band</th>
        <th>Wijk Channel</th><th>MQTT</th><th>Roaming</th><th>Clients</th><th>Telemetry</th><th>Actions</th>
      </tr>
      ${fleetData.nodes.map((n) => {
        const st = n.status || {};
        const online = n.online ? '<span class="badge b-ok">ONLINE</span>' : `<span class="badge b-off" title="${esc(n.error || '')}">OFFLINE</span>`;
        const mqtt = st.standaloneCoordinator
          ? '<span class="badge b-warn">Standalone</span>'
          : st.mqttConnected
            ? `<span class="badge b-ok">OK</span>`
            : `<span class="badge b-off">OFF</span>`;
        const roam = st.allowRoaming ? `<span class="badge b-info">ON (${st.roamingForwarded || 0})</span>` : '<span class="badge">OFF</span>';
        const wch = st.wijkChannelEnabled ? `<span class="mono">${esc(st.wijkChannel)}</span>` : '<span class="muted">Not set</span>';
        return `<tr>
          <td>${online}</td>
          <td><strong>${esc(st.nodeName || n.label || '-')}</strong><br><span class="mono muted">${esc(st.myMac || n.mac || '')}</span></td>
          <td class="mono"><a href="http://${esc(n.host)}/" target="_blank" style="color:#58a6ff">${esc(n.host)}</a></td>
          <td>${roleBadge(st.role)} <span class="muted">${bandLabel(st.loraBand)}</span><br><span class="muted">v${esc(st.version || '?')}</span></td>
          <td>${wch}</td>
          <td>${mqtt}${st.blockedMqtt ? ` <span class="muted">(${st.blockedMqtt} filt)</span>` : ''}</td>
          <td>${roam}</td>
          <td>${st.activeClientCount ?? '-'} / 25</td>
          <td>${st.communityTelemetryOptIn ? '<span class="badge b-ok">Opt-In</span>' : '<span class="muted">Off</span>'}</td>
          <td>
            <button class="btn-sec btn-sm" onclick="openNodeConfig('${esc(n.id)}')">Config</button>
            <button class="btn-sec btn-sm" onclick="discoverNode('${esc(n.id)}')">Discover</button>
            <button class="btn-warn btn-sm" onclick="rebootNode('${esc(n.id)}')">Reboot</button>
            <button class="btn-danger btn-sm" onclick="removeNode('${esc(n.id)}')">Remove</button>
          </td>
        </tr>`;
      }).join('')}
    </table>`;
  }

  // Keep selects updated without clobbering current selection
  syncSelect('cfgNodeSelect', fleetData.nodes.map((n) => ({ v: n.id, t: `${n.status?.nodeName || n.label || n.host} (${n.host})` })));
  syncSelect('otaCoordSelect', fleetData.nodes.map((n) => ({ v: n.id, t: `${n.status?.nodeName || n.label || n.host} (${n.host})` })));
  syncSelect('otaFwSelect', fleetData.firmwares.filter((f) => f.kind === 'sensor').map((f) => ({
    v: f.id,
    t: `${f.name} v${f.version} [${f.hwTarget}] (${Math.round(f.size / 1024)} KB)`,
  })), '-- Select Sensor Firmware --');

  // Sensors & Roaming table
  const stbl = document.getElementById('sensorTable');
  if (!fleetData.sensors.length) {
    stbl.innerHTML = '<div class="muted">No active sensors reported on managed Coordinators yet.</div>';
  } else {
    stbl.innerHTML = `<table>
      <tr><th>Sensor MAC</th><th>Name</th><th>Home Coordinator</th><th>Location</th><th>Target / FW</th><th>OTA State</th><th>Msgs / Age</th><th>Action</th></tr>
      ${fleetData.sensors.map((s) => `<tr>
        <td class="mono"><strong>${esc(s.mac)}</strong></td>
        <td>${esc(s.name || '-')}</td>
        <td>${esc(s.coordinatorName)}<br><span class="muted">${esc(s.wijkChannel || 'Ch 1')}</span></td>
        <td>${s.isRoaming ? `<span class="badge b-info">Roaming via ${esc(s.viaWijkMac.slice(9))}</span>` : '<span class="badge b-ok">Local</span>'}</td>
        <td class="mono">${esc(s.hwTarget || '-')} / ${esc(s.fwVersion || '-')}</td>
        <td>${s.otaState ? `<span class="badge b-info">${esc(s.otaState)}</span> <span class="muted">${esc(s.otaDetail || '')}</span>` : '-'}</td>
        <td>${s.msgs} / ${s.ageSec}s</td>
        <td><button class="btn-primary btn-sm" onclick="targetSensorForOta('${esc(s.coordinatorId)}','${esc(s.mac)}','${esc(s.isRoaming ? s.viaWijkMac : '')}')">Select for OTA</button></td>
      </tr>`).join('')}
    </table>`;
  }

  // Firmware registry table
  const ftbl = document.getElementById('fwTable');
  if (!fleetData.firmwares.length) {
    ftbl.innerHTML = '<div class="muted">No firmware images uploaded yet.</div>';
  } else {
    const coordOpts = fleetData.nodes.map((n) => `<option value="${esc(n.id)}">${esc(n.status?.nodeName || n.host)}</option>`).join('');
    ftbl.innerHTML = `<table>
      <tr><th>Name</th><th>Kind</th><th>Version</th><th>HW Target</th><th>Size</th><th>SHA-256 (prefix)</th><th>Actions</th></tr>
      ${fleetData.firmwares.map((f) => `<tr>
        <td><strong>${esc(f.name)}</strong><br><span class="mono muted">${esc(f.downloadUrl)}</span></td>
        <td><span class="badge ${f.kind === 'coordinator' ? 'b-warn' : 'b-info'}">${esc(f.kind)}</span></td>
        <td>${esc(f.version)}</td>
        <td class="mono">${esc(f.hwTarget)}</td>
        <td>${Math.round(f.size / 1024)} KB</td>
        <td class="mono" title="${esc(f.sha256)}">${esc(f.sha256.slice(0, 16))}&hellip;</td>
        <td>
          ${f.kind === 'coordinator' && fleetData.nodes.length ? `
            <select id="fwCoord_${esc(f.id)}" style="width:auto;display:inline-block">${coordOpts}</select>
            <button class="btn-warn btn-sm" onclick="pushCoordOta('${esc(f.id)}')">Flash Coordinator</button>
          ` : ''}
          <button class="btn-danger btn-sm" onclick="deleteFw('${esc(f.id)}')">Delete</button>
        </td>
      </tr>`).join('')}
    </table>`;
  }

  // Settings sync
  const baseInput = document.getElementById('consoleBaseUrl');
  if (document.activeElement !== baseInput) {
    baseInput.value = fleetData.settings.publicBaseUrl || fleetData.settings.detectedBaseUrl;
  }
  const ctelUrl = document.getElementById('ctelCollectorUrl');
  if (document.activeElement !== ctelUrl) {
    ctelUrl.value = fleetData.settings.communityCollectorUrl || '';
    document.getElementById('ctelPushEnabled').checked = Boolean(fleetData.settings.communityPushEnabled);
  }
  const lp = fleetData.settings.lastCommunityPush;
  document.getElementById('ctelStatus').textContent = lp ? `Last status: ${lp.message}` : '';

  if (document.getElementById('tab-map').classList.contains('active')) {
    renderMap();
  }
}

function syncSelect(id, opts, placeholder = null) {
  const el = document.getElementById(id);
  if (!el) return;
  const cur = el.value;
  const all = placeholder ? [{ v: '', t: placeholder }, ...opts] : opts;
  const sig = all.map((o) => `${o.v}|${o.t}`).join(';');
  if (el.dataset.sig === sig) return;
  el.dataset.sig = sig;
  el.innerHTML = all.map((o) => `<option value="${esc(o.v)}">${esc(o.t)}</option>`).join('');
  if (all.some((o) => o.v === cur)) el.value = cur;
}

// OpenStreetMap / Leaflet Map
function initMap() {
  if (map || typeof L === 'undefined') return;
  map = L.map('osmMap').setView([52.3676, 4.9041], 11);
  L.tileLayer('https://{s}.tile.openstreetmap.org/{z}/{x}/{y}.png', {
    maxZoom: 19,
    attribution: '&copy; OpenStreetMap contributors',
  }).addTo(map);
  mapLayer = L.layerGroup().addTo(map);
}

function renderMap() {
  if (!map || !mapLayer || !fleetData) return;
  mapLayer.clearLayers();
  const topo = fleetData.topology || { nodes: [], links: [] };
  const bounds = [];
  const unplaced = [];

  for (const l of topo.links) {
    const line = L.polyline([l.fromCoord, l.toCoord], {
      color: l.hops <= 1 ? '#34d399' : '#60a5fa',
      weight: l.hops <= 1 ? 3 : 2,
      dashArray: l.hops <= 1 ? null : '6,6',
      opacity: 0.85,
    });
    line.bindTooltip(`${l.hops <= 1 ? 'Direct' : `${l.hops} hops`}${l.rssi !== undefined ? ` (${l.rssi} dBm)` : ''}`);
    line.addTo(mapLayer);
  }

  for (const n of topo.nodes) {
    if (!n.lat && !n.lon) {
      unplaced.push(`${n.name} (${n.mac})`);
      continue;
    }
    let color = '#60a5fa';
    if (n.managed) color = '#34d399';
    else if (n.role === 3) color = '#c084fc';
    else if (n.loraBand === 1) color = '#f59e0b';

    const marker = L.circleMarker([n.lat, n.lon], {
      radius: n.managed ? 9 : 7,
      fillColor: color,
      color: '#ffffff',
      weight: 2,
      fillOpacity: 0.9,
    });
    marker.bindPopup(`
      <strong>${esc(n.name)}</strong><br>
      <span style="font-family:monospace">${esc(n.mac)}</span><br>
      Band: ${bandLabel(n.loraBand)} | Clients: ${n.localClients}${n.roamingClients ? ` (+${n.roamingClients} roaming)` : ''}<br>
      ${n.managed ? `Managed (${esc(n.host)}) | Roaming: ${n.allowRoaming ? 'ON' : 'OFF'}` : `Seen neighbor (${n.hops || 1}h, ${n.rssi ?? '?'} dBm)`}
    `);
    marker.addTo(mapLayer);
    bounds.push([n.lat, n.lon]);
  }

  const unEl = document.getElementById('unplacedWijks');
  unEl.textContent = unplaced.length
    ? `Wijks without GPS coordinates (set lat/lon in Config): ${unplaced.join(', ')}`
    : `${bounds.length} Wijk(s) plotted on OpenStreetMap, ${topo.links.length} link(s).`;

  if (bounds.length && !mapFittedOnce) {
    mapFittedOnce = true;
    map.fitBounds(bounds, { padding: [40, 40], maxZoom: 15 });
  }
}

document.getElementById('fitMapBtn').addEventListener('click', () => {
  mapFittedOnce = false;
  renderMap();
});

// Fleet actions
document.getElementById('addNodeForm').addEventListener('submit', async (e) => {
  e.preventDefault();
  try {
    await api('/api/nodes', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({
        host: document.getElementById('addHost').value,
        label: document.getElementById('addLabel').value,
        user: document.getElementById('addUser').value,
        pass: document.getElementById('addPass').value,
      }),
    });
    document.getElementById('addHost').value = '';
    document.getElementById('addLabel').value = '';
    toast('Coordinator added!');
    await refreshFleet();
  } catch (err) {
    toast(err.message, true);
  }
});

window.quickAddMdns = async (ip, name, mac) => {
  try {
    await api('/api/nodes', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ host: ip, label: name, mac, user: 'admin', pass: 'admin' }),
    });
    toast(`Added ${name} (${ip})`);
    await refreshFleet();
  } catch (err) {
    toast(err.message, true);
  }
};

window.discoverNode = async (id) => {
  try {
    await api(`/api/nodes/${id}/discover`, { method: 'POST' });
    toast('Wijk discovery triggered');
  } catch (err) {
    toast(err.message, true);
  }
};

window.rebootNode = async (id) => {
  if (!confirm('Reboot this Coordinator?')) return;
  try {
    await api(`/api/nodes/${id}/reboot`, { method: 'POST' });
    toast('Coordinator rebooting...');
  } catch (err) {
    toast(err.message, true);
  }
};

window.removeNode = async (id) => {
  if (!confirm('Remove Coordinator from Console?')) return;
  await api(`/api/nodes/${id}`, { method: 'DELETE' });
  toast('Removed');
  await refreshFleet();
};

window.openNodeConfig = async (id) => {
  document.querySelector('[data-tab="config"]').click();
  document.getElementById('cfgNodeSelect').value = id;
  await loadSelectedConfig();
};

async function loadSelectedConfig() {
  const id = document.getElementById('cfgNodeSelect').value;
  if (!id) return;
  try {
    const res = await api(`/api/nodes/${id}/config`);
    loadedConfig = res.config;
    const f = document.getElementById('cfgForm');
    f.classList.remove('hidden');
    document.getElementById('cfgHint').textContent = `Loaded live config from ${loadedConfig.myMac} (v${loadedConfig.version})`;
    f.nodeName.value = loadedConfig.nodeName || '';
    f.lat.value = loadedConfig.lat ?? 0;
    f.lon.value = loadedConfig.lon ?? 0;
    f.wifiChannel.value = loadedConfig.wifiChannel ?? 1;
    f.maxLoRaHops.value = loadedConfig.maxLoRaHops ?? 3;
    f.callsign.value = loadedConfig.callsign || '';
    const c2 = (loadedConfig.channels || [])[2] || {};
    f.c2_enabled.checked = Boolean(c2.enabled);
    f.c2_channelId.value = c2.channelId || '';
    f.c2_salt.value = c2.salt || '';
    f.c2_key.value = '';
    f.c2_mqttEndpoint.value = c2.mqttEndpoint || '';
    f.standaloneCoordinator.checked = Boolean(loadedConfig.standaloneCoordinator);
    f.mqttBroker.value = loadedConfig.mqttBroker || '';
    f.mqttPort.value = loadedConfig.mqttPort || 1883;
    f.mqttUser.value = loadedConfig.mqttUser || '';
    f.mqttPass.value = '';
    f.mqttChannelSlot.value = String(loadedConfig.mqttChannelSlot ?? 2);
    f.allowRoaming.checked = Boolean(loadedConfig.allowRoaming);
    f.clusterMode.checked = Boolean(loadedConfig.clusterMode);
    f.clusterName.value = loadedConfig.clusterName || 'default';
    f.loraWtwEnabled.checked = Boolean(loadedConfig.loraWtwEnabled);
    f.communityTelemetryOptIn.checked = Boolean(loadedConfig.communityTelemetryOptIn);
    f.communityTelemetryUrl.value = loadedConfig.communityTelemetryUrl || '';
  } catch (err) {
    toast(`Load config failed: ${err.message}`, true);
  }
}

function buildConfigPayload(reboot = false) {
  const f = document.getElementById('cfgForm');
  const ch2 = {
    slot: 2,
    enabled: f.c2_enabled.checked,
    channelId: f.c2_channelId.value.trim(),
    salt: f.c2_salt.value.trim(),
    mqttEndpoint: f.c2_mqttEndpoint.value.trim(),
  };
  if (f.c2_key.value.trim()) ch2.key = f.c2_key.value.trim();
  const payload = {
    nodeName: f.nodeName.value.trim(),
    lat: parseFloat(f.lat.value) || 0,
    lon: parseFloat(f.lon.value) || 0,
    wifiChannel: parseInt(f.wifiChannel.value, 10) || 1,
    maxLoRaHops: parseInt(f.maxLoRaHops.value, 10) || 3,
    callsign: f.callsign.value.trim(),
    standaloneCoordinator: f.standaloneCoordinator.checked,
    mqttBroker: f.mqttBroker.value.trim(),
    mqttPort: parseInt(f.mqttPort.value, 10) || 1883,
    mqttUser: f.mqttUser.value.trim(),
    mqttChannelSlot: parseInt(f.mqttChannelSlot.value, 10),
    allowRoaming: f.allowRoaming.checked,
    clusterMode: f.clusterMode.checked,
    clusterName: f.clusterName.value.trim(),
    loraWtwEnabled: f.loraWtwEnabled.checked,
    communityTelemetryOptIn: f.communityTelemetryOptIn.checked,
    communityTelemetryUrl: f.communityTelemetryUrl.value.trim(),
    channels: [ch2],
    reboot,
  };
  if (f.mqttPass.value) payload.mqttPass = f.mqttPass.value;
  return payload;
}

document.getElementById('loadCfgBtn').addEventListener('click', loadSelectedConfig);
document.getElementById('exportCfgBtn').addEventListener('click', () => {
  if (!loadedConfig) return toast('Load a Coordinator config first', true);
  const blob = new Blob([JSON.stringify(loadedConfig, null, 2)], { type: 'application/json' });
  const a = document.createElement('a');
  a.href = URL.createObjectURL(blob);
  a.download = `um-config-${(loadedConfig.nodeName || 'wijk').replace(/\W+/g, '_')}.json`;
  a.click();
});

async function saveConfig(reboot) {
  const id = document.getElementById('cfgNodeSelect').value;
  if (!id) return;
  try {
    await api(`/api/nodes/${id}/config`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(buildConfigPayload(reboot)),
    });
    toast(reboot ? 'Saved & rebooting Coordinator!' : 'Saved to NVS (reboot to apply)');
  } catch (err) {
    toast(err.message, true);
  }
}

document.getElementById('cfgForm').addEventListener('submit', (e) => { e.preventDefault(); saveConfig(false); });
document.getElementById('saveRebootBtn').addEventListener('click', () => saveConfig(true));

document.getElementById('syncWijkChBtn').addEventListener('click', async () => {
  if (!fleetData?.nodes.length) return;
  if (!confirm(`Sync Slot 3 Wijk Channel, MQTT binding & Roaming toggle to all ${fleetData.nodes.length} managed Coordinators?`)) return;
  const full = buildConfigPayload(false);
  const patch = {
    channels: full.channels,
    mqttChannelSlot: full.mqttChannelSlot,
    allowRoaming: full.allowRoaming,
  };
  try {
    const res = await api('/api/nodes/sync-profile', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ nodeIds: fleetData.nodes.map((n) => n.id), patch }),
    });
    const okCount = res.results.filter((r) => r.ok).length;
    toast(`Synced profile to ${okCount}/${res.results.length} Coordinator(s)`);
  } catch (err) {
    toast(err.message, true);
  }
});

// OTA & Firmware actions
document.getElementById('fwUploadForm').addEventListener('submit', async (e) => {
  e.preventDefault();
  const fd = new FormData(e.target);
  try {
    await api('/api/firmware', { method: 'POST', body: fd });
    e.target.reset();
    toast('Firmware uploaded & SHA-256 verified');
    await refreshFleet();
  } catch (err) {
    toast(err.message, true);
  }
});

window.deleteFw = async (id) => {
  if (!confirm('Delete firmware image?')) return;
  await api(`/api/firmware/${id}`, { method: 'DELETE' });
  toast('Firmware deleted');
  await refreshFleet();
};

window.pushCoordOta = async (fwId) => {
  const coordId = document.getElementById(`fwCoord_${fwId}`)?.value;
  if (!coordId) return;
  if (!confirm('Flash this Coordinator via HTTP /ota now?')) return;
  toast('Uploading firmware to Coordinator...');
  try {
    const res = await api(`/api/nodes/${coordId}/coordinator-ota`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ firmwareId: fwId }),
    });
    toast(res.msg || 'Coordinator OTA complete!');
  } catch (err) {
    toast(`Coordinator OTA failed: ${err.message}`, true);
  }
};

window.targetSensorForOta = (coordId, sensorMac, viaWijkMac) => {
  document.getElementById('otaCoordSelect').value = coordId;
  document.getElementById('otaSensorMac').value = sensorMac;
  document.getElementById('otaWijkMac').value = viaWijkMac || '';
  toast(`Selected ${sensorMac}${viaWijkMac ? ` (roaming via ${viaWijkMac})` : ' (local)'}`);
};

document.getElementById('meshOtaForm').addEventListener('submit', async (e) => {
  e.preventDefault();
  const coordId = document.getElementById('otaCoordSelect').value;
  const op = document.getElementById('otaOp').value;
  const fwId = document.getElementById('otaFwSelect').value;
  if (!coordId) return toast('Select a Coordinator first', true);
  if (op === 'pull_http' && !fwId) return toast('Select a sensor firmware image first', true);
  try {
    await api(`/api/nodes/${coordId}/mesh-ota`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({
        op,
        firmwareId: fwId || undefined,
        targetSensorMac: document.getElementById('otaSensorMac').value.trim() || 'FF:FF:FF:FF:FF:FF',
        targetWijkMac: document.getElementById('otaWijkMac').value.trim(),
      }),
    });
    toast('Signed Wijk-Channel OTA command queued!');
  } catch (err) {
    toast(err.message, true);
  }
});

document.getElementById('saveBaseUrlBtn').addEventListener('click', async () => {
  try {
    await api('/api/settings', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ publicBaseUrl: document.getElementById('consoleBaseUrl').value.trim() }),
    });
    toast('Console public base URL saved');
    await refreshFleet();
  } catch (err) {
    toast(err.message, true);
  }
});

// Community Telemetry tab
async function loadTelemetryPreview() {
  try {
    const batch = await fetch('/api/telemetry/batch').then((r) => r.json());
    document.getElementById('telemetryPreview').textContent = JSON.stringify(batch, null, 2);
  } catch (err) {
    document.getElementById('telemetryPreview').textContent = err.message;
  }
}

document.getElementById('saveCtelBtn').addEventListener('click', async () => {
  try {
    await api('/api/settings', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({
        communityPushEnabled: document.getElementById('ctelPushEnabled').checked,
        communityCollectorUrl: document.getElementById('ctelCollectorUrl').value.trim(),
      }),
    });
    toast('Community telemetry settings saved');
    await refreshFleet();
  } catch (err) {
    toast(err.message, true);
  }
});

document.getElementById('pushCtelNowBtn').addEventListener('click', async () => {
  try {
    const res = await api('/api/telemetry/push-now', { method: 'POST' });
    toast(res.result?.message || 'Push completed');
    await refreshFleet();
  } catch (err) {
    toast(err.message, true);
  }
});

async function refreshFleet() {
  try {
    const res = await fetch('/api/fleet');
    if (res.status === 401) {
      showAuthGate(true);
      return;
    }
    fleetData = await res.json();
    showAuthGate(false);
    renderFleet();
  } catch (_) {}
}

(async () => {
  try {
    const st = await fetch('/api/auth/status').then((r) => r.json());
    if (st.authenticated) {
      showAuthGate(false);
      await refreshFleet();
    } else {
      showAuthGate(true);
    }
  } catch (_) {
    showAuthGate(true);
  }
})();
setInterval(() => {
  if (document.getElementById('authGate')?.classList.contains('hidden')) {
    refreshFleet();
  }
}, 5000);
