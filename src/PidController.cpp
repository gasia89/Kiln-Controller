#include "PidController.h"

#include <math.h>

PidController::PidController(const PidConfig& config) : config_(config) {}

void PidController::reset() {
    initialized_ = false;
    lastError_ = 0.0F;
    lastSetpoint_ = 0.0F;
    filteredErrorRate_ = 0.0F;
    proportional_ = 0.0F;
    integral_ = 0.0F;
    derivative_ = 0.0F;
    output_ = 0.0F;
}

float PidController::clampOutput(float value) const {
    if (value < config_.outputMin) return config_.outputMin;
    if (value > config_.outputMax) return config_.outputMax;
    return value;
}

float PidController::update(uint32_t nowMs, float setpointFahrenheit, float measurementFahrenheit) {
    if (!isfinite(setpointFahrenheit) || !isfinite(measurementFahrenheit)) {
        reset();
        return output_;
    }

    const float error = setpointFahrenheit - measurementFahrenheit;

    if (!initialized_) {
        initialized_ = true;
        lastMs_ = nowMs;
        lastError_ = error;
        lastSetpoint_ = setpointFahrenheit;
        filteredErrorRate_ = 0.0F;
        integral_ = 0.0F;
        derivative_ = 0.0F;
        proportional_ = config_.kp * error;
        output_ = clampOutput(proportional_);
        return output_;
    }

    const uint32_t elapsedMs = nowMs - lastMs_;
    if (elapsedMs < config_.sampleMs) {
        return output_;
    }
    const float dt = static_cast<float>(elapsedMs) / 1000.0F;
    lastMs_ = nowMs;

    proportional_ = config_.kp * error;

    // Derivative of error, filtered. Skip the sample where the setpoint jumped.
    if (config_.derivativeTimeSeconds > 0.0F) {
        const bool setpointJumped = fabsf(setpointFahrenheit - lastSetpoint_) > config_.setpointStepFahrenheit;
        if (!setpointJumped) {
            const float rawRate = (error - lastError_) / dt;
            const float alpha = dt / (config_.derivativeFilterSeconds + dt);
            filteredErrorRate_ += (rawRate - filteredErrorRate_) * alpha;
        }
        derivative_ = config_.kp * config_.derivativeTimeSeconds * filteredErrorRate_;
    } else {
        derivative_ = 0.0F;
    }
    lastError_ = error;
    lastSetpoint_ = setpointFahrenheit;

    // Integral with conditional integration (no growth while saturated in the same direction).
    if (config_.integralTimeSeconds > 0.0F) {
        const float candidate = integral_ + (config_.kp / config_.integralTimeSeconds) * error * dt;
        const float unsaturated = proportional_ + candidate + derivative_;
        const bool pushingHigh = unsaturated > config_.outputMax && error > 0.0F;
        const bool pushingLow = unsaturated < config_.outputMin && error < 0.0F;
        if (!pushingHigh && !pushingLow) {
            integral_ = candidate;
        }
        integral_ = clampOutput(integral_);
    } else {
        integral_ = 0.0F;
    }

    output_ = clampOutput(proportional_ + integral_ + derivative_);
    return output_;
}
