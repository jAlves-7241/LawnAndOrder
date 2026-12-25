#include "i18n_serial.h"
#include "Scheduler.h"
#include "WateringController.h"
#include "Storage.h"
#include "RTClock.h"
#include <RTClib.h>
#include "log.h"

Scheduler scheduler;

// ─────────────────────────────────────────────────────────
Scheduler::Scheduler()
    : _lastMin(0xFF), _lastSec(0xFF), _lastClockRev(0),
      _lastManualClockRev(0), _catchUpPending(false),
      _collisionCatchUpPending(false), _collisionSlotIdx(0xFF),
      _collisionHour(0), _collisionMin(0),
      _hasSkippedSlot(false), _skippedHour(0), _skippedMin(0),
      _triggersLoaded(false), _prevLocalWallUnix(0)
{
    memset(_lastTriggerUnix, 0, sizeof(_lastTriggerUnix));
    memset(_lastTriggerSlot, 0xFF, sizeof(_lastTriggerSlot));
    memset(_suppressedCatchUpUtc, 0, sizeof(_suppressedCatchUpUtc));
}

void Scheduler::loadTriggers() {
    storage.loadLastTriggers(_lastTriggerUnix, MAX_SLOTS_PER_MODE, _suppressedCatchUpUtc);
    memset(_lastTriggerSlot, 0xFF, sizeof(_lastTriggerSlot));
    if ((uint8_t)gState.mode < (uint8_t)AppMode::_COUNT) {
        const ModeSchedule& sched = MODE_SCHEDULES[(uint8_t)gState.mode];
        for (uint8_t i = 0; i < sched.slot_count && i < MAX_SLOTS_PER_MODE; i++) {
            _lastTriggerSlot[i] = sched.slots[i];
        }
    }
    _triggersLoaded = true;
}

// ─────────────────────────────────────────────────────────
void Scheduler::begin() {
    _lastSec = 0xFF;
    _lastMin = 0xFF;
    _lastClockRev = rtclock.revision();
    _lastManualClockRev = rtclock.manualRevision();
    _prevLocalWallUnix = 0;
    _catchUpPending = gState.setup_done && !gState.suspended && !wateringCtrl.isActive();
    _collisionCatchUpPending = false;
    _collisionSlotIdx = 0xFF;
    _collisionHour = 0;
    _collisionMin = 0;
    _hasSkippedSlot = false;
    _skippedHour = 0;
    _skippedMin = 0;
    if (!_triggersLoaded) {
        loadTriggers();
    }
    if (!gState.rtc_valid) return;
    // Preserve deferred catch-up if we just resumed an interrupted CUSTOM cycle
    // while an automatic slot sits un-triggered within SCHED_CATCHUP_WINDOW_S.
    if (gState.setup_done && !gState.suspended &&
        wateringCtrl.isActive() && wateringCtrl.activeTrigger() == WaterTrigger::CUSTOM &&
        hasEnabledZones()) {
        uint8_t cIdx = 0, cHour = 0, cMin = 0;
        if (_findCatchUpSlot(gState.now, true, cIdx, cHour, cMin) &&
            !_isSlotDup(cIdx, gState.now.unix)) {
            _collisionCatchUpPending = true;
            _collisionSlotIdx = cIdx;
            _collisionHour = cHour;
            _collisionMin  = cMin;
            LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_COLLISION_DEFER,
                  (int)_collisionHour, (int)_collisionMin);
        }
    }
    uint32_t old_ref = gState.custom_ref_day;
    bool hasNext = computeNext(gState.mode, gState.now,
                               gState.next_hour, gState.next_min, nullptr, gState.setup_done);
    if (gState.setup_done && gState.custom_ref_day != old_ref) storage.save();
    if (hasNext) {
        if (gState.suspended) {
            LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_NEXT_WATERING_SUSP,
                  (int)gState.next_hour, (int)gState.next_min,
                  serialModeName(gState.mode));
        } else {
            LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_NEXT_WATERING,
                  (int)gState.next_hour, (int)gState.next_min,
                  serialModeName(gState.mode));
        }
    } else {
        LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_NEXT_WATERING_OFF);
    }
}

void Scheduler::clearLastTriggers() {
    memset(_lastTriggerUnix, 0, sizeof(_lastTriggerUnix));
    memset(_lastTriggerSlot, 0xFF, sizeof(_lastTriggerSlot));
    memset(_suppressedCatchUpUtc, 0, sizeof(_suppressedCatchUpUtc));
    _triggersLoaded = true;
    storage.saveLastTriggers(_lastTriggerUnix, MAX_SLOTS_PER_MODE, _suppressedCatchUpUtc);
}

bool Scheduler::_isSlotDup(uint8_t slotIdx, uint32_t ts) const {
    if (slotIdx >= MAX_SLOTS_PER_MODE) return false;
    const uint32_t last = _lastTriggerUnix[slotIdx];
    if (last == 0) return false;
    const uint32_t diff = (ts >= last) ? (ts - last) : (last - ts);
    return diff < DST_DUP_WINDOW_S;
}

void Scheduler::_ensureTriggersLoaded() {
    if (_triggersLoaded) return;
    bool hasAny = false;
    for (uint8_t i = 0; i < MAX_SLOTS_PER_MODE; i++) {
        if (_lastTriggerUnix[i] != 0 || _suppressedCatchUpUtc[i] != 0) {
            hasAny = true;
            break;
        }
    }
    if (!hasAny) {
        loadTriggers();
    } else {
        _triggersLoaded = true;
    }
}

bool Scheduler::_isDstFallbackPass1(uint32_t effSlotUtc, const DateTime& candDate,
                                    uint8_t hour, uint8_t min, uint32_t* outPass2Utc) {
    if (!gState.auto_dst || effSlotUtc > UNIX_MAX_VALID - 3600UL) return false;
    const uint32_t pass2Utc = effSlotUtc + 3600UL;
    const DateTime pass2Local = RTClock::utcToLocal(DateTime(pass2Utc));
    if (pass2Local.year() == candDate.year() &&
        pass2Local.month() == candDate.month() &&
        pass2Local.day() == candDate.day() &&
        pass2Local.hour() == hour &&
        pass2Local.minute() == min) {
        if (outPass2Utc) *outPass2Utc = pass2Utc;
        return true;
    }
    return false;
}

