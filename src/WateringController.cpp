#include "i18n_serial.h"
#include "WateringController.h"
#include "Scheduler.h"
#include "Storage.h"
#include "RTClock.h"
#include <string.h>
#include <driver/gpio.h>
#include <RTClib.h>
#include "log.h"

static_assert(ZONE_TEST_DURATION_S > 0 && ZONE_TEST_DURATION_S <= 1200,
              "ZONE_TEST_DURATION_S must stay within 1..1200 s");

const uint8_t WateringController::_relayPins[NUM_ZONES] = {
    PIN_RELAY_1, PIN_RELAY_2, PIN_RELAY_3, PIN_RELAY_4
};

WateringController wateringCtrl;

// ─────────────────────────────────────────────────────────
WateringController::WateringController()
    : _queueLen(0), _queuePos(0),
      _phase(Phase::IDLE),
      _cycleStartValid(false), _recoveryClearPending(false), _recoverySaveDirty(false),
      _recoveryClearRetries(0), _recoveryRetryCount(0), _zoneIdx(0),
      _zoneStartMs(0), _zoneDurationMs(0), _waitStartMs(0), _relayWaitStartMs(0),
      _lastPinRefreshMs(0), _lastRecoveryClearRetryMs(0), _lastRecoverySaveFailMs(0),
      _runTrigger(WaterTrigger::MANUAL),
      _checkpointedMin(0)
{
    memset(_zoneDurMin, 0, sizeof(_zoneDurMin));
    _cycleStart = {};
}

uint32_t WateringController::_clearRetryBackoffMs(uint8_t attempts) {
    return nvsRetryBackoffMs(attempts);
}

static bool _validateRecoveryState(const RecoveryState& rs, bool quiet = false) {
    (void)quiet;
    const bool validTrigger = (rs.trigger == WaterTrigger::AUTO ||
                               rs.trigger == WaterTrigger::MANUAL ||
                               rs.trigger == WaterTrigger::CUSTOM);
    if (rs.queueLen == 0 || rs.queueLen > NUM_ZONES ||
        rs.queuePos >= rs.queueLen || !validTrigger) {
        if (!quiet) LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_REC_STATE_INV);
        return false;
    }
    uint8_t seenZonesMask = 0;
    for (uint8_t i = 0; i < rs.queueLen; i++) {
        uint8_t z = rs.queue[i].zone_idx;
        uint32_t durMs = rs.queue[i].duration_ms;
        if (z >= NUM_ZONES || (seenZonesMask & (1U << z)) != 0 ||
            durMs < 60000UL || durMs > (uint32_t)ZONE_MAX_DUR_MIN * 60000UL) {
            if (!quiet) LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_REC_ZONE_INV);
            return false;
        }
        seenZonesMask |= (uint8_t)(1U << z);
    }
    for (uint8_t z = 0; z < NUM_ZONES; z++) {
        if (rs.zone_dur_min[z] > ZONE_MAX_DUR_MIN) {
            if (!quiet) LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_REC_DUR_INV);
            return false;
        }
    }
    return true;
}

static bool _hasRecordedZoneDur(const RecoveryState& rec) {
    for (uint8_t z = 0; z < NUM_ZONES; z++) {
        if (rec.zone_dur_min[z] > 0) return true;
    }
    return false;
}

static bool _isSubsumedByLatestHistory(const RecoveryState& rec, bool requireManualGuard = false) {
    if (rec.trigger == WaterTrigger::TEST) return false;
    if (rec.start_unix_time < UNIX_MIN_VALID || rec.start_unix_time > UNIX_MAX_VALID) return false;
    DateTime startDT = RTClock::utcToLocal(DateTime(rec.start_unix_time));
    if (startDT.year() < DATE_YEAR_MIN - 1 || startDT.year() > DATE_YEAR_MAX + 1) return false;
    HistoryEntry last = {};
    if (history.readLast(1, &last) != 1) return false;
    if (last.year != startDT.year() ||
        last.month != startDT.month() ||
        last.day != startDT.day() ||
        last.hour != startDT.hour() ||
        last.min != startDT.minute() ||
        last.trigger != rec.trigger) {
        return false;
    }
    uint16_t lastTotalMin = 0;
    for (uint8_t z = 0; z < NUM_ZONES; z++) {
        if (last.zone_dur[z] < rec.zone_dur_min[z]) {
            return false;
        }
        lastTotalMin += last.zone_dur[z];
    }
    // For MANUAL/CUSTOM runs, guard against falsely suppressing a back-to-back manual run
    // started in the same calendar minute HH:MM, or a Pass-2 run on EU DST fall-back night
    // whose local HH:MM collides with a prior Pass-1 run 60 min earlier.
    if (requireManualGuard && rec.trigger != WaterTrigger::AUTO && !_hasRecordedZoneDur(rec)) {
        if (lastTotalMin < 2U && (rec.start_unix_time % 60UL) >= 30UL) {
            return false;
        }
        if (gState.auto_dst) {
            const DateTime localMin(startDT.year(), startDT.month(), startDT.day(),
                                    startDT.hour(), startDT.minute(), 0);
            const uint32_t pass1Utc = RTClock::localToUtc(localMin).unixtime();
            const uint32_t startMinUtc = rec.start_unix_time - (rec.start_unix_time % 60UL);
            if (startMinUtc != pass1Utc && startMinUtc == pass1Utc + 3600UL) {
                return false;
            }
        }
    }
    return true;
}

