#include <Arduino.h>
#include <WiFi.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include "Ct1780ThermocoupleReader.h"
#include "DebugLog.h"
#include "EspNowKilnService.h"
#include "AdminPassword.h"
#include "FiringLogger.h"
#include "FirmwareUpdater.h"
#include "UploadGuard.h"
#include "DebugMode.h"
#include "RemoteFirmwareUpdater.h"
#include "KilnController.h"
#include "KilnWebServer.h"
#include "PidController.h"
#include "SafetyMonitor.h"
#include "SdCardHeatingProfileRepository.h"
#include "WiFiProvisioningManager.h"
#include "KilnClock.h"

namespace {
constexpr uint8_t kThermocoupleDataPin = 14; // Pin labeled 14/D6
constexpr uint8_t kCoilOnePin = 25;          // Pin labeled 25/D2
constexpr uint8_t kCoilTwoPin = 26;          // Pin labeled 26/D3
constexpr size_t kThermocoupleCount = 1;
constexpr float kThermocoupleOffsetsFahrenheit[16] = {};
constexpr uint32_t kSsrWindowMs = 2000;

// Software safety ceiling. SET THIS TO YOUR KILN'S RATED MAXIMUM before firing.
// It does not replace an independent hardware over-temperature cutoff.
constexpr float kMaxKilnTemperatureFahrenheit = 2350.0F;
// The loop must check in within this time or the chip resets (outputs drop with it).

constexpr uint8_t kSdCsPin = 13;   // Pin labeled 13/D7
constexpr uint8_t kSdSckPin = 18;  // Pin labeled 18/SCK
constexpr uint8_t kSdMisoPin = 19; // Pin labeled 19/MISO
constexpr uint8_t kSdMosiPin = 23; // Pin labeled 23/MOSI
constexpr uint32_t kLogRetentionHours = 48; // Configurable SD log retention history in hours

Ct1780ThermocoupleReader thermocouples(kThermocoupleDataPin, kThermocoupleCount, kThermocoupleOffsetsFahrenheit);
TimeProportionalSsr coilOne(kCoilOnePin, kSsrWindowMs);
TimeProportionalSsr coilTwo(kCoilTwoPin, kSsrWindowMs);

SafetyConfig makeSafetyConfig() {
    SafetyConfig config;
    config.maxTemperatureFahrenheit = kMaxKilnTemperatureFahrenheit;
    config.expectedSensorCount = kThermocoupleCount;
    return config;
}

SafetyMonitor safety(makeSafetyConfig());

// Temperature control. Starting values chosen against a simulated kiln (see
// test/test_kiln_control); tune on the real kiln from firing logs.
PidConfig makePidConfig() {
    PidConfig config;
    config.sampleMs = kSsrWindowMs; // One PID decision per SSR window
    return config;
}

// Regulate on the hottest thermocouple so no measured zone runs above the setpoint.
constexpr ControlSensorPolicy kControlSensorPolicy = ControlSensorPolicy::Hottest;

KilnController kiln(thermocouples, coilOne, coilTwo, safety, makePidConfig(), kControlSensorPolicy);
WiFiProvisioningManager wifi;
SdCardHeatingProfileRepository sdProfiles(kSdCsPin, kSdSckPin, kSdMisoPin, kSdMosiPin);
KilnWebServer web(kiln, wifi, sdProfiles);
EspNowKilnService espNowService(kiln, sdProfiles, "Kiln #1 (Studio)");
FiringLogger firingLogger(kiln);
FirmwareUpdater firmwareUpdater(kiln);
RemoteFirmwareUpdater remoteFirmware(espNowService, firmwareUpdater);
AdminPassword adminPassword;

// USB serial commands (physical access only). "reset-admin-password" clears a forgotten admin password.
void serviceSerialCommands() {
    static String line;
    while (Serial.available() > 0) {
        const char c = static_cast<char>(Serial.read());
        if (c == '\r' || c == '\n') {
            line.trim();
            if (line == "reset-admin-password") {
                adminPassword.clear();
                debugLog.println("Admin password cleared; set a new one on the Firmware page.");
            } else if (line.length() > 0) {
                debugLog.print("Unknown serial command: ");
                debugLog.println(line);
            }
            line = "";
        } else if (line.length() < 64) {
            line += c;
        }
    }
}

const char* resetReasonName(esp_reset_reason_t reason) {
    switch (reason) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "external pin";
    case ESP_RST_SW: return "software restart";
    case ESP_RST_PANIC: return "panic/exception";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "other watchdog";
    case ESP_RST_DEEPSLEEP: return "deep sleep wake";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "SDIO";
    default: return "unknown";
    }
}

