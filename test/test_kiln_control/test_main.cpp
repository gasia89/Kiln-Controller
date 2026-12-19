// Closed-loop simulation: HeatingProfileExecutor + PidController + SafetyMonitor driving a
// simple kiln model, mirroring what KilnController does each loop. The model is a stand-in,
// not a measured kiln: these tests catch regressions (windup, overshoot, ramp tracking,
// false safety trips), and the real tuning comes from firing logs.
//
// Run with: wsl sh test/run_native_tests.sh   (or: pio test -e native)
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unity.h>
#include "ControlTemperature.h"
#include "HeatingProfileExecutor.h"
#include "PidController.h"
#include "SafetyMonitor.h"

namespace {
constexpr uint32_t kStepMs = 1000;
constexpr uint32_t kSsrWindowMs = 2000;

// First-order kiln with heat loss to ambient, a thermocouple lag, transport delay, and
// 0.45 F sensor quantisation (CT1780 resolves 0.25 C).
struct KilnModel {
    float ambient = 70.0F;
    float fullPowerRiseFahrenheitPerSecond = 0.35F; // about 1260 F/h when cold
    float fullPowerCeilingFahrenheit = 2500.0F;     // where full power just balances losses
    float sensorLagSeconds = 60.0F;
    static constexpr size_t kMaxDelaySteps = 180;
    size_t delaySteps = 30;                         // seconds from element to thermocouple

    float chamber = 70.0F;
    float sensor = 70.0F;
    float delayed[kMaxDelaySteps] = {};
    size_t head = 0;

    KilnModel() {
        for (size_t i = 0; i < kMaxDelaySteps; ++i) delayed[i] = 70.0F;
    }

    float lossPerSecond() const {
        return fullPowerRiseFahrenheitPerSecond / (fullPowerCeilingFahrenheit - ambient);
    }

    void step(float powerPercent, float dt) {
        chamber += (powerPercent / 100.0F * fullPowerRiseFahrenheitPerSecond - lossPerSecond() * (chamber - ambient)) * dt;
        const float arriving = delayed[head];
        delayed[head] = chamber;
        head = (head + 1) % delaySteps;
        sensor += (arriving - sensor) * (dt / (sensorLagSeconds + dt));
    }

    TemperatureSample read() const {
        TemperatureSample sample;
        sample.valid = true;
        sample.fahrenheit = roundf(sensor / 0.45F) * 0.45F;
        sample.fault = ThermocoupleFaultReason::None;
        return sample;
    }
};

PidConfig productionPid() {
    PidConfig config; // firmware defaults
    config.sampleMs = kSsrWindowMs;
    return config;
}

SafetyConfig productionSafety() {
    SafetyConfig config;
    config.maxTemperatureFahrenheit = 2350.0F;
    return config;
}

struct RunStats {
    float maxAbove = -1e9F;      // worst (reading - setpoint) after the setpoint stopped moving up
    float worstRampLag = 0.0F;   // worst |reading - setpoint| while ramping, after settling in
    float finalError = 0.0F;
    uint32_t faults = 0;
    bool completed = false;
    bool holdForced = false;
};

void addSegment(HeatingProfile& profile, const char* name, HeatingSegmentType type, float target, float rate, uint32_t holdMinutes) {
    HeatingSegment& segment = profile.segments[profile.segmentCount++];
    strncpy(segment.name, name, sizeof(segment.name) - 1);
    segment.type = type;
    segment.targetFahrenheit = target;
    segment.rateFahrenheitPerHour = rate;
    segment.durationMinutes = holdMinutes;
}

// Runs a profile to completion (or maxHours) the way KilnController does.
RunStats runProfile(KilnModel& kiln, const HeatingProfile& profile, float maxHours, float rampSettleMinutes = 20.0F) {
    PidController pid(productionPid());
    SafetyMonitor safety(productionSafety());
    HeatingProfileExecutor executor;
    RunStats stats;

    TemperatureSample sample = kiln.read();
    safety.update(0, &sample, 1, 0.0F);
    TEST_ASSERT_TRUE(executor.start(profile, sample.fahrenheit, 0));

    float applied = 0.0F;
    size_t lastSegment = 0;
    uint32_t segmentStartMs = 0;
    const uint32_t endMs = static_cast<uint32_t>(maxHours * 3600.0F * 1000.0F);
    for (uint32_t now = 0; now < endMs; now += kStepMs) {
        sample = kiln.read();
        executor.update(now, sample.fahrenheit, true);
        if (executor.holdStartedWithoutReachingTarget()) stats.holdForced = true;
        const bool running = executor.state() == HeatingProfileRunState::Running;
        const float setpoint = running ? executor.setpointFahrenheit(now) : 0.0F;
        safety.update(now, &sample, 1, applied, running, setpoint);
        if (safety.faults() != 0) {
            executor.stop(); // As KilnController::handleNewFaults does
            break;
        }

        if (!running) {
            stats.completed = executor.state() == HeatingProfileRunState::Completed;
            break;
        }
        if (executor.segmentIndex() != lastSegment) {
            lastSegment = executor.segmentIndex();
            segmentStartMs = now;
        }

        float measured = 0.0F;
        float power = 0.0F;
        if (safety.heatingPermitted() && selectControlTemperature(&sample, 1, ControlSensorPolicy::Hottest, measured)) {
            power = pid.update(now, setpoint, measured);
        } else {
            pid.reset();
        }
        applied = power;
        kiln.step(power, kStepMs / 1000.0F);

        const HeatingSegment& segment = profile.segments[executor.segmentIndex()];
        const bool ramping = setpoint != segment.targetFahrenheit;
        const float error = sample.fahrenheit - setpoint;
        const float minutesIntoSegment = static_cast<float>(now - segmentStartMs) / 60000.0F;
        if (ramping && minutesIntoSegment >= rampSettleMinutes && fabsf(error) > stats.worstRampLag) {
            stats.worstRampLag = fabsf(error);
        }
        if (!ramping && error > stats.maxAbove) {
            stats.maxAbove = error;
        }
        stats.finalError = error;
    }
    stats.faults = safety.faults();
    return stats;
}

void report(const char* name, const RunStats& stats) {
    printf("  [%s] overshoot %.1f F, worst ramp lag %.1f F, final error %.1f F, faults 0x%x, completed %d, hold forced %d\n",
           name, stats.maxAbove, stats.worstRampLag, stats.finalError, static_cast<unsigned>(stats.faults), stats.completed ? 1 : 0,
           stats.holdForced ? 1 : 0);
}
}

