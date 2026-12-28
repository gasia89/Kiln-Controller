# Kiln Controller Specification V1

## Document Status

- Created: 2026-09-09
- Status: Development foundation; not ready for unattended kiln operation
- Repository: `gasia89/Kiln-Controller`
- Target board: DFRobot FireBeetle 2 ESP32-E
- PlatformIO board ID: `dfrobot_firebeetle2_esp32e`
- Framework: Arduino
- Verified USB port: `COM8`
- Verified MCU: ESP32-D0WD-V3, MAC `c0:cd:d6:c7:f8:24`

## Current State

The controller firmware runs on the FireBeetle. It provides Wi-Fi setup, the Web UI and JSON API, profile firing with PID control, latched safety faults, firing logs, the ESP-NOW remote and wireless updates. One time-proportional output on GPIO 25 drives both SSRs. It starts off and stays off without valid thermocouple readings.

Live CT1780 readings and the microSD reader are confirmed on the bench. In a dry run with no mains connected, the relays' indicator lights followed manual power set from the remote. Nothing has been tested on the kiln yet.

Drawings: [controller board wiring](../hardware/enclosures/controller_wiring.html), [mains wiring](../hardware/mains_wiring.html) and [enclosures](../hardware/enclosures/README.md).

## Current Architecture

- `IThermocoupleReader`: reusable sensor-reader abstraction
- `Ct1780ThermocoupleReader`: CT1780 1-Wire discovery, addressing, conversion, scratchpad decoding, and diagnostic bus logging
- `TemperatureSample`: Celsius value, validity flag, and Fahrenheit conversion
- `TimeProportionalSsr`: slow time-window control for the heating element SSR
- `KilnController`: sensor polling, manual mode, automatic baseline, profile execution, and the single output gate
- `SafetyMonitor`: hardware-independent safety layer (sensor inhibit, latched faults, over-temperature, stuck/ineffective output detection)
- `IHeatingProfileRepository`: heating profile storage abstraction interface
- `SdCardHeatingProfileRepository`: microSD card JSON profile repository with automatic default profile seeding (`/profiles/<id>.json`), hardware self-test, and atomic `.tmp` writes
- `FiringLogSession` / `FiringLogger`: per-firing CSV logs on the SD card (session logic is hardware-independent and unit tested)
- `DebugLog`: unified serial output, in-memory Web UI ring buffer, and rotating SD card log persistence (`/logs/log_XXXXX.txt`) with configurable retention (default 48 hours) and timestamping
- `KilnWebServer`: HTTP routes, JSON API, setup AP provisioning, and 3-tab responsive Web UI (Operations with grid/filters/modal, Profile Manager, Manual Mode)
- `main.cpp`: hardware composition, SD card init/self-test, Wi-Fi provisioning, and main loop

## Current Hardware Assumptions

These are provisional and must be confirmed before wiring or deployment:

- One CT1780 reader bus with one sensor for testing, two planned for production, and room for a third in the enclosure
- Per-sensor calibration offsets for top/bottom thermal differences
- SSR control window: 2000 ms
- Wi-Fi mode: secured, device-specific setup access point on first boot or recovery; station mode after successful provisioning
- Web address: setup page at the setup AP IP during provisioning, then the station-mode DHCP IP or `http://kilnmanager.local/`
- SSR output polarity: active-high at the GPIO (high = relay on), through one 2N2222 low-side driver that switches both relay inputs
- Mains switching: one manual 2-pole UL 489 breaker; no contactor, no fuses in the kiln circuit and no automatic hardware cutoff
- SSRs are treated as time-proportional outputs, not high-frequency PWM outputs
- **Single heater output:** The two mains phases remain electrically separate and are switched by separate SSRs, but both SSR inputs hang off one driver on one GPIO, GPIO 25 (`25/D2`). The relays cannot be switched independently, by firmware or by a wiring fault on a second pin. GPIO 26 (`26/D3`) is unused.

### Wiring & GPIO Pinout Reference (FireBeetle 2 ESP32-E)

Header layout (USB-C port facing UP, board back/silkscreen facing UP, pins listed in physical order from bottom to top):

| Header Pos (Bottom → Top) | Silkscreen Label | ESP32 GPIO | Assigned Signal / Peripheral | Wiring Notes & Role |
|---|---|---|---|---|
| 1 | `3/RXD` | GPIO 3 | Serial RX | USB Serial / Flashing |
| 2 | `1/TXD` | GPIO 1 | Serial TX | USB Serial / Flashing |
| 3 | `25/D2` | GPIO 25 | **Heater SSR control (both relays)** | Active-high time-proportional output to Q1's base through 560 Ω (10 kΩ base pull-down); Q1 switches both SSR inputs |
| 4 | `26/D3` | GPIO 26 | Unused | Leave unconnected |
| 5 | `0/D5` | GPIO 0 | *BOOT Pin* | **Do NOT connect CS here!** (Pulling low on boot forces bootloader mode) |
| 6 | `14/D6` | GPIO 14 | **CT1780 1-Wire Data** | 1-Wire data bus (requires external 4.7 kΩ pull-up resistor to 3.3V) |
| 7 | `13/D7` | GPIO 13 | **HW-125 MicroSD CS** | SPI Chip Select (`CS`) for HW-125 card reader |
| 8 | `2/D9` | GPIO 2 | Onboard LED | `LED_BUILTIN` status indicator |
| 9 | `21/SDA` | GPIO 21 | I2C SDA | Reserved / Unused |
| 10 | `22/SCL` | GPIO 22 | I2C SCL | Reserved / Unused |
| 11 | `19/MISO` | GPIO 19 | **HW-125 MicroSD MISO** | SPI Master In Slave Out (`MISO`) |
| 12 | `23/MOSI` | GPIO 23 | **HW-125 MicroSD MOSI** | SPI Master Out Slave In (`MOSI`) |
| 13 | `18/SCK` | GPIO 18 | **HW-125 MicroSD SCK** | SPI Clock (`SCK`) |
| 14 | `EN` | EN | Chip Enable | Reset button / Enable line |
| 15 | `GND` | GND | **System Ground** | Common ground return for MCU, CT1780, HW-125, and SSR |
| 16 | `NC` | NC | No Connect | Unused |
| 17 | `3V3` | 3V3 | **3.3V Supply** | Regulated 3.3V power for CT1780 VCC & 4.7 kΩ 1-Wire pull-up resistor |
| 18 | `RST` | RST | Reset | Hardware reset pin |

