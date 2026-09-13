#include "HeatingProfile.h"

#include <math.h>
#include <string.h>

namespace {
constexpr float kSecondsPerHour = 3600.0F;

bool hasText(const char* value, size_t capacity) {
    return value != nullptr && value[0] != '\0' && memchr(value, '\0', capacity) != nullptr;
}

bool isValidSegmentType(HeatingSegmentType type) {
    return type == HeatingSegmentType::Ramp || type == HeatingSegmentType::Soak || type == HeatingSegmentType::Cooling;
}
}

float HeatingSegment::durationSeconds(float startingTemperatureFahrenheit) const {
    const float holdSeconds = static_cast<float>(durationMinutes) * 60.0F;
    if (type == HeatingSegmentType::Soak) {
        return holdSeconds;
    }
    if (rateFahrenheitPerHour <= 0.0F || !isfinite(rateFahrenheitPerHour)) {
        return holdSeconds;
    }
    const float rampSeconds = fabsf(targetFahrenheit - startingTemperatureFahrenheit) / rateFahrenheitPerHour * kSecondsPerHour;
    return rampSeconds + holdSeconds;
}

HeatingProfileValidationResult HeatingProfile::validate() const {
    if (schemaVersion != 1) {
        return {HeatingProfileValidationError::InvalidSegmentType, 0};
    }
    if (!hasText(name, sizeof(name))) {
        return {HeatingProfileValidationError::EmptyName, 0};
    }
    if (segmentCount == 0) {
        return {HeatingProfileValidationError::EmptyProfile, 0};
    }
    if (segmentCount > HeatingProfileLimits::kMaxSegments) {
        return {HeatingProfileValidationError::TooManySegments, HeatingProfileLimits::kMaxSegments};
    }

    float startingTemperatureFahrenheit = 32.0F;
    float totalDurationSecondsValue = 0.0F;
    for (size_t index = 0; index < segmentCount; ++index) {
        const HeatingSegment& segment = segments[index];
        if (!hasText(segment.name, sizeof(segment.name))) {
            return {HeatingProfileValidationError::EmptySegmentName, index};
        }
        if (!isValidSegmentType(segment.type)) {
            return {HeatingProfileValidationError::InvalidSegmentType, index};
        }
        if (!isfinite(segment.targetFahrenheit) || segment.targetFahrenheit < 32.0F || segment.targetFahrenheit > HeatingProfileLimits::kMaximumTemperatureFahrenheit) {
            return {HeatingProfileValidationError::InvalidTarget, index};
        }
        if (segment.type == HeatingSegmentType::Soak) {
            if (segment.durationMinutes == 0 || segment.durationMinutes > HeatingProfileLimits::kMaximumSoakMinutes) {
                return {HeatingProfileValidationError::InvalidSoakDuration, index};
            }
            if (index == 0 || fabsf(segment.targetFahrenheit - segments[index - 1].targetFahrenheit) > 0.01F) {
                return {HeatingProfileValidationError::SoakMustFollowSegment, index};
            }
        } else if (!isfinite(segment.rateFahrenheitPerHour) || segment.rateFahrenheitPerHour <= 0.0F || segment.rateFahrenheitPerHour > HeatingProfileLimits::kMaximumRampRateFahrenheitPerHour) {
            return {HeatingProfileValidationError::InvalidRampRate, index};
        }

        const float segmentDurationSeconds = segment.durationSeconds(startingTemperatureFahrenheit);
        if (!isfinite(segmentDurationSeconds) || segmentDurationSeconds <= 0.0F) {
            return {HeatingProfileValidationError::InvalidSegmentOrder, index};
        }
        totalDurationSecondsValue += segmentDurationSeconds;
        if (totalDurationSecondsValue > HeatingProfileLimits::kMaximumDurationSeconds) {
            return {HeatingProfileValidationError::ProfileTooLong, index};
        }
        startingTemperatureFahrenheit = segment.targetFahrenheit;
    }

    return {};
}

float HeatingProfile::totalDurationSeconds() const {
    float totalDurationSecondsValue = 0.0F;
    float startingTemperatureFahrenheit = 32.0F;
    for (size_t index = 0; index < segmentCount && index < HeatingProfileLimits::kMaxSegments; ++index) {
        totalDurationSecondsValue += segments[index].durationSeconds(startingTemperatureFahrenheit);
        startingTemperatureFahrenheit = segments[index].targetFahrenheit;
    }
    return totalDurationSecondsValue;
}
