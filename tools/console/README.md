# UniversalMesh Fleet Console (Node.js / Docker)

A lightweight PC / Docker management interface for **UniversalMesh v2** Coordinators, Gateways, Repeaters, and Wijk-Channel Sensors.

## Features
- **Auto-Discovery & Fleet Dashboard:** Automatically discovers Coordinators on your LAN via mDNS (`_universalmesh._tcp`) or manual IP/host entry, polling `/status` and `/api/telemetry/overview`.
- **OpenStreetMap Topology Map:** Live Leaflet + OpenStreetMap view plotting all managed Coordinators and discovered neighbor Wijks/Repeaters by GPS coordinates, with direct/multi-hop radio link lines and RSSI popups.
- **Centralized Coordinator Config & Sync:** Read/edit full Coordinator configuration via `GET/POST /api/config` (`X-UM-CLI: 1`), configure the **Wijk / Home Channel (Slot 3)**, toggle **Roaming**, lock MQTT to the Wijk Channel, export JSON backups, or sync channel settings across multiple Coordinators.
- **Coordinator & Sensor OTA Manager:** Upload `.bin` images (auto-computes `SHA-256`), push Coordinator firmware directly via `POST /ota`, or trigger signed Wijk-Channel OTA commands (`pull_http`, `wake_ap`, `check_ver`) to local and roaming sensors via `POST /api/mesh/ota` while serving `.bin` files directly from the Console (`/fw/<id>.bin`).
- **Security & Access Control:** Protected by a `CONSOLE_SECRET` key (auto-generated in `data/.console_secret` on first run or set via `CONSOLE_SECRET` env var), 5-attempt lockout, `HttpOnly; SameSite=Strict` session cookies, **AES-256-GCM encrypted** stored Coordinator passwords in `data/nodes.json`, and HMAC-signed `/fw/<id>.bin?t=...` firmware URLs.
- **Accessible Verdant-Nocturne UI:** Right-side collapsible navigation menu, persistent High Contrast visual-aid slider (`100%–175%`), copyright & GitHub link.
- **Community Telemetry Overview (Opt-In):** Aggregates non-private `um-wijk-overview-v1` snapshots from opted-in Coordinators with a future central collector push hook (strictly **OFF** by default).

## Quick Start (Docker)
```bash
cd tools/console
docker compose up -d --build
```
Open **http://localhost:8090** (or `http://<your-host-ip>:8090`).

> **Note on mDNS:** `docker-compose.yml` uses `network_mode: host` on Linux so mDNS (`_universalmesh._tcp`) discovery works out of the box. On macOS/Windows Docker Desktop, switch to `ports: ["8090:8090"]` and add Coordinators by IP.

## Quick Start (Local Node.js 20+)
```bash
cd tools/console
npm install
npm start
```
