#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_sleep.h>
#include <driver/gpio.h>
#include "DFRobot_GDL.h"
#include "DFRobot_Touch.h"
#include "EspNowProtocol.h"
#include "RemoteFirmwareReceiver.h"
#include "RemoteVersion.h"

#include <Preferences.h>

// Wireless firmware updates from the paired kiln (see RemoteFirmwareReceiver).
RemoteFirmwareReceiver firmwareReceiver;

// This remote's debug mode (Settings screen, saved in NVS "remote"/"debug"). When on, the serial log
// also gets the 5 s status line, touch coordinates and button actions. Pairing, channel changes,
// updates, sleep and errors are always logged. Each kiln has its own debug mode, set from the same
// screen (RemoteCommand::SetDebugMode).
bool remoteDebug = false;
#define DEBUG_PRINTF(...) do { if (remoteDebug) Serial.printf(__VA_ARGS__); } while (0)
#define DEBUG_PRINTLN(text) do { if (remoteDebug) Serial.println(text); } while (0)

void loadRemoteDebug() {
    Preferences prefs;
    if (prefs.begin("remote", true)) {
        remoteDebug = prefs.getBool("debug", false);
        prefs.end();
    }
}

void saveRemoteDebug() {
    Preferences prefs;
    if (prefs.begin("remote", false)) {
        prefs.putBool("debug", remoteDebug);
        prefs.end();
    }
}

// Hardware Pin Definitions for FireBeetle 2 ESP32-E (DFR0654 + DFR1092 GDI cable)
#define TFT_DC    D2    // GPIO 25
#define TFT_CS    D6    // GPIO 14
#define TFT_RST   D3    // GPIO 26
#define TFT_BL    D13   // GPIO 12 (Backlight)
#define TOUCH_RST D10   // GPIO 17
#define TOUCH_INT D11   // GPIO 16
#define SD_CS_PIN D8    // GPIO 5 (Screen MicroSD CS)

DFRobot_Touch_GT911_IPS touch(0X5D, TOUCH_RST, TOUCH_INT);
// Adds a bulk pixel push to the DFRobot driver. Drawing text straight to the panel sends
// three commands plus coordinates for every pixel (thousands per card), and repeated card
// redraws done that way were knocking the ST7365P out (blank screen, backlight on). Cards are
// drawn into an in-memory canvas and sent with one address window and a run of pixel data.
class PanelScreen : public DFRobot_ST7365P_320x480_HW_SPI {
public:
    using DFRobot_ST7365P_320x480_HW_SPI::DFRobot_ST7365P_320x480_HW_SPI;

    // Panel sleep (ST7365P SLPIN/SLPOUT): the controller stops scanning the glass and draws
    // microamps. The panel needs 120 ms after SLPOUT before it takes commands again.
    void panelSleep(bool sleep) {
        sendCommand(sleep ? 0x10 : 0x11);
        delay(120);
    }

    // Sends the top-left w x h region of the canvas to the panel at (x, y).
    void pushCanvas(int16_t x, int16_t y, GFXcanvas16& canvas, uint16_t w, uint16_t h) {
        const uint16_t stride = canvas.width();
        const uint16_t* pixels = canvas.getBuffer();
        if (pixels == nullptr || w > stride || h > canvas.height()) {
            return;
        }
        static uint8_t row[480 * 3];
        if (w > 480) {
            return;
        }
        setDisplayArea(static_cast<uint16_t>(x), static_cast<uint16_t>(y), w, h);
        for (uint16_t r = 0; r < h; ++r) {
            for (uint16_t c = 0; c < w; ++c) {
                rgb565ToRGB666(&row[c * 3], pixels[r * stride + c]);
            }
            sendColor(row, static_cast<uint32_t>(w) * 3U);
        }
    }
};
PanelScreen screen(TFT_DC, TFT_CS, TFT_RST, TFT_BL);

// UI Color Palette (RGB565)
#define C_BG            0x0000  // Pure Black
#define C_HEADER_BG     0x18E3  // Dark slate
#define C_CARD_BG       0x10A2  // Dark charcoal
#define C_CARD_BORDER   0x4A69  // Border gray
#define C_TEXT_WHITE    0xFFFF
#define C_TEXT_GRAY     0xAD55
#define C_TEXT_MUTED    0x6B6D
#define C_ORANGE        0xFD20  // Firing orange
#define C_GREEN         0x07E0  // Status green
#define C_GREEN_BTN     0x0540  // Dark green
#define C_RED_BTN       0xC800  // Red button
#define C_CYAN          0x067F  // Cool cyan
#define C_YELLOW        0xFFE0  // Warning yellow
#define C_BLUE          0x021F  // Accent blue

// View Navigation Modes
enum class ViewMode {
    Grid,
    Detail,
    Settings
};

const char* viewName();

ViewMode currentView = ViewMode::Grid;
bool viewNeedsRedraw = true;
uint32_t viewSwitchedAtMs = 0;

// Remote State & Discovered Kilns
struct DiscoveredKiln {
    uint8_t mac[6] = {};
    char name[24] = "Unknown Kiln";
    uint32_t lastSeenMs = 0;
    bool active = false;
    uint8_t channel = 1;
    bool paired = false;          // Kiln accepted us as its master remote
    bool pairRejected = false;    // Kiln is paired to a different remote (read-only for us)
    uint32_t lastPairAttemptMs = 0;
    EspNowTelemetryPayload telemetry = {};
};

constexpr size_t kMaxKilns = 4;
DiscoveredKiln kilns[kMaxKilns];
size_t selectedKilnIndex = 0;
uint32_t lastPingMs = 0;
uint32_t lastTelemetryUiUpdateMs = 0;
uint8_t currentChannel = 1;
uint8_t manualPowerSelection = 50;   // Power MANUAL turns on with; the -10/-1/+1/+10 keys change it
bool detailNeedsRefresh = false;     // Set by touch handlers to redraw the detail cards on the next UI tick
uint16_t txSequenceNumber = 0;

constexpr uint32_t kPairRetryMs = 2000;
constexpr uint32_t kPairRejectedRetryMs = 10000;
constexpr uint32_t kHeartbeatIntervalMs = 1000;

// Guards concurrent access to kilns[] between the ESP-NOW receive task and the main loop
portMUX_TYPE kilnsMux = portMUX_INITIALIZER_UNLOCKED;

const uint8_t kBroadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// Touch Coordinate Struct & Debounce
struct TouchPoint {
    int id = -1;
    int x = 0;
    int y = 0;
    bool pressed = false;
};

bool lastTouchPressed = false;

// Helper Functions
float celsiusToFahrenheit(float c) {
    return (c * 9.0F / 5.0F) + 32.0F;
}

void formatDuration(uint32_t totalSec, char* out, size_t outSize) {
    uint32_t h = totalSec / 3600;
    uint32_t m = (totalSec % 3600) / 60;
    uint32_t s = totalSec % 60;
    snprintf(out, outSize, "%02luh %02lum %02lus", static_cast<unsigned long>(h), static_cast<unsigned long>(m), static_cast<unsigned long>(s));
}

const char* kilnStateToString(KilnState state) {
    switch (state) {
        case KilnState::Idle: return "IDLE";
        case KilnState::Manual: return "MANUAL";
        case KilnState::AutomaticHold: return "AUTO HOLD";
        case KilnState::ProfileRunning: return "RUNNING";
        case KilnState::Paused: return "PAUSED";
        case KilnState::Completed: return "COMPLETE";
        case KilnState::Fault: return "FAULT";
        case KilnState::Stopped: return "STOPPED";
        default: return "STANDBY";
    }
}

uint16_t kilnStateToColor(KilnState state) {
    switch (state) {
        case KilnState::ProfileRunning: return C_GREEN;
        case KilnState::Manual: return C_ORANGE;
        case KilnState::Paused: return C_YELLOW;
        case KilnState::Completed: return C_CYAN;
        case KilnState::Fault:
        case KilnState::Stopped: return C_RED_BTN;
        default: return C_TEXT_GRAY;
    }
}

TouchPoint readTouch() {
    TouchPoint pt;
    String raw = touch.scan();
    if (raw.length() > 0 && !raw.startsWith("255")) {
        int id = 0, rx = 0, ry = 0, w = 0, h = 0;
        if (sscanf(raw.c_str(), "%d,%d,%d,%d,%d", &id, &rx, &ry, &w, &h) >= 3) {
            pt.id = id;
            // With touch rotation 0, rx is mirrored (319 - rawX), ry is rawY (0..479).
            // Landscape X = ry (0..479), Landscape Y = (319 - rx) (0..319).
            pt.x = ry;
            pt.y = 319 - rx;
            if (pt.x < 0) pt.x = 0;
            if (pt.x > 479) pt.x = 479;
            if (pt.y < 0) pt.y = 0;
            if (pt.y > 319) pt.y = 319;
            pt.pressed = true;
            DEBUG_PRINTF("[TOUCH] X: %d, Y: %d\n", pt.x, pt.y);
        }
    }
    return pt;
}

bool ensurePeer(const uint8_t* peerMac) {
    if (esp_now_is_peer_exist(peerMac)) {
        return true;
    }
    esp_now_peer_info_t peerInfo = {};
    memcpy(peerInfo.peer_addr, peerMac, 6);
    peerInfo.channel = 0;
    peerInfo.encrypt = false;
    return esp_now_add_peer(&peerInfo) == ESP_OK;
}

