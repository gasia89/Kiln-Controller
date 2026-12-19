// Host unit tests for SafetyMonitor.
// Run with: wsl sh test/run_native_tests.sh   (or: pio test -e native, where unsigned .exe files may run)
#include <unity.h>
#include "SafetyMonitor.h"

namespace {
constexpr uint32_t kSecond = 1000;
constexpr uint32_t kMinute = 60 * kSecond;

TemperatureSample reading(float fahrenheit) {
    TemperatureSample sample;
    sample.valid = true;
    sample.fahrenheit = fahrenheit;
    sample.fault = ThermocoupleFaultReason::None;
    return sample;
}

TemperatureSample invalidReading() {
    TemperatureSample sample;
    sample.valid = false;
    sample.fault = ThermocoupleFaultReason::CrcError;
    return sample;
}

SafetyConfig testConfig() {
    SafetyConfig config;
    config.maxTemperatureFahrenheit = 2000.0F;
    config.overTemperatureClearMarginFahrenheit = 50.0F;
    config.expectedSensorCount = 1;
    config.sensorFaultLatchMs = 10 * kSecond;
    return config;
}

// Feed a constant single-sensor reading once per second for durationMs.
uint32_t run(SafetyMonitor& monitor, uint32_t startMs, uint32_t durationMs, const TemperatureSample& sample, float power) {
    uint32_t now = startMs;
    for (; now < startMs + durationMs; now += kSecond) {
        monitor.update(now, &sample, 1, power);
    }
    return now;
}
}

void setUp() {}
void tearDown() {}

void test_no_heating_before_first_valid_reading() {
    SafetyMonitor monitor(testConfig());
    TEST_ASSERT_FALSE(monitor.heatingPermitted());
}

void test_valid_reading_permits_heating() {
    SafetyMonitor monitor(testConfig());
    const TemperatureSample sample = reading(70.0F);
    monitor.update(0, &sample, 1, 0.0F);
    TEST_ASSERT_TRUE(monitor.heatingPermitted());
    TEST_ASSERT_EQUAL_UINT32(0, monitor.faults());
}

void test_transient_invalid_inhibits_without_latching() {
    SafetyMonitor monitor(testConfig());
    run(monitor, 0, 5 * kSecond, reading(500.0F), 100.0F);
    const uint32_t now = run(monitor, 5 * kSecond, 5 * kSecond, invalidReading(), 0.0F);
    TEST_ASSERT_FALSE(monitor.heatingPermitted());
    TEST_ASSERT_FALSE(monitor.hasFault(SafetyFault::SensorFailure));
    run(monitor, now, kSecond, reading(500.0F), 0.0F);
    TEST_ASSERT_TRUE(monitor.heatingPermitted());
}

void test_persistent_invalid_latches_sensor_failure() {
    SafetyMonitor monitor(testConfig());
    run(monitor, 0, 11 * kSecond, invalidReading(), 0.0F);
    TEST_ASSERT_TRUE(monitor.hasFault(SafetyFault::SensorFailure));
    // Recovery of the sensor alone does not re-enable heating.
    const TemperatureSample good = reading(70.0F);
    monitor.update(12 * kSecond, &good, 1, 0.0F);
    TEST_ASSERT_FALSE(monitor.heatingPermitted());
    TEST_ASSERT_EQUAL(static_cast<int>(SafetyClearResult::Cleared), static_cast<int>(monitor.clearFaults()));
    TEST_ASSERT_TRUE(monitor.heatingPermitted());
}

void test_missing_expected_sensor_is_unhealthy() {
    SafetyConfig config = testConfig();
    config.expectedSensorCount = 2;
    SafetyMonitor monitor(config);
    const TemperatureSample one = reading(70.0F);
    monitor.update(0, &one, 1, 0.0F);
    TEST_ASSERT_FALSE(monitor.sensorsHealthy());

    const TemperatureSample two[2] = {reading(70.0F), invalidReading()};
    monitor.update(kSecond, two, 2, 0.0F);
    TEST_ASSERT_FALSE(monitor.sensorsHealthy());

    const TemperatureSample both[2] = {reading(70.0F), reading(72.0F)};
    monitor.update(2 * kSecond, both, 2, 0.0F);
    TEST_ASSERT_TRUE(monitor.heatingPermitted());
}

