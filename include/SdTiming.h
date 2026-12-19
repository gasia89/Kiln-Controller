#pragma once

#include <Arduino.h>
#include "DebugMode.h"

// How long SD card operations on the loop task take. Everything that writes to the card (debug log,
// firing log, profiles) runs on the control loop, which has an 8 s watchdog. A firmware upload once
// tripped it, so these numbers show whether ordinary SD writes can also stall the loop for long.
// Recorded only while debug mode is on (DebugMode); reported in /api/status as sdTiming then.
namespace SdTiming {

constexpr uint32_t kSlowMs = 250;
constexpr uint32_t kVerySlowMs = 1000;

// Records one operation; `what` must be a string literal (it is kept, not copied).
void record(const char* what, uint32_t durationMs);

struct Summary {
    uint32_t operations;
    uint32_t maxMs;
    const char* maxWhat;
    uint32_t maxAtUptimeSec;
    uint32_t slow;     // >= kSlowMs
    uint32_t verySlow; // >= kVerySlowMs
    uint32_t totalMs;  // time the loop has spent on SD operations
};
Summary summary();
String summaryJson();
void reset(); // clears the totals (when debug mode is turned on)

// Times a scope while debug mode is on: SdTiming::Scope timer("debug log write");
class Scope {
public:
    explicit Scope(const char* what) : what_(what), active_(DebugMode::enabled()), startMs_(active_ ? millis() : 0) {}
    ~Scope() {
        if (active_) record(what_, millis() - startMs_);
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    const char* what_;
    bool active_;
    uint32_t startMs_;
};

}
