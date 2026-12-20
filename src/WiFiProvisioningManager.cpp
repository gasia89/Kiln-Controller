#include "WiFiProvisioningManager.h"
#include "DebugLog.h"
#include "KilnClock.h"

#include <ESPmDNS.h>
#include <Preferences.h>
#include <WiFi.h>

namespace {
constexpr char kPreferenceNamespace[] = "wifi";
constexpr char kHostName[] = "kilnmanager";
constexpr char kSsidKey[] = "ssid";
constexpr char kPasswordKey[] = "password";
constexpr char kOfflineKey[] = "offline";

// The radio's reason for the last station disconnect (set from the Wi-Fi event task), for the log.
volatile uint8_t lastDisconnectReason = 0;

void logDisconnectReason() {
    const uint8_t reason = lastDisconnectReason;
    if (reason == 0) {
        debugLog.println("no reason reported");
        return;
    }
    debugLog.print(WiFi.disconnectReasonName(static_cast<wifi_err_reason_t>(reason)));
    debugLog.print(" (reason ");
    debugLog.print(String(reason));
    debugLog.println(")");
}
}

void WiFiProvisioningManager::begin() {
    WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t info) {
        lastDisconnectReason = info.wifi_sta_disconnected.reason;
    }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    const String suffix = chipSuffix();
    setupSsid_ = "KilnManager-" + suffix;
    setupPassword_ = "KilnSetup-" + suffix;

    Preferences preferences;
    preferences.begin(kPreferenceNamespace, true);
    stationSsid_ = preferences.getString(kSsidKey, "");
    stationPassword_ = preferences.getString(kPasswordKey, "");
    offline_ = preferences.getBool(kOfflineKey, false);
    preferences.end();

    if (stationSsid_.isEmpty()) {
        startAccessPoint(offline_ ? State::Offline : State::SetupAccessPoint);
        return;
    }
    startStationConnection();
}

void WiFiProvisioningManager::update() {
    const uint32_t now = millis();

    if (state_ == State::Scanning) {
        const int result = WiFi.scanComplete();
        if (result >= 0 || result == WIFI_SCAN_FAILED) {
            scanResultCount_ = result;
            state_ = stateBeforeScan_;
            stateChangedAtMs_ = now;
        }
        return;
    }

    if (state_ == State::Connecting) {
        if (WiFi.status() == WL_CONNECTED) {
            MDNS.begin(kHostName);
            KilnClock::startNetworkTime(); // internet time replaces any time set from a browser
            retryingFromRecovery_ = false;
            setupApDisableAtMs_ = setupApActive_ ? now + 5000 : 0;
            state_ = State::Connected;
            stateChangedAtMs_ = now;
            debugLog.print("Kiln Manager connected. Station IP: ");
            debugLog.print(WiFi.localIP().toString());
            debugLog.print(", signal ");
            debugLog.print(String(WiFi.RSSI()));
            debugLog.println(" dBm");
            return;
        }
        if (now - stateChangedAtMs_ >= kConnectionTimeoutMs) {
            debugLog.print("Kiln Manager could not join Wi-Fi: ");
            logDisconnectReason();
            if (retryingFromRecovery_) {
                // Still unreachable: stop trying, but keep the kiln's own network up for whoever is using it.
                WiFi.disconnect(false, false);
                state_ = State::RecoveryAccessPoint;
                stateChangedAtMs_ = now;
                retryingFromRecovery_ = false;
                return;
            }
            startAccessPoint(State::RecoveryAccessPoint);
            debugLog.print("Kiln Manager connection failed. Recovery SSID: ");
            debugLog.println(setupSsid_);
            debugLog.print("Kiln Manager recovery password: ");
            debugLog.println(setupPassword_);
            debugLog.print("Kiln Manager recovery IP: ");
            debugLog.println(WiFi.softAPIP().toString());
        }
        return;
    }

    // The router may come back (a power cut can restart the kiln before the router is up).
    if (state_ == State::RecoveryAccessPoint && !stationSsid_.isEmpty() && now - stateChangedAtMs_ >= kRecoveryRetryMs) {
        debugLog.println("Kiln Manager retrying saved Wi-Fi.");
        retryingFromRecovery_ = true;
        startStationConnection();
        return;
    }

    if (state_ == State::Connected && setupApActive_ && static_cast<int32_t>(now - setupApDisableAtMs_) >= 0) {
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_STA);
        setupApActive_ = false;
        setupApDisableAtMs_ = 0;
    }

    if (state_ == State::Connected && WiFi.status() != WL_CONNECTED) {
        if (setupApActive_) {
            WiFi.softAPdisconnect(true);
            WiFi.mode(WIFI_STA);
            setupApActive_ = false;
            setupApDisableAtMs_ = 0;
        }
        if (reconnectAtMs_ == 0) {
            debugLog.print("Kiln Manager lost Wi-Fi, reconnecting in 30 s: ");
            logDisconnectReason();
            reconnectAtMs_ = now + kReconnectIntervalMs;
        } else if (static_cast<int32_t>(now - reconnectAtMs_) >= 0) {
            reconnectAtMs_ = 0;
            startStationConnection();
        }
    }
}

bool WiFiProvisioningManager::startScan() {
    if (!isSetupMode() || state_ == State::Scanning) {
        return false;
    }
    WiFi.scanDelete();
    scanResultCount_ = -2;
    if (WiFi.scanNetworks(true, true) == WIFI_SCAN_FAILED) {
        return false;
    }
    stateBeforeScan_ = state_;
    state_ = State::Scanning;
    stateChangedAtMs_ = millis();
    return true;
}