static void _recordPartialRecovery(const RecoveryState& rec) {
    // rec.start_unix_time was persisted only while _cycleStartValid == true;
    // preserve genuine pre-blackout watering minutes even if RTC failed on reboot.
    if (rec.trigger == WaterTrigger::TEST) return;
    if (rec.start_unix_time < UNIX_MIN_VALID || rec.start_unix_time > UNIX_MAX_VALID) return;
    if (!_hasRecordedZoneDur(rec)) return;
    DateTime startDT = RTClock::utcToLocal(DateTime(rec.start_unix_time));
    if (startDT.year() < DATE_YEAR_MIN - 1 || startDT.year() > DATE_YEAR_MAX + 1) return;
    if (_isSubsumedByLatestHistory(rec)) return;

    HistoryEntry entry = {};
    entry.year    = startDT.year();
    entry.month   = startDT.month();
    entry.day     = startDT.day();
    entry.hour    = startDT.hour();
    entry.min     = startDT.minute();
    entry.trigger = rec.trigger;
    memcpy(entry.zone_dur, rec.zone_dur_min, sizeof(entry.zone_dur));
    history.record(entry, false);
}

// Filter remaining AUTO recovery queue entries against current gState.zones so
// zones disabled or shortened by the user before reboot are respected on recovery.
// Returns false when no remaining enabled zones survive.
static bool _filterAutoRecoveryQueue(RecoveryState& rs) {
    if (rs.trigger != WaterTrigger::AUTO) return true;
    uint8_t outLen = rs.queuePos;
    for (uint8_t i = rs.queuePos; i < rs.queueLen; i++) {
        const uint8_t z = rs.queue[i].zone_idx;
        if (z < NUM_ZONES && gState.zones[z].enabled && gState.zones[z].duration_min > 0) {
            const uint8_t cfgDurMin = (gState.zones[z].duration_min <= ZONE_MAX_DUR_MIN)
                ? gState.zones[z].duration_min : ZONE_MAX_DUR_MIN;
            const uint8_t alreadyRanMin = (i == rs.queuePos) ? rs.zone_dur_min[z] : 0U;
            if (alreadyRanMin >= cfgDurMin) {
                continue; // Active zone already met or exceeded reduced configured duration
            }
            const uint32_t maxRemMs = (uint32_t)(cfgDurMin - alreadyRanMin) * 60000UL;
            RecoveryState::QueueEntry entry = rs.queue[i];
            if (entry.duration_ms > maxRemMs) {
                entry.duration_ms = maxRemMs;
            }
            rs.queue[outLen++] = entry;
        }
    }
    rs.queueLen = outLen;
    return rs.queuePos < rs.queueLen;
}

// Suppress only the aborted AUTO cycle's own slot (and its EU DST Pass-2 repeat via
// blockDstPass2=true) without suppressing any newer missed slots after rs.start_unix_time.
static void _suppressAbortedAutoRecoverySlot(const RecoveryState& rs) {
    if (rs.trigger != WaterTrigger::AUTO || !gState.rtc_valid) return;
    if (gState.now.unix < UNIX_MIN_VALID || gState.now.unix > UNIX_MAX_VALID) return;
    if (rs.start_unix_time < UNIX_MIN_VALID || rs.start_unix_time > UNIX_MAX_VALID) return;
    if (rs.start_unix_time > gState.now.unix) return;
    const uint32_t supUntil = (rs.start_unix_time <= UNIX_MAX_VALID - 60UL)
        ? (rs.start_unix_time + 60UL) : UNIX_MAX_VALID;
    scheduler.markSlotsSuppressedUntil(gState.now.unix, supUntil, true);
}

static uint32_t _computeRemainingRecoverySec(const RecoveryState& rs) {
    uint64_t remaining_ms = 0;
    const uint8_t remainingZones = (uint8_t)(rs.queueLen - rs.queuePos);
    for (uint8_t i = rs.queuePos; i < rs.queueLen; i++) {
        remaining_ms += (uint64_t)rs.queue[i].duration_ms;
    }
    if (remainingZones > 0) {
        const uint8_t waits = (uint8_t)((remainingZones - 1U) + (rs.queuePos > 0 ? 1U : 0U));
        remaining_ms += (uint64_t)waits * (uint64_t)ZONE_WAIT_DELAY_MS;
        remaining_ms += (uint64_t)remainingZones * (uint64_t)RELAY_DEADTIME_MS;
    }
    uint32_t remaining_sec = (uint32_t)((remaining_ms + 999ULL) / 1000ULL);
    const uint32_t max_cycle_sec = (uint32_t)NUM_ZONES * (uint32_t)ZONE_MAX_DUR_MIN * 60UL;
    return (remaining_sec > max_cycle_sec) ? max_cycle_sec : remaining_sec;
}