template <typename Fn>
void Scheduler::_forEachRecentSlot(const ModeSchedule& sched, uint32_t currentDay1970,
                                   uint32_t nowUnix, uint32_t windowSec,
                                   bool skipUnanchoredDailyYesterday, Fn&& fn) {
    const uint32_t afterUtc = (nowUnix > windowSec + 1UL)
        ? (nowUnix - windowSec - 1UL) : 0UL;
    for (int dayOff = 0; dayOff >= -1; dayOff--) {
        if (dayOff < 0 && currentDay1970 == 0) continue;
        if (dayOff < 0 && sched.day_pattern == DayPattern::EVERY_X_DAYS &&
            gState.custom_ref_day == CUSTOM_REF_DAY_UNSET &&
            (skipUnanchoredDailyYesterday || sched.interval_days > 1)) {
            continue;
        }
        const uint32_t candDay = (uint32_t)((int32_t)currentDay1970 + dayOff);
        if (!_dayMatches(sched, candDay, false)) continue;

        const DateTime candDate(candDay * 86400UL);
        for (uint8_t i = 0; i < sched.slot_count && i < MAX_SLOTS_PER_MODE; i++) {
            const ScheduleSlot& sl = sched.slots[i];
            const DateTime slotLocal(candDate.year(), candDate.month(), candDate.day(),
                                     sl.hour, sl.minute, 0);
            bool dstSkipped = false;
            const uint32_t effSlotUtc = _resolveSlotUtc(slotLocal, afterUtc, &dstSkipped);
            if (nowUnix < effSlotUtc || (nowUnix - effSlotUtc) > windowSec) continue;
            fn(i, sl, candDate, effSlotUtc, dstSkipped);
        }
    }
}

void Scheduler::markSlotsSuppressedUntil(uint32_t nowUnix, uint32_t suspendedUntil,
                                         bool blockDstPass2) {
    if (!gState.rtc_valid || suspendedUntil == 0 ||
        nowUnix < UNIX_MIN_VALID || nowUnix > UNIX_MAX_VALID) {
        return;
    }
    if ((uint8_t)gState.mode >= (uint8_t)AppMode::_COUNT) return;
    const ModeSchedule& sched = MODE_SCHEDULES[(uint8_t)gState.mode];
    if (sched.slot_count == 0) return;

    _ensureTriggersLoaded();

    const uint32_t currentDay1970 = RTClock::localDay1970(RTClock::utcToLocal(DateTime(nowUnix)));
    const uint32_t lookback = (RECOVERY_MAX_AGE_S > SCHED_CATCHUP_WINDOW_S)
        ? RECOVERY_MAX_AGE_S : SCHED_CATCHUP_WINDOW_S;

    bool changed = false;
    _forEachRecentSlot(sched, currentDay1970, nowUnix, lookback, false,
        [&](uint8_t i, const ScheduleSlot& sl, const DateTime& candDate,
            uint32_t effSlotUtc, bool /*dstSkipped*/) {
            if ((uint64_t)effSlotUtc + 59ULL >= (uint64_t)suspendedUntil) return;
            uint32_t stampUtc = effSlotUtc;
            // On EU DST fall-back night, an ambiguous slot repeats 3600 s later (Pass 2).
            // If suspension expired before/during Pass 2 (Pass 2 was NOT suppressed), never
            // stamp Pass 1 into _lastTriggerUnix[i] or the 2 h _isSlotDup window will block
            // Pass 2 (whether Pass 2 is upcoming or needs catch-up after an outage).
            uint32_t pass2Utc = 0;
            if (_isDstFallbackPass1(effSlotUtc, candDate, sl.hour, sl.minute, &pass2Utc)) {
                if ((uint64_t)pass2Utc + 59ULL >= (uint64_t)suspendedUntil) {
                    if (blockDstPass2) {
                        // Stamp Pass 1 into _lastTriggerUnix[i] so the 2 h _isSlotDup window
                        // also blocks DST Pass 2 after an exhausted/failed recovery abort.
                        if (_suppressedCatchUpUtc[i] != 0) {
                            _suppressedCatchUpUtc[i] = 0;
                            changed = true;
                        }
                    } else {
                        if (_suppressedCatchUpUtc[i] != effSlotUtc) {
                            _suppressedCatchUpUtc[i] = effSlotUtc;
                            changed = true;
                        }
                        return;
                    }
                } else if (nowUnix >= pass2Utc && (nowUnix - pass2Utc) <= lookback) {
                    stampUtc = pass2Utc;
                }
            }
            if (!_isSlotDup(i, stampUtc)) {
                _lastTriggerUnix[i] = stampUtc;
                _lastTriggerSlot[i] = sl;
                changed = true;
            }
        });
    if (changed) {
        storage.saveLastTriggers(_lastTriggerUnix, MAX_SLOTS_PER_MODE, _suppressedCatchUpUtc);
    }
}

void Scheduler::_stampElapsedWindowSlots(uint32_t nowUnix, uint8_t excludeSlotIdx) {
    if (!gState.rtc_valid || nowUnix < UNIX_MIN_VALID || nowUnix > UNIX_MAX_VALID) return;
    if ((uint8_t)gState.mode >= (uint8_t)AppMode::_COUNT) return;
    const ModeSchedule& sched = MODE_SCHEDULES[(uint8_t)gState.mode];
    if (sched.slot_count <= 1) return;

    const uint32_t currentDay1970 = RTClock::localDay1970(RTClock::utcToLocal(DateTime(nowUnix)));

    bool changed = false;
    _forEachRecentSlot(sched, currentDay1970, nowUnix, SCHED_CATCHUP_WINDOW_S, false,
        [&](uint8_t k, const ScheduleSlot& sl, const DateTime& candDate,
            uint32_t effSlotUtc, bool /*dstSkipped*/) {
            if (k == excludeSlotIdx) return;
            if (_isSlotDup(k, effSlotUtc) || _isSlotDup(k, nowUnix)) return;

            // On EU DST fall-back Pass 1, suppress Pass 1 without blocking upcoming Pass 2.
            uint32_t pass2Utc = 0;
            if (_isDstFallbackPass1(effSlotUtc, candDate, sl.hour, sl.minute, &pass2Utc) &&
                nowUnix < pass2Utc) {
                if (_suppressedCatchUpUtc[k] != effSlotUtc) {
                    _suppressedCatchUpUtc[k] = effSlotUtc;
                    changed = true;
                }
                return;
            }
            _lastTriggerUnix[k] = effSlotUtc;
            _lastTriggerSlot[k] = sl;
            changed = true;
        });
    if (changed) {
        storage.saveLastTriggers(_lastTriggerUnix, MAX_SLOTS_PER_MODE, _suppressedCatchUpUtc);
    }
}