### Power & Ground Connections

| Power Rail | Connected Pin / Module | Notes & Decoupling |
|---|---|---|
| **5V / VIN** | HW-125 MicroSD `VIN` | Main 5V rail; 100 µF bulk capacitor from 5 V to GND on the left perfboard, next to the reader's connector (jumper wires 10 cm or less) |
| **5V input** | Mean Well 5 V supply, 50 W | 18 AWG from the supply in the metal box to J4, then fuse F3 (2 A slow-blow, 5 × 20 mm, on the right perfboard) to the FireBeetle's `VCC` pin and the 5 V rail; `−V` to GND. No power switch: the kiln breaker switches it. Before using the FireBeetle's own USB-C, turn the breaker off and pull F3 so two supplies never meet |
| **3.3V** | CT1780 `VCC` & 1-Wire Pull-Up | Regulated 3.3V logic supply for CT1780 amplifiers and pull-up resistor |
| **GND** | Module Grounds | Common system ground return for MCU, CT1780 modules, HW-125 card reader, and the SSR driver's emitter and pull-down |
| **5V / VCC** | SSR `+` inputs | Both relay inputs' `+` terminals; their `−` terminals go to J1 `−`, which is Q1's collector. Never join J1 `−` to ground: both relays would stay on |
| **Board link** | J5, 5-pin 90° header pair | Joins the two perfboards. Top to bottom: heater, 1-Wire data, 3.3 V, GND, 5 V |

### SSR Drive Circuit

Both relay inputs are wired in parallel between the 5 V rail and the collector of one 2N2222 NPN transistor, switched from GPIO 25. Each relay sees about 4.7 V (5 V minus the transistor's 0.2-0.3 V saturation) instead of a bare 3.3 V GPIO, and each input has its own current limiter, so they share the transistor without a resistor each. GPIO high means relays on.

| Part | Value | Connection |
|---|---|---|
| Q1 | 2N2222 (PN2222A or P2N2222A) | Collector to both relays' `−` inputs, emitter to GND |
| R1 | 560 Ω | GPIO 25 to the base: (3.3 − 0.75) V ÷ 560 Ω ≈ 4.6 mA, a forced gain of about 11 at two relays' 50 mA maximum; well inside the ESP32 pin's drive |
| R2 | 10 kΩ | Base to GND: holds the transistor off while the GPIO floats during reset and boot (takes about 0.075 mA once the pin is high) |

- Both relays' `+` inputs go to the 5 V rail. The transistor carries at most 50 mA (two relays at the seller's 25 mA maximum) and dissipates about 15 mW.

- The 2222 leg order differs between makers: PN2222A is E-B-C from the flat face, ON Semi's P2N2222A is C-B-E. Check the datasheet for the part fitted.
- No flyback diode: the relay input is an LED behind a current limiter, not a coil.
- The 5 V rail is the board's VCC pin, fed from the Mean Well supply through F3 (or, for updates on the bench, from the FireBeetle's own USB-C). On the planned LiPo it falls to about 3.7 V, leaving about 3.4 V at the relay input: inside the 3-32 V range but with little margin. A separate 5 V or 12 V supply sharing GND would restore the margin without changing the circuit.

### Mains Switching and Protection

Both supply legs (L1, L2) run through one manual 2-pole UL 489 breaker, poles tied, before the relays. The breaker is the overcurrent protection and the off switch. By decision there is no contactor, no fuses in the kiln circuit, and no independent automatic cutoff: if a relay fails shorted, the firmware latches `UncommandedHeating` and stops requesting heat, but power stays on until someone switches the breaker off. The breaker must be rated for the kiln's current, matched to its supply wiring, and within reach of the kiln. The mains wiring diagram is `hardware/mains_wiring.html`. The kiln is an old Paragon with its original coils, rated 21.6 A at 220 V (about 23.6 A and 5.7 kW at 240 V). With the usual 125 % allowance that needs 29.5 A, and 10 AWG copper is normally limited to 30 A, so the breaker must be 30 A; the 40 A one bought is too large for the wire. The supply is a dedicated 50 A subpanel breaker feeding a 50 A RV socket through separate stranded 8 AWG copper wires in conduit (NEMA 14-50, to be confirmed; its neutral is unused and capped in the box), so that breaker does not protect 10 AWG: the cord from the outlet to the box's breaker must be sized for 50 A (6 AWG), with 10 AWG only after the breaker.

**5 V from the kiln's own supply.** A 50 W Mean Well 5 V supply in the metal box is fed at 240 V from both legs after the breaker, through a 2-pole DIN rail holder (10×38 mm) with a 2 A fuse in each leg. Those two must be high-breaking-capacity midget fuses, preferably time-delay (Littelfuse FLM-2 or Bussmann FNM-2, 10 kA); 5×20 mm glass fuses break only about 35 A and must not be used there. On the 5 V side the supply can push about 10 A or more into a short, so a 2 A slow-blow fuse (F3) on the controller board protects the board, and the unfused run to it is 18 AWG. The breaker switches the controller off too. The supply's input range and output voltage are still to be read off its label.

The purchased relay listing identifies the units as CGELE SSR-40DA DC-to-AC solid-state relays. The listing claims a 3-32 VDC control input, 24-480 VAC single-phase output at 50/60 Hz, 40 A maximum load current, 5 mA minimum input current, 25 mA maximum input current, up to 2 mA off-state leakage, and an on-state voltage drop of at most 1.5 V. It recommends thermal compound and a heat sink. These are seller claims and must be verified against the markings and datasheet for the received units.

## Current API

State-changing routes use HTTP POST, except deleting a profile (DELETE). The profile and profile-run routes are listed in the root README. Parameters are accepted as query parameters.

