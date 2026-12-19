#include "RemoteFirmwareReceiver.h"

#include <Preferences.h>
#include <esp_system.h>
#include "RemoteVersion.h"

// This firmware's identity; the kiln and this receiver only accept images that carry one like it.
const char kRemoteFirmwareIdentity[] = KILNMANAGER_REMOTE_FIRMWARE_PREFIX REMOTE_FIRMWARE_VERSION ";";

// Keep a freshly installed image on trial; this class accepts or rejects it (see BootValidation).
extern "C" bool verifyRollbackLater() {
    return true;
}

namespace {
constexpr char kRecordNamespace[] = "fwupdate";
constexpr uint32_t kTransferStallMs = 30000; // give up on a transfer the kiln stopped sending
constexpr uint32_t kRestartDelayMs = 1500;   // let the result reach the kiln first

RemoteUpdateFailure failureFromReset(esp_reset_reason_t reason) {
    switch (reason) {
    case ESP_RST_PANIC: return RemoteUpdateFailure::Crashed;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return RemoteUpdateFailure::StoppedResponding;
    case ESP_RST_BROWNOUT: return RemoteUpdateFailure::PowerDip;
    case ESP_RST_POWERON:
    case ESP_RST_EXT: return RemoteUpdateFailure::ResetOrPowerLoss;
    default: return RemoteUpdateFailure::Restarted;
    }
}

bool runningImagePendingVerification() {
    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    return running != nullptr && esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
}

bool isUpdateMessage(EspNowMessageType type) {
    return type == EspNowMessageType::RemoteFwOffer || type == EspNowMessageType::RemoteFwChunk || type == EspNowMessageType::RemoteFwFinish;
}
}

void RemoteFirmwareReceiver::begin(SendFn send) {
    send_ = send;
    queue_ = xQueueCreate(4, sizeof(Inbox));

    const bool pending = runningImagePendingVerification();
    validation_ = BootValidation(pending, validation_.config());
    loadRecord();
    const FirmwareUpdateResult stored = result_;
    result_ = firmwareUpdateResultAtBoot(stored, pending);
    if (pending) {
        to_ = REMOTE_FIRMWARE_VERSION;
        failure_ = RemoteUpdateFailure::None;
    } else if (result_ == FirmwareUpdateResult::RolledBack && stored != FirmwareUpdateResult::RolledBack &&
               failure_ == RemoteUpdateFailure::None) {
        failure_ = failureFromReset(esp_reset_reason()); // the trial deadline records its own reason
    }
    if (result_ != stored || pending) {
        saveRecord();
    }

    const esp_partition_t* running = esp_ota_get_running_partition();
    Serial.printf("Remote firmware %s running from %s%s\n", REMOTE_FIRMWARE_VERSION, running != nullptr ? running->label : "?",
                  pending ? " (new: on trial until it reaches the kiln)" : "");
    Serial.printf("Firmware identity: %s\n", kRemoteFirmwareIdentity);
    if (result_ == FirmwareUpdateResult::RolledBack && stored != FirmwareUpdateResult::RolledBack) {
        Serial.printf("[OTA] Update to %s failed (%s); back on this firmware.\n", to_.length() ? to_.c_str() : "new firmware",
                      remoteUpdateFailureMessage(failure_));
    }
}

bool RemoteFirmwareReceiver::takeFromCallback(const uint8_t* senderMac, const uint8_t* data, int length) {
    if (length < static_cast<int>(sizeof(EspNowPacketHeader)) || length > static_cast<int>(sizeof(Inbox::data))) {
        return false;
    }
    const auto* header = reinterpret_cast<const EspNowPacketHeader*>(data);
    if (!isUpdateMessage(header->msgType)) {
        return false;
    }
    if (queue_ != nullptr) {
        Inbox message;
        memcpy(message.mac, senderMac, 6);
        message.length = static_cast<uint16_t>(length);
        memcpy(message.data, data, length);
        xQueueSend(queue_, &message, 0); // full: dropped; the kiln resends
    }
    return true;
}

void RemoteFirmwareReceiver::reply(const uint8_t* mac, EspNowMessageType type, const void* payload, uint16_t length) {
    if (send_ != nullptr) {
        send_(mac, type, payload, length);
    }
}

void RemoteFirmwareReceiver::abandonTransfer(const char* why) {
    if (transfer_.active() && !transfer_.finished()) {
        Serial.printf("[OTA] Update abandoned: %s\n", why);
    }
    if (otaHandle_ != 0) {
        esp_ota_abort(otaHandle_);
        otaHandle_ = 0;
    }
    transfer_.abandon();
}

