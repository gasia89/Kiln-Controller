// Host unit tests for PidController, the control-sensor policy, and the executor setpoint.
// Run with: wsl sh test/run_native_tests.sh   (or: pio test -e native)
#include <math.h>
#include <string.h>
#include <unity.h>
#include "ControlTemperature.h"
#include "HeatingProfileExecutor.h"
#include "PidController.h"

namespace {
constexpr uint32_t kSample = 2000;

PidConfig piOnly() {
    PidConfig config;
    config.kp = 4.0F;
    config.integralTimeSeconds = 900.0F;
    config.derivativeTimeSeconds = 0.0F;
    config.sampleMs = kSample;
    return config;
}

TemperatureSample reading(float fahrenheit, bool valid = true) {
    TemperatureSample sample;
    sample.valid = valid;
    sample.fahrenheit = fahrenheit;
    sample.fault = valid ? ThermocoupleFaultReason::None : ThermocoupleFaultReason::Disconnected;
    return sample;
}

void addSegment(HeatingProfile& profile, const char* name, HeatingSegmentType type, float target, float rate, uint32_t holdMinutes) {
    HeatingSegment& segment = profile.segments[profile.segmentCount++];
    strncpy(segment.name, name, sizeof(segment.name) - 1);
    segment.type = type;
    segment.targetFahrenheit = target;
    segment.rateFahrenheitPerHour = rate;
    segment.durationMinutes = holdMinutes;
}
}

void setUp() {}
void tearDown() {}

// ---------------- PidController ----------------

void test_first_update_is_proportional_only() {
    PidController pid(piOnly());
    TEST_ASSERT_FLOAT_WITHIN(0.01F, 40.0F, pid.update(0, 110.0F, 100.0F));
    TEST_ASSERT_FLOAT_WITHIN(0.01F, 0.0F, pid.integralTerm());
}

void test_output_held_between_samples() {
    PidController pid(piOnly());
    const float first = pid.update(0, 110.0F, 100.0F);
    TEST_ASSERT_FLOAT_WITHIN(0.01F, first, pid.update(kSample - 1, 200.0F, 100.0F));
}

void test_output_is_clamped() {
    PidController pid(piOnly());
    TEST_ASSERT_FLOAT_WITHIN(0.01F, 100.0F, pid.update(0, 1000.0F, 70.0F));
    PidController cooling(piOnly());
    TEST_ASSERT_FLOAT_WITHIN(0.01F, 0.0F, cooling.update(0, 500.0F, 1000.0F));
}

void test_integral_removes_steady_state_error() {
    PidController pid(piOnly());
    // Constant 2 F error for 15 minutes: Ti = 900 s, so the integral should reach about kp * error.
    uint32_t now = 0;
    for (; now <= 900000; now += kSample) {
        pid.update(now, 1002.0F, 1000.0F);
    }
    TEST_ASSERT_FLOAT_WITHIN(0.3F, 8.0F, pid.integralTerm());
}

void test_no_windup_while_saturated() {
    PidController pid(piOnly());
    uint32_t now = 0;
    // An hour far below setpoint at full power.
    for (; now <= 3600000; now += kSample) {
        TEST_ASSERT_FLOAT_WITHIN(0.01F, 100.0F, pid.update(now, 1000.0F, 300.0F));
    }
    TEST_ASSERT_TRUE(pid.integralTerm() < 1.0F);
    // As soon as the kiln is above setpoint the output must fall to zero, not coast on a wound-up integral.
    now += kSample;
    TEST_ASSERT_FLOAT_WITHIN(0.01F, 0.0F, pid.update(now, 1000.0F, 1005.0F));
}

void test_setpoint_jump_does_not_kick_derivative() {
    PidConfig config = piOnly();
    config.derivativeTimeSeconds = 60.0F;
    config.derivativeFilterSeconds = 0.0F;
    PidController pid(config);
    pid.update(0, 1000.0F, 1000.0F);
    pid.update(kSample, 1000.0F, 1000.0F);
    pid.update(2 * kSample, 1200.0F, 1000.0F); // new hold target
    TEST_ASSERT_FLOAT_WITHIN(0.01F, 0.0F, pid.derivativeTerm());
}

void test_derivative_opposes_rapid_rise() {
    PidConfig config = piOnly();
    config.derivativeTimeSeconds = 60.0F;
    config.derivativeFilterSeconds = 0.0F;
    PidController pid(config);
    pid.update(0, 1000.0F, 990.0F);
    pid.update(kSample, 1000.0F, 994.0F); // closing at 2 F/s
    TEST_ASSERT_TRUE(pid.derivativeTerm() < 0.0F);
}

void test_non_finite_input_resets() {
    PidController pid(piOnly());
    pid.update(0, 1000.0F, 990.0F);
    TEST_ASSERT_FLOAT_WITHIN(0.01F, 0.0F, pid.update(kSample, NAN, 990.0F));
    TEST_ASSERT_FLOAT_WITHIN(0.01F, 0.0F, pid.integralTerm());
}

