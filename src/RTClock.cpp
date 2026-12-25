#include "RTClock.h"
#include "Storage.h"
#include "log.h"
#include "i18n_serial.h"
#include <Wire.h>

RTClock rtclock;



#if LOG_LEVEL >= LVL_INFO
static const char* kSerialDowNames[] = {
    TXT_SER_DOW_SUN_SHORT, TXT_SER_DOW_MON_SHORT, TXT_SER_DOW_TUE_SHORT, TXT_SER_DOW_WED_SHORT, TXT_SER_DOW_THU_SHORT, TXT_SER_DOW_FRI_SHORT, TXT_SER_DOW_SAT_SHORT
};
#endif

// ─────────────────────────────────────────────────────────
RTClock::RTClock()
    : _found(false),
      _lostPower(false), _batteryLow(false), _batRecoveryWarned(false), _lastReadMs(0),
      _consecErrors(0),
      _anchorMs(0), _anchorUnix(0), _lastKnownUnix(0),
      _errorCb(nullptr)
{}

bool RTClock::_probeRtcI2c() {
    if (!isI2cBusReady()) return false;
    static const uint8_t DS3231_ADDR = 0x68;
    static const uint8_t DS3231_STATUSREG = 0x0F;
    Wire.beginTransmission(DS3231_ADDR);
    Wire.write(DS3231_STATUSREG);
    return Wire.endTransmission() == 0;
}

bool RTClock::_confirmTimeJump(const DateTime& candidateUtc, uint32_t refUnix) {
    if (!gState.rtc_valid || refUnix < UNIX_MIN_VALID || refUnix > UNIX_MAX_VALID) {
        return true;
    }
    const uint32_t candUnix = candidateUtc.unixtime();
    const int64_t drift = (int64_t)candUnix - (int64_t)refUnix;
    if (drift >= -10 && drift <= 10) {
        return true;
    }
    // DS3231 has no I2C CRC; require a confirmation re-read before accepting a >10 s jump
    // (including single-bit minutes EMI flips of ±60 s) so a single corrupted BCD read
    // cannot clear suspensions or fire false schedules.
    bool ok2 = false;
    bool lost2 = false;
    DateTime confirmUtc = _readRtc(ok2, lost2);
    if (!ok2 || lost2 || !_isValidDateTime(confirmUtc)) {
        return false;
    }
    const int64_t delta = (int64_t)confirmUtc.unixtime() - (int64_t)candUnix;
    return (delta >= -2 && delta <= 2);
}

static bool _clearDs3231Bit(uint8_t addr, uint8_t reg, uint8_t mask) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    if (Wire.endTransmission() != 0 || Wire.requestFrom(addr, (uint8_t)1) != 1) {
        return false;
    }
    uint8_t val = (uint8_t)Wire.read();
    if (val & mask) {
        val &= (uint8_t)~mask;
        Wire.beginTransmission(addr);
        Wire.write(reg);
        Wire.write(val);
        if (Wire.endTransmission() != 0) {
            return false;
        }
        // Read back to verify the bit actually cleared on hardware (e.g. /EOSC on 0x0E)
        Wire.beginTransmission(addr);
        Wire.write(reg);
        if (Wire.endTransmission() != 0 || Wire.requestFrom(addr, (uint8_t)1) != 1) {
            return false;
        }
        int verify = Wire.read();
        if (verify < 0 || ((uint8_t)verify & mask) != 0) {
            return false;
        }
    }
    return true;
}

void RTClock::_commitUtcTime(const DateTime& utcDt, uint32_t nowMs,
                             bool clearBatteryLow, bool checkDrift,
                             uint32_t driftRefUnix) {
    const bool wasValid = gState.rtc_valid;
    if (clearBatteryLow) {
        _batRecoveryWarned = false;
        if (!wasValid) _batteryLow = false;
    }
    const uint32_t newUnix = utcDt.unixtime();
    if (!wasValid) {
        _revision++;
    } else if (checkDrift && driftRefUnix >= UNIX_MIN_VALID) {
        int64_t drift = (int64_t)newUnix - (int64_t)driftRefUnix;
        if (drift > 300 || drift < -300) {
            _revision++;
            LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_TIME_JUMP);
        }
    }
    gState.rtc_valid = true;
    _copyToState(utcToLocal(utcDt));
    gState.now.unix = newUnix;
    _anchorMs = nowMs;
    _anchorUnix = newUnix;
    _lastKnownUnix = newUnix;
    _lastHwSyncUptimeMs = getUptimeMs();
    _lastSwFallbackWarnMs = _lastHwSyncUptimeMs;
    _hasSwFallbackStart = true;
}

uint32_t RTClock::swFallbackMinutes() const {
    if (_found || !gState.rtc_valid || !_hasSwFallbackStart) return 0UL;
    const uint64_t nowMs = getUptimeMs();
    return (nowMs > _lastHwSyncUptimeMs)
        ? (uint32_t)((nowMs - _lastHwSyncUptimeMs) / 60000ULL) : 0UL;
}

