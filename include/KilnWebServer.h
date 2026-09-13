#pragma once

#include <WebServer.h>
#include "KilnController.h"
#include "SdCardHeatingProfileRepository.h"
#include "WiFiProvisioningManager.h"

class KilnWebServer final {
public:
    KilnWebServer(KilnController& controller, WiFiProvisioningManager& wifi, SdCardHeatingProfileRepository& profiles);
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

    KilnController& controller_;
    WiFiProvisioningManager& wifi_;
    SdCardHeatingProfileRepository& profiles_;
    WebServer server_{80};
};