// ---------------- Control-sensor policy ----------------

void test_policy_hottest_and_average() {
    const TemperatureSample samples[2] = {reading(1000.0F), reading(980.0F)};
    float value = 0.0F;
    TEST_ASSERT_TRUE(selectControlTemperature(samples, 2, ControlSensorPolicy::Hottest, value));
    TEST_ASSERT_FLOAT_WITHIN(0.01F, 1000.0F, value);
    TEST_ASSERT_TRUE(selectControlTemperature(samples, 2, ControlSensorPolicy::Average, value));
    TEST_ASSERT_FLOAT_WITHIN(0.01F, 990.0F, value);
}

void test_policy_ignores_invalid_and_reports_none() {
    const TemperatureSample samples[2] = {reading(5000.0F, false), reading(700.0F)};
    float value = 0.0F;
    TEST_ASSERT_TRUE(selectControlTemperature(samples, 2, ControlSensorPolicy::Hottest, value));
    TEST_ASSERT_FLOAT_WITHIN(0.01F, 700.0F, value);
    const TemperatureSample none[1] = {reading(0.0F, false)};
    TEST_ASSERT_FALSE(selectControlTemperature(none, 1, ControlSensorPolicy::Average, value));
}

// ---------------- Executor setpoint ----------------

void test_ramp_setpoint_moves_at_rate() {
    HeatingProfile profile;
    strncpy(profile.name, "Ramp", sizeof(profile.name) - 1);
    addSegment(profile, "Up", HeatingSegmentType::Ramp, 1000.0F, 300.0F, 30);
    HeatingProfileExecutor executor;
    TEST_ASSERT_TRUE(executor.start(profile, 100.0F, 0));
    TEST_ASSERT_FLOAT_WITHIN(0.1F, 100.0F, executor.setpointFahrenheit(0));
    TEST_ASSERT_FLOAT_WITHIN(0.1F, 400.0F, executor.setpointFahrenheit(3600000));      // 1 h at 300 F/h
    TEST_ASSERT_FLOAT_WITHIN(0.1F, 1000.0F, executor.setpointFahrenheit(3 * 3600000));  // ramp done, holding
    TEST_ASSERT_FLOAT_WITHIN(0.1F, 1000.0F, executor.targetFahrenheit());
}

void test_cooling_setpoint_moves_down() {
    HeatingProfile profile;
    strncpy(profile.name, "Cool", sizeof(profile.name) - 1);
    addSegment(profile, "Down", HeatingSegmentType::Cooling, 1500.0F, 150.0F, 0);
    HeatingProfileExecutor executor;
    TEST_ASSERT_TRUE(executor.start(profile, 1800.0F, 0));
    TEST_ASSERT_FLOAT_WITHIN(0.1F, 1650.0F, executor.setpointFahrenheit(3600000));
}

void test_setpoint_frozen_while_paused() {
    HeatingProfile profile;
    strncpy(profile.name, "Pause", sizeof(profile.name) - 1);
    addSegment(profile, "Up", HeatingSegmentType::Ramp, 1000.0F, 360.0F, 10);
    HeatingProfileExecutor executor;
    TEST_ASSERT_TRUE(executor.start(profile, 100.0F, 0));
    executor.pause(600000); // 10 min: setpoint 160 F
    TEST_ASSERT_FLOAT_WITHIN(0.1F, 160.0F, executor.setpointFahrenheit(7200000));
    executor.resume(7200000);
    TEST_ASSERT_FLOAT_WITHIN(0.1F, 166.0F, executor.setpointFahrenheit(7260000));
}

void test_hold_waits_until_within_band() {
    HeatingProfile profile;
    strncpy(profile.name, "Guaranteed", sizeof(profile.name) - 1);
    addSegment(profile, "Up", HeatingSegmentType::Ramp, 400.0F, 300.0F, 30); // 1 h ramp, 30 min hold
    HeatingProfileExecutor executor;
    TEST_ASSERT_TRUE(executor.start(profile, 100.0F, 0));
    const uint32_t hour = 3600000;
    executor.update(hour, 300.0F, true); // setpoint arrived, kiln 100 F short
    TEST_ASSERT_EQUAL(static_cast<int>(SegmentPhase::WaitingForTemperature), static_cast<int>(executor.phase(hour)));
    executor.update(hour + 600000, 380.0F, true); // still 20 F short
    TEST_ASSERT_EQUAL(static_cast<int>(SegmentPhase::WaitingForTemperature), static_cast<int>(executor.phase(hour + 600000)));
    executor.update(2 * hour, 392.0F, true); // within 10 F: hold starts
    TEST_ASSERT_EQUAL(static_cast<int>(SegmentPhase::Holding), static_cast<int>(executor.phase(2 * hour)));
    executor.update(2 * hour + 29 * 60000, 400.0F, true);
    TEST_ASSERT_EQUAL(static_cast<int>(HeatingProfileRunState::Running), static_cast<int>(executor.state()));
    executor.update(2 * hour + 30 * 60000, 400.0F, true);
    TEST_ASSERT_EQUAL(static_cast<int>(HeatingProfileRunState::Completed), static_cast<int>(executor.state()));
    TEST_ASSERT_FALSE(executor.holdStartedWithoutReachingTarget());
}

