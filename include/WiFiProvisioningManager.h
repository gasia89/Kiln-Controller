#pragma once

#include <Arduino.h>
#include <IPAddress.h>

class WiFiProvisioningManager final {
public:
    enum class State {
        SetupAccessPoint,
        Scanning,
        Connecting,
        Connected,
        RecoveryAccessPoint, // saved Wi-Fi unreachable: own network with the full UI, retrying the saved one
        Offline              // chosen at setup: no Wi-Fi, own network with the full UI
    };

    void begin();
    void update();
    bool startScan();
    bool scanInProgress() const;
    String scanResultsJson() const;
    bool connect(const String& ssid, const String& password);
    void clearCredentials();
    bool useOffline(); // setup without Wi-Fi: keep the kiln's own network and serve the full UI on it

    State state() const;
    const char* stateName() const;
    bool isSetupMode() const;   // the kiln's own network (setup access point) is up
    bool needsSetup() const;    // first start: no Wi-Fi saved and offline not chosen; "/" shows the setup page
    String ipAddress() const;
    int signalDbm() const;      // station signal strength (RSSI) while connected to Wi-Fi; 0 otherwise
    String setupSsid() const;
    String setupPassword() const;

private:
    static constexpr uint32_t kConnectionTimeoutMs = 15000;
    static constexpr uint32_t kReconnectIntervalMs = 30000;
    static constexpr uint32_t kRecoveryRetryMs = 120000; // retry the saved Wi-Fi this often while unreachable

    void startAccessPoint(State state);
    void startStationConnection();
    bool validCredentials(const String& ssid, const String& password) const;
    String chipSuffix() const;

    State state_ = State::SetupAccessPoint;
    uint32_t stateChangedAtMs_ = 0;
    uint32_t reconnectAtMs_ = 0;
    String setupSsid_;
    String setupPassword_;
    String stationSsid_;
    String stationPassword_;
    int scanResultCount_ = -2;
    bool setupApActive_ = false;
    uint32_t setupApDisableAtMs_ = 0;
    bool offline_ = false;
    State stateBeforeScan_ = State::SetupAccessPoint;
    bool retryingFromRecovery_ = false;
};