| Method | Endpoint | Parameters | Current behavior |
|---|---|---|---|
| GET | `/` | None | Serves the basic browser UI |
| GET | `/api/status` | None | Returns `wifiState`, `ip`, `wifiSignalDbm` (station RSSI while connected, else 0; Settings shows it as excellent ≥ −55, good ≥ −67, fair ≥ −75, otherwise weak), `clock` (`set`, `source` none/device/network, `utc`, `local`, `zone`), mode, target (live ramp setpoint while a profile runs), sensor readings, control state (`outputPercent`, `controlTemperatureFahrenheit`, `pid`), and safety state (`faults`, `faultNames`, `heatingPermitted`, `sensorsHealthy`, `maxTemperatureFahrenheit`), `debugMode`, and while debug mode is on `sdTiming` (`operations`, `maxMs`, `maxOperation`, `maxAtUptimeSec`, `over250ms`, `over1000ms`, `totalMs`): how long SD operations on the control loop have taken since start-up |
| POST | `/api/debug/mode` | `enabled=1\|0` | Turns this kiln's debug mode on or off (saved in NVS; also settable from the paired remote). Returns `{"debugMode":bool}` |
| GET | `/api/debug/log` | optional `source=sd`, `files=1`, or `file=log_NNNNNN.txt` | Debug mode only (403 otherwise). The live debug log; `source=sd` the last 8 KB of the current hour's SD file; `files=1` lists the hourly SD files; `file=` downloads one |
| POST | `/api/debug/sd-bench` | `mode=append\|stream`, `kb` (1-16384), `size` (bytes per write) | Debug mode only (403 otherwise). Writes test data to `/bench/bench.txt` and reports write times (histogram, slowest five), then deletes it. Refused unless the kiln is idle and cool; the loop does nothing else meanwhile |
| POST | `/api/mode` | `mode=manual` or `automatic` | Selects control mode; automatic mode clears manual enable flags |
| POST | `/api/target` | `value=<number>`, `unit=F\|C` | Sets the automatic target temperature |
| POST | `/api/coils` | `enabled=0|1`, `power=0..100` | Sets the manual heater request for the single heater output (both SSRs) |
| POST | `/api/stop` | None | Disables heater SSR and forces outputs off |
| POST | `/api/faults/clear` | None | Clears latched safety faults; 409 with a reason if the kiln is too hot or sensors are not valid |
| GET | `/api/firings` | None | Lists stored firing logs, newest first: `[{name,size,active}]`; 503 without an SD card |
| GET | `/api/firing` | `name=firing_NNNNN.csv` | Downloads one firing log as CSV; other names are rejected |
| GET | `/firmware` | None | Firmware page: create the admin password on first use, install an update, see the last update's outcome. Needs the admin password (HTTP Basic, any user name) once one is set |
| GET | `/api/firmware/status` | None | `{version, slot, onTrial, blocked, passwordSet, lastUpdate:{result, from, to, reason}}`; `result` is `none`, `on_trial`, `succeeded` or `rolled_back` |
| POST | `/api/admin/password` | `password` (8–64 characters) | Sets the admin password; open only while none is set, afterwards needs the current one. USB serial `reset-admin-password` clears it |
| POST | `/api/firmware` | multipart file | Installs controller firmware (admin password). Refused unless the kiln is idle, output 0 %, and below 150 F (skipped without a valid reading), and unless the image carries the controller identity marker. Restarts into it on success |
| GET | `/api/remote-firmware/status` | None | `{storage, staged:{version,size}\|null, remote:{paired, linkActive, known, version, updateProtocol, result, reason, from, to, trialElapsedSec, trialHealthySec}, transfer:{phase, progress, version, error, installedAgoSec}, blocked}`; `known` is false for remotes from before wireless updates; `phase` is `idle`, `sending`, `installed` or `failed` |
| POST | `/api/remote-firmware` | multipart file | Stores remote firmware on the SD card (`/firmware/remote.bin`), admin password. Refused unless the kiln is idle and cool (same gate as `/api/firmware`) and the image carries the remote identity (`KILNMANAGER-REMOTE-FIRMWARE-IMAGE:<version>;`) |
| POST | `/api/remote-firmware/send` | None | Sends the stored image to the paired remote over ESP-NOW (admin password). 409 with the reason if no image is stored, the kiln is not idle, or the remote is unpaired, disconnected, too old, or still on trial |
| POST | `/api/remote-firmware/cancel` | None | Stops a transfer in progress (admin password); the remote discards what it received |
| GET | `/api/wifi/status` | None | Returns Wi-Fi state, current IP, setup SSID, whether setup mode is active, and `signalDbm` (station RSSI while connected, else 0) |
| GET | `/api/wifi/scan` | None | Returns asynchronous scan state and discovered SSIDs |
| POST | `/api/wifi/scan` | None | Starts an asynchronous nearby-network scan while in setup mode |
| POST | `/api/wifi/connect` | Form fields `ssid`, `password` | Stores credentials and starts station-mode connection |
| POST | `/api/wifi/reset` | None | Clears stored Wi-Fi credentials and returns to setup AP mode |
| POST | `/api/wifi/offline` | None | Setup without Wi-Fi: keeps the kiln's own network (AP+station, so ESP-NOW works) and serves the full Web UI on it; saved in NVS (`wifi`/`offline`). Only from setup; connecting to Wi-Fi later clears it |
| GET | `/setup` | None | The setup page (Wi-Fi, no-Wi-Fi option, clock and time zone). `/` serves it only until Wi-Fi or offline is chosen |
| GET | `/clock.js` | None | Browser-side clock helpers shared by both pages: works out the POSIX TZ rule from the browser's IANA time zone |
| POST | `/api/clock` | `epochMs`, `force=1`, `zone` (IANA), `tz` (POSIX), `setZone=always\|ifUnset` | Sets the clock from a browser (never over internet time; only if unset unless `force=1`) and the time zone (only if none is set unless `setZone=always`). Returns `timeApplied`, `zoneApplied` and `clock` |
| POST | `/api/espnow/unpair` | None | Forgets the paired Kiln Remote (NVS). Manual power it set keeps running |

Apart from the firmware pages, the API has no authentication, CSRF protection, request validation response schema, rate limiting, or persistent kiln settings. Heating requests refused by safety return 409 (`/api/coils`, `/api/profile-run/start`); targets above the safety maximum return 400. Wi-Fi credentials are stored in NVS and are not returned by the API.

## Control Decisions Made

