# Kiln Remote & Multi-Kiln Wireless Specification (V1)

## Document Status

- **Created:** 2026-09-13
- **Status:** Architecture & Design Specification (Planning Phase)
- **Target Remote Board:** DFRobot FireBeetle 2 ESP32-E (N16R2 – 16MB Flash, 2MB PSRAM)
- **Target Display/Touch:** DFRobot 3.5" 480×320 IPS Capacitive Touchscreen with GDI Interface ([DFR1092 / Product 3025](https://www.dfrobot.com/product-3025.html))
- **Target Kiln Controllers:** DFRobot FireBeetle 2 ESP32-E nodes running `KilnManager`
- **Wireless Protocol:** ESP-NOW (2.4 GHz IEEE 802.11 peer-to-peer, offline / no-Wi-Fi router required)

---

## 1. Executive Summary & Pivot Goal

### 1.1 The Pivot: Offline-First Operation via ESP-NOW
The current Kiln Controller relies on Wi-Fi (SoftAP setup mode and Station mode) to serve a browser-based Web UI. In workshop, studio, and outdoor kiln environments, local Wi-Fi router coverage is often unavailable, unreliable, or cumbersome to configure.

This pivot introduces a **dedicated handheld/wall-mounted Kiln Remote Hub** communicating directly with one or multiple Kiln Controllers via **ESP-NOW**.

```
+-----------------------------------------------------------------------------------------+
|                                    KILN REMOTE HUB                                      |
|  FireBeetle 2 ESP32-E (N16R2) + 3.5" 480x320 IPS Capacitive Touch (ST7365P + GT911)    |
|  * Multi-Kiln Fleet Dashboard     * Realtime Telemetry & Graphs   * Profile Editor      |
|  * Manual Coil Power Sliders      * Synchronized SD Profile Sync  * Hardware E-Stop     |
+-----------------------------------------------------------------------------------------+
                                      |            ^
                                      | ESP-NOW    | Realtime Telemetry (1-2 Hz)
                                      | 2.4 GHz    | Auto-Discovery & Status
                                      v            |
            +--------------------------------------+--------------------------------------+
            |                                                                             |
            v                                                                             v
+--------------------------------------+                      +--------------------------------------+
|          KILN CONTROLLER #1          |                      |          KILN CONTROLLER #2          |
|  FireBeetle 2 ESP32-E                |                      |  FireBeetle 2 ESP32-E                |
|  * CT1780 Thermocouples (Top/Bottom) |                      |  * CT1780 Thermocouples (Top/Bottom) |
|  * Paired Phase SSR Outputs          |                      |  * Paired Phase SSR Outputs          |
|  * SD Card Profile Repository        |                      |  * SD Card Profile Repository        |
|  * Autonomous Safety & Failsafe      |                      |  * Autonomous Safety & Failsafe      |
+--------------------------------------+                      +--------------------------------------+
```

### 1.2 Core Requirements
1. **Zero-Wi-Fi Infrastructure:** Remote and Kilns communicate peer-to-peer with sub-10ms packet latency and ~100m open-air range without needing an external Wi-Fi router or SSID credentials.
2. **Multi-Kiln Fleet Management:** A single remote dynamically discovers, registers, monitors, and controls multiple kilns in range (supporting at least 1 to 8 distinct kiln nodes).
3. **Full Web UI Feature Parity:** The Remote replicate all functionality present in the current Web UI:
   - Live temperature monitoring (Celsius & Fahrenheit, dual sensor top/bottom).
   - Profile execution (Select, Start, Pause, Resume, Stop).
   - Profile creation and editing (ordered ramp, soak, cooling segments with visual timeline).
   - Manual heater output control (duty cycle percentage).
   - Target temperature hold mode.
   - Event logging, diagnostics, and fault clearance.
4. **Autonomous Kiln Safety:** The Kiln Controller continues running scheduled profiles autonomously if the Remote is switched off, out of range, or rebooted. Manual mode defaults to a safe zero-power timeout upon communication loss.
5. **Fluid Capacitive Touch Experience:** 5-point capacitive touch (GT911) driving a 480×320 IPS panel via LVGL (Light and Versatile Graphics Library) or custom hardware-accelerated GUI.

---

## 2. Hardware Architecture & Pinout

