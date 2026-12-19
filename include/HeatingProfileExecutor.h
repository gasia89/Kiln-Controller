#pragma once

#include <stddef.h>
#include <stdint.h>
#include "HeatingProfile.h"

enum class HeatingProfileRunState : uint8_t {
    Idle,
    Running,
    Paused,
    Completed,
    Stopped,
    Invalid
};

// Where the active segment is in its life cycle.
enum class SegmentPhase : uint8_t {
    Ramping,             // Setpoint moving toward the target at the programmed rate
    WaitingForTemperature, // Setpoint at target; hold timer not started until the kiln is within the band
    Holding,             // Hold/soak timer running
};

namespace HeatingProfileExecutorDefaults {
// A segment's hold starts only once the measured temperature is within this band of its target.
constexpr float kHoldBandFahrenheit = 10.0F;
// While waiting, if the kiln gets no closer (by kProgressFahrenheit) for this long, start the
// hold anyway so a kiln that cannot reach the target does not hang the firing.
constexpr uint32_t kWaitStallMs = 30UL * 60UL * 1000UL;
constexpr float kProgressFahrenheit = 1.0F;
}

// Runs a heating profile against wall-clock time. No Arduino dependencies; unit tested on a host.
//
// Each segment ramps its setpoint from the previous target (or the starting temperature) to its
// own target at the programmed rate, then holds for durationMinutes. The hold is guaranteed: its
// timer starts only once the kiln is within kHoldBandFahrenheit of the target (or the wait stalls).
// Pausing freezes every timer; resuming shifts them by the paused time.
class HeatingProfileExecutor final {
public:
    bool start(const HeatingProfile& profile, float startingTemperatureFahrenheit, uint32_t nowMs);
    // measuredFahrenheit is the regulated temperature; pass measurementValid=false when none.
    void update(uint32_t nowMs, float measuredFahrenheit, bool measurementValid);
    void pause(uint32_t nowMs);
    void resume(uint32_t nowMs);
    void stop();

    HeatingProfileRunState state() const;
    size_t segmentIndex() const;
    SegmentPhase phase(uint32_t nowMs) const;
    // True if the current segment's hold was started by the stall guard rather than by
    // reaching the band (the kiln could not get within the band of the target).
    bool holdStartedWithoutReachingTarget() const;
    // Final target of the active segment (for display).
    float targetFahrenheit() const;
    // Control setpoint right now: moves from the segment's starting temperature toward its
    // target at the segment's ramp rate, then holds. Soak segments hold their target.
    float setpointFahrenheit(uint32_t nowMs) const;
    uint32_t segmentElapsedSeconds(uint32_t nowMs) const;
    // Time since start, excluding paused time.
    uint32_t elapsedSeconds(uint32_t nowMs) const;
    // Nominal estimate; waits for temperature can extend the real run.
    uint32_t remainingSeconds(uint32_t nowMs) const;
    const HeatingProfile& profile() const;

private:
    float segmentStartingTemperature() const;
    uint32_t rampDurationMs() const;
    float totalDurationSeconds() const;
    uint32_t effectiveNow(uint32_t nowMs) const;
    void advanceSegment(uint32_t nowMs);

    HeatingProfile profile_;
    HeatingProfileRunState state_ = HeatingProfileRunState::Idle;
    size_t segmentIndex_ = 0;
    float startingTemperatureFahrenheit_ = 32.0F;
    uint32_t runStartMs_ = 0;
    uint32_t segmentStartMs_ = 0;
    uint32_t pausedAtMs_ = 0;

    bool holdStarted_ = false;
    bool holdForced_ = false;
    uint32_t holdStartMs_ = 0;
    bool waitActive_ = false;
    float waitBestDistance_ = 0.0F;
    uint32_t waitProgressMs_ = 0;
};
