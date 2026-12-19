#include "HeatingProfileExecutor.h"

#include <math.h>

using namespace HeatingProfileExecutorDefaults;

bool HeatingProfileExecutor::start(const HeatingProfile& profile, float startingTemperatureFahrenheit, uint32_t nowMs) {
    if (!profile.validate().valid() || !isfinite(startingTemperatureFahrenheit)) {
        state_ = HeatingProfileRunState::Invalid;
        return false;
    }

    profile_ = profile;
    state_ = HeatingProfileRunState::Running;
    segmentIndex_ = 0;
    startingTemperatureFahrenheit_ = startingTemperatureFahrenheit;
    runStartMs_ = nowMs;
    segmentStartMs_ = nowMs;
    pausedAtMs_ = 0;
    holdStarted_ = false;
    holdForced_ = false;
    holdStartMs_ = 0;
    waitActive_ = false;
    return true;
}

void HeatingProfileExecutor::update(uint32_t nowMs, float measuredFahrenheit, bool measurementValid) {
    const bool haveMeasurement = measurementValid && isfinite(measuredFahrenheit);

    while (state_ == HeatingProfileRunState::Running && segmentIndex_ < profile_.segmentCount) {
        const HeatingSegment& segment = profile_.segments[segmentIndex_];

        if (nowMs - segmentStartMs_ < rampDurationMs()) {
            return; // Still ramping
        }

        if (!holdStarted_) {
            if (!haveMeasurement) {
                return; // Cannot confirm temperature; safety handles a persistent sensor loss
            }
            const float distance = fabsf(measuredFahrenheit - segment.targetFahrenheit);
            if (distance <= kHoldBandFahrenheit) {
                holdStarted_ = true;
                holdStartMs_ = nowMs;
            } else if (!waitActive_) {
                waitActive_ = true;
                waitBestDistance_ = distance;
                waitProgressMs_ = nowMs;
                return;
            } else if (distance <= waitBestDistance_ - kProgressFahrenheit) {
                waitBestDistance_ = distance;
                waitProgressMs_ = nowMs;
                return;
            } else if (nowMs - waitProgressMs_ >= kWaitStallMs) {
                // The kiln has stopped closing in; hold where it is rather than hang the firing.
                holdStarted_ = true;
                holdForced_ = true;
                holdStartMs_ = nowMs;
            } else {
                return;
            }
        }

        const uint32_t holdMs = segment.durationMinutes * 60000UL;
        if (nowMs - holdStartMs_ < holdMs) {
            return;
        }
        advanceSegment(nowMs);
    }
}

void HeatingProfileExecutor::pause(uint32_t nowMs) {
    if (state_ != HeatingProfileRunState::Running) {
        return;
    }
    pausedAtMs_ = nowMs;
    state_ = HeatingProfileRunState::Paused;
}

void HeatingProfileExecutor::resume(uint32_t nowMs) {
    if (state_ != HeatingProfileRunState::Paused) {
        return;
    }
    // Shift every timer by the paused time so nothing advanced while paused.
    const uint32_t pausedMs = nowMs - pausedAtMs_;
    runStartMs_ += pausedMs;
    segmentStartMs_ += pausedMs;
    holdStartMs_ += pausedMs;
    waitProgressMs_ += pausedMs;
    state_ = HeatingProfileRunState::Running;
}

void HeatingProfileExecutor::stop() {
    if (state_ == HeatingProfileRunState::Running || state_ == HeatingProfileRunState::Paused) {
        state_ = HeatingProfileRunState::Stopped;
    }
}

HeatingProfileRunState HeatingProfileExecutor::state() const { return state_; }
size_t HeatingProfileExecutor::segmentIndex() const { return segmentIndex_; }
bool HeatingProfileExecutor::holdStartedWithoutReachingTarget() const { return holdStarted_ && holdForced_; }

