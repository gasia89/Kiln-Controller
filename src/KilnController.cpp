#include "DebugMode.h"
#include "KilnController.h"
#include "DebugLog.h"

KilnController::KilnController(IThermocoupleReader& reader, TimeProportionalSsr& coilOne, TimeProportionalSsr& coilTwo, SafetyMonitor& safety,
                               const PidConfig& pidConfig, ControlSensorPolicy controlPolicy)
    : reader_(reader), coils_{&coilOne, &coilTwo}, safety_(safety), pid_(pidConfig), controlPolicy_(controlPolicy) {}

void KilnController::begin() {
    coils_[0]->begin();
    coils_[1]->begin();
    for (auto& sample : samples_) {
        sample = {};
    }
    stop();
    if (!reader_.begin()) {
        stop();
    }
}

void KilnController::update(uint32_t nowMs) {
    reader_.update(nowMs);

    if (reader_.count() < 1) {
        static uint32_t lastRetryMs = 0;
        if (nowMs - lastRetryMs >= 5000) {
            lastRetryMs = nowMs;
            debugLog.println("KilnController: Retrying CT1780 sensor bus search...");
            reader_.begin();
        }
    } else {
        for (size_t index = 0; index < reader_.count() && index < 4; ++index) {
            reader_.read(index, samples_[index]);
        }

        // In debug mode every sensor is logged every 2 s; otherwise only when a sensor starts or stops
        // failing (or its fault changes), so the SD log is not filled with readings.
        static uint32_t lastLogMs = 0;
        static bool loggedValid[4] = {true, true, true, true};
        static ThermocoupleFaultReason loggedFault[4] = {};
        if (nowMs - lastLogMs >= 2000) {
            lastLogMs = nowMs;
            for (size_t index = 0; index < reader_.count() && index < 4; ++index) {
                const bool changed = samples_[index].valid != loggedValid[index] ||
                                     (!samples_[index].valid && samples_[index].fault != loggedFault[index]);
                loggedValid[index] = samples_[index].valid;
                loggedFault[index] = samples_[index].fault;
                if (!DebugMode::enabled() && !changed) {
                    continue;
                }
                if (samples_[index].valid) {
                    debugLog.print("CT1780 Sensor ");
                    debugLog.print(String(index + 1));
                    debugLog.print(": ");
                    debugLog.print(String(samples_[index].fahrenheit, 1));
                    debugLog.println(" F");
                } else {
                    debugLog.print("CT1780 Sensor ");
                    debugLog.print(String(index + 1));
                    debugLog.print(": Read Failed (");
                    debugLog.print(thermocoupleFaultReasonName(samples_[index].fault));
                    debugLog.println(")");
                }
            }
        }
    }

    const uint32_t faultsBefore = safety_.faults();
    const size_t sampleCount = reader_.count() < 4 ? reader_.count() : 4;
    const bool regulating = mode_ == Mode::Automatic ||
                            (mode_ == Mode::Profile && profileExecutor_.state() == HeatingProfileRunState::Running);
    const float regulatedTarget = mode_ == Mode::Profile ? profileSetpointFahrenheit_ : targetFahrenheit_;
    safety_.update(nowMs, samples_, sampleCount, appliedPowerPercent_, regulating, regulatedTarget);
    const uint32_t newFaults = safety_.faults() & ~faultsBefore;
    if (newFaults != 0) {
        handleNewFaults(newFaults);
    }

    if (mode_ == Mode::Automatic) {
        applyAutomaticControl(nowMs);
    } else if (mode_ == Mode::Profile) {
        // A transient invalid reading only inhibits output (see applyOutputs); the profile keeps
        // its schedule. A persistent one latches SensorFailure, which stops the profile.
        float measured = 0.0F;
        const bool hasMeasurement = controlTemperature(measured);
        const size_t segmentBefore = profileExecutor_.segmentIndex();
        const bool forcedBefore = profileExecutor_.holdStartedWithoutReachingTarget();
        profileExecutor_.update(nowMs, measured, hasMeasurement);
        if (profileExecutor_.holdStartedWithoutReachingTarget() && (!forcedBefore || profileExecutor_.segmentIndex() != segmentBefore)) {
            debugLog.println("KilnController: Kiln stalled short of the segment target; hold started anyway.");
        }
        if (profileExecutor_.state() == HeatingProfileRunState::Running) {
            applyProfileControl(nowMs);
        } else {
            stopTargetControl();
        }
    } else {
        pid_.reset(); // Manual mode: start fresh when regulation resumes
    }
    applyOutputs();
    coils_[0]->update(nowMs);
    coils_[1]->update(nowMs);
}

void KilnController::setMode(Mode mode) {
    if (mode != Mode::Profile) {
        profileExecutor_.stop();
    }
    manualEnabled_ = false;
    manualPower_ = 0.0F;
    pid_.reset();
    mode_ = mode;
}

bool KilnController::setTargetFahrenheit(float target) {
    if (!safety_.targetAllowed(target)) {
        debugLog.print("KilnController: Rejected target above safety maximum: ");
        debugLog.println(String(target, 1));
        return false;
    }
    targetFahrenheit_ = max(32.0F, target);
    return true;
}

bool KilnController::setManualCoil(size_t coil, bool enabled, float powerPercent, ControlSource source) {
    if (coil >= 2) return false;
    const float power = constrain(powerPercent, 0.0F, 100.0F);
    if (enabled && power > 0.0F && !safety_.heatingPermitted()) {
        manualEnabled_ = false;
        manualPower_ = 0.0F;
        return false;
    }
    manualEnabled_ = enabled;
    manualPower_ = power;
    manualSource_ = source;
    return true;
}