DateTime RTClock::_resolveRamUtc(const SystemTime& st) {
    if (st.unix >= UNIX_MIN_VALID && st.unix <= UNIX_MAX_VALID) {
        return DateTime(st.unix);
    }
    if (st.year >= DATE_YEAR_MIN && st.year <= DATE_YEAR_MAX) {
        return localToUtc(DateTime(st.year, st.month, st.day, st.hour, st.min, st.sec));
    }
    return DateTime(UNIX_DEFAULT_FALLBACK);
}

DateTime RTClock::_restoreHardwareFromRam(const SystemTime& st, bool& ok) {
    return _adjustAndVerify(_resolveRamUtc(st), ok);
}

bool RTClock::begin() {
    const bool wasValid = gState.rtc_valid;
    if (_anchorUnix >= UNIX_MIN_VALID && _anchorUnix <= UNIX_MAX_VALID &&
        gState.now.unix == _lastKnownUnix) {
        _incrementSoftwareClock();
    }
    const SystemTime prevTime = gState.now;
    _consecErrors = 0;

    auto ensureFallbackTime = [&]() {
        if (_anchorUnix >= UNIX_MIN_VALID && _anchorUnix <= UNIX_MAX_VALID &&
            gState.now.unix == _lastKnownUnix) {
            return;
        }
        _copyToState(utcToLocal(DateTime(UNIX_DEFAULT_FALLBACK)));
        gState.now.unix = UNIX_DEFAULT_FALLBACK;
        _anchorMs = millis();
        _anchorUnix = gState.now.unix;
        _lastKnownUnix = gState.now.unix;
    };

    auto failKeepingPrevOrFallback = [&]() -> bool {
        _found = false;
        if (wasValid) {
            gState.now = prevTime;
            gState.rtc_valid = true;
        } else {
            gState.rtc_valid = false;
            ensureFallbackTime();
        }
        return false;
    };

    if (!_probeRtcI2c()) {
        LOG_E(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_NOT_FOUND);
        _found = false;
        if (!wasValid) {
            gState.rtc_valid = false;
            ensureFallbackTime();
        }
        return false;
    }

    _found = true;
    _hadHardwareRtc = true;
    _hotplugMisses = 0;

    bool readOk = false;
    bool hwLostPower = false;
    DateTime initialUtc = _readRtc(readOk, hwLostPower);
    if (!readOk) {
        LOG_E(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_READ_CORRUPT,
              0, 0, 0, 0, 0, 0);
        return failKeepingPrevOrFallback();
    }

    auto commitUtc = [&](const DateTime& dt, bool clearBatteryLow = false) -> bool {
        if (!_isValidDateTime(dt)) {
            LOG_E(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_READ_CORRUPT,
                  (int)dt.year(), (int)dt.month(), (int)dt.day(),
                  (int)dt.hour(), (int)dt.minute(), (int)dt.second());
            return failKeepingPrevOrFallback();
        }
        if (clearBatteryLow && wasValid && !_confirmTimeJump(dt, prevTime.unix)) {
            LOG_E(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_READ_CORRUPT,
                  (int)dt.year(), (int)dt.month(), (int)dt.day(),
                  (int)dt.hour(), (int)dt.minute(), (int)dt.second());
            return failKeepingPrevOrFallback();
        }

        _lastReadMs = millis();
        _commitUtcTime(dt, _lastReadMs, clearBatteryLow, true, prevTime.unix);

        LOG_I(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_OK,
              (int)gState.now.year,  (int)gState.now.month,  (int)gState.now.day,
              (int)gState.now.hour,  (int)gState.now.min,    (int)gState.now.sec,
              kSerialDowNames[gState.now.dow % 7]);
        return true;
    };

    _lostPower = hwLostPower;

    if (_lostPower) {
        _batteryLow = true;
        if (wasValid &&
            ((prevTime.unix >= UNIX_MIN_VALID && prevTime.unix <= UNIX_MAX_VALID) ||
             (prevTime.year >= DATE_YEAR_MIN && prevTime.year <= DATE_YEAR_MAX))) {
            LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_BAT_FAIL_REC);
            _batRecoveryWarned = true;
            bool adjOk = false;
            DateTime verifiedUtc = _restoreHardwareFromRam(prevTime, adjOk);
            if (!adjOk) {
                LOG_E(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_READ_CORRUPT,
                      (int)verifiedUtc.year(), (int)verifiedUtc.month(), (int)verifiedUtc.day(),
                      (int)verifiedUtc.hour(), (int)verifiedUtc.minute(), (int)verifiedUtc.second());
                return failKeepingPrevOrFallback();
            }
            _lostPower = false;
            return commitUtc(verifiedUtc, false);
        } else {
            LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_BAT_LOW);
            gState.rtc_valid = false;
        }
    }

    // Proteger o arranque contra barramento I2C preso ou corrompido
    if (_lostPower) {
        // Chip presente com OSF ativo e relogio ainda nao configurado: preservar OSF ate o utilizador acertar a hora
        _lastReadMs = millis();
        if (_isValidDateTime(initialUtc)) {
            _copyToState(utcToLocal(initialUtc));
            gState.now.unix = initialUtc.unixtime();
            _anchorMs = _lastReadMs;
            _anchorUnix = gState.now.unix;
            _lastKnownUnix = gState.now.unix;
        } else {
            ensureFallbackTime();
        }
        return true;
    }

    return commitUtc(initialUtc, true);
}

