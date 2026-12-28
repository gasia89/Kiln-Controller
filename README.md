# KilnManager

PlatformIO Arduino application for the DFRobot FireBeetle 2 ESP32-E.

## Status

The firmware runs on the bench: live thermocouple readings, the SD card, the remote and a dry run of the relays all work. It has not been tested on the kiln, so keep mains disconnected until the checks in [Remaining-Work](docs/Remaining-Work.md) are done.

## Documentation

- [Controller board wiring](hardware/enclosures/controller_wiring.html) and [mains wiring](hardware/mains_wiring.html) (open in a browser)
- [Enclosures](hardware/enclosures/README.md): models, print files, screws and assembly
- [CT1780 setup](Setup-CT1780.md): thermocouple amplifier wiring and bring-up
- [Controller spec](docs/Kiln-Controller-Spec-V1.md) and [remote spec](docs/Kiln-Remote-Spec-V1.md)
- [Remaining work](docs/Remaining-Work.md)

## Hardware defaults

- Thermocouple data bus: GPIO 14 (silkscreen `14/D6`)
- MicroSD Chip Select (CS): GPIO 13 (silkscreen `13/D7`)
- MicroSD SPI: SCK `18/SCK`, MISO `19/MISO`, MOSI `23/MOSI`
- Thermocouple count: 1 for testing (`kThermocoupleCount`); the box holds three amplifiers, but the firing log and remote carry only two sensors so far
- Thermocouple calibration: set `kThermocoupleOffsetsFahrenheit[DIP address]` in `src/main.cpp`
- Temperature control: PID (`makePidConfig()` in `src/main.cpp`, defaults in `include/PidController.h`); regulates on the hottest thermocouple (`kControlSensorPolicy`). Profile ramps follow the programmed rate.
- Safety maximum: set `kMaxKilnTemperatureFahrenheit` in `src/main.cpp` to the kiln's rating (default 2350 F). Reaching it latches an over-temperature fault; targets and profile segments above it are rejected. There is no independent hardware cutoff: the fault stops the firmware asking for heat, and the manual breaker is the only way to remove power.
- Heater SSR control: GPIO 25 (silkscreen `25/D2`) drives one 2N2222 transistor that switches both SSR inputs, so the relays can't be switched independently. GPIO 26 is unused.
- Keep the two mains phases electrically separate and wire each SSR for its intended phase/load path.
- Initial setup network: `KilnManager-<device-id>`; credentials are printed to the serial monitor
- Setup address: the setup AP IP shown in the serial monitor
- Normal address: the station DHCP IP or `http://kilnmanager.local/`

Change these values in `src/main.cpp` after confirming the wiring. Do not connect mains kiln wiring while developing or testing firmware.

With two sensors, use unique CT1780 DIP addresses. The controller applies each configured offset before control decisions and uses the hottest valid calibrated reading. This provides conservative over-temperature protection when the top and bottom of the kiln differ, while allowing automatic control to continue if one sensor becomes invalid. If both sensors are invalid, outputs remain off.

## Build and upload

```powershell
pio run
pio run -t upload --upload-port COM8
pio device monitor -p COM8 -b 115200
```

Debug mode is a per-device setting, off by default and kept across restarts. Turn it on for one kiln from its Web UI (Settings, "Debug mode (this kiln)") or from the paired remote's SETTINGS screen, which also has a switch for the remote itself. On a kiln it adds the Web UI debug panel and `/api/debug/log` (live log, SD log files), SD operation timing in `/api/status`, the SD bench test (`POST /api/debug/sd-bench`), and a temperature line in the log every 2 s; while it is off those routes answer 403 and none of it runs. On the remote it adds the 5 s status line, touches and button presses to the serial log.

The paired remote's firmware is in `remote/`, a separate PlatformIO project that shares the protocol and update headers in `include/`. Build it from that folder:

```powershell
cd remote
pio run -t upload --upload-port COM8
```

Both boards appear as the same COM port; check the boot message (`KilnManager starting up...` or `Kiln Remote Hub`) before uploading.

On first boot, connect to the secured setup access point, open its IP address, scan for nearby networks, select an SSID, and enter its Wi-Fi password. The device stores the credentials in ESP32 NVS and then reconnects in station mode. A failed station connection falls back to the setup access point, which then serves the full Web UI and retries the saved Wi-Fi every 2 minutes.

To run without Wi-Fi, choose **Use without Wi-Fi** on the setup page instead. The kiln keeps its own network (`KilnManager-<device-id>`) and serves the full Web UI on it; the remote works either way. Wi-Fi can be added later from Settings → Wi-Fi.

The kiln has no battery-backed clock. With Wi-Fi it uses internet time. Without it, the phone or laptop that opens the Web UI sets the clock automatically (and the time zone, if none is set yet), so after a power cut just open the page. The setup page pre-fills the date, time and time zone from the device; Settings shows the clock and changes the time zone.

