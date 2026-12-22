/* Copyright (c) 2026 by Joerg 'PD8JO' Stephan — UniversalMesh (https://github.com/johestephan/UniversalMesh) */
'use strict';

const fs = require('fs');
const path = require('path');
const os = require('os');
const crypto = require('crypto');
const express = require('express');
const multer = require('multer');

let Bonjour = null;
try {
  ({ Bonjour } = require('bonjour-service'));
} catch (_) {
  // Optional if running without mDNS
}

const PORT = parseInt(process.env.PORT || '8090', 10);
const DATA_DIR = path.resolve(process.env.DATA_DIR || path.join(__dirname, 'data'));
const FW_DIR = path.join(DATA_DIR, 'fw');
const NODES_FILE = path.join(DATA_DIR, 'nodes.json');
const FW_FILE = path.join(DATA_DIR, 'firmware.json');
const SETTINGS_FILE = path.join(DATA_DIR, 'settings.json');
const SECRET_FILE = path.join(DATA_DIR, '.console_secret');

fs.mkdirSync(FW_DIR, { recursive: true });

// Console Access Secret (env CONSOLE_SECRET or auto-generated 32-hex secret in data/.console_secret)
function loadOrCreateConsoleSecret() {
  if (process.env.CONSOLE_SECRET && process.env.CONSOLE_SECRET.trim().length >= 8) {
    return process.env.CONSOLE_SECRET.trim();
  }
  if (fs.existsSync(SECRET_FILE)) {
    const saved = fs.readFileSync(SECRET_FILE, 'utf8').trim();
    if (saved.length >= 8) return saved;
  }
  const gen = crypto.randomBytes(16).toString('hex');
  fs.writeFileSync(SECRET_FILE, `${gen}\n`, { encoding: 'utf8', mode: 0o600 });
  return gen;
}

const CONSOLE_SECRET = loadOrCreateConsoleSecret();
const ENC_KEY = crypto.scryptSync(CONSOLE_SECRET, 'um-console-aes256-v1', 32);
const HMAC_KEY = crypto.createHmac('sha256', CONSOLE_SECRET).update('um-console-hmac-v1').digest();

function encryptSecret(plain) {
  if (!plain) return '';
  if (String(plain).startsWith('enc:')) return plain;
  const iv = crypto.randomBytes(12);
  const cipher = crypto.createCipheriv('aes-256-gcm', ENC_KEY, iv);
  const ct = Buffer.concat([cipher.update(String(plain), 'utf8'), cipher.final()]);
  const tag = cipher.getAuthTag();
  return `enc:${iv.toString('hex')}:${tag.toString('hex')}:${ct.toString('hex')}`;
}

function decryptSecret(val) {
  if (!val) return '';
  const s = String(val);
  if (!s.startsWith('enc:')) return s; // Legacy plaintext fallback
  const parts = s.split(':');
  if (parts.length !== 4) return '';
  try {
    const decipher = crypto.createDecipheriv('aes-256-gcm', ENC_KEY, Buffer.from(parts[1], 'hex'));
    decipher.setAuthTag(Buffer.from(parts[2], 'hex'));
    const pt = Buffer.concat([decipher.update(Buffer.from(parts[3], 'hex')), decipher.final()]);
    return pt.toString('utf8');
  } catch (_) {
    return '';
  }
}

function signFwToken(filename) {
  return crypto.createHmac('sha256', HMAC_KEY).update(`fw:${filename}`).digest('hex').slice(0, 16);
}

function createSessionToken() {
  const exp = Date.now() + 7 * 24 * 3600 * 1000;
  const payload = `s1.${exp}`;
  const sig = crypto.createHmac('sha256', HMAC_KEY).update(payload).digest('hex');
  return `${payload}.${sig}`;
}

function verifySessionToken(tok) {
  if (!tok || typeof tok !== 'string') return false;
  const parts = tok.split('.');
  if (parts.length !== 3 || parts[0] !== 's1') return false;
  const exp = parseInt(parts[1], 10);
  if (!Number.isFinite(exp) || Date.now() > exp) return false;
  const expected = crypto.createHmac('sha256', HMAC_KEY).update(`${parts[0]}.${parts[1]}`).digest('hex');
  const a = Buffer.from(parts[2], 'utf8');
  const b = Buffer.from(expected, 'utf8');
  return a.length === b.length && crypto.timingSafeEqual(a, b);
}

