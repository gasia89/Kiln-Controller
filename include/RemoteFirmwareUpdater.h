#pragma once

#include <Arduino.h>
#include <FS.h>
#include "EspNowKilnService.h"
#include "FirmwareTransfer.h"
#include "FirmwareUpdater.h"

// Updates the paired remote's firmware. The image is uploaded to the controller (web page), checked for the
// remote's identity, and kept on the SD card; then it is sent to the remote over ESP-NOW chunk by chunk
// (FirmwareTransferSender). The remote installs it, restarts, and reports its version and trial state in its
// heartbeat, which the page follows. Runs from loop(): it never blocks the control loop.
//
// Same gate as controller updates (kiln idle and cool): the remote, and its E-stop, are unavailable while it
// installs, and storing the image blocks the loop for a few seconds.
class RemoteFirmwareUpdater final : public IRemoteFirmwareReplies {
public:
    enum class Phase : uint8_t { Idle = 0, Sending, Installed, Failed };

    RemoteFirmwareUpdater(EspNowKilnService& espNow, FirmwareUpdater& controllerUpdater);

    void begin(fs::FS& fs, const char* directory = "/firmware");
    void update(uint32_t nowMs);
    bool storageAvailable() const { return fs_ != nullptr; }

    // Storing an uploaded image (called chunk by chunk from the web server).
    bool beginStage(String& error);
    bool writeStage(const uint8_t* data, size_t length, String& error);
    bool finishStage(String& error);
    void abortStage();

    bool startSend(uint32_t nowMs, String& error);
    void cancel();

    void onRemoteFirmwareReply(EspNowMessageType type, const uint8_t* payload, uint16_t length) override;

    // For /api/remote-firmware/status.
    String statusJson(uint32_t nowMs);

private:
    String path(const char* name) const;
    void loadStagedInfo();
    void sendCurrent(const FirmwareTransferSend& send);
    String sendBlockReason(uint32_t nowMs);

    EspNowKilnService& espNow_;
    FirmwareUpdater& controllerUpdater_;
    fs::FS* fs_ = nullptr;
    String directory_;

    // Staged image
    bool staged_ = false;
    String stagedVersion_;
    uint32_t stagedSize_ = 0;
    File stageFile_;
    FirmwareIdentityScanner stageIdentity_{KILNMANAGER_REMOTE_FIRMWARE_PREFIX};
    uint32_t stageBytes_ = 0;

    // Transfer
    FirmwareTransferSender sender_;
    File sendFile_;
    Phase phase_ = Phase::Idle;
    String sendingVersion_;
    String failure_;
    uint32_t installedAtMs_ = 0;
};
