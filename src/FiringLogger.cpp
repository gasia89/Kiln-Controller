#include "KilnClock.h"
#include "FiringLogger.h"
#include "SdTiming.h"

#include <time.h>
#include "DebugLog.h"

namespace {
constexpr const char* kPrefix = "firing_";
constexpr const char* kSuffix = ".csv";
constexpr time_t kClockValidAfter = 1700000000; // NTP has set the clock

String utcNow() {
    const time_t now = time(nullptr);
    if (now < kClockValidAfter) {
        return String();
    }
    struct tm utc;
    gmtime_r(&now, &utc);
    char buffer[24];
    strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return String(buffer);
}

const char* modeName(KilnController::Mode mode) {
    switch (mode) {
    case KilnController::Mode::Manual: return "manual";
    case KilnController::Mode::Automatic: return "automatic";
    case KilnController::Mode::Profile: return "profile";
    }
    return "unknown";
}

const char* profileStateName(HeatingProfileRunState state) {
    switch (state) {
    case HeatingProfileRunState::Idle: return "idle";
    case HeatingProfileRunState::Running: return "running";
    case HeatingProfileRunState::Paused: return "paused";
    case HeatingProfileRunState::Completed: return "completed";
    case HeatingProfileRunState::Stopped: return "stopped";
    case HeatingProfileRunState::Invalid: return "invalid";
    }
    return "unknown";
}

const char* phaseName(SegmentPhase phase) {
    switch (phase) {
    case SegmentPhase::Ramping: return "ramping";
    case SegmentPhase::WaitingForTemperature: return "waiting";
    case SegmentPhase::Holding: return "holding";
    }
    return "";
}

String csvTemperature(const TemperatureSample& sample) {
    return sample.valid ? String(sample.fahrenheit, 1) : String();
}

// Profile names are free text; keep the header comment on one line and CSV-safe.
String sanitize(const char* text) {
    String out;
    for (const char* c = text; c != nullptr && *c != '\0'; ++c) {
        out += (*c == '\n' || *c == '\r' || *c == ',') ? ' ' : *c;
    }
    return out;
}
}

FiringLogger::FiringLogger(KilnController& kiln, const FiringLogConfig& config, size_t maxFiles)
    : kiln_(kiln), session_(config), maxFiles_(maxFiles) {}

bool FiringLogger::begin(fs::FS& fs, const char* directory) {
    directory_ = directory;
    if (!fs.exists(directory_) && !fs.mkdir(directory_)) {
        debugLog.println("FiringLogger: cannot create firing log directory; logging disabled.");
        return false;
    }

    uint32_t maxIndex = 0;
    File dir = fs.open(directory_);
    if (dir) {
        for (File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
            uint32_t index = 0;
            if (!entry.isDirectory() && parseIndex(entry.name(), index) && index > maxIndex) {
                maxIndex = index;
            }
            entry.close();
        }
        dir.close();
    }
    nextIndex_ = maxIndex + 1;
    fs_ = &fs;
    debugLog.print("FiringLogger: ready; next log ");
    debugLog.println(pathFor(nextIndex_));
    return true;
}

FiringLogInputs FiringLogger::snapshot(uint32_t nowMs) const {
    FiringLogInputs inputs;
    const KilnController::Mode mode = kiln_.mode();
    const HeatingProfileRunState profileState = kiln_.profileState();
    inputs.regulating = mode == KilnController::Mode::Automatic ||
                        (mode == KilnController::Mode::Profile && profileState == HeatingProfileRunState::Running);
    inputs.profilePaused = mode == KilnController::Mode::Profile && profileState == HeatingProfileRunState::Paused;
    inputs.outputPercent = kiln_.outputPercent();
    inputs.controlTemperatureValid = kiln_.controlTemperature(inputs.controlTemperatureFahrenheit);
    inputs.mode = static_cast<uint8_t>(mode);
    inputs.profileState = static_cast<uint8_t>(profileState);
    if (mode == KilnController::Mode::Profile) {
        inputs.segmentIndex = static_cast<uint8_t>(kiln_.profileExecutor().segmentIndex());
        inputs.segmentPhase = static_cast<uint8_t>(kiln_.profileExecutor().phase(nowMs));
    }
    inputs.faults = kiln_.faults();
    return inputs;
}

