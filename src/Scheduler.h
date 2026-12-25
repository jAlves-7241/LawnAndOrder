#pragma once
#include <Arduino.h>
#include <RTClib.h>
#include "AppState.h"

// ─────────────────────────────────────────────────────────
// Scheduler
//
// Responsible for:
//   1. Computing and keeping gState.next_hour / next_min up to date
//   2. Triggering wateringCtrl.startGeneral() at the right moment
//
// Depends on:
//   - gState.now         (written by RTClock)
//   - gState.mode        (written by UI)
//   - gState.suspended   (written by UI)
//   - gState.watering    (written by WateringController)
//   - MODE_SCHEDULES[]   (schedule table in AppState.cpp)
//
// Call order in setup():
//   1. initAppState()
//   2. rtclock.begin()
//   3. scheduler.begin()   ← computes first next_* from live RTC time
//
// Call in loop():
//   scheduler.update()
// ─────────────────────────────────────────────────────────
class Scheduler {
public:
    Scheduler();

    // Call once after RTC is initialised.
    // Computes the first gState.next_hour/min.
    void begin();

    // Load persisted DST fall-back trigger guards from NVS (safe to call before wateringCtrl.begin()).
    void loadTriggers();

    // Call every loop(). Checks if a trigger is due and fires watering.
    void update();

    // Call this whenever the active mode changes (from UI dispatch) or schedule must recompute.
    // Preserves matching (hour, min) DST trigger guards, stamps recently elapsed slots within
    // SCHED_CATCHUP_WINDOW_S, and recomputes next_* immediately so the IDLE screen updates.
    void onModeChanged(bool announceMode = true);

    // Recompute next_* immediately without clearing persisted DST fall-back trigger guards
    // (used for non-schedule actions such as cancelling a pause or skipping initial clock setup).
    bool refreshNext();

    // Clear persisted/cached DST fall-back trigger guards (on mode change or manual set_time).
    void clearLastTriggers();

    // Stamp persisted trigger guards for any slot within the catch-up/recovery lookback window
    // that fell inside an expired suspension (effSlotUtc + 59 < suspendedUntil) so rebooting
    // across or shortly after suspension expiry cannot retroactively fire a suppressed slot.
    // Set blockDstPass2=true on failed/exhausted recovery aborts to also block DST Pass 2.
    void markSlotsSuppressedUntil(uint32_t nowUnix, uint32_t suspendedUntil,
                                  bool blockDstPass2 = false);

    // Call this when a watering cycle finishes (from WateringController
    // or from the loop after noticing watering went inactive).
    // Advances next_* past the just-fired slot.
    void onWateringDone();

    // Call when the user explicitly stops an active watering cycle so any
    // deferred slot collision is cancelled and marked skipped rather than
    // immediately re-energizing relays on the next tick.
    void onWateringStopped(bool preserveDstPass2 = true);

    // Returns true if an interrupted cycle shouldn't be resumed because
    // too much time has passed, or it overlaps with the next cycle.
    bool isCycleExpired(uint32_t start_unix, const SystemTime& current_time,
                        uint32_t remaining_duration_sec, bool quiet = false);

    // Helper to get the exact unix timestamp of the next scheduled cycle
    uint32_t getNextCycleUnix(SystemTime now);

    // Public utility: compute the next fire time for a given mode and
    // current time. Writes result into out_hour / out_min.
    // Returns false if the mode has no schedule (e.g. DESATIVADO).
    bool computeNext(AppMode mode, const SystemTime& now,
                            uint8_t& out_hour, uint8_t& out_min,
                            uint32_t* out_day_1970 = nullptr, bool writeBack = true,
                            uint32_t* out_utc = nullptr);

    // Returns true if at least one zone is enabled with duration_min > 0.
    static bool hasEnabledZones();

    // Anchor gState.custom_ref_day to today's local day when PERSONALIZADO is active,
    // RTC is valid, and no anchor has been set yet.
    static bool anchorCustomRefDayIfNeeded();

