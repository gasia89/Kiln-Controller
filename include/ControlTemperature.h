#pragma once

#include <stddef.h>
#include "Temperature.h"

// Which reading the temperature controller regulates on when more than one thermocouple
// is fitted. Safety (over-temperature) always looks at every sensor regardless of this.
enum class ControlSensorPolicy : uint8_t {
    Hottest, // Default: never lets any measured zone run above the setpoint
    Average, // Even overall heat-work; the hot zone may run above setpoint
};

// Picks the control temperature from the first sampleCount samples. Returns false when no
// sample is valid. Invalid samples are ignored (SafetyMonitor separately inhibits heating
// whenever a configured sensor is invalid).
inline bool selectControlTemperature(const TemperatureSample* samples, size_t sampleCount, ControlSensorPolicy policy, float& out) {
    size_t validCount = 0;
    float hottest = 0.0F;
    float sum = 0.0F;
    for (size_t index = 0; samples != nullptr && index < sampleCount; ++index) {
        if (!samples[index].valid) {
            continue;
        }
        const float value = samples[index].fahrenheit;
        if (validCount == 0 || value > hottest) {
            hottest = value;
        }
        sum += value;
        ++validCount;
    }
    if (validCount == 0) {
        return false;
    }
    out = policy == ControlSensorPolicy::Average ? sum / static_cast<float>(validCount) : hottest;
    return true;
}