// Unicast delivery results from the radio (MAC-level ack from the peer), for the status line.
volatile uint32_t txDelivered = 0;
volatile uint32_t txUndelivered = 0;
void onDataSent(const uint8_t* mac, esp_now_send_status_t status) {
    if (mac != nullptr && mac[0] == 0xFF && mac[1] == 0xFF) {
        return; // broadcasts are never acknowledged
    }
    if (status == ESP_NOW_SEND_SUCCESS) {
        ++txDelivered;
    } else {
        ++txUndelivered;
    }
}

void sendRemotePacket(const uint8_t* destMac, EspNowMessageType msgType, const void* payload, uint16_t payloadLen) {
    if (!ensurePeer(destMac)) {
        return;
    }

    uint8_t buffer[250];
    if (sizeof(EspNowPacketHeader) + payloadLen > sizeof(buffer)) {
        return;
    }

    EspNowPacketHeader header = {};
    header.magic[0] = kEspNowMagic0;
    header.magic[1] = kEspNowMagic1;
    header.protocolVersion = kEspNowProtocolVersion;
    header.msgType = msgType;
    header.sequenceNumber = ++txSequenceNumber;
    header.payloadLength = payloadLen;

    memcpy(buffer, &header, sizeof(EspNowPacketHeader));
    if (payload != nullptr && payloadLen > 0) {
        memcpy(buffer + sizeof(EspNowPacketHeader), payload, payloadLen);
    }

    const esp_err_t result = esp_now_send(destMac, buffer, sizeof(EspNowPacketHeader) + payloadLen);
    if (result != ESP_OK) {
        static uint32_t lastErrorLogMs = 0;
        if (millis() - lastErrorLogMs >= 5000) { // rate-limited: heartbeats go out every second
            lastErrorLogMs = millis();
            Serial.printf("[TX] esp_now_send(type %u) failed: %s (0x%x)\n", static_cast<unsigned>(msgType), esp_err_to_name(result),
                static_cast<unsigned>(result));
        }
    }
}

void sendDiscoveryPing() {
    EspNowDiscoveryPingPayload ping = {};
    WiFi.macAddress(ping.remoteMac);
    strncpy(ping.remoteName, "KilnRemote-V1", sizeof(ping.remoteName) - 1);
    sendRemotePacket(kBroadcastMac, EspNowMessageType::DiscoveryPing, &ping, sizeof(ping));
}

void sendPairRequest(const uint8_t* kilnMac) {
    EspNowPairRequestPayload req = {};
    WiFi.macAddress(req.remoteMac);
    strncpy(req.remoteAlias, "KilnRemote-V1", sizeof(req.remoteAlias) - 1);
    sendRemotePacket(kilnMac, EspNowMessageType::PairRequest, &req, sizeof(req));
}

void sendKilnCommandTo(size_t index, RemoteCommand cmd, uint8_t param = 0) {
    if (index >= kMaxKilns) {
        return;
    }
    if (!kilns[index].active) {
        return;
    }
    // Kilns only accept control commands from their paired master remote. Stop is always allowed.
    if (cmd != RemoteCommand::Stop && !kilns[index].paired) {
        Serial.printf(">>> [CMD] Kiln %s is not paired with this remote; command ignored <<<\n", kilns[index].name);
        return;
    }

    EspNowCommandPayload payload = {};
    payload.cmd = cmd;

    if (cmd == RemoteCommand::StartProfile) {
        // TODO(Phase 4): pick from the kiln's profile list once ProfileListReq/Resp exists.
        // The kiln rejects unknown IDs (CommandError::ProfileNotFound) rather than substituting one.
        strncpy(payload.data.startProfile.profileId, "1", sizeof(payload.data.startProfile.profileId) - 1);
    } else if (cmd == RemoteCommand::SetManualPower) {
        payload.data.manualPower.powerPercent = param;
    } else if (cmd == RemoteCommand::SetDebugMode) {
        payload.data.debugMode.enabled = param;
    }

    sendRemotePacket(kilns[index].mac, EspNowMessageType::CommandAction, &payload, sizeof(payload));
}

void sendKilnCommand(RemoteCommand cmd, uint8_t param = 0) {
    sendKilnCommandTo(selectedKilnIndex, cmd, param);
}

// Returns the slot holding this MAC, or claims the first free slot. Caller holds kilnsMux.
// Returns kMaxKilns when the table is full. Sets isNew when a slot was claimed.
size_t findOrClaimKilnSlotLocked(const uint8_t* mac, bool& isNew) {
    isNew = false;
    for (size_t i = 0; i < kMaxKilns; ++i) {
        if (kilns[i].active && memcmp(kilns[i].mac, mac, 6) == 0) {
            return i;
        }
    }
    for (size_t i = 0; i < kMaxKilns; ++i) {
        if (!kilns[i].active) {
            kilns[i] = DiscoveredKiln();
            memcpy(kilns[i].mac, mac, 6);
            snprintf(kilns[i].name, sizeof(kilns[i].name), "Kiln #%u", static_cast<unsigned>(i + 1));
            kilns[i].active = true;
            kilns[i].channel = currentChannel;
            isNew = true;
            return i;
        }
    }
    return kMaxKilns;
}

// Channel a kiln says it is on, set from the receive callback and applied on the main loop.
// A remote close to a kiln can hear it several channels away (adjacent-channel leakage) and stop
// hopping there; the kiln then misses most of what the remote sends. Kilns report their real channel.
volatile uint8_t reportedKilnChannel = 0;

void noteKilnChannel(uint8_t channel) {
    if (channel >= 1 && channel <= 13) {
        reportedKilnChannel = channel;
    }
}

// ESP-NOW Receive Callback (runs on the Wi-Fi task; keep it short)
void onDataRecv(const uint8_t* senderMac, const uint8_t* data, int dataLen) {
    if (dataLen < static_cast<int>(sizeof(EspNowPacketHeader))) {
        return;
    }

    const auto* header = reinterpret_cast<const EspNowPacketHeader*>(data);
    if (header->magic[0] != kEspNowMagic0 || header->magic[1] != kEspNowMagic1) {
        return;
    }

    const uint8_t* payloadPtr = data + sizeof(EspNowPacketHeader);
    uint16_t payloadLen = header->payloadLength;
    if (sizeof(EspNowPacketHeader) + payloadLen > static_cast<size_t>(dataLen)) {
        return; // Truncated frame
    }
    if (firmwareReceiver.takeFromCallback(senderMac, data, dataLen)) {
        return; // firmware update message: handled on the loop task
    }

    bool isNew = false;
    size_t slot = kMaxKilns;

    if (header->msgType == EspNowMessageType::DiscoveryPong) {
        if (payloadLen >= offsetof(EspNowDiscoveryPongPayload, wifiChannel)) {
            EspNowDiscoveryPongPayload pong = {};
            memcpy(&pong, payloadPtr, payloadLen < sizeof(pong) ? payloadLen : sizeof(pong));
            pong.kilnName[sizeof(pong.kilnName) - 1] = '\0';
            noteKilnChannel(pong.wifiChannel);
            portENTER_CRITICAL(&kilnsMux);
            slot = findOrClaimKilnSlotLocked(senderMac, isNew);
            if (slot < kMaxKilns) {
                strncpy(kilns[slot].name, pong.kilnName, sizeof(kilns[slot].name) - 1);
                kilns[slot].name[sizeof(kilns[slot].name) - 1] = '\0';
                kilns[slot].lastSeenMs = millis();
            }
            portEXIT_CRITICAL(&kilnsMux);
        }
    } else if (header->msgType == EspNowMessageType::Telemetry) {
        if (payloadLen >= 28) {
            EspNowTelemetryPayload telem = {};
            size_t copyBytes = (payloadLen < sizeof(EspNowTelemetryPayload)) ? payloadLen : sizeof(EspNowTelemetryPayload);
            memcpy(&telem, payloadPtr, copyBytes);

            // Guarantee null-termination regardless of sender framing/truncation
            telem.activeProfileId[sizeof(telem.activeProfileId) - 1] = '\0';
            telem.activeProfileName[sizeof(telem.activeProfileName) - 1] = '\0';
            telem.activeSegmentName[sizeof(telem.activeSegmentName) - 1] = '\0';
            noteKilnChannel(telem.wifiChannel); // 0 (absent) from older kilns

            portENTER_CRITICAL(&kilnsMux);
            slot = findOrClaimKilnSlotLocked(senderMac, isNew);
            if (slot < kMaxKilns) {
                kilns[slot].telemetry = telem;
                kilns[slot].lastSeenMs = millis();
            }
            portEXIT_CRITICAL(&kilnsMux);
        }
    } else if (header->msgType == EspNowMessageType::PairResponse) {
        if (payloadLen >= sizeof(EspNowPairResponsePayload)) {
            EspNowPairResponsePayload resp;
            memcpy(&resp, payloadPtr, sizeof(resp));
            portENTER_CRITICAL(&kilnsMux);
            slot = findOrClaimKilnSlotLocked(senderMac, isNew);
            if (slot < kMaxKilns) {
                kilns[slot].paired = resp.success != 0;
                kilns[slot].pairRejected = resp.success == 0;
                kilns[slot].lastSeenMs = millis();
            }
            portEXIT_CRITICAL(&kilnsMux);
            Serial.printf("[PAIR] Kiln %02X:%02X:%02X:%02X:%02X:%02X %s\n", senderMac[0], senderMac[1], senderMac[2],
                senderMac[3], senderMac[4], senderMac[5], resp.success ? "accepted pairing" : "rejected pairing (owned by another remote)");
        }
    } else if (header->msgType == EspNowMessageType::CommandAck) {
        if (payloadLen >= sizeof(EspNowCommandAckPayload)) {
            EspNowCommandAckPayload ack;
            memcpy(&ack, payloadPtr, sizeof(ack));
            Serial.printf("[CMD ACK] cmd=%u success=%u error=%u\n", static_cast<unsigned>(ack.cmd), ack.success, ack.errorCode);
            if (ack.errorCode == static_cast<uint8_t>(CommandError::NotPaired)) {
                portENTER_CRITICAL(&kilnsMux);
                slot = findOrClaimKilnSlotLocked(senderMac, isNew);
                if (slot < kMaxKilns) {
                    kilns[slot].paired = false; // Kiln forgot us (e.g. unpaired from its web UI); re-pair
                }
                portEXIT_CRITICAL(&kilnsMux);
            }
        }
    }

    if (isNew) {
        ensurePeer(senderMac);
    }
}

