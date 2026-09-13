#pragma once

#include <SD.h>
#include <SPI.h>
#include <ArduinoJson.h>
#include "IHeatingProfileRepository.h"

class SdCardHeatingProfileRepository final : public IHeatingProfileRepository {
public:
    SdCardHeatingProfileRepository(uint8_t csPin = 13, uint8_t sckPin = 18, uint8_t misoPin = 19, uint8_t mosiPin = 23);

    bool begin();
    bool isMounted() const { return mounted_; }
    bool checkMounted();

    HeatingProfileRepositoryError list(HeatingProfile* profiles, size_t capacity, size_t& count) override;
    HeatingProfileRepositoryError load(uint32_t id, HeatingProfile& profile) override;
    HeatingProfileRepositoryError save(HeatingProfile& profile, bool replaceExisting) override;
    HeatingProfileRepositoryError remove(uint32_t id) override;

    uint8_t cardType() const;
    uint64_t cardSize() const;
    uint64_t totalBytes() const;
    uint64_t usedBytes() const;

    bool performSelfTest(String& errorOut);
    bool seedDefaultProfileIfEmpty();

private:
    uint8_t csPin_;
    uint8_t sckPin_;
    uint8_t misoPin_;
    uint8_t mosiPin_;
    bool mounted_ = false;

    bool ensureProfilesDirectory();
    bool serializeProfileToJson(const HeatingProfile& profile, String& jsonOut) const;
    bool deserializeJsonToProfile(const String& jsonIn, HeatingProfile& profileOut) const;
    uint32_t generateNextId();
};