void FiringLogger::update(uint32_t nowMs) {
    if (fs_ == nullptr) {
        return;
    }
    const FiringLogAction action = session_.update(nowMs, snapshot(nowMs));
    if (action.openFile && !openNewFile(nowMs)) {
        return;
    }
    if (action.writeRow && activeIndex_ != 0) {
        writeRow(nowMs, action.event);
    }
    if (action.closeFile && activeIndex_ != 0) {
        debugLog.print("FiringLogger: closed ");
        debugLog.println(pathFor(activeIndex_));
        activeIndex_ = 0;
        prune();
    }
}

bool FiringLogger::openNewFile(uint32_t nowMs) {
    activeIndex_ = nextIndex_++;
    writeFailed_ = false;
    SdTiming::Scope timer("firing log create");
    File file = fs_->open(pathFor(activeIndex_), FILE_WRITE);
    if (!file) {
        debugLog.print("FiringLogger: cannot create ");
        debugLog.println(pathFor(activeIndex_));
        activeIndex_ = 0;
        return false;
    }
    const String started = utcNow();
    file.print("# KilnManager firing log v1\n");
    file.print("# started_utc=");
    file.print(started.length() > 0 ? started : String("unknown (clock not set)"));
    file.print("\n# clock=");
    file.print(KilnClock::sourceName()); // network, device (a browser's time) or none
    file.print("\n# timezone=");
    file.print(KilnClock::zoneName().isEmpty() ? KilnClock::posixZone() : KilnClock::zoneName());
    file.print("\n# mode=");
    file.print(modeName(kiln_.mode()));
    if (kiln_.mode() == KilnController::Mode::Profile) {
        file.print("\n# profile_id=");
        file.print(String(kiln_.profileExecutor().profile().id));
        file.print("\n# profile_name=");
        file.print(sanitize(kiln_.profileExecutor().profile().name));
    }
    file.print("\n# max_temperature_f=");
    file.print(String(kiln_.safety().config().maxTemperatureFahrenheit, 0));
    file.print("\nelapsed_s,utc,mode,profile_state,segment,phase,setpoint_f,control_f,sensor1_f,sensor2_f,output_pct,pid_p,pid_i,pid_d,faults,event\n");
    file.close();
    debugLog.print("FiringLogger: started ");
    debugLog.println(pathFor(activeIndex_));
    (void)nowMs;
    return true;
}

void FiringLogger::writeRow(uint32_t nowMs, FiringLogEvent event) {
    const KilnController::Mode mode = kiln_.mode();
    const bool profile = mode == KilnController::Mode::Profile;
    const bool regulating = mode == KilnController::Mode::Automatic ||
                            (profile && kiln_.profileState() == HeatingProfileRunState::Running);
    float control = 0.0F;
    const bool hasControl = kiln_.controlTemperature(control);

    String row;
    row.reserve(160);
    row += String(session_.elapsedMs(nowMs) / 1000U);
    row += ','; row += utcNow();
    row += ','; row += modeName(mode);
    row += ','; if (profile) row += profileStateName(kiln_.profileState());
    row += ','; if (profile) row += String(static_cast<unsigned>(kiln_.profileExecutor().segmentIndex()) + 1U);
    row += ','; if (profile) row += phaseName(kiln_.profileExecutor().phase(nowMs));
    row += ','; if (regulating) row += String(kiln_.targetFahrenheit(), 1);
    row += ','; if (hasControl) row += String(control, 1);
    row += ','; if (kiln_.sensorCount() > 0) row += csvTemperature(kiln_.sample(0));
    row += ','; if (kiln_.sensorCount() > 1) row += csvTemperature(kiln_.sample(1));
    row += ','; row += String(kiln_.outputPercent(), 1);
    row += ','; if (regulating) row += String(kiln_.pid().proportionalTerm(), 1);
    row += ','; if (regulating) row += String(kiln_.pid().integralTerm(), 1);
    row += ','; if (regulating) row += String(kiln_.pid().derivativeTerm(), 1);
    row += ','; row += String(kiln_.faults());
    row += ','; row += firingLogEventName(event);
    row += '\n';

    SdTiming::Scope timer("firing log row");
    File file = fs_->open(pathFor(activeIndex_), FILE_APPEND);
    if (!file || file.print(row) != row.length()) {
        if (!writeFailed_) {
            writeFailed_ = true; // Log once per session, not every 10 s
            debugLog.println("FiringLogger: write failed (SD card removed or full?)");
        }
    } else {
        writeFailed_ = false;
    }
    if (file) {
        file.close();
    }
}