void RemoteFirmwareReceiver::update(uint32_t nowMs, const uint8_t* pairedKilnMac, bool kilnLinkHealthy) {
    Inbox message;
    while (queue_ != nullptr && xQueueReceive(queue_, &message, 0) == pdTRUE) {
        handle(message, nowMs, pairedKilnMac);
    }

    if (receiving() && nowMs - lastMessageMs_ > kTransferStallMs) {
        abandonTransfer("the kiln stopped sending");
    }

    if (restartAtMs_ != 0) {
        // Repeat the result in case one was lost, then restart into the new firmware.
        if (resultResends_ < 2 && nowMs - resultResendMs_ >= 500) {
            ++resultResends_;
            resultResendMs_ = nowMs;
            reply(kilnMac_, EspNowMessageType::RemoteFwResult, &lastResult_, sizeof(lastResult_));
        }
        if (static_cast<int32_t>(nowMs - restartAtMs_) >= 0) {
            Serial.println("[OTA] Restarting into the new firmware...");
            delay(100);
            ESP.restart();
        }
    }

    switch (validation_.update(nowMs, kilnLinkHealthy)) {
    case BootValidationAction::MarkValid:
        esp_ota_mark_app_valid_cancel_rollback();
        result_ = FirmwareUpdateResult::Succeeded;
        saveRecord();
        Serial.println("[OTA] New firmware reached the kiln; kept.");
        break;
    case BootValidationAction::RollBack:
        failure_ = RemoteUpdateFailure::NoKilnLink;
        saveRecord(); // result stays OnTrial; the previous firmware reports it as rolled back
        Serial.println("[OTA] New firmware did not reach the kiln in time; rolling back.");
        delay(100);
        esp_ota_mark_app_invalid_rollback_and_reboot();
        break;
    case BootValidationAction::None:
        break;
    }
}

void RemoteFirmwareReceiver::handle(const Inbox& message, uint32_t nowMs, const uint8_t* pairedKilnMac) {
    const auto* header = reinterpret_cast<const EspNowPacketHeader*>(message.data);
    const uint8_t* payload = message.data + sizeof(EspNowPacketHeader);
    const uint16_t payloadLength = header->payloadLength;
    if (sizeof(EspNowPacketHeader) + payloadLength > message.length) {
        return;
    }
    const bool fromPairedKiln = pairedKilnMac != nullptr && memcmp(message.mac, pairedKilnMac, 6) == 0;

    switch (header->msgType) {
    case EspNowMessageType::RemoteFwOffer: {
        if (payloadLength < sizeof(EspNowRemoteFwOfferPayload)) return;
        EspNowRemoteFwOfferPayload offer;
        memcpy(&offer, payload, sizeof(offer));
        EspNowRemoteFwOfferReplyPayload answer = {};
        answer.transferId = offer.transferId;
        if (!fromPairedKiln) {
            answer.status = static_cast<uint8_t>(FirmwareTransferStatus::NotPaired);
        } else if (installing() || validation_.pending()) {
            answer.status = static_cast<uint8_t>(FirmwareTransferStatus::Busy);
        } else {
            const bool fresh = transfer_.isNewOffer(offer.transferId);
            const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
            FirmwareTransferStatus status = transfer_.onOffer(offer.transferId, offer.totalSize, slot != nullptr ? slot->size : 0);
            if (fresh && status == FirmwareTransferStatus::Ok) {
                if (otaHandle_ != 0) {
                    esp_ota_abort(otaHandle_);
                    otaHandle_ = 0;
                }
                otaPartition_ = slot;
                if (esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &otaHandle_) != ESP_OK) {
                    otaHandle_ = 0;
                    transfer_.abandon();
                    status = FirmwareTransferStatus::FlashError;
                } else {
                    memcpy(kilnMac_, message.mac, 6);
                    offer.version[sizeof(offer.version) - 1] = '\0';
                    strncpy(offeredVersion_, offer.version, sizeof(offeredVersion_) - 1);
                    Serial.printf("[OTA] Receiving firmware %s (%lu bytes) into %s\n", offeredVersion_,
                                  static_cast<unsigned long>(offer.totalSize), slot->label);
                }
            }
            answer.status = static_cast<uint8_t>(status);
        }
        lastMessageMs_ = nowMs;
        reply(message.mac, EspNowMessageType::RemoteFwOfferReply, &answer, sizeof(answer));
        break;
    }
    case EspNowMessageType::RemoteFwChunk: {
        if (payloadLength < kEspNowRemoteFwChunkHeaderSize || !fromPairedKiln) return;
        EspNowRemoteFwChunkPayload chunk;
        memcpy(&chunk, payload, payloadLength < sizeof(chunk) ? payloadLength : sizeof(chunk));
        EspNowRemoteFwChunkAckPayload ack = {};
        ack.transferId = chunk.transferId;
        ack.status = static_cast<uint8_t>(FirmwareTransferStatus::Ok);
        if (!transfer_.knows(chunk.transferId)) {
            ack.status = static_cast<uint8_t>(FirmwareTransferStatus::UnknownTransfer);
        } else if (chunk.length <= kFirmwareChunkMaxData && kEspNowRemoteFwChunkHeaderSize + chunk.length <= payloadLength &&
                   transfer_.acceptChunk(chunk.transferId, chunk.offset, chunk.data, chunk.length)) {
            if (esp_ota_write(otaHandle_, chunk.data, chunk.length) != ESP_OK) {
                abandonTransfer("flash write failed");
                ack.status = static_cast<uint8_t>(FirmwareTransferStatus::FlashError);
            }
        }
        ack.nextOffset = transfer_.nextOffset();
        lastMessageMs_ = nowMs;
        reply(message.mac, EspNowMessageType::RemoteFwChunkAck, &ack, sizeof(ack));
        break;
    }
    case EspNowMessageType::RemoteFwFinish: {
        if (payloadLength < sizeof(EspNowRemoteFwFinishPayload) || !fromPairedKiln) return;
        EspNowRemoteFwFinishPayload finish;
        memcpy(&finish, payload, sizeof(finish));
        EspNowRemoteFwResultPayload result = {};
        result.transferId = finish.transferId;
        if (transfer_.finished() && transfer_.knows(finish.transferId)) {
            result.status = static_cast<uint8_t>(FirmwareTransferStatus::Ok); // resent finish
        } else {
            FirmwareTransferStatus status = transfer_.onFinish(finish.transferId);
            if (status == FirmwareTransferStatus::Ok) {
                Serial.println("[OTA] All data received; verifying...");
                const esp_err_t end = esp_ota_end(otaHandle_);
                otaHandle_ = 0;
                if (end != ESP_OK) {
                    status = FirmwareTransferStatus::VerifyFailed;
                } else if (esp_ota_set_boot_partition(otaPartition_) != ESP_OK) {
                    status = FirmwareTransferStatus::FlashError;
                }
            }
            if (status == FirmwareTransferStatus::Ok) {
                transfer_.markFinished();
                result_ = FirmwareUpdateResult::Installing;
                from_ = REMOTE_FIRMWARE_VERSION;
                to_ = "";
                failure_ = RemoteUpdateFailure::None;
                saveRecord();
                restartAtMs_ = nowMs + kRestartDelayMs;
                resultResendMs_ = nowMs;
                resultResends_ = 0;
                Serial.printf("[OTA] Firmware %s installed.\n", transfer_.incomingVersion());
            } else {
                Serial.printf("[OTA] Update rejected: %s\n", firmwareTransferStatusMessage(status));
                abandonTransfer(firmwareTransferStatusMessage(status));
            }
            result.status = static_cast<uint8_t>(status);
        }
        lastResult_ = result;
        lastMessageMs_ = nowMs;
        reply(message.mac, EspNowMessageType::RemoteFwResult, &result, sizeof(result));
        break;
    }
    default:
        break;
    }
}