bool RTClock::probe() {
    if (_found) return true;
    return begin();
}

void RTClock::refreshLocalTime() {
    if (gState.now.unix < UNIX_MIN_VALID || gState.now.unix > UNIX_MAX_VALID) return;
    DateTime localDt = utcToLocal(DateTime(gState.now.unix));
    _copyToState(localDt);
}

void RTClock::_handleReadError(uint32_t nowMs, const DateTime& badDt) {
    (void)badDt;
    _consecErrors++;
    if (_consecErrors >= 3) {
        LOG_E(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_I2C_CORRUPT,
              (int)badDt.year(), (int)badDt.month(), (int)badDt.day(),
              (int)badDt.hour(), (int)badDt.minute(), (int)badDt.second());
        _consecErrors = 0;
        _found = false; // Forca a re-detecao a quente (hotplug) no proximo ciclo
        _hotplugMisses = 0;
        if (_errorCb) {
            _inErrorCallback = true;
            _errorDeferred = false;
            _errorCb();
            _inErrorCallback = false;
            if (_errorDeferred) {
                // Shared I2C throttle suppressed bus recovery; keep _found=true and retry in 10 s
                _found = true;
                _consecErrors = 2;
                _lastReadMs = nowMs - (30000UL - 10000UL);
            }
        }
    } else {
        // Retry faster with backoff (~5s) instead of waiting 30s
        _lastReadMs = nowMs - (30000UL - 5000UL);
    }
    _incrementSoftwareClock(); // Impede que o relogio congele no display durante falhas I2C
}

void RTClock::_pollHotplug() {
    // Retry hotplug detection once per 30s update interval (already gated by _lastReadMs)
    LOG_D(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_HOT_DETECT);
    if (_probeRtcI2c()) {
        const bool wasValid = gState.rtc_valid;
        bool readOk = false;
        bool hwLostPower = false;
        DateTime utcDt = _readRtc(readOk, hwLostPower);
        if (!readOk) {
            LOG_E(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_READ_CORRUPT,
                  0, 0, 0, 0, 0, 0);
            _found = false;
        } else {
            _found = true;
            _hadHardwareRtc = true;
            _hotplugMisses = 0;
            _lostPower = hwLostPower;

            LOG_I(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_HOT_FOUND);

            if (!_lostPower && _isValidDateTime(utcDt)) {
                const uint32_t commitMs = millis();
                const uint32_t expectedUnix = (_anchorUnix >= UNIX_MIN_VALID)
                    ? (_anchorUnix + (commitMs - _anchorMs) / 1000UL) : 0UL;
                if (!_confirmTimeJump(utcDt, expectedUnix)) {
                    LOG_E(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_READ_CORRUPT,
                          (int)utcDt.year(), (int)utcDt.month(), (int)utcDt.day(),
                          (int)utcDt.hour(), (int)utcDt.minute(), (int)utcDt.second());
                    _found = false;
                } else {
                    _commitUtcTime(utcDt, commitMs, true, true, expectedUnix);
                    LOG_I(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_HOT_SYNC,
                          (int)gState.now.year, (int)gState.now.month, (int)gState.now.day,
                          (int)gState.now.hour, (int)gState.now.min, (int)gState.now.sec);
                }

            } else if (_lostPower && wasValid) {
                // Restore RAM time only when hardware oscillator genuinely stopped
                _batteryLow = true;
                if (!_batRecoveryWarned) {
                    LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_BAT_FAIL_REC);
                    _batRecoveryWarned = true;
                }
                if (_anchorUnix >= UNIX_MIN_VALID && _anchorUnix <= UNIX_MAX_VALID &&
                    gState.now.unix == _lastKnownUnix) {
                    _incrementSoftwareClock();
                }
                bool adjOk = false;
                DateTime verifiedUtc = _restoreHardwareFromRam(gState.now, adjOk);
                if (adjOk) {
                    _lostPower = false;
                    _commitUtcTime(verifiedUtc, millis(), false, false, 0);
                    LOG_I(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_HOT_RESTORED);
                } else {
                    _found = false;
                }
            } else if (!_lostPower) {
                // Invalid calendar values without OSF indicate a corrupt read
                LOG_E(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_READ_CORRUPT,
                      (int)utcDt.year(), (int)utcDt.month(), (int)utcDt.day(),
                      (int)utcDt.hour(), (int)utcDt.minute(), (int)utcDt.second());
                _found = false;
            } else {
                _batteryLow = true;
                gState.rtc_valid = false;
                LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_BAT_LOW);
            }
        }
    }

    // If a previously detected hardware RTC stays unreachable (or Wire.begin() failed
    // transiently at boot leaving the I2C bus unready and the LCD later went to sleep),
    // invoke bus recovery on a conservative 5-minute backoff (10 x 30 s).
    if (!_found && (_hadHardwareRtc || !isI2cBusReady()) && _errorCb) {
        if (_hotplugMisses < 255) _hotplugMisses++;
        if (_hotplugMisses >= 10) {
            _hotplugMisses = 0;
            _inErrorCallback = true;
            _errorDeferred = false;
            _errorCb();
            _inErrorCallback = false;
            if (_errorDeferred) {
                // Shared I2C throttle suppressed bus recovery; retry on the next 30 s hotplug poll
                _hotplugMisses = 9;
            }
        }
    }

    if (!_found && _hadHardwareRtc && gState.rtc_valid && _hasSwFallbackStart) {
        const uint64_t upMs = getUptimeMs();
        if (upMs >= _lastSwFallbackWarnMs && (upMs - _lastSwFallbackWarnMs) >= 86400000ULL) {
            _lastSwFallbackWarnMs = upMs;
            LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_SW_FALLBACK_AGE,
                  (unsigned long)(swFallbackMinutes() / 60UL));
        }
    }

    // Se continua nao encontrado, mantem relogio por software
    if (!gState.rtc_valid) {
        // Garantir que temos uma data de arranque coerente em RAM
        if (gState.now.year < DATE_YEAR_MIN) {
            _copyToState(utcToLocal(DateTime(UNIX_DEFAULT_FALLBACK)));
            gState.now.unix = UNIX_DEFAULT_FALLBACK;
        }
    }
    _incrementSoftwareClock();
}