// Pairs with newly discovered kilns and keeps the link alive for paired ones.
// Runs on the main loop, never in the ESP-NOW callback.
void serviceKilnLinks(uint32_t now) {
    static uint32_t lastHeartbeatSentMs = 0;
    const bool heartbeatDue = now - lastHeartbeatSentMs >= kHeartbeatIntervalMs;
    if (heartbeatDue) {
        lastHeartbeatSentMs = now;
    }

    for (size_t i = 0; i < kMaxKilns; ++i) {
        uint8_t mac[6];
        bool active, paired, rejected, pairDue = false;
        portENTER_CRITICAL(&kilnsMux);
        active = kilns[i].active;
        paired = kilns[i].paired;
        rejected = kilns[i].pairRejected;
        memcpy(mac, kilns[i].mac, 6);
        if (active && !paired) {
            const uint32_t retryMs = rejected ? kPairRejectedRetryMs : kPairRetryMs;
            if (kilns[i].lastPairAttemptMs == 0 || now - kilns[i].lastPairAttemptMs >= retryMs) {
                kilns[i].lastPairAttemptMs = now;
                pairDue = true;
            }
        }
        portEXIT_CRITICAL(&kilnsMux);

        if (!active) {
            continue;
        }
        if (pairDue) {
            sendPairRequest(mac);
        } else if (paired && heartbeatDue) {
            // The heartbeat carries our firmware version and update state for the kiln's firmware page.
            EspNowRemoteStatusPayload status;
            firmwareReceiver.fillStatus(status, now);
            sendRemotePacket(mac, EspNowMessageType::HeartbeatAck, &status, sizeof(status));
        }
    }
}

// -------------------------------------------------------------
// UI RENDERING: GRID VIEW (FLEET OVERVIEW)
// -------------------------------------------------------------

struct CardBounds {
    int16_t x;
    int16_t y;
    int16_t w;
    int16_t h;
};

const CardBounds kGridCards[4] = {
    {10,  44, 225, 126},  // Top-Left (Kiln 0)
    {245, 44, 225, 126},  // Top-Right (Kiln 1)
    {10, 180, 225, 126},  // Bottom-Left (Kiln 2)
    {245, 180, 225, 126}   // Bottom-Right (Kiln 3)
};

// Cached State for Dirty-Checking / Zero-Flicker Updates
EspNowTelemetryPayload lastGridTelem[4] = {};
bool lastGridActive[4] = {};
uint8_t lastGridChannel = 0;

EspNowTelemetryPayload lastDetailTelem = {};
bool lastDetailActive = false;

void drawGridStaticFrame() {
    screen.fillScreen(C_BG);

    // Reset cached state to force redraw of all cards
    for (size_t i = 0; i < 4; ++i) {
        lastGridActive[i] = false;
        memset(&lastGridTelem[i], 0, sizeof(EspNowTelemetryPayload));
    }
    lastGridChannel = 0;

    // Header Bar (y: 0..34)
    screen.fillRect(0, 0, 480, 34, C_HEADER_BG);
    screen.drawFastHLine(0, 34, 480, C_ORANGE);

    screen.setTextWrap(false);
    screen.setTextSize(2);
    screen.setCursor(10, 9);
    screen.setTextColor(C_TEXT_WHITE, C_HEADER_BG);
    screen.print("KILN FLEET");

    screen.setTextSize(1);
    screen.setCursor(140, 13);
    screen.setTextColor(C_ORANGE, C_HEADER_BG);
    screen.printf("ESP-NOW (Ch %u)", currentChannel);
    lastGridChannel = currentChannel;

    // [SETTINGS] Button (x: 250..340, y: 4..30); orange while this remote's debug mode is on
    const uint16_t settingsFill = remoteDebug ? C_ORANGE : C_BLUE;
    screen.fillRect(250, 4, 90, 26, settingsFill);
    screen.drawRect(250, 4, 90, 26, C_TEXT_WHITE);
    screen.setTextSize(1);
    screen.setCursor(remoteDebug ? 262 : 271, 11);
    screen.setTextColor(remoteDebug ? C_BG : C_TEXT_WHITE, settingsFill);
    screen.print(remoteDebug ? "SETTINGS DBG" : "SETTINGS");

    // Global E-Stop Button in Header
    screen.fillRect(350, 4, 120, 26, C_RED_BTN);
    screen.drawRect(350, 4, 120, 26, C_TEXT_WHITE);
    screen.setTextSize(1);
    screen.setCursor(362, 11);
    screen.setTextColor(C_TEXT_WHITE, C_RED_BTN);
    screen.print("! GLOBAL E-STOP");

    // Draw Card Outlines
    for (size_t i = 0; i < 4; ++i) {
        const auto& b = kGridCards[i];
        screen.fillRect(b.x, b.y, b.w, b.h, C_CARD_BG);
        screen.drawRect(b.x, b.y, b.w, b.h, C_CARD_BORDER);
    }
}

// DFRobot_GDL's bundled Adafruit_GFX::setTextSize() does a line feed (x = 0, y += 10 * old size)
// when the size changes while the cursor is not at x = 0. Always call setTextSize() before setCursor().
// One reusable off-screen buffer, sized for the largest region redrawn (detail cards, 230 x 203;
// ~93 KB), allocated on first use. Grid and detail cards draw into its top-left corner.
// Prints a temperature in large text at (x, y) with small "deg F" units just after it,
// bottom-aligned with the digits. Classic font: 6 px advance and 7 px glyph height per size step.
void printTemperature(Adafruit_GFX& g, int16_t x, int16_t y, uint8_t size, float fahrenheit, uint16_t color, uint16_t bg) {
    char text[12];
    snprintf(text, sizeof(text), "%.1f", fahrenheit);
    g.setTextSize(size);
    g.setCursor(x, y);
    g.setTextColor(color, bg);
    g.print(text);
    g.setTextSize(1);
    g.setCursor(x + static_cast<int16_t>(strlen(text)) * 6 * size + 4, y + 7 * size - 7);
    g.setTextColor(C_TEXT_GRAY, bg);
    g.print("deg F");
}

GFXcanvas16& uiCanvas() {
    static GFXcanvas16 canvas(230, 203);
    static bool reported = false;
    if (!reported) {
        reported = true;
        Serial.printf("UI canvas %s; free heap %u bytes, largest block %u\n", canvas.getBuffer() ? "allocated" : "ALLOCATION FAILED",
            static_cast<unsigned>(ESP.getFreeHeap()), static_cast<unsigned>(ESP.getMaxAllocHeap()));
    }
    return canvas;
}

