#pragma once

#include <stdint.h>

// Decides when a firing log is open, when to write a sample row, and which events to record.
// No Arduino or SD dependencies; FiringLogger does the file work. Unit tested on a host.
//
// A session starts as soon as the kiln is heating or regulating (any mode) and stays open
// through cool-down, so the log captures the whole thermal curve. It closes once the kiln is
// idle (not regulating, no output) and either below coolDownEndFahrenheit or idle for
// maxIdleTailMs.
struct FiringLogConfig {
    uint32_t sampleIntervalMs = 10000;              // One row every 10 s while open
    float coolDownEndFahrenheit = 150.0F;           // Close when idle and this cool
    uint32_t maxIdleTailMs = 24UL * 60UL * 60UL * 1000UL; // Close after this long idle regardless
};

// One snapshot of the kiln, taken every loop.
struct FiringLogInputs {
    bool regulating = false;           // Automatic hold or a running profile
    bool profilePaused = false;        // A paused profile is still the same firing: keeps an open log open
    float outputPercent = 0.0F;        // Power actually driven
    bool controlTemperatureValid = false;
    float controlTemperatureFahrenheit = 0.0F;
    uint8_t mode = 0;                  // KilnController::Mode as a number
    uint8_t profileState = 0;          // HeatingProfileRunState as a number
    uint8_t segmentIndex = 0;
    uint8_t segmentPhase = 0;          // SegmentPhase as a number
    uint32_t faults = 0;
};

enum class FiringLogEvent : uint8_t {
    None = 0,
    Start,
    ModeChange,
    ProfileStateChange,
    SegmentChange,
    PhaseChange,
    Fault,
    FaultsCleared,
    End,
};

const char* firingLogEventName(FiringLogEvent event);

// What FiringLogger should do after update().
struct FiringLogAction {
    bool openFile = false;   // Session started: create a new file (then write the row)
    bool writeRow = false;   // Write one row (sample and/or event)
    FiringLogEvent event = FiringLogEvent::None;
    bool closeFile = false;  // Session ended (after writing the row)
};

class FiringLogSession final {
public:
    explicit FiringLogSession(const FiringLogConfig& config = FiringLogConfig());

    FiringLogAction update(uint32_t nowMs, const FiringLogInputs& inputs);

    bool active() const { return active_; }
    // Milliseconds since the current (or just-closed) session opened; 0 before the first session.
    // Still valid on the update that closes a session, so its "end" row carries the real duration.
    uint32_t elapsedMs(uint32_t nowMs) const { return started_ ? nowMs - startMs_ : 0; }
    const FiringLogConfig& config() const { return config_; }

private:
    FiringLogEvent detectEvent(const FiringLogInputs& inputs) const;
    void remember(const FiringLogInputs& inputs);

    FiringLogConfig config_;
    bool active_ = false;
    bool started_ = false; // a session has been opened at least once
    uint32_t startMs_ = 0;
    uint32_t lastRowMs_ = 0;
    bool idle_ = false;
    uint32_t idleSinceMs_ = 0;
    FiringLogInputs last_;
};