void WateringController::begin() {
    // Defense-in-depth hardware safety: guarantee all relay pins are OUTPUT and OFF
    for (int i = 0; i < NUM_ZONES; i++) {
        gpio_set_level((gpio_num_t)_relayPins[i], RELAY_OFF);
        pinMode(_relayPins[i], OUTPUT);
        digitalWrite(_relayPins[i], RELAY_OFF);
    }
    _queueLen = 0;
    _queuePos = 0;
    _phase = Phase::IDLE;
    _cycleStartValid = false;
    _recoveryClearPending = false;
    _recoverySaveDirty = false;
    _recoveryClearRetries = 0;
    _recoveryRetryCount = 0;
    _checkpointedMin = 0;
    _zoneIdx = 0;
    _zoneStartMs = 0;
    _zoneDurationMs = 0;
    _waitStartMs = 0;
    _relayWaitStartMs = 0;
    _lastPinRefreshMs = millis();
    _lastRecoveryClearRetryMs = 0;
    _lastRecoverySaveFailMs = 0;
    _runTrigger = WaterTrigger::MANUAL;
    memset(_zoneDurMin, 0, sizeof(_zoneDurMin));
    _cycleStart = {};
    _syncState();

    _tryRecoverInterruptedCycle();
}

void WateringController::_tryRecoverInterruptedCycle() {
    RecoveryState rs;
    if (!storage.loadRecoveryState(rs) || !rs.active) {
        return;
    }
    if (!_validateRecoveryState(rs)) {
        _clearRecoveryState();
        return;
    }

    // If a completed/stopped cycle already reached history but its NVS recovery clear failed
    // before reboot, do not re-energize valves or append a duplicate history entry.
    if (_isSubsumedByLatestHistory(rs, true)) {
        _clearRecoveryState();
        return;
    }

    if (rs.retry_count >= MAX_RECOVERY_RETRIES) {
        LOG_E(TXT_LOG_TAG_WATER, TXT_LOG_REC_MAX_RETRY, (unsigned)rs.retry_count);
        _suppressAbortedAutoRecoverySlot(rs);
        _recordPartialRecovery(rs);
        _clearRecoveryState();
        return;
    }

    LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_INT_FOUND_INFO,
          serialTriggerName(rs.trigger),
          (unsigned)rs.queue[rs.queuePos].zone_idx + 1U);
    if (!gState.rtc_valid) {
        LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_RTC_INVALID_RESUME);
    } else if (storage.configLoadFailed() || !gState.setup_done) {
        LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_REC_SKIP_CFG);
    } else if (gState.suspended && rs.trigger == WaterTrigger::AUTO) {
        LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_REC_SKIP_SUSP);
    } else if (gState.mode == AppMode::DESATIVADO && rs.trigger == WaterTrigger::AUTO) {
        LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_REC_SKIP_DISABLED);
    } else if (!_filterAutoRecoveryQueue(rs)) {
        LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_NO_ZONES);
        _suppressAbortedAutoRecoverySlot(rs);
    } else if (rs.start_unix_time >= UNIX_MIN_VALID && rs.start_unix_time <= UNIX_MAX_VALID) {
        const uint32_t remaining_sec = _computeRemainingRecoverySec(rs);
        if (!scheduler.isCycleExpired(rs.start_unix_time, gState.now, remaining_sec)) {
            // Persistir incremento de tentativas ANTES de energizar reles (evita loop de brownout)
            rs.retry_count++;
            if (storage.saveRecoveryState(rs)) {
                _recoveryRetryCount = rs.retry_count;
                _cycleStartValid = true;
                _runTrigger = rs.trigger;
                _queueLen = rs.queueLen;
                for (uint8_t i = 0; i < _queueLen; i++) {
                    _queue[i].zone_idx = rs.queue[i].zone_idx;
                    _queue[i].duration_ms = rs.queue[i].duration_ms;
                }
                _queuePos = rs.queuePos;
                memcpy(_zoneDurMin, rs.zone_dur_min, sizeof(_zoneDurMin));

                DateTime utcDT(rs.start_unix_time);
                _cycleStart = RTClock::toSystemTime(RTClock::utcToLocal(utcDT), utcDT.unixtime());

                _zoneIdx = _queue[_queuePos].zone_idx;
                LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_RESUME_ZONE,
                      (unsigned)_zoneIdx + 1U,
                      (_zoneIdx < NUM_ZONES) ? gState.zones[_zoneIdx].name : "-");
                if (_queuePos > 0) {
                    _phase = Phase::INTER_ZONE_WAIT;
                    _waitStartMs = millis();
                    _syncState();
                } else {
                    _startNextZone();
                }
                return;
            }
            LOG_E(TXT_LOG_TAG_WATER, TXT_LOG_REC_SKIP_NVS);
            _suppressAbortedAutoRecoverySlot(rs);
        } else {
            // If an interrupted AUTO cycle is expired (e.g. DST fall-back Pass 1 colliding
            // with Pass 2's 2 h safety gap when KEY_SCHED_TR is empty), suppress Pass 1/Pass 2
            // without blocking newer missed slots that elapsed after rs.start_unix_time.
            _suppressAbortedAutoRecoverySlot(rs);
        }
    }
    // Se chegou aqui, nao e valido retomar: preservar minutos ja regados no historico e limpar NVS
    _recordPartialRecovery(rs);
    _clearRecoveryState();
}

