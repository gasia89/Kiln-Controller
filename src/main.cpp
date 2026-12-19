#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "DFRobot_GDL.h"
#include "DFRobot_Touch.h"
#include "EspNowProtocol.h"

// Hardware Pin Definitions for FireBeetle 2 ESP32-E (DFR0654 + DFR1092 GDI cable)
#define TFT_DC    D2    // GPIO 25
#define TFT_CS    D6    // GPIO 14
#define TFT_RST   D3    // GPIO 26
#define TFT_BL    D13   // GPIO 12 (Backlight)
#define TOUCH_RST D10   // GPIO 17
#define TOUCH_INT D11   // GPIO 16
#define SD_CS_PIN D8    // GPIO 5 (Screen MicroSD CS)

DFRobot_Touch_GT911_IPS touch(0X5D, TOUCH_RST, TOUCH_INT);
DFRobot_ST7365P_320x480_HW_SPI screen(TFT_DC, TFT_CS, TFT_RST, TFT_BL);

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
    Detail
};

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
    EspNowTelemetryPayload telemetry = {};
};

constexpr size_t kMaxKilns = 4;
DiscoveredKiln kilns[kMaxKilns];
size_t selectedKilnIndex = 0;
uint32_t lastPingMs = 0;
uint32_t lastTelemetryUiUpdateMs = 0;
uint8_t currentChannel = 1;
uint8_t manualPowerSelection = 50;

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
            Serial.printf("[TOUCH] X: %d, Y: %d\n", pt.x, pt.y);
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
    header.sequenceNumber = 1;
    header.payloadLength = payloadLen;

    memcpy(buffer, &header, sizeof(EspNowPacketHeader));
    if (payload != nullptr && payloadLen > 0) {
        memcpy(buffer + sizeof(EspNowPacketHeader), payload, payloadLen);
    }

    esp_now_send(destMac, buffer, sizeof(EspNowPacketHeader) + payloadLen);
}

void sendDiscoveryPing() {
    EspNowDiscoveryPingPayload ping = {};
    WiFi.macAddress(ping.remoteMac);
    strncpy(ping.remoteName, "KilnRemote-V1", sizeof(ping.remoteName) - 1);
    sendRemotePacket(kBroadcastMac, EspNowMessageType::DiscoveryPing, &ping, sizeof(ping));
}

void sendKilnCommand(RemoteCommand cmd, uint8_t param = 0) {
    if (!kilns[selectedKilnIndex].active) {
        return;
    }

    EspNowCommandPayload payload = {};
    payload.cmd = cmd;

    if (cmd == RemoteCommand::StartProfile) {
        strncpy(payload.data.startProfile.profileId, "1", sizeof(payload.data.startProfile.profileId) - 1);
    } else if (cmd == RemoteCommand::SetManualPower) {
        payload.data.manualPower.powerPercent = param;
    }

    sendRemotePacket(kilns[selectedKilnIndex].mac, EspNowMessageType::CommandAction, &payload, sizeof(payload));
}

