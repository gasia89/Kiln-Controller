#pragma once

#include <stdint.h>

// Discrete PID for kiln temperature. Output is heater power in percent and feeds the
// time-proportional SSR window, so it is recomputed once per sample period (normally the
// SSR window) rather than every loop pass. No Arduino dependencies; unit tested on a host.
//
// - Proportional and integral act on error (setpoint - measurement).
// - Derivative acts on error so a moving ramp setpoint does not fight the controller, is
//   low-pass filtered (the CT1780 resolves 0.45 F steps), and is skipped for one sample when
//   the setpoint jumps (new hold target, mode change).
// - Anti-windup: the integral only grows when the output is not saturated in that direction,
//   and is clamped to the output range.
struct PidConfig {
    float kp = 4.0F;                         // % output per F of error
    float integralTimeSeconds = 900.0F;      // Ti; 0 disables integral
    float derivativeTimeSeconds = 60.0F;     // Td; 0 disables derivative
    float derivativeFilterSeconds = 60.0F;   // Low-pass time constant on the derivative
    uint32_t sampleMs = 2000;                // Recompute period; match the SSR window
    float outputMin = 0.0F;
    float outputMax = 100.0F;
    float setpointStepFahrenheit = 5.0F;     // A setpoint change larger than this per sample skips D
};

class PidController final {
public:
    explicit PidController(const PidConfig& config = PidConfig());

    // Forget all history. Call when control starts, stops, or output was blocked.
    void reset();

    // Returns the power to apply (percent). Between samples it returns the previous output.
    float update(uint32_t nowMs, float setpointFahrenheit, float measurementFahrenheit);

    float output() const { return output_; }
    float proportionalTerm() const { return proportional_; }
    float integralTerm() const { return integral_; }
    float derivativeTerm() const { return derivative_; }
    const PidConfig& config() const { return config_; }

private:
    float clampOutput(float value) const;

    PidConfig config_;
    bool initialized_ = false;
    uint32_t lastMs_ = 0;
    float lastError_ = 0.0F;
    float lastSetpoint_ = 0.0F;
    float filteredErrorRate_ = 0.0F;
    float proportional_ = 0.0F;
    float integral_ = 0.0F;
    float derivative_ = 0.0F;
    float output_ = 0.0F;
};
