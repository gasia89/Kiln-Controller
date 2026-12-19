#pragma once

#include <Arduino.h>

// The controller's admin password, which protects firmware updates. Stored in NVS as a salted,
// iterated SHA-256 hash, never in plain text. Set on first use from the firmware page; cleared only
// by the "reset-admin-password" command over USB serial (physical access).
class AdminPassword final {
public:
    static constexpr size_t kMinLength = 8;
    static constexpr size_t kMaxLength = 64;

    void begin();
    bool isSet() const { return isSet_; }
    // Validates length; returns false (with a reason) without changing anything when invalid.
    bool set(const String& password, String& error);
    bool verify(const String& password) const;
    void clear();

private:
    static constexpr size_t kSaltLength = 16;
    static constexpr size_t kHashLength = 32;
    static constexpr uint32_t kIterations = 1000;

    void hash(const String& password, const uint8_t* salt, uint8_t* out) const;

    bool isSet_ = false;
    uint8_t salt_[kSaltLength] = {};
    uint8_t hash_[kHashLength] = {};
};