void RTClock::_pollActiveRtc(uint32_t nowMs) {
    bool readOk = false;
    bool hwLostPower = false;
    DateTime rawUtc = _readRtc(readOk, hwLostPower);
    if (!readOk) {
        _handleReadError(nowMs, DateTime(2000, 1, 1, 0, 0, 0));
        return;
    }

    auto applyUtc = [&](const DateTime& utcDt, bool recoveredPowerLoss) {
        if (!_isValidDateTime(utcDt)) {
            _handleReadError(nowMs, utcDt);
            return; // Aborta o update para proteger o gState contra dados corrompidos
        }
        const uint32_t commitMs = millis();
        uint32_t expectedUnix = 0UL;
        if (!recoveredPowerLoss) {
            expectedUnix = (_anchorUnix >= UNIX_MIN_VALID)
                ? (_anchorUnix + (commitMs - _anchorMs) / 1000UL) : 0UL;
            if (!_confirmTimeJump(utcDt, expectedUnix)) {
                _handleReadError(nowMs, utcDt);
                return;
            }
        }
        _consecErrors = 0;
        _lostPower = false;
        _commitUtcTime(utcDt, commitMs, !recoveredPowerLoss, !recoveredPowerLoss, expectedUnix);
    };

    // Re-check oscillator health only after a verified I2C read succeeds.
    if (hwLostPower) {
        _batteryLow = true;
        if (gState.rtc_valid) {
            if (!_batRecoveryWarned) {
                LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_BAT_FAIL_REC);
                _batRecoveryWarned = true;
            }
            if (_anchorUnix >= UNIX_MIN_VALID && _anchorUnix <= UNIX_MAX_VALID &&
                gState.now.unix == _lastKnownUnix) {
                _incrementSoftwareClock();
            }
            _lastReadMs = nowMs;   // internal recovery must not defeat the 30 s throttle
            bool adjOk = false;
            DateTime verifiedUtc = _restoreHardwareFromRam(gState.now, adjOk);
            if (!adjOk) {
                _handleReadError(nowMs, verifiedUtc);
                return;
            }
            _lostPower = false;
            applyUtc(verifiedUtc, true);
            return;
        } else {
            if (!_lostPower) {
                LOG_E(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_BAT_FAIL_RAM);
            }
            _lostPower = true;
            _consecErrors = 0;
            _incrementSoftwareClock();
            return;
        }
    }

    applyUtc(rawUtc, false);
}

// ─────────────────────────────────────────────────────────
void RTClock::update() {
    uint32_t nowMs = millis();
    if (_log_suspended || (nowMs - _lastReadMs) < 30000UL) {
        _incrementSoftwareClock();
        return; // 30s (ajustado de 1s para reduzir jitter no bus I2C)
    }
    _lastReadMs = nowMs;

    if (!_found) {
        _pollHotplug();
        return;
    }

    _pollActiveRtc(nowMs);
}