void Scheduler::_stampAbandonedCollisionSlot(uint8_t slotIdx, uint8_t hour, uint8_t min,
                                             uint32_t nowUnix, bool preserveDstPass2) {
    if (slotIdx >= MAX_SLOTS_PER_MODE) return;
    if (!gState.rtc_valid || nowUnix < UNIX_MIN_VALID || nowUnix > UNIX_MAX_VALID) return;

    // Preserve EU DST fall-back Pass 2 when abandoning a Pass-1 TEST/CUSTOM deferred
    // collision (including CUSTOM runs that finish 31..59 min after Pass 1, before Pass 2
    // arrives). Full MANUAL/AUTO collisions pass preserveDstPass2=false so Pass 2 is blocked.
    if (preserveDstPass2 && gState.auto_dst) {
        const uint32_t currentDay1970 = RTClock::localDay1970(RTClock::utcToLocal(DateTime(nowUnix)));
        const uint32_t afterUtc = (nowUnix > 3601UL) ? (nowUnix - 3601UL) : 0UL;
        for (int dayOff = 0; dayOff >= -1; dayOff--) {
            if (dayOff < 0 && currentDay1970 == 0) continue;
            const DateTime candDate((uint32_t)((int32_t)currentDay1970 + dayOff) * 86400UL);
            const DateTime slotLocal(candDate.year(), candDate.month(), candDate.day(), hour, min, 0);
            const uint32_t effSlotUtc = _resolveSlotUtc(slotLocal, afterUtc);
            uint32_t pass2Utc = 0;
            if (nowUnix >= effSlotUtc && (nowUnix - effSlotUtc) < 3600UL &&
                _isDstFallbackPass1(effSlotUtc, candDate, hour, min, &pass2Utc) &&
                nowUnix < pass2Utc) {
                if ((nowUnix - effSlotUtc) <= SCHED_CATCHUP_WINDOW_S) {
                    _suppressedCatchUpUtc[slotIdx] = effSlotUtc;
                    storage.saveLastTriggers(_lastTriggerUnix, MAX_SLOTS_PER_MODE, _suppressedCatchUpUtc);
                }
                return;
            }
        }
    }

    _lastTriggerUnix[slotIdx] = nowUnix;
    _lastTriggerSlot[slotIdx] = { hour, min };
    storage.saveLastTriggers(_lastTriggerUnix, MAX_SLOTS_PER_MODE, _suppressedCatchUpUtc);
}

bool Scheduler::_syncClockRevisions() {
    bool clockChanged = false;
    if (rtclock.revision() != _lastClockRev) {
        _lastClockRev = rtclock.revision();
        clockChanged = true;
    }
    if (rtclock.manualRevision() != _lastManualClockRev) {
        _lastManualClockRev = rtclock.manualRevision();
        if (gState.setup_done) {
            clearLastTriggers();
        } else {
            memset(_lastTriggerUnix, 0, sizeof(_lastTriggerUnix));
            memset(_lastTriggerSlot, 0xFF, sizeof(_lastTriggerSlot));
            memset(_suppressedCatchUpUtc, 0, sizeof(_suppressedCatchUpUtc));
        }
        _catchUpPending = false;
        _collisionCatchUpPending = false;
        _collisionSlotIdx = 0xFF;
        _hasSkippedSlot = false;
        _prevLocalWallUnix = 0;
        clockChanged = true;
    }
    return clockChanged;
}

bool Scheduler::_handleSuspensionExpiry(const SystemTime& t) {
    _catchUpPending = false;
    _collisionCatchUpPending = false;
    _collisionSlotIdx = 0xFF;
    _prevLocalWallUnix = 0;
    if (t.unix < gState.suspended_until) {
        return true; // Still suspended
    }
    const uint32_t expiredAt = gState.suspended_until;
    markSlotsSuppressedUntil(t.unix, expiredAt);
    gState.suspended = false;
    gState.suspended_until = 0;
    _lastMin = 0xFF; // Force schedule evaluation to avoid skip if cleared on same minute
    if (t.unix > expiredAt) {
        // Recover any post-expiry slot missed during transient RTC hotplug or forward jump
        // (including collision deferral if a TEST/CUSTOM run is active when suspension clears).
        _catchUpPending = true;
    }
    storage.save();
    LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_SUSP_EXP);
    return false;
}

bool Scheduler::_checkMinuteSlotTrigger(const SystemTime& t, const ModeSchedule& sched) {
    if (sched.slot_count == 0) return false;
    const uint32_t current_day_1970 = RTClock::localDay1970(t.year, t.month, t.day);
    if (!_dayMatches(sched, current_day_1970)) return false;

    for (uint8_t i = 0; i < sched.slot_count && i < MAX_SLOTS_PER_MODE; i++) {
        if (t.hour != sched.slots[i].hour || t.min != sched.slots[i].minute) continue;
        _catchUpPending = false;
        // DST fall-back & backward-resync guard: if THIS SPECIFIC SLOT fired within
        // DST_DUP_WINDOW_S (2h UTC), this is a duplicate from repeated hour or RTC drift.
        // Same slot on consecutive days is >=23h apart, so symmetric 2h is safe.
        if (_isSlotDup(i, t.unix)) {
            LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_DUP_BLOCK,
                  (int)sched.slots[i].hour, (int)sched.slots[i].minute);
            return false;
        }
        if (!hasEnabledZones()) {
            LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_NO_ZONES);
            return false;
        }
        if (gState.watering.active) {
            _handleSlotCollision(i, sched.slots[i].hour, sched.slots[i].minute, t.unix);
            return false;
        }
        const uint32_t prevTrig = _lastTriggerUnix[i];
        const ScheduleSlot prevSlot = _lastTriggerSlot[i];
        const uint32_t prevSup = _suppressedCatchUpUtc[i];
        _lastTriggerUnix[i] = t.unix;
        _lastTriggerSlot[i] = sched.slots[i];
        _suppressedCatchUpUtc[i] = 0;
        storage.saveLastTriggers(_lastTriggerUnix, MAX_SLOTS_PER_MODE, _suppressedCatchUpUtc);
        if (!wateringCtrl.startGeneral(WaterTrigger::AUTO)) {
            _lastTriggerUnix[i] = prevTrig;
            _lastTriggerSlot[i] = prevSlot;
            _suppressedCatchUpUtc[i] = prevSup;
            storage.saveLastTriggers(_lastTriggerUnix, MAX_SLOTS_PER_MODE, _suppressedCatchUpUtc);
            return false;
        }
        if (_collisionCatchUpPending &&
            (_collisionHour != sched.slots[i].hour || _collisionMin != sched.slots[i].minute)) {
            if (_collisionSlotIdx != i) {
                _stampAbandonedCollisionSlot(_collisionSlotIdx, _collisionHour, _collisionMin, t.unix);
            }
            LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_COLLISION_SKIP,
                  (int)_collisionHour, (int)_collisionMin);
        }
        _stampElapsedWindowSlots(t.unix, i);
        _collisionCatchUpPending = false;
        _collisionSlotIdx = 0xFF;
        _hasSkippedSlot = false;
        computeNext(gState.mode, t, gState.next_hour, gState.next_min, nullptr, false);
        LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_AUTO_START,
              (int)t.hour, (int)t.min);
        return true;
    }
    return false;
}

void Scheduler::_handlePendingCatchUp(const SystemTime& t, const ModeSchedule& sched) {
    _catchUpPending = false;
    if (sched.slot_count == 0) return;
    if (!gState.watering.active) {
        _tryCatchUp(t);
        return;
    }
    uint8_t cIdx = 0, cHour = 0, cMin = 0;
    if (_findCatchUpSlot(t, false, cIdx, cHour, cMin) &&
        !_isSlotDup(cIdx, t.unix) &&
        hasEnabledZones()) {
        _handleSlotCollision(cIdx, cHour, cMin, t.unix);
    }
}

