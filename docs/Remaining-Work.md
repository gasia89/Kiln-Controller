# KilnManager Remaining Work

Updated 2026-12-27. Covers the controller, the remote (`remote/`) and the hardware. Background is in `Kiln-Controller-Spec-V1.md` and `Kiln-Remote-Spec-V1.md`.

## Status Summary

### Completed (committed)

- CT1780 1-Wire reader: discovery, CRC checks, 0.25 C decoding, duplicate-address rejection, non-blocking conversion state machine, `ThermocoupleFaultReason` in `/api/status`; live ambient read validated.
- Time-proportional SSR outputs (2000 ms window), outputs default off, no heating without a valid sample.
- Wi-Fi provisioning: secured setup AP, async scan, NVS credentials, station mode, recovery AP fallback, mDNS; validated on bare board.
- Heating profiles: model, executor (start/pause/resume/stop), SD card repository with atomic writes and default seeding, import/export.
- SD card logging with retention, debug console, 3-tab Web UI.
- Safety monitor with latched faults, PID control, profile holds, ESP-NOW remote (pairing, buttons, manual power, channel following), and per-firing CSV logs (fd9d0b0, 2026-12-18).

### Committed 2026-12-19 (d1fb013, remote in `remote/`)

- Over-the-air updates step 1 (controller updates itself, admin password, trial and rollback, progress page) and step 2 (controller updates the paired remote over ESP-NOW), both verified on hardware.
- `UploadGuard`: firmware uploads no longer trip the loop watchdog; SD debug logs readable at `/api/debug/log?files=1` and `?file=`.
- Remote: sleep after 2 minutes without a touch, verified on hardware.

## Remaining Work

### A. Finish and land the in-flight work

- [x] The remote firmware is under git: its own repository from 2026-12-18, moved into `remote/` of this repository with its history on 2026-12-19.
- [x] Both relays run from GPIO 25 through one 2N2222, so they always switch together; dry-fired on the bench.
- [ ] Verify with a low-voltage indicator that neither relay turns on during boot.

### B. ESP-NOW correctness and safety bugs (controller + remote)

