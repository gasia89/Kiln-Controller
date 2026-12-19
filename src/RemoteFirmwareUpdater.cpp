#include "RemoteFirmwareUpdater.h"

#include <esp_system.h>
#include "DebugLog.h"

namespace {
constexpr char kImageName[] = "remote.bin";
constexpr char kTempName[] = "remote.tmp";
constexpr char kInfoName[] = "remote.ver"; // "<version>\n<size>\n"

void appendJson(String& json, const char* value) {
    for (const char* c = value; *c != '\0'; ++c) {
        if (*c == '"' || *c == '\\') {
            json += '\\';
            json += *c;
        } else if (static_cast<unsigned char>(*c) >= 0x20) {
            json += *c;
        }
    }
}

const char* failureText(FirmwareTransferFailure failure, FirmwareTransferStatus status) {
    switch (failure) {
    case FirmwareTransferFailure::NoResponse: return "the remote stopped answering (is it switched on and near the kiln?)";
    case FirmwareTransferFailure::Cancelled: return "the update was cancelled";
    case FirmwareTransferFailure::Refused:
    case FirmwareTransferFailure::RemoteError: return firmwareTransferStatusMessage(status);
    case FirmwareTransferFailure::None: break;
    }
    return "unknown error";
}
}

RemoteFirmwareUpdater::RemoteFirmwareUpdater(EspNowKilnService& espNow, FirmwareUpdater& controllerUpdater)
    : espNow_(espNow), controllerUpdater_(controllerUpdater) {}

String RemoteFirmwareUpdater::path(const char* name) const {
    return directory_ + "/" + name;
}

void RemoteFirmwareUpdater::begin(fs::FS& fs, const char* directory) {
    fs_ = &fs;
    directory_ = directory;
    if (!fs.exists(directory_)) {
        fs.mkdir(directory_);
    }
    fs.remove(path(kTempName));
    loadStagedInfo();
    espNow_.setRemoteFirmwareReplies(this);
    if (staged_) {
        debugLog.print("RemoteFirmwareUpdater: remote firmware ");
        debugLog.print(stagedVersion_);
        debugLog.println(" is stored and ready to send.");
    }
}

void RemoteFirmwareUpdater::loadStagedInfo() {
    staged_ = false;
    stagedVersion_ = "";
    stagedSize_ = 0;
    if (fs_ == nullptr || !fs_->exists(path(kImageName)) || !fs_->exists(path(kInfoName))) {
        return;
    }
    File info = fs_->open(path(kInfoName), FILE_READ);
    File image = fs_->open(path(kImageName), FILE_READ);
    if (info && image) {
        const String version = info.readStringUntil('\n');
        const uint32_t size = static_cast<uint32_t>(info.readStringUntil('\n').toInt());
        if (version.length() > 0 && size > 0 && size == image.size()) {
            stagedVersion_ = version;
            stagedSize_ = size;
            staged_ = true;
        }
    }
}

// --- Storing an upload ---

bool RemoteFirmwareUpdater::beginStage(String& error) {
    if (fs_ == nullptr) {
        error = "Remote updates need the SD card, which is not available.";
        return false;
    }
    if (phase_ == Phase::Sending) {
        error = "An update is being sent to the remote right now.";
        return false;
    }
    const FirmwareUpdateBlock block = controllerUpdater_.blockReason();
    if (block != FirmwareUpdateBlock::None) {
        error = firmwareUpdateBlockMessage(block);
        return false;
    }
    abortStage();
    stageFile_ = fs_->open(path(kTempName), FILE_WRITE);
    if (!stageFile_) {
        error = "Could not write to the SD card.";
        return false;
    }
    stageIdentity_.reset();
    stageBytes_ = 0;
    return true;
}

bool RemoteFirmwareUpdater::writeStage(const uint8_t* data, size_t length, String& error) {
    if (!stageFile_) {
        error = "No upload in progress.";
        return false;
    }
    stageIdentity_.feed(data, length);
    if (stageFile_.write(data, length) != length) {
        error = "Writing to the SD card failed.";
        abortStage();
        return false;
    }
    stageBytes_ += length;
    return true;
}

bool RemoteFirmwareUpdater::finishStage(String& error) {
    if (!stageFile_) {
        error = "No upload in progress.";
        return false;
    }
    stageFile_.close();
    if (!stageIdentity_.found()) {
        fs_->remove(path(kTempName));
        error = "This file is not KilnManager remote firmware. Nothing was changed.";
        return false;
    }
    fs_->remove(path(kImageName));
    if (!fs_->rename(path(kTempName), path(kImageName))) {
        fs_->remove(path(kTempName));
        error = "Could not store the firmware on the SD card.";
        loadStagedInfo();
        return false;
    }
    File info = fs_->open(path(kInfoName), FILE_WRITE);
    if (info) {
        info.print(stageIdentity_.version());
        info.print('\n');
        info.print(stageBytes_);
        info.print('\n');
        info.close();
    }
    loadStagedInfo();
    if (!staged_) {
        error = "Could not store the firmware on the SD card.";
        return false;
    }
    if (phase_ == Phase::Failed || phase_ == Phase::Installed) {
        phase_ = Phase::Idle; // a new file replaces the last attempt's outcome
        failure_ = "";
    }
    debugLog.print("RemoteFirmwareUpdater: stored remote firmware ");
    debugLog.print(stagedVersion_);
    debugLog.print(" (");
    debugLog.print(String(static_cast<unsigned long>(stagedSize_)));
    debugLog.println(" bytes).");
    return true;
}

