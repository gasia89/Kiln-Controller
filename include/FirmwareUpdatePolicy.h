#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Hardware-independent rules for firmware updates (host-tested). FirmwareUpdater applies them on the
// controller. Everything below except the update gate is header-only so the remote firmware (which builds
// against this include folder but not its sources) can share it.

// --- When an update may be installed ---
// Installing blocks the control loop for the whole upload and ends in a restart, so it is only allowed
// while the kiln is doing nothing: no hold, no profile in progress (running or paused), no manual power,
// output at 0 %, and not still hot. With no valid temperature the heat check is skipped, so a kiln with
// a failed thermocouple can still be updated. Sending firmware to the remote uses the same gate: the
// remote (and its E-stop) is out of action while it installs.
enum class FirmwareUpdateBlock : uint8_t {
    None = 0,
    AutomaticHold,
    ProfileInProgress,
    ManualPower,
    OutputOn,
    KilnHot
};

struct FirmwareUpdateInputs {
    bool automaticHold = false;
    bool profileInProgress = false; // running or paused
    bool manualPowerOn = false;
    float outputPercent = 0.0F;
    bool temperatureValid = false;
    float temperatureFahrenheit = 0.0F;
};

constexpr float kFirmwareUpdateMaxTemperatureFahrenheit = 150.0F; // same as the firing log's cool-down end

FirmwareUpdateBlock firmwareUpdateBlock(const FirmwareUpdateInputs& inputs,
                                        float maxTemperatureFahrenheit = kFirmwareUpdateMaxTemperatureFahrenheit);
const char* firmwareUpdateBlockMessage(FirmwareUpdateBlock block);

// --- Accepting a new firmware after it boots ---
// After an over-the-air install the bootloader runs the new image "pending verification". It is kept only
// once it has run for healthyAfterMs and is healthy (controller: reachable on Wi-Fi; remote: talking to its
// kiln). If that has not happened by deadlineMs it is rolled back. A crash or watchdog reset before
// acceptance also rolls back (the bootloader does that).
struct BootValidationConfig {
    uint32_t healthyAfterMs = 60UL * 1000UL;
    uint32_t deadlineMs = 5UL * 60UL * 1000UL;
};

enum class BootValidationAction : uint8_t { None = 0, MarkValid, RollBack };

class BootValidation final {
public:
    explicit BootValidation(bool pendingVerification, const BootValidationConfig& config = BootValidationConfig())
        : config_(config), pending_(pendingVerification) {}

    // Returns MarkValid or RollBack once, then None.
    BootValidationAction update(uint32_t nowMs, bool healthy) {
        if (!pending_) {
            return BootValidationAction::None;
        }
        if (nowMs >= config_.healthyAfterMs && healthy) {
            pending_ = false;
            return BootValidationAction::MarkValid;
        }
        if (nowMs >= config_.deadlineMs) {
            pending_ = false;
            return BootValidationAction::RollBack;
        }
        return BootValidationAction::None;
    }
    bool pending() const { return pending_; }
    const BootValidationConfig& config() const { return config_; }

private:
    BootValidationConfig config_;
    bool pending_;
};

// --- Reporting what happened to the last update ---
// Stored across restarts so the firmware page can say whether an update stuck. The old firmware writes
// Installing before restarting; the new one writes OnTrial when it boots and Succeeded once accepted.
// If a boot that is not on trial finds Installing or OnTrial, the new firmware never got accepted: the
// bootloader (after a crash or reset) or the trial deadline put the previous firmware back.
enum class FirmwareUpdateResult : uint8_t { None = 0, Installing, OnTrial, Succeeded, RolledBack };

inline FirmwareUpdateResult firmwareUpdateResultAtBoot(FirmwareUpdateResult stored, bool pendingVerification) {
    if (pendingVerification) {
        return FirmwareUpdateResult::OnTrial;
    }
    if (stored == FirmwareUpdateResult::Installing || stored == FirmwareUpdateResult::OnTrial) {
        return FirmwareUpdateResult::RolledBack;
    }
    return stored;
}

inline const char* firmwareUpdateResultName(FirmwareUpdateResult result) {
    switch (result) {
    case FirmwareUpdateResult::None: return "none";
    case FirmwareUpdateResult::Installing: return "installing";
    case FirmwareUpdateResult::OnTrial: return "on_trial";
    case FirmwareUpdateResult::Succeeded: return "succeeded";
    case FirmwareUpdateResult::RolledBack: return "rolled_back";
    }
    return "none";
}

// --- Recognising firmware images ---
// Each firmware embeds an identity string "<PREFIX><version>;" (e.g. "KILNMANAGER-REMOTE-FIRMWARE-IMAGE:0.2.0;")
// and keeps it referenced. An upload is accepted only if it contains its device's prefix followed by a
// plausible version and ';'. A binary that merely searches for another device's prefix holds that prefix
// followed by '\0', which never passes, so neither device's firmware can be installed on the other.
// The controller's original 0.5.x marker had no version; newer images still contain it as a prefix.
constexpr size_t kFirmwareVersionMaxLength = 23;

class FirmwareIdentityScanner final {
public:
    explicit FirmwareIdentityScanner(const char* prefix) : prefix_(prefix), prefixLength_(strlen(prefix)) {}

    void feed(const uint8_t* data, size_t length) {
        for (size_t i = 0; i < length && !found_; ++i) {
            feedChar(static_cast<char>(data[i]));
        }
    }
    bool found() const { return found_; }
    const char* version() const { return version_; } // valid once found()
    void reset() {
        matched_ = 0;
        versionLength_ = 0;
        capturing_ = false;
        found_ = false;
        version_[0] = '\0';
    }

private:
    static bool versionChar(char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_' || c == '+';
    }

    void feedChar(char c) {
        if (capturing_) {
            if (c == ';' && versionLength_ > 0) {
                version_[versionLength_] = '\0';
                found_ = true;
                return;
            }
            if (versionChar(c) && versionLength_ < kFirmwareVersionMaxLength) {
                version_[versionLength_++] = c;
                return;
            }
            // Not an identity after all (e.g. the prefix followed by '\0'); keep looking.
            capturing_ = false;
            versionLength_ = 0;
            matched_ = 0;
        }
        // Prefix search; on a mismatch fall back to the longest prefix border that still matches.
        while (matched_ > 0 && c != prefix_[matched_]) {
            size_t border = matched_ - 1;
            while (border > 0 && memcmp(prefix_, prefix_ + (matched_ - border), border) != 0) {
                --border;
            }
            matched_ = border;
        }
        if (c == prefix_[matched_]) {
            ++matched_;
            if (matched_ == prefixLength_) {
                capturing_ = true;
                versionLength_ = 0;
                matched_ = 0;
            }
        }
    }

    const char* prefix_;
    size_t prefixLength_;
    size_t matched_ = 0;
    bool capturing_ = false;
    bool found_ = false;
    size_t versionLength_ = 0;
    char version_[kFirmwareVersionMaxLength + 1] = {};
};