### 2.1 Kiln Remote Hardware Specifications
- **MCU:** DFRobot FireBeetle 2 ESP32-E N16R2 (ESP32-WROOM-32E, 16MB Flash, 2MB PSRAM).
- **Display Module:** DFRobot DFR1092 (3.5" IPS 480×320 Capacitive Touch Screen, GDI Interface, optical bonding, 178° viewing angle).
- **Display Controller IC:** ST7365P (SPI interface, 16-bit RGB565 color).
- **Touch Controller IC:** Goodix GT911 (I2C interface, address `0x5D`, 5-point capacitive touch).
- **Onboard Screen MicroSD:** Built-in push-push MicroSD card slot on the DFR1092 screen module (`SD_CS = D8` / GPIO 5) loaded with a 32GB FAT32 card for remote profile caching, offline logs, and GUI assets.
- **GUI Engine Support:** LVGL (Light and Versatile Graphics Library) v8.3 / v9.x with double-buffering allocated in 2MB PSRAM for high-performance 60 FPS rendering.
- **Connection:** Single 18-pin 0.5mm FPC GDI cable directly connecting the FireBeetle 2 ESP32-E GDI port to the DFR1092 screen GDI port.
- **Power:** USB-C 5V input or 3.7V LiPo battery via onboard FireBeetle charging circuit.

### 2.2 Verified GDI & GPIO Pin Mapping on Kiln Remote

| Signal | Function | ESP32 GPIO | FireBeetle 2 Variant Pin | Wiring via GDI Cable |
|---|---|---|---|---|
| **VCC** | Screen Power | 3.3V | 3V3 | Dedicated GDI power line |
| **GND** | System Ground | GND | GND | Dedicated GDI ground line |
| **CLK / SCK** | SPI Clock | GPIO 18 | `SCK` | Hardware SPI Bus |
| **MOSI / SI** | SPI Master Out | GPIO 23 | `MOSI` | Hardware SPI Bus |
| **MISO / SO** | SPI Master In | GPIO 19 | `MISO` | Hardware SPI Bus |
| **TFT_CS** | Display Chip Select | GPIO 14 | `D6` | GDI Port Pin |
| **TFT_DC** | Data / Command | GPIO 25 | `D2` | GDI Port Pin |
| **TFT_RST** | Display Reset | GPIO 26 | `D3` | GDI Port Pin |
| **TFT_BL** | Backlight Control | GPIO 12 | `D13` | GDI Backlight Enable (active-high) |
| **TOUCH_SDA** | I2C Data | GPIO 21 | `SDA` | Hardware I2C Bus |
| **TOUCH_SCL** | I2C Clock | GPIO 22 | `SCL` | Hardware I2C Bus |
| **TOUCH_INT** | Touch Interrupt | GPIO 16 | `D11` | GDI Port Pin |
| **TOUCH_RST** | Touch Reset | GPIO 17 | `D10` | GDI Port Pin |
| **SD_CS** | Screen MicroSD CS | GPIO 5 | `D8` | GDI MicroSD Chip Select (32GB Slot) |

---

## 3. ESP-NOW Communication Protocol

### 3.1 Network Topology & Protocol Principles
- **Protocol:** ESP-NOW (unencrypted or AES-CCMP encrypted with paired secret key).
- **Physical Channel:** Channel 1 default (auto-synced on discovery).
- **Packet Constraints:** Maximum payload 250 bytes per frame. Messages larger than 200 bytes (e.g. heating profiles) utilize a lightweight chunking/reassembly framing protocol.
- **Addressing:** MAC address-based unicast with global broadcast for initial discovery beacons.

```mermaid
sequenceDiagram
    autonumber
    participant R as Kiln Remote
    participant K as Kiln Controller (Node)

    Note over R,K: Phase 1: Dynamic Discovery & Pairing
    R->>K: ESP-NOW Broadcast (MSG_DISCOVERY_PING, Ch 1)
    K->>R: ESP-NOW Unicast (MSG_DISCOVERY_PONG, NodeName, MAC, CapFlags)
    R->>K: ESP-NOW Unicast (MSG_PAIR_REQ, Alias, RemoteMAC)
    K->>R: ESP-NOW Unicast (MSG_PAIR_ACK, PairState=OK)

    Note over R,K: Phase 2: Real-time Telemetry (1 Hz)
    loop Every 1000ms
        K->>R: MSG_TELEMETRY (TempTop, TempBottom, Target, State, SSR1, SSR2, Alerts)
        R->>K: MSG_TELEMETRY_ACK (Optional / Heartbeat keepalive)
    end

    Note over R,K: Phase 3: Control Commands
    R->>K: MSG_CMD_START_PROFILE (ProfileID, Timestamp)
    K->>R: MSG_CMD_ACK (Status=Accepted, ActiveProfile=ID)

    Note over R,K: Phase 4: Profile Sync (Chunked Transfer)
    R->>K: MSG_PROFILE_GET_REQ (ProfileID)
    K->>R: MSG_PROFILE_CHUNK (Chunk 1/N, Bytes...)
    K->>R: MSG_PROFILE_CHUNK (Chunk N/N, CRC32)
    R->>K: MSG_PROFILE_ACK (CRC=Valid)
```

### 3.2 Packet Structure & Message Definitions

All packets share a common 8-byte header:

```c
#pragma pack(push, 1)

enum class MessageType : uint8_t {
    DiscoveryPing    = 0x01,
    DiscoveryPong    = 0x02,
    PairRequest      = 0x03,
    PairResponse     = 0x04,
    Telemetry        = 0x10,
    HeartbeatAck     = 0x11,
    CommandAction    = 0x20,
    CommandAck       = 0x21,
    ProfileListReq   = 0x30,
    ProfileListResp  = 0x31,
    ProfileChunkTx   = 0x32,
    ProfileChunkAck  = 0x33,
    EmergencyStop    = 0xFF
};

struct PacketHeader {
    uint8_t magic[2];        // 0x4B, 0x4D ('K', 'M')
    uint8_t protocolVersion; // 0x01
    MessageType msgType;     // MessageType enum
    uint16_t sequenceNumber; // Rolling monotonic sequence ID
    uint16_t payloadLength;  // Size of following payload
};
```

#### 3.2.1 Telemetry Payload (`0x10`) — 109 Bytes
Sent by each Kiln Controller at 1.0 Hz:
```c
struct EspNowTelemetryPayload {
    uint32_t uptimeSeconds;
    float currentTempC[2];      // Sensor 0 (Top), Sensor 1 (Bottom)
    float targetTempC;
    uint8_t sensorValidityMask; // Bit 0: Sensor 0, Bit 1: Sensor 1
    KilnState kilnState;
    uint8_t ssrDutyPercent;     // Shared duty for both SSRs, 0-100%
    char activeProfileId[16];   // Active running profile ID (null-terminated)
    char activeProfileName[32]; // Active profile name (e.g. "Bisque Cone 04")
    char activeSegmentName[24]; // Active segment name (e.g. "Ramp to 220 F")
    uint8_t activeSegmentIndex; // Current profile step (0-based)
    uint8_t totalSegments;      // Total steps in profile
    uint32_t segmentElapsedSec; // Elapsed in current step
    uint32_t totalElapsedSec;   // Total firing time elapsed
    uint32_t totalDurationSec;  // Total estimated firing duration in seconds
    uint32_t faultFlags;        // Safety fault bitmask
    uint8_t wifiChannel;        // Kiln's actual Wi-Fi channel (0 = unknown)
    uint8_t debugMode;          // 1 while the kiln's debug mode is on
};
```

#### 3.2.2 Command Action Payload (`0x20`) — 28 Bytes
Sent by Remote to execute actions:
```c
enum class RemoteCommand : uint8_t {
    Stop            = 0x00,
    StartProfile    = 0x01,
    PauseProfile    = 0x02,
    ResumeProfile   = 0x03,
    SetManualPower  = 0x04,
    SetAutomaticHold= 0x05,
    ClearFaults     = 0x06,
    SetDebugMode    = 0x07   // data.debugMode.enabled: 1 on, 0 off
};

struct CommandPayload {
    RemoteCommand cmd;
    union {
        struct {
            char profileId[16];
        } startProfile;
        struct {
            uint8_t powerPercent;
        } manualPower;
        struct {
            float holdTempCelsius;
        } automaticHold;
    } data;
};
```

#### 3.2.3 Emergency Stop (`0xFF`)
Special high-priority broadcast/unicast payload that immediately cuts SSR power to 0% and transitions the controller to the safe `Stopped` state.

---

## 4. Kiln Remote UI & Interaction Architecture

### 4.1 Display Layout & Framework
- **Resolution:** 480 × 320 px (Landscape orientation).
- **GUI Engine:** LVGL v8.3 / v9.x or optimized lightweight embedded widgets.
- **Color Palette:**
  - Dark Theme Background (`#121212`) for high contrast and reduced power.
  - Accent Firing Orange (`#FF5722`) for active heating and setpoints.
  - Emerald Green (`#4CAF50`) for ready/completed states.
  - Alert Red (`#F44336`) for over-temperature, thermocouple fault, or E-Stop.
  - Cool Cyan (`#00BCD4`) for cooling segments and soak phases.

### 4.2 Screen Wireframes & Navigation Flow

```
+-----------------------------------------------------------------------------+
| [FLEET]  [PROFILES]  [SETTINGS]                   RSSI: -64dBm  12:45 PM [!] |  <-- Top Status Bar
+-----------------------------------------------------------------------------+
|                                                                             |
|  +---------------------------+       +---------------------------+          |
|  | KILN 1: Cone 6 Studio     |       | KILN 2: Burnout Lab       |          |
|  | Temp: 1845°F  -> 2228°F   |       | Temp: 150°F   -> IDLE     |          |
|  | [ RAMP 2/3 ]  Duty: 85%   |       | [ STANDBY ]   Duty: 0%    |          |
|  | Status: RUNNING (02h 15m) |       | Status: READY             |          |
|  +---------------------------+       +---------------------------+          |
|                                                                             |
|  +---------------------------+       +---------------------------+          |
|  | + PAIR NEW KILN           |       | [!] GLOBAL EMERGENCY STOP |          |
|  | (Scans nearby ESP-NOW)    |       | (Immediate Kill All SSRA) |          |
|  +---------------------------+       +---------------------------+          |
|                                                                             |
+-----------------------------------------------------------------------------+
```

#### Screen Flow Breakdown:
1. **Fleet Dashboard (Home):**
   - Live grid cards for all paired kilns.
   - Shows Kiln Name, Current Temp (large font), Target, Firing Status Badge, and SSR Duty indicator.
   - Touching any kiln card opens its **Kiln Focus View**.
   - Global **Emergency Stop** button permanently accessible.

2. **Kiln Focus View (Detail & Control):**
   - **Large Live Gauge / Readout:** Primary chamber temperature + secondary dual-sensor readout (Top/Bottom difference $\Delta T$).
   - **Segment Progress Tracker:** Visual graph/stepper showing current segment, ramp rate (°F/hr), soak countdown timer, and total elapsed duration.
   - **Quick Action Bar:** `[START]`, `[PAUSE]`, `[RESUME]`, `[STOP]`, and `[MANUAL OVERRIDE]`.
   - **Diagnostic Strip:** Thermocouple 1-Wire status, SD card health, SSR cycle window indicator.

3. **Heating Profile Manager & On-Screen Editor:**
   - **Profile Library:** Browse profiles stored locally on Remote or fetched directly from Kiln SD card.
   - **Visual Step Editor:**
     - Add / Delete / Reorder segments (Ramp, Soak, Controlled Cool).
     - Full on-screen touch numeric keypad to enter target temperatures, ramp rates (°/hr), and soak minutes without a physical keyboard.
     - Graph preview of the resulting thermal curve with total duration calculation.
   - **Wireless Profile Sync:** One-touch button to upload the profile to one or all paired kilns.

4. **Manual Mode & Bench Tuning:**
  - Touch slider (0–100%) for the shared paired-SSR heater output.
   - Real-time response feedback displaying actual thermocouple rise rate.
   - Safety Deadman Heartbeat (auto shutoff after 5s if communication drops).

5. **Settings & Wireless Discovery:**
   - Built: **SETTINGS** in the fleet header opens a Debug Mode screen with an ON/OFF switch for this remote (saved in NVS `remote`/`debug`; adds the 5 s status line, touches and button presses to the serial log) and one per visible kiln (sends `SetDebugMode`; shows `...` until the kiln's telemetry agrees, up to 3 s). Kilns paired to another remote are listed without a switch. The header button is orange and reads `SETTINGS DBG` while the remote's own debug mode is on.
   - Scan for un-paired Kilns in range.
   - Rename kilns, set temperature units (°C / °F), screen brightness slider, and backlight timeout.

---

## 5. Software Architecture & File Plan

### 5.1 Kiln Remote Firmware Structure (`remote/`)
The remote is a separate PlatformIO project in `remote/` of this repository (moved there 2026-12-19). It shares `include/EspNowProtocol.h` and the firmware update headers with the controller through `-I../include`. Today it is one `src/main.cpp` plus the update receiver; the layout below is the planned split.

```
remote/
  platformio.ini                         # Remote build environment (dfrobot_firebeetle2_esp32e)
  include/
    DisplayDriver.h                      # ST7365P SPI display & backlight driver
    TouchDriver.h                        # GT911 I2C touch controller interface
    EspNowClient.h                       # ESP-NOW transceiver, peer registration, ACK management
    KilnPeerManager.h                    # Multi-kiln fleet state, telemetry cache & pairing
    ProfileSyncManager.h                 # Chunked wireless profile upload/download
    RemoteConfig.h                       # NVS settings (paired kilns, units, brightness)
    ui/
      UiEngine.h                         # LVGL / widget engine coordinator
      ScreenFleetDashboard.h             # Multi-kiln overview screen
      ScreenKilnFocus.h                  # Single-kiln live telemetry & control screen
      ScreenProfileEditor.h              # Profile builder & touch keypad
      ScreenManualMode.h                 # Manual coil sliders screen
      ScreenSettings.h                   # Pairing, scan, and system preferences
  src/
    DisplayDriver.cpp
    TouchDriver.cpp
    EspNowClient.cpp
    KilnPeerManager.cpp
    ProfileSyncManager.cpp
    RemoteConfig.cpp
    ui/
      UiEngine.cpp
      ScreenFleetDashboard.cpp
      ScreenKilnFocus.cpp
      ScreenProfileEditor.cpp
      ScreenManualMode.cpp
      ScreenSettings.cpp
    main.cpp
```

### 5.2 Kiln Controller Firmware Updates (`KilnManager/`)
To support the remote, the existing `KilnManager` controller codebase will be extended with:
1. `include/EspNowKilnService.h` & `src/EspNowKilnService.cpp`:
   - Runs alongside or in place of `KilnWebServer`.
   - Handles `MSG_DISCOVERY_PING` and sends node capabilities (`MSG_DISCOVERY_PONG`).
   - Handles pairing requests and registers the Remote MAC as a trusted peer.
   - Broadcasts `TelemetryPayload` every 1000ms.
   - Receives `CommandPayload` and invokes `KilnController` methods (`startProfile`, `stop`, `pauseProfile`, `setManualCoil`, etc.).
   - Implements chunked read/write with `SdCardHeatingProfileRepository` for wireless profile syncing.
2. `include/EspNowProtocol.h`:
   - Shared single-source-of-truth header containing all packet definitions, structs, opcodes, and CRC helpers used by both Kiln Controller and Kiln Remote.

---

## 6. Safety, Reliability & Failsafe Design

| Risk Scenario | System Response & Mitigation |
|---|---|
| **Remote Battery Dies / Goes Out of Range during Active Profile** | **Autonomous Continuation:** The Kiln Controller executes the profile independently from its local memory and SD card. Heating does NOT stop merely because the remote disconnects. |
| **Remote Disconnects during Manual Coil Mode** | **Autonomous Continuation:** Manual power keeps running at the requested level, the same as manual power set from the Web UI. The controller is fully operable from its Web UI without the remote. The paired remote sends a `HeartbeatAck` every 1000 ms (since 2026-12-19 it carries `EspNowRemoteStatusPayload`: firmware version and update record); after 5000 ms without one the controller reports the link as down (`espNowLinkActive` false), as status only. `SafetyMonitor` limits (maximum temperature, sensor faults, failed-heating detection) apply regardless of who set the power. |
| **Thermocouple Failure / 1-Wire Disconnect** | **Instant Hardware Shutdown:** Existing CT1780 safety rules immediately turn off all SSR outputs. An alert packet is queued via ESP-NOW to flag the Remote screen red. |
| **Conflicting Commands from Multiple Remotes** | **Single Active Master Lock:** A Kiln Controller accepts control commands only from its currently paired Master Remote MAC, persisted in NVS. The first remote to pair wins; a different remote is rejected until the kiln is unpaired (`POST /api/espnow/unpair`). `Stop` and `EmergencyStop` are accepted from any sender. |
| **Packet Corruption / Lost Chunk during Profile Transfer** | **CRC32 & Chunk ACK Verification:** Profiles are transferred with 128-byte chunk sequence IDs and verified with an overall CRC32 hash before committing to SD card flash. |
| **Emergency Stop Press** | **Immediate Priority Overwrite:** E-Stop packets use high-priority bypass queues and force immediate shutdown on the target kiln (or all kilns on broadcast). |

---

## 7. Step-by-Step Implementation Roadmap

```mermaid
gantt
    title Kiln Remote Implementation Roadmap
    dateFormat  YYYY-MM-DD
    section Phase 1: Core Protocol
    Define EspNowProtocol.h & Packet Structs         :p1a, 2026-09-14, 2d
    Implement EspNowService on Kiln Controller      :p1b, after p1a, 3d
    Unit Test Telemetry & Discovery Simulation      :p1c, after p1b, 2d

    section Phase 2: Remote Hardware & Graphics
    Display & Touch Driver Bringup (ST7365P+GT911)  :p2a, after p1c, 3d
    LVGL / GUI Engine Initialization                :p2b, after p2a, 3d
    Touch Calibration & Screen Navigation           :p2c, after p2b, 2d

    section Phase 3: Remote UI Screens
    Fleet Dashboard & Kiln Card Widgets             :p3a, after p2c, 3d
    Kiln Focus & Realtime Telemetry Display         :p3b, after p3a, 3d
    Manual Mode Sliders & E-Stop                    :p3c, after p3b, 2d
    Profile Editor & Touch Keypad                   :p3d, after p3c, 4d

    section Phase 4: Wireless Profile Sync
    Chunked Profile Transfer Protocol               :p4a, after p3d, 3d
    SD Card Remote Browser & Upload/Download        :p4b, after p4a, 3d

    section Phase 5: Integration & Safety Testing
    Multi-Kiln Fleet Emulation & Range Testing      :p5a, after p4b, 3d
    Failsafe Watchdog & E-Stop Live Validation      :p5b, after p5a, 2d
```

### Phase Details:
- **Phase 1: Shared ESP-NOW Protocol & Controller Integration**
  - Create `include/EspNowProtocol.h` shared between projects.
  - Implement `EspNowKilnService` on `KilnManager` and hook into `main.cpp` loop.
  - Verify discovery, pairing, and 1 Hz telemetry broadcast.

- **Phase 2: Remote Hardware & Driver Bringup**
  - Configure PlatformIO environment for FireBeetle 2 ESP32-E with 16MB Flash / 2MB PSRAM.
  - Integrate ST7365P SPI display driver and GT911 I2C touch driver over GDI interface.
  - Configure GUI library (LVGL) with double buffering in PSRAM.

- **Phase 3: Touch Screen UI Development**
  - Implement Fleet Dashboard (multi-kiln view).
  - Implement Single Kiln Focus View with live temperatures, setpoints, and status.
  - Implement Manual Mode with touch sliders.
  - Implement Heating Profile Editor with step management and touch numeric input.

- **Phase 4: Remote Profile Sync & SD Interoperability**
  - Implement chunked profile download/upload over ESP-NOW.
  - Allow storing profiles locally on the Remote and flashing them to any selected Kiln.

- **Phase 5: Safety Validation, Range & Multi-Kiln Field Testing**
  - Test simultaneous multi-kiln operation (2+ kilns).
  - Validate packet loss handling, range limits (~100m), and out-of-range reconnection.
  - Verify failsafe behaviors: kiln autonomous run upon remote power loss (profiles, holds, and manual power) and emergency stop response.

---

## 8. Decision & Implementation Log

| Date | Milestone / Decision | Details |
|---|---|---|
| 2026-12-19 | Per-device debug mode from a Settings screen | Debug mode is switched per device at runtime, so one kiln can be debugged without the others or the remote. The remote's own setting quiets its serial log when off (status line, touches, button presses); pairing, channel, update, sleep and error messages always print. Kiln switches send `SetDebugMode` (0x07) and read the result back from telemetry (`debugMode`, appended) |
| 2026-09-13 | Create Kiln Remote Hub Architecture & Wire Protocol | Defined ESP-NOW peer-to-peer telemetry and command framing protocol in `EspNowProtocol.h` for offline multi-kiln fleet management |
| 2026-09-13 | Bring up FireBeetle 2 ESP32-E & DFR1092 3.5" IPS Display | Configured ST7365P SPI display driver (`TFT_DC=D2`, `TFT_CS=D6`, `TFT_RST=D3`, `TFT_BL=D13`) and GT911 I2C touch controller (`SDA=21`, `SCL=22`, `RST=D10`, `INT=D11`) |
| 2026-09-13 | Resolve SPI Bus Contention & Panel Blanking | Held screen MicroSD CS (`D8`) HIGH during display boot to eliminate floating SPI bus contention that caused ST7365P controller crashes |
| 2026-09-13 | Implement Auto RF Channel Hopping on Remote | Enabled dynamic 2.4 GHz channel hopping (1..11) so Remote locks automatically onto any Kiln Controller's active Wi-Fi channel |
| 2026-09-13 | Deploy Multi-Kiln Fleet Grid & Fullscreen Expanded Detail View | Implemented 2x2 fleet grid displaying kiln name, live temperature, and profile/manual status. Touching any kiln expands into full-screen view with step progression, duration, percentage calculation, progress bar, and touch controls |
| 2026-09-13 | Fix Touch Coordinate Offset & Telemetry Jitter | Corrected GT911 landscape orientation mapping without driver offset bugs and added dirty-checking state cache for zero-flicker UI updates |
| 2026-12-13 | Pairing, heartbeat, and master lock | Remote auto-pairs with each discovered kiln (retry 2 s, or 10 s once rejected), sends 1 Hz heartbeats to paired kilns, and only sends Stop to unpaired kilns. Controller handles packets on its main loop, persists the master remote, rejects unknown profile IDs, and adds `CommandError` codes to `CommandAck`. Pairing is trust-on-first-use until the Settings pairing screen exists |
| 2026-12-18 | No power cutoff on remote link loss | Replaces the 5 s manual-power timeout. A remote whose battery dies should not stop a kiln the Web UI can still run and stop; `SafetyMonitor` still governs heating. Link state is reported as status only, and unpairing no longer turns manual power off |
| 2026-12-18 | Remote follows the kiln's Wi-Fi channel | Telemetry and discovery replies carry the kiln's actual channel (`wifiChannel`, appended). A nearby remote could hear the kiln several channels away and stop hopping there, but few of its keepalives arrived. The controller also disables Wi-Fi modem sleep, which made it miss ESP-NOW frames |
| 2026-12-19 | Sleep after 2 minutes without a touch | For a battery to last about a week (awake the remote draws an estimated 170-230 mA: radio always listening plus backlight). Screen off (backlight low, ST7365P SLPIN), Wi-Fi stopped, ESP32 light sleep; wakes on the GT911 INT line with a 400 ms I2C poll as a fallback. Light sleep because GPIO16 is not an RTC pin; RAM is kept, so the view, pairing and channel survive and the kilns get a grace period before counting as lost. The waking tap is not treated as a press. No sleep while new firmware is on trial. The kiln sees the link as down while the remote sleeps (status only); the remote's E-stop works only while awake |
| 2026-12-19 | Wireless firmware updates from the paired kiln | `RemoteFirmwareReceiver` takes `RemoteFw*` messages (0x40-0x45) from the paired kiln only, installs into the spare slot (`min_spiffs.csv`), and shows a full-screen progress view (touch ignored, no channel hopping). New firmware runs on trial: kept after 30 s hearing the kiln, otherwise rolled back; the outcome and reason are kept in NVS (`fwupdate`) and reported in the heartbeat. Version in `src/RemoteVersion.h` |
| 2026-12-18 | Off-screen card rendering | Blank-panel failures returned once live telemetry redrew cards every second (the 2026-09-13 SD CS fix did not cover it). Drawing text straight to the ST7365P sends an address window per pixel; cards are now rendered into a shared GFXcanvas16 and pushed as one block. Header and buttons still draw directly once per view change |
