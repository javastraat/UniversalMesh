# UniversalMesh-LoRaEx – Architektur-Spezifikation & Implementierungsplan

## 1. Vision & Einordnung
**UniversalMesh-LoRaEx** erweitert das bestehende [UniversalMesh](https://github.com/johestephan/UniversalMesh)-Ökosystem (lokales, schnelles ESP-NOW-Mesh) um einen reichweitenstarken **LoRa-Backbone**, **kryptografische Channels (`lowsecc`)**, einen **High-Priority Notfall-Kanal (`112`)** sowie eine **Amateurfunk-Option (433 MHz)**.

* **Keine Konkurrenz, sondern Ergänzung:** Das System versteht sich explizit als schlanker, deterministischer Notfall- und Sensor-Layer neben bestehenden Netzen wie *Meshtastic* oder *MeshCore*.
* **Kern-Szenario:** Lokale Sensorik und Notfall-Signale kommunizieren latenzarm per ESP-NOW. Kann ein lokaler Koordinator eine Nachricht nicht zustellen (3x Retry ohne ACK), übernimmt ein spezialisiertes **Wijk-to-Wijk Gateway (`wtwgateway`)** den Transport über LoRa in benachbarte Stadtviertel (*Wijken*).

---

## 2. Kernkonzepte & Architektur-Säulen

### 2.1 Channel-Konzept & `lowsecc` (Kryptografische Kanaltrennung)
Anstelle einer Trennung über unterschiedliche Funkfrequenzen nutzt UniversalMesh **kryptografische Channels** auf derselben Frequenz (sowohl auf ESP-NOW als auch auf 868 MHz LoRa):
* **Channel-Definition:** Ein Channel wird durch einen `Channel-Namen` und ein `Salt` definiert.
* **Key-Derivation (`lowsecc`):** Aus dem `Standard-Key` + `Channel-Name` + `Salt` wird per SHA-256 ein symmetrischer Schlüssel abgeleitet (z. B. für AES-128-CTR oder ChaCha20).
* **Header-Routing:** Im unverschlüsselten Paket-Header wird ein 2-Byte `Channel-Hash` mitgeführt. Knoten und Gateways erkennen so ohne Entschlüsselungs-Overhead, ob ein Paket für sie bestimmt ist oder geroutet werden muss. Nur Empfänger mit passendem Channel + Salt können die Payload lesen.
* **Isolierung:** Ermöglicht es Nutzern/Nachbarn, eigene Sensor-Netzwerke parallel im selben Luftraum zu betreiben, ohne sich gegenseitig zu stören.

### 2.2 Emergency Channel `112` (High-Priority)
* `112` ist kein isoliertes Sonderprotokoll, sondern ein **vordefinierter System-Channel** mit fest hinterlegtem Standard-Salt/Key, sodass im Krisenfall *jeder* kompatible Knoten Notrufe empfangen und weiterleiten kann.
* **Header-Flag `PRIORITY_EMERGENCY`:** Pakete im Channel `112` erhalten höchste Priorität:
  * **Queue Preemption:** Überholen normale Telemetrie-Pakete in der Sendewarteschlange.
  * **Sofortiges LoRa-Escalation-Routing:** `wtwgateway`-Knoten leiten `112`-Nachrichten bevorzugt über LoRa weiter und beachten strikte Deduplizierung (`Message-UUID` + `Seen-Cache`), um Routing-Loops zu verhindern.

### 2.3 Wijk-to-Wijk Gateways (`wtwgateway`) & Fallback-Logik
* **Rolle:** Spezielle Koordinator-Knoten auf Heltec LoRa Boards (ESP32 + SX1262/SX1278).
* **ESP-NOW -> LoRa Fallback:**
  1. Sendet ein lokales Mesh-Gerät oder Koordinator eine Nachricht per ESP-NOW und erhält nach **3 Sendeversuchen kein ACK**, wird die Nachricht als `UNREACHABLE_LOCAL` markiert und an das lokale `wtwgateway` eskaliert.
  2. Das `wtwgateway` prüft die **Forwarding-Policy** (Schutz des 868-MHz-Duty-Cycles: standardmäßig Weiterleitung für Channel `112` und explizit mit `FLAG_WTW_ROUTABLE` markierte Pakete).
  3. Das Paket wird über LoRa ausgestrahlt, vom `wtwgateway` des Ziel-Viertels empfangen und dort wieder ins lokale ESP-NOW-Netz eingespeist.
* **Loop-Prevention:** Der Header enthält eine `Origin-Wijk-ID` sowie einen `Hop-Counter` (max. LoRa-Hops konfigurierbar, z. B. 3).

### 2.4 Dual-Band-Unterstützung & Amateurfunk-Modus (`433 MHz` vs. `868 MHz`)
Die Hardware-Abstraktionsschicht (basierend auf `RadioLib`) unterstützt sowohl moderne **868 MHz Boards (SX1262)** als auch ältere **433 MHz Heltec Boards (SX1278)**:
* **868 MHz (ISM / Lizenzfrei):** Nutzt `lowsecc`-Verschlüsselung für alle Channels. Strikte Beachtung der 1-%-Duty-Cycle-Limits.
* **433 MHz (`HAM_MODE` / Amateurfunk):**
  * Zwingend **unverschlüsselte Übertragung** aller Nutzdaten (regulatorische Konformität im 70cm-Band).
  * Sendet ein konfigurierbares Rufzeichen (`Callsign`, z. B. im Header/Beacon) im Klartext mit.
  * **Gateway-Schutzregel:** Ein 433-MHz-Gateway routet *niemals* private, verschlüsselte `lowsecc`-Channels aus dem lokalen Netz auf 433 MHz. Es überträgt ausschließlich unverschlüsselte Amateurfunk-Channels sowie entschlüsselte `112`-Notfallmeldungen (falls für Notfunkbetrieb freigegeben).

### 2.5 Provisioning: Compile-Time & On-Demand Web-UI
* **Compile-Time Defaults:** Über `platformio.ini` / `config.h` können `Channel`, `Salt`, `Node-Role` und `LoRa-Band` direkt beim Flashen festgelegt werden.
* **Minimalistisches Captive Web-UI:** Um RAM und Strom im Normalbetrieb zu sparen (kein dauerhafter WiFi-AP parallel zu ESP-NOW), startet das Webinterface **on-demand** (z. B. durch Halten der `BOOT`/`PRG`-Taste für 3 Sekunden beim Start oder automatisch für 60 Sekunden bei leerem NVS-Speicher). Alle Parameter werden persistent im **NVS (Preferences)** abgelegt.

### 2.6 Ausblick: LoRa Companions & Mobile App als Sensor
* **Architektur-Vorbereitung:** Größere LoRa-Knoten fungieren künftig als **LoRa Companions** (Anbindung per BLE / Serial an ein Smartphone).
* **App als virtueller Sensor:** Eine Mobile App erfasst kritische Sensorwerte (**Unfall-/Sturzerkennung, Herzstillstand/Biometrie, GPS-Position**) und injiziert diese über das Companion-Interface als standardisiertes UniversalMesh-Sensorpaket (z. B. `SENSOR_TYPE_BIOMETRIC_EMERGENCY = 0x10`) direkt in den `112`- oder privaten Channel.

---

## 3. Modulare Build-Architektur (PlatformIO)

Um kleine ESP32-Sensorknoten (ohne LoRa-Hardware) nicht mit unnötigem Code zu belasten, wird das Projekt über **PlatformIO Build-Flags** modularisiert:

| Build-Flag | Funktion | Ziel-Hardware |
| :--- | :--- | :--- |
| `-D UM_ROLE_SENSOR` | Reiner ESP-NOW Sensor-Knoten mit `lowsecc` | ESP32 / ESP32-C3 / ESP32-C6 |
| `-D UM_ROLE_COORDINATOR` | Lokaler ESP-NOW Koordinator | ESP32 / ESP32-S3 |
| `-D UM_ROLE_WTW_GATEWAY` | Koordinator + LoRa-Bridge (`LoRaEx`) | Heltec WiFi LoRa 32 (V2/V3) |
| `-D UM_PLUGIN_LORA_EX` | Aktiviert `RadioLib`-Treiber & LoRa-Routing | Heltec 433 MHz / 868 MHz |
| `-D UM_LORA_BAND_433` | Aktiviert `HAM_MODE` (unverschlüsselt + Callsign) | Heltec 433 MHz (SX1278) |
| `-D UM_LORA_BAND_868` | Aktiviert 868 MHz ISM + `lowsecc` Encryption | Heltec 868 MHz (SX1262) |
| `-D UM_FEATURE_WEBCONFIG` | Aktiviert On-Demand Captive Portal + NVS | Alle Boards |
| `-D UM_PLUGIN_COMPANION` | Aktiviert BLE/Serial Bridge für Mobile-App-Sensoren | Größere LoRa-Nodes (z. B. T-Beam, Heltec V3) |

---

## 4. Antigravity Implementierungs-Roadmap (To-Do Liste)

Diese Aufgabenliste ist so strukturiert, dass sie Schritt für Schritt als Prompts/Tasks an **Antigravity** übergeben werden kann.

### Phase 1: Protokoll- & Core-Refactoring (Transport-Abstraktion)
- [x] **1.1 Transport-Interface (HAL) einführen:** Bestehenden ESP-NOW-Code im Core von UniversalMesh hinter ein abstraktes `ITransport`-Interface (`sendPacket()`, `onReceive()`, `getMaxPayloadSize()`) kapseln, damit ESP-NOW und LoRa parallel genutzt werden können. (`ITransport.h`, `EspNowTransport.h/.cpp`)
- [x] **1.2 UniversalMesh-Paketheader v2 definieren:** (`UMPacket.h` — `MeshPacketV2`, kompatibel neben v1 `MeshPacket`)
  - `Version` (4 Bit) + `Flags` (4 Bit: `PRIORITY_EMERGENCY`, `WTW_ROUTABLE`, `UNENCRYPTED_HAM`, `ACK_REQ`)
  - `ChannelHash` (2 Byte, unverschlüsselt für schnelles Filtering)
  - `MessageID` (2–4 Byte UUID für Deduplizierung)
  - `OriginWijkID` (4 Byte `uint32_t`, skaliert für >2.000 Koordinatoren / NL PC4 & CBS-Wijkcodes) & `HopCount` (4 Bit) / `MaxHops` (4 Bit)
  - `PayloadType` (1 Byte, inkl. `0x10` für Mobile/Biometric Emergency)
- [x] **1.3 Deduplizierungs-Ringpuffer bauen:** Einen speicherschonenden Ringpuffer (`SeenMessageCache`, z. B. letzte 64 `MessageID`s + Timestamp) implementieren, um Paket-Loops zwischen ESP-NOW und LoRa zuverlässig zu blockieren. (`SeenMessageCache.h/.cpp`)

### Phase 2: `lowsecc` Kryptografie & `112` Emergency Channel
- [x] **2.1 Key-Derivation-Modul (`UMCrypto`) erstellen:** Funktion `deriveChannelKey(channelName, salt)` mittels mbedTLS (SHA-256) implementieren. (`UMCrypto.h/.cpp`)
- [x] **2.2 Payload-Ver-/Entschlüsselung integrieren:** Symmetrische Verschlüsselung (AES-128-CTR oder ChaCha20) auf Payload-Ebene einbauen, gesteuert über den `ChannelHash`. (`UMCrypto::encryptPacketPayload` / `decryptPacketPayload`)
- [x] **2.3 System-Channel `112` hinterlegen:** Festen Standard-Salt/Key für Channel `112` definieren und das `PRIORITY_EMERGENCY`-Flag automatisch setzen, sobald auf Channel `112` gesendet wird.
- [x] **2.4 Priority-Queue implementieren:** Sendewarteschlange so umbauen, dass Pakete mit `PRIORITY_EMERGENCY` an den Anfang der Queue gesetzt werden (Preemption). (`PriorityPacketQueue.h/.cpp`)

### Phase 3: PlatformIO Modularisierung & On-Demand Web-UI
- [x] **3.1 `platformio.ini` Environments anlegen:** Build-Environments für `esp_sensor`, `esp_coordinator`, `heltec_wtw_868` und `heltec_wtw_433_ham` mit den entsprechenden `-D UM_*` Flags konfigurieren. (`platformio.ini`, `ini/coordinators.ini`, `ini/nodes.ini`, `ini/gateways.ini`)
- [x] **3.2 NVS-Konfigurationsmanager (`UMConfig`) bauen:** Speichern und Laden von `Channel`, `Salt`, `WijkID`, `Callsign` und `NodeRole` im ESP32 NVS (`Preferences`). Compile-Time-Werte als Fallback nutzen, wenn NVS leer ist. (`UMConfig.h/.cpp`)
- [x] **3.3 Minimalistisches On-Demand Webinterface entwickeln:** (`UMWebConfig.h/.cpp`)
  - Trigger über Boot-Button (3s gedrückt halten) oder leeren NVS.
  - Lightweight HTML-Formular (ohne externe CDNs/Frameworks) zum Setzen von Channel, Salt, Wijk-ID und Callsign + Neustart-Button.

### Phase 4: `LoRaEx` Extension & `wtwgateway` Logik
- [x] **4.1 `RadioLib`-Treiber integrieren:** Hardware-abstrakte LoRa-Klasse (`LoRaTransport`) für SX1278 (433 MHz) und SX1262 (868 MHz) anlegen. (`LoRaTransport.h/.cpp`)
- [x] **4.2 FreeRTOS-Task-Entkopplung:** LoRa-Sende-/Empfangsschleife in einen eigenen FreeRTOS-Task auslagern, gekoppelt über Thread-sichere Queues mit dem ESP-NOW-Task, damit langsame LoRa-Übertragungen das lokale Mesh nicht blockieren. (`LoRaTask.h/.cpp`)
- [x] **4.3 3x-Retry-Fallback im Koordinator umsetzen:** Wenn eine ESP-NOW-Zustellung nach 3 Versuchen ohne ACK fehlschlägt, das Paket an die `wtwgateway`-Routing-Engine übergeben. (`EspNowTransport::sendPacketWithRetry` & `UniversalMesh::sendV2ToCoordinator`)
- [x] **4.4 Gateway-Routing & `HAM_MODE`-Filter implementieren:** (`WTWRouter.h/.cpp`)
  - Auf `868 MHz`: Duty-Cycle-Tracker integrieren; Weiterleitung von `112` und `WTW_ROUTABLE`-Paketen.
  - Auf `433 MHz` (`UM_LORA_BAND_433`): Verschlüsselung deaktivieren, Rufzeichen anhängen und strikte Filterregel erzwingen (keine verschlüsselten privaten Channels ins Amateurfunkband routen).

### Phase 5: Vorbereitung LoRa Companion & Mobile App Sensorik
- [x] **5.1 Companion-Protokoll spezifizieren:** Einfaches serielles/BLE-Framing-Format (CRC-16 Binary-Struct + `UMBiometricEmergencyPayload` `0x10`) definieren, über das eine Mobile App Sensor-Payloads einliefern kann. (`CompanionProtocol.h/.cpp`)
- [ ] **5.2 BLE-Bridge-Plugin (`UM_PLUGIN_COMPANION`) erstellen:** Serial-Framing-Bridge und Nordic UART Service (NUS) UUIDs/Hooks (`UMCompanionBridge`) vorbereitet; vollständige BLE-GATT-Server-Anbindung folgt in v2.1.
- [x] **5.3 OLED-Status-UI für Gateways (Optional):** Kompakte Statusanzeige (`UMStatusDisplay`, `-D UM_FEATURE_DISPLAY`) für integrierte OLEDs (TTGO/Heltec I2C SSD1306) und TTGO T-Display (ST7789 TFT): aktiver Channel, Wijk-ID, Band 433/868, TX/RX & Forwarded-Counter, `112`-Alert-Banner.