#pragma once

#include <Arduino.h>
#include <FS.h>

class DebugLog final {
public:
    void begin(Stream& serial);

    // SD Card Logging & Retention
    bool enableSdLogging(fs::FS& fs, const char* logDir = "/logs", uint32_t retentionHours = 48);
    void disableSdLogging();
    bool isSdLoggingEnabled() const { return sdEnabled_; }

    // Configurable retention period in hours
    void setRetentionHours(uint32_t hours);
    uint32_t retentionHours() const { return retentionHours_; }

    void update(uint32_t nowMs); // also writes buffered SD output once a second

    // SD output is buffered and written once a second (or at kSdFlushBytes), instead of opening the file
    // for every print (~16 ms each on the control loop). Call before a deliberate restart; output still
    // in the buffer at a crash or power loss (at most about a second) is lost from the SD copy only.
    void flush();

    void print(const char* value);
    void print(const String& value);
    void println(const char* value);
    void println(const String& value);

    String text() const;                            // Live memory buffer for Web UI
    String readSdLog(size_t maxBytes = 8192) const; // Reads recent log history directly from SD
    String listSdLogFiles() const;                   // JSON array of the hourly files: [{name,size}]
    File openSdLogFile(const String& name) const;    // name must be log_NNNNNN.txt; empty File otherwise

    // The live in-memory log for the Web UI's debug panel (up to 4 KB). Kept only while debug mode is
    // on; turning it off frees the memory.
    void setLiveBuffer(bool enabled);

private:
    void append(const String& value);
    void writeToSd(const String& value);
    void flushSd();
    void pruneOldLogs();
    String currentLogFilePath(uint32_t hourIndex) const;
    String formatTimestamp() const;
    uint32_t extractIndexFromFilename(const char* filename) const;

    Stream* serial_ = nullptr;
    fs::FS* fs_ = nullptr;
    String logDir_ = "/logs";
    uint32_t retentionHours_ = 48; // Default 48 hours retention
    bool sdEnabled_ = false;

    uint32_t currentHourIndex_ = 0;
    uint32_t lastHourCheckMs_ = 0;
    bool atStartOfLine_ = true;
    String sdPending_;
    uint32_t lastSdFlushMs_ = 0;

    String buffer_; // In-memory ring buffer for web UI streaming (debug mode only)
    bool liveBuffer_ = false;
};

extern DebugLog debugLog;