void Scheduler::_handleCollisionCatchUp(const SystemTime& t) {
    // Retry a slot that collided with a TEST or CUSTOM run once watering ends.
    // If a general MANUAL/AUTO cycle started before the deferred catch-up could run,
    // cancel and mark the deferred slot skipped so it does not double-water after MANUAL.
    if (!gState.watering.active) {
        const uint8_t abandonedIdx = _collisionSlotIdx;
        const uint8_t abandonedHour = _collisionHour;
        const uint8_t abandonedMin  = _collisionMin;
        _collisionCatchUpPending = false;
        _collisionSlotIdx = 0xFF;
        if (!_tryCatchUp(t, true)) {
            _stampAbandonedCollisionSlot(abandonedIdx, abandonedHour, abandonedMin, t.unix);
            _hasSkippedSlot = true;
            _skippedHour = abandonedHour;
            _skippedMin  = abandonedMin;
            LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_COLLISION_SKIP,
                  (int)_skippedHour, (int)_skippedMin);
        }
    } else {
        WaterTrigger activeTrig = wateringCtrl.activeTrigger();
        if (activeTrig != WaterTrigger::TEST && activeTrig != WaterTrigger::CUSTOM) {
            onWateringStopped(false);
        }
    }
}

// ─────────────────────────────────────────────────────────
void Scheduler::update() {
    const bool clockChanged = _syncClockRevisions();

    if (!gState.setup_done) {
        _catchUpPending = false;
        _collisionCatchUpPending = false;
        _collisionSlotIdx = 0xFF;
        _prevLocalWallUnix = 0;
        return;
    }

    if (!gState.rtc_valid) return;

    // Apenas processar se o segundo do relogio tiver mudado ou apos salto/acerto de relogio
    if (!clockChanged && gState.now.sec == _lastSec) return;
    _lastSec = gState.now.sec;
    if (clockChanged) {
        _lastMin = 0xFF;
    }

    const SystemTime& t = gState.now;

    // Auto-wake from suspension
    if (gState.suspended && _handleSuspensionExpiry(t)) {
        return;
    }

    if ((uint8_t)gState.mode >= (uint8_t)AppMode::_COUNT) return;

    // On minute rollover, reset trigger guard and recompute next_*
    if (t.min != _lastMin) {
        _lastMin = t.min;
        uint32_t localWallUnix = DateTime(t.year, t.month, t.day, t.hour, t.min, 0).unixtime();
        if (_prevLocalWallUnix > 0 && localWallUnix > _prevLocalWallUnix) {
            uint32_t wallJump = localWallUnix - _prevLocalWallUnix;
            if (wallJump > 60UL && wallJump <= SCHED_WALL_JUMP_MAX_S) {
                _catchUpPending = true;
            }
        }
        _prevLocalWallUnix = localWallUnix;

        // Recompute so next_* is always fresh (catches mode changes too)
        uint32_t old_ref = gState.custom_ref_day;
        computeNext(gState.mode, t, gState.next_hour, gState.next_min);
        if (gState.custom_ref_day != old_ref) storage.save();

        const ModeSchedule& sched = MODE_SCHEDULES[(uint8_t)gState.mode];
        if (_checkMinuteSlotTrigger(t, sched)) {
            return;
        }
        if (_catchUpPending) {
            _handlePendingCatchUp(t, sched);
        }
    }

    if (_collisionCatchUpPending) {
        _handleCollisionCatchUp(t);
    }
}

bool Scheduler::hasEnabledZones() {
    for (int z = 0; z < NUM_ZONES; z++) {
        if (gState.zones[z].enabled && gState.zones[z].duration_min > 0) {
            return true;
        }
    }
    return false;
}

uint32_t Scheduler::_resolveSlotUtc(const DateTime& slotLocal, uint32_t afterUtc, bool* outDstSkipped) {
    DateTime slotUtc = RTClock::localToUtc(slotLocal, afterUtc);
    DateTime roundTrip = RTClock::utcToLocal(slotUtc);
    uint32_t effSlotUtc = slotUtc.unixtime();
    const bool dstSkipped = (roundTrip.hour() != slotLocal.hour() ||
                             roundTrip.minute() != slotLocal.minute());
    if (dstSkipped) {
        const uint32_t minSec = (uint32_t)slotLocal.minute() * 60UL;
        if (effSlotUtc >= minSec) effSlotUtc -= minSec;
    }
    if (outDstSkipped) *outDstSkipped = dstSkipped;
    return effSlotUtc;
}

void Scheduler::_handleSlotCollision(uint8_t slotIdx, uint8_t hour, uint8_t min, uint32_t nowUnix) {
    WaterTrigger activeTrig = wateringCtrl.activeTrigger();
    if (activeTrig == WaterTrigger::TEST || activeTrig == WaterTrigger::CUSTOM) {
        if (_collisionCatchUpPending && (_collisionHour != hour || _collisionMin != min)) {
            _hasSkippedSlot = true;
            _skippedHour = _collisionHour;
            _skippedMin  = _collisionMin;
            if (_collisionSlotIdx < MAX_SLOTS_PER_MODE && _collisionSlotIdx != slotIdx) {
                _stampAbandonedCollisionSlot(_collisionSlotIdx, _collisionHour, _collisionMin, nowUnix);
            }
            LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_COLLISION_SKIP,
                  (int)_collisionHour, (int)_collisionMin);
        }
        _collisionCatchUpPending = true;
        _collisionSlotIdx = slotIdx;
        _collisionHour = hour;
        _collisionMin  = min;
        LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_COLLISION_DEFER,
              (int)_collisionHour, (int)_collisionMin);
    } else {
        _collisionCatchUpPending = false;
        _collisionSlotIdx = 0xFF;
        _hasSkippedSlot = true;
        _skippedHour = hour;
        _skippedMin  = min;
        if (slotIdx < MAX_SLOTS_PER_MODE) {
            _stampAbandonedCollisionSlot(slotIdx, hour, min, nowUnix, false);
        }
        LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_COLLISION_SKIP,
              (int)_skippedHour, (int)_skippedMin);
    }
}