// ─────────────────────────────────────────────────────────
// Start commands
// ─────────────────────────────────────────────────────────

bool WateringController::startGeneral(WaterTrigger trigger) {
    if (isActive()) {
        LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_ALREADY_ACTIVE);
        return false;
    }

    QueueEntry candidate[NUM_ZONES];
    uint8_t candidateLen = 0;
#if LOG_LEVEL >= LVL_INFO
    uint32_t totalMin = 0;
#endif

    for (int i = 0; i < NUM_ZONES; i++) {
        uint8_t durMin = (gState.zones[i].duration_min <= ZONE_MAX_DUR_MIN)
            ? gState.zones[i].duration_min : ZONE_MAX_DUR_MIN;
        if (gState.zones[i].enabled && durMin > 0) {
            candidate[candidateLen++] = { (uint8_t)i, (uint32_t)durMin * 60000U };
#if LOG_LEVEL >= LVL_INFO
            totalMin += durMin;
#endif
        }
    }
    if (candidateLen == 0) {
        LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_NO_ZONES);
        return false;
    }

    _activateQueue(candidate, candidateLen, trigger);

    LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_START_GEN,
          serialTriggerName(trigger), (unsigned)_queueLen, (unsigned long)totalMin);
    _startNextZone();
    return true;
}

bool WateringController::startCustom(const bool zones[NUM_ZONES],
                                     uint8_t dur_min) {
    if (dur_min == 0 || dur_min > ZONE_MAX_DUR_MIN) {
        LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_INV_DUR, (unsigned)dur_min);
        return false;
    }
    if (!zones) {
        LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_NO_ZONES);
        return false;
    }
    if (isActive()) {
        LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_ALREADY_ACTIVE);
        return false;
    }
    uint32_t dur_ms = (uint32_t)dur_min * 60000UL;
    if (_buildQueue(zones, dur_ms, WaterTrigger::CUSTOM)) {
#if LOG_LEVEL >= LVL_INFO
        char zList[32] = "";
        size_t pos = 0;
        bool first = true;
        for (int i = 0; i < NUM_ZONES; i++) {
            if (zones[i]) {
                int n = snprintf(zList + pos, sizeof(zList) - pos, "%s%d",
                                 first ? "" : ", ", i + 1);
                if (n > 0 && pos + (size_t)n < sizeof(zList)) pos += (size_t)n;
                first = false;
            }
        }
        LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_START_CUSTOM, zList, (unsigned)dur_min);
#endif
        _startNextZone();
        return true;
    } else {
        LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_NO_ZONES);
        return false;
    }
}

bool WateringController::startTest(int8_t zone_idx) {
    if (zone_idx < -1 || zone_idx >= NUM_ZONES) {
        LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_ZONE_OOB,
              (zone_idx >= 0) ? ((unsigned)zone_idx + 1U) : 0U,
              (unsigned)NUM_ZONES);
        return false;
    }
    if (isActive()) {
        LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_ALREADY_ACTIVE);
        return false;
    }
    uint32_t dur_ms = (uint32_t)ZONE_TEST_DURATION_S * 1000UL;
    bool zones[NUM_ZONES];
    if (zone_idx < 0)
        for (int i = 0; i < NUM_ZONES; i++) zones[i] = true;
    else
        for (int i = 0; i < NUM_ZONES; i++) zones[i] = (i == (int)zone_idx);

    if (_buildQueue(zones, dur_ms, WaterTrigger::TEST)) {
        if (zone_idx < 0) {
            LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_START_TEST_ALL,
                  NUM_ZONES, (unsigned long)ZONE_TEST_DURATION_S);
        } else if ((int)zone_idx < NUM_ZONES) {
            LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_START_TEST_ONE,
                  (int)zone_idx + 1, gState.zones[(int)zone_idx].name,
                  (unsigned long)ZONE_TEST_DURATION_S);
        }
        _startNextZone();
        return true;
    }
    return false;
}