bool WiFiProvisioningManager::scanInProgress() const {
    return state_ == State::Scanning;
}

String WiFiProvisioningManager::scanResultsJson() const {
    if (scanResultCount_ < 0) {
        return "[]";
    }

    String json = "[";
    for (int index = 0; index < scanResultCount_; ++index) {
        if (index > 0) {
            json += ",";
        }
        String ssid = WiFi.SSID(index);
        ssid.replace("\\", "\\\\");
        ssid.replace("\"", "\\\"");
        json += "{\"ssid\":\"" + ssid + "\",\"rssi\":" + String(WiFi.RSSI(index)) + ",\"open\":" + String(WiFi.encryptionType(index) == WIFI_AUTH_OPEN ? "true" : "false") + "}";
    }
    json += "]";
    return json;
}

bool WiFiProvisioningManager::connect(const String& ssid, const String& password) {
    if (!isSetupMode() || !validCredentials(ssid, password)) {
        return false;
    }

    Preferences preferences;
    preferences.begin(kPreferenceNamespace, false);
    preferences.putString(kSsidKey, ssid);
    preferences.putString(kPasswordKey, password);
    preferences.remove(kOfflineKey);
    preferences.end();
    stationSsid_ = ssid;
    stationPassword_ = password;
    offline_ = false;
    retryingFromRecovery_ = false;
    startStationConnection();
    return true;
}

bool WiFiProvisioningManager::useOffline() {
    if (!isSetupMode()) {
        return false;
    }
    Preferences preferences;
    preferences.begin(kPreferenceNamespace, false);
    preferences.putBool(kOfflineKey, true);
    preferences.end();
    offline_ = true;
    if (state_ == State::SetupAccessPoint) {
        state_ = State::Offline; // the access point is already up
        stateChangedAtMs_ = millis();
    }
    debugLog.println("Kiln Manager set up without Wi-Fi.");
    return true;
}

void WiFiProvisioningManager::clearCredentials() {
    Preferences preferences;
    preferences.begin(kPreferenceNamespace, false);
    preferences.clear();
    preferences.end();
    stationSsid_.clear();
    stationPassword_.clear();
    offline_ = false;
    startAccessPoint(State::SetupAccessPoint);
}

WiFiProvisioningManager::State WiFiProvisioningManager::state() const { return state_; }

const char* WiFiProvisioningManager::stateName() const {
    switch (state_) {
    case State::SetupAccessPoint: return "setup_ap";
    case State::Scanning: return "scanning";
    case State::Connecting: return "connecting";
    case State::Connected: return "connected";
    case State::RecoveryAccessPoint: return "recovery_ap";
    case State::Offline: return "offline";
    }
    return "unknown";
}

bool WiFiProvisioningManager::isSetupMode() const {
    return state_ == State::SetupAccessPoint || state_ == State::RecoveryAccessPoint || state_ == State::Offline ||
           state_ == State::Scanning || (state_ == State::Connecting && setupApActive_);
}

bool WiFiProvisioningManager::needsSetup() const {
    return stationSsid_.isEmpty() && !offline_;
}

String WiFiProvisioningManager::ipAddress() const {
    return isSetupMode() ? WiFi.softAPIP().toString() : WiFi.localIP().toString();
}

int WiFiProvisioningManager::signalDbm() const {
    return state_ == State::Connected && WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0;
}

String WiFiProvisioningManager::setupSsid() const { return setupSsid_; }
String WiFiProvisioningManager::setupPassword() const { return setupPassword_; }

void WiFiProvisioningManager::startAccessPoint(State state) {
    MDNS.end();
    // Disconnect but keep the radio on: turning Wi-Fi off makes the core deinitialise it, which also
    // tears down ESP-NOW, and nothing would start it again.
    WiFi.disconnect(false, true);
    // AP+station rather than AP only: ESP-NOW peers use the station interface, so the remote keeps
    // working while the kiln runs its own network.
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP(setupSsid_.c_str(), setupPassword_.c_str());
    setupApActive_ = true;
    state_ = state;
    stateChangedAtMs_ = millis();
    reconnectAtMs_ = 0;
    setupApDisableAtMs_ = 0;
}

void WiFiProvisioningManager::startStationConnection() {
    const bool keepSetupAp = setupApActive_;
    if (keepSetupAp) {
        WiFi.mode(WIFI_AP_STA);
        WiFi.softAP(setupSsid_.c_str(), setupPassword_.c_str());
    } else {
        WiFi.mode(WIFI_STA);
    }
    WiFi.setHostname("kilnmanager");
    lastDisconnectReason = 0;
    WiFi.begin(stationSsid_.c_str(), stationPassword_.c_str());
    state_ = State::Connecting;
    stateChangedAtMs_ = millis();
    reconnectAtMs_ = 0;
}

bool WiFiProvisioningManager::validCredentials(const String& ssid, const String& password) const {
    return !ssid.isEmpty() && ssid.length() <= 32 && (password.isEmpty() || (password.length() >= 8 && password.length() <= 63));
}

String WiFiProvisioningManager::chipSuffix() const {
    const uint64_t chipId = ESP.getEfuseMac();
    char suffix[7] = {};
    snprintf(suffix, sizeof(suffix), "%06llX", chipId & 0xFFFFFFULL);
    return String(suffix);
}