bool Scheduler::_findCatchUpSlot(const SystemTime& t, bool allowExactSecond,
                                 uint8_t& outIdx, uint8_t& outHour, uint8_t& outMin) {
    if ((uint8_t)gState.mode >= (uint8_t)AppMode::_COUNT) return false;
    const ModeSchedule& sched = MODE_SCHEDULES[(uint8_t)gState.mode];
    if (sched.slot_count == 0) return false;

    const uint32_t currentDay1970 = RTClock::localDay1970(t.year, t.month, t.day);

    bool found = false;
    uint8_t bestIdx = 0;
    uint8_t bestHour = 0;
    uint8_t bestMin = 0;
    uint32_t bestAge = 0xFFFFFFFFUL;

    _forEachRecentSlot(sched, currentDay1970, t.unix, SCHED_CATCHUP_WINDOW_S, true,
        [&](uint8_t i, const ScheduleSlot& sl, const DateTime& /*candDate*/,
            uint32_t effSlotUtc, bool dstSkipped) {
            if (!dstSkipped && !allowExactSecond && t.unix == effSlotUtc) return;
            if (_suppressedCatchUpUtc[i] != 0 && _suppressedCatchUpUtc[i] == effSlotUtc) return;
            if (_isSlotDup(i, effSlotUtc) || _isSlotDup(i, t.unix)) return;

            const uint32_t age = t.unix - effSlotUtc;
            if (!found || age < bestAge) {
                found = true;
                bestIdx = i;
                bestHour = sl.hour;
                bestMin = sl.minute;
                bestAge = age;
            }
        });

    if (!found) return false;
    outIdx  = bestIdx;
    outHour = bestHour;
    outMin  = bestMin;
    return true;
}

bool Scheduler::_tryCatchUp(const SystemTime& t, bool allowExactSecond) {
    uint8_t bestIdx = 0;
    uint8_t bestHour = 0;
    uint8_t bestMin = 0;
    if (!_findCatchUpSlot(t, allowExactSecond, bestIdx, bestHour, bestMin)) {
        return false;
    }
    (void)bestHour;
    (void)bestMin;

    if (_isSlotDup(bestIdx, t.unix)) {
        return false;
    }

    uint32_t cycleSec = 0;
    uint8_t enabledZones = 0;
    for (int z = 0; z < NUM_ZONES; z++) {
        if (gState.zones[z].enabled && gState.zones[z].duration_min > 0) {
            cycleSec += (uint32_t)gState.zones[z].duration_min * 60UL;
            enabledZones++;
        }
    }
    if (enabledZones == 0) return false;
    if (enabledZones > 1) {
        cycleSec += ((uint32_t)(enabledZones - 1) * ZONE_WAIT_DELAY_MS) / 1000UL;
    }
    cycleSec += ((uint32_t)enabledZones * RELAY_DEADTIME_MS + 999UL) / 1000UL;

    // Tentatively mark bestIdx as triggered while querying getNextCycleUnix(t) so during
    // EU DST fall-back Pass 1, bestIdx does not collide with its own Pass-2 repeat.
    const uint32_t prevTrigger = _lastTriggerUnix[bestIdx];
    const ScheduleSlot prevSlot = _lastTriggerSlot[bestIdx];
    const uint32_t prevSup = _suppressedCatchUpUtc[bestIdx];
    _lastTriggerUnix[bestIdx] = t.unix;
    _suppressedCatchUpUtc[bestIdx] = 0;
    if ((uint8_t)gState.mode < (uint8_t)AppMode::_COUNT) {
        const ModeSchedule& curSched = MODE_SCHEDULES[(uint8_t)gState.mode];
        if (bestIdx < curSched.slot_count) _lastTriggerSlot[bestIdx] = curSched.slots[bestIdx];
    }
    uint32_t nextCycleUnix = getNextCycleUnix(t);
    if (nextCycleUnix != 0xFFFFFFFFUL &&
        (uint64_t)t.unix + (uint64_t)cycleSec >= (uint64_t)nextCycleUnix) {
        _lastTriggerUnix[bestIdx] = prevTrigger;
        _lastTriggerSlot[bestIdx] = prevSlot;
        _suppressedCatchUpUtc[bestIdx] = prevSup;
        return false;
    }

    // Persist trigger guard BEFORE startGeneral() writes KEY_RECV so a relay-induced
    // brownout cannot leave KEY_RECV active with KEY_SCHED_TR zeroed.
    storage.saveLastTriggers(_lastTriggerUnix, MAX_SLOTS_PER_MODE, _suppressedCatchUpUtc);
    if (!wateringCtrl.startGeneral(WaterTrigger::AUTO)) {
        _lastTriggerUnix[bestIdx] = prevTrigger;
        _lastTriggerSlot[bestIdx] = prevSlot;
        _suppressedCatchUpUtc[bestIdx] = prevSup;
        storage.saveLastTriggers(_lastTriggerUnix, MAX_SLOTS_PER_MODE, _suppressedCatchUpUtc);
        return false;
    }
    _stampElapsedWindowSlots(t.unix, bestIdx);
    _hasSkippedSlot = false;
    LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_CATCHUP, (int)bestHour, (int)bestMin);
    return true;
}

// ─────────────────────────────────────────────────────────
bool Scheduler::refreshNext() {
    if ((uint8_t)gState.mode >= (uint8_t)AppMode::_COUNT) return false;
    _lastClockRev = rtclock.revision();
    _lastManualClockRev = rtclock.manualRevision();
    _lastSec = 0xFF;
    _catchUpPending = false;
    _collisionCatchUpPending = false;
    _collisionSlotIdx = 0xFF;
    if (gState.rtc_valid) {
        _lastMin = gState.now.min; // Align with current minute to prevent mid-minute double trigger
        _prevLocalWallUnix = DateTime(gState.now.year, gState.now.month, gState.now.day,
                                      gState.now.hour, gState.now.min, 0).unixtime();
    } else {
        _lastMin = 0xFF;
        _prevLocalWallUnix = 0;
    }
    if (!gState.rtc_valid) {
        // RTC not ready - seed next_* from the first slot of the current mode
        const ModeSchedule& sched = MODE_SCHEDULES[(uint8_t)gState.mode];
        if (sched.slot_count > 0) {
            gState.next_hour = sched.slots[0].hour;
            gState.next_min  = sched.slots[0].minute;
            return true;
        }
        gState.next_hour = 0;
        gState.next_min  = 0;
        return false;
    }
    uint32_t old_ref = gState.custom_ref_day;
    bool hasNext = computeNext(gState.mode, gState.now,
                               gState.next_hour, gState.next_min, nullptr, gState.setup_done);
    if (gState.setup_done && gState.custom_ref_day != old_ref) storage.save();
    return hasNext;
}