void updateGridTelemetry(bool forceRedraw = false) {
    // Snapshot shared state under lock before any drawing to avoid tearing against onDataRecv
    DiscoveredKiln snapshot[4];
    portENTER_CRITICAL(&kilnsMux);
    for (size_t i = 0; i < 4; ++i) {
        snapshot[i] = kilns[i];
    }
    portEXIT_CRITICAL(&kilnsMux);

    // Update Channel display in header if changed
    if (currentChannel != lastGridChannel) {
        lastGridChannel = currentChannel;
        screen.fillRect(140, 10, 100, 20, C_HEADER_BG); // stops short of SETTINGS at x 250
        screen.setTextSize(1);
        screen.setCursor(140, 13);
        screen.setTextColor(C_ORANGE, C_HEADER_BG);
        screen.printf("ESP-NOW (Ch %u)", currentChannel);
    }

    // Check if paired kiln connection has timed out (no packet for 15 seconds)
    for (size_t i = 0; i < 4; ++i) {
        if (snapshot[i].active && (millis() - snapshot[i].lastSeenMs > 15000)) {
            snapshot[i].active = false;
            portENTER_CRITICAL(&kilnsMux);
            kilns[i].active = false;
            portEXIT_CRITICAL(&kilnsMux);
        }
    }

    for (size_t i = 0; i < 4; ++i) {
        const auto& b = kGridCards[i];
        const auto& k = snapshot[i];

        bool stateChanged = (k.active != lastGridActive[i]);
        bool telemChanged = memcmp(&k.telemetry, &lastGridTelem[i], sizeof(EspNowTelemetryPayload)) != 0;

        if (!forceRedraw && !stateChanged && !telemChanged) {
            continue; // Nothing changed for this card, skip entirely!
        }

        // Cache new state
        lastGridActive[i] = k.active;
        lastGridTelem[i] = k.telemetry;

        // Draw the whole card (border included) off-screen, then send it in one write.
        GFXcanvas16& card = uiCanvas();
        if (card.getBuffer() == nullptr) {
            continue; // Out of memory; skip rather than fall back to per-pixel drawing
        }
        card.fillScreen(C_CARD_BG);
        card.drawRect(0, 0, b.w, b.h, C_CARD_BORDER);
        card.setTextWrap(false);

        if (!k.active) {
            card.setTextSize(1);
            card.setCursor(15, 35);
            card.setTextColor(C_TEXT_MUTED, C_CARD_BG);
            card.printf("Slot #%u: Empty", static_cast<unsigned>(i + 1));

            card.setCursor(15, 55);
            card.setTextColor(C_TEXT_GRAY, C_CARD_BG);
            card.printf("Searching on RF Ch %u...", currentChannel);

            card.setCursor(15, 85);
            card.setTextColor(C_TEXT_MUTED, C_CARD_BG);
            card.print("(Power on Kiln Controller)");
            screen.pushCanvas(b.x, b.y, card, b.w, b.h);
            continue;
        }

        // 1. Kiln Name & Status Badge
        // State Pill (drawn first so the name can be cut to the space left of it)
        uint16_t stateCol = kilnStateToColor(k.telemetry.kilnState);
        const char* stateStr = kilnStateToString(k.telemetry.kilnState);
        int pillW = strlen(stateStr) * 6 + 10;
        int pillX = b.w - pillW - 8;
        const int nameChars = (pillX - 6 - 10) / 12; // size-2 glyphs are 12 px wide

        card.setTextSize(2);
        card.setCursor(10, 10);
        card.setTextColor(C_ORANGE, C_CARD_BG);
        card.printf("%.*s", nameChars > 0 ? nameChars : 0, k.name);
        card.fillRect(pillX, 8, pillW, 16, 0x0000);
        card.drawRect(pillX, 8, pillW, 16, stateCol);
        card.setTextSize(1);
        card.setCursor(pillX + 5, 12);
        card.setTextColor(stateCol, 0x0000);
        card.print(stateStr);

        card.drawFastHLine(10, 30, b.w - 20, C_CARD_BORDER);

        // 2. Primary Temperature (Sensor 0): size-3 digits occupy y 38..58, 13 px above the mode line
        float primaryTempF = (k.telemetry.sensorValidityMask & 0x01) ? celsiusToFahrenheit(k.telemetry.currentTempC[0]) : 0.0F;
        printTemperature(card, 10, 38, 3, primaryTempF, C_TEXT_WHITE, C_CARD_BG);

        // 3. Profile Name or Manual Mode
        card.setTextSize(1);
        card.setCursor(10, 72);
        card.setTextColor(C_CYAN, C_CARD_BG);
        if (k.telemetry.kilnState == KilnState::Manual) {
            card.printf("Mode: Manual (%u%% Power)", k.telemetry.ssrDutyPercent);
        } else if (k.telemetry.kilnState == KilnState::ProfileRunning || k.telemetry.kilnState == KilnState::Paused) {
            card.printf("Profile: %.31s", k.telemetry.activeProfileName[0] ? k.telemetry.activeProfileName : "Active");
        } else {
            card.print("Profile: Standby / Idle");
        }

        // 4. Touch to expand prompt
        card.setTextSize(1);
        card.setCursor(10, 98);
        card.setTextColor(C_GREEN, C_CARD_BG);
        card.print("[ Touch to Open Fullscreen > ]");
        screen.pushCanvas(b.x, b.y, card, b.w, b.h);
    }
}

// -------------------------------------------------------------
// UI RENDERING: FULLSCREEN DETAIL / EXPANDED VIEW
// -------------------------------------------------------------

// --- Detail view: action buttons and the manual power panel ---
int lastActionButtonState = -1; // KilnState the bottom buttons were last drawn for; -1 forces a redraw

constexpr int16_t kActionButtonY = 254;
constexpr int16_t kActionButtonH = 58;

// Draws one button through the off-screen canvas (per-pixel text straight to the panel blanks it).
void drawActionButton(int16_t x, int16_t w, uint16_t color, const char* label) {
    GFXcanvas16& c = uiCanvas();
    if (c.getBuffer() == nullptr) return;
    c.fillRect(0, 0, w, kActionButtonH, color);
    c.drawRect(0, 0, w, kActionButtonH, C_TEXT_WHITE);
    c.setTextWrap(false);
    c.setTextSize(2);
    c.setTextColor(C_TEXT_WHITE, color);
    c.setCursor((w - static_cast<int16_t>(strlen(label)) * 12) / 2, 20);
    c.print(label);
    screen.pushCanvas(x, kActionButtonY, c, w, kActionButtonH);
}

void drawActionButtons(KilnState state) {
    drawActionButton(10, 105, C_GREEN_BTN, "START");
    drawActionButton(125, 105, 0x032E, state == KilnState::Paused ? "RESUME" : "PAUSE");
    drawActionButton(240, 105, C_RED_BTN, "STOP");
    drawActionButton(355, 115, 0x8280, state == KilnState::Manual ? "MAN OFF" : "MANUAL");
}

// Manual power panel: replaces the schedule card when no profile is in progress.
constexpr int16_t kRightCardX = 240;
constexpr int16_t kRightCardY = 42;
constexpr int16_t kStepKeyY = 112; // card coordinates
constexpr int16_t kStepKeySize = 48;
const int16_t kStepKeyX[4] = {10, 64, 118, 172};
const int8_t kStepKeyDelta[4] = {-10, -1, 1, 10};
const char* const kStepKeyLabel[4] = {"-10", "-1", "+1", "+10"};

bool manualPanelShown(const DiscoveredKiln& k) {
    if (!k.active) return false;
    const KilnState s = k.telemetry.kilnState;
    return s == KilnState::Manual || s == KilnState::Idle || s == KilnState::Stopped;
}

void drawManualPanel(GFXcanvas16& card, const DiscoveredKiln& k) {
    const bool on = k.telemetry.kilnState == KilnState::Manual;
    card.setTextSize(2);
    card.setCursor(10, 8);
    card.setTextColor(C_ORANGE, C_CARD_BG);
    card.print("MANUAL POWER");
    card.drawFastHLine(10, 28, 210, C_CARD_BORDER);

    card.setTextSize(5); // y 40..80
    card.setCursor(10, 40);
    card.setTextColor(on ? C_ORANGE : C_TEXT_WHITE, C_CARD_BG);
    card.printf("%u%%", manualPowerSelection);

    card.setTextSize(1);
    card.setCursor(10, 90);
    if (on) {
        card.setTextColor(C_ORANGE, C_CARD_BG);
        card.printf("ON - kiln output %u%%", k.telemetry.ssrDutyPercent);
    } else {
        card.setTextColor(C_TEXT_GRAY, C_CARD_BG);
        card.print("OFF - press MANUAL to turn on");
    }

    for (size_t i = 0; i < 4; ++i) {
        const int16_t x = kStepKeyX[i];
        card.fillRect(x, kStepKeyY, kStepKeySize, kStepKeySize, C_BLUE);
        card.drawRect(x, kStepKeyY, kStepKeySize, kStepKeySize, C_TEXT_WHITE);
        card.setTextSize(2);
        card.setTextColor(C_TEXT_WHITE, C_BLUE);
        card.setCursor(x + (kStepKeySize - static_cast<int16_t>(strlen(kStepKeyLabel[i])) * 12) / 2, kStepKeyY + 17);
        card.print(kStepKeyLabel[i]);
    }

    card.setTextSize(1);
    card.setCursor(10, 172);
    card.setTextColor(C_TEXT_MUTED, C_CARD_BG);
    card.print(on ? "Changes apply immediately." : "Sets the power MANUAL uses.");
    card.setCursor(10, 186);
    card.print("Keeps running without the remote.");
}

void drawDetailStaticFrame() {
    screen.fillScreen(C_BG);

    DiscoveredKiln k;
    portENTER_CRITICAL(&kilnsMux);
    k = kilns[selectedKilnIndex];
    portEXIT_CRITICAL(&kilnsMux);

    // Reset cached detail state
    lastDetailActive = false;
    memset(&lastDetailTelem, 0, sizeof(EspNowTelemetryPayload));

    // 1. Header Bar (y: 0..34)
    screen.fillRect(0, 0, 480, 34, C_HEADER_BG);
    screen.drawFastHLine(0, 34, 480, C_ORANGE);

    // [< BACK] Button (x: 8..98, y: 4..30)
    screen.fillRect(8, 4, 90, 26, C_BLUE);
    screen.drawRect(8, 4, 90, 26, C_TEXT_WHITE);
    screen.setTextSize(1);
    screen.setCursor(14, 11);
    screen.setTextColor(C_TEXT_WHITE, C_BLUE);
    screen.print("< FLEET GRID");

    // Title placed clearly to the right of the button (x: 108..370)
    screen.setTextSize(2);
    screen.setCursor(108, 9);
    screen.setTextColor(C_ORANGE, C_HEADER_BG);
    screen.printf("%.21s", k.active ? k.name : "KILN DETAIL"); // 108 + 21 * 12 = 360, clear of E-STOP at 380

    // [!] E-STOP Button (x: 380..472, y: 4..30)
    screen.fillRect(380, 4, 92, 26, C_RED_BTN);
    screen.drawRect(380, 4, 92, 26, C_TEXT_WHITE);
    screen.setTextSize(1);
    screen.setCursor(398, 11);
    screen.setTextColor(C_TEXT_WHITE, C_RED_BTN);
    screen.print("! E-STOP");

    // 2-3. The two cards (x: 10..230 and 240..470, y: 42..245) are drawn by updateDetailTelemetry.

    // 4. The bottom action buttons (y 254..312) are drawn by updateDetailTelemetry, since their labels
    //    follow the kiln's state (PAUSE/RESUME, MANUAL/MAN OFF).
    lastActionButtonState = -1;
}