// Stored log indices, newest first (at most capacity entries).
size_t FiringLogger::collectIndices(uint32_t* out, size_t capacity) const {
    size_t count = 0;
    File dir = fs_->open(directory_);
    if (!dir) {
        return 0;
    }
    for (File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
        uint32_t index = 0;
        if (!entry.isDirectory() && parseIndex(entry.name(), index)) {
            if (count < capacity) {
                out[count++] = index;
            } else {
                // Full: replace the smallest so the newest are kept
                size_t smallest = 0;
                for (size_t i = 1; i < count; ++i) if (out[i] < out[smallest]) smallest = i;
                if (index > out[smallest]) out[smallest] = index;
            }
        }
        entry.close();
    }
    dir.close();
    // Sort descending (small n; insertion sort)
    for (size_t i = 1; i < count; ++i) {
        const uint32_t value = out[i];
        size_t j = i;
        while (j > 0 && out[j - 1] < value) { out[j] = out[j - 1]; --j; }
        out[j] = value;
    }
    return count;
}

void FiringLogger::prune() {
    // Keep the newest maxFiles_ logs; remove the rest.
    uint32_t indices[kMaxTrackedFiles];
    File dir = fs_->open(directory_);
    if (!dir) {
        return;
    }
    size_t total = 0;
    for (File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
        uint32_t index = 0;
        if (!entry.isDirectory() && parseIndex(entry.name(), index)) ++total;
        entry.close();
    }
    dir.close();
    while (total > maxFiles_) {
        // Find and remove the oldest
        const size_t count = collectIndices(indices, kMaxTrackedFiles);
        if (count == 0) break;
        uint32_t oldest = indices[count - 1];
        if (count == kMaxTrackedFiles) {
            // More files than we track: scan for the true minimum
            File scan = fs_->open(directory_);
            for (File entry = scan.openNextFile(); entry; entry = scan.openNextFile()) {
                uint32_t index = 0;
                if (!entry.isDirectory() && parseIndex(entry.name(), index) && index < oldest) oldest = index;
                entry.close();
            }
            scan.close();
        }
        if (oldest == activeIndex_ || !fs_->remove(pathFor(oldest))) break;
        --total;
    }
}

String FiringLogger::activeFileName() const {
    if (activeIndex_ == 0) {
        return String();
    }
    char name[24];
    snprintf(name, sizeof(name), "%s%05lu%s", kPrefix, static_cast<unsigned long>(activeIndex_), kSuffix);
    return String(name);
}

String FiringLogger::listJson() const {
    String json = "[";
    if (fs_ != nullptr) {
        uint32_t indices[kMaxTrackedFiles];
        const size_t count = collectIndices(indices, kMaxTrackedFiles);
        for (size_t i = 0; i < count; ++i) {
            File file = fs_->open(pathFor(indices[i]), FILE_READ);
            if (!file) continue;
            if (json.length() > 1) json += ",";
            char name[24];
            snprintf(name, sizeof(name), "%s%05lu%s", kPrefix, static_cast<unsigned long>(indices[i]), kSuffix);
            json += "{\"name\":\"" + String(name) + "\",\"size\":" + String(static_cast<unsigned long>(file.size())) +
                    ",\"active\":" + String(indices[i] == activeIndex_ ? "true" : "false") + "}";
            file.close();
        }
    }
    json += "]";
    return json;
}

File FiringLogger::openForRead(const String& name) const {
    uint32_t index = 0;
    if (fs_ == nullptr || !parseIndex(name.c_str(), index)) {
        return File();
    }
    return fs_->open(pathFor(index), FILE_READ);
}

String FiringLogger::pathFor(uint32_t index) const {
    char name[24];
    snprintf(name, sizeof(name), "/%s%05lu%s", kPrefix, static_cast<unsigned long>(index), kSuffix);
    return directory_ + name;
}

// Accepts exactly "firing_" + digits + ".csv" (also with a leading path), nothing else.
bool FiringLogger::parseIndex(const char* name, uint32_t& index) {
    if (name == nullptr) {
        return false;
    }
    const char* base = strrchr(name, '/');
    base = base != nullptr ? base + 1 : name;
    const size_t prefixLength = strlen(kPrefix);
    if (strncmp(base, kPrefix, prefixLength) != 0) {
        return false;
    }
    const char* digits = base + prefixLength;
    uint32_t value = 0;
    size_t count = 0;
    while (digits[count] >= '0' && digits[count] <= '9') {
        value = value * 10U + static_cast<uint32_t>(digits[count] - '0');
        if (++count > 9) return false;
    }
    if (count == 0 || value == 0 || strcmp(digits + count, kSuffix) != 0) {
        return false;
    }
    index = value;
    return true;
}