// ─────────────────────────────────────────────────────────
void Scheduler::onModeChanged(bool announceMode) {
    if ((uint8_t)gState.mode >= (uint8_t)AppMode::_COUNT) return;
    const bool hadPendingCollision = _collisionCatchUpPending;
    const uint8_t prevCollHour = _collisionHour;
    const uint8_t prevCollMin  = _collisionMin;
    _hasSkippedSlot = false;

    const bool manualClockMoved = (rtclock.manualRevision() != _lastManualClockRev);
    const ModeSchedule& sched = MODE_SCHEDULES[(uint8_t)gState.mode];

    uint32_t newTriggers[MAX_SLOTS_PER_MODE] = {};
    ScheduleSlot newSlots[MAX_SLOTS_PER_MODE];
    memset(newSlots, 0xFF, sizeof(newSlots));
    uint32_t newSuppressedCatchUp[MAX_SLOTS_PER_MODE] = {};
    for (uint8_t i = 0; i < sched.slot_count && i < MAX_SLOTS_PER_MODE; i++) {
        newSlots[i] = sched.slots[i];
    }

    // Preserve active duplicate-guard timestamps for slots whose (hour, minute) remained
    // unchanged (e.g., editing an unrelated custom slot or switching MEDIO -> FRACO),
    // unless the user explicitly adjusted the clock (manualRevision changed).
    if (!manualClockMoved && gState.rtc_valid &&
        gState.now.unix >= UNIX_MIN_VALID && gState.now.unix <= UNIX_MAX_VALID) {
        for (uint8_t i = 0; i < sched.slot_count && i < MAX_SLOTS_PER_MODE; i++) {
            for (uint8_t j = 0; j < MAX_SLOTS_PER_MODE; j++) {
                if (_lastTriggerUnix[j] != 0 &&
                    _lastTriggerSlot[j].hour == sched.slots[i].hour &&
                    _lastTriggerSlot[j].minute == sched.slots[i].minute &&
                    _isSlotDup(j, gState.now.unix)) {
                    newTriggers[i] = _lastTriggerUnix[j];
                    break;
                }
            }
        }
    }

    // Stamp slots in the newly active schedule that already elapsed within
    // SCHED_CATCHUP_WINDOW_S so a reboot shortly after setup/mode switch/import
    // cannot retroactively fire a slot from before the schedule was enabled.
    if (gState.rtc_valid && gState.setup_done && sched.slot_count > 0 &&
        gState.now.unix >= UNIX_MIN_VALID && gState.now.unix <= UNIX_MAX_VALID) {
        const uint32_t nowUnix = gState.now.unix;
        const uint32_t currentDay1970 = RTClock::localDay1970(RTClock::utcToLocal(DateTime(nowUnix)));
        _forEachRecentSlot(sched, currentDay1970, nowUnix, SCHED_CATCHUP_WINDOW_S, false,
            [&](uint8_t i, const ScheduleSlot& sl, const DateTime& candDate,
                uint32_t effSlotUtc, bool /*dstSkipped*/) {
                if (newTriggers[i] != 0) return;
                // On DST fall-back Pass 1, do not stamp an un-run Pass-1 slot if Pass 2 is
                // still upcoming, unless it was already carried over above.
                uint32_t pass2Utc = 0;
                if (_isDstFallbackPass1(effSlotUtc, candDate, sl.hour, sl.minute, &pass2Utc) &&
                    nowUnix < pass2Utc) {
                    newSuppressedCatchUp[i] = effSlotUtc;
                    return;
                }
                newTriggers[i] = effSlotUtc;
            });
    }

    memcpy(_lastTriggerUnix, newTriggers, sizeof(_lastTriggerUnix));
    memcpy(_lastTriggerSlot, newSlots, sizeof(_lastTriggerSlot));
    memcpy(_suppressedCatchUpUtc, newSuppressedCatchUp, sizeof(_suppressedCatchUpUtc));
    _triggersLoaded = true;
    storage.saveLastTriggers(_lastTriggerUnix, MAX_SLOTS_PER_MODE, _suppressedCatchUpUtc);

    bool hasNext = refreshNext();
    if (hadPendingCollision && !announceMode) {
        _hasSkippedSlot = true;
        _skippedHour = prevCollHour;
        _skippedMin  = prevCollMin;
        LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_COLLISION_SKIP,
              (int)_skippedHour, (int)_skippedMin);
    }
    if (!gState.rtc_valid) {
        if (announceMode) {
            LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_MODE_WAIT_CLK,
                  serialModeName(gState.mode));
        }
        return;
    }
    if (announceMode) {
        if (hasNext) {
            LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_MODE_CHG,
                  serialModeName(gState.mode),
                  (int)gState.next_hour, (int)gState.next_min);
        } else {
            LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_MODE_CHG_OFF,
                  serialModeName(gState.mode));
        }
    }
}

void Scheduler::onWateringStopped(bool preserveDstPass2) {
    if (!_collisionCatchUpPending) return;
    _collisionCatchUpPending = false;
    _hasSkippedSlot = true;
    _skippedHour = _collisionHour;
    _skippedMin  = _collisionMin;
    if (gState.rtc_valid && _collisionSlotIdx < MAX_SLOTS_PER_MODE) {
        _stampAbandonedCollisionSlot(_collisionSlotIdx, _collisionHour, _collisionMin, gState.now.unix, preserveDstPass2);
    }
    _collisionSlotIdx = 0xFF;
    LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_COLLISION_SKIP,
          (int)_skippedHour, (int)_skippedMin);
}

// ─────────────────────────────────────────────────────────
void Scheduler::onWateringDone() {
    if (!gState.rtc_valid) return;
    // computeNext() already skips slots at or before now.hour:now.min (<=),
    // so pass gState.now directly to avoid skipping an upcoming slot on the next minute.
    uint32_t old_ref = gState.custom_ref_day;
    bool hasNext = computeNext(gState.mode, gState.now,
                               gState.next_hour, gState.next_min, nullptr, gState.setup_done);
    if (gState.setup_done && gState.custom_ref_day != old_ref) storage.save();
    if (hasNext) {
        LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_CYCLE_DONE,
              (int)gState.next_hour, (int)gState.next_min);
    } else {
        LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_CYCLE_DONE_OFF);
    }
}

// ─────────────────────────────────────────────────────────
uint32_t Scheduler::getNextCycleUnix(SystemTime now) {
    uint8_t nextH = 0, nextM = 0;
    uint32_t nextDay1970 = 0;
    uint32_t nextUtc = 0;
    if (!computeNext(gState.mode, now, nextH, nextM, &nextDay1970, false, &nextUtc)) {
        return 0xFFFFFFFF; // No next cycle
    }
    if (nextUtc != 0) {
        return nextUtc;
    }

    DateTime dt(nextDay1970 * 86400UL);
    DateTime nextLocal(dt.year(), dt.month(), dt.day(), nextH, nextM, 0);
    return _resolveSlotUtc(nextLocal, now.unix);
}

uint32_t Scheduler::_advancePastSuspension(uint32_t slotUtc, uint32_t maxUtc,
                                           bool clearIfStillSuppressed) {
    if (!gState.suspended || gState.suspended_until == 0) return slotUtc;
    uint8_t guard = 0;
    while (slotUtc != 0xFFFFFFFFUL && slotUtc <= maxUtc &&
           (uint64_t)slotUtc + 59ULL < (uint64_t)gState.suspended_until &&
           guard++ < (uint8_t)(MAX_SLOTS_PER_MODE * 2U)) {
        const SystemTime stepST = RTClock::toSystemTime(RTClock::utcToLocal(DateTime(slotUtc)), slotUtc);
        const uint32_t adv = getNextCycleUnix(stepST);
        if (adv == 0xFFFFFFFFUL || adv <= slotUtc) {
            slotUtc = 0xFFFFFFFFUL;
            break;
        }
        slotUtc = adv;
    }
    if (clearIfStillSuppressed && slotUtc != 0xFFFFFFFFUL &&
        (uint64_t)slotUtc + 59ULL < (uint64_t)gState.suspended_until) {
        slotUtc = 0xFFFFFFFFUL;
    }
    return slotUtc;
}

