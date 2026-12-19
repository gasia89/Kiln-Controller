#include <string.h>
#include <unity.h>

#include "FirmwareUpdatePolicy.h"

namespace {
FirmwareUpdateInputs idleAt(float fahrenheit) {
    FirmwareUpdateInputs inputs;
    inputs.temperatureValid = true;
    inputs.temperatureFahrenheit = fahrenheit;
    return inputs;
}

void assertBlock(FirmwareUpdateBlock expected, const FirmwareUpdateInputs& inputs) {
    TEST_ASSERT_EQUAL(static_cast<int>(expected), static_cast<int>(firmwareUpdateBlock(inputs)));
}

void feedString(FirmwareIdentityScanner& scanner, const char* text) {
    scanner.feed(reinterpret_cast<const uint8_t*>(text), strlen(text));
}
}

void setUp() {}
void tearDown() {}

// --- update gate ---

void test_idle_cool_kiln_may_update() {
    assertBlock(FirmwareUpdateBlock::None, idleAt(80.0F));
}

void test_each_active_state_blocks_update() {
    FirmwareUpdateInputs hold = idleAt(80.0F);
    hold.automaticHold = true;
    assertBlock(FirmwareUpdateBlock::AutomaticHold, hold);

    FirmwareUpdateInputs profile = idleAt(80.0F);
    profile.profileInProgress = true;
    assertBlock(FirmwareUpdateBlock::ProfileInProgress, profile);

    FirmwareUpdateInputs manual = idleAt(80.0F);
    manual.manualPowerOn = true;
    assertBlock(FirmwareUpdateBlock::ManualPower, manual);

    FirmwareUpdateInputs output = idleAt(80.0F);
    output.outputPercent = 0.5F;
    assertBlock(FirmwareUpdateBlock::OutputOn, output);
}

void test_hot_kiln_blocks_update() {
    assertBlock(FirmwareUpdateBlock::None, idleAt(149.9F));
    assertBlock(FirmwareUpdateBlock::KilnHot, idleAt(150.0F));
    assertBlock(FirmwareUpdateBlock::KilnHot, idleAt(1800.0F));
}

void test_failed_thermocouple_does_not_block_update() {
    FirmwareUpdateInputs blind = idleAt(2000.0F);
    blind.temperatureValid = false;
    assertBlock(FirmwareUpdateBlock::None, blind);
}

void test_every_block_has_a_message() {
    for (int b = 1; b <= static_cast<int>(FirmwareUpdateBlock::KilnHot); ++b) {
        TEST_ASSERT_TRUE(strlen(firmwareUpdateBlockMessage(static_cast<FirmwareUpdateBlock>(b))) > 0);
    }
}

// --- boot validation ---

void test_not_pending_never_acts() {
    BootValidation validation(false);
    TEST_ASSERT_EQUAL(static_cast<int>(BootValidationAction::None), static_cast<int>(validation.update(10UL * 60UL * 1000UL, false)));
}

void test_marks_valid_after_healthy_period_on_network() {
    BootValidation validation(true);
    TEST_ASSERT_EQUAL(static_cast<int>(BootValidationAction::None), static_cast<int>(validation.update(30000, true)));
    TEST_ASSERT_EQUAL(static_cast<int>(BootValidationAction::MarkValid), static_cast<int>(validation.update(60000, true)));
    TEST_ASSERT_FALSE(validation.pending());
    TEST_ASSERT_EQUAL(static_cast<int>(BootValidationAction::None), static_cast<int>(validation.update(61000, true)));
}

void test_waits_for_network_then_rolls_back_at_deadline() {
    BootValidation validation(true);
    TEST_ASSERT_EQUAL(static_cast<int>(BootValidationAction::None), static_cast<int>(validation.update(120000, false)));
    TEST_ASSERT_EQUAL(static_cast<int>(BootValidationAction::None), static_cast<int>(validation.update(299999, false)));
    TEST_ASSERT_EQUAL(static_cast<int>(BootValidationAction::RollBack), static_cast<int>(validation.update(300000, false)));
    TEST_ASSERT_EQUAL(static_cast<int>(BootValidationAction::None), static_cast<int>(validation.update(400000, true)));
}

void test_late_network_before_deadline_is_accepted() {
    BootValidation validation(true);
    validation.update(100000, false);
    TEST_ASSERT_EQUAL(static_cast<int>(BootValidationAction::MarkValid), static_cast<int>(validation.update(200000, true)));
}

// --- update result across restarts ---

void assertResult(FirmwareUpdateResult expected, FirmwareUpdateResult stored, bool pending) {
    TEST_ASSERT_EQUAL(static_cast<int>(expected), static_cast<int>(firmwareUpdateResultAtBoot(stored, pending)));
}

void test_new_firmware_booting_is_on_trial() {
    assertResult(FirmwareUpdateResult::OnTrial, FirmwareUpdateResult::Installing, true);
}

