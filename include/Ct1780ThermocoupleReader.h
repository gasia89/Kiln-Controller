#pragma once

#include <Arduino.h>
#include "IThermocoupleReader.h"

class Ct1780ThermocoupleReader final : public IThermocoupleReader {
public:
    Ct1780ThermocoupleReader(uint8_t dataPin, size_t sensorCount, const float* offsetsFahrenheit = nullptr);

    bool begin() override;
    void update(uint32_t nowMs) override;
    size_t count() const override;
    bool read(size_t index, TemperatureSample& sample) override;

    ThermocoupleFaultReason initFault() const { return initFault_; }

private:
    enum class State : uint8_t {
        Uninitialized,
        Idle,
        Converting
    };

    static constexpr size_t kMaxDevices = 16;
    static constexpr uint8_t kCt1780FamilyCode = 0x3B;

    bool readScratchpad(const uint8_t* address, uint8_t* scratchpad, ThermocoupleFaultReason& faultOut);
    int readConfigAddress(const uint8_t* address);
    void requestConversion(uint32_t nowMs);
    void processConversions();

    uint8_t dataPin_;
    size_t requestedSensorCount_;
    const float* offsetsFahrenheit_;
    size_t deviceCount_ = 0;
    uint8_t addresses_[kMaxDevices][8] = {};
    int configAddresses_[kMaxDevices] = {};
    TemperatureSample cachedSamples_[kMaxDevices] = {};

    State state_ = State::Uninitialized;
    uint32_t conversionStartMs_ = 0;
    ThermocoupleFaultReason initFault_ = ThermocoupleFaultReason::NotInitialized;
};
