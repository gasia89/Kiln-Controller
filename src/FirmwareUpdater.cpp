#include "FirmwareUpdater.h"

#include <Preferences.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include "DebugLog.h"
#include "FirmwareVersion.h"

// Tell the Arduino core not to accept a freshly installed image at boot; FirmwareUpdater decides once
// the controller has proved healthy (BootValidation). Declared weak, with C linkage, in esp32-hal-misc.c.
extern "C" bool verifyRollbackLater() {
    return true;
}

// This firmware's identity (see FirmwareIdentityScanner); uploads must carry the same prefix.
#define KILNMANAGER_CONTROLLER_FIRMWARE_PREFIX "KILNMANAGER-CONTROLLER-FIRMWARE-IMAGE:"
const char kControllerFirmwareIdentity[] = KILNMANAGER_CONTROLLER_FIRMWARE_PREFIX KILN_FIRMWARE_VERSION ";";

namespace {
constexpr char kRecordNamespace[] = "fwupdate";

// Why the bootloader went back to the previous firmware, from how the trial boot ended.
const char* rollbackCause(esp_reset_reason_t reason) {
    switch (reason) {
    case ESP_RST_PANIC: return "the new firmware crashed before it was confirmed working";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "the new firmware stopped responding before it was confirmed working";
    case ESP_RST_BROWNOUT: return "the power dipped before the new firmware was confirmed working";
    case ESP_RST_POWERON:
    case ESP_RST_EXT: return "the controller was reset or lost power before the new firmware was confirmed working";
    default: return "the new firmware restarted before it was confirmed working";
    }
}

bool runningImagePendingVerification() {
    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    return running != nullptr && esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
}
}

FirmwareUpdater::FirmwareUpdater(KilnController& kiln) : kiln_(kiln), identity_(KILNMANAGER_CONTROLLER_FIRMWARE_PREFIX) {}

void FirmwareUpdater::begin() {
    const bool pending = runningImagePendingVerification();
    validation_ = BootValidation(pending);

    loadRecord();
    const FirmwareUpdateResult stored = lastResult_;
    lastResult_ = firmwareUpdateResultAtBoot(stored, pending);
    if (pending) {
        lastTo_ = KILN_FIRMWARE_VERSION;
        lastReason_ = "";
    } else if (lastResult_ == FirmwareUpdateResult::RolledBack && stored != FirmwareUpdateResult::RolledBack) {
        if (lastReason_.length() == 0) {
            lastReason_ = rollbackCause(esp_reset_reason()); // the trial deadline records its own reason
        }
        debugLog.print("FirmwareUpdater: update to ");
        debugLog.print(lastTo_.length() > 0 ? lastTo_ : String("the new firmware"));
        debugLog.print(" failed (");
        debugLog.print(lastReason_);
        debugLog.println("); back on this firmware.");
    }
    if (lastResult_ != stored || pending) {
        saveRecord();
    }

    debugLog.print("Firmware ");
    debugLog.print(KILN_FIRMWARE_VERSION);
    debugLog.print(" running from ");
    debugLog.print(runningSlot());
    debugLog.println(pending ? " (new: on trial until healthy)" : "");
    // Keep the identity in the image; uploads are checked for it (see FirmwareIdentityScanner).
    debugLog.print("Firmware identity: ");
    debugLog.println(kControllerFirmwareIdentity);
}

void FirmwareUpdater::update(uint32_t nowMs, bool reachableOnNetwork) {
    switch (validation_.update(nowMs, reachableOnNetwork)) {
    case BootValidationAction::None:
        break;
    case BootValidationAction::MarkValid:
        esp_ota_mark_app_valid_cancel_rollback();
        lastResult_ = FirmwareUpdateResult::Succeeded;
        saveRecord();
        debugLog.println("FirmwareUpdater: new firmware healthy; kept.");
        break;
    case BootValidationAction::RollBack:
        debugLog.println("FirmwareUpdater: new firmware not reachable on Wi-Fi in time; rolling back.");
        lastReason_ = "the new firmware did not reconnect to Wi-Fi within 5 minutes";
        saveRecord(); // result stays OnTrial; the previous firmware reports it as rolled back
        delay(200); // let the log line out
        debugLog.flush();
        esp_ota_mark_app_invalid_rollback_and_reboot(); // does not return on success
        break;
    }
}