bool KilnController::startProfile(const HeatingProfile& profile, uint32_t nowMs) {
    // The first ramp starts from the temperature being regulated, so the setpoint begins
    // where the kiln actually is.
    float startTemperature = 0.0F;
    const bool hasReading = controlTemperature(startTemperature);
    if (!safety_.heatingPermitted()) {
        debugLog.println("KilnController: Profile not started; safety does not permit heating.");
        return false;
    }
    for (size_t index = 0; index < profile.segmentCount && index < HeatingProfileLimits::kMaxSegments; ++index) {
        if (!safety_.targetAllowed(profile.segments[index].targetFahrenheit)) {
            debugLog.println("KilnController: Profile not started; a segment exceeds the safety maximum.");
            return false;
        }
    }
    if (!hasReading || !profileExecutor_.start(profile, startTemperature, nowMs)) {
        return false;
    }
    mode_ = Mode::Profile;
    manualEnabled_ = false;
    pid_.reset();
    profileSetpointFahrenheit_ = profileExecutor_.setpointFahrenheit(nowMs);
    return true;
}

void KilnController::pauseProfile(uint32_t nowMs) {
    profileExecutor_.pause(nowMs);
    pid_.reset();
}
void KilnController::resumeProfile(uint32_t nowMs) { profileExecutor_.resume(nowMs); }

void KilnController::stop() {
    profileExecutor_.stop();
    manualEnabled_ = false;
    manualPower_ = 0.0F;
    coils_[0]->setPowerPercent(0.0F);
    coils_[1]->setPowerPercent(0.0F);
    coils_[0]->forceOff();
    coils_[1]->forceOff();
    appliedPowerPercent_ = 0.0F;
    pid_.reset();
}

SafetyClearResult KilnController::clearFaults() {
    const SafetyClearResult result = safety_.clearFaults();
    debugLog.print("KilnController: Clear faults -> ");
    debugLog.println(safetyClearResultName(result));
    return result;
}

uint32_t KilnController::faults() const { return safety_.faults(); }
bool KilnController::heatingPermitted() const { return safety_.heatingPermitted(); }
const SafetyMonitor& KilnController::safety() const { return safety_; }
const PidController& KilnController::pid() const { return pid_; }
float KilnController::outputPercent() const { return appliedPowerPercent_; }

bool KilnController::controlTemperature(float& fahrenheit) const {
    const size_t sampleCount = reader_.count() < 4 ? reader_.count() : 4;
    return selectControlTemperature(samples_, sampleCount, controlPolicy_, fahrenheit);
}

void KilnController::handleNewFaults(uint32_t newFaults) {
    for (uint32_t bit = 1; bit != 0; bit <<= 1) {
        if ((newFaults & bit) != 0) {
            debugLog.print("!!! SAFETY FAULT LATCHED: ");
            debugLog.println(safetyFaultName(static_cast<SafetyFault>(bit)));
        }
    }
    // Abort whatever was heating. The operator must clear the fault and start again.
    profileExecutor_.stop();
    manualEnabled_ = false;
    manualPower_ = 0.0F;
    coils_[0]->setPowerPercent(0.0F);
    coils_[1]->setPowerPercent(0.0F);
    coils_[0]->forceOff();
    coils_[1]->forceOff();
    appliedPowerPercent_ = 0.0F;
    pid_.reset();
}

KilnController::Mode KilnController::mode() const { return mode_; }
bool KilnController::manualEnabled() const { return manualEnabled_; }
KilnController::ControlSource KilnController::manualSource() const { return manualSource_; }
float KilnController::targetFahrenheit() const {
    if (mode_ == Mode::Profile) {
        // While running, report the live (ramping) setpoint; otherwise the segment target.
        return profileExecutor_.state() == HeatingProfileRunState::Running ? profileSetpointFahrenheit_ : profileExecutor_.targetFahrenheit();
    }
    return targetFahrenheit_;
}
HeatingProfileRunState KilnController::profileState() const { return profileExecutor_.state(); }
const HeatingProfileExecutor& KilnController::profileExecutor() const { return profileExecutor_; }
size_t KilnController::sensorCount() const { return reader_.count(); }
const TemperatureSample& KilnController::sample(size_t index) const { return samples_[index]; }
const TimeProportionalSsr& KilnController::coil(size_t index) const { return *coils_[index]; }

void KilnController::applyAutomaticControl(uint32_t nowMs) {
    applyTargetControl(targetFahrenheit_, nowMs);
}

void KilnController::applyProfileControl(uint32_t nowMs) {
    profileSetpointFahrenheit_ = profileExecutor_.setpointFahrenheit(nowMs);
    applyTargetControl(profileSetpointFahrenheit_, nowMs);
}

void KilnController::applyTargetControl(float setpoint, uint32_t nowMs) {
    float measured = 0.0F;
    if (!safety_.heatingPermitted() || !controlTemperature(measured)) {
        // Output is blocked; keep the PID from winding up against a gate it cannot see.
        stopTargetControl();
        return;
    }
    const float power = pid_.update(nowMs, setpoint, measured);
    manualEnabled_ = power > 0.0F;
    manualPower_ = power;
}

void KilnController::stopTargetControl() {
    pid_.reset();
    manualEnabled_ = false;
    manualPower_ = 0.0F;
}

void KilnController::applyOutputs() {
    // Single gate for every mode: no output unless safety permits heating right now.
    const float power = (manualEnabled_ && safety_.heatingPermitted()) ? manualPower_ : 0.0F;
    for (size_t index = 0; index < 2; ++index) {
        coils_[index]->setPowerPercent(power);
    }
    appliedPowerPercent_ = power;
}
