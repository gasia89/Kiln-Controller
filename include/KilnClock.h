#pragma once

#include <Arduino.h>

// The controller's wall clock. The ESP32 has no battery-backed clock, so the time comes from:
//   - internet time (SNTP) once station Wi-Fi connects: the source of truth; device times are then ignored;
//   - otherwise the phone or laptop that loads the Web UI, which sends its own time automatically while
//     the kiln's clock is unset (POST /api/clock). Kept across restarts, lost when the power goes off.
// The time zone is a POSIX TZ rule (for example "CST6CDT,M3.2.0,M11.1.0") with its IANA name for
// display, saved in NVS ("clock"). The browser works it out from its own time zone; Settings changes
// it. Logs keep UTC (firing logs) or local time (debug log timestamps).
namespace KilnClock {

enum class Source : uint8_t { None, Device, Network };

void begin();                // loads the time zone; call once at start-up
void startNetworkTime();     // call when station Wi-Fi connects
bool isSet();
Source source();
const char* sourceName();    // "none", "device", "network"
String zoneName();           // IANA name, empty if never set
String posixZone();          // "UTC0" if never set

// Sets the clock from a browser's time (milliseconds since 1970, UTC). Ignored, returning false,
// when internet time is in use or the value is implausible.
bool setFromDevice(uint64_t epochMs);
// Saves the time zone. Returns false if the rule is not a plausible POSIX TZ string.
bool setZone(const String& ianaName, const String& posixRule);

String statusJson();         // {"set","source","utc","local","zone"}

}