function verifySecretString(input) {
  if (typeof input !== 'string' || !input) return false;
  const a = crypto.createHash('sha256').update(input).digest();
  const b = crypto.createHash('sha256').update(CONSOLE_SECRET).digest();
  return crypto.timingSafeEqual(a, b);
}

function parseCookies(req) {
  const out = {};
  const raw = req.headers.cookie || '';
  for (const part of raw.split(';')) {
    const idx = part.indexOf('=');
    if (idx > 0) {
      out[part.slice(0, idx).trim()] = decodeURIComponent(part.slice(idx + 1).trim());
    }
  }
  return out;
}

function isRequestAuthenticated(req) {
  const hdr = req.headers['x-console-key'];
  if (typeof hdr === 'string' && verifySecretString(hdr.trim())) return true;
  const cookies = parseCookies(req);
  if (verifySessionToken(cookies.um_console_sess)) return true;
  return false;
}

const loginFailures = new Map(); // ip -> { count, lockoutUntil }
function requireConsoleAuth(req, res, next) {
  if (isRequestAuthenticated(req)) return next();
  return res.status(401).json({ ok: false, error: 'Authentication required' });
}

function readJson(file, fallback) {
  try {
    if (fs.existsSync(file)) {
      return JSON.parse(fs.readFileSync(file, 'utf8'));
    }
  } catch (err) {
    console.warn(`[STORE] Failed reading ${file}:`, err.message);
  }
  return fallback;
}

function writeJson(file, data) {
  fs.writeFileSync(file, JSON.stringify(data, null, 2), 'utf8');
}

function detectLanIp() {
  const nets = os.networkInterfaces();
  for (const name of Object.keys(nets)) {
    for (const iface of nets[name] || []) {
      if (iface.family === 'IPv4' && !iface.internal) {
        return iface.address;
      }
    }
  }
  return '127.0.0.1';
}

// Persistent state (auto-encrypt any legacy plaintext Coordinator passwords at rest)
let nodes = readJson(NODES_FILE, []);
let nodesMigrated = false;
for (const n of nodes) {
  if (n.pass && !String(n.pass).startsWith('enc:')) {
    n.pass = encryptSecret(n.pass);
    nodesMigrated = true;
  }
}
if (nodesMigrated) writeJson(NODES_FILE, nodes);
let firmwares = readJson(FW_FILE, []);
let settings = readJson(SETTINGS_FILE, {
  publicBaseUrl: process.env.PUBLIC_BASE_URL || '',
  communityPushEnabled: false,
  communityCollectorUrl: '',
  communityPushIntervalSec: 300,
});

// Live in-memory state
const liveStatus = new Map();     // nodeId -> { online, lastPollMs, error, status, overview }
const discoveredMdns = new Map(); // macOrHost -> { name, host, ip, port, mac, role, band, ver, roam, seenAt }
let lastCommunityPush = { at: null, ok: null, message: 'Disabled (opt-in)' };

function effectivePublicBaseUrl() {
  if (settings.publicBaseUrl && settings.publicBaseUrl.trim()) {
    return settings.publicBaseUrl.trim().replace(/\/+$/, '');
  }
  return `http://${detectLanIp()}:${PORT}`;
}

