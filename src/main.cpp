#include <Arduino.h>
#include <WiFi.h>
#include "Ct1780ThermocoupleReader.h"
#include "DebugLog.h"
#include "KilnController.h"
#include "KilnWebServer.h"
#include "SdCardHeatingProfileRepository.h"
#include "WiFiProvisioningManager.h"

namespace {
constexpr uint8_t kThermocoupleDataPin = 14; // Pin labeled 14/D6
constexpr uint8_t kCoilOnePin = 25;          // Pin labeled 25/D2
constexpr uint8_t kCoilTwoPin = 26;          // Pin labeled 26/D3
constexpr size_t kThermocoupleCount = 1;
constexpr float kThermocoupleOffsetsFahrenheit[16] = {};
constexpr uint32_t kSsrWindowMs = 2000;

constexpr uint8_t kSdCsPin = 13;   // Pin labeled 13/D7
constexpr uint8_t kSdSckPin = 18;  // Pin labeled 18/SCK
constexpr uint8_t kSdMisoPin = 19; // Pin labeled 19/MISO
constexpr uint8_t kSdMosiPin = 23; // Pin labeled 23/MOSI
constexpr uint32_t kLogRetentionHours = 48; // Configurable SD log retention history in hours

Ct1780ThermocoupleReader thermocouples(kThermocoupleDataPin, kThermocoupleCount, kThermocoupleOffsetsFahrenheit);
TimeProportionalSsr coilOne(kCoilOnePin, kSsrWindowMs);
TimeProportionalSsr coilTwo(kCoilTwoPin, kSsrWindowMs);
KilnController kiln(thermocouples, coilOne, coilTwo);
WiFiProvisioningManager wifi;
SdCardHeatingProfileRepository sdProfiles(kSdCsPin, kSdSckPin, kSdMisoPin, kSdMosiPin);
KilnWebServer web(kiln, wifi, sdProfiles);
}

void setup() {
    Serial.begin(115200);
    debugLog.begin(Serial);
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
    } else {
        debugLog.println("WARNING: SD Card failed to mount! Check wiring and card insertion.");
    }

    kiln.begin();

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

    web.begin();
}

void loop() {
    const uint32_t now = millis();
    wifi.update();
    kiln.update(now);
    web.handleClient();
    debugLog.update(now);
    delay(10);
}
