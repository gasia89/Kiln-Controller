#include "KilnClock.h"

#include <Preferences.h>
#include <esp_sntp.h>
#include <sys/time.h>
#include <time.h>
#include "DebugLog.h"

namespace {
constexpr char kNamespace[] = "clock";
constexpr char kZoneKey[] = "zone";
constexpr char kRuleKey[] = "tz";
constexpr int64_t kValidAfter = 1700000000;  // 2023-11-14; anything earlier means never set
constexpr int64_t kValidBefore = 2145916800; // 2038-01-01: time_t is 32-bit on this core
constexpr char kDefaultRule[] = "UTC0";

KilnClock::Source currentSource = KilnClock::Source::None;
String zone;
String rule = kDefaultRule;

void applyRule() {
    setenv("TZ", rule.c_str(), 1);
    tzset();
}

void onNetworkSync(struct timeval*) {
    const bool first = currentSource != KilnClock::Source::Network;
    currentSource = KilnClock::Source::Network;
    if (first) {
        debugLog.println("Clock set from internet time.");
    }
}

bool plausibleRule(const String& value) {
    if (value.isEmpty() || value.length() > 63) return false;
    for (size_t i = 0; i < value.length(); ++i) {
        const char c = value[i];
        if (!(isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == ':' || c == ',' ||
              c == '.' || c == '/' || c == '<' || c == '>')) {
            return false;
        }
    }
    return isalpha(static_cast<unsigned char>(value[0])) || value[0] == '<';
}

bool plausibleZoneName(const String& value) {
    if (value.length() > 48) return false;
    for (size_t i = 0; i < value.length(); ++i) {
        const char c = value[i];
        if (!(isalnum(static_cast<unsigned char>(c)) || c == '/' || c == '_' || c == '-' || c == '+')) return false;
    }
    return true;
}
}

namespace KilnClock {

void begin() {
    Preferences prefs;
    if (prefs.begin(kNamespace, true)) {
        zone = prefs.getString(kZoneKey, "");
        rule = prefs.getString(kRuleKey, kDefaultRule);
        prefs.end();
    }
    if (!plausibleRule(rule)) rule = kDefaultRule;
    applyRule();
    // The ESP32 keeps its clock through a restart (not a power cut): a valid time here was set before.
    if (isSet()) {
        currentSource = Source::Device;
    }
}

void startNetworkTime() {
    sntp_set_time_sync_notification_cb(onNetworkSync);
    configTzTime(rule.c_str(), "pool.ntp.org", "time.nist.gov");
}

bool isSet() {
    const int64_t now = static_cast<int64_t>(time(nullptr));
    return now > kValidAfter && now < kValidBefore;
}

Source source() {
    return isSet() ? currentSource : Source::None;
}

const char* sourceName() {
    switch (source()) {
    case Source::Device: return "device";
    case Source::Network: return "network";
    default: return "none";
    }
}

String zoneName() { return zone; }
String posixZone() { return rule; }

bool setFromDevice(uint64_t epochMs) {
    if (source() == Source::Network) {
        return false;
    }
    const int64_t secondsWide = static_cast<int64_t>(epochMs / 1000ULL);
    if (secondsWide <= kValidAfter || secondsWide >= kValidBefore) {
        return false;
    }
    const time_t seconds = static_cast<time_t>(secondsWide);
    struct timeval tv = {seconds, static_cast<suseconds_t>((epochMs % 1000ULL) * 1000ULL)};
    settimeofday(&tv, nullptr);
    currentSource = Source::Device;
    debugLog.println("Clock set from a browser's time (no internet time).");
    return true;
}

bool setZone(const String& ianaName, const String& posixRule) {
    if (!plausibleRule(posixRule) || !plausibleZoneName(ianaName)) {
        return false;
    }
    if (ianaName == zone && posixRule == rule) {
        return true;
    }
    zone = ianaName;
    rule = posixRule;
    Preferences prefs;
    if (prefs.begin(kNamespace, false)) {
        prefs.putString(kZoneKey, zone);
        prefs.putString(kRuleKey, rule);
        prefs.end();
    }
    applyRule();
    debugLog.println("Time zone set to " + (zone.isEmpty() ? rule : zone) + " (" + rule + ").");
    return true;
}

String statusJson() {
    const time_t now = time(nullptr);
    String local;
    if (isSet()) {
        struct tm t = {};
        localtime_r(&now, &t);
        char buf[24];
        strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &t);
        local = buf;
    }
    String json = String("{\"set\":") + (isSet() ? "true" : "false") + ",\"source\":\"" + sourceName() +
                  "\",\"utc\":" + String(isSet() ? static_cast<uint32_t>(now) : 0U) + ",\"local\":\"" + local +
                  "\",\"zone\":\"" + zone + "\"}";
    return json;
}

}