void WateringController::stop() {
    if (isActive()) {
        _deactivateAll();
        if (_phase == Phase::WATERING && _zoneIdx < NUM_ZONES) {
            uint32_t elapsed = millis() - _zoneStartMs;
            // Se correu menos de 30s, registar 0 min (evita "1 min" para interrupcoes imediatas)
            uint8_t ran_min = 0;
            if (elapsed >= 30000UL) {
                const uint32_t effMs = _effectiveZoneDurationMs();
                uint32_t raw_min = (uint32_t)(((uint64_t)elapsed + 30000ULL) / 60000ULL);
                uint32_t max_min = (effMs >= 60000UL) ? (effMs / 60000UL) : 255UL;
                if (raw_min > max_min) raw_min = max_min;
                ran_min = (raw_min > 255UL) ? 255 : (uint8_t)raw_min;
            }
            const uint8_t prevZoneMin = (_runTrigger != WaterTrigger::TEST) ? _zoneDurMin[_zoneIdx] : 0;
            if (_runTrigger != WaterTrigger::TEST) {
                uint16_t total_min = (uint16_t)prevZoneMin + (uint16_t)ran_min;
                _zoneDurMin[_zoneIdx] = (total_min > ZONE_MAX_DUR_MIN) ? ZONE_MAX_DUR_MIN : (uint8_t)total_min;
            }
            if (elapsed < 60000UL && prevZoneMin == 0) {
                LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_ZONE_DEACTIVATED_INT_SEC,
                      (int)_zoneIdx + 1,
                      gState.zones[_zoneIdx].name,
                      (unsigned long)(elapsed / 1000UL));
            } else {
#if LOG_LEVEL >= LVL_INFO
                uint8_t loggedMin = (_runTrigger != WaterTrigger::TEST)
                    ? _zoneDurMin[_zoneIdx] : ran_min;
                LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_ZONE_DEACTIVATED_INT,
                      (int)_zoneIdx + 1,
                      gState.zones[_zoneIdx].name,
                      (unsigned)loggedMin);
#endif
            }
        } else if ((_phase == Phase::INTER_ZONE_WAIT || _queuePos > 0) && _zoneIdx < NUM_ZONES) {
            // Avoid reporting a transition between zones if stopped during initial dead-time
            LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_STOP_DURING_WAIT,
                  (int)_zoneIdx + 1,
                  gState.zones[_zoneIdx].name);
        }
        _phase = Phase::IDLE;
        _recoverySaveDirty = false;
        _recoveryRetryCount = 0;
        _checkpointedMin = 0;
        _queueLen = 0;
        _queuePos = 0;
        _syncState();
        LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_WATER_INT);

        scheduler.onWateringStopped();
        _finishCycle();
    } else {
        _queueLen = 0;
        _queuePos = 0;
        _syncState();
    }
}

void WateringController::deenergizeRelays() {
    _deactivateAll();
}

void WateringController::checkpointBeforeReboot() {
    if (!isActive() || _runTrigger == WaterTrigger::TEST || !_cycleStartValid) {
        return;
    }
    if (_phase == Phase::WATERING) {
        const uint32_t effectiveDurationMs = _effectiveZoneDurationMs();
        const uint32_t elapsed = millis() - _zoneStartMs;
        const uint32_t totalZoneMin = effectiveDurationMs / 60000UL;
        const uint32_t elapsedMin = elapsed / 60000UL;
        if (elapsed < effectiveDurationMs && totalZoneMin > elapsedMin &&
            (elapsedMin > _checkpointedMin || _recoverySaveDirty)) {
            const uint8_t prevCheckpointed = _checkpointedMin;
            const uint32_t prevDurMs = (_queuePos < _queueLen) ? _queue[_queuePos].duration_ms : 0UL;
            if (elapsedMin > _checkpointedMin) {
                _checkpointedMin = (uint8_t)elapsedMin;
                if (_queuePos < _queueLen) {
                    _queue[_queuePos].duration_ms = (totalZoneMin - elapsedMin) * 60000UL;
                }
            }
            if (!_saveRecoveryState(true)) {
                _checkpointedMin = prevCheckpointed;
                if (_queuePos < _queueLen) {
                    _queue[_queuePos].duration_ms = prevDurMs;
                }
            }
        }
    } else if (_recoverySaveDirty) {
        _saveRecoveryState(true);
    }
}

void WateringController::flushPendingRecoveryClear() {
    if (_recoveryClearPending && !_activeOwnsRecovery()) {
        _clearRecoveryState(true);
    }
}

bool WateringController::willResumeAfterReboot() {
    if (!isActive() || _runTrigger == WaterTrigger::TEST) return false;
    if (!gState.rtc_valid || !rtclock.isPresent() || !gState.setup_done || storage.configLoadFailed()) return false;
    RecoveryState rs = {};
    if (!storage.loadRecoveryState(rs) || !rs.active) return false;
    if (!_validateRecoveryState(rs, true)) return false;
    if (rs.trigger == WaterTrigger::AUTO &&
        (gState.mode == AppMode::DESATIVADO || gState.suspended)) {
        return false;
    }
    if (!_filterAutoRecoveryQueue(rs)) return false;
    if (_isSubsumedByLatestHistory(rs, true)) {
        return false;
    }
    if (rs.retry_count >= MAX_RECOVERY_RETRIES) return false;
    if (rs.start_unix_time < UNIX_MIN_VALID || rs.start_unix_time > UNIX_MAX_VALID) return false;
    const uint32_t remaining_sec = _computeRemainingRecoverySec(rs);
    return !scheduler.isCycleExpired(rs.start_unix_time, gState.now, remaining_sec, true);
}

// ─────────────────────────────────────────────────────────
// update()
// ─────────────────────────────────────────────────────────
void WateringController::_stepInterZoneWait(uint32_t nowMs) {
    uint32_t waitElapsed = nowMs - _waitStartMs;
    if (waitElapsed >= ZONE_WAIT_DELAY_MS) {
        _startNextZone();
        return;
    }
    uint32_t remMs = ZONE_WAIT_DELAY_MS - waitElapsed;
    gState.watering.remaining_sec = (uint16_t)((remMs + 999UL) / 1000UL);
    if (nowMs - _lastPinRefreshMs >= 1000UL) {
        _lastPinRefreshMs = nowMs;
        _deactivateAll();
    }
}

