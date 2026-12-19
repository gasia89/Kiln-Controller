#pragma once

#include <stddef.h>
#include <stdint.h>
#include "FirmwareUpdatePolicy.h"

// Moving a firmware image from the controller to its paired remote over ESP-NOW (host-tested, header-only so
// the remote can build it). Stop-and-wait: the controller sends an offer, then one chunk at a time; the
// remote acknowledges each with the next offset it wants, so a lost chunk or a lost acknowledgement just
// causes a resend. The radio and flash are handled by the callers (EspNowKilnService / the remote's loop).
//
// The messages are part of a contract with every remote in the field: a remote must be able to receive the
// next version from any controller. Only append to these payloads; never reorder or reuse values.

// Every remote build embeds "<prefix><version>;" (see FirmwareIdentityScanner).
#define KILNMANAGER_REMOTE_FIRMWARE_PREFIX "KILNMANAGER-REMOTE-FIRMWARE-IMAGE:"

enum class FirmwareTransferStatus : uint8_t {
    Ok = 0,
    Busy,            // remote is already receiving another transfer
    TooLarge,        // image does not fit the remote's update slot
    NotPaired,       // offer did not come from the remote's paired kiln
    FlashError,      // could not start, write, or finish the update slot
    WrongImage,      // finished image is not remote firmware (no remote identity)
    VerifyFailed,    // the bootloader-format check of the finished image failed
    UnknownTransfer, // chunk or finish for a transfer the remote is not receiving
    Incomplete,      // finish before all bytes arrived
    NoUpdateSlot     // the remote has no second app slot (old partition table)
};

inline const char* firmwareTransferStatusMessage(FirmwareTransferStatus status) {
    switch (status) {
    case FirmwareTransferStatus::Ok: return "OK";
    case FirmwareTransferStatus::Busy: return "the remote is busy with another update";
    case FirmwareTransferStatus::TooLarge: return "the firmware is too large for the remote";
    case FirmwareTransferStatus::NotPaired: return "the remote is not paired with this kiln";
    case FirmwareTransferStatus::FlashError: return "the remote could not write its flash memory";
    case FirmwareTransferStatus::WrongImage: return "the file is not remote firmware";
    case FirmwareTransferStatus::VerifyFailed: return "the firmware failed the remote's integrity check";
    case FirmwareTransferStatus::UnknownTransfer: return "the remote lost track of the transfer";
    case FirmwareTransferStatus::Incomplete: return "the remote did not receive the whole file";
    case FirmwareTransferStatus::NoUpdateSlot: return "the remote's memory layout has no room for updates (update it once over USB)";
    }
    return "unknown error";
}

constexpr uint16_t kFirmwareChunkMaxData = 200;

// Why a remote went back to its previous firmware (reported in its heartbeat).
enum class RemoteUpdateFailure : uint8_t { None = 0, Crashed, StoppedResponding, PowerDip, ResetOrPowerLoss, Restarted, NoKilnLink };

inline const char* remoteUpdateFailureMessage(RemoteUpdateFailure failure) {
    switch (failure) {
    case RemoteUpdateFailure::None: return "it was not confirmed working";
    case RemoteUpdateFailure::Crashed: return "the new firmware crashed before it was confirmed working";
    case RemoteUpdateFailure::StoppedResponding: return "the new firmware stopped responding before it was confirmed working";
    case RemoteUpdateFailure::PowerDip: return "the remote's power dipped before the new firmware was confirmed working";
    case RemoteUpdateFailure::ResetOrPowerLoss: return "the remote was reset or lost power before the new firmware was confirmed working";
    case RemoteUpdateFailure::Restarted: return "the new firmware restarted before it was confirmed working";
    case RemoteUpdateFailure::NoKilnLink: return "the new firmware did not reconnect to the kiln in time";
    }
    return "it was not confirmed working";
}

// --- Controller side ---

struct FirmwareTransferConfig {
    uint32_t offerTimeoutMs = 3000;   // remote erases nothing up front, so it answers quickly
    uint32_t chunkTimeoutMs = 300;    // covers a flash sector erase on the remote
    uint32_t finishTimeoutMs = 15000; // remote verifies the whole image before answering
    uint8_t maxRetries = 20;          // per message, before giving up
    uint16_t chunkSize = kFirmwareChunkMaxData;
};

enum class FirmwareTransferState : uint8_t { Idle = 0, Offering, Sending, Finishing, Succeeded, Failed };

