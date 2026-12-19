#include "FiringLogSession.h"

const char* firingLogEventName(FiringLogEvent event) {
    switch (event) {
    case FiringLogEvent::None: return "";
    case FiringLogEvent::Start: return "start";
    case FiringLogEvent::ModeChange: return "mode";
    case FiringLogEvent::ProfileStateChange: return "profile-state";
    case FiringLogEvent::SegmentChange: return "segment";
    case FiringLogEvent::PhaseChange: return "phase";
    case FiringLogEvent::Fault: return "fault";
    case FiringLogEvent::FaultsCleared: return "faults-cleared";
    case FiringLogEvent::End: return "end";
    }
    return "";
}

FiringLogSession::FiringLogSession(const FiringLogConfig& config) : config_(config) {}

FiringLogAction FiringLogSession::update(uint32_t nowMs, const FiringLogInputs& inputs) {
    FiringLogAction action;
    const bool heating = inputs.regulating || inputs.outputPercent > 0.0F;

    if (!active_) {
        if (heating) {
            active_ = true;
            started_ = true;
            startMs_ = nowMs;
            lastRowMs_ = nowMs;
            idle_ = false;
            action.openFile = true;
            action.writeRow = true;
            action.event = FiringLogEvent::Start;
        }
        remember(inputs);
        return action;
    }

    // Track how long the kiln has been idle (for closing the session). A paused profile is not idle:
    // pausing a firing near room temperature must not end its log and start a new one on resume.
    if (heating || inputs.profilePaused) {
        idle_ = false;
    } else if (!idle_) {
        idle_ = true;
        idleSinceMs_ = nowMs;
    }

    const FiringLogEvent event = detectEvent(inputs);
    remember(inputs);

    const bool cooledDown = inputs.controlTemperatureValid && inputs.controlTemperatureFahrenheit < config_.coolDownEndFahrenheit;
    if (idle_ && (cooledDown || nowMs - idleSinceMs_ >= config_.maxIdleTailMs)) {
        active_ = false;
        action.writeRow = true;
        action.event = FiringLogEvent::End;
        action.closeFile = true;
        return action;
    }

    if (event != FiringLogEvent::None) {
        action.writeRow = true;
        action.event = event;
        lastRowMs_ = nowMs;
    } else if (nowMs - lastRowMs_ >= config_.sampleIntervalMs) {
        action.writeRow = true;
        lastRowMs_ = nowMs;
    }
    return action;
}

FiringLogEvent FiringLogSession::detectEvent(const FiringLogInputs& inputs) const {
    if ((inputs.faults & ~last_.faults) != 0) return FiringLogEvent::Fault;
    if (inputs.faults == 0 && last_.faults != 0) return FiringLogEvent::FaultsCleared;
    if (inputs.mode != last_.mode) return FiringLogEvent::ModeChange;
    if (inputs.profileState != last_.profileState) return FiringLogEvent::ProfileStateChange;
    if (inputs.segmentIndex != last_.segmentIndex) return FiringLogEvent::SegmentChange;
    if (inputs.segmentPhase != last_.segmentPhase) return FiringLogEvent::PhaseChange;
    return FiringLogEvent::None;
}

void FiringLogSession::remember(const FiringLogInputs& inputs) {
    last_ = inputs;
}
