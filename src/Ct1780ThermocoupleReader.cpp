#include "Ct1780ThermocoupleReader.h"

#include <OneWire.h>
#include <stdio.h>
#include <string.h>
#include "DebugLog.h"

namespace {
constexpr uint8_t kConvertTemperature = 0x44;
constexpr uint8_t kReadScratchpad = 0xBE;
constexpr uint32_t kConversionTimeMs = 750;
constexpr float kMinimumTemperatureFahrenheit = -454.0F;
constexpr float kMaximumTemperatureFahrenheit = 2501.6F;

uint8_t crc8(const uint8_t* data, size_t length) {
    uint8_t crc = 0;
    while (length-- > 0) {
        uint8_t value = *data++;
        for (uint8_t bit = 0; bit < 8; ++bit) {
            const uint8_t mix = (crc ^ value) & 0x01;
            crc >>= 1;
            if (mix != 0) {
                crc ^= 0x8C;
            }
            value >>= 1;
        }
    }
    return crc;
}

bool allBytesEqual(const uint8_t* data, size_t length) {
    for (size_t index = 1; index < length; ++index) {
        if (data[index] != data[0]) {
            return false;
        }
    }
    return true;
}

void formatHexRom(const uint8_t* address, char* buffer, size_t capacity) {
    snprintf(buffer, capacity, "%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X",
             address[0], address[1], address[2], address[3],
             address[4], address[5], address[6], address[7]);
}
}

Ct1780ThermocoupleReader::Ct1780ThermocoupleReader(uint8_t dataPin, size_t sensorCount, const float* offsetsFahrenheit)
    : dataPin_(dataPin), requestedSensorCount_(sensorCount), offsetsFahrenheit_(offsetsFahrenheit) {}

bool Ct1780ThermocoupleReader::begin() {
    pinMode(dataPin_, INPUT_PULLUP);
    deviceCount_ = 0;
    state_ = State::Uninitialized;
    initFault_ = ThermocoupleFaultReason::NotInitialized;
    for (size_t index = 0; index < kMaxDevices; ++index) {
        configAddresses_[index] = -1;
        cachedSamples_[index] = {};
        cachedSamples_[index].fault = ThermocoupleFaultReason::NotInitialized;
    }

    debugLog.print("CT1780: Searching 1-Wire bus on GPIO ");
    debugLog.println(String(dataPin_));

    if (requestedSensorCount_ == 0 || requestedSensorCount_ > kMaxDevices) {
        debugLog.println("CT1780 ERROR: Requested sensor count invalid.");
        initFault_ = ThermocoupleFaultReason::NotInitialized;
        return false;
    }

    OneWire bus(dataPin_);
    uint8_t address[8] = {};
    size_t rawBusCount = 0;
    bus.reset_search();
    while (bus.search(address)) {
        ++rawBusCount;
        char hexBuffer[32];
        formatHexRom(address, hexBuffer, sizeof(hexBuffer));

        if (address[0] != kCt1780FamilyCode) {
            debugLog.print("CT1780: Found non-CT1780 1-Wire device (ROM ");
            debugLog.print(hexBuffer);
            debugLog.println(" - family code mismatch)");
            continue;
        }

        if (crc8(address, 7) != address[7]) {
            debugLog.print("CT1780: Found CT1780 device but ROM CRC error: ");
            debugLog.println(hexBuffer);
            continue;
        }

        debugLog.print("CT1780: Discovered module ROM: ");
        debugLog.println(hexBuffer);

        if (deviceCount_ < kMaxDevices) {
            memcpy(addresses_[deviceCount_], address, sizeof(address));
            ++deviceCount_;
        }
    }

    if (rawBusCount == 0) {
        const int busLevel = digitalRead(dataPin_);
        debugLog.print("CT1780: No 1-Wire devices found on GPIO ");
        debugLog.print(String(dataPin_));
        if (busLevel == LOW) {
            debugLog.println(" (Bus is stuck LOW! Check for short to GND or missing CT1780 3.3V/5V power)");
        } else {
            debugLog.println(" (Bus line is HIGH, no device response. Check data wire connection and 4.7k pull-up resistor)");
        }
        initFault_ = ThermocoupleFaultReason::NoDevicesFound;
        for (size_t i = 0; i < requestedSensorCount_ && i < kMaxDevices; ++i) {
            cachedSamples_[i].valid = false;
            cachedSamples_[i].fault = ThermocoupleFaultReason::NoDevicesFound;
        }
        return false;
    }

    for (size_t index = 0; index < deviceCount_; ++index) {
        ThermocoupleFaultReason readFault = ThermocoupleFaultReason::None;
        const int configAddress = readConfigAddress(addresses_[index]);
        if (configAddress < 0) {
            debugLog.println("CT1780 ERROR: Failed to read scratchpad/DIP address from discovered module.");
            initFault_ = ThermocoupleFaultReason::ScratchpadError;
            for (size_t i = 0; i < requestedSensorCount_ && i < kMaxDevices; ++i) {
                cachedSamples_[i].valid = false;
                cachedSamples_[i].fault = ThermocoupleFaultReason::ScratchpadError;
            }
            deviceCount_ = 0;
            return false;
        }
        for (size_t previous = 0; previous < index; ++previous) {
            if (configAddresses_[previous] == configAddress) {
                debugLog.print("CT1780 ERROR: Duplicate DIP configuration address detected: ");
                debugLog.println(String(configAddress));
                initFault_ = ThermocoupleFaultReason::DuplicateAddress;
                for (size_t i = 0; i < requestedSensorCount_ && i < kMaxDevices; ++i) {
                    cachedSamples_[i].valid = false;
                    cachedSamples_[i].fault = ThermocoupleFaultReason::DuplicateAddress;
                }
                deviceCount_ = 0;
                return false;
            }
        }
        configAddresses_[index] = configAddress;
        debugLog.print("CT1780: Module assigned DIP address 0x");
        debugLog.println(String(configAddress, HEX));
    }

    if (deviceCount_ != requestedSensorCount_) {
        debugLog.print("CT1780 ERROR: Found ");
        debugLog.print(String(deviceCount_));
        debugLog.print(" sensors, but requested ");
        debugLog.println(String(requestedSensorCount_));
        initFault_ = ThermocoupleFaultReason::NoDevicesFound;
        for (size_t i = 0; i < requestedSensorCount_ && i < kMaxDevices; ++i) {
            cachedSamples_[i].valid = false;
            cachedSamples_[i].fault = ThermocoupleFaultReason::NoDevicesFound;
        }
        return false;
    }

    debugLog.print("CT1780: Successfully initialized ");
    debugLog.print(String(deviceCount_));
    debugLog.print(" of ");
    debugLog.print(String(requestedSensorCount_));
    debugLog.println(" requested sensor(s).");

    initFault_ = ThermocoupleFaultReason::None;
    state_ = State::Idle;
    requestConversion(millis());

    return true;
}