void WateringController::_stepRelayDeadTime(uint32_t nowMs) {
    if (nowMs - _relayWaitStartMs < RELAY_DEADTIME_MS) return;
    if (_zoneIdx >= NUM_ZONES) {
        LOG_E(TXT_LOG_TAG_WATER, TXT_LOG_ZONE_OOB,
              (unsigned)_zoneIdx + 1U, (unsigned)NUM_ZONES);
        stop();
        return;
    }
    _phase = Phase::WATERING;
    digitalWrite(_relayPins[_zoneIdx], RELAY_ON);
    _zoneStartMs = millis();
    _lastPinRefreshMs = _zoneStartMs;
    gState.watering.progress_pct = 0;
    _syncState();
    const uint32_t startDurMs = _effectiveZoneDurationMs();
    if (startDurMs % 60000UL == 0) {
        LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_ZONE_ACTIVE_MIN,
              (int)_zoneIdx + 1, gState.zones[_zoneIdx].name,
              (unsigned long)(startDurMs / 60000UL));
    } else {
        LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_ZONE_ACTIVE_SEC,
              (int)_zoneIdx + 1, gState.zones[_zoneIdx].name,
              (unsigned long)(startDurMs / 1000UL));
    }
}

void WateringController::_completeActiveZone(uint32_t effectiveDurationMs, bool capExceeded) {
    if (capExceeded) {
        LOG_E(TXT_LOG_TAG_WATER, TXT_LOG_ZONE_MAX_CAP,
              (unsigned)_zoneIdx + 1U, (unsigned long)(_maxZoneMs() / 1000UL));
    }
    uint32_t raw_min = effectiveDurationMs / 60000UL;
    if (raw_min < 1) raw_min = 1;
    uint8_t ran_min = (raw_min > 255) ? 255 : (uint8_t)raw_min;
    if (_runTrigger != WaterTrigger::TEST && _zoneIdx < NUM_ZONES) {
        uint16_t total_min = (uint16_t)_zoneDurMin[_zoneIdx] + (uint16_t)ran_min;
        _zoneDurMin[_zoneIdx] = (total_min > ZONE_MAX_DUR_MIN) ? ZONE_MAX_DUR_MIN : (uint8_t)total_min;
    }
    _checkpointedMin = 0;

    _deactivateAll();
    if (effectiveDurationMs % 60000UL == 0) {
#if LOG_LEVEL >= LVL_INFO
        uint8_t loggedMin = (_runTrigger != WaterTrigger::TEST && _zoneIdx < NUM_ZONES)
            ? _zoneDurMin[_zoneIdx] : ran_min;
        LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_ZONE_DEACTIVATED,
              (int)_zoneIdx + 1,
              (_zoneIdx < NUM_ZONES) ? gState.zones[_zoneIdx].name : "-",
              (unsigned)loggedMin);
#endif
    } else {
        LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_ZONE_DEACTIVATED_SEC,
              (int)_zoneIdx + 1,
              (_zoneIdx < NUM_ZONES) ? gState.zones[_zoneIdx].name : "-",
              (unsigned long)(effectiveDurationMs / 1000UL));
    }
    _queuePos++;

    if (_recoveryRetryCount > 0) {
        _recoveryRetryCount = 0;
        LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_REC_STABLE);
    }

    if (_queuePos < _queueLen) {
        LOG_D(TXT_LOG_TAG_WATER, TXT_LOG_ZONE_DONE_WAIT,
              (int)_zoneIdx + 1, (unsigned long)(ZONE_WAIT_DELAY_MS / 1000UL));
        _phase = Phase::INTER_ZONE_WAIT;
        _waitStartMs = millis();
        _zoneIdx = _queue[_queuePos].zone_idx;
        gState.watering.progress_pct = 0;
        _syncState();
        _saveRecoveryState(true);
    } else {
        _phase = Phase::IDLE;
        _queueLen = 0;
        _syncState();
        LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_CYCLE_DONE);
        _finishCycle();
    }
}

