#include "SafetyMonitor.h"

const char* safetyFaultName(SafetyFault fault) {
    switch (fault) {
    case SafetyFault::None: return "none";
    case SafetyFault::OverTemperature: return "over-temperature";
    case SafetyFault::SensorFailure: return "sensor failure";
    case SafetyFault::UncommandedHeating: return "uncommanded heating (possible stuck SSR)";
    case SafetyFault::HeatingIneffective: return "heating ineffective (element or relay failure)";
    case SafetyFault::AbnormalReset: return "abnormal reset (watchdog, brownout, or crash)";
    }
    return "unknown fault";
}

const char* safetyClearResultName(SafetyClearResult result) {
    switch (result) {
    case SafetyClearResult::Cleared: return "cleared";
    case SafetyClearResult::NothingToClear: return "no faults latched";
    case SafetyClearResult::StillOverTemperature: return "kiln is still too hot to reset";
    case SafetyClearResult::SensorsUnhealthy: return "thermocouples are not all reading";
    }
    return "unknown";
}

SafetyMonitor::SafetyMonitor(const SafetyConfig& config) : config_(config) {}

void SafetyMonitor::latch(SafetyFault fault) {
    faults_ |= toMask(fault);
}

void SafetyMonitor::update(uint32_t nowMs, const TemperatureSample* samples, size_t sampleCount, float appliedPowerPercent,
                           bool hasTarget, float targetFahrenheit) {
    evaluateSensors(nowMs, samples, sampleCount);

    if (hottestValid_ && hottestFahrenheit_ >= config_.maxTemperatureFahrenheit) {
        latch(SafetyFault::OverTemperature);
    }

    if (!sensorsHealthy_) {
        // Without trustworthy readings the thermal plausibility checks are meaningless.
        resetThermalTrackers();
        return;
    }

    evaluateUncommandedHeating(nowMs, appliedPowerPercent);
    evaluateIneffectiveHeating(nowMs, appliedPowerPercent, hasTarget, targetFahrenheit);
}

void SafetyMonitor::evaluateSensors(uint32_t nowMs, const TemperatureSample* samples, size_t sampleCount) {
    hottestValid_ = false;
    hottestFahrenheit_ = 0.0F;
    for (size_t index = 0; samples != nullptr && index < sampleCount; ++index) {
        if (!samples[index].valid) {
            continue;
        }
        const float value = samples[index].fahrenheit;
        if (!hottestValid_ || value > hottestFahrenheit_) {
            hottestFahrenheit_ = value;
        }
        hottestValid_ = true;
    }

    bool healthy = samples != nullptr && config_.expectedSensorCount > 0 && sampleCount >= config_.expectedSensorCount;
    for (size_t index = 0; healthy && index < config_.expectedSensorCount; ++index) {
        healthy = samples[index].valid;
    }
    sensorsHealthy_ = healthy;

    if (healthy) {
        sensorUnhealthyActive_ = false;
        return;
    }
    if (!sensorUnhealthyActive_) {
        sensorUnhealthyActive_ = true;
        sensorUnhealthySinceMs_ = nowMs;
    } else if (nowMs - sensorUnhealthySinceMs_ >= config_.sensorFaultLatchMs) {
        latch(SafetyFault::SensorFailure);
    }
}

void SafetyMonitor::evaluateUncommandedHeating(uint32_t nowMs, float appliedPowerPercent) {
    if (config_.uncommandedWindowMs == 0 || config_.uncommandedRiseFahrenheit <= 0.0F) {
        return;
    }

    if (appliedPowerPercent > 0.0F) {
        outputOffActive_ = false;
        riseCount_ = 0;
        return;
    }
    if (!outputOffActive_) {
        outputOffActive_ = true;
        outputOffSinceMs_ = nowMs;
        riseCount_ = 0;
        return;
    }
    if (nowMs - outputOffSinceMs_ < config_.uncommandedSettleMs) {
        return; // Allow residual overshoot after switching off to die away
    }

    const uint32_t interval = config_.uncommandedWindowMs / (kRiseSlots - 1);
    if (riseCount_ == 0 || nowMs - lastRiseSampleMs_ >= interval) {
        riseHistory_[riseHead_] = hottestFahrenheit_;
        riseHead_ = (riseHead_ + 1) % kRiseSlots;
        if (riseCount_ < kRiseSlots) {
            ++riseCount_;
        }
        lastRiseSampleMs_ = nowMs;
    }

    float lowest = hottestFahrenheit_;
    for (size_t index = 0; index < riseCount_; ++index) {
        // The ring only holds the most recent riseCount_ slots; older ones were overwritten.
        const size_t slot = (riseHead_ + kRiseSlots - 1 - index) % kRiseSlots;
        if (riseHistory_[slot] < lowest) {
            lowest = riseHistory_[slot];
        }
    }
    if (hottestFahrenheit_ - lowest >= config_.uncommandedRiseFahrenheit) {
        latch(SafetyFault::UncommandedHeating);
    }
}

void SafetyMonitor::evaluateIneffectiveHeating(uint32_t nowMs, float appliedPowerPercent, bool hasTarget, float targetFahrenheit) {
    if (config_.ineffectiveWindowMs == 0) {
        return;
    }

    const bool holdingNearTarget = hasTarget && hottestFahrenheit_ >= targetFahrenheit - config_.ineffectiveTargetMarginFahrenheit;
    if (appliedPowerPercent < config_.ineffectiveMinPowerPercent || holdingNearTarget) {
        highPowerActive_ = false;
        return;
    }
    if (!highPowerActive_) {
        highPowerActive_ = true;
        highPowerSinceMs_ = nowMs;
        highPowerStartFahrenheit_ = hottestFahrenheit_;
        return;
    }
    if (nowMs - highPowerSinceMs_ < config_.ineffectiveWindowMs) {
        return;
    }
    if (hottestFahrenheit_ - highPowerStartFahrenheit_ < config_.ineffectiveMinRiseFahrenheit) {
        latch(SafetyFault::HeatingIneffective);
        return;
    }
    // Climbing normally: start a fresh window from here.
    highPowerSinceMs_ = nowMs;
    highPowerStartFahrenheit_ = hottestFahrenheit_;
}

void SafetyMonitor::resetThermalTrackers() {
    outputOffActive_ = false;
    riseCount_ = 0;
    highPowerActive_ = false;
}

SafetyClearResult SafetyMonitor::clearFaults() {
    if (faults_ == 0) {
        return SafetyClearResult::NothingToClear;
    }
    if (!sensorsHealthy_ || !hottestValid_) {
        return SafetyClearResult::SensorsUnhealthy;
    }
    if (hottestFahrenheit_ >= config_.maxTemperatureFahrenheit - config_.overTemperatureClearMarginFahrenheit &&
        hasFault(SafetyFault::OverTemperature)) {
        return SafetyClearResult::StillOverTemperature;
    }
    faults_ = 0;
    sensorUnhealthyActive_ = false;
    resetThermalTrackers();
    return SafetyClearResult::Cleared;
}