function normalizeHost(host) {
  let h = String(host || '').trim();
  h = h.replace(/^https?:\/\//i, '').replace(/\/+$/, '');
  return h;
}

function nodeBaseUrl(node) {
  return `http://${normalizeHost(node.host)}`;
}

function authHeaders(node, extra = {}) {
  const headers = { 'X-UM-CLI': '1', ...extra };
  const plainPass = decryptSecret(node.pass);
  if (node.user || plainPass) {
    const token = Buffer.from(`${node.user || 'admin'}:${plainPass || 'admin'}`).toString('base64');
    headers.Authorization = `Basic ${token}`;
  }
  return headers;
}

async function fetchNodeJson(node, endpoint, opts = {}) {
  const url = `${nodeBaseUrl(node)}${endpoint}`;
  const res = await fetch(url, {
    method: opts.method || 'GET',
    headers: authHeaders(node, opts.headers || {}),
    body: opts.body,
    signal: AbortSignal.timeout(opts.timeoutMs || 5000),
  });
  const text = await res.text();
  let json = null;
  try {
    json = JSON.parse(text);
  } catch (_) {}
  if (!res.ok) {
    throw new Error((json && json.error) || `HTTP ${res.status}: ${text.slice(0, 120)}`);
  }
  return json !== null ? json : { ok: true, raw: text };
}

async function pollNode(node) {
  try {
    const status = await fetchNodeJson(node, '/status');
    let overview = null;
    try {
      overview = await fetchNodeJson(node, '/api/telemetry/overview');
    } catch (_) {
      // Older firmware before /api/telemetry/overview still works with /status
    }
    if (status && status.myMac && !node.mac) {
      node.mac = status.myMac;
      writeJson(NODES_FILE, nodes);
    }
    if (status && status.nodeName && !node.label) {
      node.label = status.nodeName;
    }
    liveStatus.set(node.id, {
      online: true,
      lastPollMs: Date.now(),
      error: null,
      status,
      overview,
    });
  } catch (err) {
    const prev = liveStatus.get(node.id) || {};
    liveStatus.set(node.id, {
      online: false,
      lastPollMs: Date.now(),
      error: err.message,
      status: prev.status || null,
      overview: prev.overview || null,
    });
  }
}

async function pollAllNodes() {
  await Promise.all(nodes.map((n) => pollNode(n)));
}

// Build OpenStreetMap topology graph from all managed Coordinators & seen neighbor Wijks
function buildTopologyGraph() {
  const mapNodes = new Map();
  const links = [];
  const linkSeen = new Set();

  for (const n of nodes) {
    const ls = liveStatus.get(n.id);
    if (!ls || !ls.status) continue;
    const st = ls.status;
    const mac = (st.myMac || n.mac || n.id).toUpperCase();
    const clients = Array.isArray(st.activeClients) ? st.activeClients : [];
    const roamingClients = clients.filter((c) => c.isRoaming);

    mapNodes.set(mac, {
      mac,
      name: st.nodeName || n.label || n.host,
      managed: true,
      nodeId: n.id,
      host: n.host,
      online: ls.online,
      role: st.role,
      loraBand: st.loraBand || 0,
      version: st.version || '',
      lat: Number(st.lat) || 0,
      lon: Number(st.lon) || 0,
      allowRoaming: Boolean(st.allowRoaming),
      mqttConnected: Boolean(st.mqttConnected),
      wijkChannel: st.wijkChannel || '',
      localClients: clients.length - roamingClients.length,
      roamingClients: roamingClients.length,
      communityTelemetryOptIn: Boolean(st.communityTelemetryOptIn),
    });
  }

  for (const n of nodes) {
    const ls = liveStatus.get(n.id);
    if (!ls || !ls.status) continue;
    const st = ls.status;
    const srcMac = (st.myMac || n.mac || n.id).toUpperCase();
    const srcNode = mapNodes.get(srcMac);

    const neighbors = Array.isArray(st.knownWijks) ? st.knownWijks : [];
    for (const w of neighbors) {
      const wMac = String(w.wijkMac || '').toUpperCase();
      if (!wMac || wMac === srcMac) continue;
      if (!mapNodes.has(wMac)) {
        mapNodes.set(wMac, {
          mac: wMac,
          name: w.name || wMac.slice(9),
          managed: false,
          online: true,
          role: w.role === 'WTW-RPT' ? 3 : w.role === 'WTW-GW' ? 2 : 1,
          roleLabel: w.role || '',
          loraBand: w.band === '433' ? 1 : w.band === '868' ? 2 : 0,
          lat: Number(w.lat) || 0,
          lon: Number(w.lon) || 0,
          localClients: Number(w.clients) || 0,
          roamingClients: 0,
          hops: Number(w.hops) || 1,
          rssi: w.rssi,
          ageSec: w.ageSec,
        });
      }
      const dstNode = mapNodes.get(wMac);
      if (srcNode && dstNode && (srcNode.lat || srcNode.lon) && (dstNode.lat || dstNode.lon)) {
        const key = [srcMac, wMac].sort().join('<->');
        if (!linkSeen.has(key)) {
          linkSeen.add(key);
          links.push({
            from: srcMac,
            to: wMac,
            fromCoord: [srcNode.lat, srcNode.lon],
            toCoord: [dstNode.lat, dstNode.lon],
            hops: Number(w.hops) || 1,
            rssi: w.rssi,
            nextHopMac: w.nextHopMac || '',
          });
        }
      }
    }
  }

  return {
    nodes: Array.from(mapNodes.values()),
    links,
  };
}

// Unified Sensor & Roaming inventory across all managed Coordinators
function buildSensorInventory() {
  const byMac = new Map();
  for (const n of nodes) {
    const ls = liveStatus.get(n.id);
    if (!ls || !ls.status) continue;
    const st = ls.status;
    const clients = Array.isArray(st.activeClients) ? st.activeClients : [];
    for (const c of clients) {
      const mac = String(c.mac || '').toUpperCase();
      if (!mac) continue;
      const existing = byMac.get(mac);
      // Prefer the Coordinator that reports the freshest record or OTA info
      if (!existing || (c.ageSec || 0) < (existing.ageSec || 999999) || (!existing.fwVersion && c.fwVersion)) {
        byMac.set(mac, {
          mac,
          name: c.name || '',
          coordinatorId: n.id,
          coordinatorName: st.nodeName || n.label || n.host,
          coordinatorMac: st.myMac || n.mac || '',
          wijkChannel: st.wijkChannel || '',
          isRoaming: Boolean(c.isRoaming),
          viaWijkMac: c.viaWijkMac || '',
          hwTarget: c.hwTarget || '',
          fwVersion: c.fwVersion || '',
          otaState: c.otaState || '',
          otaDetail: c.otaDetail || '',
          msgs: c.msgs || 0,
          ageSec: c.ageSec || 0,
        });
      }
    }
  }
  return Array.from(byMac.values());
}

// Build strictly non-private opt-in Community Telemetry Overview batch
function buildCommunityTelemetryBatch() {
  const reports = [];
  for (const n of nodes) {
    const ls = liveStatus.get(n.id);
    if (!ls || !ls.online) continue;
    if (ls.overview && ls.overview.optIn) {
      reports.push(ls.overview);
    } else if (ls.status && ls.status.communityTelemetryOptIn) {
      const st = ls.status;
      reports.push({
        schema: 'um-wijk-overview-v1',
        optIn: true,
        wijkMac: st.myMac || '',
        name: st.nodeName || '',
        role: st.role,
        loraBand: st.loraBand || 0,
        version: st.version || '',
        lat: st.lat || 0,
        lon: st.lon || 0,
        allowRoaming: Boolean(st.allowRoaming),
        clusterMode: Boolean(st.clusterMode),
        neighbors: (st.knownWijks || []).map((w) => ({
          wijkMac: w.wijkMac,
          name: w.name,
          lat: w.lat,
          lon: w.lon,
          hops: w.hops,
          rssi: w.rssi,
          role: w.role,
        })),
      });
    }
  }
  return {
    schema: 'um-community-telemetry-batch-v1',
    generatedAt: new Date().toISOString(),
    consoleVersion: '2.0.0-beta.5',
    optedInWijks: reports.length,
    wijks: reports,
  };
}

async function pushCommunityTelemetryIfEnabled(force = false) {
  if (!force && !settings.communityPushEnabled) return;
  const url = (settings.communityCollectorUrl || '').trim();
  if (!url) {
    lastCommunityPush = { at: new Date().toISOString(), ok: false, message: 'No collector URL configured' };
    return;
  }
  const batch = buildCommunityTelemetryBatch();
  if (batch.optedInWijks === 0) {
    lastCommunityPush = { at: new Date().toISOString(), ok: true, message: 'Skipped: 0 Coordinators opted in' };
    return;
  }
  try {
    const res = await fetch(url, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(batch),
      signal: AbortSignal.timeout(8000),
    });
    lastCommunityPush = {
      at: new Date().toISOString(),
      ok: res.ok,
      message: res.ok ? `Pushed ${batch.optedInWijks} opted-in Wijk(s) (HTTP ${res.status})` : `HTTP ${res.status}`,
    };
  } catch (err) {
    lastCommunityPush = { at: new Date().toISOString(), ok: false, message: err.message };
  }
}