    // True when a scheduled slot was skipped because another watering run was active.
    bool    hasSkippedSlot() const { return _hasSkippedSlot; }
    uint8_t skippedHour()    const { return _skippedHour; }
    uint8_t skippedMin()     const { return _skippedMin; }

private:
    UNIT_TEST_FRIEND
    // Returns true if the schedule is active on the given calendar day (since 1970).
    bool _dayMatches(const ModeSchedule& sched, uint32_t candidate_day_1970, bool writeBack = true);
    bool _findCatchUpSlot(const SystemTime& t, bool allowExactSecond,
                          uint8_t& outIdx, uint8_t& outHour, uint8_t& outMin);
    void _handleSlotCollision(uint8_t slotIdx, uint8_t hour, uint8_t min, uint32_t nowUnix);
    bool _tryCatchUp(const SystemTime& t, bool allowExactSecond = false);
    bool _syncClockRevisions();
    bool _handleSuspensionExpiry(const SystemTime& t);
    bool _checkMinuteSlotTrigger(const SystemTime& t, const ModeSchedule& sched);
    void _handlePendingCatchUp(const SystemTime& t, const ModeSchedule& sched);
    void _handleCollisionCatchUp(const SystemTime& t);
    void _ensureTriggersLoaded();
    void _stampElapsedWindowSlots(uint32_t nowUnix, uint8_t excludeSlotIdx);
    void _stampAbandonedCollisionSlot(uint8_t slotIdx, uint8_t hour, uint8_t min, uint32_t nowUnix, bool preserveDstPass2 = true);
    bool _isSlotDup(uint8_t slotIdx, uint32_t ts) const;
    uint32_t _advancePastSuspension(uint32_t slotUtc, uint32_t maxUtc, bool clearIfStillSuppressed);
    static bool _isDstFallbackPass1(uint32_t effSlotUtc, const DateTime& candDate,
                                    uint8_t hour, uint8_t min, uint32_t* outPass2Utc = nullptr);
    template <typename Fn>
    void _forEachRecentSlot(const ModeSchedule& sched, uint32_t currentDay1970,
                            uint32_t nowUnix, uint32_t windowSec,
                            bool skipUnanchoredDailyYesterday, Fn&& fn);
    static uint32_t _resolveSlotUtc(const DateTime& slotLocal, uint32_t afterUtc, bool* outDstSkipped = nullptr);

    // Last minute we checked - used to detect minute rollover.
    uint8_t _lastMin;
    uint8_t _lastSec;
    uint32_t _lastClockRev;
    uint32_t _lastManualClockRev;
    bool _catchUpPending;
    bool _collisionCatchUpPending;
    uint8_t _collisionSlotIdx;
    uint8_t _collisionHour;
    uint8_t _collisionMin;
    bool _hasSkippedSlot;
    uint8_t _skippedHour;
    uint8_t _skippedMin;
    bool _triggersLoaded;
    uint32_t _prevLocalWallUnix;

    // UTC unix timestamp of the last successful auto-trigger for each slot (persisted to NVS).
    // Prevents re-triggering the same slot when local time repeats (DST fall-back).
    // Uses a 2h (7200s) window: the same slot on consecutive days is ≥24h apart,
    // while a DST duplicate is exactly 1h apart. Different slots use different indices.
    uint32_t _lastTriggerUnix[MAX_SLOTS_PER_MODE];
    ScheduleSlot _lastTriggerSlot[MAX_SLOTS_PER_MODE];
    // Exact-UTC catch-up suppression for EU DST fall-back Pass 1 when Pass 2 is
    // still upcoming (persisted via sched_sup to survive reboots without blocking Pass 2
    // via the 2h _isSlotDup window).
    uint32_t _suppressedCatchUpUtc[MAX_SLOTS_PER_MODE];
};

extern Scheduler scheduler;