// ─────────────────────────────────────────────────────────
bool Scheduler::isCycleExpired(uint32_t start_unix, const SystemTime& current_time,
                               uint32_t remaining_duration_sec, bool quiet) {
    (void)quiet;
    // 1. Limits
    const uint32_t max_cycle_sec = (uint32_t)NUM_ZONES * (uint32_t)ZONE_MAX_DUR_MIN * 60UL;
    if (remaining_duration_sec == 0 || remaining_duration_sec > max_cycle_sec) {
#if LOG_LEVEL >= LVL_WARN
        if (!quiet) {
            unsigned long rem_min = (remaining_duration_sec == 0)
                ? 0UL
                : (unsigned long)((remaining_duration_sec - 1UL) / 60UL + 1UL);
            LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_REC_DUR,
                  rem_min, (unsigned long)(max_cycle_sec / 60UL));
        }
#endif
        return true;
    }
    uint32_t current_unix = current_time.unix;
    if (start_unix < UNIX_MIN_VALID || start_unix > UNIX_MAX_VALID) {
        if (!quiet) LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_REC_BACKWARD);
        return true;
    }
    if ((uint8_t)gState.mode >= (uint8_t)AppMode::_COUNT) {
        if (!quiet) LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_REC_MODE, (unsigned)gState.mode);
        return true;
    }
    const uint32_t max_allowed_duration = RECOVERY_MAX_AGE_S;
    if (current_unix < start_unix) {
        if (!quiet) LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_REC_BACKWARD);
        return true;
    }
    const uint32_t outage_sec = current_unix - start_unix;
    if (outage_sec > max_allowed_duration) {
#if LOG_LEVEL >= LVL_WARN
        if (!quiet) {
            const uint32_t outage_min = (outage_sec / 60UL) + ((outage_sec % 60UL) ? 1UL : 0UL);
            LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_REC_AGE,
                  (unsigned long)outage_min,
                  (unsigned long)(max_allowed_duration / 60UL));
        }
#endif
        return true;
    }

    // Ensure persisted DST fall-back trigger guards are loaded even if called before begin()
    _ensureTriggersLoaded();

    // If no zone is enabled, no automatic cycle can execute to collide with recovery
    if (!hasEnabledZones()) {
        return false;
    }

    // Overlap / Missed Cycle
    // Check if there was an unsuppressed scheduled slot between start and now
    const SystemTime startST = RTClock::toSystemTime(RTClock::utcToLocal(DateTime(start_unix)), start_unix);
    const uint32_t next_from_start = _advancePastSuspension(getNextCycleUnix(startST), current_unix, false);
    if (next_from_start != 0xFFFFFFFFUL && next_from_start <= current_unix) {
        if (!(gState.suspended && gState.suspended_until > 0 &&
              (uint64_t)next_from_start + 59ULL < (uint64_t)gState.suspended_until)) {
            if (!quiet) LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_REC_MISSED);
            return true;
        }
    }

    // 3. Safety Gap
    uint64_t estimated_end = (uint64_t)current_unix + (uint64_t)remaining_duration_sec;
    if (gState.suspended && gState.suspended_until > 0 &&
        (uint64_t)gState.suspended_until > estimated_end + (uint64_t)SAFETY_GAP_SEC + 59ULL) {
        return false; // Suspension outlasts recovery + safety gap; no auto cycle can run
    }

    const uint32_t next_cycle_unix = _advancePastSuspension(getNextCycleUnix(current_time), 0xFFFFFFFFUL, true);
    if (next_cycle_unix != 0xFFFFFFFFUL) {
        if (estimated_end + (uint64_t)SAFETY_GAP_SEC > (uint64_t)next_cycle_unix) {
            if (!quiet) {
                LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_REC_GAP,
                      (unsigned long)(SAFETY_GAP_SEC / 60UL));
            }
            return true;
        }
    }

    return false;
}