// Start mDNS discovery (_universalmesh._tcp)
let bonjourInstance = null;
if (Bonjour) {
  try {
    bonjourInstance = new Bonjour();
    const browser = bonjourInstance.find({ type: 'universalmesh' });
    browser.on('up', (svc) => {
      const ip = (svc.addresses || []).find((a) => /^\d+\.\d+\.\d+\.\d+$/.test(a)) || svc.referer?.address || svc.host;
      if (!ip) return;
      const txt = svc.txt || {};
      const key = (txt.mac || ip).toUpperCase();
      discoveredMdns.set(key, {
        key,
        name: txt.name || svc.name || ip,
        host: svc.host || ip,
        ip,
        port: svc.port || 80,
        mac: txt.mac || '',
        role: txt.role || '',
        band: txt.band || '',
        ver: txt.ver || '',
        roam: txt.roam === '1',
        seenAt: Date.now(),
      });
    });
    console.log('[MDNS] Browsing for _universalmesh._tcp Coordinators...');
  } catch (err) {
    console.warn('[MDNS] Discovery unavailable:', err.message);
  }
}

// Express app
const app = express();
app.use(express.json({ limit: '2mb' }));
app.use(express.static(path.join(__dirname, 'public')));

// Firmware upload storage
const upload = multer({
  dest: FW_DIR,
  limits: { fileSize: 8 * 1024 * 1024 },
});

