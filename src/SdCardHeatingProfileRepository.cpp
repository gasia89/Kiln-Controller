#include "SdTiming.h"
#include "SdCardHeatingProfileRepository.h"

#include <stdio.h>
#include <string.h>

namespace {
constexpr char kProfilesDir[] = "/profiles";
constexpr size_t kMaxPathLength = 64;

void profilePath(uint32_t id, const char* extension, char* buffer, size_t capacity) {
    snprintf(buffer, capacity, "%s/%u%s", kProfilesDir, static_cast<unsigned>(id), extension);
}

uint32_t extractIdFromFilename(const char* name) {
    const char* p = strrchr(name, '/');
    if (p != nullptr) {
        name = p + 1;
    }
    uint32_t id = 0;
    if (sscanf(name, "%u.json", &id) == 1) {
        return id;
    }
    return 0;
}
}

SdCardHeatingProfileRepository::SdCardHeatingProfileRepository(uint8_t csPin, uint8_t sckPin, uint8_t misoPin, uint8_t mosiPin)
    : csPin_(csPin), sckPin_(sckPin), misoPin_(misoPin), mosiPin_(mosiPin) {}

bool SdCardHeatingProfileRepository::begin() {
    SPI.begin(sckPin_, misoPin_, mosiPin_, csPin_);
    // Use 4MHz for high reliability on prototype wiring
    mounted_ = SD.begin(csPin_, SPI, 4000000);
    if (mounted_) {
        ensureProfilesDirectory();
    }
    return mounted_;
}

bool SdCardHeatingProfileRepository::checkMounted() {
    SdTiming::Scope timer(mounted_ ? "card check" : "card remount");
    if (mounted_) {
        if (SD.cardType() == CARD_NONE) {
            mounted_ = false;
        }
    } else {
        mounted_ = SD.begin(csPin_, SPI, 4000000);
        if (mounted_) {
            ensureProfilesDirectory();
        }
    }
    return mounted_;
}

uint8_t SdCardHeatingProfileRepository::cardType() const {
    return mounted_ ? static_cast<uint8_t>(SD.cardType()) : 0;
}

uint64_t SdCardHeatingProfileRepository::cardSize() const {
    return mounted_ ? SD.cardSize() : 0;
}

uint64_t SdCardHeatingProfileRepository::totalBytes() const {
    return mounted_ ? SD.totalBytes() : 0;
}

uint64_t SdCardHeatingProfileRepository::usedBytes() const {
    return mounted_ ? SD.usedBytes() : 0;
}

bool SdCardHeatingProfileRepository::ensureProfilesDirectory() {
    if (!mounted_) {
        return false;
    }
    if (!SD.exists(kProfilesDir)) {
        return SD.mkdir(kProfilesDir);
    }
    return true;
}

bool SdCardHeatingProfileRepository::performSelfTest(String& errorOut) {
    if (!mounted_) {
        errorOut = "SD card not mounted";
        return false;
    }

    const char* testPath = "/_test_hw.txt";
    const char* testContent = "KilnManager SD Card Hardware Self-Test Pass";

    if (SD.exists(testPath)) {
        SD.remove(testPath);
    }

    File writeFile = SD.open(testPath, FILE_WRITE);
    if (!writeFile) {
        errorOut = "Failed to create test file for writing";
        return false;
    }

    size_t written = writeFile.print(testContent);
    writeFile.close();

    if (written != strlen(testContent)) {
        errorOut = "Write byte count mismatch";
        SD.remove(testPath);
        return false;
    }

    File readFile = SD.open(testPath, FILE_READ);
    if (!readFile) {
        errorOut = "Failed to open test file for reading";
        SD.remove(testPath);
        return false;
    }

    String readContent = readFile.readString();
    readFile.close();
    SD.remove(testPath);

    if (readContent != testContent) {
        errorOut = "Data verification mismatch";
        return false;
    }

    return true;
}

bool SdCardHeatingProfileRepository::serializeProfileToJson(const HeatingProfile& profile, String& jsonOut) const {
    JsonDocument doc;
    doc["format"] = "kilnmanager-profile";
    doc["version"] = 1;

    JsonObject exported = doc["profile"].to<JsonObject>();
    exported["id"] = profile.id;
    exported["name"] = profile.name;
    exported["application"] = profile.application;
    exported["description"] = profile.description;

    JsonArray segments = exported["segments"].to<JsonArray>();
    for (size_t index = 0; index < profile.segmentCount; ++index) {
        const HeatingSegment& segment = profile.segments[index];
        JsonObject segObj = segments.add<JsonObject>();
        segObj["name"] = segment.name;
        if (segment.type == HeatingSegmentType::Soak) {
            segObj["type"] = "soak";
        } else if (segment.type == HeatingSegmentType::Cooling) {
            segObj["type"] = "cooling";
        } else {
            segObj["type"] = "ramp";
        }
        segObj["value"] = segment.targetFahrenheit;
        segObj["rate"] = segment.rateFahrenheitPerHour;
        segObj["unit"] = "F";
        segObj["durationMinutes"] = segment.durationMinutes;
    }

    return serializeJson(doc, jsonOut) > 0;
}