void test_cooling_hold_waits_for_kiln_to_come_down() {
    HeatingProfile profile;
    strncpy(profile.name, "Cool", sizeof(profile.name) - 1);
    addSegment(profile, "Down", HeatingSegmentType::Cooling, 1500.0F, 300.0F, 0); // 1 h ramp down, no hold
    HeatingProfileExecutor executor;
    TEST_ASSERT_TRUE(executor.start(profile, 1800.0F, 0));
    executor.update(3600000, 1600.0F, true);
    TEST_ASSERT_EQUAL(static_cast<int>(HeatingProfileRunState::Running), static_cast<int>(executor.state()));
    executor.update(4000000, 1509.0F, true);
    TEST_ASSERT_EQUAL(static_cast<int>(HeatingProfileRunState::Completed), static_cast<int>(executor.state()));
}

void test_stalled_wait_starts_hold_anyway() {
    HeatingProfile profile;
    strncpy(profile.name, "Stall", sizeof(profile.name) - 1);
    addSegment(profile, "Up", HeatingSegmentType::Ramp, 400.0F, 300.0F, 5);
    HeatingProfileExecutor executor;
    TEST_ASSERT_TRUE(executor.start(profile, 100.0F, 0));
    uint32_t now = 3600000;
    executor.update(now, 350.0F, true);
    now += 29 * 60000;
    executor.update(now, 350.5F, true); // not real progress
    TEST_ASSERT_FALSE(executor.holdStartedWithoutReachingTarget());
    now += 60000;
    executor.update(now, 350.5F, true); // 30 min without getting 1 F closer
    TEST_ASSERT_TRUE(executor.holdStartedWithoutReachingTarget());
    executor.update(now + 5 * 60000, 350.0F, true);
    TEST_ASSERT_EQUAL(static_cast<int>(HeatingProfileRunState::Completed), static_cast<int>(executor.state()));
}

void test_wait_does_not_advance_without_measurement() {
    HeatingProfile profile;
    strncpy(profile.name, "Blind", sizeof(profile.name) - 1);
    addSegment(profile, "Up", HeatingSegmentType::Ramp, 400.0F, 300.0F, 1);
    HeatingProfileExecutor executor;
    TEST_ASSERT_TRUE(executor.start(profile, 100.0F, 0));
    executor.update(10 * 3600000UL, 0.0F, false);
    TEST_ASSERT_EQUAL(static_cast<int>(SegmentPhase::WaitingForTemperature), static_cast<int>(executor.phase(10 * 3600000UL)));
}

void test_pause_is_excluded_from_elapsed_time() {
    HeatingProfile profile;
    strncpy(profile.name, "Elapsed", sizeof(profile.name) - 1);
    addSegment(profile, "Up", HeatingSegmentType::Ramp, 1000.0F, 100.0F, 10);
    HeatingProfileExecutor executor;
    TEST_ASSERT_TRUE(executor.start(profile, 100.0F, 0));
    executor.pause(10 * 60000);
    TEST_ASSERT_EQUAL_UINT32(600, executor.elapsedSeconds(60 * 60000));
    executor.resume(70 * 60000);
    TEST_ASSERT_EQUAL_UINT32(20 * 60, executor.elapsedSeconds(80 * 60000));
    TEST_ASSERT_EQUAL_UINT32(20 * 60, executor.segmentElapsedSeconds(80 * 60000));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_first_update_is_proportional_only);
    RUN_TEST(test_output_held_between_samples);
    RUN_TEST(test_output_is_clamped);
    RUN_TEST(test_integral_removes_steady_state_error);
    RUN_TEST(test_no_windup_while_saturated);
    RUN_TEST(test_setpoint_jump_does_not_kick_derivative);
    RUN_TEST(test_derivative_opposes_rapid_rise);
    RUN_TEST(test_non_finite_input_resets);
    RUN_TEST(test_policy_hottest_and_average);
    RUN_TEST(test_policy_ignores_invalid_and_reports_none);
    RUN_TEST(test_ramp_setpoint_moves_at_rate);
    RUN_TEST(test_cooling_setpoint_moves_down);
    RUN_TEST(test_setpoint_frozen_while_paused);
    RUN_TEST(test_hold_waits_until_within_band);
    RUN_TEST(test_cooling_hold_waits_for_kiln_to_come_down);
    RUN_TEST(test_stalled_wait_starts_hold_anyway);
    RUN_TEST(test_wait_does_not_advance_without_measurement);
    RUN_TEST(test_pause_is_excluded_from_elapsed_time);
    return UNITY_END();
}
