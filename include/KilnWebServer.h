#pragma once

#include <WebServer.h>
#include "KilnController.h"
#include "SdCardHeatingProfileRepository.h"
#include "WiFiProvisioningManager.h"

class EspNowKilnService;
class FiringLogger;

class KilnWebServer final {
public:
    KilnWebServer(KilnController& controller, WiFiProvisioningManager& wifi, SdCardHeatingProfileRepository& profiles);
    void setEspNowService(EspNowKilnService* espNow);
    void setFiringLogger(FiringLogger* firingLogger);
    void begin();
    void handleClient();

private:
    void sendStatus();
#if KILN_DEBUG
    void sendDebugLog();
#endif
    void sendProfiles();
    void sendProfile();
    void sendProfileExport();
    void handleProfileSave();
    void handleProfileImport();
    void handleProfileDelete();
    void handleProfileStart();
    void handleProfilePause();
    void handleProfileResume();
    void handleMode();
    void handleTarget();
    void handleCoils();
    void handleStop();
    void sendWiFiStatus();
    void sendWiFiScan();
    void handleWiFiScan();
    void handleWiFiConnect();
    void handleWiFiReset();
    void handleEspNowUnpair();
    void handleClearFaults();
    void sendFiringLogs();
    void sendFiringLog();

    KilnController& controller_;
    WiFiProvisioningManager& wifi_;
    SdCardHeatingProfileRepository& profiles_;
    EspNowKilnService* espNow_ = nullptr;
    FiringLogger* firingLogger_ = nullptr;
    WebServer server_{80};
};