The firmware and web API use Fahrenheit as the single temperature unit. The UI converts values to Celsius locally when selected. The web API is intentionally small:

- `GET /api/status`
- `POST /api/mode?mode=manual|automatic`
- `POST /api/target?value=1562&unit=F` (`unit` accepts `F` or `C`)
- `POST /api/coils?enabled=0|1&power=0..100` (the single heater output: both SSRs)
- `POST /api/stop`
- `POST /api/faults/clear` (operator reset of latched safety faults; returns 409 with a reason if the kiln is still too hot or a thermocouple is not reading)
- `GET /api/firings` and `GET /api/firing?name=firing_NNNNN.csv` (per-firing CSV logs stored in `/firings` on the SD card; also under Settings → Firing logs)
- `GET /firmware` (firmware update page, also linked from Settings → Firmware), `GET /api/firmware/status`, `POST /api/admin/password`, `POST /api/firmware`, `GET /api/remote-firmware/status`, `POST /api/remote-firmware`, `POST /api/remote-firmware/send`, `POST /api/remote-firmware/cancel` (see "Firmware updates" below)
- `GET /api/profiles`
- `GET /api/profile?id=<id>`
- `POST /api/profiles` with profile form fields and segment fields
- `DELETE /api/profiles?id=<id>`
- `POST /api/profiles/import` with a versioned JSON profile document using `value`, `rate`, and `unit` fields (`unit` accepts `F` or `C`)
- `GET /api/profile/export?id=<id>`
- `POST /api/profile-run/start?id=<id>`
- `POST /api/profile-run/pause`
- `POST /api/profile-run/resume`
- `GET /api/wifi/status`
- `GET|POST /api/wifi/scan`
- `POST /api/wifi/connect` with form fields `ssid` and `password`
- `POST /api/wifi/reset`
- `POST /api/espnow/unpair` (forgets the paired Kiln Remote so a different remote can pair; `/api/status` reports `espNowPaired`, `espNowRemote`, and `espNowLinkActive`)

The control UI is currently unauthenticated by design for this development iteration. Use only on a trusted local network. Mains power goes through a manual 2-pole UL 489 breaker, with no contactor or automatic hardware cutoff. If a relay fails shorted, the firmware raises a fault and stops asking for heat, but only switching the breaker off removes power, so keep it within reach while a firing runs.

## Tests

Host unit tests live in `test/`: safety monitor, PID and profile executor, firing-log sessions, and a closed-loop kiln simulation. Smart App Control on the development PC blocks the unsigned executable that `pio test -e native` builds, so run them under WSL (needs `g++` in WSL and one prior `pio` build to download Unity):

```powershell
wsl sh test/run_native_tests.sh
```

## Firmware updates

The controller can install new firmware from its web page (`/firmware`, or Settings → Firmware):

1. The first visit asks for an admin password (8–64 characters). After that the browser asks for it; any user name works. If it is lost, connect over USB serial (115200 baud) and send `reset-admin-password`.
2. Choose a controller `firmware.bin` (from `.pio/build/firebeetle2/` or a release) and press Install. The kiln must be idle, with no output, and below 150 F.
3. The controller restarts into the new firmware and keeps it once it has been on Wi-Fi for a minute. If it crashes, is reset, or cannot reach Wi-Fi within 5 minutes, it goes back to the previous firmware, and the page says what happened.

Bump `KILN_FIRMWARE_VERSION` in `include/FirmwareVersion.h` for each release. Test images can override it: `PLATFORMIO_BUILD_FLAGS='-DKILN_FIRMWARE_VERSION=\"0.5.1-test\"' pio run -e firebeetle2`.

### Updating the remote

The same page updates the paired remote (needs the SD card and the admin password). Choose a remote `firmware.bin` (from `remote/.pio/build/firebeetle2_remote/`) and press "Install on remote": the controller stores it on the SD card as `/firmware/remote.bin` and sends it to the remote over ESP-NOW (the remote shows a progress screen). The remote restarts into it and keeps it once it has been talking to the kiln for 30 s; if it crashes, is reset, or cannot reach the kiln within 3 minutes, it returns to its previous firmware and the page says why. With no file chosen, the button resends the stored version. The kiln must be idle and cool, as for controller updates.

Bump `REMOTE_FIRMWARE_VERSION` in `remote/src/RemoteVersion.h` for each remote release. Remotes flashed before 2026-12-19 cannot be updated wirelessly; they need one USB upload (which also moves them to `min_spiffs.csv`; the pairing is kept).

Boards flashed before 2026-12-19 need one USB upload to get the new partition table (`min_spiffs.csv`); Wi-Fi settings and the remote pairing are kept.