void setUp() {}
void tearDown() {}

void test_step_to_hold_has_small_overshoot() {
    KilnModel kiln;
    HeatingProfile profile;
    strncpy(profile.name, "Step", sizeof(profile.name) - 1);
    // 1800 F/h is faster than the kiln can climb, i.e. effectively a step change.
    addSegment(profile, "Up", HeatingSegmentType::Ramp, 1000.0F, 1800.0F, 180);
    const RunStats stats = runProfile(kiln, profile, 6.0F, 1000.0F);
    report("step", stats);
    TEST_ASSERT_EQUAL_UINT32(0, stats.faults);
    TEST_ASSERT_TRUE(stats.maxAbove <= 15.0F);
    TEST_ASSERT_TRUE(fabsf(stats.finalError) <= 3.0F);
}

void test_bisque_profile_tracks_ramps_and_holds() {
    KilnModel kiln;
    HeatingProfile profile;
    strncpy(profile.name, "Bisque", sizeof(profile.name) - 1);
    addSegment(profile, "Candle", HeatingSegmentType::Ramp, 220.0F, 100.0F, 60);
    addSegment(profile, "Quartz", HeatingSegmentType::Ramp, 1000.0F, 300.0F, 15);
    addSegment(profile, "Top", HeatingSegmentType::Ramp, 1945.0F, 200.0F, 10);
    addSegment(profile, "Slow cool", HeatingSegmentType::Cooling, 1500.0F, 150.0F, 0);
    const RunStats stats = runProfile(kiln, profile, 20.0F);
    report("bisque", stats);
    TEST_ASSERT_TRUE(stats.completed);
    TEST_ASSERT_EQUAL_UINT32(0, stats.faults);
    TEST_ASSERT_TRUE(stats.maxAbove <= 15.0F);
    TEST_ASSERT_TRUE(stats.worstRampLag <= 20.0F);
}