void updateDetailTelemetry(bool forceRedraw = false) {
    DiscoveredKiln k;
    portENTER_CRITICAL(&kilnsMux);
    k = kilns[selectedKilnIndex];
    portEXIT_CRITICAL(&kilnsMux);

    bool stateChanged = (k.active != lastDetailActive);
    bool telemChanged = memcmp(&k.telemetry, &lastDetailTelem, sizeof(EspNowTelemetryPayload)) != 0;

    if (!forceRedraw && !stateChanged && !telemChanged) {
        return; // Nothing changed, skip redraw!
    }

    lastDetailActive = k.active;
    lastDetailTelem = k.telemetry;

    GFXcanvas16& card = uiCanvas();
    if (card.getBuffer() == nullptr) {
        return; // Out of memory; skip rather than fall back to per-pixel drawing
    }
    card.setTextWrap(false);

    const float tempTopF = (k.telemetry.sensorValidityMask & 0x01) ? celsiusToFahrenheit(k.telemetry.currentTempC[0]) : 0.0F;
    const float tempBotF = (k.telemetry.sensorValidityMask & 0x02) ? celsiusToFahrenheit(k.telemetry.currentTempC[1]) : 0.0F;
    const float targetF = celsiusToFahrenheit(k.telemetry.targetTempC);

    // --- Left card: chamber status (screen x 10..230, y 42..245) ---
    card.fillScreen(C_CARD_BG);
    card.drawRect(0, 0, 220, 203, C_CARD_BORDER);
    card.setTextSize(2);
    card.setCursor(10, 8);
    card.setTextColor(C_ORANGE, C_CARD_BG);
    card.print("CHAMBER STATUS");
    card.drawFastHLine(10, 28, 200, C_CARD_BORDER);

    if (!k.active) {
        card.setTextSize(2);
        card.setCursor(10, 58);
        card.setTextColor(C_RED_BTN, C_CARD_BG);
        card.print("KILN OFFLINE");
        card.setTextSize(1);
        card.setCursor(10, 88);
        card.setTextColor(C_TEXT_GRAY, C_CARD_BG);
        card.print("Waiting for ESP-NOW link...");
    } else {
        // Size-4 digits occupy y 40..67: 12 px below the title line, 13 px above "State:"
        printTemperature(card, 10, 40, 4, tempTopF, C_TEXT_WHITE, C_CARD_BG);

        card.setTextSize(1);
        const struct { int16_t y; uint16_t color; const char* label; } labels[] = {
            {80, C_TEXT_WHITE, "State:"}, {100, C_TEXT_WHITE, "Setpoint:"}, {120, C_TEXT_WHITE, "Heater:"},
            {140, C_TEXT_WHITE, "Sensors:"}, {160, C_TEXT_GRAY, "Gradient:"}, {180, C_TEXT_MUTED, "Uptime:"},
        };
        for (const auto& label : labels) {
            card.setCursor(10, label.y);
            card.setTextColor(label.color, C_CARD_BG);
            card.print(label.label);
        }

        card.setCursor(75, 80);
        card.setTextColor(kilnStateToColor(k.telemetry.kilnState), C_CARD_BG);
        card.print(kilnStateToString(k.telemetry.kilnState));

        card.setCursor(75, 100);
        card.setTextColor(C_YELLOW, C_CARD_BG);
        if (k.telemetry.kilnState == KilnState::Manual) {
            card.print("Manual (No Target)");
        } else {
            card.printf("%.0f deg F", targetF);
        }

        card.setCursor(75, 120);
        card.setTextColor(k.telemetry.ssrDutyPercent > 0 ? C_ORANGE : C_TEXT_GRAY, C_CARD_BG);
        card.printf("%3u%% Duty (SSR %s)", k.telemetry.ssrDutyPercent, k.telemetry.ssrDutyPercent > 0 ? "ON" : "OFF");

        card.setCursor(75, 140);
        card.setTextColor(C_CYAN, C_CARD_BG);
        card.printf("T:%.1f B:%.1f F", tempTopF, tempBotF);

        card.setCursor(75, 160);
        card.setTextColor(C_GREEN, C_CARD_BG);
        card.printf("%.1f F (Optimal)", fabs(tempTopF - tempBotF));

        card.setCursor(75, 180);
        card.setTextColor(C_TEXT_MUTED, C_CARD_BG);
        card.printf("%lu s (Ch %u)", static_cast<unsigned long>(k.telemetry.uptimeSeconds), k.channel);
    }
    screen.pushCanvas(10, 42, card, 220, 203);

    // --- Right card: manual power, or schedule progress (screen x 240..470, y 42..245) ---
    card.fillScreen(C_CARD_BG);
    card.drawRect(0, 0, 230, 203, C_CARD_BORDER);
    if (manualPanelShown(k)) {
        drawManualPanel(card, k);
    } else {
    card.setTextSize(2);
    card.setCursor(10, 8);
    card.setTextColor(C_CYAN, C_CARD_BG);
    card.print("SCHEDULE PROGRESS");
    card.drawFastHLine(10, 28, 210, C_CARD_BORDER);

    if (!k.active) {
        card.setTextSize(1);
        card.setCursor(10, 58);
        card.setTextColor(C_TEXT_GRAY, C_CARD_BG);
        card.print("Telemetry paused.");
    } else {
        card.setTextSize(1);
        const struct { int16_t y; uint16_t color; const char* label; } labels[] = {
            {36, C_TEXT_GRAY, "Profile:"}, {82, C_TEXT_WHITE, "Total Duration:"}, {100, C_TEXT_WHITE, "Elapsed Time:"},
            {120, C_TEXT_WHITE, "Progress:"}, {168, C_TEXT_MUTED, "Step Elapsed:"},
        };
        for (const auto& label : labels) {
            card.setCursor(10, label.y);
            card.setTextColor(label.color, C_CARD_BG);
            card.print(label.label);
        }

        card.setTextSize(2);
        card.setCursor(68, 34);
        card.setTextColor(C_TEXT_WHITE, C_CARD_BG);
        card.printf("%.13s", k.telemetry.activeProfileName[0] ? k.telemetry.activeProfileName : "Standby");
        card.setTextSize(1);

        card.setCursor(10, 62);
        card.setTextColor(C_YELLOW, C_CARD_BG);
        if (k.telemetry.totalSegments > 0) {
            card.printf("Step %u/%u: %.23s", k.telemetry.activeSegmentIndex + 1, k.telemetry.totalSegments,
                k.telemetry.activeSegmentName[0] ? k.telemetry.activeSegmentName : "Running");
        } else {
            card.print("Step: N/A (Manual / Idle)");
        }

        char totalDurStr[24] = "00h 00m 00s";
        char elapsedStr[24] = "00h 00m 00s";
        char stepElapsedStr[24] = "00h 00m 00s";
        formatDuration(k.telemetry.totalDurationSec, totalDurStr, sizeof(totalDurStr));
        formatDuration(k.telemetry.totalElapsedSec, elapsedStr, sizeof(elapsedStr));
        formatDuration(k.telemetry.segmentElapsedSec, stepElapsedStr, sizeof(stepElapsedStr));

        card.setCursor(108, 82);
        card.setTextColor(C_TEXT_GRAY, C_CARD_BG);
        card.print(totalDurStr);
        card.setCursor(108, 100);
        card.setTextColor(C_CYAN, C_CARD_BG);
        card.print(elapsedStr);

        uint8_t percentComplete = 0;
        if (k.telemetry.totalDurationSec > 0 && k.telemetry.totalElapsedSec > 0) {
            percentComplete = static_cast<uint8_t>((static_cast<uint64_t>(k.telemetry.totalElapsedSec) * 100) / k.telemetry.totalDurationSec);
            if (percentComplete > 100) percentComplete = 100;
        }
        card.setCursor(108, 120);
        card.setTextColor(C_GREEN, C_CARD_BG);
        card.printf("%3u%% Complete", percentComplete);

        // Progress bar
        card.drawRect(10, 138, 205, 18, C_CARD_BORDER);
        card.fillRect(12, 140, 201, 14, 0x0000);
        const int fillW = (percentComplete * 201) / 100;
        if (fillW > 0) {
            card.fillRect(12, 140, fillW, 14, C_GREEN);
        }

        card.setCursor(108, 168);
        card.setTextColor(C_TEXT_MUTED, C_CARD_BG);
        card.print(stepElapsedStr);
    }
    } // schedule progress
    screen.pushCanvas(kRightCardX, kRightCardY, card, 230, 203);

    // Bottom buttons, when their labels change (or the frame was just drawn).
    const int buttonState = k.active ? static_cast<int>(k.telemetry.kilnState) : -2;
    if (buttonState != lastActionButtonState) {
        lastActionButtonState = buttonState;
        drawActionButtons(k.active ? k.telemetry.kilnState : KilnState::Idle);
    }
}

// -------------------------------------------------------------
// TOUCH EVENT DISPATCHER
// -------------------------------------------------------------

const char* viewName() {
    return currentView == ViewMode::Grid ? "Grid" : currentView == ViewMode::Detail ? "Detail" : "Settings";
}