bool isAbnormalReset(esp_reset_reason_t reason) {
    return reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT ||
           reason == ESP_RST_WDT || reason == ESP_RST_BROWNOUT || reason == ESP_RST_UNKNOWN;
}
}

void setup() {
    Serial.begin(115200);
    debugLog.begin(Serial);
    DebugMode::begin();
    KilnClock::begin();
    debugLog.println("KilnManager starting up...");

    if (sdProfiles.begin()) {
        debugLog.println("SD Card mounted successfully.");
        debugLog.print("SD Card Size: ");
        debugLog.print(String(static_cast<unsigned long>(sdProfiles.cardSize() / (1024 * 1024))));
        debugLog.println(" MB");

        if (debugLog.enableSdLogging(SD, "/logs", kLogRetentionHours)) {
            debugLog.print("SD Card Log Persist Enabled: retaining ");
            debugLog.print(String(kLogRetentionHours));
            debugLog.println(" hours of log history in /logs");
        }

        String selfTestError;
        if (sdProfiles.performSelfTest(selfTestError)) {
            debugLog.println("SD Card Hardware Self-Test: PASSED (read/write verified)");
        } else {
            debugLog.print("SD Card Hardware Self-Test FAILED: ");
            debugLog.println(selfTestError);
        }

        sdProfiles.seedDefaultProfileIfEmpty();
        firingLogger.begin(SD, "/firings");
        remoteFirmware.begin(SD, "/firmware");
    } else {
        debugLog.println("WARNING: SD Card failed to mount! Check wiring and card insertion.");
    }

    kiln.begin();

    // Startup policy: outputs always start off and nothing resumes on its own. After an
    // abnormal reset the controller also refuses to heat until the operator clears the fault.
    const esp_reset_reason_t resetReason = esp_reset_reason();
    debugLog.print("Reset reason: ");
    debugLog.println(resetReasonName(resetReason));
    if (isAbnormalReset(resetReason)) {
        safety.latch(SafetyFault::AbnormalReset);
        debugLog.println("!!! SAFETY FAULT LATCHED: abnormal reset; clear faults to enable heating");
    }
    debugLog.print("Safety maximum temperature: ");
    debugLog.print(String(kMaxKilnTemperatureFahrenheit, 0));
    debugLog.println(" F");

    wifi.begin();
    debugLog.print("Kiln Manager network state: ");
    debugLog.println(wifi.stateName());
    debugLog.print("Kiln Manager IP: ");
    debugLog.println(wifi.ipAddress());
    if (wifi.isSetupMode()) {
        debugLog.print("Kiln Manager setup SSID: ");
        debugLog.println(wifi.setupSsid());
        debugLog.print("Kiln Manager setup password: ");
        debugLog.println(wifi.setupPassword());
    }

    espNowService.begin();
    firmwareUpdater.begin();
    adminPassword.begin();
    web.setEspNowService(&espNowService);
    web.setFirmwareUpdater(&firmwareUpdater, &adminPassword);
    web.setRemoteFirmwareUpdater(&remoteFirmware);
    web.setFiringLogger(&firingLogger);
    web.begin();

    // Hardware watchdog on the loop task: a hang resets the chip, which drops the SSR outputs
    // and latches AbnormalReset on the next boot.
    esp_task_wdt_init(kLoopWatchdogTimeoutSeconds, true);
    esp_task_wdt_add(nullptr);
}

void loop() {
    const uint32_t now = millis();
    wifi.update();
    kiln.update(now);
    espNowService.update(now);
    firingLogger.update(now);
    web.handleClient();
    firmwareUpdater.update(now, wifi.state() == WiFiProvisioningManager::State::Connected);
    remoteFirmware.update(now);
    serviceSerialCommands();
    debugLog.update(now);
    esp_task_wdt_reset();
    delay(10);
}
