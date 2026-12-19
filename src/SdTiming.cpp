#include "SdTiming.h"

namespace {
SdTiming::Summary totals = {0, 0, "", 0, 0, 0, 0};
}

namespace SdTiming {

void record(const char* what, uint32_t durationMs) {
    ++totals.operations;
    totals.totalMs += durationMs;
    if (durationMs >= kSlowMs) ++totals.slow;
    if (durationMs >= kVerySlowMs) ++totals.verySlow;
    if (durationMs > totals.maxMs) {
        totals.maxMs = durationMs;
        totals.maxWhat = what;
        totals.maxAtUptimeSec = millis() / 1000U;
    }
}

void reset() {
    totals = {0, 0, "", 0, 0, 0, 0};
}

Summary summary() {
    return totals;
}

String summaryJson() {
    String json = "{\"operations\":" + String(static_cast<unsigned long>(totals.operations));
    json += ",\"maxMs\":" + String(static_cast<unsigned long>(totals.maxMs));
    json += ",\"maxOperation\":\"";
    json += totals.maxWhat;
    json += "\",\"maxAtUptimeSec\":" + String(static_cast<unsigned long>(totals.maxAtUptimeSec));
    json += ",\"over250ms\":" + String(static_cast<unsigned long>(totals.slow));
    json += ",\"over1000ms\":" + String(static_cast<unsigned long>(totals.verySlow));
    json += ",\"totalMs\":" + String(static_cast<unsigned long>(totals.totalMs)) + "}";
    return json;
}

}
