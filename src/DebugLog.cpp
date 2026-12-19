#include "DebugLog.h"
#include "SdTiming.h"
#include <stdio.h>
#include <time.h>

namespace {
constexpr size_t kMaximumLogBytes = 4096;
constexpr uint32_t kOneHourMs = 3600000U;
constexpr size_t kSdFlushBytes = 1024;
constexpr uint32_t kSdFlushIntervalMs = 1000;

void extractFilenameOnly(const char* fullPath, char* buffer, size_t capacity) {
    const char* lastSlash = strrchr(fullPath, '/');
    const char* name = (lastSlash != nullptr) ? lastSlash + 1 : fullPath;
    strncpy(buffer, name, capacity - 1);
    buffer[capacity - 1] = '\0';
}
}

DebugLog debugLog;

void DebugLog::begin(Stream& serial) {
    serial_ = &serial;
    sdPending_.reserve(kSdFlushBytes + 256);
}

bool DebugLog::enableSdLogging(fs::FS& fs, const char* logDir, uint32_t retentionHours) {
    fs_ = &fs;
    logDir_ = (logDir != nullptr && logDir[0] != '\0') ? logDir : "/logs";
    retentionHours_ = (retentionHours == 0) ? 48 : retentionHours;

    if (!fs_->exists(logDir_)) {
        if (!fs_->mkdir(logDir_)) {
            return false;
        }
    }

    uint32_t maxIndex = 0;
    File dir = fs_->open(logDir_);
    if (dir) {
        File entry = dir.openNextFile();
        while (entry) {
            if (!entry.isDirectory()) {
                uint32_t idx = extractIndexFromFilename(entry.name());
                if (idx > maxIndex) {
                    maxIndex = idx;
                }
            }
            entry.close();
            entry = dir.openNextFile();
        }
        dir.close();
    }

    const time_t nowSec = time(nullptr);
    if (nowSec > 1700000000) {
        currentHourIndex_ = static_cast<uint32_t>(nowSec / 3600);
    } else if (maxIndex > 0) {
        currentHourIndex_ = maxIndex;
    } else {
        currentHourIndex_ = 1;
    }

    lastHourCheckMs_ = millis();
    sdEnabled_ = true;

    pruneOldLogs();

    String header = "--- SD Logging Enabled (Retention: " + String(retentionHours_) + "h, Log File: " + currentLogFilePath(currentHourIndex_) + ") ---\n";
    writeToSd(header);

    return true;
}

void DebugLog::disableSdLogging() {
    sdEnabled_ = false;
    fs_ = nullptr;
}

void DebugLog::setRetentionHours(uint32_t hours) {
    retentionHours_ = (hours == 0) ? 1 : hours;
    if (sdEnabled_) {
        pruneOldLogs();
    }
}

void DebugLog::update(uint32_t nowMs) {
    if (!sdEnabled_ || fs_ == nullptr) {
        return;
    }

    if (nowMs - lastSdFlushMs_ >= kSdFlushIntervalMs) {
        lastSdFlushMs_ = nowMs;
        flushSd();
    }

    if (nowMs - lastHourCheckMs_ >= 60000U) {
        lastHourCheckMs_ = nowMs;
        uint32_t newHourIndex = currentHourIndex_;

        const time_t nowSec = time(nullptr);
        if (nowSec > 1700000000) {
            newHourIndex = static_cast<uint32_t>(nowSec / 3600);
        } else {
            static uint32_t hourAccumulatorMs = 0;
            hourAccumulatorMs += 60000U;
            if (hourAccumulatorMs >= kOneHourMs) {
                newHourIndex += hourAccumulatorMs / kOneHourMs;
                hourAccumulatorMs %= kOneHourMs;
            }
        }

        if (newHourIndex != currentHourIndex_) {
            flushSd(); // the buffered lines belong to the hour that just ended
            currentHourIndex_ = newHourIndex;
            pruneOldLogs();
            writeToSd("--- Log Rotation: advanced to hour index " + String(currentHourIndex_) + " ---\n");
        }
    }
}

uint32_t DebugLog::extractIndexFromFilename(const char* filename) const {
    char nameOnly[64] = {};
    extractFilenameOnly(filename, nameOnly, sizeof(nameOnly));

    uint32_t idx = 0;
    if (sscanf(nameOnly, "log_%u.txt", &idx) == 1) {
        return idx;
    }
    return 0;
}

String DebugLog::currentLogFilePath(uint32_t hourIndex) const {
    char buf[64];
    snprintf(buf, sizeof(buf), "%s/log_%05u.txt", logDir_.c_str(), static_cast<unsigned>(hourIndex));
    return String(buf);
}

void DebugLog::pruneOldLogs() {
    if (!sdEnabled_ || fs_ == nullptr || retentionHours_ == 0) {
        return;
    }

    File dir = fs_->open(logDir_);
    if (!dir) {
        return;
    }

    File entry = dir.openNextFile();
    while (entry) {
        if (!entry.isDirectory()) {
            uint32_t idx = extractIndexFromFilename(entry.name());
            if (idx > 0 && currentHourIndex_ >= idx) {
                uint32_t age = currentHourIndex_ - idx;
                if (age >= retentionHours_) {
                    String fullPath = logDir_ + "/" + String(entry.name());
                    entry.close();
                    fs_->remove(fullPath);
                    entry = dir.openNextFile();
                    continue;
                }
            }
        }
        entry.close();
        entry = dir.openNextFile();
    }
    dir.close();
}

