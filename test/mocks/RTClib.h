#pragma once

#include <stdint.h>
#include <time.h>
#include "Arduino.h"
#include "Wire.h"

#define SECONDS_PER_DAY 86400UL
#define SECONDS_FROM_1970_TO_2000 946684800UL

class TimeSpan {
public:
    TimeSpan(int32_t seconds = 0) : _seconds(seconds) {}
    TimeSpan(int32_t days, int32_t hours, int32_t minutes, int32_t seconds) {
        _seconds = days * 86400L + hours * 3600L + minutes * 60L + seconds;
    }
    int32_t totalseconds() const { return _seconds; }
private:
    int32_t _seconds;
};

class DateTime {
public:
    DateTime(uint32_t t = SECONDS_FROM_1970_TO_2000) {
        _unix = t;
        _breakdown(t);
    }

    DateTime(uint16_t year, uint8_t month, uint8_t day, uint8_t hour = 0, uint8_t min = 0, uint8_t sec = 0) {
        _y = year;
        _m = month;
        _d = day;
        _hh = hour;
        _mm = min;
        _ss = sec;
        _unix = _toUnix(year, month, day, hour, min, sec);
    }

    DateTime(const DateTime& copy) = default;
    DateTime& operator=(const DateTime& copy) = default;

    uint16_t year() const { return _y; }
    uint8_t month() const { return _m; }
    uint8_t day() const { return _d; }
    uint8_t hour() const { return _hh; }
    uint8_t minute() const { return _mm; }
    uint8_t second() const { return _ss; }

    uint8_t dayOfTheWeek() const {
        return (uint8_t)(((_unix / SECONDS_PER_DAY) + 4) % 7);
    }

    uint32_t unixtime() const { return _unix; }

    DateTime operator+(const TimeSpan& span) const {
        return DateTime(_unix + span.totalseconds());
    }

    DateTime operator-(const TimeSpan& span) const {
        return DateTime(_unix - span.totalseconds());
    }

    bool operator<(const DateTime& right) const { return _unix < right._unix; }
    bool operator<=(const DateTime& right) const { return _unix <= right._unix; }
    bool operator>(const DateTime& right) const { return _unix > right._unix; }
    bool operator>=(const DateTime& right) const { return _unix >= right._unix; }
    bool operator==(const DateTime& right) const { return _unix == right._unix; }
    bool operator!=(const DateTime& right) const { return _unix != right._unix; }

private:
    uint32_t _unix;
    uint16_t _y;
    uint8_t  _m, _d, _hh, _mm, _ss;

    static bool _isLeapYear(uint16_t y) {
        return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
    }