// Authentication endpoints (exempt from requireConsoleAuth)
app.get('/api/auth/status', (req, res) => {
  res.json({ ok: true, authenticated: isRequestAuthenticated(req) });
});

app.post('/api/auth/login', (req, res) => {
  const ip = req.ip || 'local';
  const rec = loginFailures.get(ip) || { count: 0, lockoutUntil: 0 };
  if (Date.now() < rec.lockoutUntil) {
    return res.status(429).json({ ok: false, error: 'Too many failed attempts; retry in 30s' });
  }
  const secret = String(req.body?.secret || '').trim();
  if (!verifySecretString(secret)) {
    rec.count++;
    if (rec.count >= 5) {
      rec.lockoutUntil = Date.now() + 30000;
      rec.count = 0;
    }
    loginFailures.set(ip, rec);
    return res.status(401).json({ ok: false, error: 'Invalid Console secret key' });
  }
  loginFailures.delete(ip);
  const tok = createSessionToken();
  res.setHeader('Set-Cookie', `um_console_sess=${encodeURIComponent(tok)}; HttpOnly; SameSite=Strict; Path=/; Max-Age=${7 * 24 * 3600}`);
  return res.json({ ok: true });
});

app.post('/api/auth/logout', (req, res) => {
  res.setHeader('Set-Cookie', 'um_console_sess=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0');
  res.json({ ok: true });
});

// Serve firmware binaries directly with Content-Length + HMAC token guard (used by UMHttpOta::pullAndFlash)
app.get('/fw/:file', (req, res) => {
  const safeName = path.basename(req.params.file);
  const tok = String(req.query.t || '');
  const expected = signFwToken(safeName);
  const tokValid = tok.length === expected.length &&
                   crypto.timingSafeEqual(Buffer.from(tok, 'utf8'), Buffer.from(expected, 'utf8'));
  if (!tokValid && !isRequestAuthenticated(req)) {
    return res.status(403).send('Forbidden: valid firmware token required');
  }
  const fw = firmwares.find((f) => f.filename === safeName);
  if (!fw) return res.status(404).send('Firmware not found');
  const fullPath = path.join(FW_DIR, safeName);
  if (!fs.existsSync(fullPath)) return res.status(404).send('File missing');
  res.setHeader('Content-Type', 'application/octet-stream');
  res.setHeader('X-Firmware-SHA256', fw.sha256);
  return res.sendFile(fullPath);
});

// Require Console secret auth for all remaining /api/* routes
app.use('/api', requireConsoleAuth);