const char* FirmwareUpdater::runningSlot() const {
    const esp_partition_t* running = esp_ota_get_running_partition();
    return running != nullptr ? running->label : "?";
}

FirmwareUpdateBlock FirmwareUpdater::blockReason() const {
    FirmwareUpdateInputs inputs;
    const KilnController::Mode mode = kiln_.mode();
    const HeatingProfileRunState profileState = kiln_.profileState();
    inputs.automaticHold = mode == KilnController::Mode::Automatic;
    inputs.profileInProgress = mode == KilnController::Mode::Profile &&
                               (profileState == HeatingProfileRunState::Running || profileState == HeatingProfileRunState::Paused);
    inputs.manualPowerOn = mode == KilnController::Mode::Manual && kiln_.manualEnabled();
    inputs.outputPercent = kiln_.outputPercent();
    inputs.temperatureValid = kiln_.controlTemperature(inputs.temperatureFahrenheit);
    return firmwareUpdateBlock(inputs);
}

bool FirmwareUpdater::beginInstall(String& error) {
    if (installing_) {
        abortInstall();
    }
    const FirmwareUpdateBlock block = blockReason();
    if (block != FirmwareUpdateBlock::None) {
        error = firmwareUpdateBlockMessage(block);
        return false;
    }
    if (pendingVerification()) {
        error = "The current firmware is still on trial. Wait a minute, then try again.";
        return false;
    }
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
        error = String("Could not start the update: ") + Update.errorString();
        return false;
    }
    identity_.reset();
    bytesWritten_ = 0;
    installing_ = true;
    debugLog.println("FirmwareUpdater: receiving firmware...");
    return true;
}

bool FirmwareUpdater::writeChunk(const uint8_t* data, size_t length, String& error) {
    if (!installing_) {
        error = "No update in progress.";
        return false;
    }
    identity_.feed(data, length);
    if (Update.write(const_cast<uint8_t*>(data), length) != length) {
        error = String("Writing the firmware failed: ") + Update.errorString();
        abortInstall();
        return false;
    }
    bytesWritten_ += length;
    return true;
}

bool FirmwareUpdater::finishInstall(String& error) {
    if (!installing_) {
        error = "No update in progress.";
        return false;
    }
    if (!identity_.found()) {
        error = "This file is not KilnManager controller firmware. Nothing was changed.";
        abortInstall();
        return false;
    }
    if (!Update.end(true)) {
        error = String("The firmware did not verify: ") + Update.errorString();
        abortInstall();
        return false;
    }
    installing_ = false;
    lastResult_ = FirmwareUpdateResult::Installing;
    lastFrom_ = KILN_FIRMWARE_VERSION;
    lastTo_ = "";
    lastReason_ = "";
    saveRecord();
    debugLog.print("FirmwareUpdater: installed ");
    debugLog.print(String(static_cast<unsigned long>(bytesWritten_)));
    debugLog.println(" bytes; restarting into it.");
    return true;
}

void FirmwareUpdater::abortInstall() {
    if (installing_) {
        Update.abort();
        installing_ = false;
        debugLog.println("FirmwareUpdater: update abandoned; current firmware unchanged.");
    }
}

void FirmwareUpdater::loadRecord() {
    Preferences prefs;
    if (!prefs.begin(kRecordNamespace, true)) {
        return; // nothing recorded yet
    }
    const uint8_t result = prefs.getUChar("result", 0);
    lastResult_ = result <= static_cast<uint8_t>(FirmwareUpdateResult::RolledBack) ? static_cast<FirmwareUpdateResult>(result)
                                                                                    : FirmwareUpdateResult::None;
    lastFrom_ = prefs.getString("from", "");
    lastTo_ = prefs.getString("to", "");
    lastReason_ = prefs.getString("reason", "");
    prefs.end();
}

void FirmwareUpdater::saveRecord() {
    Preferences prefs;
    if (!prefs.begin(kRecordNamespace, false)) {
        return;
    }
    prefs.putUChar("result", static_cast<uint8_t>(lastResult_));
    prefs.putString("from", lastFrom_);
    prefs.putString("to", lastTo_);
    prefs.putString("reason", lastReason_);
    prefs.end();
}
