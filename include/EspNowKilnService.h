#pragma once

#include <Arduino.h>
#include <esp_now.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "EspNowProtocol.h"
#include "KilnController.h"
#include "IHeatingProfileRepository.h"

// ESP-NOW link to the Kiln Remote.
//
// Threading: ESP-NOW callbacks run on the Wi-Fi task. They only copy packets into a queue
// (and latch an emergency-stop flag); all KilnController access happens in update(), which
// runs on the Arduino loop task alongside the web server and controller.
//
// Pairing: the first remote to pair becomes the master and is persisted in NVS. Only the
// master may send control commands. Stop and EmergencyStop are accepted from any sender.
// Clear the pairing with unpair() (exposed at POST /api/espnow/unpair).
// Receives the paired remote's replies during a firmware update (RemoteFw* messages).
class IRemoteFirmwareReplies {
public:
    virtual ~IRemoteFirmwareReplies() = default;
    virtual void onRemoteFirmwareReply(EspNowMessageType type, const uint8_t* payload, uint16_t length) = 0;
};

class EspNowKilnService final {
public:
    EspNowKilnService(KilnController& kiln, IHeatingProfileRepository& profiles, const char* kilnName = "Kiln #1 (Studio)");
    ~EspNowKilnService();

    bool begin();
    void update(uint32_t nowMs);
    bool isPaired() const;
    const uint8_t* pairedRemoteMac() const;
    String pairedRemoteMacString() const;
    bool remoteLinkActive(uint32_t nowMs) const;
    void unpair();

    // Sends to the paired remote; false if not paired or the radio refused it.
    bool sendToPairedRemote(EspNowMessageType type, const void* payload, uint16_t length);
    void setRemoteFirmwareReplies(IRemoteFirmwareReplies* replies) { remoteFirmwareReplies_ = replies; }
    // The paired remote's last status report (from its heartbeat). Unknown for remotes that send none.
    bool remoteStatusKnown() const { return remoteStatusKnown_; }
    // A heartbeat has arrived since start-up or pairing; until then remoteStatusKnown() means nothing.
    bool remoteHeartbeatSeen() const { return remoteHeartbeatSeen_; }
    const EspNowRemoteStatusPayload& remoteStatus() const { return remoteStatus_; }

private:
    struct RxPacket {
        uint8_t senderMac[6];
        uint16_t length;
        uint8_t data[250];
    };

    void enqueueReceivedPacket(const uint8_t* senderMac, const uint8_t* data, int dataLen);
    void handleReceivedPacket(const RxPacket& packet);
    void sendPacket(const uint8_t* destMac, EspNowMessageType msgType, const void* payload, uint16_t payloadLen);
    void handleDiscoveryPing(const uint8_t* senderMac, const EspNowDiscoveryPingPayload& ping);
    void handlePairRequest(const uint8_t* senderMac, const EspNowPairRequestPayload& pairReq);
    void handleHeartbeat(const uint8_t* senderMac, const uint8_t* payload, uint16_t length);
    void handleCommandAction(const uint8_t* senderMac, const EspNowCommandPayload& cmd);
    void handleEmergencyStop();
    void broadcastTelemetry(uint32_t nowMs);
    bool ensurePeerRegistered(const uint8_t* peerMac);
    bool isPairedRemote(const uint8_t* mac) const;
    void loadPairing();
    void savePairing();

    KilnController& kiln_;
    IHeatingProfileRepository& profiles_;
    char kilnName_[24] = {};
    uint8_t pairedRemoteMac_[6] = {};
    bool isPaired_ = false;
    uint32_t lastTelemetryMs_ = 0;
    uint32_t lastRemoteContactMs_ = 0;
    uint16_t txSequenceNumber_ = 0;
    bool initialized_ = false;
    QueueHandle_t rxQueue_ = nullptr;
    volatile bool emergencyStopPending_ = false;
    IRemoteFirmwareReplies* remoteFirmwareReplies_ = nullptr;
    bool remoteStatusKnown_ = false;
    bool remoteHeartbeatSeen_ = false;
    EspNowRemoteStatusPayload remoteStatus_ = {};

    static EspNowKilnService* instance_;
    static void onDataReceive(const uint8_t* macAddr, const uint8_t* data, int dataLen);
    static void onDataSend(const uint8_t* macAddr, esp_now_send_status_t status);
};