String DebugLog::formatTimestamp() const {
    const time_t nowSec = time(nullptr);
    if (nowSec > 1700000000) {
        struct tm timeinfo;
        localtime_r(&nowSec, &timeinfo);
        char buf[32];
        snprintf(buf, sizeof(buf), "[%04d-%02d-%02d %02d:%02d:%02d]",
                 timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday,
                 timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
        return String(buf);
    } else {
        uint32_t totalSec = millis() / 1000U;
        uint32_t hours = totalSec / 3600U;
        uint32_t mins = (totalSec % 3600U) / 60U;
        uint32_t secs = totalSec % 60U;
        char buf[24];
        snprintf(buf, sizeof(buf), "[%02u:%02u:%02u]", static_cast<unsigned>(hours), static_cast<unsigned>(mins), static_cast<unsigned>(secs));
        return String(buf);
    }
}

void DebugLog::writeToSd(const String& value) {
    if (!sdEnabled_ || fs_ == nullptr) {
        return;
    }

    if (value.length() == 0) {
        return;
    }
    if (atStartOfLine_) {
        sdPending_ += formatTimestamp();
        sdPending_ += ' ';
    }
    sdPending_ += value;
    atStartOfLine_ = value.endsWith("\n") || value.endsWith("\r");
    if (sdPending_.length() >= kSdFlushBytes) {
        flushSd();
    }
}

void DebugLog::flushSd() {
    if (sdPending_.length() == 0 || !sdEnabled_ || fs_ == nullptr) {
        return;
    }
    SdTiming::Scope timer("debug log write");
    File file = fs_->open(currentLogFilePath(currentHourIndex_), FILE_APPEND);
    if (file) {
        file.print(sdPending_);
        file.close();
    }
    sdPending_ = ""; // dropped if the card is gone, so the buffer cannot grow without limit
}

void DebugLog::flush() {
    flushSd();
}

void DebugLog::print(const char* value) {
    const String text = value == nullptr ? "" : String(value);
    if (serial_ != nullptr) serial_->print(text);
    append(text);
    writeToSd(text);
}

void DebugLog::print(const String& value) {
    if (serial_ != nullptr) serial_->print(value);
    append(value);
    writeToSd(value);
}

void DebugLog::println(const char* value) {
    print(value);
    if (serial_ != nullptr) serial_->println();
    append("\n");
    writeToSd("\n"); // the SD copy was missing line breaks (and so most timestamps)
}

void DebugLog::println(const String& value) {
    print(value);
    if (serial_ != nullptr) serial_->println();
    append("\n");
    writeToSd("\n");
}

void DebugLog::append(const String& value) {
    if (!liveBuffer_) {
        return;
    }
    buffer_ += value;
    while (buffer_.length() > kMaximumLogBytes) {
        const int newline = buffer_.indexOf('\n');
        if (newline < 0) {
            buffer_.remove(0, buffer_.length() - kMaximumLogBytes);
        } else {
            buffer_.remove(0, newline + 1);
        }
    }
}

String DebugLog::text() const {
    return buffer_;
}

void DebugLog::setLiveBuffer(bool enabled) {
    liveBuffer_ = enabled;
    if (enabled) {
        buffer_.reserve(kMaximumLogBytes);
    } else {
        buffer_ = String(); // frees it
    }
}

String DebugLog::listSdLogFiles() const {
    String json = "[";
    if (sdEnabled_ && fs_ != nullptr) {
        File dir = fs_->open(logDir_);
        File entry = dir ? dir.openNextFile() : File();
        bool first = true;
        while (entry) {
            if (!entry.isDirectory() && extractIndexFromFilename(entry.name()) > 0) {
                if (!first) json += ",";
                first = false;
                json += "{\"name\":\"";
                json += entry.name();
                json += "\",\"size\":" + String(static_cast<unsigned long>(entry.size())) + "}";
            }
            entry.close();
            entry = dir.openNextFile();
        }
        if (dir) dir.close();
    }
    return json + "]";
}

File DebugLog::openSdLogFile(const String& name) const {
    // Only plain hourly log names: no paths, so nothing outside the log directory can be read.
    if (!sdEnabled_ || fs_ == nullptr || name.length() < 13 || name.length() > 18 || !name.startsWith("log_") || !name.endsWith(".txt")) {
        return File();
    }
    for (int i = 4; i < static_cast<int>(name.length()) - 4; ++i) {
        if (!isDigit(name[i])) {
            return File();
        }
    }
    return fs_->open(logDir_ + "/" + name, FILE_READ);
}

String DebugLog::readSdLog(size_t maxBytes) const {
    if (!sdEnabled_ || fs_ == nullptr) {
        return buffer_;
    }

    String path = currentLogFilePath(currentHourIndex_);
    if (!fs_->exists(path)) {
        return buffer_;
    }

    File file = fs_->open(path, FILE_READ);
    if (!file) {
        return buffer_;
    }

    size_t fileSize = file.size();
    if (fileSize > maxBytes) {
        file.seek(fileSize - maxBytes);
    }

    String content = file.readString();
    file.close();
    return content;
}