void RemoteFirmwareReceiver::fillStatus(EspNowRemoteStatusPayload& status, uint32_t nowMs) const {
    memset(&status, 0, sizeof(status));
    strncpy(status.firmwareVersion, REMOTE_FIRMWARE_VERSION, sizeof(status.firmwareVersion) - 1);
    status.updateProtocol = kRemoteFirmwareUpdateProtocol;
    status.updateResult = static_cast<uint8_t>(result_);
    status.updateFailure = static_cast<uint8_t>(failure_);
    if (validation_.pending()) {
        status.trialElapsedSec = static_cast<uint16_t>(nowMs / 1000U);
        status.trialHealthySec = static_cast<uint16_t>(validation_.config().healthyAfterMs / 1000U);
    }
    strncpy(status.lastUpdateFrom, from_.c_str(), sizeof(status.lastUpdateFrom) - 1);
    strncpy(status.lastUpdateTo, to_.c_str(), sizeof(status.lastUpdateTo) - 1);
}

void RemoteFirmwareReceiver::loadRecord() {
    Preferences prefs;
    if (!prefs.begin(kRecordNamespace, true)) {
        return;
    }
    const uint8_t result = prefs.getUChar("result", 0);
    result_ = result <= static_cast<uint8_t>(FirmwareUpdateResult::RolledBack) ? static_cast<FirmwareUpdateResult>(result) : FirmwareUpdateResult::None;
    failure_ = static_cast<RemoteUpdateFailure>(prefs.getUChar("failure", 0));
    from_ = prefs.getString("from", "");
    to_ = prefs.getString("to", "");
    prefs.end();
}

void RemoteFirmwareReceiver::saveRecord() {
    Preferences prefs;
    if (!prefs.begin(kRecordNamespace, false)) {
        return;
    }
    prefs.putUChar("result", static_cast<uint8_t>(result_));
    prefs.putUChar("failure", static_cast<uint8_t>(failure_));
    prefs.putString("from", from_);
    prefs.putString("to", to_);
    prefs.end();
}