// ESP-NOW Receive Callback
void onDataRecv(const uint8_t* senderMac, const uint8_t* data, int dataLen) {
    if (dataLen < static_cast<int>(sizeof(EspNowPacketHeader))) {
        return;
    }

    const auto* header = reinterpret_cast<const EspNowPacketHeader*>(data);
    if (header->magic[0] != kEspNowMagic0 || header->magic[1] != kEspNowMagic1) {
        return;
    }

    const uint8_t* payloadPtr = data + sizeof(EspNowPacketHeader);
    const uint16_t payloadLen = header->payloadLength;

    if (header->msgType == EspNowMessageType::DiscoveryPong) {
        if (payloadLen >= sizeof(EspNowDiscoveryPongPayload)) {
            const auto* pong = reinterpret_cast<const EspNowDiscoveryPongPayload*>(payloadPtr);
            uint8_t newPeerMac[6] = {};
            bool needsPeerAdd = false;
            portENTER_CRITICAL(&kilnsMux);
            for (size_t i = 0; i < kMaxKilns; ++i) {
                if (!kilns[i].active || memcmp(kilns[i].mac, pong->kilnMac, 6) == 0) {
                    memcpy(kilns[i].mac, pong->kilnMac, 6);
                    strncpy(kilns[i].name, pong->kilnName, sizeof(kilns[i].name) - 1);
                    kilns[i].name[sizeof(kilns[i].name) - 1] = '\0';
                    kilns[i].lastSeenMs = millis();
                    kilns[i].active = true;
                    kilns[i].channel = currentChannel;
                    memcpy(newPeerMac, kilns[i].mac, 6);
                    needsPeerAdd = true;
                    break;
                }
            }
            portEXIT_CRITICAL(&kilnsMux);
            if (needsPeerAdd) {
                ensurePeer(newPeerMac);
            }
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

            uint8_t newPeerMac[6] = {};
            bool needsPeerAdd = false;
            portENTER_CRITICAL(&kilnsMux);
            for (size_t i = 0; i < kMaxKilns; ++i) {
                if (kilns[i].active && memcmp(kilns[i].mac, senderMac, 6) == 0) {
                    kilns[i].telemetry = telem;
                    kilns[i].lastSeenMs = millis();
                    break;
                } else if (!kilns[i].active) {
                    memcpy(kilns[i].mac, senderMac, 6);
                    snprintf(kilns[i].name, sizeof(kilns[i].name), "Kiln #%u", static_cast<unsigned>(i + 1));
                    kilns[i].telemetry = telem;
                    kilns[i].lastSeenMs = millis();
                    kilns[i].active = true;
                    kilns[i].channel = currentChannel;
                    memcpy(newPeerMac, kilns[i].mac, 6);
                    needsPeerAdd = true;
                    break;
                }
            }
            portEXIT_CRITICAL(&kilnsMux);
            if (needsPeerAdd) {
                ensurePeer(newPeerMac);
            }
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
    screen.setCursor(10, 9);
    screen.setTextColor(C_TEXT_WHITE, C_HEADER_BG);
    screen.setTextSize(2);
    screen.print("KILN FLEET");

    screen.setCursor(140, 13);
    screen.setTextSize(1);
    screen.setTextColor(C_ORANGE, C_HEADER_BG);
    screen.printf("ESP-NOW (Ch %u)", currentChannel);
    lastGridChannel = currentChannel;

    // Global E-Stop Button in Header
    screen.fillRect(350, 4, 120, 26, C_RED_BTN);
    screen.drawRect(350, 4, 120, 26, C_TEXT_WHITE);
    screen.setCursor(362, 11);
    screen.setTextColor(C_TEXT_WHITE, C_RED_BTN);
    screen.setTextSize(1);
    screen.print("! GLOBAL E-STOP");

    // Draw Card Outlines
    for (size_t i = 0; i < 4; ++i) {
        const auto& b = kGridCards[i];
        screen.fillRect(b.x, b.y, b.w, b.h, C_CARD_BG);
        screen.drawRect(b.x, b.y, b.w, b.h, C_CARD_BORDER);
    }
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
        screen.fillRect(140, 10, 160, 20, C_HEADER_BG);
        screen.setCursor(140, 13);
        screen.setTextSize(1);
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

        // Clear only the inside of this specific card
        screen.fillRect(b.x + 2, b.y + 2, b.w - 4, b.h - 4, C_CARD_BG);

        if (!k.active) {
            screen.setCursor(b.x + 15, b.y + 35);
            screen.setTextColor(C_TEXT_MUTED, C_CARD_BG);
            screen.setTextSize(1);
            screen.printf("Slot #%u: Empty", static_cast<unsigned>(i + 1));

            screen.setCursor(b.x + 15, b.y + 55);
            screen.setTextColor(C_TEXT_GRAY, C_CARD_BG);
            screen.printf("Searching on RF Ch %u...", currentChannel);

            screen.setCursor(b.x + 15, b.y + 85);
            screen.setTextColor(C_TEXT_MUTED, C_CARD_BG);
            screen.print("(Power on Kiln Controller)");
            continue;
        }

        // 1. Kiln Name & Status Badge
        screen.setCursor(b.x + 10, b.y + 10);
        screen.setTextColor(C_ORANGE, C_CARD_BG);
        screen.setTextSize(2);
        screen.printf("%.23s", k.name);

        // State Pill
        uint16_t stateCol = kilnStateToColor(k.telemetry.kilnState);
        const char* stateStr = kilnStateToString(k.telemetry.kilnState);
        int pillW = strlen(stateStr) * 6 + 10;
        int pillX = b.x + b.w - pillW - 8;
        screen.fillRect(pillX, b.y + 8, pillW, 16, 0x0000);
        screen.drawRect(pillX, b.y + 8, pillW, 16, stateCol);
        screen.setCursor(pillX + 5, b.y + 12);
        screen.setTextColor(stateCol, 0x0000);
        screen.setTextSize(1);
        screen.print(stateStr);

        screen.drawFastHLine(b.x + 10, b.y + 30, b.w - 20, C_CARD_BORDER);

        // 2. Primary Temperature (Sensor 0)
        float primaryTempF = (k.telemetry.sensorValidityMask & 0x01) ? celsiusToFahrenheit(k.telemetry.currentTempC[0]) : 0.0F;
        screen.setCursor(b.x + 10, b.y + 40);
        screen.setTextColor(C_TEXT_WHITE, C_CARD_BG);
        screen.setTextSize(3);
        screen.printf("%.1f", primaryTempF);

        screen.setCursor(b.x + 105, b.y + 46);
        screen.setTextSize(1);
        screen.setTextColor(C_TEXT_GRAY, C_CARD_BG);
        screen.print(" deg F");

        // 3. Profile Name or Manual Mode
        screen.setCursor(b.x + 10, b.y + 72);
        screen.setTextSize(1);
        screen.setTextColor(C_CYAN, C_CARD_BG);
        if (k.telemetry.kilnState == KilnState::Manual) {
            screen.printf("Mode: Manual (%u%% Power)", k.telemetry.ssrDutyPercent);
        } else if (k.telemetry.kilnState == KilnState::ProfileRunning || k.telemetry.kilnState == KilnState::Paused) {
            screen.printf("Profile: %.31s", k.telemetry.activeProfileName[0] ? k.telemetry.activeProfileName : "Active");
        } else {
            screen.print("Profile: Standby / Idle");
        }

        // 4. Touch to expand prompt
        screen.setCursor(b.x + 10, b.y + 98);
        screen.setTextColor(C_GREEN, C_CARD_BG);
        screen.setTextSize(1);
        screen.print("[ Touch to Open Fullscreen > ]");
    }
}

// -------------------------------------------------------------
// UI RENDERING: FULLSCREEN DETAIL / EXPANDED VIEW
// -------------------------------------------------------------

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
    screen.setCursor(14, 11);
    screen.setTextColor(C_TEXT_WHITE, C_BLUE);
    screen.setTextSize(1);
    screen.print("< FLEET GRID");

    // Title placed clearly to the right of the button (x: 108..370)
    screen.setCursor(108, 9);
    screen.setTextColor(C_ORANGE, C_HEADER_BG);
    screen.setTextSize(2);
    screen.printf("%.23s", k.active ? k.name : "KILN DETAIL");

    // [!] E-STOP Button (x: 380..472, y: 4..30)
    screen.fillRect(380, 4, 92, 26, C_RED_BTN);
    screen.drawRect(380, 4, 92, 26, C_TEXT_WHITE);
    screen.setCursor(398, 11);
    screen.setTextColor(C_TEXT_WHITE, C_RED_BTN);
    screen.setTextSize(1);
    screen.print("! E-STOP");

    // 2. Left Card: Thermal & Chamber State (x: 10..230, y: 42..245)
    screen.fillRect(10, 42, 220, 203, C_CARD_BG);
    screen.drawRect(10, 42, 220, 203, C_CARD_BORDER);

    screen.setCursor(20, 50);
    screen.setTextColor(C_ORANGE, C_CARD_BG);
    screen.setTextSize(2);
    screen.print("CHAMBER STATUS");
    screen.drawFastHLine(20, 70, 200, C_CARD_BORDER);

    screen.setCursor(140, 84);
    screen.setTextColor(C_TEXT_GRAY, C_CARD_BG);
    screen.setTextSize(2);
    screen.print(" deg F");

    screen.setTextSize(1);
    screen.setCursor(20, 122);
    screen.setTextColor(C_TEXT_WHITE, C_CARD_BG);
    screen.print("State:");

    screen.setCursor(20, 142);
    screen.setTextColor(C_TEXT_WHITE, C_CARD_BG);
    screen.print("Setpoint:");

    screen.setCursor(20, 162);
    screen.setTextColor(C_TEXT_WHITE, C_CARD_BG);
    screen.print("Heater:");

    screen.setCursor(20, 182);
    screen.setTextColor(C_TEXT_WHITE, C_CARD_BG);
    screen.print("Sensors:");

    screen.setCursor(20, 202);
    screen.setTextColor(C_TEXT_GRAY, C_CARD_BG);
    screen.print("Gradient:");

    screen.setCursor(20, 222);
    screen.setTextColor(C_TEXT_MUTED, C_CARD_BG);
    screen.print("Uptime:");

    // 3. Right Card: Operation, Step & Progress (x: 240..470, y: 42..245)
    screen.fillRect(240, 42, 230, 203, C_CARD_BG);
    screen.drawRect(240, 42, 230, 203, C_CARD_BORDER);

    screen.setCursor(250, 50);
    screen.setTextColor(C_CYAN, C_CARD_BG);
    screen.setTextSize(2);
    screen.print("SCHEDULE PROGRESS");
    screen.drawFastHLine(250, 70, 210, C_CARD_BORDER);

    screen.setTextSize(1);
    screen.setCursor(250, 78);
    screen.setTextColor(C_TEXT_GRAY, C_CARD_BG);
    screen.print("Profile:");

    screen.setCursor(250, 124);
    screen.setTextColor(C_TEXT_WHITE, C_CARD_BG);
    screen.print("Total Duration:");

    screen.setCursor(250, 142);
    screen.setTextColor(C_TEXT_WHITE, C_CARD_BG);
    screen.print("Elapsed Time:");

    screen.setCursor(250, 162);
    screen.setTextColor(C_TEXT_WHITE, C_CARD_BG);
    screen.print("Progress:");

    // Progress Bar Outline (x: 250..455, y: 180..196)
    screen.drawRect(250, 180, 205, 18, C_CARD_BORDER);

    screen.setCursor(250, 210);
    screen.setTextColor(C_TEXT_MUTED, C_CARD_BG);
    screen.print("Step Elapsed:");

    // 4. Bottom Control Bar Buttons (y: 254..312)
    // [ START ] Button (Green)
    screen.fillRect(10, 254, 105, 58, C_GREEN_BTN);
    screen.drawRect(10, 254, 105, 58, C_TEXT_WHITE);
    screen.setCursor(32, 274);
    screen.setTextColor(C_TEXT_WHITE, C_GREEN_BTN);
    screen.setTextSize(2);
    screen.print("START");

    // [ PAUSE ] Button (Cyan)
    screen.fillRect(125, 254, 105, 58, 0x032E);
    screen.drawRect(125, 254, 105, 58, C_TEXT_WHITE);
    screen.setCursor(145, 274);
    screen.setTextColor(C_TEXT_WHITE, 0x032E);
    screen.setTextSize(2);
    screen.print("PAUSE");

    // [ STOP ] Button (Red)
    screen.fillRect(240, 254, 105, 58, C_RED_BTN);
    screen.drawRect(240, 254, 105, 58, C_TEXT_WHITE);
    screen.setCursor(266, 274);
    screen.setTextColor(C_TEXT_WHITE, C_RED_BTN);
    screen.setTextSize(2);
    screen.print("STOP");

    // [ MANUAL ] Button (Orange)
    screen.fillRect(355, 254, 115, 58, 0x8280);
    screen.drawRect(355, 254, 115, 58, C_TEXT_WHITE);
    screen.setCursor(375, 274);
    screen.setTextColor(C_TEXT_WHITE, 0x8280);
    screen.setTextSize(2);
    screen.print("MANUAL");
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

    if (!k.active) {
        screen.fillRect(12, 72, 216, 171, C_CARD_BG);
        screen.setCursor(20, 100);
        screen.setTextColor(C_RED_BTN, C_CARD_BG);
        screen.setTextSize(2);
        screen.print("KILN OFFLINE");
        screen.setCursor(20, 130);
        screen.setTextColor(C_TEXT_GRAY, C_CARD_BG);
        screen.setTextSize(1);
        screen.print("Waiting for ESP-NOW link...");

        screen.fillRect(242, 72, 226, 171, C_CARD_BG);
        screen.setCursor(250, 100);
        screen.setTextColor(C_TEXT_GRAY, C_CARD_BG);
        screen.print("Telemetry paused.");
        return;
    }

    float tempTopF = (k.telemetry.sensorValidityMask & 0x01) ? celsiusToFahrenheit(k.telemetry.currentTempC[0]) : 0.0F;
    float tempBotF = (k.telemetry.sensorValidityMask & 0x02) ? celsiusToFahrenheit(k.telemetry.currentTempC[1]) : 0.0F;
    float targetF = celsiusToFahrenheit(k.telemetry.targetTempC);

    // --- Left Card: Surgical Text Overwriting (Zero-Flicker) ---
    // Primary Temperature Value
    screen.setCursor(20, 78);
    screen.setTextColor(C_TEXT_WHITE, C_CARD_BG);
    screen.setTextSize(4);
    screen.printf("%5.1f", tempTopF);

    screen.setTextSize(1);

    // State Value
    screen.setCursor(85, 122);
    screen.setTextColor(kilnStateToColor(k.telemetry.kilnState), C_CARD_BG);
    screen.printf("%-18s", kilnStateToString(k.telemetry.kilnState));

    // Setpoint Value
    screen.setCursor(85, 142);
    screen.setTextColor(C_YELLOW, C_CARD_BG);
    if (k.telemetry.kilnState == KilnState::Manual) {
        screen.print("Manual (No Target)  ");
    } else {
        screen.printf("%.0f deg F             ", targetF);
    }

    // Heater Duty Value
    screen.setCursor(85, 162);
    screen.setTextColor(k.telemetry.ssrDutyPercent > 0 ? C_ORANGE : C_TEXT_GRAY, C_CARD_BG);
    screen.printf("%3u%% Duty (SSR %-3s) ", k.telemetry.ssrDutyPercent, k.telemetry.ssrDutyPercent > 0 ? "ON" : "OFF");

    // Sensors Value
    screen.setCursor(85, 182);
    screen.setTextColor(C_CYAN, C_CARD_BG);
    screen.printf("T:%.1f B:%.1f F   ", tempTopF, tempBotF);

    // Gradient Value
    screen.setCursor(85, 202);
    screen.setTextColor(C_GREEN, C_CARD_BG);
    screen.printf("%.1f F (Optimal)   ", fabs(tempTopF - tempBotF));

    // Uptime Value
    screen.setCursor(85, 222);
    screen.setTextColor(C_TEXT_MUTED, C_CARD_BG);
    screen.printf("%lu s (Ch %u)       ", static_cast<unsigned long>(k.telemetry.uptimeSeconds), k.channel);

    // --- Right Card: Surgical Text Overwriting (Zero-Flicker) ---
    // Profile Name Value
    screen.setCursor(308, 76);
    screen.setTextColor(C_TEXT_WHITE, C_CARD_BG);
    screen.setTextSize(2);
    screen.printf("%-12.31s", k.telemetry.activeProfileName[0] ? k.telemetry.activeProfileName : "Standby");

    screen.setTextSize(1);

    // Step Info Value
    screen.setCursor(250, 104);
    screen.setTextColor(C_YELLOW, C_CARD_BG);
    if (k.telemetry.totalSegments > 0) {
        screen.printf("Step %u/%u: %-22.23s", k.telemetry.activeSegmentIndex + 1, k.telemetry.totalSegments,
            k.telemetry.activeSegmentName[0] ? k.telemetry.activeSegmentName : "Running");
    } else {
        screen.print("Step: N/A (Manual / Idle)         ");
    }

    // Durations
    char totalDurStr[24] = "00h 00m 00s";
    char elapsedStr[24] = "00h 00m 00s";
    formatDuration(k.telemetry.totalDurationSec, totalDurStr, sizeof(totalDurStr));
    formatDuration(k.telemetry.totalElapsedSec, elapsedStr, sizeof(elapsedStr));

    screen.setCursor(348, 124);
    screen.setTextColor(C_TEXT_GRAY, C_CARD_BG);
    screen.print(totalDurStr);

    screen.setCursor(348, 142);
    screen.setTextColor(C_CYAN, C_CARD_BG);
    screen.print(elapsedStr);

    // Percentage Calculation & Bar Update
    uint8_t percentComplete = 0;
    if (k.telemetry.totalDurationSec > 0 && k.telemetry.totalElapsedSec > 0) {
        percentComplete = static_cast<uint8_t>((static_cast<uint64_t>(k.telemetry.totalElapsedSec) * 100) / k.telemetry.totalDurationSec);
        if (percentComplete > 100) percentComplete = 100;
    }

    screen.setCursor(348, 162);
    screen.setTextColor(C_GREEN, C_CARD_BG);
    screen.printf("%3u%% Complete", percentComplete);

    // Progress Bar Fill (only redraws progress pixels)
    int fillW = (percentComplete * 201) / 100;
    if (fillW > 0) {
        screen.fillRect(252, 182, fillW, 14, C_GREEN);
    }
    if (fillW < 201) {
        screen.fillRect(252 + fillW, 182, 201 - fillW, 14, 0x0000);
    }

    // Step Elapsed Value
    char stepElapsedStr[24];
    formatDuration(k.telemetry.segmentElapsedSec, stepElapsedStr, sizeof(stepElapsedStr));
    screen.setCursor(348, 210);
    screen.setTextColor(C_TEXT_MUTED, C_CARD_BG);
    screen.print(stepElapsedStr);
}