- Use PlatformIO with the FireBeetle board definition.
- Keep sensor transport, temperature conversion, kiln control, SSR output, and HTTP presentation separate.
- Use dependency injection through interfaces/references for reusable controller components.
- Use time-proportional control for ordinary AC SSRs rather than high-frequency PWM.
- Use the PlatformIO OneWire 2.3.8 dependency for CT1780 communication.
- Start all outputs off.
- Keep automatic heating off unless at least one valid temperature sample exists.
- Keep the blink test as a separate `blink` PlatformIO environment so it does not replace the kiln application.
- Treat CT1780 startup failure, disconnected sensors, CRC failures, invalid ranges, and duplicate configured addresses as invalid sensor state.
- Do not claim CT1780 deployment readiness until the protocol is tested with live hardware and the independent kiln safety systems are verified.
- Treat the purchased SSRs as ordinary AC SSRs controlled by time-proportional windows; do not assume their switching waveform or zero-cross behavior until verified.
- Use a temporary local setup access point to provision station-mode Wi-Fi credentials.
- After successful provisioning, connect to the selected local network and serve the control UI from the device's station-mode IP address.
- Keep kiln safety and control behavior independent from Wi-Fi availability; loss of Wi-Fi must not leave outputs energized without valid local safety state.

## Gaps To Resolve

### CT1780 Protocol

- [x] Record the exact product identity: DFRobot Gravity: CT1780, SKU SEN0656, K-type thermocouple amplifier.
- [x] Confirm one Type K thermocouple probe per amplifier module.
- [x] Document 1-Wire electrical wiring, 3.3V logic voltage, 4.7 kΩ pull-up resistor, bus topology, and GPIO 14 data bus assignment.
- [x] Document device discovery and address handling for N modules: ROM family `0x3B`, 8-byte ROM addresses, CRC validation, and DIP configuration addresses `0x00`-`0x0F`.
- [x] Implement CT1780 commands, conversion timing, data decoding, resolution, and CRC/error checks: `0x44` conversion, 750 ms wait, `0xBE` nine-byte scratchpad read, signed 0.25 C decoding, and ROM/scratchpad CRC validation.
- [x] Record vendor-stated cold-junction compensation and 0.25 C resolution; calibration and reference validation remain open.
- [x] Validate hardware reads on live CT1780 sensor and thermocouple probe (confirmed ~74 °F ambient readings on prototype board).
- [x] Replace the synchronous 750 ms read with a non-blocking conversion state machine before multi-sensor or responsive operation.
- [x] Expose CT1780 initialization, disconnect, CRC, range, and duplicate-address fault reasons through controller/API status (`ThermocoupleFaultReason`).

The product specification lists a 3.3-5.5 V supply and a -270 C to +1372 C measurement range. Firmware rejects readings outside that product range. The reader supports up to 16 discovered modules, while the current controller exposes four sample slots and the application is configured for one module.

### Hardware Configuration

- [x] Support one thermocouple for testing and two uniquely addressed thermocouples for production.
- [ ] Measure and record the top/bottom calibration offsets against a common reference.
- [x] Confirm final GPIO assignments: CT1780 data GPIO 14/D6, SD CS GPIO 13/D7, both SSRs GPIO 25/D2, SPI GPIO 18, 19 and 23. GPIO 26 is unused.
- [x] Establish single-output SSR control: each SSR switches its intended phase/load path, and both are driven from GPIO 25 through one transistor. The mains phases must not be bridged; independent relay control is not possible.
- [x] Record the seller-stated SSR control range: 3-32 VDC, 5 mA minimum and 25 mA maximum input current. Drive both inputs from 5 V through one 2N2222 low-side transistor rather than straight from 3.3 V GPIO (see SSR Drive Circuit); bench-verify about 4.7 V across each input when on.
- [x] Record the seller-stated SSR load type and range: single-phase AC, 24-480 VAC, 50/60 Hz, 40 A maximum. This does not establish a safe continuous kiln load rating.
- [x] Build the 2N2222 driver and dry-fire both relays from GPIO 25: their indicator lights followed manual power from the remote.
- [ ] Confirm that neither relay pulses while the board resets or boots.
- [ ] Identify whether each SSR is AC zero-cross or AC random-fire; the listing does not establish this.
- [ ] Verify the received relay markings, manufacturer datasheet, certifications, creepage/clearance, and suitability for the intended mains voltage.
- [ ] Select and install a heat sink with thermal compound. Do not rely on the advertised 40 A maximum without thermal calculations and load testing.
- [ ] Derate the relay for the actual resistive heater current, ambient temperature, enclosure airflow, duty cycle, and heat-sink temperature. The listing explicitly says 40 A is a maximum load current, not necessarily a rated continuous current.
- [ ] Verify the relay's off-state leakage current does not energize or partially heat the kiln load.
- [ ] Confirm coil power wiring, the 2-pole UL 489 breaker's rating against the kiln current and supply wiring, and grounding.

### Safety and Fault Handling

`SafetyMonitor` sits between the sensors and the SSR outputs. Every mode (manual, automatic, profile) passes through one output gate in `KilnController::applyOutputs()`: no output unless the monitor permits heating. It has no Arduino dependencies and has host unit tests in `test/test_safety_monitor` (`wsl sh test/run_native_tests.sh`; `pio test -e native` builds them on Windows but Smart App Control blocks the unsigned test executable).

| Condition | Response | Latched? | Clear condition |
|---|---|---|---|
| Any configured thermocouple missing, disconnected, CRC/scratchpad/range error | Output inhibited immediately; profile keeps its schedule | No, for the first 10 s | Inhibit lifts when all configured sensors read valid |
| Same condition for 10 s or more | `SensorFailure`; running profile stopped, manual power dropped | Yes | All configured sensors valid, then operator clear |
| Any valid reading at or above `kMaxKilnTemperatureFahrenheit` (default 2350 F) | `OverTemperature`; everything stopped | Yes | Every sensor below max minus 50 F, then operator clear |
| Output off for 10 min, then a rise of 40 F or more within 15 min | `UncommandedHeating` (possible welded SSR; software cannot cut power: switch the 2-pole breaker off) | Yes | Operator clear |
| Power at or above 90% for 60 min with less than 10 F rise, while more than 25 F below the regulated target | `HeatingIneffective` (failed climb: element, relay, or wiring failure, or a kiln that cannot reach the target) | Yes | Operator clear |
| Reset caused by task/interrupt watchdog, panic, brownout, or unknown reason | `AbnormalReset` at boot | Yes | Sensors valid, then operator clear |
| Loop task stalls for 8 s | Task watchdog resets the chip (GPIOs return to inputs, outputs off); `AbnormalReset` latches on the next boot | — | — |
| Wi-Fi or ESP-NOW remote lost | Profile, automatic and manual heating all continue on local sensing; link loss is status only | No | — |
| Target, hold, or profile segment above the safety maximum | Rejected (web 400/409, ESP-NOW `TargetTooHigh` / `StartFailed`) | No | — |