void RemoteFirmwareUpdater::abortStage() {
    if (stageFile_) {
        stageFile_.close();
        fs_->remove(path(kTempName));
    }
}

// --- Sending ---

String RemoteFirmwareUpdater::sendBlockReason(uint32_t nowMs) {
    if (fs_ == nullptr) return "Remote updates need the SD card, which is not available.";
    if (!staged_) return "Upload remote firmware first.";
    if (phase_ == Phase::Sending) return "An update is already being sent.";
    const FirmwareUpdateBlock block = controllerUpdater_.blockReason();
    if (block != FirmwareUpdateBlock::None) return firmwareUpdateBlockMessage(block);
    if (!espNow_.isPaired()) return "No remote is paired with this kiln.";
    if (!espNow_.remoteLinkActive(nowMs)) return "The remote is not connected. Touch its screen to wake it, and keep it near the kiln.";
    if (!espNow_.remoteHeartbeatSeen()) return "Waiting for the remote to report its firmware version. Try again in a few seconds.";
    if (!espNow_.remoteStatusKnown() || espNow_.remoteStatus().updateProtocol < kRemoteFirmwareUpdateProtocol) {
        return "This remote's firmware is too old for wireless updates. Update it once over USB.";
    }
    if (espNow_.remoteStatus().trialHealthySec != 0) return "The remote is still checking its last update. Wait a minute.";
    return "";
}

bool RemoteFirmwareUpdater::startSend(uint32_t nowMs, String& error) {
    error = sendBlockReason(nowMs);
    if (error.length() > 0) {
        return false;
    }
    sendFile_ = fs_->open(path(kImageName), FILE_READ);
    if (!sendFile_ || sendFile_.size() != stagedSize_) {
        if (sendFile_) sendFile_.close();
        error = "Could not read the stored firmware from the SD card.";
        return false;
    }
    sender_.start(esp_random(), stagedSize_, nowMs);
    phase_ = Phase::Sending;
    sendingVersion_ = stagedVersion_;
    failure_ = "";
    debugLog.print("RemoteFirmwareUpdater: sending ");
    debugLog.print(sendingVersion_);
    debugLog.println(" to the remote...");
    return true;
}

void RemoteFirmwareUpdater::cancel() {
    if (phase_ == Phase::Sending) {
        sender_.cancel();
    }
}

void RemoteFirmwareUpdater::sendCurrent(const FirmwareTransferSend& send) {
    switch (send.kind) {
    case FirmwareTransferSendKind::Offer: {
        EspNowRemoteFwOfferPayload offer = {};
        offer.transferId = sender_.transferId();
        offer.totalSize = sender_.totalSize();
        strncpy(offer.version, sendingVersion_.c_str(), sizeof(offer.version) - 1);
        espNow_.sendToPairedRemote(EspNowMessageType::RemoteFwOffer, &offer, sizeof(offer));
        break;
    }
    case FirmwareTransferSendKind::Chunk: {
        EspNowRemoteFwChunkPayload chunk;
        chunk.transferId = sender_.transferId();
        chunk.offset = send.offset;
        chunk.length = send.length;
        if (!sendFile_.seek(send.offset) || sendFile_.read(chunk.data, send.length) != send.length) {
            sender_.cancel();
            failure_ = "Could not read the stored firmware from the SD card.";
            return;
        }
        espNow_.sendToPairedRemote(EspNowMessageType::RemoteFwChunk, &chunk, kEspNowRemoteFwChunkHeaderSize + send.length);
        break;
    }
    case FirmwareTransferSendKind::Finish: {
        EspNowRemoteFwFinishPayload finish = {};
        finish.transferId = sender_.transferId();
        espNow_.sendToPairedRemote(EspNowMessageType::RemoteFwFinish, &finish, sizeof(finish));
        break;
    }
    case FirmwareTransferSendKind::None:
        break;
    }
}