// -------------------------------------------------------------
// SETTINGS SCREEN: per-device debug mode (this remote, and each kiln it can see)
// -------------------------------------------------------------
constexpr int16_t kSettingsRowY = 86;     // first row
constexpr int16_t kSettingsRowPitch = 46; // row height 40 + gap 6
constexpr int16_t kSettingsRowH = 40;
constexpr int16_t kSettingsToggleX = 372;
constexpr int16_t kSettingsToggleW = 88;
constexpr uint32_t kDebugConfirmMs = 3000; // show "..." until the kiln's telemetry agrees, at most this long
uint32_t debugPendingUntilMs[kMaxKilns] = {};
uint8_t debugPendingTarget[kMaxKilns] = {};
String lastSettingsSignature;

// Rows after "This remote": the active kilns, in slot order.
size_t settingsKilnSlots(size_t* slots) {
    size_t count = 0;
    portENTER_CRITICAL(&kilnsMux);
    for (size_t i = 0; i < kMaxKilns; ++i) {
        if (kilns[i].active) slots[count++] = i;
    }
    portEXIT_CRITICAL(&kilnsMux);
    return count;
}

// Draws a region wider than the canvas (230 px) in 230 px strips: draw(canvas, offsetX) draws as if the
// canvas began offsetX px into the region; the canvas clips the rest. Text straight to the panel blanks it.
template <typename DrawFn>
void drawWideViaCanvas(int16_t x, int16_t y, int16_t w, int16_t h, DrawFn draw) {
    GFXcanvas16& c = uiCanvas();
    if (c.getBuffer() == nullptr || h > c.height()) return;
    for (int16_t offset = 0; offset < w; offset += c.width()) {
        const int16_t stripW = (w - offset) < c.width() ? (w - offset) : c.width();
        c.setTextWrap(false);
        draw(c, offset);
        screen.pushCanvas(x + offset, y, c, stripW, h);
    }
}

// toggle: -1 no button, 0 off, 1 on, 2 waiting for the kiln to confirm
void drawSettingsRow(int16_t y, const char* name, const char* detail, int toggle) {
    drawWideViaCanvas(10, y, 460, kSettingsRowH, [&](GFXcanvas16& c, int16_t ox) {
        c.fillRect(0, 0, 230, kSettingsRowH, C_CARD_BG);
        c.drawRect(-ox, 0, 460, kSettingsRowH, C_CARD_BORDER);
        c.setTextSize(2);
        c.setCursor(10 - ox, 5);
        c.setTextColor(C_TEXT_WHITE, C_CARD_BG);
        c.printf("%.16s", name);
        c.setTextSize(1);
        c.setCursor(10 - ox, 27);
        c.setTextColor(C_TEXT_GRAY, C_CARD_BG);
        c.printf("%.56s", detail);
        if (toggle < 0) return;
        const uint16_t fill = toggle == 1 ? C_GREEN_BTN : toggle == 2 ? C_HEADER_BG : C_CARD_BORDER;
        const char* label = toggle == 1 ? "ON" : toggle == 2 ? "..." : "OFF";
        const int16_t tx = kSettingsToggleX - 10 - ox; // toggle position within the row
        c.fillRect(tx, 4, kSettingsToggleW, 32, fill);
        c.drawRect(tx, 4, kSettingsToggleW, 32, C_TEXT_WHITE);
        c.setTextSize(2);
        c.setCursor(tx + (kSettingsToggleW - static_cast<int16_t>(strlen(label)) * 12) / 2, 13);
        c.setTextColor(C_TEXT_WHITE, fill);
        c.print(label);
    });
}

// Redraws the rows when anything shown in them changed (or when forced).
void drawSettingsRows(bool force) {
    const uint32_t now = millis();
    size_t slots[kMaxKilns];
    const size_t count = settingsKilnSlots(slots);
    DiscoveredKiln snapshot[kMaxKilns];
    portENTER_CRITICAL(&kilnsMux);
    for (size_t r = 0; r < count; ++r) snapshot[r] = kilns[slots[r]];
    portEXIT_CRITICAL(&kilnsMux);

    int toggles[kMaxKilns];
    String signature = remoteDebug ? "R1" : "R0";
    for (size_t r = 0; r < count; ++r) {
        const size_t slot = slots[r];
        const uint8_t on = snapshot[r].telemetry.debugMode ? 1 : 0;
        if (debugPendingUntilMs[slot] != 0 && (on == debugPendingTarget[slot] || static_cast<int32_t>(now - debugPendingUntilMs[slot]) >= 0)) {
            debugPendingUntilMs[slot] = 0;
        }
        toggles[r] = !snapshot[r].paired ? -1 : debugPendingUntilMs[slot] != 0 ? 2 : on;
        signature += "|" + String(slot) + ":" + String(toggles[r]) + ":" + snapshot[r].name;
    }
    if (!force && signature == lastSettingsSignature) {
        return;
    }
    lastSettingsSignature = signature;

    drawSettingsRow(kSettingsRowY, "This remote", "Serial log: status every 5 s, touches and button presses", remoteDebug ? 1 : 0);
    for (size_t r = 0; r < count; ++r) {
        drawSettingsRow(kSettingsRowY + static_cast<int16_t>(r + 1) * kSettingsRowPitch, snapshot[r].name,
                        snapshot[r].paired ? "Kiln: debug panel, logs and SD timing on its web page" : "Paired to another remote",
                        toggles[r]);
    }
    // Clear rows left over from kilns that are no longer listed.
    const int16_t clearFrom = kSettingsRowY + static_cast<int16_t>(count + 1) * kSettingsRowPitch;
    if (clearFrom < 320) {
        screen.fillRect(0, clearFrom, 480, 320 - clearFrom, C_BG);
    }
}

void drawSettingsStaticFrame() {
    screen.fillScreen(C_BG);
    screen.fillRect(0, 0, 480, 34, C_HEADER_BG);
    screen.drawFastHLine(0, 34, 480, C_ORANGE);

    // [< BACK] Button (x: 8..98, y: 4..30), as on the detail view
    screen.fillRect(8, 4, 90, 26, C_BLUE);
    screen.drawRect(8, 4, 90, 26, C_TEXT_WHITE);
    screen.setTextSize(1);
    screen.setCursor(14, 11);
    screen.setTextColor(C_TEXT_WHITE, C_BLUE);
    screen.print("< FLEET GRID");

    screen.setTextSize(2);
    screen.setCursor(108, 9);
    screen.setTextColor(C_ORANGE, C_HEADER_BG);
    screen.print("SETTINGS");

    drawWideViaCanvas(10, 42, 460, 38, [](GFXcanvas16& c, int16_t ox) {
        c.fillRect(0, 0, 230, 38, C_BG);
        c.setTextSize(2);
        c.setCursor(-ox, 4);
        c.setTextColor(C_TEXT_WHITE, C_BG);
        c.print("DEBUG MODE");
        c.setTextSize(1);
        c.setCursor(-ox, 26);
        c.setTextColor(C_TEXT_GRAY, C_BG);
        c.print("Extra diagnostics, per device. Turn it off when you are done.");
    });

    lastSettingsSignature = "";
    drawSettingsRows(true);
}

void handleSettingsTouch(const TouchPoint& pt) {
    if (pt.x >= 8 && pt.x <= 98 && pt.y >= 4 && pt.y <= 30) {
        currentView = ViewMode::Grid;
        viewNeedsRedraw = true;
        return;
    }
    if (pt.x < kSettingsToggleX || pt.x > kSettingsToggleX + kSettingsToggleW) {
        return;
    }
    // Row 0: this remote
    if (pt.y >= kSettingsRowY && pt.y <= kSettingsRowY + kSettingsRowH) {
        remoteDebug = !remoteDebug;
        saveRemoteDebug();
        Serial.printf("[DEBUG] Remote debug mode %s\n", remoteDebug ? "on" : "off");
        drawSettingsRows(true);
        return;
    }
    size_t slots[kMaxKilns];
    const size_t count = settingsKilnSlots(slots);
    for (size_t r = 0; r < count; ++r) {
        const int16_t y = kSettingsRowY + static_cast<int16_t>(r + 1) * kSettingsRowPitch;
        if (pt.y < y || pt.y > y + kSettingsRowH) {
            continue;
        }
        const size_t slot = slots[r];
        if (!kilns[slot].paired || debugPendingUntilMs[slot] != 0) {
            return;
        }
        const uint8_t target = kilns[slot].telemetry.debugMode ? 0 : 1;
        Serial.printf("[DEBUG] Asking %s to turn debug mode %s\n", kilns[slot].name, target ? "on" : "off");
        sendKilnCommandTo(slot, RemoteCommand::SetDebugMode, target);
        debugPendingTarget[slot] = target;
        debugPendingUntilMs[slot] = millis() + kDebugConfirmMs;
        if (debugPendingUntilMs[slot] == 0) debugPendingUntilMs[slot] = 1;
        drawSettingsRows(true);
        return;
    }
}

