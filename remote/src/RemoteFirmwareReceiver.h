#pragma once

#include <Arduino.h>
#include <esp_ota_ops.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "EspNowProtocol.h"
#include "FirmwareTransfer.h"
#include "FirmwareUpdatePolicy.h"

// Receives firmware from the paired kiln over ESP-NOW and installs it into the spare app slot, then runs the
// new firmware on trial: it is kept once it has been talking to the kiln for a while, and rolled back if it
// crashes, is reset, or cannot reach the kiln. The transfer rules are shared with the controller
// (FirmwareTransfer.h); this class adds the radio queue, the flash writes, and the trial bookkeeping.
// New remote firmware is kept once it has run 30 s and is hearing its kiln; rolled back after 3 min without.
inline BootValidationConfig remoteTrialConfig() {
    BootValidationConfig config;
    config.healthyAfterMs = 30UL * 1000UL;
    config.deadlineMs = 3UL * 60UL * 1000UL;
    return config;
}

class RemoteFirmwareReceiver final {
public:
    using SendFn = void (*)(const uint8_t* destMac, EspNowMessageType type, const void* payload, uint16_t length);

    void begin(SendFn send);

    // ESP-NOW receive callback (Wi-Fi task): takes RemoteFw* messages into a queue. True if it took the packet.
    bool takeFromCallback(const uint8_t* senderMac, const uint8_t* data, int length);

    // Loop task. pairedKilnMac: the kiln this remote is paired with (nullptr if none); offers from anyone else
    // are refused. kilnLinkHealthy: that kiln is being heard (decides the trial).
    void update(uint32_t nowMs, const uint8_t* pairedKilnMac, bool kilnLinkHealthy);

    bool receiving() const { return transfer_.active() && !transfer_.finished(); }
    bool installing() const { return restartAtMs_ != 0; } // installed; restarting shortly
    uint8_t progressPercent() const { return transfer_.progressPercent(); }
    const char* offeredVersion() const { return offeredVersion_; }
    bool trialPending() const { return validation_.pending(); } // new firmware must hear the kiln: stay awake

    void fillStatus(EspNowRemoteStatusPayload& status, uint32_t nowMs) const;

private:
    struct Inbox {
        uint8_t mac[6];
        uint16_t length;
        uint8_t data[250];
    };

    void handle(const Inbox& message, uint32_t nowMs, const uint8_t* pairedKilnMac);
    void reply(const uint8_t* mac, EspNowMessageType type, const void* payload, uint16_t length);
    void abandonTransfer(const char* why);
    void loadRecord();
    void saveRecord();

    SendFn send_ = nullptr;
    QueueHandle_t queue_ = nullptr;
    FirmwareTransferReceiver transfer_;
    esp_ota_handle_t otaHandle_ = 0;
    const esp_partition_t* otaPartition_ = nullptr;
    char offeredVersion_[24] = {};
    uint8_t kilnMac_[6] = {};
    uint32_t lastMessageMs_ = 0;
    uint32_t restartAtMs_ = 0;
    uint32_t resultResendMs_ = 0;
    uint8_t resultResends_ = 0;
    EspNowRemoteFwResultPayload lastResult_ = {};

    BootValidation validation_{false, remoteTrialConfig()};
    FirmwareUpdateResult result_ = FirmwareUpdateResult::None;
    RemoteUpdateFailure failure_ = RemoteUpdateFailure::None;
    String from_;
    String to_;
};
