#include "EspNowKilnService.h"
#include "DebugMode.h"
#include "SdTiming.h"
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <string.h>
#include "DebugLog.h"

EspNowKilnService* EspNowKilnService::instance_ = nullptr;

namespace {
const uint8_t kBroadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// The channel the radio is on (follows the router's channel in station mode); 0 if unknown.
uint8_t currentWifiChannel() {
    uint8_t primary = 0;
    wifi_second_chan_t secondary = WIFI_SECOND_CHAN_NONE;
    return esp_wifi_get_channel(&primary, &secondary) == ESP_OK ? primary : 0;
}
constexpr UBaseType_t kRxQueueDepth = 8;
constexpr const char* kPrefsNamespace = "espnow";
constexpr const char* kPrefsRemoteMacKey = "remoteMac";

float celsiusToFahrenheit(float celsius) {
    return (celsius * 9.0F / 5.0F) + 32.0F;
}

float fahrenheitToCelsius(float fahrenheit) {
    return (fahrenheit - 32.0F) * 5.0F / 9.0F;
}

String macToString(const uint8_t* mac) {
    char buffer[18];
    snprintf(buffer, sizeof(buffer), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return String(buffer);
}

void sendFailedAck(EspNowCommandAckPayload& ack, CommandError error) {
    ack.success = 0;
    ack.errorCode = static_cast<uint8_t>(error);
}
}

EspNowKilnService::EspNowKilnService(KilnController& kiln, IHeatingProfileRepository& profiles, const char* kilnName)
    : kiln_(kiln), profiles_(profiles) {
    if (kilnName != nullptr) {
        strncpy(kilnName_, kilnName, sizeof(kilnName_) - 1);
        kilnName_[sizeof(kilnName_) - 1] = '\0';
    } else {
        strncpy(kilnName_, "Kiln #1", sizeof(kilnName_) - 1);
    }
    instance_ = this;
}

EspNowKilnService::~EspNowKilnService() {
    if (instance_ == this) {
        instance_ = nullptr;
    }
}

void EspNowKilnService::onDataReceive(const uint8_t* macAddr, const uint8_t* data, int dataLen) {
    if (instance_ != nullptr) {
        instance_->enqueueReceivedPacket(macAddr, data, dataLen);
    }
}

void EspNowKilnService::onDataSend(const uint8_t* macAddr, esp_now_send_status_t status) {
    // Send completion is not used yet.
}

// Runs on the Wi-Fi task: copy only, never touch the controller here.
void EspNowKilnService::enqueueReceivedPacket(const uint8_t* senderMac, const uint8_t* data, int dataLen) {
    if (senderMac == nullptr || data == nullptr || dataLen < static_cast<int>(sizeof(EspNowPacketHeader)) ||
        dataLen > static_cast<int>(sizeof(RxPacket::data))) {
        return;
    }

    const auto* header = reinterpret_cast<const EspNowPacketHeader*>(data);
    if (header->magic[0] == kEspNowMagic0 && header->magic[1] == kEspNowMagic1 &&
        header->msgType == EspNowMessageType::EmergencyStop) {
        // Latch E-stop even if the queue is full; update() acts on it first.
        emergencyStopPending_ = true;
        return;
    }

    if (rxQueue_ == nullptr) {
        return;
    }

    RxPacket packet;
    memcpy(packet.senderMac, senderMac, 6);
    packet.length = static_cast<uint16_t>(dataLen);
    memcpy(packet.data, data, dataLen);
    xQueueSend(rxQueue_, &packet, 0);
}

bool EspNowKilnService::ensurePeerRegistered(const uint8_t* peerMac) {
    if (esp_now_is_peer_exist(peerMac)) {
        return true;
    }

    esp_now_peer_info_t peerInfo = {};
    memcpy(peerInfo.peer_addr, peerMac, 6);
    peerInfo.channel = 0; // Use current channel
    peerInfo.encrypt = false;

    esp_err_t result = esp_now_add_peer(&peerInfo);
    if (result == ESP_OK) {
        return true;
    } else {
        debugLog.print("EspNowKilnService: Failed to add peer! Err: ");
        debugLog.println(String(result));
        return false;
    }
}

bool EspNowKilnService::begin() {
    if (initialized_) {
        return true;
    }

    // Ensure Wi-Fi is at least in STA mode if not started yet
    if (WiFi.getMode() == WIFI_MODE_NULL) {
        WiFi.mode(WIFI_STA);
    }

    // Keep the radio awake. With the default modem sleep the radio dozes between router beacons
    // while connected to Wi-Fi and misses ESP-NOW frames: the remote's 1 Hz keepalives went
    // unheard for 5 s at a time (link shown as down) and remote commands could be missed.
    // The core remembers this setting across later WiFi.mode() changes by the provisioning code.
    WiFi.setSleep(false);

    if (rxQueue_ == nullptr) {
        rxQueue_ = xQueueCreate(kRxQueueDepth, sizeof(RxPacket));
        if (rxQueue_ == nullptr) {
            debugLog.println("EspNowKilnService: Failed to allocate receive queue!");
            return false;
        }
    }

    if (esp_now_init() != ESP_OK) {
        debugLog.println("EspNowKilnService: Error initializing ESP-NOW!");
        return false;
    }

    esp_now_register_recv_cb(onDataReceive);
    esp_now_register_send_cb(onDataSend);

    // Register broadcast address for un-paired discovery beacons
    ensurePeerRegistered(kBroadcastMac);

    loadPairing();
    if (isPaired_) {
        ensurePeerRegistered(pairedRemoteMac_);
        debugLog.print("EspNowKilnService: Restored paired remote ");
        debugLog.println(macToString(pairedRemoteMac_));
    }

    initialized_ = true;
    debugLog.println("EspNowKilnService initialized. Ready for Remote pairing & telemetry.");
    return true;
}

void EspNowKilnService::loadPairing() {
    Preferences prefs;
    if (!prefs.begin(kPrefsNamespace, true)) {
        return;
    }
    uint8_t mac[6] = {};
    if (prefs.getBytes(kPrefsRemoteMacKey, mac, sizeof(mac)) == sizeof(mac)) {
        memcpy(pairedRemoteMac_, mac, sizeof(mac));
        isPaired_ = true;
    }
    prefs.end();
}

void EspNowKilnService::savePairing() {
    Preferences prefs;
    if (!prefs.begin(kPrefsNamespace, false)) {
        debugLog.println("EspNowKilnService: Failed to open NVS for pairing!");
        return;
    }
    if (isPaired_) {
        prefs.putBytes(kPrefsRemoteMacKey, pairedRemoteMac_, sizeof(pairedRemoteMac_));
    } else {
        prefs.remove(kPrefsRemoteMacKey);
    }
    prefs.end();
}

void EspNowKilnService::unpair() {
    if (isPaired_ && esp_now_is_peer_exist(pairedRemoteMac_)) {
        esp_now_del_peer(pairedRemoteMac_);
    }
    memset(pairedRemoteMac_, 0, sizeof(pairedRemoteMac_));
    isPaired_ = false;
    remoteStatusKnown_ = false;
    remoteHeartbeatSeen_ = false;
    lastRemoteContactMs_ = 0;
    savePairing();
    debugLog.println("EspNowKilnService: Remote unpaired.");
}

bool EspNowKilnService::isPairedRemote(const uint8_t* mac) const {
    return isPaired_ && memcmp(pairedRemoteMac_, mac, 6) == 0;
}

void EspNowKilnService::sendPacket(const uint8_t* destMac, EspNowMessageType msgType, const void* payload, uint16_t payloadLen) {
    if (!initialized_) {
        return;
    }

    if (!ensurePeerRegistered(destMac)) {
        return;
    }

    uint8_t txBuffer[250];
    if (sizeof(EspNowPacketHeader) + payloadLen > sizeof(txBuffer)) {
        debugLog.println("EspNowKilnService: Packet size exceeds txBuffer!");
        return;
    }

    EspNowPacketHeader header = {};
    header.magic[0] = kEspNowMagic0;
    header.magic[1] = kEspNowMagic1;
    header.protocolVersion = kEspNowProtocolVersion;
    header.msgType = msgType;
    header.sequenceNumber = ++txSequenceNumber_;
    header.payloadLength = payloadLen;

    memcpy(txBuffer, &header, sizeof(EspNowPacketHeader));
    if (payload != nullptr && payloadLen > 0) {
        memcpy(txBuffer + sizeof(EspNowPacketHeader), payload, payloadLen);
    }

    esp_err_t res = esp_now_send(destMac, txBuffer, sizeof(EspNowPacketHeader) + payloadLen);
    if (res != ESP_OK) {
        debugLog.print("EspNowKilnService: esp_now_send failed with code: ");
        debugLog.println(String(res));
    }
}

void EspNowKilnService::handleReceivedPacket(const RxPacket& packet) {
    const auto* header = reinterpret_cast<const EspNowPacketHeader*>(packet.data);
    if (header->magic[0] != kEspNowMagic0 || header->magic[1] != kEspNowMagic1 || header->protocolVersion != kEspNowProtocolVersion) {
        return;
    }

    const uint16_t payloadLen = header->payloadLength;
    if (sizeof(EspNowPacketHeader) + payloadLen > packet.length) {
        return; // Declared payload is longer than what was received
    }

    const uint8_t* payloadPtr = packet.data + sizeof(EspNowPacketHeader);
    const uint8_t* senderMac = packet.senderMac;

    switch (header->msgType) {
        case EspNowMessageType::DiscoveryPing:
            if (payloadLen >= sizeof(EspNowDiscoveryPingPayload)) {
                EspNowDiscoveryPingPayload ping;
                memcpy(&ping, payloadPtr, sizeof(ping));
                ping.remoteName[sizeof(ping.remoteName) - 1] = '\0';
                handleDiscoveryPing(senderMac, ping);
            }
            break;

        case EspNowMessageType::PairRequest:
            if (payloadLen >= sizeof(EspNowPairRequestPayload)) {
                EspNowPairRequestPayload req;
                memcpy(&req, payloadPtr, sizeof(req));
                req.remoteAlias[sizeof(req.remoteAlias) - 1] = '\0';
                handlePairRequest(senderMac, req);
            }
            break;

        case EspNowMessageType::HeartbeatAck:
            handleHeartbeat(senderMac, payloadPtr, payloadLen);
            break;

        case EspNowMessageType::RemoteFwOfferReply:
        case EspNowMessageType::RemoteFwChunkAck:
        case EspNowMessageType::RemoteFwResult:
            if (isPairedRemote(senderMac) && remoteFirmwareReplies_ != nullptr) {
                lastRemoteContactMs_ = millis();
                remoteFirmwareReplies_->onRemoteFirmwareReply(header->msgType, payloadPtr, payloadLen);
            }
            break;

        case EspNowMessageType::CommandAction:
            if (payloadLen >= sizeof(EspNowCommandPayload)) {
                EspNowCommandPayload cmd;
                memcpy(&cmd, payloadPtr, sizeof(cmd));
                handleCommandAction(senderMac, cmd);
            }
            break;

        default:
            break;
    }
}

void EspNowKilnService::handleDiscoveryPing(const uint8_t* senderMac, const EspNowDiscoveryPingPayload& ping) {
    debugLog.print("EspNowKilnService: Discovery Ping received from: ");
    debugLog.println(ping.remoteName);

    EspNowDiscoveryPongPayload pong = {};
    WiFi.macAddress(pong.kilnMac);
    strncpy(pong.kilnName, kilnName_, sizeof(pong.kilnName) - 1);
    pong.hardwareVersion = 1;
    pong.firmwareVersion = 1;
    pong.sensorCount = static_cast<uint8_t>(kiln_.sensorCount());
    pong.isPaired = isPaired_ ? 1 : 0;
    pong.wifiChannel = currentWifiChannel();

    sendPacket(senderMac, EspNowMessageType::DiscoveryPong, &pong, sizeof(pong));
}

void EspNowKilnService::handlePairRequest(const uint8_t* senderMac, const EspNowPairRequestPayload& pairReq) {
    EspNowPairResponsePayload resp = {};
    strncpy(resp.kilnName, kilnName_, sizeof(resp.kilnName) - 1);

    if (isPaired_ && !isPairedRemote(senderMac)) {
        // Single-master lock: another remote already owns this kiln.
        debugLog.print("EspNowKilnService: Rejected pair request from ");
        debugLog.print(macToString(senderMac));
        debugLog.println(" (already paired to another remote)");
        resp.success = 0;
        sendPacket(senderMac, EspNowMessageType::PairResponse, &resp, sizeof(resp));
        return;
    }

    const bool newlyPaired = !isPaired_;
    memcpy(pairedRemoteMac_, senderMac, 6);
    isPaired_ = true;
    lastRemoteContactMs_ = millis();
    ensurePeerRegistered(pairedRemoteMac_);
    if (newlyPaired) {
        savePairing();
        debugLog.print("EspNowKilnService: Paired with remote ");
        debugLog.print(pairReq.remoteAlias);
        debugLog.print(" (");
        debugLog.print(macToString(senderMac));
        debugLog.println(")");
    }

    resp.success = 1;
    sendPacket(senderMac, EspNowMessageType::PairResponse, &resp, sizeof(resp));
}

void EspNowKilnService::handleHeartbeat(const uint8_t* senderMac, const uint8_t* payload, uint16_t length) {
    if (!isPairedRemote(senderMac)) {
        return;
    }
    lastRemoteContactMs_ = millis();
    remoteHeartbeatSeen_ = true;
    if (length >= sizeof(EspNowRemoteStatusPayload)) {
        memcpy(&remoteStatus_, payload, sizeof(remoteStatus_));
        remoteStatus_.firmwareVersion[sizeof(remoteStatus_.firmwareVersion) - 1] = '\0';
        remoteStatus_.lastUpdateFrom[sizeof(remoteStatus_.lastUpdateFrom) - 1] = '\0';
        remoteStatus_.lastUpdateTo[sizeof(remoteStatus_.lastUpdateTo) - 1] = '\0';
        remoteStatusKnown_ = true;
    } else {
        remoteStatusKnown_ = false; // a remote from before wireless updates
    }
}

bool EspNowKilnService::sendToPairedRemote(EspNowMessageType type, const void* payload, uint16_t length) {
    if (!isPaired_) {
        return false;
    }
    sendPacket(pairedRemoteMac_, type, payload, length);
    return true;
}

void EspNowKilnService::handleCommandAction(const uint8_t* senderMac, const EspNowCommandPayload& cmd) {
    EspNowCommandAckPayload ack = {};
    ack.cmd = cmd.cmd;
    ack.success = 1;
    ack.errorCode = static_cast<uint8_t>(CommandError::None);

    // Stop is a safety action and is honoured from any sender; everything else needs the master remote.
    if (cmd.cmd != RemoteCommand::Stop && !isPairedRemote(senderMac)) {
        debugLog.print("EspNowKilnService: Ignored command from unpaired sender ");
        debugLog.println(macToString(senderMac));
        sendFailedAck(ack, CommandError::NotPaired);
        sendPacket(senderMac, EspNowMessageType::CommandAck, &ack, sizeof(ack));
        return;
    }

    if (isPairedRemote(senderMac)) {
        lastRemoteContactMs_ = millis();
    }

    switch (cmd.cmd) {
        case RemoteCommand::Stop:
            debugLog.println("EspNowKilnService: Command -> STOP");
            kiln_.stop();
            break;

        case RemoteCommand::StartProfile: {
            char idText[sizeof(cmd.data.startProfile.profileId) + 1] = {};
            memcpy(idText, cmd.data.startProfile.profileId, sizeof(cmd.data.startProfile.profileId));
            debugLog.print("EspNowKilnService: Command -> START PROFILE: ");
            debugLog.println(idText);

            char* parseEnd = nullptr;
            const unsigned long profileId = strtoul(idText, &parseEnd, 10);
            if (idText[0] == '\0' || parseEnd == idText || *parseEnd != '\0' || profileId == 0) {
                sendFailedAck(ack, CommandError::InvalidPayload);
                break;
            }

            // Only ever start the profile that was asked for; never substitute another one.
            HeatingProfile profile = {};
            if (profiles_.load(static_cast<uint32_t>(profileId), profile) != HeatingProfileRepositoryError::None) {
                debugLog.println("EspNowKilnService: Requested profile not found; nothing started.");
                sendFailedAck(ack, CommandError::ProfileNotFound);
            } else if (!kiln_.heatingPermitted()) {
                sendFailedAck(ack, CommandError::SafetyInhibited);
            } else if (!kiln_.startProfile(profile, millis())) {
                sendFailedAck(ack, CommandError::StartFailed);
            }
            break;
        }

        case RemoteCommand::PauseProfile:
            debugLog.println("EspNowKilnService: Command -> PAUSE PROFILE");
            kiln_.pauseProfile(millis());
            break;

        case RemoteCommand::ResumeProfile:
            debugLog.println("EspNowKilnService: Command -> RESUME PROFILE");
            kiln_.resumeProfile(millis());
            break;

        case RemoteCommand::SetManualPower: {
            const uint8_t power = cmd.data.manualPower.powerPercent > 100 ? 100 : cmd.data.manualPower.powerPercent;
            debugLog.print("EspNowKilnService: Command -> SET MANUAL POWER: ");
            debugLog.print(String(power));
            debugLog.println("%");
            if (kiln_.mode() != KilnController::Mode::Manual) {
                kiln_.setMode(KilnController::Mode::Manual);
            }
            if (!kiln_.setManualCoil(0, power > 0, static_cast<float>(power), KilnController::ControlSource::Remote)) {
                sendFailedAck(ack, CommandError::SafetyInhibited);
            }
            break;
        }

        case RemoteCommand::SetAutomaticHold:
            debugLog.print("EspNowKilnService: Command -> SET AUTO HOLD: ");
            debugLog.print(String(cmd.data.automaticHold.holdTempCelsius, 1));
            debugLog.println(" C");
        {
            const float targetF = celsiusToFahrenheit(cmd.data.automaticHold.holdTempCelsius);
            if (!kiln_.safety().targetAllowed(targetF)) {
                sendFailedAck(ack, CommandError::TargetTooHigh);
                break;
            }
            kiln_.setMode(KilnController::Mode::Automatic);
            kiln_.setTargetFahrenheit(targetF);
            if (!kiln_.heatingPermitted()) {
                sendFailedAck(ack, CommandError::SafetyInhibited); // Mode set, but it will not heat
            }
            break;
        }

        case RemoteCommand::ClearFaults:
        {
            debugLog.println("EspNowKilnService: Command -> CLEAR FAULTS");
            const SafetyClearResult result = kiln_.clearFaults();
            if (result != SafetyClearResult::Cleared && result != SafetyClearResult::NothingToClear) {
                sendFailedAck(ack, CommandError::FaultNotCleared);
            }
            break;
        }

        case RemoteCommand::SetDebugMode:
            debugLog.println(cmd.data.debugMode.enabled ? "EspNowKilnService: Command -> DEBUG MODE ON" : "EspNowKilnService: Command -> DEBUG MODE OFF");
            DebugMode::set(cmd.data.debugMode.enabled != 0);
            if (DebugMode::enabled()) {
                SdTiming::reset();
            }
            break;

        default:
            sendFailedAck(ack, CommandError::Unknown);
            break;
    }

    sendPacket(senderMac, EspNowMessageType::CommandAck, &ack, sizeof(ack));
}

void EspNowKilnService::handleEmergencyStop() {
    debugLog.println(">>> [ESP-NOW] EMERGENCY STOP RECEIVED! FORCING OUTPUTS OFF <<<");
    kiln_.stop();
}

void EspNowKilnService::broadcastTelemetry(uint32_t nowMs) {
    EspNowTelemetryPayload telemetry = {};
    telemetry.uptimeSeconds = nowMs / 1000;

    // Sensor samples
    telemetry.sensorValidityMask = 0;
    for (size_t i = 0; i < 2 && i < kiln_.sensorCount(); ++i) {
        const auto& smp = kiln_.sample(i);
        if (smp.valid) {
            telemetry.currentTempC[i] = smp.celsius();
            telemetry.sensorValidityMask |= (1 << i);
        } else {
            telemetry.currentTempC[i] = 0.0F;
        }
    }

    telemetry.targetTempC = fahrenheitToCelsius(kiln_.targetFahrenheit());

    // Map KilnState
    switch (kiln_.mode()) {
        case KilnController::Mode::Manual:
            // Manual mode with no manual power requested is just idle; reporting "Manual" made the
            // remote's MANUAL toggle send "off" when the kiln was already off.
            telemetry.kilnState = kiln_.manualEnabled() ? KilnState::Manual : KilnState::Idle;
            break;

        case KilnController::Mode::Automatic:
            telemetry.kilnState = KilnState::AutomaticHold;
            break;

        case KilnController::Mode::Profile:
            switch (kiln_.profileState()) {
                case HeatingProfileRunState::Running:
                    telemetry.kilnState = KilnState::ProfileRunning;
                    break;
                case HeatingProfileRunState::Paused:
                    telemetry.kilnState = KilnState::Paused;
                    break;
                case HeatingProfileRunState::Completed:
                    telemetry.kilnState = KilnState::Completed;
                    break;
                case HeatingProfileRunState::Stopped:
                    telemetry.kilnState = KilnState::Stopped;
                    break;
                default:
                    telemetry.kilnState = KilnState::Idle;
                    break;
            }
            break;
    }

    telemetry.ssrDutyPercent = static_cast<uint8_t>(kiln_.outputPercent() + 0.5F);

    if (kiln_.mode() == KilnController::Mode::Profile) {
        const auto& prof = kiln_.profileExecutor().profile();
        snprintf(telemetry.activeProfileId, sizeof(telemetry.activeProfileId), "%lu", static_cast<unsigned long>(prof.id));
        strncpy(telemetry.activeProfileName, prof.name, sizeof(telemetry.activeProfileName) - 1);
        telemetry.totalSegments = static_cast<uint8_t>(prof.segmentCount);
        
        size_t segIdx = kiln_.profileExecutor().segmentIndex();
        telemetry.activeSegmentIndex = static_cast<uint8_t>(segIdx);
        if (segIdx < prof.segmentCount) {
            strncpy(telemetry.activeSegmentName, prof.segments[segIdx].name, sizeof(telemetry.activeSegmentName) - 1);
        } else {
            telemetry.activeSegmentName[0] = '\0';
        }

        telemetry.segmentElapsedSec = kiln_.profileExecutor().segmentElapsedSeconds(nowMs);
        telemetry.totalElapsedSec = kiln_.profileExecutor().elapsedSeconds(nowMs);
        telemetry.totalDurationSec = static_cast<uint32_t>(prof.totalDurationSeconds());
    } else if (kiln_.mode() == KilnController::Mode::Manual) {
        telemetry.activeProfileId[0] = '\0';
        strncpy(telemetry.activeProfileName, "Manual", sizeof(telemetry.activeProfileName) - 1);
        telemetry.activeSegmentName[0] = '\0';
        telemetry.activeSegmentIndex = 0;
        telemetry.totalSegments = 0;
        telemetry.segmentElapsedSec = 0;
        telemetry.totalElapsedSec = 0;
        telemetry.totalDurationSec = 0;
    } else {
        telemetry.activeProfileId[0] = '\0';
        strncpy(telemetry.activeProfileName, "Idle", sizeof(telemetry.activeProfileName) - 1);
        telemetry.activeSegmentName[0] = '\0';
        telemetry.activeSegmentIndex = 0;
        telemetry.totalSegments = 0;
        telemetry.segmentElapsedSec = 0;
        telemetry.totalElapsedSec = 0;
        telemetry.totalDurationSec = 0;
    }

    telemetry.wifiChannel = currentWifiChannel();
    telemetry.debugMode = DebugMode::enabled() ? 1 : 0;
    telemetry.faultFlags = kiln_.faults();
    if (telemetry.faultFlags != 0) {
        telemetry.kilnState = KilnState::Fault;
    }

    // Send to paired remote if known, else broadcast
    if (isPaired_) {
        sendPacket(pairedRemoteMac_, EspNowMessageType::Telemetry, &telemetry, sizeof(telemetry));
    } else {
        sendPacket(kBroadcastMac, EspNowMessageType::Telemetry, &telemetry, sizeof(telemetry));
    }
}

void EspNowKilnService::update(uint32_t nowMs) {
    if (!initialized_) {
        return;
    }

    if (emergencyStopPending_) {
        emergencyStopPending_ = false;
        handleEmergencyStop();
    }

    RxPacket packet;
    while (xQueueReceive(rxQueue_, &packet, 0) == pdTRUE) {
        handleReceivedPacket(packet);
    }


    // Stream telemetry every 1000ms
    if (nowMs - lastTelemetryMs_ >= 1000) {
        lastTelemetryMs_ = nowMs;
        broadcastTelemetry(nowMs);
    }
}

// Manual power set by the remote is cut if the remote goes silent. Manual power set
// locally (web UI) is not affected, and profile/automatic runs continue autonomously.
bool EspNowKilnService::remoteLinkActive(uint32_t nowMs) const {
    return isPaired_ && lastRemoteContactMs_ != 0 && (nowMs - lastRemoteContactMs_) < kEspNowRemoteLinkTimeoutMs;
}

bool EspNowKilnService::isPaired() const {
    return isPaired_;
}

const uint8_t* EspNowKilnService::pairedRemoteMac() const {
    return pairedRemoteMac_;
}

String EspNowKilnService::pairedRemoteMacString() const {
    return isPaired_ ? macToString(pairedRemoteMac_) : String();
}