void Ct1780ThermocoupleReader::requestConversion(uint32_t nowMs) {
    if (deviceCount_ == 0 || state_ == State::Uninitialized) {
        return;
    }

    OneWire bus(dataPin_);
    if (bus.reset() == 0) {
        debugLog.println("CT1780: bus.reset() returned 0 during conversion request (device disconnected)");
        for (size_t i = 0; i < deviceCount_; ++i) {
            cachedSamples_[i].valid = false;
            cachedSamples_[i].fault = ThermocoupleFaultReason::Disconnected;
        }
        state_ = State::Uninitialized;
        deviceCount_ = 0;
        initFault_ = ThermocoupleFaultReason::Disconnected;
        return;
    }

    bus.skip();
    bus.write(kConvertTemperature);
    conversionStartMs_ = nowMs;
    state_ = State::Converting;
}

void Ct1780ThermocoupleReader::update(uint32_t nowMs) {
    if (state_ == State::Converting) {
        if (nowMs - conversionStartMs_ >= kConversionTimeMs) {
            processConversions();
        }
    }
}

void Ct1780ThermocoupleReader::processConversions() {
    for (size_t index = 0; index < deviceCount_; ++index) {
        uint8_t scratchpad[9] = {};
        ThermocoupleFaultReason faultReason = ThermocoupleFaultReason::None;

        if (!readScratchpad(addresses_[index], scratchpad, faultReason)) {
            cachedSamples_[index].valid = false;
            cachedSamples_[index].fault = faultReason;
            continue;
        }

        int16_t rawTemperature = static_cast<int16_t>((scratchpad[1] << 8) | scratchpad[0]);
        rawTemperature >>= 2;
        if ((rawTemperature & 0x2000) != 0) {
            rawTemperature |= static_cast<int16_t>(0xC000);
        }
        const float rawFahrenheit = (static_cast<float>(rawTemperature) * 0.25F * 9.0F / 5.0F) + 32.0F;
        const float offset = offsetsFahrenheit_ == nullptr ? 0.0F : offsetsFahrenheit_[configAddresses_[index]];
        const float fahrenheit = rawFahrenheit + offset;

        if (fahrenheit < kMinimumTemperatureFahrenheit || fahrenheit > kMaximumTemperatureFahrenheit) {
            cachedSamples_[index].valid = false;
            cachedSamples_[index].fault = ThermocoupleFaultReason::RangeError;
            debugLog.print("CT1780 read out of bounds: ");
            debugLog.println(String(fahrenheit, 1));
            continue;
        }

        cachedSamples_[index].fahrenheit = fahrenheit;
        cachedSamples_[index].valid = true;
        cachedSamples_[index].fault = ThermocoupleFaultReason::None;
    }

    state_ = State::Idle;
    requestConversion(millis());
}

size_t Ct1780ThermocoupleReader::count() const {
    return deviceCount_;
}

bool Ct1780ThermocoupleReader::read(size_t index, TemperatureSample& sample) {
    if (index >= deviceCount_) {
        sample = {};
        sample.valid = false;
        sample.fault = initFault_ != ThermocoupleFaultReason::None ? initFault_ : ThermocoupleFaultReason::Disconnected;
        return false;
    }
    sample = cachedSamples_[index];
    return sample.valid;
}

bool Ct1780ThermocoupleReader::readScratchpad(const uint8_t* address, uint8_t* scratchpad, ThermocoupleFaultReason& faultOut) {
    OneWire bus(dataPin_);
    if (bus.reset() == 0) {
        faultOut = ThermocoupleFaultReason::Disconnected;
        return false;
    }
    bus.select(address);
    bus.write(kReadScratchpad);
    for (size_t index = 0; index < 9; ++index) {
        scratchpad[index] = bus.read();
    }

    if (allBytesEqual(scratchpad, 9)) {
        faultOut = ThermocoupleFaultReason::ScratchpadError;
        return false;
    }

    const uint8_t calculatedCrc = crc8(scratchpad, 8);
    if (calculatedCrc != scratchpad[8]) {
        faultOut = ThermocoupleFaultReason::CrcError;
        return false;
    }

    faultOut = ThermocoupleFaultReason::None;
    return true;
}

int Ct1780ThermocoupleReader::readConfigAddress(const uint8_t* address) {
    uint8_t scratchpad[9] = {};
    ThermocoupleFaultReason dummyFault = ThermocoupleFaultReason::None;
    if (!readScratchpad(address, scratchpad, dummyFault)) {
        return -1;
    }
    return scratchpad[4] & 0x0F;
}
