#include "DebugMode.h"

#include <Preferences.h>
#include "DebugLog.h"

namespace {
constexpr char kNamespace[] = "debug";
constexpr char kKey[] = "on";
bool debugOn = false;
}

namespace DebugMode {

void begin() {
    Preferences prefs;
    if (prefs.begin(kNamespace, true)) {
        debugOn = prefs.getBool(kKey, false);
        prefs.end();
    }
    debugLog.setLiveBuffer(debugOn);
    if (debugOn) {
        debugLog.println("Debug mode is on (turn it off in Settings when finished).");
    }
}

bool enabled() {
    return debugOn;
}

void set(bool enabled) {
    if (enabled == debugOn) {
        return;
    }
    debugOn = enabled;
    Preferences prefs;
    if (prefs.begin(kNamespace, false)) {
        prefs.putBool(kKey, enabled);
        prefs.end();
    }
    debugLog.setLiveBuffer(enabled);
    debugLog.println(enabled ? "Debug mode turned on." : "Debug mode turned off.");
}

}