// Fleet overview endpoint
app.get('/api/fleet', (req, res) => {
  const managed = nodes.map((n) => {
    const ls = liveStatus.get(n.id) || { online: false, lastPollMs: 0, error: 'Not polled yet', status: null };
    return {
      id: n.id,
      label: n.label || '',
      host: n.host,
      user: n.user || 'admin',
      mac: n.mac || ls.status?.myMac || '',
      online: ls.online,
      lastPollMs: ls.lastPollMs,
      error: ls.error,
      status: ls.status,
    };
  });

  const knownHosts = new Set(nodes.map((n) => normalizeHost(n.host)));
  const knownMacs = new Set(managed.map((n) => (n.mac || '').toUpperCase()).filter(Boolean));
  const discovered = Array.from(discoveredMdns.values()).filter(
    (d) => !knownHosts.has(d.ip) && (!d.mac || !knownMacs.has(d.mac.toUpperCase()))
  );

  res.json({
    publicBaseUrl: effectivePublicBaseUrl(),
    nodes: managed,
    discovered,
    topology: buildTopologyGraph(),
    sensors: buildSensorInventory(),
    firmwares: firmwares.map((f) => ({
      ...f,
      downloadUrl: `${effectivePublicBaseUrl()}/fw/${f.filename}?t=${signFwToken(f.filename)}`,
    })),
    settings: {
      publicBaseUrl: settings.publicBaseUrl || '',
      detectedBaseUrl: effectivePublicBaseUrl(),
      communityPushEnabled: Boolean(settings.communityPushEnabled),
      communityCollectorUrl: settings.communityCollectorUrl || '',
      communityPushIntervalSec: settings.communityPushIntervalSec || 300,
      lastCommunityPush,
    },
  });
});

// Add / remove managed Coordinators
app.post('/api/nodes', async (req, res) => {
  const host = normalizeHost(req.body?.host);
  if (!host) return res.status(400).json({ ok: false, error: 'host is required' });
  const existing = nodes.find((n) => normalizeHost(n.host) === host);
  if (existing) {
    existing.label = req.body.label ?? existing.label;
    existing.user = req.body.user ?? existing.user;
    if (req.body.pass) existing.pass = encryptSecret(req.body.pass);
    writeJson(NODES_FILE, nodes);
    await pollNode(existing);
    return res.json({ ok: true, id: existing.id });
  }
  const node = {
    id: crypto.randomBytes(6).toString('hex'),
    label: String(req.body.label || '').trim(),
    host,
    user: String(req.body.user || 'admin').trim(),
    pass: encryptSecret(String(req.body.pass || 'admin')),
    mac: String(req.body.mac || '').trim().toUpperCase(),
  };
  nodes.push(node);
  writeJson(NODES_FILE, nodes);
  await pollNode(node);
  return res.json({ ok: true, id: node.id });
});

app.delete('/api/nodes/:id', (req, res) => {
  nodes = nodes.filter((n) => n.id !== req.params.id);
  liveStatus.delete(req.params.id);
  writeJson(NODES_FILE, nodes);
  res.json({ ok: true });
});

// Proxy Coordinator JSON config get/save/reboot/discover
app.get('/api/nodes/:id/config', async (req, res) => {
  const node = nodes.find((n) => n.id === req.params.id);
  if (!node) return res.status(404).json({ ok: false, error: 'Coordinator not found' });
  try {
    const cfg = await fetchNodeJson(node, '/api/config');
    return res.json({ ok: true, config: cfg });
  } catch (err) {
    return res.status(502).json({ ok: false, error: err.message });
  }
});

app.post('/api/nodes/:id/config', async (req, res) => {
  const node = nodes.find((n) => n.id === req.params.id);
  if (!node) return res.status(404).json({ ok: false, error: 'Coordinator not found' });
  try {
    const result = await fetchNodeJson(node, '/api/config', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(req.body || {}),
      timeoutMs: 8000,
    });
    if (req.body?.webUser) node.user = req.body.webUser;
    if (req.body?.webPass) node.pass = encryptSecret(req.body.webPass);
    writeJson(NODES_FILE, nodes);
    setTimeout(() => pollNode(node), 1500);
    return res.json(result);
  } catch (err) {
    return res.status(502).json({ ok: false, error: err.message });
  }
});

