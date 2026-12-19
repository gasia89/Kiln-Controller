#pragma once

#include <stdint.h>

// Loop watchdog: the Arduino loop must reset it at least this often, or the controller restarts
// (and latches the abnormal-reset safety fault).
constexpr uint32_t kLoopWatchdogTimeoutSeconds = 8;

// A firmware upload (controller or remote image) is read inside one loop() pass by the web server,
// which waits for each piece of the body with no time limit. A single SD card write can also block
// for seconds when the card allocates space. On 2026-12-19 that tripped the 8 s watchdog part way
// through a remote image upload. Uploads are only accepted with the kiln idle, cool, and output 0 %,
// so while one runs the guard:
//  - lengthens the loop watchdog to kUploadWatchdogTimeoutSeconds, and
//  - closes the upload's connection if no data arrives for kUploadStallTimeoutMs, so the web server
//    gives up on a dead browser instead of waiting until the watchdog fires.
// end() restores the normal watchdog. All calls are from the loop task, except the stall check,
// which runs on an esp_timer and only shuts the socket down.
constexpr uint32_t kUploadWatchdogTimeoutSeconds = 60;
constexpr uint32_t kUploadStallTimeoutMs = 20000;

namespace UploadGuard {
void begin(int socketFd);
void noteData();
void end();
bool stalled(); // the last guarded upload was cut off for receiving nothing
}
