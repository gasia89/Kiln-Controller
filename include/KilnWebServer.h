#pragma once

#include <WebServer.h>
#include "KilnController.h"
#include "SdCardHeatingProfileRepository.h"
#include "WiFiProvisioningManager.h"

class AdminPassword;
class EspNowKilnService;
class FiringLogger;
class FirmwareUpdater;
class RemoteFirmwareUpdater;

class KilnWebServer final {
public:
    KilnWebServer(KilnController& controller, WiFiProvisioningManager& wifi, SdCardHeatingProfileRepository& profiles);
    void setEspNowService(EspNowKilnService* espNow);
    void setFiringLogger(FiringLogger* firingLogger);
    void setFirmwareUpdater(FirmwareUpdater* updater, AdminPassword* adminPassword);
    void setRemoteFirmwareUpdater(RemoteFirmwareUpdater* updater) { remoteFirmware_ = updater; }
    void begin();
    void handleClient();

private:
    void sendStatus();
    void sendDebugLog();
    void handleSdBench();
    void handleDebugMode();
    bool refuseUnlessDebugMode();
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
    void handleWiFiOffline();
    void handleClock();
    void handleEspNowUnpair();
    void handleClearFaults();
    void sendFiringLogs();
    void sendFiringLog();
    void sendFirmwarePage();
    void sendFirmwareStatus();
    void handleAdminPassword();
    void handleFirmwareUploadChunk();
    void handleFirmwareUploadDone();
    bool isAuthorized();
    void sendRemoteFirmwareStatus();
    void handleRemoteFirmwareUploadChunk();
    void handleRemoteFirmwareUploadDone();
    void handleRemoteFirmwareSend();
    void handleRemoteFirmwareCancel();

    KilnController& controller_;
    WiFiProvisioningManager& wifi_;
    SdCardHeatingProfileRepository& profiles_;
    EspNowKilnService* espNow_ = nullptr;
    FiringLogger* firingLogger_ = nullptr;
    FirmwareUpdater* firmwareUpdater_ = nullptr;
    AdminPassword* adminPassword_ = nullptr;
    uint32_t lastAuthFailureMs_ = 0;
    // Firmware upload in progress (one at a time; the upload runs inside handleClient()).
    bool uploadInstallStarted_ = false;
    bool uploadInstalled_ = false;
    uint32_t uploadStartedMs_ = 0;
    String uploadError_;
    RemoteFirmwareUpdater* remoteFirmware_ = nullptr;
    bool remoteUploadStarted_ = false;
    bool remoteUploadStored_ = false;
    String remoteUploadError_;
    WebServer server_{80};
};
