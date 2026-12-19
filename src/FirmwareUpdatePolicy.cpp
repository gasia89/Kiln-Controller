#include "FirmwareUpdatePolicy.h"


FirmwareUpdateBlock firmwareUpdateBlock(const FirmwareUpdateInputs& inputs, float maxTemperatureFahrenheit) {
    if (inputs.automaticHold) return FirmwareUpdateBlock::AutomaticHold;
    if (inputs.profileInProgress) return FirmwareUpdateBlock::ProfileInProgress;
    if (inputs.manualPowerOn) return FirmwareUpdateBlock::ManualPower;
    if (inputs.outputPercent > 0.0F) return FirmwareUpdateBlock::OutputOn;
    if (inputs.temperatureValid && inputs.temperatureFahrenheit >= maxTemperatureFahrenheit) return FirmwareUpdateBlock::KilnHot;
    return FirmwareUpdateBlock::None;
}

const char* firmwareUpdateBlockMessage(FirmwareUpdateBlock block) {
    switch (block) {
    case FirmwareUpdateBlock::None: return "";
    case FirmwareUpdateBlock::AutomaticHold: return "The kiln is holding a temperature. Stop it before updating.";
    case FirmwareUpdateBlock::ProfileInProgress: return "A firing is in progress (or paused). Stop it before updating.";
    case FirmwareUpdateBlock::ManualPower: return "Manual power is on. Turn it off before updating.";
    case FirmwareUpdateBlock::OutputOn: return "The heaters are on. Stop the kiln before updating.";
    case FirmwareUpdateBlock::KilnHot: return "The kiln is still hot. Wait until it is below 150 F.";
    }
    return "Updating is not allowed right now.";
}