void RemoteFirmwareUpdater::update(uint32_t nowMs) {
    if (phase_ != Phase::Sending) {
        return;
    }
    // A firing must not start while the remote is unavailable; if the kiln leaves idle, stop sending.
    if (controllerUpdater_.blockReason() != FirmwareUpdateBlock::None && sender_.inProgress()) {
        sender_.cancel();
        failure_ = String("Stopped: ") + firmwareUpdateBlockMessage(controllerUpdater_.blockReason());
    }
    sendCurrent(sender_.update(nowMs));

    if (sender_.state() == FirmwareTransferState::Succeeded) {
        sendFile_.close();
        phase_ = Phase::Installed;
        installedAtMs_ = nowMs;
        debugLog.println("RemoteFirmwareUpdater: remote accepted the firmware and is restarting into it.");
    } else if (sender_.state() == FirmwareTransferState::Failed) {
        sendFile_.close();
        phase_ = Phase::Failed;
        if (failure_.length() == 0) {
            failure_ = failureText(sender_.failure(), sender_.remoteStatus());
        }
        debugLog.print("RemoteFirmwareUpdater: sending failed: ");
        debugLog.println(failure_);
    }
}

void RemoteFirmwareUpdater::onRemoteFirmwareReply(EspNowMessageType type, const uint8_t* payload, uint16_t length) {
    switch (type) {
    case EspNowMessageType::RemoteFwOfferReply:
        if (length >= sizeof(EspNowRemoteFwOfferReplyPayload)) {
            EspNowRemoteFwOfferReplyPayload reply;
            memcpy(&reply, payload, sizeof(reply));
            sender_.onOfferReply(reply.transferId, static_cast<FirmwareTransferStatus>(reply.status));
        }
        break;
    case EspNowMessageType::RemoteFwChunkAck:
        if (length >= sizeof(EspNowRemoteFwChunkAckPayload)) {
            EspNowRemoteFwChunkAckPayload ack;
            memcpy(&ack, payload, sizeof(ack));
            sender_.onChunkAck(ack.transferId, ack.nextOffset, static_cast<FirmwareTransferStatus>(ack.status));
        }
        break;
    case EspNowMessageType::RemoteFwResult:
        if (length >= sizeof(EspNowRemoteFwResultPayload)) {
            EspNowRemoteFwResultPayload result;
            memcpy(&result, payload, sizeof(result));
            sender_.onResult(result.transferId, static_cast<FirmwareTransferStatus>(result.status));
        }
        break;
    default:
        break;
    }
}

String RemoteFirmwareUpdater::statusJson(uint32_t nowMs) {
    String json = "{\"storage\":";
    json += fs_ != nullptr ? "true" : "false";
    json += ",\"staged\":";
    if (staged_) {
        json += "{\"version\":\"";
        appendJson(json, stagedVersion_.c_str());
        json += "\",\"size\":" + String(static_cast<unsigned long>(stagedSize_)) + "}";
    } else {
        json += "null";
    }

    const EspNowRemoteStatusPayload& remote = espNow_.remoteStatus();
    const bool known = espNow_.remoteStatusKnown();
    json += ",\"remote\":{\"paired\":";
    json += espNow_.isPaired() ? "true" : "false";
    json += ",\"linkActive\":";
    json += espNow_.remoteLinkActive(nowMs) ? "true" : "false";
    json += ",\"known\":";
    json += known ? "true" : "false";
    if (known) {
        const FirmwareUpdateResult result = static_cast<FirmwareUpdateResult>(remote.updateResult);
        json += ",\"version\":\"";
        appendJson(json, remote.firmwareVersion);
        json += "\",\"updateProtocol\":" + String(remote.updateProtocol) + ",\"result\":\"";
        json += firmwareUpdateResultName(result);
        json += "\",\"reason\":\"";
        if (result == FirmwareUpdateResult::RolledBack) {
            appendJson(json, remoteUpdateFailureMessage(static_cast<RemoteUpdateFailure>(remote.updateFailure)));
        }
        json += "\",\"from\":\"";
        appendJson(json, remote.lastUpdateFrom);
        json += "\",\"to\":\"";
        appendJson(json, remote.lastUpdateTo);
        json += "\",\"trialElapsedSec\":" + String(remote.trialElapsedSec) + ",\"trialHealthySec\":" + String(remote.trialHealthySec);
    }
    json += "}";

    const char* phase = phase_ == Phase::Sending ? "sending" : phase_ == Phase::Installed ? "installed" : phase_ == Phase::Failed ? "failed" : "idle";
    json += ",\"transfer\":{\"phase\":\"";
    json += phase;
    json += "\",\"progress\":" + String(phase_ == Phase::Sending || phase_ == Phase::Installed ? sender_.progressPercent() : 0);
    json += ",\"version\":\"";
    appendJson(json, sendingVersion_.c_str());
    json += "\",\"error\":\"";
    appendJson(json, failure_.c_str());
    json += "\",\"installedAgoSec\":" + String(phase_ == Phase::Installed ? (nowMs - installedAtMs_) / 1000U : 0) + "}";

    json += ",\"blocked\":\"";
    if (phase_ != Phase::Sending) {
        appendJson(json, sendBlockReason(nowMs).c_str());
    }
    json += "\"}";
    return json;
}