Startup: outputs always start off and nothing resumes automatically after any reset. Manual heating requires valid sensors, the same as automatic and profile modes. Faults are shown in `/api/status` (`faults`, `faultNames`, `heatingPermitted`, `sensorsHealthy`, `maxTemperatureFahrenheit`), in a Web UI banner with a confirmed Clear button, and in ESP-NOW telemetry (`faultFlags`, `KilnState::Fault`). `ClearFaults` over ESP-NOW and `POST /api/faults/clear` both call the same reset.

The thresholds live in `SafetyConfig` and are provisional; they must be confirmed against the real kiln's heating and cooling rates.

- [x] Define the maximum allowed temperature independently from the requested target (`kMaxKilnTemperatureFahrenheit`; confirm against the kiln rating).
- [x] Define behavior for sensor disconnect, invalid data, CRC failure, over-temperature, stuck output, brownout, watchdog reset, and Wi-Fi loss (table above).
- [x] Add a latched fault state requiring deliberate reset.
- [x] Decide whether manual coil control requires a valid sensor and all safety interlocks: yes, manual heating requires all configured sensors valid and no latched faults.
- [x] Add a hardware task watchdog on the loop task (8 s).
- [x] Define startup and restart behavior: outputs start off, nothing auto-resumes, abnormal resets latch a fault.
- [x] Run the unit tests: 16/16 pass under WSL g++ 15.2 (2026-12-13).
- [ ] Tune `SafetyConfig` thresholds against real heating and cooling data.
- [ ] Fit the 10 kΩ base pull-down on the SSR driver so the relay inputs cannot turn on during reset or boot.
- [x] Decide the hardware protection: a manual 2-pole UL 489 breaker, with no contactor, fuses, or independent automatic cutoff (2026-12-19). The firmware's faults are the only automatic over-temperature and stuck-relay protection, and they cannot remove power.
- [ ] Test output-off behavior with the SSR control wires disconnected from the kiln, including each fault path (unplugged thermocouple, simulated over-temperature, forced watchdog reset).

### Temperature Control

Automatic hold and profile runs use `PidController` (no Arduino dependencies). The PID output is the shared heater power for the 2000 ms time-proportional SSR window and is recomputed once per window.

- **Setpoint:** automatic mode holds the requested target. In profile mode the setpoint now moves from the segment's starting temperature toward its target at the programmed ramp rate, then holds (`HeatingProfileExecutor::setpointFahrenheit`). Previously the controller was handed the final segment target immediately, so every ramp ran at full power regardless of the programmed rate.
- **Defaults** (`PidConfig`): Kp 4 %/F, Ti 900 s, Td 60 s, derivative filter 60 s, output 0–100 %. Derivative acts on error so a ramping setpoint is not fought, is filtered for the 0.45 F sensor resolution, and is skipped when the setpoint jumps. The integral only grows when the output is not saturated in that direction (anti-windup).
- **Resets:** the PID restarts on mode change, profile start, pause, stop, fault, and whenever safety blocks output.
- **Sensor policy** (`ControlSensorPolicy`): regulate on the **hottest** valid thermocouple (default) or the average. Safety always checks every sensor.
- **Status:** `/api/status` adds `outputPercent`, `controlTemperatureFahrenheit`, and `pid` (`p`, `i`, `d` terms) for tuning. ESP-NOW telemetry reports the live setpoint, the applied duty, and per-segment elapsed time.
- **Simulation:** `test/test_kiln_control` runs profiles against a first-order kiln model with sensor lag, transport delay, and quantisation. With the defaults: 0.3 F overshoot on a step to 1000 F; 6.6 F overshoot and 2.4 F worst ramp lag on a bisque-style profile; stable with a kiln three times slower (10 F overshoot); hours of ~98 % power holding near the top without a false safety trip.

- [x] Choose PID for automatic and profile control.
- [x] Define sampling interval (one SSR window), output window, and tuning defaults.
- [x] Define one logical heater output: one GPIO (25) and one driver for both SSRs (2026-12-19; previously two pins carrying the same command).
- [x] Define the control-sensor policy (hottest by default; average optional).
- [x] Add control simulation tests before applying power to the kiln.
- [ ] Tune the PID on the real kiln from firing logs (the model is a stand-in).
- [x] Guaranteed holds: once a segment's setpoint reaches its target, the hold timer starts only when the regulated temperature is within 10 F of the target (cooling segments wait for the kiln to come down). If the kiln stops closing in (less than 1 F closer in 30 min) the hold starts anyway and the event is logged; a kiln stuck far short at full power trips `HeatingIneffective` instead. `/api/status` reports `profilePhase` (`ramping`, `waiting`, `holding`) and `profileHoldForced`.
- [x] Pausing freezes every profile timer; total elapsed time excludes paused time.

### Web and Networking