void test_over_temperature_latches_and_needs_cooling_to_clear() {
    SafetyMonitor monitor(testConfig());
    const TemperatureSample hot = reading(2000.0F);
    monitor.update(0, &hot, 1, 0.0F);
    TEST_ASSERT_TRUE(monitor.hasFault(SafetyFault::OverTemperature));
    TEST_ASSERT_FALSE(monitor.heatingPermitted());

    const TemperatureSample warm = reading(1960.0F); // inside the 50 F clear margin
    monitor.update(kSecond, &warm, 1, 0.0F);
    TEST_ASSERT_EQUAL(static_cast<int>(SafetyClearResult::StillOverTemperature), static_cast<int>(monitor.clearFaults()));

    const TemperatureSample cooled = reading(1940.0F);
    monitor.update(2 * kSecond, &cooled, 1, 0.0F);
    TEST_ASSERT_EQUAL(static_cast<int>(SafetyClearResult::Cleared), static_cast<int>(monitor.clearFaults()));
}

void test_over_temperature_on_any_sensor_even_if_another_is_invalid() {
    SafetyConfig config = testConfig();
    config.expectedSensorCount = 2;
    SafetyMonitor monitor(config);
    const TemperatureSample samples[2] = {invalidReading(), reading(2100.0F)};
    monitor.update(0, samples, 2, 0.0F);
    TEST_ASSERT_TRUE(monitor.hasFault(SafetyFault::OverTemperature));
}

void test_clear_refused_while_sensors_unhealthy() {
    SafetyMonitor monitor(testConfig());
    monitor.latch(SafetyFault::AbnormalReset);
    const TemperatureSample bad = invalidReading();
    monitor.update(0, &bad, 1, 0.0F);
    TEST_ASSERT_EQUAL(static_cast<int>(SafetyClearResult::SensorsUnhealthy), static_cast<int>(monitor.clearFaults()));
}

void test_abnormal_reset_blocks_heating_until_cleared() {
    SafetyMonitor monitor(testConfig());
    monitor.latch(SafetyFault::AbnormalReset);
    const TemperatureSample sample = reading(70.0F);
    monitor.update(0, &sample, 1, 0.0F);
    TEST_ASSERT_FALSE(monitor.heatingPermitted());
    TEST_ASSERT_EQUAL(static_cast<int>(SafetyClearResult::Cleared), static_cast<int>(monitor.clearFaults()));
    TEST_ASSERT_TRUE(monitor.heatingPermitted());
    TEST_ASSERT_EQUAL(static_cast<int>(SafetyClearResult::NothingToClear), static_cast<int>(monitor.clearFaults()));
}

void test_uncommanded_heating_latches_on_fast_rise_with_output_off() {
    SafetyMonitor monitor(testConfig());
    // Output off and steady for the settle period.
    uint32_t now = run(monitor, 0, 11 * kMinute, reading(100.0F), 0.0F);
    TEST_ASSERT_EQUAL_UINT32(0, monitor.faults());
    // Then climbs 60 F over 10 minutes with the output still off.
    float temperature = 100.0F;
    for (int minute = 0; minute < 10; ++minute) {
        temperature += 6.0F;
        now = run(monitor, now, kMinute, reading(temperature), 0.0F);
    }
    TEST_ASSERT_TRUE(monitor.hasFault(SafetyFault::UncommandedHeating));
}