// Sync a partial config profile (e.g. Wijk Channel + MQTT + Roaming) to multiple Coordinators
app.post('/api/nodes/sync-profile', async (req, res) => {
  const targetIds = Array.isArray(req.body?.nodeIds) ? req.body.nodeIds : [];
  const patch = req.body?.patch;
  if (!targetIds.length || !patch || typeof patch !== 'object') {
    return res.status(400).json({ ok: false, error: 'nodeIds[] and patch object required' });
  }
  const results = [];
  for (const id of targetIds) {
    const node = nodes.find((n) => n.id === id);
    if (!node) {
      results.push({ id, ok: false, error: 'Not found' });
      continue;
    }
    try {
      await fetchNodeJson(node, '/api/config', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(patch),
        timeoutMs: 8000,
      });
      results.push({ id, host: node.host, ok: true });
    } catch (err) {
      results.push({ id, host: node.host, ok: false, error: err.message });
    }
  }
  return res.json({ ok: true, results });
});

app.post('/api/nodes/:id/discover', async (req, res) => {
  const node = nodes.find((n) => n.id === req.params.id);
  if (!node) return res.status(404).json({ ok: false, error: 'Coordinator not found' });
  try {
    const r = await fetchNodeJson(node, '/discover', { method: 'POST' });
    setTimeout(() => pollNode(node), 2000);
    return res.json(r);
  } catch (err) {
    return res.status(502).json({ ok: false, error: err.message });
  }
});

app.post('/api/nodes/:id/reboot', async (req, res) => {
  const node = nodes.find((n) => n.id === req.params.id);
  if (!node) return res.status(404).json({ ok: false, error: 'Coordinator not found' });
  try {
    await fetchNodeJson(node, '/reboot', { method: 'POST', timeoutMs: 4000 });
  } catch (_) {
    // Reboot may close the connection immediately
  }
  return res.json({ ok: true });
});

// Trigger Wijk-Channel Sensor OTA via a managed Coordinator (works locally AND to roaming sensors!)
app.post('/api/nodes/:id/mesh-ota', async (req, res) => {
  const node = nodes.find((n) => n.id === req.params.id);
  if (!node) return res.status(404).json({ ok: false, error: 'Coordinator not found' });

  const payload = {
    targetSensorMac: req.body?.targetSensorMac || 'FF:FF:FF:FF:FF:FF',
    targetWijkMac: req.body?.targetWijkMac || '',
    op: req.body?.op || 'pull_http',
    hwTarget: req.body?.hwTarget || '*',
    url: req.body?.url || '',
    sha256: req.body?.sha256 || '',
  };

  if (req.body?.firmwareId) {
    const fw = firmwares.find((f) => f.id === req.body.firmwareId);
    if (!fw) return res.status(404).json({ ok: false, error: 'Firmware not found in registry' });
    payload.url = `${effectivePublicBaseUrl()}/fw/${fw.filename}?t=${signFwToken(fw.filename)}`;
    payload.sha256 = fw.sha256;
    if (!req.body.hwTarget && fw.hwTarget) payload.hwTarget = fw.hwTarget;
  }

  try {
    const r = await fetchNodeJson(node, '/api/mesh/ota', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload),
      timeoutMs: 8000,
    });
    return res.json({ ...r, dispatched: payload });
  } catch (err) {
    return res.status(502).json({ ok: false, error: err.message });
  }
});

// Push Coordinator firmware .bin directly to Coordinator's POST /ota endpoint
app.post('/api/nodes/:id/coordinator-ota', async (req, res) => {
  const node = nodes.find((n) => n.id === req.params.id);
  if (!node) return res.status(404).json({ ok: false, error: 'Coordinator not found' });
  const fw = firmwares.find((f) => f.id === req.body?.firmwareId);
  if (!fw) return res.status(404).json({ ok: false, error: 'Firmware not found' });
  const fullPath = path.join(FW_DIR, fw.filename);
  if (!fs.existsSync(fullPath)) return res.status(404).json({ ok: false, error: 'Firmware file missing' });

  try {
    const bin = fs.readFileSync(fullPath);
    const form = new FormData();
    form.append('firmware', new Blob([bin], { type: 'application/octet-stream' }), fw.originalName || fw.filename);
    const upRes = await fetch(`${nodeBaseUrl(node)}/ota`, {
      method: 'POST',
      headers: authHeaders(node),
      body: form,
      signal: AbortSignal.timeout(90000),
    });
    const txt = await upRes.text();
    let json = null;
    try {
      json = JSON.parse(txt);
    } catch (_) {}
    if (!upRes.ok) {
      return res.status(502).json({ ok: false, error: (json && json.error) || `HTTP ${upRes.status}` });
    }
    return res.json(json || { ok: true, msg: 'OTA complete, rebooting' });
  } catch (err) {
    return res.status(502).json({ ok: false, error: err.message });
  }
});

