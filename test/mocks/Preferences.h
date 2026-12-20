#pragma once

#include "Arduino.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <string>
#include <map>
#include <vector>

class Preferences {
public:
    static std::map<std::string, std::map<std::string, std::vector<uint8_t>>> _storage;
    static bool beginFail;
    static bool writeFail;
    static bool putBytesFail;
    static int  writeFailAfter;
    static uint32_t opDelayMs;
    static bool mockZeroBytesLength;

    static void resetStorage() {
        _storage.clear();
        beginFail = false;
        writeFail = false;
        putBytesFail = false;
        writeFailAfter = -1;
        opDelayMs = 0;
        mockZeroBytesLength = false;
    }

    bool begin(const char* name, bool readOnly = false) {
        if (opDelayMs > 0) advanceMockMillis(opDelayMs);
        if (!_currentNs.empty() || beginFail || !name || name[0] == '\0' || strlen(name) > 15U) return false;
        if (readOnly) {
            // Matches ESP-IDF nvs_open(NVS_READONLY): fails with ESP_ERR_NVS_NOT_FOUND if namespace never created
            if (_storage.find(name) == _storage.end()) return false;
        } else {
            // Matches ESP-IDF nvs_open(NVS_READWRITE): creates namespace entry in NVS immediately
            _storage[name];
        }
        _currentNs = name;
        _readOnly = readOnly;
        return true;
    }

    void end() {
        _currentNs.clear();
        _readOnly = false;
    }

    bool clear() {
        if (opDelayMs > 0) advanceMockMillis(opDelayMs);
        if (_currentNs.empty() || _readOnly || writeFail) return false;
        if (writeFailAfter >= 0) {
            if (writeFailAfter == 0) return false;
            writeFailAfter--;
        }
        _storage[_currentNs].clear();
        return true;
    }

    bool remove(const char* key) {
        if (opDelayMs > 0) advanceMockMillis(opDelayMs);
        if (_currentNs.empty() || _readOnly || !key || key[0] == '\0' || strlen(key) > 15U || writeFail) return false;
        auto nsIt = _storage.find(_currentNs);
        if (nsIt == _storage.end()) return false;
        auto keyIt = nsIt->second.find(key);
        if (keyIt == nsIt->second.end()) return false; // Matches ESP-IDF nvs_erase_key ESP_ERR_NVS_NOT_FOUND
        if (writeFailAfter >= 0) {
            if (writeFailAfter == 0) return false;
            writeFailAfter--;
        }
        nsIt->second.erase(keyIt);
        return true;
    }

    size_t putBytes(const char* key, const void* value, size_t len) {
        if (opDelayMs > 0) advanceMockMillis(opDelayMs);
        if (_currentNs.empty() || _readOnly || !key || key[0] == '\0' || strlen(key) > 15U || !value || len == 0 || writeFail || putBytesFail) return 0;
        if (writeFailAfter >= 0) {
            if (writeFailAfter == 0) return 0;
            writeFailAfter--;
        }
        const uint8_t* p = (const uint8_t*)value;
        _storage[_currentNs][key] = std::vector<uint8_t>(p, p + len);
        return len;
    }

    bool isKey(const char* key) {
        if (_currentNs.empty() || !key || key[0] == '\0' || strlen(key) > 15U) return false;
        auto nsIt = _storage.find(_currentNs);
        if (nsIt == _storage.end()) return false;
        return nsIt->second.find(key) != nsIt->second.end();
    }

    size_t getBytesLength(const char* key) {
        if (mockZeroBytesLength) return 0;
        if (_currentNs.empty() || !key || key[0] == '\0' || strlen(key) > 15U) return 0;
        auto nsIt = _storage.find(_currentNs);
        if (nsIt == _storage.end()) return 0;
        auto keyIt = nsIt->second.find(key);
        if (keyIt == nsIt->second.end()) return 0;
        return keyIt->second.size();
    }

    size_t getBytes(const char* key, void* buf, size_t maxLen) {
        if (!buf || !maxLen) return 0;
        size_t len = getBytesLength(key);
        if (!len || len > maxLen) return 0; // Matches real ESP32 Arduino Preferences::getBytes()
        memcpy(buf, _storage[_currentNs][key].data(), len);
        return len;
    }

    size_t putUChar(const char* key, uint8_t value) {
        return putBytes(key, &value, sizeof(value));
    }

    uint8_t getUChar(const char* key, uint8_t defaultValue = 0) {
        uint8_t val = 0;
        if (getBytes(key, &val, sizeof(val)) == sizeof(val)) {
            return val;
        }
        return defaultValue;
    }

    size_t putUShort(const char* key, uint16_t value) {
        return putBytes(key, &value, sizeof(value));
    }

    uint16_t getUShort(const char* key, uint16_t defaultValue = 0) {
        uint16_t val = 0;
        if (getBytes(key, &val, sizeof(val)) == sizeof(val)) {
            return val;
        }
        return defaultValue;
    }

    size_t putUInt(const char* key, uint32_t value) {
        return putBytes(key, &value, sizeof(value));
    }

    uint32_t getUInt(const char* key, uint32_t defaultValue = 0) {
        uint32_t val = 0;
        if (getBytes(key, &val, sizeof(val)) == sizeof(val)) {
            return val;
        }
        return defaultValue;
    }

    size_t putBool(const char* key, bool value) {
        uint8_t b = value ? 1 : 0;
        return putBytes(key, &b, sizeof(b));
    }

    bool getBool(const char* key, bool defaultValue = false) {
        uint8_t b = 0;
        if (getBytes(key, &b, sizeof(b)) == sizeof(b)) {
            return b != 0;
        }
        return defaultValue;
    }

private:
    std::string _currentNs;
    bool _readOnly = false;
};

inline std::map<std::string, std::map<std::string, std::vector<uint8_t>>> Preferences::_storage;
inline bool Preferences::beginFail = false;
inline bool Preferences::mockZeroBytesLength = false;
inline bool Preferences::writeFail = false;
inline bool Preferences::putBytesFail = false;
inline int  Preferences::writeFailAfter = -1;
inline uint32_t Preferences::opDelayMs = 0;