void test_high_power_hold_near_top_does_not_trip_safety() {
    KilnModel kiln;
    kiln.fullPowerCeilingFahrenheit = 2300.0F; // weaker kiln: holding 2250 needs ~98% power
    HeatingProfile profile;
    strncpy(profile.name, "Top hold", sizeof(profile.name) - 1);
    // The weak kiln needs hours at high power to get within the hold band of 2250 F; the
    // hold waits for it, so the full 90 minutes happen at temperature.
    addSegment(profile, "Up", HeatingSegmentType::Ramp, 2250.0F, 1800.0F, 90);
    const RunStats stats = runProfile(kiln, profile, 20.0F, 1000.0F);
    report("top hold", stats);
    TEST_ASSERT_EQUAL_UINT32(0, stats.faults);
    TEST_ASSERT_TRUE(stats.completed);
    TEST_ASSERT_FALSE(stats.holdForced);
    TEST_ASSERT_TRUE(fabsf(stats.finalError) <= 5.0F);
}

void test_hold_waits_for_lagging_kiln() {
    KilnModel kiln;
    HeatingProfile profile;
    strncpy(profile.name, "Fast ramp", sizeof(profile.name) - 1);
    // 1500 F/h is faster than this kiln can climb near the top, so the setpoint arrives first.
    addSegment(profile, "Up", HeatingSegmentType::Ramp, 1945.0F, 1500.0F, 10);
    const RunStats stats = runProfile(kiln, profile, 10.0F, 1000.0F);
    report("lagging kiln", stats);
    TEST_ASSERT_TRUE(stats.completed);
    TEST_ASSERT_FALSE(stats.holdForced);
    TEST_ASSERT_TRUE(fabsf(stats.finalError) <= 10.0F); // completed at temperature, not 400 F short
}

void test_kiln_that_tops_out_short_of_target_faults() {
    KilnModel kiln;
    kiln.fullPowerCeilingFahrenheit = 2240.0F; // cannot get within 10 F of 2280 F
    HeatingProfile profile;
    strncpy(profile.name, "Unreachable", sizeof(profile.name) - 1);
    addSegment(profile, "Up", HeatingSegmentType::Ramp, 2280.0F, 1800.0F, 30);
    const RunStats stats = runProfile(kiln, profile, 20.0F, 1000.0F);
    report("tops out short", stats);
    // Full power, well short of target, climbing under 10 F/h: a failed climb, not a silent short hold.
    TEST_ASSERT_TRUE((stats.faults & toMask(SafetyFault::HeatingIneffective)) != 0);
    TEST_ASSERT_FALSE(stats.completed);
}

void test_kiln_that_cannot_heat_trips_ineffective_heating() {
    KilnModel kiln;
    kiln.fullPowerRiseFahrenheitPerSecond = 0.0F; // elements dead
    kiln.fullPowerCeilingFahrenheit = 1000.0F;
    HeatingProfile profile;
    strncpy(profile.name, "Dead", sizeof(profile.name) - 1);
    addSegment(profile, "Up", HeatingSegmentType::Ramp, 1000.0F, 300.0F, 10);
    const RunStats stats = runProfile(kiln, profile, 2.0F);
    report("dead elements", stats);
    TEST_ASSERT_TRUE((stats.faults & toMask(SafetyFault::HeatingIneffective)) != 0);
}

void test_tuning_tolerates_three_times_slower_response() {
    KilnModel kiln;
    kiln.sensorLagSeconds = 180.0F;
    kiln.delaySteps = 90;
    HeatingProfile profile;
    strncpy(profile.name, "Sluggish", sizeof(profile.name) - 1);
    addSegment(profile, "Quartz", HeatingSegmentType::Ramp, 1000.0F, 300.0F, 60);
    addSegment(profile, "Top", HeatingSegmentType::Ramp, 1945.0F, 200.0F, 30);
    const RunStats stats = runProfile(kiln, profile, 12.0F);
    report("3x slower kiln", stats);
    TEST_ASSERT_EQUAL_UINT32(0, stats.faults);
    TEST_ASSERT_TRUE(stats.maxAbove <= 25.0F);
    TEST_ASSERT_TRUE(fabsf(stats.finalError) <= 5.0F);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_step_to_hold_has_small_overshoot);
    RUN_TEST(test_bisque_profile_tracks_ramps_and_holds);
    RUN_TEST(test_high_power_hold_near_top_does_not_trip_safety);
    RUN_TEST(test_hold_waits_for_lagging_kiln);
    RUN_TEST(test_kiln_that_tops_out_short_of_target_faults);
    RUN_TEST(test_kiln_that_cannot_heat_trips_ineffective_heating);
    RUN_TEST(test_tuning_tolerates_three_times_slower_response);
    return UNITY_END();
}