void handleTouchEvents(const TouchPoint& pt) {
    DEBUG_PRINTF("[TOUCH INPUT] X: %d, Y: %d, View: %s\n", pt.x, pt.y, viewName());

    if (currentView == ViewMode::Settings) {
        handleSettingsTouch(pt);
        return;
    }

    if (currentView == ViewMode::Grid) {
        // 0. [SETTINGS] button (x: 250..340, y: 4..30)
        if (pt.x >= 250 && pt.x <= 340 && pt.y >= 4 && pt.y <= 30) {
            currentView = ViewMode::Settings;
            viewNeedsRedraw = true;
            return;
        }

        // 1. Check Global E-Stop button (x: 350..470, y: 4..30)
        if (pt.x >= 350 && pt.x <= 470 && pt.y >= 4 && pt.y <= 30) {
            DEBUG_PRINTLN(">>> [TOUCH] GLOBAL EMERGENCY STOP BROADCAST <<<");
            EspNowEmergencyStopPayload estop = {};
            WiFi.macAddress(estop.initiatorMac);
            estop.reasonCode = 1;
            sendRemotePacket(kBroadcastMac, EspNowMessageType::EmergencyStop, &estop, sizeof(estop));
            return;
        }

        // 2. Check Grid Cards (0..3)
        for (size_t i = 0; i < 4; ++i) {
            const auto& b = kGridCards[i];
            if (pt.x >= b.x && pt.x <= (b.x + b.w) && pt.y >= b.y && pt.y <= (b.y + b.h)) {
                if (kilns[i].active) {
                    DEBUG_PRINTF(">>> [TOUCH] Selected Kiln #%u: %s -> Switching to Fullscreen View <<<\n",
                        static_cast<unsigned>(i + 1), kilns[i].name);
                    selectedKilnIndex = i;
                    currentView = ViewMode::Detail;
                    viewNeedsRedraw = true;
                } else {
                    DEBUG_PRINTF(">>> [TOUCH] Slot #%u is not active yet <<<\n", static_cast<unsigned>(i + 1));
                }
                return;
            }
        }
    } else if (currentView == ViewMode::Detail) {
        // 1. Check [< BACK TO FLEET] Button (x: 8..105, y: 4..32)
        if (pt.x >= 8 && pt.x <= 105 && pt.y >= 4 && pt.y <= 32) {
            DEBUG_PRINTLN(">>> [TOUCH] Back to Fleet Grid View <<<");
            currentView = ViewMode::Grid;
            viewNeedsRedraw = true;
            return;
        }

        // 2. Check [!] E-STOP Button (x: 380..472, y: 4..30)
        if (pt.x >= 380 && pt.x <= 472 && pt.y >= 4 && pt.y <= 30) {
            DEBUG_PRINTLN(">>> [TOUCH] EMERGENCY STOP PRESSED <<<");
            sendKilnCommand(RemoteCommand::Stop);
            return;
        }

        // 3. Manual power keys (right card, when shown)
        if (manualPanelShown(kilns[selectedKilnIndex])) {
            const int16_t keyTop = kRightCardY + kStepKeyY;
            for (size_t i = 0; i < 4; ++i) {
                const int16_t keyLeft = kRightCardX + kStepKeyX[i];
                if (pt.x >= keyLeft && pt.x <= keyLeft + kStepKeySize && pt.y >= keyTop && pt.y <= keyTop + kStepKeySize) {
                    int power = static_cast<int>(manualPowerSelection) + kStepKeyDelta[i];
                    power = power < 1 ? 1 : (power > 100 ? 100 : power); // MAN OFF turns it off
                    manualPowerSelection = static_cast<uint8_t>(power);
                    DEBUG_PRINTF(">>> [TOUCH] Manual power selection %u%% <<<\n", manualPowerSelection);
                    if (kilns[selectedKilnIndex].telemetry.kilnState == KilnState::Manual) {
                        sendKilnCommand(RemoteCommand::SetManualPower, manualPowerSelection);
                    }
                    detailNeedsRefresh = true;
                    return;
                }
            }
        }

        // 4. Bottom Action Buttons (y: 254..312)
        // [ START ] (x: 10..115)
        if (pt.x >= 10 && pt.x <= 115 && pt.y >= 254 && pt.y <= 312) {
            DEBUG_PRINTLN(">>> [TOUCH] START PROFILE COMMAND <<<");
            sendKilnCommand(RemoteCommand::StartProfile);
            return;
        }

        // [ PAUSE / RESUME ] (x: 125..230)
        if (pt.x >= 125 && pt.x <= 230 && pt.y >= 254 && pt.y <= 312) {
            if (kilns[selectedKilnIndex].telemetry.kilnState == KilnState::Paused) {
                DEBUG_PRINTLN(">>> [TOUCH] RESUME PROFILE COMMAND <<<");
                sendKilnCommand(RemoteCommand::ResumeProfile);
            } else {
                DEBUG_PRINTLN(">>> [TOUCH] PAUSE PROFILE COMMAND <<<");
                sendKilnCommand(RemoteCommand::PauseProfile);
            }
            return;
        }

        // [ STOP ] (x: 240..345)
        if (pt.x >= 240 && pt.x <= 345 && pt.y >= 254 && pt.y <= 312) {
            DEBUG_PRINTLN(">>> [TOUCH] STOP COMMAND <<<");
            sendKilnCommand(RemoteCommand::Stop);
            return;
        }

        // [ MANUAL ] (x: 355..470)
        if (pt.x >= 355 && pt.x <= 470 && pt.y >= 254 && pt.y <= 312) {
            if (kilns[selectedKilnIndex].telemetry.kilnState == KilnState::Manual) {
                DEBUG_PRINTLN(">>> [TOUCH] MANUAL OFF COMMAND <<<");
                sendKilnCommand(RemoteCommand::SetManualPower, 0);
            } else {
                DEBUG_PRINTF(">>> [TOUCH] MANUAL %u%% POWER COMMAND <<<\n", manualPowerSelection);
                sendKilnCommand(RemoteCommand::SetManualPower, manualPowerSelection);
            }
            return;
        }
    }
}

// -------------------------------------------------------------
// MAIN SETUP & LOOP
// -------------------------------------------------------------

void setup() {
    Serial.begin(115200);
    delay(400);
    Serial.println("\n\n========================================");
    Serial.println("  Kiln Remote Hub (Fleet Grid & Detail) ");
    Serial.println("========================================");

    // 1. Isolate unused MicroSD CS on screen
    pinMode(SD_CS_PIN, OUTPUT);
    digitalWrite(SD_CS_PIN, HIGH);

    // 2. Enable Screen Backlight
    pinMode(TFT_BL, OUTPUT);
    digitalWrite(TFT_BL, HIGH);

    // 3. Initialize I2C Bus for GT911 Touch Controller
    Wire.begin(21, 22);

    // 4. Initialize ST7365P Screen
    Serial.println("Initializing ST7365P IPS Display...");
    screen.begin();
    screen.setRotation(1); // Landscape 480x320
    digitalWrite(TFT_BL, HIGH);

    // 5. Initialize GT911 Touch
    Serial.println("Initializing GT911 Touch...");
    touch.begin();
    touch.setRotation(0); // Rotation 0 preserves raw axis bounds without library's 160px offset bug

    // Scan I2C bus to verify GT911 address
    byte error, address;
    int nDevices = 0;
    Serial.println("Scanning I2C bus...");
    for (address = 1; address < 127; address++) {
        Wire.beginTransmission(address);
        error = Wire.endTransmission();
        if (error == 0) {
            Serial.printf("I2C device found at address 0x%02X\n", address);
            nDevices++;
        }
    }
    if (nDevices == 0) {
        Serial.println("No I2C devices found!");
    }

    // Direct check of GT911 chip ID registers at 0x8140
    Wire.beginTransmission(0x5D);
    Wire.write(0x81);
    Wire.write(0x40);
    Wire.endTransmission();
    Wire.requestFrom((uint8_t)0x5D, (size_t)4);
    char chipId[5] = {0};
    for (int ci = 0; ci < 4 && Wire.available(); ci++) {
        chipId[ci] = Wire.read();
    }
    Serial.printf("GT911 Chip ID read test: '%s'\n", chipId);

    // 5. Initialize Wi-Fi in Station Mode & ESP-NOW
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    esp_wifi_set_channel(currentChannel, WIFI_SECOND_CHAN_NONE);
    loadRemoteDebug();
    Serial.printf("Debug mode %s\n", remoteDebug ? "on (Settings to turn off)" : "off");
    firmwareReceiver.begin(sendRemotePacket);
    Serial.print("Remote Wi-Fi MAC: ");
    Serial.println(WiFi.macAddress());

    if (esp_now_init() == ESP_OK) {
        esp_now_register_recv_cb(onDataRecv);
        esp_now_register_send_cb(onDataSent);
        ensurePeer(kBroadcastMac);
        Serial.println("ESP-NOW Transceiver Ready.");
    } else {
        Serial.println("ERROR: ESP-NOW Init Failed!");
    }

    sendDiscoveryPing();

    drawGridStaticFrame();
}

