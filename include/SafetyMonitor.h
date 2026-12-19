#pragma once

#include <stddef.h>
#include <stdint.h>
#include "Temperature.h"

// Software safety layer between temperature sensing and the SSR outputs.
//
// This is not a substitute for an independent hardware over-temperature cutoff, contactor,
// and fusing. It keeps the firmware from heating on bad data and latches faults that need a
// deliberate operator reset. It has no Arduino dependencies so it can be unit tested on a host.
//
// Two levels of protection:
//  - Inhibit (not latched): heating is blocked while any configured sensor is invalid.
//    A transient read error pauses heating without aborting a firing.
//  - Fault (latched): heating stays blocked until clearFaults() succeeds.
enum class SafetyFault : uint32_t {
    None               = 0,
    OverTemperature    = 1U << 0, // A sensor reached the kiln's maximum temperature
    SensorFailure      = 1U << 1, // A configured sensor stayed missing/invalid past the grace period
    UncommandedHeating = 1U << 2, // Temperature rising while the output is off (possible welded SSR)
    HeatingIneffective = 1U << 3, // Sustained high power without a temperature rise (element/relay failure)
    AbnormalReset      = 1U << 4, // Watchdog, brownout, or panic reset; operator must acknowledge
};

constexpr uint32_t toMask(SafetyFault fault) { return static_cast<uint32_t>(fault); }

const char* safetyFaultName(SafetyFault fault);

enum class SafetyClearResult : uint8_t {
    Cleared,
    NothingToClear,
    StillOverTemperature, // Must cool below max minus the clear margin first
    SensorsUnhealthy,     // Configured sensors must all read valid first
};

const char* safetyClearResultName(SafetyClearResult result);

struct SafetyConfig {
    // Absolute ceiling; reaching it latches OverTemperature. Set to the kiln's rating.
    float maxTemperatureFahrenheit = 2350.0F;
    // After an over-temperature trip, every sensor must read below max minus this before reset.
    float overTemperatureClearMarginFahrenheit = 50.0F;
    // Number of thermocouples that must be present and valid to heat.
    size_t expectedSensorCount = 1;
    // How long a sensor may stay invalid (heating inhibited) before SensorFailure latches.
    uint32_t sensorFaultLatchMs = 10000;

    // Uncommanded heating: output off for at least settle time, then a rise of at least
    // riseFahrenheit inside windowMs latches. 0 disables the check.
    uint32_t uncommandedSettleMs = 10UL * 60UL * 1000UL;
    uint32_t uncommandedWindowMs = 15UL * 60UL * 1000UL;
    float uncommandedRiseFahrenheit = 40.0F;

    // Ineffective heating: power at or above minPowerPercent continuously for windowMs with
    // less than minRiseFahrenheit gained latches. While regulating to a target, holding within
    // targetMarginFahrenheit of it is not a failure (a kiln may need high power to hold near
    // its top temperature), so the check only runs while further below the target. 0 disables.
    uint32_t ineffectiveWindowMs = 60UL * 60UL * 1000UL; // under 10 F/h at full power is a failed climb
    float ineffectiveMinPowerPercent = 90.0F;
    float ineffectiveMinRiseFahrenheit = 10.0F;
    float ineffectiveTargetMarginFahrenheit = 25.0F;
};

class SafetyMonitor final {
public:
    explicit SafetyMonitor(const SafetyConfig& config = SafetyConfig());

    // Evaluate one control cycle.
    //  samples/sampleCount: current readings (sampleCount = sensors actually discovered).
    //  appliedPowerPercent: the output power that was actually driven since the last call.
    //  hasTarget/targetFahrenheit: the setpoint being regulated to, if any (automatic/profile).
    void update(uint32_t nowMs, const TemperatureSample* samples, size_t sampleCount, float appliedPowerPercent,
                bool hasTarget = false, float targetFahrenheit = 0.0F);

    // Latch a fault from outside (e.g. AbnormalReset at boot).
    void latch(SafetyFault fault);

    // Operator reset. Fails if a latched condition is still present.
    SafetyClearResult clearFaults();

    bool heatingPermitted() const { return faults_ == 0 && sensorsHealthy_; }
    bool sensorsHealthy() const { return sensorsHealthy_; }
    uint32_t faults() const { return faults_; }
    bool hasFault(SafetyFault fault) const { return (faults_ & toMask(fault)) != 0; }
    bool targetAllowed(float targetFahrenheit) const { return targetFahrenheit <= config_.maxTemperatureFahrenheit; }
    const SafetyConfig& config() const { return config_; }
    bool hottestValid() const { return hottestValid_; }
    float hottestFahrenheit() const { return hottestFahrenheit_; }

private:
    static constexpr size_t kRiseSlots = 16;

    void evaluateSensors(uint32_t nowMs, const TemperatureSample* samples, size_t sampleCount);
    void evaluateUncommandedHeating(uint32_t nowMs, float appliedPowerPercent);
    void evaluateIneffectiveHeating(uint32_t nowMs, float appliedPowerPercent, bool hasTarget, float targetFahrenheit);
    void resetThermalTrackers();

    SafetyConfig config_;
    uint32_t faults_ = 0;
    bool sensorsHealthy_ = false;
    bool sensorUnhealthyActive_ = false;
    uint32_t sensorUnhealthySinceMs_ = 0;
    bool hottestValid_ = false;
    float hottestFahrenheit_ = 0.0F;

    // Uncommanded heating tracker
    bool outputOffActive_ = false;
    uint32_t outputOffSinceMs_ = 0;
    float riseHistory_[kRiseSlots] = {};
    size_t riseCount_ = 0;
    size_t riseHead_ = 0;
    uint32_t lastRiseSampleMs_ = 0;

    // Ineffective heating tracker
    bool highPowerActive_ = false;
    uint32_t highPowerSinceMs_ = 0;
    float highPowerStartFahrenheit_ = 0.0F;
};
