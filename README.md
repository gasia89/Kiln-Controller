# KilnManager

PlatformIO Arduino application for the DFRobot FireBeetle 2 ESP32-E.

## Status

This is a compileable control foundation. Outputs start off. The CT1780 reader is isolated behind `IThermocoupleReader` and implements the vendor-documented 1-Wire protocol; live sensor and kiln safety validation are still required.

## Hardware defaults

- Thermocouple data bus: GPIO 14 (silkscreen `14/D6`)
- MicroSD Chip Select (CS): GPIO 13 (silkscreen `13/D7`)
- MicroSD SPI: SCK `18/SCK`, MISO `19/MISO`, MOSI `23/MOSI`
- Thermocouple count: 1 for testing; set `kThermocoupleCount` to 2 for production
- Thermocouple calibration: set `kThermocoupleOffsetsFahrenheit[DIP address]` in `src/main.cpp`
- Coil 1 SSR: GPIO 25 (silkscreen `25/D2`)
- Coil 2 SSR: GPIO 26 (silkscreen `26/D3`)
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

On first boot, connect to the secured setup access point, open its IP address, scan for nearby networks, select an SSID, and enter its Wi-Fi password. The device stores the credentials in ESP32 NVS and then reconnects in station mode. A failed station connection falls back to the setup access point.

The firmware and web API use Fahrenheit as the single temperature unit. The UI converts values to Celsius locally when selected. The web API is intentionally small:

- `GET /api/status`
- `POST /api/mode?mode=manual|automatic`
- `POST /api/target?value=1562&unit=F` (`unit` accepts `F` or `C`)
- `POST /api/coils?coil=1|2&enabled=0|1&power=0..100`
- `POST /api/stop`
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

The control UI is currently unauthenticated by design for this development iteration. Use only on a trusted local network. The UI and API are not a substitute for an independent over-temperature cutoff, contactor, fusing, or emergency stop.