// Shown instead of the normal UI while firmware is received from the kiln and installed.
void drawUpdateScreen() {
    GFXcanvas16& c = uiCanvas();
    if (c.getBuffer() == nullptr) {
        return;
    }
    const bool installed = firmwareReceiver.installing();
    const uint8_t percent = installed ? 100 : firmwareReceiver.progressPercent();
    c.setTextWrap(false);
    c.fillScreen(C_CARD_BG);
    c.drawRect(0, 0, 230, 203, C_CARD_BORDER);
    c.setTextSize(2);
    c.setCursor(10, 10);
    c.setTextColor(C_ORANGE, C_CARD_BG);
    c.print("UPDATING REMOTE");
    c.drawFastHLine(10, 30, 210, C_CARD_BORDER);
    c.setTextSize(1);
    c.setCursor(10, 42);
    c.setTextColor(C_TEXT_WHITE, C_CARD_BG);
    c.printf("Firmware %.24s", firmwareReceiver.offeredVersion());
    c.setTextSize(3); // y 58..82
    c.setCursor(10, 58);
    c.setTextColor(installed ? C_GREEN : C_TEXT_WHITE, C_CARD_BG);
    c.printf("%u%%", percent);
    c.drawRect(10, 96, 210, 18, C_CARD_BORDER);
    c.fillRect(12, 98, (percent * 206) / 100, 14, installed ? C_GREEN : C_ORANGE);
    c.setTextSize(1);
    c.setCursor(10, 128);
    c.setTextColor(C_TEXT_GRAY, C_CARD_BG);
    c.print(installed ? "Installed. Restarting..." : "Receiving from the kiln...");
    c.setCursor(10, 160);
    c.setTextColor(C_TEXT_MUTED, C_CARD_BG);
    c.print("Keep the remote switched on");
    c.setCursor(10, 174);
    c.print("and near the kiln.");
    screen.pushCanvas(125, 58, c, 230, 203);
}

// --- Sleep: after kSleepAfterMs without a touch the screen goes off and the ESP32 light-sleeps
// with the radio off (about 1 mA plus the touch controller, against ~200 mA awake). A touch wakes
// it: GPIO16 (touch INT) cannot wake deep sleep, so this is light sleep, which keeps RAM: the view,
// pairing and channel are still there on waking. The kiln keeps running meanwhile and only reports
// the remote's link as down (status only). The E-stop works only while awake.
#ifndef REMOTE_SLEEP_AFTER_MS
#define REMOTE_SLEEP_AFTER_MS (2UL * 60UL * 1000UL) // a test build can shorten it
#endif
constexpr uint32_t kSleepAfterMs = REMOTE_SLEEP_AFTER_MS;
constexpr uint32_t kSleepTouchPollMs = 400; // also checks the touch panel this often while asleep
uint32_t lastActivityMs = 0;
bool backlightPending = false;

bool touchedWithin(uint32_t ms) {
    const uint32_t start = millis();
    do {
        if (readTouch().pressed) {
            return true;
        }
        delay(10);
    } while (millis() - start < ms);
    return false;
}

void sleepUntilTouched() {
    Serial.printf("[SLEEP] No touch for %lu s; screen off until touched.\n", static_cast<unsigned long>(kSleepAfterMs / 1000));
    Serial.flush();
    digitalWrite(TFT_BL, LOW);
    screen.panelSleep(true);
    esp_wifi_stop();

    const gpio_num_t intPin = static_cast<gpio_num_t>(TOUCH_INT);
    uint32_t sleeps = 0;
    for (;;) {
        // The touch controller's INT line changes level when it reports a touch; wake on the
        // level it is not at now. The timer is a fallback that polls the panel over I2C.
        gpio_wakeup_enable(intPin, digitalRead(TOUCH_INT) ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL);
        esp_sleep_enable_gpio_wakeup();
        esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(kSleepTouchPollMs) * 1000ULL);
        esp_light_sleep_start();
        gpio_wakeup_disable(intPin);
        ++sleeps;
        const bool byTouchLine = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO;
        if (touchedWithin(byTouchLine ? 100 : 0)) {
            break;
        }
    }
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);

    esp_wifi_start();
    esp_wifi_set_channel(currentChannel, WIFI_SECOND_CHAN_NONE);
    screen.panelSleep(false);
    const uint32_t now = millis();
    // Kilns were not heard while asleep: give them time to be heard again before they count as gone
    // (and the remote starts searching other channels).
    portENTER_CRITICAL(&kilnsMux);
    for (size_t i = 0; i < kMaxKilns; ++i) {
        if (kilns[i].active) kilns[i].lastSeenMs = now;
    }
    portEXIT_CRITICAL(&kilnsMux);
    lastTouchPressed = true;  // the waking touch is not a button press: wait for release
    lastActivityMs = now;
    viewNeedsRedraw = true;   // redraw everything, then turn the backlight on
    backlightPending = true;
    Serial.printf("[SLEEP] Woken by touch after %lu checks.\n", static_cast<unsigned long>(sleeps));
}

void loop() {
    const uint32_t now = millis();

    // Firmware update from the paired kiln: only that kiln may send one, and the trial of a newly
    // installed firmware passes once it is hearing that kiln.
    uint8_t pairedKilnMac[6];
    bool havePairedKiln = false;
    bool pairedKilnHealthy = false;
    portENTER_CRITICAL(&kilnsMux);
    for (size_t i = 0; i < kMaxKilns; ++i) {
        if (kilns[i].active && kilns[i].paired) {
            memcpy(pairedKilnMac, kilns[i].mac, 6);
            havePairedKiln = true;
            pairedKilnHealthy = static_cast<int32_t>(now - kilns[i].lastSeenMs) < 5000;
            break;
        }
    }
    portEXIT_CRITICAL(&kilnsMux);
    firmwareReceiver.update(now, havePairedKiln ? pairedKilnMac : nullptr, pairedKilnHealthy);

    static bool showingUpdate = false;
    static uint32_t lastUpdateDrawMs = 0;
    if (firmwareReceiver.receiving() || firmwareReceiver.installing()) {
        if (!showingUpdate) {
            showingUpdate = true;
            screen.fillScreen(C_BG);
            lastUpdateDrawMs = 0;
        }
        if (lastUpdateDrawMs == 0 || now - lastUpdateDrawMs >= 500) {
            lastUpdateDrawMs = now;
            drawUpdateScreen();
        }
        serviceKilnLinks(now); // keep the heartbeat going; touches are ignored until it finishes
        return;
    }
    if (showingUpdate) {
        showingUpdate = false;
        viewNeedsRedraw = true; // transfer abandoned: back to the normal screen
    }

    // Check Touch Input
    TouchPoint pt = readTouch();
    if (pt.pressed) {
        if (!lastTouchPressed) {
            handleTouchEvents(pt);
        }
        lastTouchPressed = true;
        lastActivityMs = now;
    } else {
        lastTouchPressed = false;
    }

    if (now - lastActivityMs >= kSleepAfterMs && !firmwareReceiver.trialPending()) {
        sleepUntilTouched();
        return;
    }

    // Auto-Discovery: Channel hop if no kiln is active yet
    bool anyKilnActive = false;
    for (size_t i = 0; i < kMaxKilns; ++i) {
        if (kilns[i].active) {
            anyKilnActive = true;
            break;
        }
    }

    if (!anyKilnActive) {
        reportedKilnChannel = 0; // searching again: forget the last kiln's channel
        if (now - lastPingMs >= 400) {
            lastPingMs = now;
            currentChannel = (currentChannel % 11) + 1;
            esp_wifi_set_channel(currentChannel, WIFI_SECOND_CHAN_NONE);
            sendDiscoveryPing();
        }
    }

    // Tune to the channel the kiln reports, if we stopped hopping on a neighbouring one.
    const uint8_t kilnChannel = reportedKilnChannel;
    if (kilnChannel != 0 && kilnChannel != currentChannel) {
        Serial.printf("[CHAN] Kiln reports Wi-Fi channel %u; moving from channel %u\n", kilnChannel, currentChannel);
        currentChannel = kilnChannel;
        esp_wifi_set_channel(currentChannel, WIFI_SECOND_CHAN_NONE);
        portENTER_CRITICAL(&kilnsMux);
        for (size_t i = 0; i < kMaxKilns; ++i) {
            if (kilns[i].active) kilns[i].channel = currentChannel;
        }
        portEXIT_CRITICAL(&kilnsMux);
    }

    serviceKilnLinks(now);

    // Handle View Redraw on state transition
    if (viewNeedsRedraw) {
        viewNeedsRedraw = false;
        if (currentView == ViewMode::Grid) {
            drawGridStaticFrame();
            updateGridTelemetry(true);
        } else if (currentView == ViewMode::Detail) {
            drawDetailStaticFrame();
            updateDetailTelemetry(true);
        } else {
            drawSettingsStaticFrame();
        }
    }
    if (backlightPending) {
        backlightPending = false;
        digitalWrite(TFT_BL, HIGH);
    }

    // Periodic Telemetry Update (every 250ms) - only updates changed fields/cards
    if (now - lastTelemetryUiUpdateMs >= 250) {
        lastTelemetryUiUpdateMs = now;
        if (currentView == ViewMode::Grid) {
            updateGridTelemetry(false);
        } else if (currentView == ViewMode::Detail) {
            updateDetailTelemetry(detailNeedsRefresh);
            detailNeedsRefresh = false;
        } else {
            drawSettingsRows(false);
        }
    }

    static uint32_t lastHeartbeatMs = 0;
    if (now - lastHeartbeatMs >= 5000) {
        lastHeartbeatMs = now;
        int pairedKilns = 0;
        for (size_t i = 0; i < kMaxKilns; ++i) {
            if (kilns[i].active && kilns[i].paired) ++pairedKilns;
        }
        DEBUG_PRINTF("[REMOTE HEARTBEAT] Uptime: %lu s | View: %s | Active Kilns: %d | Paired: %d | Ch %u | Delivered %lu, undelivered %lu\n",
            now / 1000, viewName(), anyKilnActive ? 1 : 0, pairedKilns, currentChannel,
            static_cast<unsigned long>(txDelivered), static_cast<unsigned long>(txUndelivered));
    }

    delay(10);
}