// -------------------------------------------------------------
// TOUCH EVENT DISPATCHER
// -------------------------------------------------------------

void handleTouchEvents(const TouchPoint& pt) {
    Serial.printf("[TOUCH INPUT] X: %d, Y: %d, View: %s\n", pt.x, pt.y, currentView == ViewMode::Grid ? "Grid" : "Detail");

    if (currentView == ViewMode::Grid) {
        // 1. Check Global E-Stop button (x: 350..470, y: 4..30)
        if (pt.x >= 350 && pt.x <= 470 && pt.y >= 4 && pt.y <= 30) {
            Serial.println(">>> [TOUCH] GLOBAL EMERGENCY STOP BROADCAST <<<");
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
                    Serial.printf(">>> [TOUCH] Selected Kiln #%u: %s -> Switching to Fullscreen View <<<\n",
                        static_cast<unsigned>(i + 1), kilns[i].name);
                    selectedKilnIndex = i;
                    currentView = ViewMode::Detail;
                    viewNeedsRedraw = true;
                } else {
                    Serial.printf(">>> [TOUCH] Slot #%u is not active yet <<<\n", static_cast<unsigned>(i + 1));
                }
                return;
            }
        }
    } else if (currentView == ViewMode::Detail) {
        // 1. Check [< BACK TO FLEET] Button (x: 8..105, y: 4..32)
        if (pt.x >= 8 && pt.x <= 105 && pt.y >= 4 && pt.y <= 32) {
            Serial.println(">>> [TOUCH] Back to Fleet Grid View <<<");
            currentView = ViewMode::Grid;
            viewNeedsRedraw = true;
            return;
        }

        // 2. Check [!] E-STOP Button (x: 380..472, y: 4..30)
        if (pt.x >= 380 && pt.x <= 472 && pt.y >= 4 && pt.y <= 30) {
            Serial.println(">>> [TOUCH] EMERGENCY STOP PRESSED <<<");
            sendKilnCommand(RemoteCommand::Stop);
            return;
        }

        // 3. Bottom Action Buttons (y: 254..312)
        // [ START ] (x: 10..115)
        if (pt.x >= 10 && pt.x <= 115 && pt.y >= 254 && pt.y <= 312) {
            Serial.println(">>> [TOUCH] START PROFILE COMMAND <<<");
            sendKilnCommand(RemoteCommand::StartProfile);
            return;
        }

        // [ PAUSE / RESUME ] (x: 125..230)
        if (pt.x >= 125 && pt.x <= 230 && pt.y >= 254 && pt.y <= 312) {
            if (kilns[selectedKilnIndex].telemetry.kilnState == KilnState::Paused) {
                Serial.println(">>> [TOUCH] RESUME PROFILE COMMAND <<<");
                sendKilnCommand(RemoteCommand::ResumeProfile);
            } else {
                Serial.println(">>> [TOUCH] PAUSE PROFILE COMMAND <<<");
                sendKilnCommand(RemoteCommand::PauseProfile);
            }
            return;
        }

        // [ STOP ] (x: 240..345)
        if (pt.x >= 240 && pt.x <= 345 && pt.y >= 254 && pt.y <= 312) {
            Serial.println(">>> [TOUCH] STOP COMMAND <<<");
            sendKilnCommand(RemoteCommand::Stop);
            return;
        }

        // [ MANUAL ] (x: 355..470)
        if (pt.x >= 355 && pt.x <= 470 && pt.y >= 254 && pt.y <= 312) {
            if (kilns[selectedKilnIndex].telemetry.kilnState == KilnState::Manual) {
                Serial.println(">>> [TOUCH] MANUAL OFF COMMAND <<<");
                sendKilnCommand(RemoteCommand::SetManualPower, 0);
            } else {
                Serial.println(">>> [TOUCH] MANUAL 50% POWER COMMAND <<<");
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
    Serial.print("Remote Wi-Fi MAC: ");
    Serial.println(WiFi.macAddress());

    if (esp_now_init() == ESP_OK) {
        esp_now_register_recv_cb(onDataRecv);
        ensurePeer(kBroadcastMac);
        Serial.println("ESP-NOW Transceiver Ready.");
    } else {
        Serial.println("ERROR: ESP-NOW Init Failed!");
    }

    sendDiscoveryPing();

    drawGridStaticFrame();
}

void loop() {
    const uint32_t now = millis();

    // Check Touch Input
    TouchPoint pt = readTouch();
    if (pt.pressed) {
        if (!lastTouchPressed) {
            handleTouchEvents(pt);
        }
        lastTouchPressed = true;
    } else {
        lastTouchPressed = false;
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
        if (now - lastPingMs >= 400) {
            lastPingMs = now;
            currentChannel = (currentChannel % 11) + 1;
            esp_wifi_set_channel(currentChannel, WIFI_SECOND_CHAN_NONE);
            sendDiscoveryPing();
        }
    }

    // Handle View Redraw on state transition
    if (viewNeedsRedraw) {
        viewNeedsRedraw = false;
        if (currentView == ViewMode::Grid) {
            drawGridStaticFrame();
            updateGridTelemetry(true);
        } else if (currentView == ViewMode::Detail) {
            drawDetailStaticFrame();
            updateDetailTelemetry(true);
        }
    }

    // Periodic Telemetry Update (every 250ms) - only updates changed fields/cards
    if (now - lastTelemetryUiUpdateMs >= 250) {
        lastTelemetryUiUpdateMs = now;
        if (currentView == ViewMode::Grid) {
            updateGridTelemetry(false);
        } else if (currentView == ViewMode::Detail) {
            updateDetailTelemetry(false);
        }
    }

    static uint32_t lastHeartbeatMs = 0;
    if (now - lastHeartbeatMs >= 5000) {
        lastHeartbeatMs = now;
        Serial.printf("[REMOTE HEARTBEAT] Uptime: %lu s | View: %s | Active Kilns: %d\n",
            now / 1000, currentView == ViewMode::Grid ? "Grid" : "Detail", anyKilnActive ? 1 : 0);
    }

    delay(10);
}