enum class FirmwareTransferFailure : uint8_t { None = 0, NoResponse, Refused, RemoteError, Cancelled };

enum class FirmwareTransferSendKind : uint8_t { None = 0, Offer, Chunk, Finish };

struct FirmwareTransferSend {
    FirmwareTransferSendKind kind = FirmwareTransferSendKind::None;
    uint32_t offset = 0;
    uint16_t length = 0;
};

class FirmwareTransferSender final {
public:
    explicit FirmwareTransferSender(const FirmwareTransferConfig& config = FirmwareTransferConfig()) : config_(config) {}

    void start(uint32_t transferId, uint32_t totalSize, uint32_t /*nowMs*/) {
        id_ = transferId;
        total_ = totalSize;
        next_ = 0;
        retries_ = 0;
        state_ = FirmwareTransferState::Offering;
        failure_ = FirmwareTransferFailure::None;
        remoteStatus_ = FirmwareTransferStatus::Ok;
        sendNow_ = true;
    }

    // What to send now: a first send, the next chunk after an acknowledgement, or a resend after a timeout.
    FirmwareTransferSend update(uint32_t nowMs) {
        FirmwareTransferSend send;
        if (!inProgress()) {
            return send;
        }
        if (!sendNow_) {
            if (nowMs - lastSendMs_ < timeoutFor(state_)) {
                return send;
            }
            if (++retries_ > config_.maxRetries) {
                fail(FirmwareTransferFailure::NoResponse, FirmwareTransferStatus::Ok);
                return send;
            }
        }
        sendNow_ = false;
        lastSendMs_ = nowMs;
        switch (state_) {
        case FirmwareTransferState::Offering:
            send.kind = FirmwareTransferSendKind::Offer;
            break;
        case FirmwareTransferState::Sending:
            send.kind = FirmwareTransferSendKind::Chunk;
            send.offset = next_;
            send.length = static_cast<uint16_t>(total_ - next_ < config_.chunkSize ? total_ - next_ : config_.chunkSize);
            break;
        case FirmwareTransferState::Finishing:
            send.kind = FirmwareTransferSendKind::Finish;
            break;
        default:
            break;
        }
        return send;
    }

    void onOfferReply(uint32_t transferId, FirmwareTransferStatus status) {
        if (state_ != FirmwareTransferState::Offering || transferId != id_) {
            return;
        }
        if (status != FirmwareTransferStatus::Ok) {
            fail(FirmwareTransferFailure::Refused, status);
            return;
        }
        state_ = total_ == 0 ? FirmwareTransferState::Finishing : FirmwareTransferState::Sending;
        retries_ = 0;
        sendNow_ = true;
    }

    void onChunkAck(uint32_t transferId, uint32_t nextOffset, FirmwareTransferStatus status) {
        if (state_ != FirmwareTransferState::Sending || transferId != id_) {
            return;
        }
        if (status != FirmwareTransferStatus::Ok) {
            fail(FirmwareTransferFailure::RemoteError, status);
            return;
        }
        if (nextOffset > total_) {
            fail(FirmwareTransferFailure::RemoteError, FirmwareTransferStatus::UnknownTransfer);
            return;
        }
        if (nextOffset == next_) {
            return; // duplicate acknowledgement of a resent chunk; the timeout covers a genuine repeat request
        }
        next_ = nextOffset; // forward, or back if the remote missed something
        retries_ = 0;
        sendNow_ = true;
        if (next_ == total_) {
            state_ = FirmwareTransferState::Finishing;
        }
    }

    void onResult(uint32_t transferId, FirmwareTransferStatus status) {
        if (state_ != FirmwareTransferState::Finishing || transferId != id_) {
            return;
        }
        if (status == FirmwareTransferStatus::Ok) {
            state_ = FirmwareTransferState::Succeeded;
        } else {
            fail(FirmwareTransferFailure::RemoteError, status);
        }
    }

    void cancel() {
        if (inProgress()) {
            fail(FirmwareTransferFailure::Cancelled, FirmwareTransferStatus::Ok);
        }
    }