    static uint8_t _daysInMonth(uint16_t y, uint8_t m) {
        static const uint8_t dim[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        if (m == 2 && _isLeapYear(y)) return 29;
        if (m >= 1 && m <= 12) return dim[m - 1];
        return 30;
    }

    static uint32_t _toUnix(uint16_t y, uint8_t m, uint8_t d, uint8_t hh, uint8_t mm, uint8_t ss) {
        uint32_t days = 0;
        for (uint16_t year = 1970; year < y; year++) {
            days += _isLeapYear(year) ? 366 : 365;
        }
        for (uint8_t mon = 1; mon < m; mon++) {
            days += _daysInMonth(y, mon);
        }
        days += (d - 1);
        return days * SECONDS_PER_DAY + (uint32_t)hh * 3600UL + (uint32_t)mm * 60UL + (uint32_t)ss;
    }

    void _breakdown(uint32_t t) {
        // Match real Adafruit RTClib @ 2.1.4 (epoch 2000-01-01; timestamps < 2000 underflow uint32_t)
        t -= SECONDS_FROM_1970_TO_2000;
        _ss = (uint8_t)(t % 60UL);
        t /= 60UL;
        _mm = (uint8_t)(t % 60UL);
        t /= 60UL;
        _hh = (uint8_t)(t % 24UL);
        uint16_t days = (uint16_t)(t / 24UL);
        uint16_t yOff = 0;
        uint8_t leap = 0;
        for (yOff = 0;; ++yOff) {
            leap = (yOff % 4U == 0U) ? 1 : 0;
            if (days < 365U + leap) break;
            days -= (uint16_t)(365U + leap);
        }
        _y = (uint16_t)(2000U + yOff);

        static const uint8_t dim[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        uint8_t m = 1;
        for (m = 1; m < 12; ++m) {
            uint8_t dm = dim[m - 1];
            if (leap && m == 2) ++dm;
            if (days < dm) break;
            days -= dm;
        }
        _m = m;
        _d = (uint8_t)(days + 1U);
    }
};

class RTC_DS3231 {
public:
    inline static RTC_DS3231* activeInstance = nullptr;

    bool mockPresent = true;
    bool mockLostPower = false;
    bool mockI2cReadFail = false;
    bool mockAdjustFail = false;
    bool mockRawOverride = false;
    bool mockRawOverrideOnce = false;
    uint8_t mockRawStatus = 0x00;
    uint8_t mockControlReg = 0x1C;
    uint8_t mockRawTime[7] = {};

    RTC_DS3231() {
        _registerWire();
    }
    RTC_DS3231(const RTC_DS3231& other)
        : mockPresent(other.mockPresent),
          mockLostPower(other.mockLostPower),
          mockI2cReadFail(other.mockI2cReadFail),
          mockAdjustFail(other.mockAdjustFail),
          mockRawOverride(other.mockRawOverride),
          mockRawOverrideOnce(other.mockRawOverrideOnce),
          mockRawStatus(other.mockRawStatus),
          mockControlReg(other.mockControlReg),
          _current(other._current),
          _regPtr(other._regPtr) {
        memcpy(mockRawTime, other.mockRawTime, sizeof(mockRawTime));
        _registerWire();
    }
    RTC_DS3231& operator=(const RTC_DS3231& other) {
        if (this != &other) {
            mockPresent = other.mockPresent;
            mockLostPower = other.mockLostPower;
            mockI2cReadFail = other.mockI2cReadFail;
            mockAdjustFail = other.mockAdjustFail;
            mockRawOverride = other.mockRawOverride;
            mockRawOverrideOnce = other.mockRawOverrideOnce;
            mockRawStatus = other.mockRawStatus;
            mockControlReg = other.mockControlReg;
            memcpy(mockRawTime, other.mockRawTime, sizeof(mockRawTime));
            _current = other._current;
            _regPtr = other._regPtr;
        }
        _registerWire();
        return *this;
    }
    ~RTC_DS3231() {
        if (activeInstance == this) {
            activeInstance = nullptr;
        }
    }

    static void reregisterActive() {
        if (activeInstance) {
            activeInstance->_registerWire();
        }
    }

    bool begin() {
        _registerWire();
        Wire.beginTransmission(0x68);
        return Wire.endTransmission() == 0;
    }
    bool lostPower() { return mockLostPower; }
    void adjust(const DateTime& dt) {
        if (!mockPresent || mockAdjustFail) return;
        _current = dt;
        mockLostPower = false;
        mockRawOverride = false;
    }
    // Advances the simulated DS3231 hardware oscillator without clearing OSF (mockLostPower)
    // or raw register overrides — use in soak/fault tests to step hardware time realistically.
    void advanceHardwareClock(const DateTime& dt) {
        _current = dt;
    }
    DateTime now() { return _current; }
    void resetMock() {
        mockPresent = true;
        mockLostPower = false;
        mockI2cReadFail = false;
        mockAdjustFail = false;
        mockRawOverride = false;
        mockRawOverrideOnce = false;
        mockRawStatus = 0x00;
        mockControlReg = 0x1C;
        memset(mockRawTime, 0, sizeof(mockRawTime));
        _current = DateTime(2026, 1, 1, 0, 0, 0);
        _regPtr = 0;
        _registerWire();
    }
private:
    DateTime _current = DateTime(2026, 1, 1, 0, 0, 0);
    uint8_t _regPtr = 0;

    static uint8_t _bin2bcd(uint8_t v) {
        return (uint8_t)(v + 6U * (v / 10U));
    }
    static uint8_t _bcd2bin(uint8_t v) {
        return (uint8_t)(v - 6U * (v >> 4));
    }

    void _registerWire() {
        activeInstance = this;
        Wire.setSlaveHandlers(0x68, &_wireTx, &_wireRx);
    }

    static uint8_t _wireTx(uint8_t /*addr*/, const uint8_t* txBuf, size_t txLen) {
        RTC_DS3231* inst = activeInstance;
        if (!inst || !inst->mockPresent) return 2;
        if (txLen == 0) return 0;
        inst->_regPtr = txBuf[0];
        if (txLen > 1 && inst->mockAdjustFail) {
            return 2;
        }
        if (txBuf[0] == 0x00 && txLen == 8) {
            const uint8_t sec = _bcd2bin((uint8_t)(txBuf[1] & 0x7FU));
            const uint8_t min = _bcd2bin(txBuf[2]);
            const uint8_t hr  = _bcd2bin((uint8_t)(txBuf[3] & 0x3FU));
            const uint8_t day = _bcd2bin(txBuf[5]);
            const uint8_t mon = _bcd2bin((uint8_t)(txBuf[6] & 0x1FU));
            const uint16_t yr = (uint16_t)_bcd2bin(txBuf[7]) + 2000U;
            inst->_current = DateTime(yr, mon, day, hr, min, sec);
            inst->mockRawOverride = false;
        } else if (txBuf[0] == 0x0E && txLen == 2) {
            inst->mockControlReg = txBuf[1];
        } else if (txBuf[0] == 0x0F && txLen == 2) {
            inst->mockLostPower = ((txBuf[1] & 0x80U) != 0);
            inst->mockRawStatus = txBuf[1];
        }
        return 0;
    }

    static size_t _wireRx(uint8_t /*addr*/, uint8_t* rxBuf, size_t qty) {
        RTC_DS3231* inst = activeInstance;
        if (!inst || !inst->mockPresent || inst->mockI2cReadFail) return 0;
        if (inst->_regPtr == 0x0E && qty == 1) {
            rxBuf[0] = inst->mockControlReg;
            return 1;
        }
        if (inst->_regPtr == 0x0F && qty == 1) {
            rxBuf[0] = inst->mockRawOverride ? inst->mockRawStatus
                                             : (inst->mockLostPower ? 0x80U : 0x00U);
            return 1;
        }
        if (inst->_regPtr == 0x00 && qty == 7) {
            if (inst->mockRawOverride) {
                memcpy(rxBuf, inst->mockRawTime, 7);
                if (inst->mockRawOverrideOnce) {
                    inst->mockRawOverride = false;
                    inst->mockRawOverrideOnce = false;
                }
            } else {
                const DateTime& dt = inst->_current;
                rxBuf[0] = _bin2bcd(dt.second());
                rxBuf[1] = _bin2bcd(dt.minute());
                rxBuf[2] = _bin2bcd(dt.hour());
                rxBuf[3] = (uint8_t)((dt.dayOfTheWeek() == 0) ? 7 : dt.dayOfTheWeek());
                rxBuf[4] = _bin2bcd(dt.day());
                rxBuf[5] = _bin2bcd(dt.month());
                uint16_t y = (dt.year() >= 2000) ? (dt.year() - 2000U) : 0U;
                rxBuf[6] = _bin2bcd((uint8_t)(y % 100U));
            }
            return 7;
        }
        return 0;
    }
};