// Firmware Registry CRUD
app.post('/api/firmware', upload.single('firmware'), (req, res) => {
  if (!req.file) return res.status(400).json({ ok: false, error: 'firmware .bin file required' });
  const id = crypto.randomBytes(6).toString('hex');
  const filename = `${id}.bin`;
  const destPath = path.join(FW_DIR, filename);
  fs.renameSync(req.file.path, destPath);

  const hash = crypto.createHash('sha256').update(fs.readFileSync(destPath)).digest('hex');
  const entry = {
    id,
    filename,
    originalName: req.file.originalname,
    name: String(req.body?.name || req.file.originalname).trim(),
    version: String(req.body?.version || '1.0.0').trim(),
    hwTarget: String(req.body?.hwTarget || '*').trim(),
    kind: req.body?.kind === 'coordinator' ? 'coordinator' : 'sensor',
    size: req.file.size,
    sha256: hash,
    uploadedAt: new Date().toISOString(),
  };
  firmwares.unshift(entry);
  writeJson(FW_FILE, firmwares);
  return res.json({ ok: true, firmware: { ...entry, downloadUrl: `${effectivePublicBaseUrl()}/fw/${filename}?t=${signFwToken(filename)}` } });
});

app.delete('/api/firmware/:id', (req, res) => {
  const fw = firmwares.find((f) => f.id === req.params.id);
  if (fw) {
    const p = path.join(FW_DIR, fw.filename);
    if (fs.existsSync(p)) fs.unlinkSync(p);
  }
  firmwares = firmwares.filter((f) => f.id !== req.params.id);
  writeJson(FW_FILE, firmwares);
  res.json({ ok: true });
});

// Console settings & Community Telemetry Overview endpoints
app.post('/api/settings', (req, res) => {
  if (typeof req.body?.publicBaseUrl === 'string') settings.publicBaseUrl = req.body.publicBaseUrl.trim();
  if (typeof req.body?.communityPushEnabled === 'boolean') settings.communityPushEnabled = req.body.communityPushEnabled;
  if (typeof req.body?.communityCollectorUrl === 'string') settings.communityCollectorUrl = req.body.communityCollectorUrl.trim();
  if (Number.isFinite(Number(req.body?.communityPushIntervalSec))) {
    settings.communityPushIntervalSec = Math.max(60, Math.min(86400, Number(req.body.communityPushIntervalSec)));
  }
  writeJson(SETTINGS_FILE, settings);
  res.json({ ok: true, settings });
});

app.get('/api/telemetry/batch', (req, res) => {
  res.json(buildCommunityTelemetryBatch());
});

app.post('/api/telemetry/push-now', async (req, res) => {
  await pushCommunityTelemetryIfEnabled(true);
  res.json({ ok: Boolean(lastCommunityPush.ok), result: lastCommunityPush });
});

// Background polling
setInterval(() => {
  pollAllNodes().catch(() => {});
}, 5000);

setInterval(() => {
  pushCommunityTelemetryIfEnabled(false).catch(() => {});
}, 60000);

pollAllNodes().catch(() => {});

app.listen(PORT, '0.0.0.0', () => {
  console.log(`UniversalMesh Fleet Console listening on ${effectivePublicBaseUrl()}`);
  console.log(`[AUTH] Console Secret Key active (stored in ${SECRET_FILE}; override with CONSOLE_SECRET env var)`);
  console.log(`[AUTH] Sign-in key: ${CONSOLE_SECRET}`);
});