SegmentPhase HeatingProfileExecutor::phase(uint32_t nowMs) const {
    if (holdStarted_) {
        return SegmentPhase::Holding;
    }
    if (segmentIndex_ < profile_.segmentCount && effectiveNow(nowMs) - segmentStartMs_ >= rampDurationMs()) {
        return SegmentPhase::WaitingForTemperature;
    }
    return SegmentPhase::Ramping;
}

float HeatingProfileExecutor::targetFahrenheit() const {
    if (segmentIndex_ >= profile_.segmentCount) {
        return 0.0F;
    }
    return profile_.segments[segmentIndex_].targetFahrenheit;
}

float HeatingProfileExecutor::setpointFahrenheit(uint32_t nowMs) const {
    if (segmentIndex_ >= profile_.segmentCount) {
        return 0.0F;
    }
    const HeatingSegment& segment = profile_.segments[segmentIndex_];
    if (segment.type == HeatingSegmentType::Soak || segment.rateFahrenheitPerHour <= 0.0F || !isfinite(segment.rateFahrenheitPerHour)) {
        return segment.targetFahrenheit;
    }
    const float start = segmentStartingTemperature();
    const float span = segment.targetFahrenheit - start;
    const float travelled = segment.rateFahrenheitPerHour * (static_cast<float>(effectiveNow(nowMs) - segmentStartMs_) / 3600000.0F);
    if (travelled >= fabsf(span)) {
        return segment.targetFahrenheit;
    }
    return span >= 0.0F ? start + travelled : start - travelled;
}

uint32_t HeatingProfileExecutor::segmentElapsedSeconds(uint32_t nowMs) const {
    return (effectiveNow(nowMs) - segmentStartMs_) / 1000U;
}

uint32_t HeatingProfileExecutor::elapsedSeconds(uint32_t nowMs) const {
    return (effectiveNow(nowMs) - runStartMs_) / 1000U;
}

uint32_t HeatingProfileExecutor::remainingSeconds(uint32_t nowMs) const {
    const float remaining = totalDurationSeconds() - static_cast<float>(elapsedSeconds(nowMs));
    return remaining > 0.0F ? static_cast<uint32_t>(remaining) : 0U;
}

const HeatingProfile& HeatingProfileExecutor::profile() const { return profile_; }

// While paused, time stands still at the moment of pausing.
uint32_t HeatingProfileExecutor::effectiveNow(uint32_t nowMs) const {
    return state_ == HeatingProfileRunState::Paused ? pausedAtMs_ : nowMs;
}

float HeatingProfileExecutor::segmentStartingTemperature() const {
    return segmentIndex_ == 0 ? startingTemperatureFahrenheit_ : profile_.segments[segmentIndex_ - 1].targetFahrenheit;
}

uint32_t HeatingProfileExecutor::rampDurationMs() const {
    if (segmentIndex_ >= profile_.segmentCount) {
        return 0;
    }
    const HeatingSegment& segment = profile_.segments[segmentIndex_];
    if (segment.type == HeatingSegmentType::Soak || segment.rateFahrenheitPerHour <= 0.0F || !isfinite(segment.rateFahrenheitPerHour)) {
        return 0;
    }
    const float span = fabsf(segment.targetFahrenheit - segmentStartingTemperature());
    return static_cast<uint32_t>(span / segment.rateFahrenheitPerHour * 3600000.0F);
}

float HeatingProfileExecutor::totalDurationSeconds() const {
    float total = 0.0F;
    float startingTemperature = startingTemperatureFahrenheit_;
    for (size_t index = 0; index < profile_.segmentCount; ++index) {
        total += profile_.segments[index].durationSeconds(startingTemperature);
        startingTemperature = profile_.segments[index].targetFahrenheit;
    }
    return total;
}

void HeatingProfileExecutor::advanceSegment(uint32_t nowMs) {
    // The next segment starts now, from the target the kiln just held.
    segmentStartMs_ = nowMs;
    holdStarted_ = false;
    holdForced_ = false;
    waitActive_ = false;
    ++segmentIndex_;
    if (segmentIndex_ >= profile_.segmentCount) {
        state_ = HeatingProfileRunState::Completed;
    }
}