// ─────────────────────────────────────────────────────────
// Static: compute the next fire time for a given mode + current time.
// Returns false if mode has no schedule.
// ─────────────────────────────────────────────────────────
bool Scheduler::computeNext(AppMode mode, const SystemTime& now,
                             uint8_t& out_hour, uint8_t& out_min,
                             uint32_t* out_day_1970, bool writeBack,
                             uint32_t* out_utc) {
    if (out_utc) *out_utc = 0;
    if ((uint8_t)mode >= (uint8_t)AppMode::_COUNT) {
        out_hour = 0; out_min = 0;
        return false;
    }
    const ModeSchedule& sched = MODE_SCHEDULES[(uint8_t)mode];

    if (sched.slot_count == 0) {
        out_hour = 0;
        out_min  = 0;
        return false;
    }

    // Use RTClib's DateTime for proper date arithmetic in local time
    DateTime current(now.year, now.month, now.day, now.hour, now.min, now.sec);
    uint32_t start_day_1970 = current.unixtime() / 86400UL;

    uint16_t dayOffset = 0;
    uint16_t limit = 15;

    // Fast-jump O(1) math for DayPattern::EVERY_X_DAYS
    if (sched.day_pattern == DayPattern::EVERY_X_DAYS && sched.interval_days > 0) {
        uint32_t ref_day = gState.custom_ref_day;
        
        if (ref_day != CUSTOM_REF_DAY_UNSET) {
            if (start_day_1970 >= ref_day) {
                uint32_t diff = start_day_1970 - ref_day;
                uint32_t rem = diff % sched.interval_days;
                dayOffset = (rem > 0) ? (sched.interval_days - rem) : 0;
            } else {
                uint32_t diff = ref_day - start_day_1970;
                dayOffset = diff % sched.interval_days;
            }
        }
        limit = (uint16_t)(dayOffset + (uint16_t)sched.interval_days * 2U);
    }

    // Detect first pass of an ambiguous EU DST fall-back hour (same local hour repeats 3600 s later).
    // Guard against synthetic SystemTime callers whose unix field is unset or unaligned with calendar fields.
    bool nowUnixAligned = false;
    bool inDstFallbackFirstPass = false;
    if (now.unix >= UNIX_MIN_VALID && now.unix <= UNIX_MAX_VALID) {
        DateTime nowLocalCheck = RTClock::utcToLocal(DateTime(now.unix));
        if (nowLocalCheck.year() == now.year &&
            nowLocalCheck.month() == now.month &&
            nowLocalCheck.day() == now.day &&
            nowLocalCheck.hour() == now.hour &&
            nowLocalCheck.minute() == now.min) {
            nowUnixAligned = true;
            if (gState.auto_dst) {
                DateTime nextHourLocal = RTClock::utcToLocal(DateTime(now.unix + 3600UL));
                inDstFallbackFirstPass = (nextHourLocal.year() == now.year &&
                                          nextHourLocal.month() == now.month &&
                                          nextHourLocal.day() == now.day &&
                                          nextHourLocal.hour() == now.hour);
            }
        }
    }

    while (dayOffset <= limit) {
        uint32_t candidate_day_1970 = start_day_1970 + dayOffset;

        if (_dayMatches(sched, candidate_day_1970, writeBack)) {
            bool found = false;
            uint16_t bestKey = 0xFFFF;
            uint32_t bestUtc = 0xFFFFFFFFUL;
            const bool compareByUtc = (dayOffset <= 1 && nowUnixAligned);
            const DateTime candDate(candidate_day_1970 * 86400UL);
            for (uint8_t i = 0; i < sched.slot_count && i < MAX_SLOTS_PER_MODE; i++) {
                const ScheduleSlot& sl = sched.slots[i];
                bool isFallbackRepeat = false;

                // For today (dayOffset==0) skip slots already past.
                if (dayOffset == 0) {
                    if (sl.hour < now.hour) continue;
                    if (sl.hour == now.hour && sl.minute <= now.min) {
                        if (!inDstFallbackFirstPass) continue;
                        isFallbackRepeat = true;
                    }
                }
                uint32_t slotUtc = 0;
                const bool needUtc = compareByUtc ||
                    (dayOffset <= 1 && mode == gState.mode &&
                     now.unix >= UNIX_MIN_VALID && now.unix <= UNIX_MAX_VALID &&
                     (_lastTriggerUnix[i] > 0 || _suppressedCatchUpUtc[i] > 0));
                if (needUtc) {
                    const DateTime slotLocal(candDate.year(), candDate.month(), candDate.day(),
                                             sl.hour, sl.minute, 0);
                    slotUtc = _resolveSlotUtc(slotLocal, now.unix);
                }
                // Skip slots already triggered/suppressed within DST_DUP_WINDOW_S (2 h)
                // across both today (dayOffset==0) and tomorrow (dayOffset==1) so
                // cross-midnight recovery validation and backward-jump predictions agree.
                if (dayOffset <= 1 && mode == gState.mode &&
                    now.unix >= UNIX_MIN_VALID && now.unix <= UNIX_MAX_VALID &&
                    (_lastTriggerUnix[i] > 0 || _suppressedCatchUpUtc[i] > 0)) {
                    if (_lastTriggerUnix[i] > 0 && _isSlotDup(i, slotUtc)) {
                        continue;
                    }
                    if (_suppressedCatchUpUtc[i] > 0 && _suppressedCatchUpUtc[i] == slotUtc) {
                        uint32_t pass2Utc = 0;
                        if (_isDstFallbackPass1(slotUtc, candDate, sl.hour, sl.minute, &pass2Utc) &&
                            !(_lastTriggerUnix[i] > 0 && _isSlotDup(i, pass2Utc))) {
                            slotUtc = pass2Utc;
                            isFallbackRepeat = true;
                        } else {
                            continue;
                        }
                    }
                }
                if (compareByUtc) {
                    if (!found || slotUtc < bestUtc) {
                        bestUtc  = slotUtc;
                        out_hour = sl.hour;
                        out_min  = sl.minute;
                        found    = true;
                    }
                } else {
                    uint16_t slotKey = (uint16_t)sl.hour * 60U + sl.minute;
                    if (dayOffset == 0 && inDstFallbackFirstPass &&
                        (isFallbackRepeat || sl.hour > now.hour)) {
                        slotKey = (uint16_t)(slotKey + 60U); // Pass-2 and post-transition slots follow Pass-1
                    }
                    if (!found || slotKey < bestKey) {
                        bestKey  = slotKey;
                        bestUtc  = slotUtc;
                        out_hour = sl.hour;
                        out_min  = sl.minute;
                        found    = true;
                    }
                }
            }
            if (found) {
                if (out_day_1970) *out_day_1970 = candidate_day_1970;
                if (out_utc) *out_utc = (bestUtc != 0xFFFFFFFFUL) ? bestUtc : 0UL;
                return true;
            }
        }

        // Advance to next candidate day
        if (sched.day_pattern == DayPattern::EVERY_X_DAYS && sched.interval_days > 0) {
            dayOffset += sched.interval_days;
        } else {
            dayOffset++;
        }
    }
    // Fallback: show the first slot time if no exact match found in lookahead
    out_hour = sched.slots[0].hour;
    out_min  = sched.slots[0].minute;
    if (out_day_1970) *out_day_1970 = start_day_1970 + dayOffset;
    return false;
}

// ─────────────────────────────────────────────────────────
// Static: returns true if the schedule fires on the given day
// ─────────────────────────────────────────────────────────
bool Scheduler::_dayMatches(const ModeSchedule& sched, uint32_t candidate_day_1970, bool writeBack) {
    switch (sched.day_pattern) {
        case DayPattern::DAILY:
            return true;
        case DayPattern::DOW_MASK: {
            // 1970-01-01 was Thursday (day 4). Map to 0=Sun, 1=Mon, ..., 6=Sat
            uint8_t dow = (candidate_day_1970 + 4) % 7;
            return (sched.dow_mask & (1 << dow)) != 0;
        }
        case DayPattern::EVERY_X_DAYS: {
            uint32_t ref_day = gState.custom_ref_day;
            if (ref_day == CUSTOM_REF_DAY_UNSET) {
                if (writeBack) {
                    gState.custom_ref_day = candidate_day_1970;
#if LOG_LEVEL >= LVL_DEBUG
                    DateTime refDt(candidate_day_1970 * 86400UL);
                    LOG_D(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SCHED_CUSTOM_DAY,
                          (int)refDt.year(), (int)refDt.month(), (int)refDt.day(),
                          (unsigned)sched.interval_days);
#endif
                    ref_day = candidate_day_1970;
                } else {
                    ref_day = candidate_day_1970;
                }
            }
            uint32_t diff = (candidate_day_1970 >= ref_day) ? (candidate_day_1970 - ref_day) : (ref_day - candidate_day_1970);
            if (sched.interval_days == 0) return true;  // guard: treat 0 as daily
            return (diff % sched.interval_days) == 0;
        }
        default:
            return false;
    }
}

bool Scheduler::anchorCustomRefDayIfNeeded() {
    if (gState.mode != AppMode::PERSONALIZADO ||
        gState.custom_ref_day != CUSTOM_REF_DAY_UNSET ||
        !gState.rtc_valid) {
        return false;
    }
    const ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    if (cs.day_pattern != DayPattern::EVERY_X_DAYS || cs.slot_count == 0) {
        return false;
    }
    gState.custom_ref_day = RTClock::localDay1970(gState.now.year, gState.now.month, gState.now.day);
    return true;
}
