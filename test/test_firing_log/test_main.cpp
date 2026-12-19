// Host unit tests for FiringLogSession (when firing logs open, sample, record events, close).
// Run with: wsl sh test/run_native_tests.sh   (or: pio test -e native)
#include <unity.h>
#include "FiringLogSession.h"

namespace {
constexpr uint32_t kSecond = 1000;
constexpr uint32_t kMinute = 60 * kSecond;
constexpr uint32_t kHour = 60 * kMinute;

FiringLogInputs idleAt(float fahrenheit) {
    FiringLogInputs inputs;
    inputs.controlTemperatureValid = true;
    inputs.controlTemperatureFahrenheit = fahrenheit;
    return inputs;
}

FiringLogInputs heatingAt(float fahrenheit, float power = 100.0F) {
    FiringLogInputs inputs = idleAt(fahrenheit);
    inputs.regulating = true;
    inputs.outputPercent = power;
    inputs.mode = 2;         // profile
    inputs.profileState = 1; // running
    return inputs;
}
}

void setUp() {}
void tearDown() {}

void test_no_session_while_idle() {
    FiringLogSession session;
    const FiringLogAction action = session.update(0, idleAt(70.0F));
    TEST_ASSERT_FALSE(action.openFile);
    TEST_ASSERT_FALSE(action.writeRow);
    TEST_ASSERT_FALSE(session.active());
}

void test_session_opens_when_heating_starts() {
    FiringLogSession session;
    session.update(0, idleAt(70.0F));
    const FiringLogAction action = session.update(kSecond, heatingAt(70.0F));
    TEST_ASSERT_TRUE(action.openFile);
    TEST_ASSERT_TRUE(action.writeRow);
    TEST_ASSERT_EQUAL(static_cast<int>(FiringLogEvent::Start), static_cast<int>(action.event));
    TEST_ASSERT_TRUE(session.active());
}

void test_manual_power_alone_opens_session() {
    FiringLogSession session;
    FiringLogInputs manual = idleAt(70.0F);
    manual.outputPercent = 25.0F;
    TEST_ASSERT_TRUE(session.update(0, manual).openFile);
}

void test_rows_every_sample_interval() {
    FiringLogSession session;
    session.update(0, heatingAt(70.0F));
    int rows = 0;
    for (uint32_t now = kSecond; now <= 60 * kSecond; now += kSecond) {
        if (session.update(now, heatingAt(70.0F + now / 1000.0F)).writeRow) ++rows;
    }
    TEST_ASSERT_EQUAL(6, rows); // one per 10 s
}

void test_events_write_immediately() {
    FiringLogSession session;
    session.update(0, heatingAt(500.0F));
    FiringLogInputs next = heatingAt(500.0F);
    next.segmentIndex = 1;
    FiringLogAction action = session.update(2 * kSecond, next);
    TEST_ASSERT_TRUE(action.writeRow);
    TEST_ASSERT_EQUAL(static_cast<int>(FiringLogEvent::SegmentChange), static_cast<int>(action.event));

    next.segmentPhase = 2;
    action = session.update(3 * kSecond, next);
    TEST_ASSERT_EQUAL(static_cast<int>(FiringLogEvent::PhaseChange), static_cast<int>(action.event));

    next.faults = 1;
    action = session.update(4 * kSecond, next);
    TEST_ASSERT_EQUAL(static_cast<int>(FiringLogEvent::Fault), static_cast<int>(action.event));

    next.faults = 0;
    action = session.update(5 * kSecond, next);
    TEST_ASSERT_EQUAL(static_cast<int>(FiringLogEvent::FaultsCleared), static_cast<int>(action.event));
}

void test_session_stays_open_through_cool_down() {
    FiringLogSession session;
    session.update(0, heatingAt(1900.0F));
    // Profile finished: idle but still hot, so keep logging the cool-down.
    FiringLogAction action = session.update(kHour, idleAt(1500.0F));
    TEST_ASSERT_FALSE(action.closeFile);
    action = session.update(5 * kHour, idleAt(400.0F));
    TEST_ASSERT_FALSE(action.closeFile);
    TEST_ASSERT_TRUE(session.active());
}