// ─────────────────────────────────────────────────────────
bool RTClock::set(uint16_t year, uint8_t month,  uint8_t day,
                  uint8_t  hour, uint8_t minute, uint8_t second,
                  bool allowSwFallback) {
    
    // Filtro contra underflow/campos invalidos (corrupcao por dados manuais ou software)
    if (year < DATE_YEAR_MIN || year > DATE_YEAR_MAX) {
        LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_INVALID_SET,
              (unsigned)year, (unsigned)month, (unsigned)day,
              (unsigned)hour, (unsigned)minute, (unsigned)second);
        return false;
    }
    DateTime localDt(year, month, day, hour, minute, second);
    if (!_isValidDateTime(localDt)) {
        LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_INVALID_SET,
              (unsigned)year, (unsigned)month, (unsigned)day,
              (unsigned)hour, (unsigned)minute, (unsigned)second);
        return false;
    }

    // Preservar a suspensao mantendo a diferenca de tempo absoluta
    uint32_t oldUnixUTC = gState.now.unix;
    bool wasRtcValid = gState.rtc_valid;

    // A hora recebida do utilizador e HORA LOCAL.
    // During an EU DST fall-back ambiguous hour on an already-valid clock, pick
    // whichever pass (Pass 1 DST or Pass 2 STD) is closer to oldUnixUTC so minor
    // edits during Pass 2 do not jump UTC backward by 1 hour.
    DateTime pass1Utc = localToUtc(localDt);
    uint32_t chosenUtcUnix = pass1Utc.unixtime();
    if (wasRtcValid && oldUnixUTC >= UNIX_MIN_VALID && gState.auto_dst) {
        const uint32_t pass2Unix = localToUtc(localDt, chosenUtcUnix).unixtime();
        if (pass2Unix != chosenUtcUnix) {
            int64_t dist1 = (int64_t)chosenUtcUnix - (int64_t)oldUnixUTC;
            if (dist1 < 0) dist1 = -dist1;
            int64_t dist2 = (int64_t)pass2Unix - (int64_t)oldUnixUTC;
            if (dist2 < 0) dist2 = -dist2;
            if (dist2 < dist1) {
                chosenUtcUnix = pass2Unix;
            }
        }
    }
    DateTime utcDt(chosenUtcUnix);
    if (!_isValidDateTime(utcDt)) {
        LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_INVALID_SET,
              (unsigned)year, (unsigned)month, (unsigned)day,
              (unsigned)hour, (unsigned)minute, (unsigned)second);
        return false;
    }
    DateTime effectiveLocal = utcToLocal(utcDt);

    auto tryHwWrite = [&]() -> bool {
        bool ok = false;
        if (_probeRtcI2c()) {
            _adjustAndVerify(utcDt, ok);
        }
        return ok;
    };

    const bool canRecoverBus = (_found || _hadHardwareRtc || !isI2cBusReady());
    if (!_found) {
        LOG_D(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_SAVE_ATTEMPT);
    }
    bool hwOk = tryHwWrite();
    if (!hwOk && canRecoverBus && _errorCb && !_inErrorCallback) {
        _inErrorCallback = true;
        _errorDeferred = false;
        _errorCb();
        _inErrorCallback = false;
        hwOk = tryHwWrite();
    }
    _found = hwOk;

    if (!hwOk && !allowSwFallback) {
        _lastReadMs = millis();
        return false;
    }

    if (hwOk) {
        _hadHardwareRtc = true;
        _hotplugMisses = 0;
        _lostPower = false;
        _batteryLow = false;
        _batRecoveryWarned = false;
        _consecErrors = 0;
        _lastReadMs = millis();
    } else {
        _lastReadMs = millis();
    }
    gState.rtc_valid = true;

    // Atualizar a RAM imediatamente (importante para fallback software)
    _copyToState(effectiveLocal);
    gState.now.unix = utcDt.unixtime();
    _anchorMs = millis();
    _anchorUnix = gState.now.unix;
    _lastKnownUnix = gState.now.unix;
    if (hwOk || !_hasSwFallbackStart) {
        _lastHwSyncUptimeMs = getUptimeMs();
        _lastSwFallbackWarnMs = _lastHwSyncUptimeMs;
        _hasSwFallbackStart = true;
    }

    // Reajustar o `suspended_until`
    if (gState.suspended && gState.suspended_until > 0) {
        if (wasRtcValid && oldUnixUTC > 0) {
            // Se o relogio anterior ja era valido, reajustar com base no delta UTC (imune a saltos de fuso)
            int64_t delta = (int64_t)gState.now.unix - (int64_t)oldUnixUTC;
            int64_t newUntil = (int64_t)gState.suspended_until + delta;
            // Se a nova hora ultrapassou a meta de suspensao, ou overflow negativo
            if (newUntil > (int64_t)UNIX_MAX_VALID) {
                gState.suspended_until = UNIX_MAX_VALID;
            } else if (newUntil <= (int64_t)gState.now.unix || newUntil < 0) {
                gState.suspended = false;
                gState.suspended_until = 0;
                LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SUSP_CLR_TIME_SET);
            } else {
                gState.suspended_until = (uint32_t)newUntil;
            }
            if (gState.setup_done) storage.save();
        } else {
            // Se o relogio anterior era invalido (placeholder de boot), avaliar o prazo contra a nova hora real
            if (gState.now.unix >= gState.suspended_until) {
                gState.suspended = false;
                gState.suspended_until = 0;
                if (gState.setup_done) storage.save();
                LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SUSP_EXP_CLR);
            }
        }
    }

    if (hwOk) {
        LOG_I(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_TIME_SET,
              (int)effectiveLocal.year(), (int)effectiveLocal.month(),
              (int)effectiveLocal.day(),  (int)effectiveLocal.hour(),
              (int)effectiveLocal.minute(), (int)effectiveLocal.second());
    } else {
        LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_TIME_SET_SW,
              (int)effectiveLocal.year(), (int)effectiveLocal.month(),
              (int)effectiveLocal.day(),  (int)effectiveLocal.hour(),
              (int)effectiveLocal.minute(), (int)effectiveLocal.second());
    }
    _revision++;
    _manualRevision++;
    return hwOk;
}