bool SdCardHeatingProfileRepository::deserializeJsonToProfile(const String& jsonIn, HeatingProfile& profile) const {
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, jsonIn);
    if (err) {
        return false;
    }

    const char* format = doc["format"] | "";
    int version = doc["version"] | 0;
    if (strcmp(format, "kilnmanager-profile") != 0 || version != 1) {
        return false;
    }

    JsonObject source = doc["profile"].as<JsonObject>();
    if (source.isNull()) {
        return false;
    }

    JsonArray sourceSegments = source["segments"].as<JsonArray>();
    if (sourceSegments.isNull() || sourceSegments.size() > HeatingProfileLimits::kMaxSegments) {
        return false;
    }

    profile.id = source["id"] | 0U;
    profile.schemaVersion = 1;

    strncpy(profile.name, source["name"] | "", sizeof(profile.name) - 1);
    strncpy(profile.application, source["application"] | "General", sizeof(profile.application) - 1);
    strncpy(profile.description, source["description"] | "", sizeof(profile.description) - 1);
    profile.name[sizeof(profile.name) - 1] = '\0';
    profile.application[sizeof(profile.application) - 1] = '\0';
    profile.description[sizeof(profile.description) - 1] = '\0';

    profile.segmentCount = sourceSegments.size();
    for (size_t index = 0; index < profile.segmentCount; ++index) {
        JsonObject sourceSegment = sourceSegments[index].as<JsonObject>();
        const char* typeStr = sourceSegment["type"] | "ramp";
        if (strcmp(typeStr, "soak") == 0) {
            profile.segments[index].type = HeatingSegmentType::Soak;
        } else if (strcmp(typeStr, "cooling") == 0) {
            profile.segments[index].type = HeatingSegmentType::Cooling;
        } else {
            profile.segments[index].type = HeatingSegmentType::Ramp;
        }

        strncpy(profile.segments[index].name, sourceSegment["name"] | "", sizeof(profile.segments[index].name) - 1);
        profile.segments[index].name[sizeof(profile.segments[index].name) - 1] = '\0';
        profile.segments[index].targetFahrenheit = sourceSegment["value"] | 32.0F;
        profile.segments[index].rateFahrenheitPerHour = sourceSegment["rate"] | 0.0F;
        profile.segments[index].durationMinutes = sourceSegment["durationMinutes"] | 0U;
    }

    return true;
}

uint32_t SdCardHeatingProfileRepository::generateNextId() {
    uint32_t maxId = 0;
    File dir = SD.open(kProfilesDir);
    if (!dir) {
        return 1;
    }

    File entry = dir.openNextFile();
    while (entry) {
        if (!entry.isDirectory()) {
            uint32_t id = extractIdFromFilename(entry.name());
            if (id > maxId) {
                maxId = id;
            }
        }
        entry.close();
        entry = dir.openNextFile();
    }
    dir.close();
    return maxId + 1;
}

HeatingProfileRepositoryError SdCardHeatingProfileRepository::list(HeatingProfile* profiles, size_t capacity, size_t& count) {
    count = 0;
    if (!mounted_) {
        return HeatingProfileRepositoryError::StorageFailure;
    }

    File dir = SD.open(kProfilesDir);
    if (!dir) {
        return HeatingProfileRepositoryError::StorageFailure;
    }

    File entry = dir.openNextFile();
    while (entry) {
        if (!entry.isDirectory()) {
            uint32_t id = extractIdFromFilename(entry.name());
            if (id > 0) {
                HeatingProfile profile;
                if (load(id, profile) == HeatingProfileRepositoryError::None) {
                    if (profiles != nullptr && count < capacity) {
                        profiles[count] = profile;
                    }
                    ++count;
                }
            }
        }
        entry.close();
        entry = dir.openNextFile();
    }
    dir.close();
    return HeatingProfileRepositoryError::None;
}

HeatingProfileRepositoryError SdCardHeatingProfileRepository::load(uint32_t id, HeatingProfile& profile) {
    if (!mounted_) {
        return HeatingProfileRepositoryError::StorageFailure;
    }

    char path[kMaxPathLength];
    profilePath(id, ".json", path, sizeof(path));

    if (!SD.exists(path)) {
        return HeatingProfileRepositoryError::NotFound;
    }

    File file = SD.open(path, FILE_READ);
    if (!file) {
        return HeatingProfileRepositoryError::StorageFailure;
    }

    String json = file.readString();
    file.close();

    if (!deserializeJsonToProfile(json, profile)) {
        return HeatingProfileRepositoryError::StorageFailure;
    }

    profile.id = id;
    return HeatingProfileRepositoryError::None;
}