    FirmwareTransferState state() const { return state_; }
    bool inProgress() const {
        return state_ == FirmwareTransferState::Offering || state_ == FirmwareTransferState::Sending || state_ == FirmwareTransferState::Finishing;
    }
    FirmwareTransferFailure failure() const { return failure_; }
    FirmwareTransferStatus remoteStatus() const { return remoteStatus_; }
    uint32_t transferId() const { return id_; }
    uint32_t totalSize() const { return total_; }
    uint32_t bytesAcknowledged() const { return next_; }
    uint8_t progressPercent() const { return total_ == 0 ? 100 : static_cast<uint8_t>((static_cast<uint64_t>(next_) * 100U) / total_); }

private:
    uint32_t timeoutFor(FirmwareTransferState state) const {
        return state == FirmwareTransferState::Offering ? config_.offerTimeoutMs
               : state == FirmwareTransferState::Finishing ? config_.finishTimeoutMs
                                                           : config_.chunkTimeoutMs;
    }
    void fail(FirmwareTransferFailure failure, FirmwareTransferStatus status) {
        state_ = FirmwareTransferState::Failed;
        failure_ = failure;
        remoteStatus_ = status;
    }

    FirmwareTransferConfig config_;
    FirmwareTransferState state_ = FirmwareTransferState::Idle;
    FirmwareTransferFailure failure_ = FirmwareTransferFailure::None;
    FirmwareTransferStatus remoteStatus_ = FirmwareTransferStatus::Ok;
    uint32_t id_ = 0;
    uint32_t total_ = 0;
    uint32_t next_ = 0;
    uint32_t lastSendMs_ = 0;
    uint8_t retries_ = 0;
    bool sendNow_ = false;
};

// --- Remote side ---
// Tracks which bytes have arrived in order and whether the image is remote firmware. The caller writes the
// accepted bytes to flash and acknowledges with nextOffset().

class FirmwareTransferReceiver final {
public:
    FirmwareTransferReceiver() : identity_(KILNMANAGER_REMOTE_FIRMWARE_PREFIX) {}

    // A new offer replaces any unfinished transfer (the controller restarted it). Same id: a resent offer.
    FirmwareTransferStatus onOffer(uint32_t transferId, uint32_t totalSize, uint32_t slotSize) {
        if (active_ && transferId == id_) {
            return FirmwareTransferStatus::Ok;
        }
        if (slotSize == 0) {
            return FirmwareTransferStatus::NoUpdateSlot;
        }
        if (totalSize == 0 || totalSize > slotSize) {
            return FirmwareTransferStatus::TooLarge;
        }
        active_ = true;
        finished_ = false;
        id_ = transferId;
        total_ = totalSize;
        next_ = 0;
        identity_.reset();
        return FirmwareTransferStatus::Ok;
    }

    bool isNewOffer(uint32_t transferId) const { return !active_ || transferId != id_; }

    // Returns true when these bytes are the next ones in order and should be written to flash.
    bool acceptChunk(uint32_t transferId, uint32_t offset, const uint8_t* data, uint16_t length) {
        if (!active_ || finished_ || transferId != id_ || offset != next_ || length == 0 || length > kFirmwareChunkMaxData ||
            static_cast<uint64_t>(offset) + length > total_) {
            return false; // duplicate, out of order, or not ours: acknowledge nextOffset() so the sender resyncs
        }
        identity_.feed(data, length);
        next_ += length;
        return true;
    }

    // Whether the transfer may be finished: all bytes in and the image identifies as remote firmware.
    FirmwareTransferStatus onFinish(uint32_t transferId) const {
        if (!active_ || transferId != id_) return FirmwareTransferStatus::UnknownTransfer;
        if (next_ != total_) return FirmwareTransferStatus::Incomplete;
        if (!identity_.found()) return FirmwareTransferStatus::WrongImage;
        return FirmwareTransferStatus::Ok;
    }

    void markFinished() { finished_ = true; }
    void abandon() { active_ = false; finished_ = false; }

    bool active() const { return active_; }
    bool finished() const { return finished_; }
    bool knows(uint32_t transferId) const { return active_ && transferId == id_; }
    uint32_t transferId() const { return id_; }
    uint32_t nextOffset() const { return next_; }
    uint32_t totalSize() const { return total_; }
    uint8_t progressPercent() const { return total_ == 0 ? 0 : static_cast<uint8_t>((static_cast<uint64_t>(next_) * 100U) / total_); }
    const char* incomingVersion() const { return identity_.version(); }

private:
    FirmwareIdentityScanner identity_;
    bool active_ = false;
    bool finished_ = false;
    uint32_t id_ = 0;
    uint32_t total_ = 0;
    uint32_t next_ = 0;
};