void RTClock::_incrementSoftwareClock() {
    // Ancorar ao millis() para não perder segundos durante stalls do loop
    // Recalibrar âncora se o unix foi alterado externamente (ex: set())
    if (_anchorUnix == 0 || gState.now.unix != _lastKnownUnix) {
        _anchorMs      = millis();
        _anchorUnix    = gState.now.unix;
        _lastKnownUnix = gState.now.unix;
    }

    uint32_t currentUnix = gState.now.unix;
    if (currentUnix < UNIX_MIN_VALID) { // Menor que 2020-01-01
        currentUnix    = UNIX_DEFAULT_FALLBACK; // 2026-01-01 00:00:00 UTC
        _anchorMs      = millis();
        _anchorUnix    = currentUnix;
        _lastKnownUnix = currentUnix;
    }
    
    // Avançar a âncora a cada segundo para evitar o overflow de 49.7 dias do millis()
    uint32_t elapsedMs = millis() - _anchorMs;
    if (elapsedMs >= 1000) {
        uint32_t elapsedSec = elapsedMs / 1000;
        if (_anchorUnix <= UNIX_MAX_VALID) {
            uint32_t headroom = UNIX_MAX_VALID - _anchorUnix;
            _anchorUnix += (elapsedSec <= headroom) ? elapsedSec : headroom;
        }
        _anchorMs += elapsedSec * 1000;
    }
    
    currentUnix = _anchorUnix;
    if (currentUnix == gState.now.unix) return; // Sem avanço

    DateTime utcDt(currentUnix);
    DateTime localDt = utcToLocal(utcDt);
    _copyToState(localDt);
    gState.now.unix = currentUnix;
    _lastKnownUnix  = currentUnix;
}

