#pragma once

#include <stdint.h>

enum class ThermocoupleFaultReason : uint8_t {
    None = 0,
    NotInitialized,
    NoDevicesFound,
    DuplicateAddress,
    Disconnected,
    CrcError,
    ScratchpadError,
    RangeError
};

inline const char* thermocoupleFaultReasonName(ThermocoupleFaultReason reason) {
    switch (reason) {
    case ThermocoupleFaultReason::None: return "none";
    case ThermocoupleFaultReason::NotInitialized: return "not initialized";
    case ThermocoupleFaultReason::NoDevicesFound: return "no devices found";
    case ThermocoupleFaultReason::DuplicateAddress: return "duplicate DIP address";
    case ThermocoupleFaultReason::Disconnected: return "disconnected";
    case ThermocoupleFaultReason::CrcError: return "CRC error";
    case ThermocoupleFaultReason::ScratchpadError: return "scratchpad error";
    case ThermocoupleFaultReason::RangeError: return "out of range";
    }
    return "unknown error";
}

struct TemperatureSample {
    bool valid = false;
    float fahrenheit = 32.0F;
    ThermocoupleFaultReason fault = ThermocoupleFaultReason::NotInitialized;

    float celsius() const {
        return (fahrenheit - 32.0F) * 5.0F / 9.0F;
    }
};