void test_old_firmware_back_after_install_means_rolled_back() {
    assertResult(FirmwareUpdateResult::RolledBack, FirmwareUpdateResult::Installing, false); // never reached trial
    assertResult(FirmwareUpdateResult::RolledBack, FirmwareUpdateResult::OnTrial, false);    // crashed or timed out on trial
}

void test_settled_results_are_kept() {
    assertResult(FirmwareUpdateResult::None, FirmwareUpdateResult::None, false);
    assertResult(FirmwareUpdateResult::Succeeded, FirmwareUpdateResult::Succeeded, false);
    assertResult(FirmwareUpdateResult::RolledBack, FirmwareUpdateResult::RolledBack, false);
}

// --- firmware identity ---

#define CONTROLLER_PREFIX "KILNMANAGER-CONTROLLER-FIRMWARE-IMAGE:"

void test_identity_found_with_version() {
    FirmwareIdentityScanner scanner(CONTROLLER_PREFIX);
    feedString(scanner, "\xE9junk...KILNMANAGER-CONTROLLER-FIRMWARE-IMAGE:0.6.0;...");
    TEST_ASSERT_TRUE(scanner.found());
    TEST_ASSERT_EQUAL_STRING("0.6.0", scanner.version());
}

void test_identity_split_across_one_byte_chunks() {
    FirmwareIdentityScanner scanner(CONTROLLER_PREFIX);
    const char* text = "xxKILNMANAGER-CONTROLLER-FIRMWARE-IMAGE:0.5.1-test;yy";
    for (size_t i = 0; text[i] != '\0'; ++i) {
        scanner.feed(reinterpret_cast<const uint8_t*>(text + i), 1);
    }
    TEST_ASSERT_TRUE(scanner.found());
    TEST_ASSERT_EQUAL_STRING("0.5.1-test", scanner.version());
}

void test_search_string_alone_is_not_an_identity() {
    // A binary that only looks for this prefix holds it followed by '\0'.
    FirmwareIdentityScanner scanner(CONTROLLER_PREFIX);
    const uint8_t image[] = "KILNMANAGER-CONTROLLER-FIRMWARE-IMAGE:\0more strings;";
    scanner.feed(image, sizeof(image));
    TEST_ASSERT_FALSE(scanner.found());
}

void test_other_device_identity_is_rejected() {
    FirmwareIdentityScanner scanner(CONTROLLER_PREFIX);
    feedString(scanner, "KILNMANAGER-REMOTE-FIRMWARE-IMAGE:0.2.0;");
    TEST_ASSERT_FALSE(scanner.found());
}

void test_empty_or_overlong_version_is_rejected_then_real_one_found() {
    FirmwareIdentityScanner scanner(CONTROLLER_PREFIX);
    feedString(scanner, "KILNMANAGER-CONTROLLER-FIRMWARE-IMAGE:;");
    feedString(scanner, "KILNMANAGER-CONTROLLER-FIRMWARE-IMAGE:123456789012345678901234567890;");
    TEST_ASSERT_FALSE(scanner.found());
    feedString(scanner, "KILNMANAGER-CONTROLLER-FIRMWARE-IMAGE:1.0;");
    TEST_ASSERT_TRUE(scanner.found());
    TEST_ASSERT_EQUAL_STRING("1.0", scanner.version());
}

void test_prefix_after_false_start() {
    FirmwareIdentityScanner scanner("abab:");
    feedString(scanner, "ababab:7;");
    TEST_ASSERT_TRUE(scanner.found());
    TEST_ASSERT_EQUAL_STRING("7", scanner.version());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_idle_cool_kiln_may_update);
    RUN_TEST(test_each_active_state_blocks_update);
    RUN_TEST(test_hot_kiln_blocks_update);
    RUN_TEST(test_failed_thermocouple_does_not_block_update);
    RUN_TEST(test_every_block_has_a_message);
    RUN_TEST(test_not_pending_never_acts);
    RUN_TEST(test_marks_valid_after_healthy_period_on_network);
    RUN_TEST(test_waits_for_network_then_rolls_back_at_deadline);
    RUN_TEST(test_late_network_before_deadline_is_accepted);
    RUN_TEST(test_new_firmware_booting_is_on_trial);
    RUN_TEST(test_old_firmware_back_after_install_means_rolled_back);
    RUN_TEST(test_settled_results_are_kept);
    RUN_TEST(test_identity_found_with_version);
    RUN_TEST(test_identity_split_across_one_byte_chunks);
    RUN_TEST(test_search_string_alone_is_not_an_identity);
    RUN_TEST(test_other_device_identity_is_rejected);
    RUN_TEST(test_empty_or_overlong_version_is_rejected_then_real_one_found);
    RUN_TEST(test_prefix_after_false_start);
    return UNITY_END();
}
