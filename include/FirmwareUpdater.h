#pragma once

#include <Arduino.h>
#include "FirmwareUpdatePolicy.h"
#include "KilnController.h"

// Installs controller firmware into the spare OTA slot and decides, after a restart, whether the new
// firmware is kept (see BootValidation). Transport-free: KilnWebServer feeds it uploaded data.
class FirmwareUpdater final {
public:
    explicit FirmwareUpdater(KilnController& kiln);

    void begin();
    // Call every loop. Marks a pending new firmware valid, or rolls it back (restarts) when it is unhealthy.
    void update(uint32_t nowMs, bool reachableOnNetwork);
    bool pendingVerification() const { return validation_.pending(); }
    const BootValidationConfig& trialConfig() const { return validation_.config(); }
    const char* runningSlot() const;

    // Why an update would be refused right now (None when allowed).
    FirmwareUpdateBlock blockReason() const;

    bool beginInstall(String& error);
    bool writeChunk(const uint8_t* data, size_t length, String& error);
    // Checks the image is controller firmware and makes it the boot image. Restart afterwards.
    bool finishInstall(String& error);
    void abortInstall();
    bool installing() const { return installing_; }
    size_t bytesWritten() const { return bytesWritten_; }
    const char* incomingVersion() const { return identity_.version(); } // valid once the image's identity was seen

    // The last update's outcome, kept across restarts (see FirmwareUpdateResult).
    FirmwareUpdateResult lastResult() const { return lastResult_; }
    const String& lastFromVersion() const { return lastFrom_; }
    const String& lastToVersion() const { return lastTo_; } // empty if the new firmware never started
    const String& lastFailureReason() const { return lastReason_; }

private:
    KilnController& kiln_;
    BootValidation validation_{false};
    FirmwareIdentityScanner identity_;
    bool installing_ = false;
    size_t bytesWritten_ = 0;

    void loadRecord();
    void saveRecord();
    FirmwareUpdateResult lastResult_ = FirmwareUpdateResult::None;
    String lastFrom_;
    String lastTo_;
    String lastReason_;
};