DateTime RTClock::_readRtc(bool& ok, bool& lostPower) {
    ok = false;
    if (!isI2cBusReady()) return DateTime(2000, 1, 1, 0, 0, 0);
    static const uint8_t DS3231_ADDR = 0x68;
    static const uint8_t DS3231_STATUSREG = 0x0F;

    Wire.beginTransmission(DS3231_ADDR);
    Wire.write(DS3231_STATUSREG);
    if (Wire.endTransmission() != 0) return DateTime(2000, 1, 1, 0, 0, 0);
    if (Wire.requestFrom(DS3231_ADDR, (size_t)1) != 1) return DateTime(2000, 1, 1, 0, 0, 0);
    int stat = Wire.read();
    if (stat < 0) return DateTime(2000, 1, 1, 0, 0, 0);
    // Bits 6..4 of DS3231 status reg 0x0F are always 0 (and 0x00 on Wokwi DS1307);
    // non-zero (e.g. 0xFF floating bus) indicates a corrupt I2C read, not valid OSF.
    if (((uint8_t)stat & 0x70U) != 0) return DateTime(2000, 1, 1, 0, 0, 0);
    lostPower = ((uint8_t)stat & 0x80U) != 0;

    Wire.beginTransmission(DS3231_ADDR);
    Wire.write((uint8_t)0x00);
    if (Wire.endTransmission() != 0) return DateTime(2000, 1, 1, 0, 0, 0);
    if (Wire.requestFrom(DS3231_ADDR, (size_t)7) != 7) return DateTime(2000, 1, 1, 0, 0, 0);
    uint8_t buf[7];
    for (int i = 0; i < 7; i++) {
        int b = Wire.read();
        if (b < 0) return DateTime(2000, 1, 1, 0, 0, 0);
        buf[i] = (uint8_t)b;
    }

    auto validBcd = [](uint8_t v) -> bool {
        return (v & 0x0FU) <= 9U && (v >> 4) <= 9U;
    };
    auto bcd2bin = [](uint8_t v) -> uint8_t {
        return (uint8_t)(v - 6U * (v >> 4));
    };

    bool hrOk = false;
    uint8_t hour24 = 0;
    if ((buf[2] & 0x80U) == 0) {
        if ((buf[2] & 0x40U) != 0) {
            // 12-hour mode: bit 5 is PM, bits 4..0 are 01..12 BCD
            uint8_t hr12Bcd = buf[2] & 0x1FU;
            if (validBcd(hr12Bcd)) {
                uint8_t hr12 = bcd2bin(hr12Bcd);
                if (hr12 >= 1 && hr12 <= 12) {
                    bool isPm = (buf[2] & 0x20U) != 0;
                    hour24 = (uint8_t)((hr12 % 12U) + (isPm ? 12U : 0U));
                    hrOk = true;
                }
            }
        } else {
            uint8_t hr24Bcd = buf[2] & 0x3FU;
            if (validBcd(hr24Bcd)) {
                hour24 = bcd2bin(hr24Bcd);
                hrOk = (hour24 <= 23U);
            }
        }
    }

    // Reject DS1307 Clock Halt / DS3231 reserved bit 7 in seconds (0x00),
    // DS3231 Century bit 7 in month (0x05), and out-of-range day-of-week (0x03) when !lostPower.
    const bool secBit7Ok = ((buf[0] & 0x80U) == 0);
    const bool dowOk     = (buf[3] >= 1U && buf[3] <= 7U);
    const bool centBitOk = ((buf[5] & 0x80U) == 0);
    const bool bcdOk = hrOk && secBit7Ok && dowOk && centBitOk &&
                       validBcd(buf[0] & 0x7FU) && validBcd(buf[1]) &&
                       validBcd(buf[4]) && validBcd(buf[5] & 0x7FU) && validBcd(buf[6]);
    if (!bcdOk) {
        if (!lostPower) return DateTime(2000, 1, 1, 0, 0, 0);
        ok = true;
        return DateTime(2000, 1, 1, 0, 0, 0);
    }

    const uint16_t yr = (uint16_t)bcd2bin(buf[6]) + 2000U;
    const uint8_t  mo = bcd2bin(buf[5] & 0x7FU);
    const uint8_t  dy = bcd2bin(buf[4]);
    const uint8_t  mi = bcd2bin(buf[1]);
    const uint8_t  sc = bcd2bin(buf[0] & 0x7FU);
    if (lostPower && (mo < 1 || mo > 12 || dy < 1 || dy > 31 || mi > 59 || sc > 59)) {
        ok = true;
        return DateTime(2000, 1, 1, 0, 0, 0);
    }

    ok = true;
    return DateTime(yr, mo, dy, hour24, mi, sc);
}

DateTime RTClock::_adjustAndVerify(const DateTime& utcDt, bool& ok) {
    if (!isI2cBusReady()) {
        ok = false;
        return DateTime(2000, 1, 1, 0, 0, 0);
    }
    static const uint8_t DS3231_ADDR = 0x68;
    static const uint8_t DS3231_TIME_REG = 0x00;
    static const uint8_t DS3231_CTRL_REG = 0x0E;
    static const uint8_t DS3231_STAT_REG = 0x0F;
    auto bin2bcd = [](uint8_t v) -> uint8_t {
        return (uint8_t)(v + 6U * (v / 10U));
    };

    const uint8_t dow = (uint8_t)((utcDt.dayOfTheWeek() == 0) ? 7U : utcDt.dayOfTheWeek());
    const uint8_t yr2 = (uint8_t)((utcDt.year() >= 2000U) ? ((utcDt.year() - 2000U) % 100U) : 0U);

    // 1. Write BCD calendar/time registers 0x00..0x06 with checked I2C error handling
    Wire.beginTransmission(DS3231_ADDR);
    Wire.write(DS3231_TIME_REG);
    Wire.write(bin2bcd(utcDt.second()));
    Wire.write(bin2bcd(utcDt.minute()));
    Wire.write(bin2bcd(utcDt.hour()));
    Wire.write(bin2bcd(dow));
    Wire.write(bin2bcd(utcDt.day()));
    Wire.write(bin2bcd(utcDt.month()));
    Wire.write(bin2bcd(yr2));
    if (Wire.endTransmission() != 0) {
        ok = false;
        return DateTime(2000, 1, 1, 0, 0, 0);
    }

    // 2. Verify Control Register 0x0E (/EOSC bit 7) and Status Register 0x0F (OSF bit 7)
    //    with checked read-modify-write so oscillator runs on VBAT and OSF clears cleanly.
    if (!_clearDs3231Bit(DS3231_ADDR, DS3231_CTRL_REG, 0x80U) ||
        !_clearDs3231Bit(DS3231_ADDR, DS3231_STAT_REG, 0x80U)) {
        ok = false;
        return DateTime(2000, 1, 1, 0, 0, 0);
    }

    bool readOk = false;
    bool checkLost = false;
    DateTime checkDt = _readRtc(readOk, checkLost);
    if (!readOk || checkLost || !_isValidDateTime(checkDt)) {
        ok = false;
        return checkDt;
    }
    int64_t diff = (int64_t)checkDt.unixtime() - (int64_t)utcDt.unixtime();
    if (diff < -2 || diff > 2) {
        ok = false;
        return checkDt;
    }
    ok = true;
    return checkDt;
}

