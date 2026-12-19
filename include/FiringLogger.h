#pragma once

#include <Arduino.h>
#include <FS.h>
#include "FiringLogSession.h"
#include "KilnController.h"

// Writes one CSV file per firing to the SD card (/firings/firing_NNNNN.csv), using
// FiringLogSession to decide when. Each row is appended and the file closed immediately, so a
// power cut loses at most the row being written. Old logs are pruned beyond maxFiles.
class FiringLogger final {
public:
    FiringLogger(KilnController& kiln, const FiringLogConfig& config = FiringLogConfig(), size_t maxFiles = 50);

    // Call after the SD card is mounted. Returns false if the directory cannot be used.
    bool begin(fs::FS& fs, const char* directory = "/firings");
    void update(uint32_t nowMs);

    bool enabled() const { return fs_ != nullptr; }
    bool active() const { return session_.active(); }
    // File name of the open log (empty when none).
    String activeFileName() const;
    // JSON array of {"name","size","active"} for the stored logs, newest first.
    String listJson() const;
    // Opens a stored log for reading; rejects names that are not firing_NNNNN.csv.
    File openForRead(const String& name) const;

private:
    FiringLogInputs snapshot(uint32_t nowMs) const;
    bool openNewFile(uint32_t nowMs);
    void writeRow(uint32_t nowMs, FiringLogEvent event);
    void prune();
    size_t collectIndices(uint32_t* out, size_t capacity) const;
    static constexpr size_t kMaxTrackedFiles = 64;
    String pathFor(uint32_t index) const;
    static bool parseIndex(const char* name, uint32_t& index);

    KilnController& kiln_;
    FiringLogSession session_;
    size_t maxFiles_;
    fs::FS* fs_ = nullptr;
    String directory_;
    uint32_t nextIndex_ = 1;
    uint32_t activeIndex_ = 0;
    bool writeFailed_ = false;
};
