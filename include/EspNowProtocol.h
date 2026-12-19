#pragma once

#include <stdint.h>
#include <stddef.h>

#pragma pack(push, 1)

constexpr uint8_t kEspNowMagic0 = 'K';
constexpr uint8_t kEspNowMagic1 = 'M';
constexpr uint8_t kEspNowProtocolVersion = 1;

enum class EspNowMessageType : uint8_t {
    DiscoveryPing    = 0x01,
    DiscoveryPong    = 0x02,
    PairRequest      = 0x03,
    PairResponse     = 0x04,
    Telemetry        = 0x10,
    HeartbeatAck     = 0x11,
    CommandAction    = 0x20,
    CommandAck       = 0x21,
    ProfileListReq   = 0x30,
    ProfileListResp  = 0x31,
    ProfileChunkTx   = 0x32,
    ProfileChunkAck  = 0x33,
    // Remote firmware update (Kiln -> paired Remote); see FirmwareTransfer.h. Stable contract: append only.
    RemoteFwOffer      = 0x40,
    RemoteFwOfferReply = 0x41,
    RemoteFwChunk      = 0x42,
    RemoteFwChunkAck   = 0x43,
    RemoteFwFinish     = 0x44,
    RemoteFwResult     = 0x45,
    EmergencyStop    = 0xFF
};

struct EspNowPacketHeader {
    uint8_t magic[2];        // 'K', 'M'
    uint8_t protocolVersion; // 1
    EspNowMessageType msgType;
    uint16_t sequenceNumber;
    uint16_t payloadLength;
};

// Discovery Ping (Remote -> Broadcast)
struct EspNowDiscoveryPingPayload {
    uint8_t remoteMac[6];
    char remoteName[20];
};

// Discovery Pong (Kiln -> Remote)
struct EspNowDiscoveryPongPayload {
    uint8_t kilnMac[6];
    char kilnName[24];
    uint8_t hardwareVersion;
    uint8_t firmwareVersion;
    uint8_t sensorCount;
    uint8_t isPaired;
    uint8_t wifiChannel;        // Kiln's actual Wi-Fi channel (0 = unknown). Appended; older kilns omit it
};

// Pairing Request (Remote -> Kiln)
struct EspNowPairRequestPayload {
    uint8_t remoteMac[6];
    char remoteAlias[20];
};

// Pairing Response (Kiln -> Remote)
struct EspNowPairResponsePayload {
    uint8_t success; // 1 = paired, 0 = rejected/busy
    char kilnName[24];
};

// Kiln Run State Enum for Telemetry
enum class KilnState : uint8_t {
    Idle           = 0,
    Manual         = 1,
    AutomaticHold  = 2,
    ProfileRunning = 3,
    Paused         = 4,
    Completed      = 5,
    Fault          = 6,
    Stopped        = 7
};

// Real-time Telemetry (Kiln -> Remote, ~1 Hz)
struct EspNowTelemetryPayload {
    uint32_t uptimeSeconds;
    float currentTempC[2];      // Sensor 0 (Top), Sensor 1 (Bottom)
    float targetTempC;
    uint8_t sensorValidityMask; // Bit 0: Sensor 0, Bit 1: Sensor 1
    KilnState kilnState;
    uint8_t ssrDutyPercent;     // Shared duty for both SSRs, 0-100%
    char activeProfileId[16];   // Active running profile ID (null-terminated)
    char activeProfileName[32]; // Active profile name (e.g. "Bisque Cone 04")
    char activeSegmentName[24]; // Active segment name (e.g. "Ramp to 220 F")
    uint8_t activeSegmentIndex; // Current profile step (0-based)
    uint8_t totalSegments;      // Total steps in profile
    uint32_t segmentElapsedSec; // Elapsed in current step
    uint32_t totalElapsedSec;   // Total firing time elapsed
    uint32_t totalDurationSec;  // Total estimated firing duration in seconds
    uint32_t faultFlags;        // Safety fault bitmask (SafetyFault bits from SafetyMonitor.h)
    uint8_t wifiChannel;        // Kiln's actual Wi-Fi channel (0 = unknown). Remotes tune to it: adjacent-channel
                                // leakage lets a nearby remote hear the kiln several channels away, but not reliably reply
    uint8_t debugMode;          // 1 while the kiln's debug mode is on (see DebugMode.h)
};

