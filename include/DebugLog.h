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

    void update(uint32_t nowMs);

    void print(const char* value);
    void print(const String& value);
    void println(const char* value);
    void println(const String& value);

    String text() const;                            // Live memory buffer for Web UI
    String readSdLog(size_t maxBytes = 8192) const; // Reads recent log history directly from SD
    String listSdLogFiles() const;                   // JSON array of the hourly files: [{name,size}]
    File openSdLogFile(const String& name) const;    // name must be log_NNNNN.txt; empty File otherwise

private:
    void append(const String& value);
    void writeToSd(const String& value);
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

    String buffer_; // In-memory ring buffer for web UI streaming
};

extern DebugLog debugLog;