void WateringController::_stepActiveZone(uint32_t nowMs) {
    if (nowMs - _lastPinRefreshMs >= 1000UL) {
        _lastPinRefreshMs = nowMs;
        for (uint8_t i = 0; i < NUM_ZONES; i++) {
            digitalWrite(_relayPins[i], (i == _zoneIdx) ? RELAY_ON : RELAY_OFF);
        }
    }

    const uint32_t maxZoneMs = _maxZoneMs();
    const uint32_t effectiveDurationMs = _effectiveZoneDurationMs();
    const uint32_t elapsed = nowMs - _zoneStartMs;

    if (elapsed < effectiveDurationMs && _runTrigger != WaterTrigger::TEST && _cycleStartValid) {
        uint32_t totalZoneMin = effectiveDurationMs / 60000UL;
        uint32_t elapsedMin = elapsed / 60000UL;
        const bool retryReady = (!_recoverySaveDirty || (nowMs - _lastRecoverySaveFailMs) >= 30000UL);
        if (totalZoneMin > elapsedMin && retryReady &&
            (_recoverySaveDirty || (elapsedMin - _checkpointedMin) >= RECOVERY_CHECKPOINT_MIN)) {
            const uint8_t prevCheckpointed = _checkpointedMin;
            const uint32_t prevDurMs = (_queuePos < _queueLen) ? _queue[_queuePos].duration_ms : 0UL;
            const bool quietRetry = _recoverySaveDirty;
            if (elapsedMin > _checkpointedMin) {
                _checkpointedMin = (uint8_t)elapsedMin;
                if (_queuePos < _queueLen) {
                    _queue[_queuePos].duration_ms = (totalZoneMin - elapsedMin) * 60000UL;
                }
            }
            if (!_saveRecoveryState(true, quietRetry)) {
                _checkpointedMin = prevCheckpointed;
                if (_queuePos < _queueLen) {
                    _queue[_queuePos].duration_ms = prevDurMs;
                }
            }
        }
    }

    if (effectiveDurationMs > 0) {
        uint8_t pct = (uint8_t)min(100ULL, (elapsed * 100ULL) / effectiveDurationMs);
        gState.watering.progress_pct = pct;
        uint32_t remMs = (elapsed < effectiveDurationMs) ? (effectiveDurationMs - elapsed) : 0UL;
        gState.watering.remaining_sec = (uint16_t)((remMs + 999UL) / 1000UL);
    }

    const bool capExceeded = (_zoneDurationMs > maxZoneMs) && (elapsed >= maxZoneMs);
    if (elapsed >= _zoneDurationMs || elapsed >= maxZoneMs) {
        _completeActiveZone(effectiveDurationMs, capExceeded);
    }
}

void WateringController::update() {
    uint32_t nowMs = millis();
    // Retry clearing persisted recovery state with exponential backoff if a previous NVS write
    // failed and the current run (if any) does not own KEY_RECV (idle, TEST, or no-RTC manual).
    if (_recoveryClearPending && !_activeOwnsRecovery() &&
        (nowMs - _lastRecoveryClearRetryMs) >= _clearRetryBackoffMs(_recoveryClearRetries)) {
        _lastRecoveryClearRetryMs = nowMs;
        if (!_clearRecoveryState(true) && _recoveryClearRetries < 255) {
            _recoveryClearRetries++;
        }
        nowMs = millis();
    }
    switch (_phase) {
        case Phase::IDLE:
            // Re-assert idle relay outputs every 1 s against EMI transients
            if (nowMs - _lastPinRefreshMs >= 1000UL) {
                _lastPinRefreshMs = nowMs;
                _deactivateAll();
            }
            break;
        case Phase::INTER_ZONE_WAIT:
            _stepInterZoneWait(nowMs);
            break;
        case Phase::RELAY_DEADTIME:
            _stepRelayDeadTime(nowMs);
            break;
        case Phase::WATERING:
            _stepActiveZone(nowMs);
            break;
    }
}

// ─────────────────────────────────────────────────────────
// Private
// ─────────────────────────────────────────────────────────

uint32_t WateringController::_maxZoneMs() const {
    const uint32_t hardCapMs = (uint32_t)ZONE_MAX_DUR_MIN * 60000UL;
    if (_runTrigger == WaterTrigger::TEST) {
        const uint32_t testCapMs = (uint32_t)ZONE_TEST_DURATION_S * 1000UL;
        return (testCapMs <= hardCapMs) ? testCapMs : hardCapMs;
    }
    return hardCapMs;
}

uint32_t WateringController::_effectiveZoneDurationMs() const {
    const uint32_t maxZoneMs = _maxZoneMs();
    return (_zoneDurationMs <= maxZoneMs) ? _zoneDurationMs : maxZoneMs;
}

void WateringController::_activateQueue(const QueueEntry* candidate,
                                        uint8_t candidateLen,
                                        WaterTrigger trigger) {
    _queueLen = candidateLen;
    for (uint8_t i = 0; i < _queueLen; i++) {
        _queue[i] = candidate[i];
    }

    _runTrigger             = trigger;
    _cycleStart             = gState.now;
    _cycleStartValid        = gState.rtc_valid;
    memset(_zoneDurMin, 0, sizeof(_zoneDurMin));
    _queuePos               = 0;
    _recoveryRetryCount     = 0;
    _checkpointedMin        = 0;

    // Gravacao inicial do recovery state (unica vez por ciclo)
    _saveRecoveryState(true);
}

bool WateringController::_buildQueue(const bool zones[NUM_ZONES],
                                     uint32_t dur_ms,
                                     WaterTrigger trigger) {
    if (isActive() || !zones || dur_ms == 0) return false;
    if (trigger != WaterTrigger::TEST && dur_ms > (uint32_t)ZONE_MAX_DUR_MIN * 60000UL) return false;

    QueueEntry candidate[NUM_ZONES];
    uint8_t candidateLen = 0;
    for (int i = 0; i < NUM_ZONES; i++) {
        if (zones[i]) {
            candidate[candidateLen++] = { (uint8_t)i, dur_ms };
        }
    }
    if (candidateLen == 0) return false;

    _activateQueue(candidate, candidateLen, trigger);
    return true;
}

void WateringController::_startNextZone() {
    _zoneIdx         = _queue[_queuePos].zone_idx;
    _zoneDurationMs  = _queue[_queuePos].duration_ms;
    _checkpointedMin = 0;
    _activateRelay();
    gState.watering.progress_pct = 0;
    _syncState();
}