- [x] Implement a provisioning state machine with `setup AP`, `scanning`, `credential selection`, `connecting`, `connected`, and `recovery AP` states.
- [x] Start a temporary secured setup access point on first boot or when stored credentials fail to connect. The SSID and password are derived from the device chip ID and printed over serial during setup.
- [x] Serve a setup page from the setup AP that scans for nearby networks, displays SSIDs and signal strength, allows the user to select an SSID, prompts for its password, and submits credentials over the local setup connection.
- [ ] Define scan behavior completely: asynchronous scanning and completion polling are implemented; duplicate-SSID handling, hidden-network UX, scan timeout, and detailed error responses remain open.
- [x] Validate SSID and password lengths and reject malformed or unsupported input before attempting connection.
- [x] Store the selected SSID and password in ESP32 NVS through `Preferences`. The password is not returned by status APIs or rendered in HTML.
- [x] Connect in station mode and serve the control UI from the station IP address after association and DHCP complete.
- [x] Validate first-boot provisioning on the FireBeetle over the secured setup AP, including network scan, SSID selection, credential submission, NVS persistence, and station-mode association.
- [x] Validate station-mode operation on the bare board; the device successfully received DHCP address `192.168.1.106` during testing.
- [ ] Display full station connection state, IP address, gateway, and RSSI in the control UI; state and IP are currently exposed through API status.
- [x] Define connection timeout, retry backoff, credential-clear behavior, and fallback to the setup AP when connection fails.
- [x] Disable the setup AP after station connection; recovery starts the setup AP again after connection timeout, serves the full UI, and retries the saved Wi-Fi every 2 minutes.
- [x] Offline setup: run on the kiln's own network with the full UI; clock from the browser, time zone inferred from it.
- [x] Add mDNS discovery at `http://kilnmanager.local/`. Treat mDNS as convenience, not authentication.
- [x] Restrict the intended deployment to the local network; firmware does not enable WAN exposure, port forwarding, or cloud relay.
- [ ] Set a password or other authentication for the control UI and require authentication for every state-changing route.
- [ ] Add CSRF protection or an equivalent same-origin protection for browser-based state changes.
- [x] Add Wi-Fi state and IP address to `/api/status`; fault, interlock, coil-state, gateway, RSSI, and uptime remain open. *RSSI added 2026-12-19 (`wifiSignalDbm`, Settings row, and the log line on connect); failed joins and dropped connections are now logged with a reason.*
- [ ] Validate all query parameters and return consistent HTTP error responses.
- [ ] Add UI confirmation for heating actions and a visible latched fault state.
- [ ] Define behavior when Wi-Fi is lost: continue or stop control according to the local safety policy, never use Wi-Fi presence as the only safety interlock, and keep the physical stop path effective.
- [x] Store Wi-Fi credentials separately in NVS and provide a credential-clear endpoint; kiln settings persistence remains open.
- [ ] Add remaining hardware and integration tests for wrong password, unavailable SSID, DHCP timeout, reconnect, credential reset, Wi-Fi loss, and station-to-recovery-AP fallback.

The current iteration deliberately leaves the control UI unauthenticated at the user's request. This is acceptable only for a trusted local network during development and is a deployment blocker for an exposed or shared network.

### Storage and Persistence

Heating profiles are stored on the microSD card as individual JSON files in `/profiles/<id>.json`.

1. [x] Flash layout: `min_spiffs.csv` (set in `platformio.ini`), with two 1.9 MB app slots for wireless updates and 20 KB of NVS for settings, Wi-Fi credentials and the remote pairing.
2. [x] Add a microSD card reader (HW-125 breakout module in SPI mode, wired to `13/D7` CS, `18/SCK`, `19/MISO`, `23/MOSI`; powered from 5V VIN with a 100 µF bulk capacitor across VIN and GND) as the primary heating-profile store, using the Arduino core's bundled `SD`/`SPI` libraries. Store each profile as its own file (e.g. `/profiles/<id>.json`) using the existing `kilnmanager-profile` v1 JSON schema already implemented for profile import/export in `KilnWebServer`.
3. [x] `SdCardHeatingProfileRepository` implements `IHeatingProfileRepository` and is the store `main.cpp` uses.
4. [x] Define and implement a storage-unavailable state: detect missing or unmounted SD card via `begin()` / `checkMounted()` and surface card status & capacity through `/api/status` and the Web UI Settings drawer.
5. [x] Make profile writes crash-safe against power loss during multi-hour firings: write to a temporary file (`.tmp`) and rename into place atomically, and reject malformed JSON files on load.
6. [x] NVS is back to its default size now that profiles live on the card.
7. [x] Per-firing logs: one CSV per firing in `/firings/firing_NNNNN.csv` (separate from `/logs`, so debug-log retention never deletes them). A log opens when the kiln starts heating or regulating in any mode and stays open through cool-down until the kiln is idle and below 150 F (or idle 24 h). Rows every 10 s plus an immediate row on each mode, profile-state, segment, phase, fault, or fault-clear change. Columns: `elapsed_s,utc,mode,profile_state,segment,phase,setpoint_f,control_f,sensor1_f,sensor2_f,output_pct,pid_p,pid_i,pid_d,faults,event`; `utc` is filled once NTP has set the clock in station mode. Header comments record the start time, mode, profile, and safety maximum. Each row is appended and the file closed, so a power cut loses at most one row. The newest 50 logs are kept.
8. [x] Persist `DebugLog` output to rotating files on the SD card under `/logs` with configurable history retention (default 48 hours, timestamped entries, and automatic pruning of old log files).

### Power-Loss Resilience

The FireBeetle 2 ESP32-E has an onboard Li-ion charging circuit and PH2.0 battery connector with automatic power-path switching between USB and battery. A battery only keeps the controller logic running through a mains outage; it cannot and must not be used to continue energizing the coils, which lose power the instant mains does. The goal of this work is preserving in-progress firing state across an outage and defining a safe, explicit resume policy, not extending heating through a power loss.

Planned work, in implementation order:

1. [ ] Design a small "active run checkpoint" record (profile id, segment index, elapsed seconds, target temperature) and persist it periodically (e.g. every few seconds) to NVS or the SD card once profile storage lands. This is independent of any battery and also protects against an ordinary brownout or watchdog reset.
2. [ ] Define startup behavior when a checkpoint exists: the controller must come up in a safe/off state and never silently re-energize coils; require explicit operator acknowledgment before resuming or discarding the in-progress run.
3. [ ] Determine whether the FireBeetle exposes a VBUS/USB-present signal on the schematic; if not, add a resistor divider from the 5V rail into a spare ADC pin so firmware can detect the transition to battery power rather than assuming it.
4. [ ] Add the PH2.0 Li-ion battery and size its capacity for the desired ride-through time, then verify actual runtime under real WiFi/controller load.
5. [ ] Expose power-source state (USB/battery, and battery level if measurable) through `/api/status` so an outage is visible to the operator, not just inferred after the fact.
6. [ ] Add integration tests for brownout during a save, brownout during an active firing, and restart-with-checkpoint-present, confirming outputs stay off until acknowledged.

### Deployment and Verification