// ─────────────────────────────────────────────────────────
SystemTime RTClock::toSystemTime(const DateTime& localDt, uint32_t utcUnix) {
    SystemTime st = {};
    st.year  = localDt.year();
    st.month = localDt.month();
    st.day   = localDt.day();
    st.hour  = localDt.hour();
    st.min   = localDt.minute();
    st.sec   = localDt.second();
    st.dow   = localDt.dayOfTheWeek();
    st.unix  = utcUnix;
    return st;
}

uint32_t RTClock::localDay1970(uint16_t year, uint8_t month, uint8_t day) {
    return DateTime(year, month, day, 0, 0, 0).unixtime() / 86400UL;
}

uint32_t RTClock::localDay1970(const DateTime& localDt) {
    return localDay1970(localDt.year(), localDt.month(), localDt.day());
}

void RTClock::_copyToState(const DateTime& dt) {
    gState.now = toSystemTime(dt, gState.now.unix);
}

bool RTClock::_isValidDateTime(const DateTime& dt) {
    uint16_t y  = dt.year();
    uint8_t  m  = dt.month();
    uint8_t  d  = dt.day();
    uint8_t  hh = dt.hour();
    uint8_t  mm = dt.minute();
    uint8_t  ss = dt.second();
    if (y < DATE_YEAR_MIN || y > DATE_YEAR_MAX) return false;
    uint8_t maxD = daysInMonth(y, m);
    if (maxD == 0 || d < 1 || d > maxD) return false;
    if (hh > 23 || mm > 59 || ss > 59) return false;
    return true;
}

// Retorna true se a hora (UTC) cai no período de horário de verão europeu
bool RTClock::_isEU_DST(const DateTime& dt) {
    uint8_t m = dt.month();
    if (m > 3 && m < 10) return true;
    if (m < 3 || m > 10) return false;
    
    // Calcular o último domingo do mês (março ou outubro)
    uint8_t ls = 31 - DateTime(dt.year(), m, 31, 0, 0, 0).dayOfTheWeek();
    
    if (m == 3) {
        // DST começa no último domingo de março à 01:00 UTC
        if (dt.day() > ls || (dt.day() == ls && dt.hour() >= 1)) return true;
    } else {
        // DST termina no último domingo de outubro à 01:00 UTC
        if (dt.day() < ls || (dt.day() == ls && dt.hour() < 1)) return true;
    }
    return false;
}

DateTime RTClock::utcToLocal(const DateTime& utcDt) {
    int64_t localSigned = (int64_t)utcDt.unixtime() + (int64_t)TIMEZONE_OFFSET * 3600LL;
    if (gState.auto_dst && _isEU_DST(utcDt)) {
        localSigned += 3600LL;
    }
    uint32_t localUnix = (localSigned > (int64_t)SECONDS_FROM_1970_TO_2000)
        ? (uint32_t)localSigned : (uint32_t)SECONDS_FROM_1970_TO_2000;
    return DateTime(localUnix);
}

DateTime RTClock::localToUtc(const DateTime& localDt, uint32_t afterUtc) {
    int64_t stdSigned = (int64_t)localDt.unixtime() - (int64_t)TIMEZONE_OFFSET * 3600LL;
    uint32_t stdUtcUnix = (stdSigned > (int64_t)SECONDS_FROM_1970_TO_2000)
        ? (uint32_t)stdSigned : (uint32_t)SECONDS_FROM_1970_TO_2000;
    if (!gState.auto_dst) {
        return DateTime(stdUtcUnix);
    }

    uint32_t dstUtcUnix = (stdUtcUnix >= (uint32_t)SECONDS_FROM_1970_TO_2000 + 3600UL)
        ? (stdUtcUnix - 3600UL) : (uint32_t)SECONDS_FROM_1970_TO_2000;
    bool dstAtDst = _isEU_DST(DateTime(dstUtcUnix));
    bool dstAtStd = _isEU_DST(DateTime(stdUtcUnix));

    if (dstAtDst && dstAtStd) {
        return DateTime(dstUtcUnix);
    }
    if (!dstAtDst && !dstAtStd) {
        return DateTime(stdUtcUnix);
    }
    if (dstAtDst && !dstAtStd) {
        // Ambiguous October fall-back hour (occurs twice: first at dstUtcUnix, then at stdUtcUnix).
        if (afterUtc > 0 && dstUtcUnix <= afterUtc) {
            return DateTime(stdUtcUnix);
        }
        return DateTime(dstUtcUnix);
    }
    // Spring-forward gap (!dstAtDst && dstAtStd): map into valid post-transition UTC.
    return DateTime(stdUtcUnix);
}