void WateringController::_finishCycle() {
    bool anyRun = false;
    for (int i = 0; i < NUM_ZONES; i++) {
        if (_zoneDurMin[i] > 0) anyRun = true;
    }

    // Limpar estado de recuperacao na NVS ANTES de escrever no LittleFS (apenas se nao for teste)
    // para que uma falha de energia durante escrita/rotacao lenta nunca reative valvulas ja paradas.
    _saveRecoveryState(false);

    if (anyRun && _runTrigger != WaterTrigger::TEST)
        scheduler.onWateringDone();

    if (!anyRun && _runTrigger != WaterTrigger::TEST) {
        LOG_I(TXT_LOG_TAG_WATER, TXT_LOG_CYCLE_NO_DUR);
    } else if (anyRun) {
        if (!_cycleStartValid) {
            LOG_W(TXT_LOG_TAG_HIST, TXT_LOG_HIST_SKIP_NO_RTC);
        } else {
            HistoryEntry entry = {};
            entry.year    = _cycleStart.year;
            entry.month   = _cycleStart.month;
            entry.day     = _cycleStart.day;
            entry.hour    = _cycleStart.hour;
            entry.min     = _cycleStart.min;
            entry.trigger = _runTrigger;
            memcpy(entry.zone_dur, _zoneDurMin, sizeof(_zoneDurMin));
            history.record(entry);
        }
    }
}

bool WateringController::_clearRecoveryState(bool isRetry) {
    if (isRetry && !storage.isReady()) {
        storage.tryReopen();
    }
    RecoveryState rs = {};
    rs.active = false;
    rs.retry_count = 0;
    if (storage.saveRecoveryState(rs, isRetry)) {
        _recoveryClearPending = false;
        _recoveryClearRetries = 0;
        return true;
    }
    if (!isRetry) {
        _recoveryClearRetries = 0;
    }
    _recoveryClearPending = true;
    _lastRecoveryClearRetryMs = millis();
    return false;
}

bool WateringController::_saveRecoveryState(bool active, bool quietError) {
    if (_runTrigger == WaterTrigger::TEST) return true;
    if (!active) {
        _recoverySaveDirty = false;
        return _clearRecoveryState();
    }
    if (!_cycleStartValid) {
        _recoverySaveDirty = false;
        return false;
    }
    RecoveryState rs = {};
    rs.active = true;
    rs.retry_count = _recoveryRetryCount;
    rs.start_unix_time = _cycleStart.unix;
    rs.queuePos = _queuePos;
    rs.queueLen = _queueLen;
    rs.trigger = _runTrigger;
    for (uint8_t i = 0; i < _queueLen; i++) {
        rs.queue[i].zone_idx = _queue[i].zone_idx;
        rs.queue[i].duration_ms = _queue[i].duration_ms;
    }
    memcpy(rs.zone_dur_min, _zoneDurMin, sizeof(_zoneDurMin));
    if (_zoneIdx < NUM_ZONES && _checkpointedMin > 0) {
        uint16_t accum = (uint16_t)rs.zone_dur_min[_zoneIdx] + (uint16_t)_checkpointedMin;
        rs.zone_dur_min[_zoneIdx] = (accum > ZONE_MAX_DUR_MIN) ? ZONE_MAX_DUR_MIN : (uint8_t)accum;
    }
    if (quietError && !storage.isReady()) {
        storage.tryReopen();
    }
    if (storage.saveRecoveryState(rs, quietError)) {
        _recoveryClearPending = false;
        _recoveryClearRetries = 0;
        _recoverySaveDirty = false;
        return true;
    }
    _recoverySaveDirty = true;
    _lastRecoverySaveFailMs = millis();
    return false;
}

void WateringController::_activateRelay() {
    _deactivateAll();

    _phase = Phase::RELAY_DEADTIME;
    _relayWaitStartMs = millis();
}

void WateringController::_deactivateAll() {
    for (int i = 0; i < NUM_ZONES; i++)
        digitalWrite(_relayPins[i], RELAY_OFF);
}

void WateringController::_syncState() {
    const bool active = isActive();
    gState.watering.active      = active;
    gState.watering.is_waiting  = (_phase == Phase::INTER_ZONE_WAIT);
    gState.watering.zone_idx    = active ? _zoneIdx : 0;
    gState.watering.queue_total = active ? _queueLen : 0;
    gState.watering.queue_step  = (active && _queueLen > 0) ? (uint8_t)(_queuePos + 1U) : 0;
    if (!active) {
        gState.watering.progress_pct  = 0;
        gState.watering.remaining_sec = 0;
    } else if (_phase == Phase::INTER_ZONE_WAIT) {
        gState.watering.remaining_sec = (uint16_t)((ZONE_WAIT_DELAY_MS + 999UL) / 1000UL);
    } else if (_phase == Phase::RELAY_DEADTIME || gState.watering.progress_pct == 0) {
        uint32_t effMs = _effectiveZoneDurationMs();
        gState.watering.remaining_sec = (uint16_t)((effMs + 999UL) / 1000UL);
    }
}
