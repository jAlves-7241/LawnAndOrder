#pragma once
#include <Arduino.h>
#include <RTClib.h>
#include "AppState.h"

// ─────────────────────────────────────────────────────────
// RTClock
//
// Wraps DS3231 I2C RTC registers (also compatible with Wokwi's DS1307
// simulation, which returns 0x00 on status register 0x0F; physical hardware
// requires a DS3231 because register 0x0F on a real DS1307 is battery-backed NVRAM).
//
// Usage:
//   setup() → rtclock.begin()
//   loop()  → rtclock.update()
// ─────────────────────────────────────────────────────────

class RTClock {
public:
    using ErrorCallback = void (*)();

    RTClock();

    // Initialise I2C and the RTC chip.
    // Returns true on success; false if the module is not responding.
    bool begin();

    // Call every loop(). Reads the RTC about every 30 seconds and advances
    // gState.now with a software clock between hardware reads.
    void update();

    // Set date and time. Returns true if hardware RTC was updated, false if only RAM fallback
    // (or rejected when allowSwFallback is false and hardware RTC is unavailable/failed).
    bool set(uint16_t year, uint8_t month,  uint8_t day,
             uint8_t  hour, uint8_t minute, uint8_t second,
             bool allowSwFallback = true);

    // Convert UTC DateTime to Local DateTime using DST logic.
    static DateTime utcToLocal(const DateTime& utcDt);

    // Convert Local DateTime to UTC DateTime using DST logic.
    // When afterUtc > 0, resolves the October ambiguous repeated hour relative to afterUtc.
    static DateTime localToUtc(const DateTime& localDt, uint32_t afterUtc = 0);

    // Populate a SystemTime snapshot from local calendar fields and UTC unix timestamp.
    static SystemTime toSystemTime(const DateTime& localDt, uint32_t utcUnix);

    // Local calendar day number (days since 1970-01-01).
    static uint32_t localDay1970(uint16_t year, uint8_t month, uint8_t day);
    static uint32_t localDay1970(const DateTime& localDt);

    // Recompute gState.now local calendar/clock fields from gState.now.unix (e.g. after auto_dst changes).
    void refreshLocalTime();

    // Attempt immediate hardware detection when not yet found (e.g. during Setup Wizard).
    bool probe();

    // True if the chip was found and the oscillator is running.
    bool isValid() const { return _found && !_lostPower; }

    // True if the hardware module is physically detected.
    bool isPresent() const { return _found; }
    // True if RTC power loss (OSF) was detected; clears on set() or clean recovery/boot.
    bool isBatteryLow() const { return _batteryLow; }
    // Minutes elapsed in software-clock fallback while hardware RTC is absent (0 when synced/invalid).
    uint32_t swFallbackMinutes() const;
    uint32_t revision() const { return _revision; }
    uint32_t manualRevision() const { return _manualRevision; }

    void setErrorCallback(ErrorCallback cb) { _errorCb = cb; }
    void onRecoveryThrottled() { if (_inErrorCallback) _errorDeferred = true; }

private:
    UNIT_TEST_FRIEND
    bool     _found;
    bool     _hadHardwareRtc = false;
    bool     _lostPower;
    bool     _batteryLow = false;
    bool     _batRecoveryWarned = false;
    bool     _inErrorCallback = false;
    bool     _errorDeferred = false;
    bool     _hasSwFallbackStart = false;
    uint32_t _lastReadMs;
    uint8_t  _consecErrors;
    uint8_t  _hotplugMisses = 0;
    uint32_t _anchorMs;
    uint32_t _anchorUnix;
    uint32_t _lastKnownUnix;
    uint64_t _lastHwSyncUptimeMs = 0;
    uint64_t _lastSwFallbackWarnMs = 0;
    uint32_t _revision = 0;
    uint32_t _manualRevision = 0;
    ErrorCallback _errorCb;

    void _incrementSoftwareClock();
    bool _probeRtcI2c();
    DateTime _readRtc(bool& ok, bool& lostPower);
    bool _confirmTimeJump(const DateTime& candidateUtc, uint32_t refUnix);
    DateTime _adjustAndVerify(const DateTime& utcDt, bool& ok);
    void _commitUtcTime(const DateTime& utcDt, uint32_t nowMs,
                        bool clearBatteryLow, bool checkDrift, uint32_t driftRefUnix);
    static DateTime _resolveRamUtc(const SystemTime& st);
    DateTime _restoreHardwareFromRam(const SystemTime& st, bool& ok);
    void _pollHotplug(uint32_t nowMs);
    void _pollActiveRtc(uint32_t nowMs);
    void _handleReadError(uint32_t nowMs, const DateTime& badDt);

    static void _copyToState(const DateTime& dt);
    static bool _isEU_DST(const DateTime& dt);
    static bool _isValidDateTime(const DateTime& dt);
};

extern RTClock rtclock;