void test_session_closes_when_cool() {
    FiringLogSession session;
    session.update(0, heatingAt(1900.0F));
    session.update(kHour, idleAt(1500.0F));
    const FiringLogAction action = session.update(10 * kHour, idleAt(149.0F));
    TEST_ASSERT_TRUE(action.closeFile);
    TEST_ASSERT_TRUE(action.writeRow);
    TEST_ASSERT_EQUAL(static_cast<int>(FiringLogEvent::End), static_cast<int>(action.event));
    TEST_ASSERT_FALSE(session.active());
}

void test_session_closes_after_idle_tail_without_sensor() {
    FiringLogSession session;
    session.update(0, heatingAt(1000.0F));
    FiringLogInputs blind = idleAt(0.0F);
    blind.controlTemperatureValid = false;
    session.update(kSecond, blind);
    TEST_ASSERT_FALSE(session.update(23 * kHour, blind).closeFile);
    TEST_ASSERT_TRUE(session.update(24 * kHour + kSecond, blind).closeFile);
}

void test_reheating_during_tail_keeps_one_session() {
    FiringLogSession session;
    session.update(0, heatingAt(1000.0F));
    session.update(kHour, idleAt(900.0F));
    const FiringLogAction action = session.update(2 * kHour, heatingAt(800.0F));
    TEST_ASSERT_FALSE(action.openFile);
    TEST_ASSERT_TRUE(session.active());
    TEST_ASSERT_EQUAL_UINT32(2 * kHour, session.elapsedMs(2 * kHour));
}

void test_new_session_after_close() {
    FiringLogSession session;
    session.update(0, heatingAt(300.0F));
    session.update(kHour, idleAt(100.0F)); // closes
    TEST_ASSERT_FALSE(session.active());
    TEST_ASSERT_TRUE(session.update(2 * kHour, heatingAt(100.0F)).openFile);
    TEST_ASSERT_EQUAL_UINT32(0, session.elapsedMs(2 * kHour));
}

void test_end_row_carries_session_duration() {
    FiringLogSession session;
    TEST_ASSERT_EQUAL_UINT32(0, session.elapsedMs(5 * kSecond));
    session.update(0, heatingAt(90.0F));
    const FiringLogAction end = session.update(19 * kSecond, idleAt(90.0F));
    TEST_ASSERT_TRUE(end.closeFile);
    TEST_ASSERT_EQUAL_UINT32(19 * kSecond, session.elapsedMs(19 * kSecond));
}

void test_pause_near_room_temperature_keeps_session_open() {
    FiringLogSession session;
    session.update(0, heatingAt(90.0F));
    FiringLogInputs paused = idleAt(90.0F); // below the 150 F close threshold, output off
    paused.mode = 2;
    paused.profileState = 2;
    paused.profilePaused = true;
    TEST_ASSERT_FALSE(session.update(kSecond, paused).closeFile);
    TEST_ASSERT_FALSE(session.update(30 * kMinute, paused).closeFile);
    TEST_ASSERT_TRUE(session.active());
    const FiringLogAction resumed = session.update(31 * kMinute, heatingAt(90.0F));
    TEST_ASSERT_FALSE(resumed.openFile);
    TEST_ASSERT_TRUE(session.active());
}

void test_paused_profile_alone_does_not_open_session() {
    FiringLogSession session;
    FiringLogInputs paused = idleAt(90.0F);
    paused.profilePaused = true;
    TEST_ASSERT_FALSE(session.update(0, paused).openFile);
    TEST_ASSERT_FALSE(session.active());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_no_session_while_idle);
    RUN_TEST(test_session_opens_when_heating_starts);
    RUN_TEST(test_manual_power_alone_opens_session);
    RUN_TEST(test_rows_every_sample_interval);
    RUN_TEST(test_events_write_immediately);
    RUN_TEST(test_session_stays_open_through_cool_down);
    RUN_TEST(test_session_closes_when_cool);
    RUN_TEST(test_session_closes_after_idle_tail_without_sensor);
    RUN_TEST(test_reheating_during_tail_keeps_one_session);
    RUN_TEST(test_new_session_after_close);
    RUN_TEST(test_end_row_carries_session_duration);
    RUN_TEST(test_pause_near_room_temperature_keeps_session_open);
    RUN_TEST(test_paused_profile_alone_does_not_open_session);
    return UNITY_END();
}