HeatingProfileRepositoryError SdCardHeatingProfileRepository::save(HeatingProfile& profile, bool replaceExisting) {
    if (!mounted_) {
        return HeatingProfileRepositoryError::StorageFailure;
    }

    if (!profile.validate().valid()) {
        return HeatingProfileRepositoryError::InvalidProfile;
    }

    if (profile.id == 0) {
        if (replaceExisting) {
            return HeatingProfileRepositoryError::NotFound;
        }
        profile.id = generateNextId();
    } else {
        char existingPath[kMaxPathLength];
        profilePath(profile.id, ".json", existingPath, sizeof(existingPath));
        const bool exists = SD.exists(existingPath);
        if (!exists && replaceExisting) {
            return HeatingProfileRepositoryError::NotFound;
        }
    }

    String json;
    if (!serializeProfileToJson(profile, json)) {
        return HeatingProfileRepositoryError::StorageFailure;
    }

    ensureProfilesDirectory();

    char tmpPath[kMaxPathLength];
    char finalPath[kMaxPathLength];
    profilePath(profile.id, ".tmp", tmpPath, sizeof(tmpPath));
    profilePath(profile.id, ".json", finalPath, sizeof(finalPath));

    if (SD.exists(tmpPath)) {
        SD.remove(tmpPath);
    }

    File file = SD.open(tmpPath, FILE_WRITE);
    if (!file) {
        return HeatingProfileRepositoryError::StorageFailure;
    }

    size_t written = file.print(json);
    file.close();

    if (written != json.length()) {
        SD.remove(tmpPath);
        return HeatingProfileRepositoryError::StorageFailure;
    }

    if (SD.exists(finalPath)) {
        SD.remove(finalPath);
    }

    if (!SD.rename(tmpPath, finalPath)) {
        return HeatingProfileRepositoryError::StorageFailure;
    }

    return HeatingProfileRepositoryError::None;
}

HeatingProfileRepositoryError SdCardHeatingProfileRepository::remove(uint32_t id) {
    if (!mounted_) {
        return HeatingProfileRepositoryError::StorageFailure;
    }

    char path[kMaxPathLength];
    profilePath(id, ".json", path, sizeof(path));

    if (!SD.exists(path)) {
        return HeatingProfileRepositoryError::NotFound;
    }

    if (!SD.remove(path)) {
        return HeatingProfileRepositoryError::StorageFailure;
    }

    return HeatingProfileRepositoryError::None;
}

bool SdCardHeatingProfileRepository::seedDefaultProfileIfEmpty() {
    if (!mounted_) {
        return false;
    }

    size_t existingCount = 0;
    list(nullptr, 0, existingCount);
    if (existingCount > 0) {
        return false; // Storage already has profiles
    }

    HeatingProfile defaultProfile;
    defaultProfile.id = 1;
    strncpy(defaultProfile.name, "Bisque Cone 04", sizeof(defaultProfile.name) - 1);
    strncpy(defaultProfile.application, "Pottery", sizeof(defaultProfile.application) - 1);
    strncpy(defaultProfile.description, "Standard Cone 04 Bisque Firing Profile with water-smoke preheat and quartz inversion stage", sizeof(defaultProfile.description) - 1);

    defaultProfile.segmentCount = 3;

    // Segment 1: Slow preheat ramp to 220°F with 3-hour water smoke hold
    strncpy(defaultProfile.segments[0].name, "Water Smoke Preheat", sizeof(defaultProfile.segments[0].name) - 1);
    defaultProfile.segments[0].type = HeatingSegmentType::Ramp;
    defaultProfile.segments[0].targetFahrenheit = 220.0F;
    defaultProfile.segments[0].rateFahrenheitPerHour = 180.0F;
    defaultProfile.segments[0].durationMinutes = 180; // 3-hour soak

    // Segment 2: Medium ramp through quartz inversion to 1000°F
    strncpy(defaultProfile.segments[1].name, "Quartz Inversion Ramp", sizeof(defaultProfile.segments[1].name) - 1);
    defaultProfile.segments[1].type = HeatingSegmentType::Ramp;
    defaultProfile.segments[1].targetFahrenheit = 1000.0F;
    defaultProfile.segments[1].rateFahrenheitPerHour = 300.0F;
    defaultProfile.segments[1].durationMinutes = 0;

    // Segment 3: Final ramp to Cone 04 target 1945°F with 10-min top hold
    strncpy(defaultProfile.segments[2].name, "Final Bisque Ramp", sizeof(defaultProfile.segments[2].name) - 1);
    defaultProfile.segments[2].type = HeatingSegmentType::Ramp;
    defaultProfile.segments[2].targetFahrenheit = 1945.0F;
    defaultProfile.segments[2].rateFahrenheitPerHour = 150.0F;
    defaultProfile.segments[2].durationMinutes = 10; // 10-min soak at top temp

    return save(defaultProfile, true) == HeatingProfileRepositoryError::None;
}
