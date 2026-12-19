#include "AdminPassword.h"

#include <Preferences.h>
#include <esp_system.h>
#include <mbedtls/sha256.h>

namespace {
constexpr char kPrefsNamespace[] = "admin";
constexpr char kSaltKey[] = "salt";
constexpr char kHashKey[] = "hash";
}

void AdminPassword::begin() {
    Preferences prefs;
    if (!prefs.begin(kPrefsNamespace, true)) {
        isSet_ = false; // namespace does not exist yet
        return;
    }
    isSet_ = prefs.getBytesLength(kSaltKey) == kSaltLength && prefs.getBytesLength(kHashKey) == kHashLength &&
             prefs.getBytes(kSaltKey, salt_, kSaltLength) == kSaltLength && prefs.getBytes(kHashKey, hash_, kHashLength) == kHashLength;
    prefs.end();
}

bool AdminPassword::set(const String& password, String& error) {
    if (password.length() < kMinLength || password.length() > kMaxLength) {
        error = "The password must be " + String(kMinLength) + " to " + String(kMaxLength) + " characters.";
        return false;
    }
    uint8_t salt[kSaltLength];
    esp_fill_random(salt, sizeof(salt));
    uint8_t digest[kHashLength];
    hash(password, salt, digest);

    Preferences prefs;
    if (!prefs.begin(kPrefsNamespace, false)) {
        error = "Could not open settings storage.";
        return false;
    }
    const bool saved = prefs.putBytes(kSaltKey, salt, sizeof(salt)) == sizeof(salt) && prefs.putBytes(kHashKey, digest, sizeof(digest)) == sizeof(digest);
    prefs.end();
    if (!saved) {
        error = "Could not save the password.";
        return false;
    }
    memcpy(salt_, salt, sizeof(salt_));
    memcpy(hash_, digest, sizeof(hash_));
    isSet_ = true;
    return true;
}

bool AdminPassword::verify(const String& password) const {
    if (!isSet_ || password.length() > kMaxLength) {
        return false;
    }
    uint8_t digest[kHashLength];
    hash(password, salt_, digest);
    uint8_t difference = 0;
    for (size_t i = 0; i < kHashLength; ++i) {
        difference |= digest[i] ^ hash_[i]; // constant time
    }
    return difference == 0;
}

void AdminPassword::clear() {
    Preferences prefs;
    if (prefs.begin(kPrefsNamespace, false)) {
        prefs.clear();
        prefs.end();
    }
    memset(salt_, 0, sizeof(salt_));
    memset(hash_, 0, sizeof(hash_));
    isSet_ = false;
}

void AdminPassword::hash(const String& password, const uint8_t* salt, uint8_t* out) const {
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts_ret(&ctx, 0);
    mbedtls_sha256_update_ret(&ctx, salt, kSaltLength);
    mbedtls_sha256_update_ret(&ctx, reinterpret_cast<const uint8_t*>(password.c_str()), password.length());
    mbedtls_sha256_finish_ret(&ctx, out);
    for (uint32_t i = 1; i < kIterations; ++i) {
        mbedtls_sha256_starts_ret(&ctx, 0);
        mbedtls_sha256_update_ret(&ctx, out, kHashLength);
        mbedtls_sha256_update_ret(&ctx, salt, kSaltLength);
        mbedtls_sha256_finish_ret(&ctx, out);
    }
    mbedtls_sha256_free(&ctx);
}