void test_uncommanded_heating_ignores_slow_ambient_drift() {
    SafetyMonitor monitor(testConfig());
    uint32_t now = run(monitor, 0, 11 * kMinute, reading(60.0F), 0.0F);
    // 30 F over 3 hours: well under 40 F per 15 minutes.
    float temperature = 60.0F;
    for (int minute = 0; minute < 180; ++minute) {
        temperature += 30.0F / 180.0F;
        now = run(monitor, now, kMinute, reading(temperature), 0.0F);
    }
    TEST_ASSERT_FALSE(monitor.hasFault(SafetyFault::UncommandedHeating));
}

void test_uncommanded_heating_ignores_overshoot_right_after_switch_off() {
    SafetyMonitor monitor(testConfig());
    uint32_t now = run(monitor, 0, kMinute, reading(1000.0F), 100.0F);
    // 45 F of thermal overshoot within the settle period after the output turns off.
    float temperature = 1000.0F;
    for (int minute = 0; minute < 5; ++minute) {
        temperature += 9.0F;
        now = run(monitor, now, kMinute, reading(temperature), 0.0F);
    }
    now = run(monitor, now, 30 * kMinute, reading(temperature), 0.0F);
    TEST_ASSERT_FALSE(monitor.hasFault(SafetyFault::UncommandedHeating));
}

void test_ineffective_heating_latches_without_rise() {
    SafetyMonitor monitor(testConfig());
    run(monitor, 0, 59 * kMinute, reading(1500.0F), 100.0F);
    TEST_ASSERT_FALSE(monitor.hasFault(SafetyFault::HeatingIneffective));
    run(monitor, 59 * kMinute, 2 * kMinute, reading(1500.0F), 100.0F);
    TEST_ASSERT_TRUE(monitor.hasFault(SafetyFault::HeatingIneffective));
}

void test_ineffective_heating_not_latched_while_climbing() {
    SafetyMonitor monitor(testConfig());
    uint32_t now = 0;
    float temperature = 500.0F;
    for (int minute = 0; minute < 90; ++minute) {
        temperature += 1.0F; // 60 F/hour
        now = run(monitor, now, kMinute, reading(temperature), 100.0F);
    }
    TEST_ASSERT_FALSE(monitor.hasFault(SafetyFault::HeatingIneffective));
}

void test_ineffective_window_resets_when_power_drops() {
    SafetyMonitor monitor(testConfig());
    uint32_t now = run(monitor, 0, 50 * kMinute, reading(1200.0F), 100.0F);
    now = run(monitor, now, kMinute, reading(1200.0F), 0.0F);
    run(monitor, now, 50 * kMinute, reading(1200.0F), 100.0F);
    TEST_ASSERT_FALSE(monitor.hasFault(SafetyFault::HeatingIneffective));
}

void test_target_limit() {
    SafetyMonitor monitor(testConfig());
    TEST_ASSERT_TRUE(monitor.targetAllowed(2000.0F));
    TEST_ASSERT_FALSE(monitor.targetAllowed(2000.1F));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_no_heating_before_first_valid_reading);
    RUN_TEST(test_valid_reading_permits_heating);
    RUN_TEST(test_transient_invalid_inhibits_without_latching);
    RUN_TEST(test_persistent_invalid_latches_sensor_failure);
    RUN_TEST(test_missing_expected_sensor_is_unhealthy);
    RUN_TEST(test_over_temperature_latches_and_needs_cooling_to_clear);
    RUN_TEST(test_over_temperature_on_any_sensor_even_if_another_is_invalid);
    RUN_TEST(test_clear_refused_while_sensors_unhealthy);
    RUN_TEST(test_abnormal_reset_blocks_heating_until_cleared);
    RUN_TEST(test_uncommanded_heating_latches_on_fast_rise_with_output_off);
    RUN_TEST(test_uncommanded_heating_ignores_slow_ambient_drift);
    RUN_TEST(test_uncommanded_heating_ignores_overshoot_right_after_switch_off);
    RUN_TEST(test_ineffective_heating_latches_without_rise);
    RUN_TEST(test_ineffective_heating_not_latched_while_climbing);
    RUN_TEST(test_ineffective_window_resets_when_power_drops);
    RUN_TEST(test_target_limit);
    return UNITY_END();
}