- [x] Test the networking flow on a bare FireBeetle board with only the CT1780 data cable connected; no SSR, heater, or mains wiring was connected.
- [x] Verify microSD card reader hardware mounting, FAT32 partition detection, and atomic read/write self-test on prototype board.
- [ ] Build a wiring harness and test with mains power disconnected.
- [ ] Verify sensor readings against a known reference.
- [ ] Verify each SSR output with a low-voltage indicator before connecting coils.
- [ ] Verify GPIO base current, about 4.7 V across each relay input when on, SSR turn-on/turn-off behavior, off-state leakage, heat-sink temperature, and load current with mains power isolated from the kiln.
- [ ] Test unplugged sensor, over-temperature, restart, and emergency-stop scenarios, and switching the breaker off mid-firing.
- [ ] Define an operator acceptance checklist.
- [ ] Upload the kiln firmware only after the CT1780 reader and safety interlocks are validated.

## Deployment Gate

The kiln controller is not deployment-ready until the output is proven to turn off on each sensor failure on real hardware, the 2-pole breaker is fitted and checked, SSR behavior is confirmed, and a controlled no-load test passes. Until then, use the firmware only with the kiln's mains disconnected.

## Decision Log

| Date | Decision | Reason |
|---|---|---|
| 2026-09-09 | Use PlatformIO and board ID `dfrobot_firebeetle2_esp32e` | Board compiles and uploads successfully |
| 2026-09-09 | Use 2000 ms time-proportional SSR windows | Appropriate starting approach for ordinary AC zero-cross SSRs; hardware type must be confirmed |
| 2026-09-09 | Keep CT1780 integration behind `IThermocoupleReader` | Allows protocol implementation without coupling hardware transport to control logic |
| 2026-09-09 | Add a separate blink environment | Proves upload independently without replacing kiln application sources |
| 2026-09-09 | Use secured device-specific setup AP and station-mode Wi-Fi provisioning | Allows local setup while avoiding an unsecured fixed AP; credentials persist in ESP32 NVS |
| 2026-09-09 | Keep control UI unauthenticated during development | Selected for the bare-board local-network test; authentication remains a deployment blocker |
| 2026-09-09 | Validate Wi-Fi provisioning on bare board only | Avoids SSR, heater, and mains risk while networking behavior is tested |
| 2026-09-11 | Plan a microSD card as the primary heating-profile store, replacing NVS blobs with one JSON file per profile | Removes the profile-count and segment-count caps and enables per-firing history logging that NVS cannot support |
| 2026-09-11 | Plan a checkpointed active-run record plus an optional PH2.0 Li-ion battery for ride-through, with mandatory operator acknowledgment before resuming after any outage | Preserves in-progress firing state across a power loss without ever allowing coils to re-energize unattended; the battery cannot and must not extend heating through an outage |
| 2026-09-13 | Specify HW-125 microSD card reader module with 100 µF VIN decoupling capacitor | Uses SPI interface (VSPI: SCK 18, MISO 19, MOSI 23, CS 13) for profile storage and logging, with bulk capacitance buffering flash write current spikes |
| 2026-09-13 | Validate soldered prototype microSD card reader hardware on COM8 | Flashed firmware, verified FAT32 card mount (~30 GB), passed read/write self-test, and seeded default Bisque profile |
| 2026-09-13 | Migrate DebugLog persistence to SD card with configurable history retention | Appends log entries to `/logs/log_XXXXX.txt` with formatted timestamps, serving real-time RAM streaming to `/api/debug/log` while automatically pruning files older than configurable retention period (default 48h) |
| 2026-09-13 | Add SD Card status detection and persistent Debug Menu toggle to Web UI Settings | Settings drawer menu displays live SD card insertion status and capacity, and adds a persistent Debug Console switch saved to browser localStorage (`kilnmanager.debug`) |
| 2026-09-13 | Update default target temperature logic when creating/inserting profile segments | Initial step defaults to 0 (converted to display unit), while subsequent steps pre-populate target temperature from the previous step's target |
| 2026-09-13 | Streamline Profile Editor UI | Replaced clunky add/remove/expand/collapse controls with a header "X" delete button, made segment cards always expanded, and simplified profile actions to "Ramp Up" and "Ramp Down" (since every segment includes a hold/soak time input) |
| 2026-09-13 | Restructure Web UI Architecture into Tabbed Layout | Replaced mode dropdown with a 3-tab layout ("Operations", "Profile Manager", "Manual Mode"). Extracted profile editor to Profile Manager tab; placed coil controls and default IC serial debug console into Manual Mode tab; added card grid with category filtering and step-details modal component to Operations tab |
| 2026-09-13 | Update Modal Action & Rebuild Bisque Cone 04 Default Profile | Renamed modal action button to "Run Profile" and rebuilt Bisque Cone 04 into 3 Ramp steps with integrated soak/hold times (220°F with 3h hold, 1000°F quartz inversion, and 1945°F with 10m top hold) |
| 2026-09-13 | Fix Total Duration Calculation & API Serializer | Added total hold/soak minutes into segment `durationSeconds()` and fixed JSON string quote formatting in `/api/profile` endpoint response |
| 2026-09-13 | Implement Non-Blocking CT1780 Conversion State Machine & Fault Reasons | Converted CT1780 reader to asynchronous state machine (`broadcast convert -> 750ms timer -> scratchpad process`), eliminating loop delays, and added `ThermocoupleFaultReason` enum to report exact failure reasons via `/api/status` and Web UI |
| 2026-12-13 | Harden the ESP-NOW controller service | Received packets are queued from the Wi-Fi task and handled on the loop task; the first remote to pair becomes the persisted master; only the master may send control commands (Stop/E-stop accepted from any sender); unknown profile IDs are rejected instead of starting another profile; losing the remote's link never changes the output |
| 2026-12-13 | Add `SafetyMonitor`, latched faults, and a loop watchdog | One output gate for all modes; transient sensor errors inhibit without aborting a firing, persistent ones latch; over-temperature, uncommanded-heating, ineffective-heating, and abnormal-reset faults latch until an operator clear; manual heating now requires valid sensors; 8 s task watchdog |
| 2026-12-13 | Replace bang-bang control with PID and ramp-rate setpoints | Profile ramps previously ran at full power because the controller received the final segment target; the executor now produces a moving setpoint, a filtered anti-windup PID drives the shared SSR duty once per window, the hottest thermocouple is the default control input, and the ineffective-heating safety check ignores high power while holding within 25 F of the target |
| 2026-12-13 | Guarantee profile holds with a 10 F band | A hold timer starts only once the kiln is within 10 F of the segment target (stall guard after 30 min without progress); the failed-climb safety window was relaxed from 30 to 60 min (under 10 F/h) so a weak-but-working kiln approaching its ceiling is not faulted |
| 2026-12-19 | Add over-the-air controller updates (step 1) | So friends can update without PlatformIO. Partitions moved to `min_spiffs.csv` (two 1.9 MB app slots; NVS unchanged). Uploads need an admin password (salted, iterated SHA-256 in NVS), an idle cool kiln, and the controller identity marker. A new image runs on trial: kept after 60 s on Wi-Fi, rolled back after a crash/reset or 5 min without Wi-Fi, and the outcome (including why it rolled back) is recorded and shown on the firmware page. Remote updates via the controller, GitHub release checks, and a browser installer are later steps |
| 2026-12-19 | Update the paired remote over ESP-NOW (step 2) | The uploaded image is checked for the remote identity and kept on the SD card, then sent stop-and-wait in 200-byte chunks (`RemoteFw*` messages 0x40-0x45; logic in `FirmwareTransfer.h`, host-tested over a lossy, duplicating, delaying link). Only the paired kiln may send; the remote writes in order with `OTA_WITH_SEQUENTIAL_WRITES` from its loop task, shows a progress screen, and runs the new image on trial (kept after 30 s hearing the kiln, rolled back after a crash/reset or 3 min without it). The remote's heartbeat now carries its version and update record (`EspNowRemoteStatusPayload`; older remotes send none and are reported as needing one USB update). Sending stops if the kiln leaves idle. Identities now carry the version (`...-FIRMWARE-IMAGE:<version>;`); controller 0.6.0 refuses images without a version |
| 2026-12-19 | Buffer the debug log's SD copy | Every print opened, appended and closed the hourly file (~16 ms each on the control loop, ~2.4 s a minute). Output is now written once a second or at 1 KB and flushed before deliberate restarts; up to about a second of SD output can be lost at a crash or power loss. Measured SD writes never approached the 8 s watchdog (slowest 107 ms in a 512 KB append test); SD operation times are reported in `/api/status` `sdTiming` |
| 2026-12-19 | Debug mode is a runtime setting per device | Debugging one kiln should not need reflashing it or debugging the others. `DebugMode` is saved in NVS (`debug`/`on`), off by default, and set from the Web UI (`POST /api/debug/mode`) or the paired remote (`RemoteCommand::SetDebugMode`, 0x07; telemetry reports it in `debugMode`). While off, nothing debug-only runs: no live log buffer (its 4 KB is freed), no SD timing, no 2 s temperature line (sensors are logged only when they start or stop failing), and the debug routes answer 403. The code stays in the firmware, about 10 KB of flash. Replaces a separate debug build, tried earlier the same day
| 2026-12-18 | Add per-firing CSV logs | Needed to tune the PID and safety thresholds on the real kiln; one file per heating session in `/firings`, 10 s rows plus event rows, kept separate from the 48 h debug-log rotation |
| 2026-12-19 | Drive the SSRs through a 2N2222 transistor; switch mains with a manual 2-pole UL 489 breaker | A 3.3 V GPIO sits close to the relays' 3 V minimum; a low-side NPN driver from 5 V gives about 4.7 V so the relays turn fully on, with a base resistor and a 10 kΩ base pull-down that keeps them off during boot. The breaker replaces the planned contactor, fuses and independent cutoffs: it protects against overcurrent and is the off switch, but nothing removes power automatically if a relay fails shorted |
| 2026-12-19 | Drive both SSRs from one GPIO and one transistor | Removes any way to switch the relays independently, including a firmware bug or a fault on a second pin. Both relay inputs sit in parallel on Q1 (base resistor 560 Ω for up to 50 mA); `KilnController` takes one `TimeProportionalSsr` on GPIO 25, `setManualCoil(coil, ...)` became `setManualPower(...)`, and `/api/coils` dropped its `coil` field. GPIO 26 is unused |
| 2026-12-19 | Keep the radio on when the recovery network starts; report Wi-Fi signal | `WiFi.disconnect(true, …)` with only the station running turned Wi-Fi off, which deinitialises it and ESP-NOW with it, so the remote could not talk to the kiln on the recovery network (`esp now not init`). It now disconnects with the radio left on. Wi-Fi failures on the bench traced to the FireBeetle's antenna sitting over the daughter board's copper; `wifiSignalDbm` in `/api/status`, a Settings row, and logged join failures, drops, and signal on connect make placement problems visible. Keep the antenna end clear of copper and wiring, and of the metal enclosure |
| 2026-12-19 | Clock and time zone without Wi-Fi | The ESP32 has no battery-backed clock, and a kiln may have no Wi-Fi. `KilnClock`: internet time (SNTP, started on station connect) is the source of truth; otherwise the Web UI sends the loading device's time automatically while the clock is unset (no button), with a banner as fallback. A browser-set time survives restarts but not power cuts. The time zone is a POSIX TZ rule worked out in the browser from its IANA zone (offsets and this year's changes; checked against glibc for all 418 browser zones, wrong only where rules are irregular: Casablanca, El Aaiún, small edges in Gaza and Hebron), saved in NVS (`clock`), applied to SNTP and local timestamps. Firing logs stay in UTC and record `clock=` and `timezone=` in their header. Setup gains a no-Wi-Fi option (own network with the full UI, AP+station so ESP-NOW works); the recovery network also serves the full UI and retries the saved Wi-Fi every 2 minutes without dropping its own network |
| 2026-12-27 | Power the controller from the Mean Well supply in the metal box | One breaker switches the kiln and the controller. The 5 V cable enters the controller box through a zip-tied hole, and fuse F3 protects the low-voltage side |
| 2026-12-27 | Split the controller circuit over two 50 × 70 mm perfboards joined by J5 | One board was too tight for the fuse holder, terminals and wiring. The left board carries the FireBeetle and microSD connector, the right one power, the relay driver and the thermocouple connectors |
