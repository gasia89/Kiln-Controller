#pragma once

#include <stddef.h>
#include <stdint.h>
#include "HeatingProfileExecutor.h"
#include "ControlTemperature.h"
#include "IThermocoupleReader.h"
#include "PidController.h"
#include "SafetyMonitor.h"
#include "TimeProportionalSsr.h"

class KilnController final {
public:
    enum class Mode { Manual, Automatic, Profile };
    // Who issued the current manual heater request. Informational only: the kiln runs the same
    // whether or not the remote that started it is still reachable (2026-12-18 decision).
    enum class ControlSource : uint8_t { Local, Remote };

    // One heater output: a single GPIO drives both phase SSRs through their transistor drivers, so the
    // relays cannot be switched independently.
    KilnController(IThermocoupleReader& reader, TimeProportionalSsr& heater, SafetyMonitor& safety,
                   const PidConfig& pidConfig = PidConfig(), ControlSensorPolicy controlPolicy = ControlSensorPolicy::Hottest);

    void begin();
    void update(uint32_t nowMs);
    void setMode(Mode mode);
    // Returns false if the target exceeds the safety maximum.
    bool setTargetFahrenheit(float target);
    // Returns false if heating was requested while safety does not permit it.
    // Turning the output off is always accepted.
    bool setManualPower(bool enabled, float powerPercent, ControlSource source = ControlSource::Local);
    bool startProfile(const HeatingProfile& profile, uint32_t nowMs);
    void pauseProfile(uint32_t nowMs);
    void resumeProfile(uint32_t nowMs);
    void stop();
    SafetyClearResult clearFaults();
    uint32_t faults() const;
    bool heatingPermitted() const;
    const SafetyMonitor& safety() const;
    const PidController& pid() const;
    // Temperature being regulated (per the control-sensor policy); false when none is valid.
    bool controlTemperature(float& fahrenheit) const;
    // Power actually being driven to the heater output (both SSRs), after the safety gate.
    float outputPercent() const;
    Mode mode() const;
    float targetFahrenheit() const;
    bool manualEnabled() const;
    ControlSource manualSource() const;
    HeatingProfileRunState profileState() const;
    const HeatingProfileExecutor& profileExecutor() const;
    const TemperatureSample& sample(size_t index) const;
    size_t sensorCount() const;
    const TimeProportionalSsr& heater() const;

private:
    void applyAutomaticControl(uint32_t nowMs);
    void applyProfileControl(uint32_t nowMs);
    void applyTargetControl(float setpoint, uint32_t nowMs);
    void stopTargetControl();
    void applyOutputs();
    void handleNewFaults(uint32_t newFaults);

    IThermocoupleReader& reader_;
    TimeProportionalSsr& heater_;
    TemperatureSample samples_[4];
    bool manualEnabled_ = false;
    float manualPower_ = 0.0F;
    ControlSource manualSource_ = ControlSource::Local;
    Mode mode_ = Mode::Manual;
    float targetFahrenheit_ = 32.0F;
    HeatingProfileExecutor profileExecutor_;
    SafetyMonitor& safety_;
    float appliedPowerPercent_ = 0.0F;
    PidController pid_;
    ControlSensorPolicy controlPolicy_;
    float profileSetpointFahrenheit_ = 32.0F;
};