// Remote Control Command Actions
enum class RemoteCommand : uint8_t {
    Stop             = 0x00,
    StartProfile     = 0x01,
    PauseProfile     = 0x02,
    ResumeProfile    = 0x03,
    SetManualPower   = 0x04,
    SetAutomaticHold = 0x05,
    ClearFaults      = 0x06,
    SetDebugMode     = 0x07  // data.debugMode.enabled: 1 on, 0 off (paired remote only)
};

// Command Action (Remote -> Kiln)
struct EspNowCommandPayload {
    RemoteCommand cmd;
    union {
        struct {
            char profileId[16];
        } startProfile;
        struct {
            uint8_t powerPercent; // 0-100%
        } manualPower;
        struct {
            uint8_t enabled;
        } debugMode;
        struct {
            float holdTempCelsius;
        } automaticHold;
    } data;
};

// Command rejection reasons carried in EspNowCommandAckPayload::errorCode
enum class CommandError : uint8_t {
    None            = 0,
    StartFailed     = 1,   // Profile found but the controller refused to start it (e.g. no valid sensor)
    ProfileNotFound = 3,   // Requested profile ID does not exist; nothing was started
    NotPaired       = 4,   // Sender is not this kiln's paired master remote
    NotSupported    = 5,   // Command recognised but not implemented yet
    InvalidPayload  = 6,
    SafetyInhibited = 7,   // Heating refused: a safety fault is latched or a thermocouple is not reading
    TargetTooHigh   = 8,   // Requested target exceeds the kiln's safety maximum
    FaultNotCleared = 9,   // ClearFaults refused: kiln still too hot or sensors not reading
    Unknown         = 255
};

// Command Acknowledgment (Kiln -> Remote)
struct EspNowCommandAckPayload {
    RemoteCommand cmd;
    uint8_t success; // 1 = accepted, 0 = rejected
    uint8_t errorCode; // CommandError
};

// Heartbeat (Remote -> Kiln, ~1 Hz, message type HeartbeatAck).
// The paired remote sends it while it is running; the kiln reports the link as active while
// keepalives arrive. Link loss is status only: it never changes what the kiln is doing.
// Remotes from 2026-12-19 on carry EspNowRemoteStatusPayload; older remotes send no payload.
constexpr uint32_t kEspNowRemoteLinkTimeoutMs = 5000;

constexpr uint8_t kRemoteFirmwareUpdateProtocol = 1; // RemoteFw* messages as defined here

struct EspNowRemoteStatusPayload {
    char firmwareVersion[24];  // running version (null-terminated)
    uint8_t updateProtocol;    // 0: no wireless updates; 1: understands the RemoteFw* messages
    uint8_t updateResult;      // FirmwareUpdateResult of the last update
    uint8_t updateFailure;     // RemoteUpdateFailure, when updateResult is RolledBack
    uint8_t reserved;
    uint16_t trialElapsedSec;  // on trial: seconds since boot
    uint16_t trialHealthySec;  // on trial: seconds needed (0 when not on trial)
    char lastUpdateFrom[24];   // version the last update replaced
    char lastUpdateTo[24];     // version the last update tried to install ("" if it never started)
};

struct EspNowRemoteFwOfferPayload {
    uint32_t transferId;
    uint32_t totalSize;
    char version[24];          // version being sent, for the remote's progress screen
};

struct EspNowRemoteFwOfferReplyPayload {
    uint32_t transferId;
    uint8_t status;            // FirmwareTransferStatus
};

// Sent as the 10-byte header plus `length` data bytes.
struct EspNowRemoteFwChunkPayload {
    uint32_t transferId;
    uint32_t offset;
    uint16_t length;
    uint8_t data[200];         // kFirmwareChunkMaxData
};
constexpr uint16_t kEspNowRemoteFwChunkHeaderSize = 10;

struct EspNowRemoteFwChunkAckPayload {
    uint32_t transferId;
    uint32_t nextOffset;       // next byte the remote wants
    uint8_t status;            // FirmwareTransferStatus
};

struct EspNowRemoteFwFinishPayload {
    uint32_t transferId;
};

// After Ok the remote restarts into the new firmware (on trial).
struct EspNowRemoteFwResultPayload {
    uint32_t transferId;
    uint8_t status;            // FirmwareTransferStatus
};

// Emergency Stop (Remote -> Kiln / Broadcast)
struct EspNowEmergencyStopPayload {
    uint8_t initiatorMac[6];
    uint32_t reasonCode;
};

#pragma pack(pop)