Fixed 2026-12-13. Verified on hardware 2026-12-18: both boards flashed; the remote paired with the controller (controller reports `espNowPaired` with the remote's MAC, `espNowLinkActive` true from 1 Hz keepalives). Buttons tested on hardware 2026-12-18: START, PAUSE/RESUME, STOP and MANUAL reach the controller. Link drops found and fixed (remote settling on a neighbouring channel; controller modem sleep). The remote gained a manual-power panel (-10/-1/+1/+10) and state-aware PAUSE/RESUME and MANUAL/MAN OFF labels. Retested after the fixes: manual power (step keys, MAN OFF), manual power continuing while the remote was unplugged, and E-STOP all worked. See the open items below.


- [x] Remote sends `PairRequest` to each discovered kiln; the controller persists the master remote in NVS.
- [x] Single-master lock: control commands only from the paired remote; Stop/E-stop from anyone. `POST /api/espnow/unpair` releases the lock.
- [x] Remote sends 1 Hz `HeartbeatAck` keepalives to paired kilns.
- [x] ~~Link-loss failsafe for remote-issued manual power.~~ Removed 2026-12-18 by decision: the controller runs without the remote (Web UI remains a full control path); link loss is status only.
- [x] `StartProfile` rejects unknown or malformed IDs (`CommandError::ProfileNotFound` / `InvalidPayload`) instead of starting another profile.
- [x] `ClearFaults` reported `NotSupported` until the fault latch existed; it now clears faults (see C).
- [x] Packets are queued from the Wi-Fi task and handled on the loop task (the controller was being driven from two tasks). E-stop is latched even if the queue is full.
- [x] Declared payload length is checked against the received length on both sides.
- [x] Remote: fixed duplicate kiln slots when a pong arrived for a kiln already in a later slot; sequence numbers now increment.
- [x] Remote display went blank (backlight on) within a minute or two of showing a live kiln, in both views. Pre-existing (the original firmware does it too). Radio, power, and the panel link were ruled out on hardware; per-pixel text drawing straight to the ST7365P (thousands of address-window commands per card redraw) was the trigger. Cards are now drawn into one shared off-screen canvas (230 x 203, ~93 KB) and pushed in one write; verified 2026-12-18 in both views for 3+ minutes. Also removes the ~0.5 s redraw stall and flicker. The remote's `platformio.ini` now ignores the separate Adafruit GFX/BusIO libraries (DFRobot_GDL bundles its own GFX).
- [x] Remote layout: titles overlapped their divider lines and "deg F" dropped onto the next line. DFRobot's bundled `setTextSize()` line-feeds when the size changes with the cursor away from x = 0; every size change now comes before `setCursor()`. Units follow the digits' width, bottom-aligned; kiln names are cut to fit beside the state badge and the E-STOP button.

Still open:

- [x] Hardware test 2026-12-18: pairing, E-stop, and manual power continuing with the remote unplugged (link loss is status only, by decision).
- [ ] Still to test on hardware: rejection by a second remote, `POST /api/espnow/unpair` and re-pairing, PAUSE/RESUME on the current firmware.
- [ ] The remote still requests profile ID `"1"` for StartProfile. Real selection depends on D.
- [ ] Replace trust-on-first-use auto-pairing with an explicit pair action on the remote's Settings screen (E), and show pairing state on the Web UI.
- [ ] Telemetry `segmentElapsedSec` currently reports total elapsed; `HeartbeatAck`-based link status isn't shown on the remote yet.
- [ ] Optional: ESP-NOW encryption (PMK/LMK) for paired peers.
- [x] ESP-NOW and station Wi-Fi share the router's channel: the controller reports it (`wifiChannel` in telemetry and discovery replies) and the remote follows it. Tested with the router on channel 11 (2026-12-18).

### C. Controller safety and fault handling (deployment blockers)

Done 2026-12-13 (firmware builds; not yet tested on hardware). See the policy table in the controller spec.

- [x] `SafetyMonitor` with a single output gate for every mode.
- [x] Independent maximum temperature (`kMaxKilnTemperatureFahrenheit`, default 2350 F). Targets and profile segments above it are rejected.
- [x] Latched faults: over-temperature, sensor failure (after 10 s), uncommanded heating, ineffective heating, abnormal reset. Shown in `/api/status`, a Web UI banner with a confirmed Clear button, and ESP-NOW `faultFlags` / `KilnState::Fault`. `ClearFaults` and `POST /api/faults/clear` are wired up.
- [x] Manual heating requires valid sensors.
- [x] Startup: outputs off, nothing auto-resumes, abnormal resets latch a fault.
- [x] 8 s task watchdog on the loop task.
- [x] 16 host unit tests for `SafetyMonitor`, all passing (`wsl sh test/run_native_tests.sh`).

Still open:

- [ ] Confirm `kMaxKilnTemperatureFahrenheit` against the kiln's rating (kept at 2350 F for now, decided 2026-12-13).
- [ ] Bench-test each fault path with the SSR wires disconnected: unplug a thermocouple, lower the max temperature to trip over-temperature, hang the loop to trip the watchdog, then clear.
- [ ] Tune the stuck-output and ineffective-heating thresholds from real firing data.
- [ ] Confirm the SSR driver's 10 kΩ base pull-down keeps both relays off during a reset (circuit in the controller spec).
- [ ] Remote: a Clear Faults button and a fault-name display (telemetry already carries the bits).
- [x] Hardware protection decided 2026-12-19: a manual 2-pole UL 489 breaker instead of a contactor, fuses and an independent cutoff. Nothing removes power automatically if a relay fails shorted.

### D. Wireless profile sync (Remote Phase 4)

- [ ] Implement `ProfileListReq`/`ProfileListResp` on the controller and remote.
- [ ] Implement chunked `ProfileChunkTx`/`ProfileChunkAck` (128-byte chunks, CRC32) for download and upload, committed through `SdCardHeatingProfileRepository`.
- [ ] Remote: browse kiln profiles, cache them on the remote SD card (GPIO 5), and push to one or all kilns.

### E. Remote UI remaining (Phases 2–3)

- [ ] Decide between LVGL (as specified, PSRAM double-buffering) and the current DFRobot_GDL immediate-mode drawing. Update the spec either way.
- [ ] Split `main.cpp` into the drivers, managers, and screens planned in spec §5.1.
- [ ] Profile editor with an on-screen numeric keypad and a curve preview.
- [x] Sleep for battery use (2026-12-19): after 2 minutes without a touch the screen and panel go to sleep and the ESP32 light-sleeps with the radio off; a tap wakes it on the same view without pressing anything, and it stays awake while new firmware is on trial. Light sleep, not deep sleep: the touch INT (GPIO16) cannot wake deep sleep. Verified on the board with a 20 s test build (two wakes, no false wakes in 30 s asleep, no re-pairing) and at the 2-minute default. Estimate about 1 mA asleep plus the touch controller; not yet measured.
- [ ] Measure the remote's current awake and asleep (USB power meter) and size the battery from it; the estimate is about 2 Ah per week at one hour of use a day.
- [ ] Settings screen: scan and pair, rename kilns, °C/°F, brightness, sleep timeout (now fixed at 2 minutes, `REMOTE_SLEEP_AFTER_MS`). Persist settings in NVS.
- [ ] Focus view extras: top/bottom ΔT, ramp rate, soak countdown, diagnostics strip (TC status, SD health, SSR window).
- [ ] Automatic-hold (target temperature) entry from the remote.

### F. Temperature control

Done 2026-12-13 (firmware builds; host tests pass; not yet run on a kiln):

- [x] PID replaces bang-bang (`PidController`, one decision per 2 s SSR window, anti-windup, filtered derivative on error).
- [x] Fixed: profile ramps now follow the programmed rate (moving setpoint). Before, every ramp ran at full power.
- [x] Control-sensor policy: hottest by default, average optional (`kControlSensorPolicy` in `main.cpp`).
- [x] Closed-loop simulation tests (`test/test_kiln_control`) and PID/executor unit tests (`test/test_pid_controller`).
- [x] Ineffective-heating safety check no longer trips when a kiln needs high power to hold near its target.
- [x] ESP-NOW telemetry now reports per-segment elapsed time and the applied duty.

Still open:

- [ ] Tune the PID on the real kiln from firing logs (the CSV includes the P/I/D terms).
- [x] Guaranteed holds (10 F band, decided 2026-12-13): the hold timer starts once the kiln is within 10 F of the target; a 30-min stall guard starts it anyway if the kiln stops closing in. Failed-climb safety window relaxed to 60 min.
- [x] Pause/resume: all timers shift on resume; total elapsed excludes paused time.
- [ ] Time-remaining estimates ignore waits for temperature (nominal schedule only).
- [ ] Define ramp-rate limits per kiln (the profile validator allows up to 1800 F/h).

### G. Storage, logging, and power-loss resilience

- [x] Per-firing CSV logs in `/firings` (10 s rows plus events, through cool-down, newest 50 kept), listed and downloadable from Settings → Firing logs and `/api/firings`. Built and host-tested 2026-12-18. On the board, the remote button test showed pausing a firing near room temperature closed its log and resume opened a new file; a paused profile now keeps the session open (2 new tests). The closing "end" row also showed 0 s elapsed; it now carries the session's duration. Both fixes are uploaded; the pause fix still needs a hardware run.
- [x] Uploaded 2026-12-18: boots clean, `/firings` ready, `/api/firings` and `/api/firing` respond, bad names rejected.
- [ ] Verify on the board with heating: log created on first heating, rows every 10 s, closes when cool, download works. Deferred until the relays are wired (planned test: automatic hold at 120 F for ~2 min, then stop; expect `firing_00001.csv` with start, 10 s rows, and a mode-change row).
- [ ] Active-run checkpoint (profile ID, segment, elapsed, target), persisted periodically.
- [ ] Restart-with-checkpoint: come up off and require operator resume or discard.
- [ ] Detect USB versus battery power (VBUS divider to ADC) and add the PH2.0 battery. Expose the power source in status and telemetry.
- [x] Clock without Wi-Fi (2026-12-19, `feature/offline-clock`): browser time set automatically while unset, internet time wins, time zone inferred from the browser and changeable in Settings; offline setup on the kiln's own network; recovery retries the saved Wi-Fi.
- [ ] Test offline setup end to end on a phone (needs the saved Wi-Fi cleared, then re-entered), and a power cut without Wi-Fi (clock unset, set again on the next page load).
- [ ] Optional: a battery-backed clock (for example a DS3231 on I2C) so the time survives power cuts without Wi-Fi or a browser.

### H. Web and API hardening

- [ ] Authentication on state-changing routes, plus CSRF/same-origin protection. (Firmware updates already need the admin password, see J; the admin password could cover the rest.)
- [ ] Parameter validation with consistent error responses.
- [ ] UI confirmation for heating actions (the latched-fault banner is done; see C).
- [ ] Show gateway, RSSI, and uptime in the UI and API. Show ESP-NOW pairing state.
- [ ] Wi-Fi scan edge cases (duplicate and hidden SSIDs, timeout) and integration tests (wrong password, reconnect, fallback).

### I. Hardware verification and deployment gate

- [ ] Measure top/bottom calibration offsets against a reference.
- [ ] SSR: polarity and boot-pulse check, zero-cross versus random-fire, markings and datasheet, heat sink and derating, off-state leakage.
- [ ] Coil wiring, 2-pole breaker rating, and grounding review.
- [ ] Build the harness and test with mains disconnected, then a controlled no-load test.
- [ ] Test unplugged sensor, over-temperature, restart, E-stop (web and ESP-NOW), and remote-out-of-range during a run and in manual mode.
- [ ] Multi-kiln (2+) ESP-NOW field test, including range and reconnection.
- [ ] Operator acceptance checklist.

### J. Over-the-air updates

Step 1 (controller updates itself) done 2026-12-19 and tested on the board: password creation, refused unauthenticated upload, 0.5.1-test installed and kept after its trial, and a reset during 0.5.2-test's trial rolled back to 0.5.1-test.

- [x] `min_spiffs.csv` partitions (two 1.9 MB app slots); Wi-Fi settings and pairing survived the change.
- [x] Admin password (salted, iterated SHA-256 in NVS; USB serial `reset-admin-password`).
- [x] Firmware page and `POST /api/firmware`: idle, output 0 %, below 150 F; controller identity marker required; restart on success.
- [x] Trial boot: kept after 60 s on Wi-Fi; rolled back after a crash/reset or 5 min without Wi-Fi.
- [x] The page reports the last update's outcome, including why it rolled back and which version is running.
- [x] Install progress on the page: upload bar, restart spinner, and a validation bar timed from the controller's trial clock; resumes on reload.
- [x] Verified on the board 2026-12-19: 0.5.5-test installed and kept; a reset 10 s into 0.5.6-test's trial rolled back to 0.5.5-test, and the page showed the failure, its reason, and the running version.
- [ ] Exercise the 5-minute no-Wi-Fi rollback path on the board (needs a test image that does not connect).
- [x] Step 2: controller updates the paired remote over ESP-NOW. Built 2026-12-19: SD staging with identity check, stop-and-wait transfer (11 host tests incl. a lossy-link simulation), remote receiver with progress screen and trial/rollback, remote version and update record in the heartbeat, a remote section with progress stages on the firmware page. Controller 0.6.0 and remote 0.2.0 were flashed over USB.
- [x] Step 2 hardware test 2026-12-19: remote flashed to 0.2.0 over USB (pairing kept through the partition change); 0.2.1-test sent from the firmware page, installed, and kept after its trial (`result: succeeded`, 0.2.0 to 0.2.1-test).
- [x] The first attempt failed at 66 % of the upload to the controller: the SD debug log shows `Reset reason: task watchdog` (read via the new `/api/debug/log?files=1` and `?file=`). The web server reads an upload inside one loop pass with no time limit, and an SD write can block for seconds while the card allocates space; either can exceed the 8 s loop watchdog. Fixed 2026-12-19 with `UploadGuard`: during a firmware upload (controller or remote, kiln idle and cool only) the watchdog is 60 s, and the connection is closed after 20 s without data. Needs a hardware retest of a remote image upload.
- [x] Measured 2026-12-19 (`POST /api/debug/sd-bench`, 30 GB card at 4 MHz SPI, kiln idle): streaming 8 MB in 1436-byte writes ran at 335 KB/s with the slowest write 17 ms; 8192 open-append-close cycles of 64 bytes (how the logs write) averaged 18 ms, slowest 107 ms, with 150 of them at 50-250 ms bunched together (card housekeeping). No write came near the 8 s watchdog, so the failed upload was most likely a network stall, which `UploadGuard` now handles. Every SD operation on the loop is timed while the kiln's debug mode is on (`sdTiming` in `/api/status`: count, total, slowest and which, over 250 ms, over 1 s); turn debug mode on for the first real firings and watch it.
- [x] Debug log buffered (2026-12-19): SD output is collected and written once a second or at 1 KB, and flushed before deliberate restarts (update install, rollback). Measured on the board over one minute: 151 SD operations taking about 2.4 s before, 31 taking 0.9 s after; slowest 41 ms. Output still buffered at a crash or power loss (at most about a second) is lost from the SD copy only. Also fixed: `println` never wrote its line break to the SD file, so lines ran together and only the first line of each file had a timestamp.
- [ ] Test removing the SD card while running: `/api/status` then calls `SD.begin()` every 2 s to remount, and how long that blocks without a card is unmeasured.
- [ ] Still to exercise: reset the remote during a trial and check the rollback and its message on the page; a controller image offered as remote firmware is refused.
- [ ] Step 3: GitHub Actions builds both firmwares on a tag and publishes them as release files with a manifest (versions, checksums); the controller checks for and installs releases (needs a public repository or a separate public release repository).
- [ ] Step 4: ESP Web Tools install page (GitHub Pages) for the first USB flash.

### K. Enclosures

- [ ] Now: mount the mains parts and the controller on an open board for testing (decided 2026-12-28). Wire it as in `hardware/mains_wiring.html`. Test the 5 V side first, then the relays without the kiln, then the kiln, attended the whole time. Temporary only: never leave it energized unattended.
- [ ] Later: metal box for the mains parts. Draft layout in `hardware/mains_box_layout.scad` (16 × 20 × 8 in steel, 120 mm exhaust fan, filtered intake, breaker handle through the door). Before drilling: measure the heat sinks, terminal block and breaker, test the radio signal with the controller taped in place, and add the fan and its 1 A fuse to the mains wiring diagram.
- [ ] Later, with the metal box: decide whether to print the controller's back with `mount = "side"` in `controller_box.scad` (four M4 bolts, no ears). The files in `stl/` have the ears.
- [ ] Controller enclosure redesign (layout approved 2026-12-27, updated to the measured boards; not printed): front plate, ring of walls and a back that carries everything; screws from the front; three CT1780 boards; microSD reader, thermocouple boards and cables in a row along the bottom, the circuit split over two 50 × 70 perfboards above them; 5 V from the Mean Well through a cable hole and fuse F3 on the right perfboard, no power switch; the programming port reached by lifting the walls off. The mounted boards are measured; the fuse holder's pin spacing only matters for soldering.
- [ ] Firmware for three thermocouples: `kThermocoupleCount` is 1, the firing log and remote telemetry carry only two sensors.
- [ ] Print and build the remote enclosure (design approved 2026-12-27, not printed). Afterwards, compare the signal strength on and off a steel shelf. Check that the display posts (6.4 mm across, 5 mm at the board) clear the glass and the solder joints.
