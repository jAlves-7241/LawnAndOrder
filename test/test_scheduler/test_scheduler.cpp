#include <unity.h>
#include "TestCommon.h"
#include "../../test/mocks/TestCommon.cpp"
#include "../../src/AppState.cpp"
#include "../../src/Storage.cpp"

#include "RTClock.h"
#include "History.h"
#include "WateringController.h"
#include "Scheduler.h"

#include "../../src/RTClock.cpp"
#include "../../src/History.cpp"
#include "../../src/WateringController.cpp"
#include "../../src/Scheduler.cpp"

void setUp(void) {
    resetAllTestMocks();
    rtclock = RTClock();
    mockRtc.resetMock();
    storage = Storage();
    history = History();
    wateringCtrl = WateringController();
    scheduler = Scheduler();
    storage.begin();
    history.begin();
    wateringCtrl.begin();
    gState.rtc_valid = true;
    gState.setup_done = true;
}

void tearDown(void) {
    wateringCtrl.stop();
}

struct UnitTestAccess {
static void test_scheduler_medio_next_slot(void) {
    gState.mode = AppMode::MEDIO;

    // Morning: 05:00 -> next is slot 0 (08:00)
    SystemTime now = { 2026, 6, 15, 5, 0, 0, 1, 1781500000UL };
    uint8_t nextH = 0, nextM = 0;
    bool ok = scheduler.computeNext(AppMode::MEDIO, now, nextH, nextM);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT0_H, nextH);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT0_M, nextM);

    // Midday: 12:00 -> next is slot 1 (20:00)
    now.hour = 12;
    ok = scheduler.computeNext(AppMode::MEDIO, now, nextH, nextM);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT1_H, nextH);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT1_M, nextM);

    // Late night: 22:00 -> wraps to tomorrow slot 0 (08:00)
    now.hour = 22;
    ok = scheduler.computeNext(AppMode::MEDIO, now, nextH, nextM);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT0_H, nextH);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT0_M, nextM);
}

static void test_scheduler_intenso_next_slot(void) {
    gState.mode = AppMode::INTENSO;

    SystemTime now = { 2026, 6, 15, 4, 0, 0, 1, 1781500000UL };
    uint8_t nextH = 0, nextM = 0;

    // 04:00 -> next is slot 0 (07:00)
    bool ok = scheduler.computeNext(AppMode::INTENSO, now, nextH, nextM);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(SCHED_INTENSO_SLOT0_H, nextH);

    // 10:00 -> next is slot 1 (13:00)
    now.hour = 10;
    ok = scheduler.computeNext(AppMode::INTENSO, now, nextH, nextM);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(SCHED_INTENSO_SLOT1_H, nextH);

    // 16:00 -> next is slot 2 (21:00)
    now.hour = 16;
    ok = scheduler.computeNext(AppMode::INTENSO, now, nextH, nextM);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(SCHED_INTENSO_SLOT2_H, nextH);

    // 23:00 -> wraps to tomorrow slot 0 (07:00)
    now.hour = 23;
    ok = scheduler.computeNext(AppMode::INTENSO, now, nextH, nextM);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(SCHED_INTENSO_SLOT0_H, nextH);
}

static void test_scheduler_desativado_returns_false(void) {
    SystemTime now = { 2026, 6, 15, 12, 0, 0, 1, 1781500000UL };
    uint8_t nextH = 99, nextM = 99;
    bool ok = scheduler.computeNext(AppMode::DESATIVADO, now, nextH, nextM);
    TEST_ASSERT_FALSE(ok);
    TEST_ASSERT_EQUAL_UINT8(0, nextH);
    TEST_ASSERT_EQUAL_UINT8(0, nextM);
}

static void test_scheduler_custom_every_x_days(void) {
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 1;
    cs.interval_days = 3; // Every 3 days
    cs.day_pattern = DayPattern::EVERY_X_DAYS;
    cs.slots[0].hour = 8;
    cs.slots[0].minute = 0;

    // Use day 20000 as reference day
    gState.custom_ref_day = 20000;

    DateTime dtRef(20000 * 86400UL);
    SystemTime now = { dtRef.year(), dtRef.month(), dtRef.day(), 6, 0, 0, dtRef.dayOfTheWeek(), dtRef.unixtime() };

    uint8_t nextH = 0, nextM = 0;
    uint32_t nextDay = 0;

    // On reference day before 08:00 -> fires today (day 20000) at 08:00
    bool ok = scheduler.computeNext(AppMode::PERSONALIZADO, now, nextH, nextM, &nextDay, false);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(8, nextH);
    TEST_ASSERT_EQUAL_UINT8(0, nextM);
    TEST_ASSERT_EQUAL_UINT32(20000, nextDay);

    // On reference day after 08:00 (e.g. 10:00) -> next must be day 20003!
    now.hour = 10;
    ok = scheduler.computeNext(AppMode::PERSONALIZADO, now, nextH, nextM, &nextDay, false);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(8, nextH);
    TEST_ASSERT_EQUAL_UINT32(20003, nextDay);

    // On day 20001 (1 day after reference) -> next must still be day 20003!
    DateTime dt1(20001 * 86400UL);
    now = { dt1.year(), dt1.month(), dt1.day(), 10, 0, 0, dt1.dayOfTheWeek(), dt1.unixtime() };
    ok = scheduler.computeNext(AppMode::PERSONALIZADO, now, nextH, nextM, &nextDay, false);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT32(20003, nextDay);
}

static void test_scheduler_cycle_expired_check(void) {
    gState.mode = AppMode::MEDIO;
    uint32_t startUnix = 1781500000UL;

    // Current time is 15 hours after start (> 8h max allowed duration) -> expired!
    SystemTime current = { 2026, 6, 15, 15, 0, 0, 1, (uint32_t)(startUnix + 15UL * 3600UL) };
    bool expired = scheduler.isCycleExpired(startUnix, current, 600);
    TEST_ASSERT_TRUE(expired);

    // Current time is before start time (clock went backwards) -> expired!
    current.unix = startUnix - 100;
    expired = scheduler.isCycleExpired(startUnix, current, 600);
    TEST_ASSERT_TRUE(expired);
}

static void test_scheduler_suspension_auto_wake(void) {
    gState.mode = AppMode::MEDIO;
    gState.suspended = true;
    gState.suspended_until = 1781510000UL;

    // Current time is before suspended_until -> stays suspended
    gState.now = { 2026, 6, 15, 10, 0, 0, 1, 1781500000UL };
    scheduler.update();
    TEST_ASSERT_TRUE(gState.suspended);

    // Advance time past suspended_until -> automatically unsuspends!
    gState.now.sec = 1; // trigger second change
    gState.now.unix = 1781510001UL;
    scheduler.update();
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0, gState.suspended_until);
}

static void test_scheduler_month_end_and_leap_year_rollover(void) {
    gState.mode = AppMode::MEDIO;

    // 1. January 31 at 23:00 -> next is tomorrow (Feb 1) at slot 0 (08:00)
    DateTime dtJan31(2026, 1, 31, 23, 0, 0);
    SystemTime now = { dtJan31.year(), dtJan31.month(), dtJan31.day(), 23, 0, 0, dtJan31.dayOfTheWeek(), dtJan31.unixtime() };
    uint8_t nextH = 0, nextM = 0;
    uint32_t nextDay = 0;

    bool ok = scheduler.computeNext(AppMode::MEDIO, now, nextH, nextM, &nextDay, false);
    TEST_ASSERT_TRUE(ok);
    DateTime dtNext(nextDay * 86400UL);
    TEST_ASSERT_EQUAL_UINT8(2, dtNext.month()); // February
    TEST_ASSERT_EQUAL_UINT8(1, dtNext.day());   // 1st

    // 2. 2026 is NOT a leap year: Feb 28 at 23:00 -> next is March 1
    DateTime dtFeb28(2026, 2, 28, 23, 0, 0);
    now = { dtFeb28.year(), dtFeb28.month(), dtFeb28.day(), 23, 0, 0, dtFeb28.dayOfTheWeek(), dtFeb28.unixtime() };
    ok = scheduler.computeNext(AppMode::MEDIO, now, nextH, nextM, &nextDay, false);
    TEST_ASSERT_TRUE(ok);
    dtNext = DateTime(nextDay * 86400UL);
    TEST_ASSERT_EQUAL_UINT8(3, dtNext.month()); // March
    TEST_ASSERT_EQUAL_UINT8(1, dtNext.day());   // 1st

    // 3. 2028 IS a leap year: Feb 28 at 23:00 -> next is Feb 29
    DateTime dtLeap28(2028, 2, 28, 23, 0, 0);
    now = { dtLeap28.year(), dtLeap28.month(), dtLeap28.day(), 23, 0, 0, dtLeap28.dayOfTheWeek(), dtLeap28.unixtime() };
    ok = scheduler.computeNext(AppMode::MEDIO, now, nextH, nextM, &nextDay, false);
    TEST_ASSERT_TRUE(ok);
    dtNext = DateTime(nextDay * 86400UL);
    TEST_ASSERT_EQUAL_UINT8(2, dtNext.month()); // February
    TEST_ASSERT_EQUAL_UINT8(29, dtNext.day());  // 29th!
}

static void test_scheduler_on_mode_changed_immediate_update(void) {
    gState.mode = AppMode::DESATIVADO;
    gState.now = { 2026, 6, 15, 10, 0, 0, 1, 1781500000UL };
    gState.next_hour = 0;
    gState.next_min = 0;

    // Switch to INTENSO (slots at 07:00, 13:00, 19:00)
    gState.mode = AppMode::INTENSO;
    scheduler.onModeChanged();

    // Next slot should immediately become 13:00
    TEST_ASSERT_EQUAL_UINT8(SCHED_INTENSO_SLOT1_H, gState.next_hour);
    TEST_ASSERT_EQUAL_UINT8(SCHED_INTENSO_SLOT1_M, gState.next_min);
}

static void test_scheduler_fraco_next_slot(void) {
    gState.mode = AppMode::FRACO;

    // Morning: 06:00 -> next is 08:00 today
    SystemTime now = { 2026, 6, 15, 6, 0, 0, 1, 1781500000UL };
    uint8_t nextH = 0, nextM = 0;
    uint32_t nextDay = 0;
    bool ok = scheduler.computeNext(AppMode::FRACO, now, nextH, nextM, &nextDay, false);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(SCHED_FRACO_SLOT0_H, nextH);
    TEST_ASSERT_EQUAL_UINT8(SCHED_FRACO_SLOT0_M, nextM);

    // After 08:00: 10:00 -> wraps to tomorrow 08:00
    now.hour = 10;
    ok = scheduler.computeNext(AppMode::FRACO, now, nextH, nextM, &nextDay, false);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(SCHED_FRACO_SLOT0_H, nextH);
    TEST_ASSERT_EQUAL_UINT8(SCHED_FRACO_SLOT0_M, nextM);
    DateTime dtNext(nextDay * 86400UL);
    TEST_ASSERT_EQUAL_UINT8(16, dtNext.day()); // Next day
}

static void test_scheduler_dow_mask(void) {
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 1;
    cs.day_pattern = DayPattern::DOW_MASK;
    // Monday (1), Wednesday (3), Friday (5)
    cs.dow_mask = (1 << 1) | (1 << 3) | (1 << 5);
    cs.slots[0].hour = 8;
    cs.slots[0].minute = 0;

    // 2026-06-15 is a Monday (dow = 1)
    DateTime dtMon(2026, 6, 15, 6, 0, 0);
    SystemTime now = { dtMon.year(), dtMon.month(), dtMon.day(), 6, 0, 0, dtMon.dayOfTheWeek(), dtMon.unixtime() };
    uint8_t nextH = 0, nextM = 0;
    uint32_t nextDay = 0;

    // Before 08:00 on Monday -> fires Monday
    bool ok = scheduler.computeNext(AppMode::PERSONALIZADO, now, nextH, nextM, &nextDay, false);
    TEST_ASSERT_TRUE(ok);
    DateTime dtNext(nextDay * 86400UL);
    TEST_ASSERT_EQUAL_UINT8(15, dtNext.day()); // Monday June 15

    // After 08:00 on Monday -> next must be Wednesday June 17
    now.hour = 10;
    ok = scheduler.computeNext(AppMode::PERSONALIZADO, now, nextH, nextM, &nextDay, false);
    TEST_ASSERT_TRUE(ok);
    dtNext = DateTime(nextDay * 86400UL);
    TEST_ASSERT_EQUAL_UINT8(17, dtNext.day()); // Wednesday June 17

    // After 08:00 on Wednesday -> next must be Friday June 19
    DateTime dtWed(2026, 6, 17, 10, 0, 0);
    now = { dtWed.year(), dtWed.month(), dtWed.day(), 10, 0, 0, dtWed.dayOfTheWeek(), dtWed.unixtime() };
    ok = scheduler.computeNext(AppMode::PERSONALIZADO, now, nextH, nextM, &nextDay, false);
    TEST_ASSERT_TRUE(ok);
    dtNext = DateTime(nextDay * 86400UL);
    TEST_ASSERT_EQUAL_UINT8(19, dtNext.day()); // Friday June 19

    // After 08:00 on Friday -> next wraps to next Monday June 22
    DateTime dtFri(2026, 6, 19, 10, 0, 0);
    now = { dtFri.year(), dtFri.month(), dtFri.day(), 10, 0, 0, dtFri.dayOfTheWeek(), dtFri.unixtime() };
    ok = scheduler.computeNext(AppMode::PERSONALIZADO, now, nextH, nextM, &nextDay, false);
    TEST_ASSERT_TRUE(ok);
    dtNext = DateTime(nextDay * 86400UL);
    TEST_ASSERT_EQUAL_UINT8(22, dtNext.day()); // Monday June 22
}

static void test_scheduler_dst_fallback_duplicate_block(void) {
    gState.mode = AppMode::MEDIO;
    uint32_t t1 = 1781500000UL;
    gState.now = { 2026, 10, 25, 8, 0, 0, 0, t1 };
    scheduler._lastMin = 0xFF;
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // If autumn DST causes hour 8 to repeat 1 hour later (unix + 3600),
    // update() should detect (t.unix - _lastTriggerUnix[0]) < 7200 and block auto-start
    gState.now = { 2026, 10, 25, 8, 0, 1, 0, (uint32_t)(t1 + 3600UL) };
    scheduler._lastMin = 0xFF;
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_on_watering_done_advances_slot(void) {
    gState.mode = AppMode::MEDIO;
    gState.now = { 2026, 6, 15, 8, 15, 0, 1, 1781500900UL };
    gState.next_hour = 8;
    gState.next_min = 0;

    scheduler.onWateringDone();

    // After slot 0 completes, next slot must advance to 20:00 (slot 1)
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT1_H, gState.next_hour);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT1_M, gState.next_min);
}

static void test_scheduler_exact_minute_boundary(void) {
    gState.mode = AppMode::MEDIO;
    SystemTime now = { 2026, 6, 15, 8, 0, 0, 1, 1781500000UL };
    uint8_t nextH = 0, nextM = 0;

    bool ok = scheduler.computeNext(AppMode::MEDIO, now, nextH, nextM);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT1_H, nextH);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT1_M, nextM);
}

static void test_scheduler_on_watering_done_does_not_skip_adjacent_minute_slot(void) {
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 2;
    cs.day_pattern = DayPattern::DAILY;
    cs.slots[0] = { 7, 58 };
    cs.slots[1] = { 8, 0 };

    gState.mode = AppMode::PERSONALIZADO;
    // Slot 0 finishes at 07:59:15; next slot at 08:00 MUST NOT be skipped!
    gState.now = { 2026, 6, 15, 7, 59, 15, 1, 1781500755UL };
    scheduler.onWateringDone();

    TEST_ASSERT_EQUAL_UINT8(8, gState.next_hour);
    TEST_ASSERT_EQUAL_UINT8(0, gState.next_min);
}

static void test_scheduler_cycle_expired_bounds_and_overflow_safety(void) {
    gState.mode = AppMode::MEDIO;
    uint32_t currentUnix = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 5, 0)).unixtime();
    uint32_t startUnix = currentUnix - 300UL;
    SystemTime current = { 2026, 6, 15, 8, 5, 0, 1, currentUnix };

    // 0s remaining duration is invalid -> treated as expired
    TEST_ASSERT_TRUE(scheduler.isCycleExpired(startUnix, current, 0));

    // Corrupted huge remaining_duration_sec (0xFFFFFFFF) must not wrap uint32_t and pass
    TEST_ASSERT_TRUE(scheduler.isCycleExpired(startUnix, current, 0xFFFFFFFFUL));

    // Valid 600s remaining duration 5 minutes after start is NOT expired
    TEST_ASSERT_FALSE(scheduler.isCycleExpired(startUnix, current, 600));
}

static void test_scheduler_last_triggers_persist_across_reboot(void) {
    storage.begin();
    rtclock = RTClock();
    mockRtc.resetMock();
    gState.mode = AppMode::MEDIO;
    uint32_t t1 = 1792915200UL; // 2026-10-25 08:00:00
    gState.now = { 2026, 10, 25, SCHED_MEDIO_SLOT0_H, SCHED_MEDIO_SLOT0_M, 0, 0, t1 };

    scheduler.begin();
    scheduler._lastMin = 0xFF;
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // Simulate reboot 1 hour later during DST fall-back repeated hour
    scheduler = Scheduler();
    scheduler.begin();
    gState.now = { 2026, 10, 25, SCHED_MEDIO_SLOT0_H, SCHED_MEDIO_SLOT0_M, 0, 0, (uint32_t)(t1 + 3600UL) };
    scheduler._lastMin = 0xFF;
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_clock_set_clears_last_triggers(void) {
    storage.begin();
    rtclock = RTClock();
    mockRtc.resetMock();
    rtclock.begin();
    gState.mode = AppMode::MEDIO;

    rtclock.set(2026, 6, 15, SCHED_MEDIO_SLOT0_H, SCHED_MEDIO_SLOT0_M, 0);
    scheduler.begin();
    scheduler._lastMin = 0xFF;
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // Explicit manual clock rewind (via rtclock.set) increments manualRevision and re-arms slot
    rtclock.set(2026, 6, 15, SCHED_MEDIO_SLOT0_H - 1, 59, 55);
    scheduler.update(); // observes manualRevision change -> clearLastTriggers()
    rtclock.set(2026, 6, 15, SCHED_MEDIO_SLOT0_H, SCHED_MEDIO_SLOT0_M, 0);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
}

static void test_scheduler_recovery_max_age_2h(void) {
    gState.mode = AppMode::DESATIVADO;
    uint32_t startUnix = 1781500000UL;

    SystemTime atLimit = { 2026, 6, 15, 11, 0, 0, 1, (uint32_t)(startUnix + RECOVERY_MAX_AGE_S) };
    TEST_ASSERT_FALSE(scheduler.isCycleExpired(startUnix, atLimit, 3600));

    // Exact +1 s boundary (7201 s) expires and logs ceiling 121 min
    SystemTime overLimitBy1s = { 2026, 6, 15, 11, 0, 1, 1, (uint32_t)(startUnix + RECOVERY_MAX_AGE_S + 1UL) };
    Serial.reset();
    TEST_ASSERT_TRUE(scheduler.isCycleExpired(startUnix, overLimitBy1s, 3600));
#if LOG_LEVEL >= LVL_WARN
    char expectedAgeMsg[160];
    snprintf(expectedAgeMsg, sizeof(expectedAgeMsg), TXT_LOG_SCHED_REC_AGE,
             121UL, (unsigned long)(RECOVERY_MAX_AGE_S / 60UL));
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedAgeMsg) != std::string::npos);
#endif

    // Remaining duration > max_cycle_sec (4801 s -> ceiling 81 min vs 80 min limit) logs in minutes
    Serial.reset();
    const uint32_t maxCycleSec = (uint32_t)NUM_ZONES * 20UL * 60UL;
    TEST_ASSERT_TRUE(scheduler.isCycleExpired(startUnix, atLimit, maxCycleSec + 1UL));
#if LOG_LEVEL >= LVL_WARN
    char expectedDurMsg[160];
    snprintf(expectedDurMsg, sizeof(expectedDurMsg), TXT_LOG_SCHED_REC_DUR,
             81UL, (unsigned long)(maxCycleSec / 60UL));
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedDurMsg) != std::string::npos);
#endif

    // onModeChanged(false) refreshes next slot quietly without emitting mode-change log
    gState.mode = AppMode::MEDIO;
    gState.rtc_valid = true;
    gState.now = { 2026, 6, 15, 7, 0, 0, 1, startUnix };
    Serial.reset();
    scheduler.onModeChanged(false);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT0_H, gState.next_hour);
    TEST_ASSERT_TRUE(Serial.outputBuffer.empty());

    gState.mode = AppMode::DESATIVADO;
    SystemTime withinLimit = { 2026, 6, 15, 8, 30, 0, 1, startUnix + 1800 };
    TEST_ASSERT_FALSE(scheduler.isCycleExpired(startUnix, withinLimit, 3600));
}

static void setSchedulerTestLocalNow(uint16_t y, uint8_t m, uint8_t d,
                                     uint8_t hh, uint8_t mm, uint8_t ss) {
    DateTime localDt(y, m, d, hh, mm, ss);
    DateTime utcDt = RTClock::localToUtc(localDt);
    gState.now = { y, m, d, hh, mm, ss, localDt.dayOfTheWeek(), utcDt.unixtime() };
}

static void setSchedulerTestUtcNow(uint32_t utcUnix) {
    DateTime localDt = RTClock::utcToLocal(DateTime(utcUnix));
    gState.now = { localDt.year(), localDt.month(), localDt.day(),
                   localDt.hour(), localDt.minute(), localDt.second(),
                   localDt.dayOfTheWeek(), utcUnix };
}

static void initCatchUpFixture(void) {
    storage.begin();
    rtclock = RTClock();
    mockRtc.resetMock();
    rtclock.begin();
    gState.mode = AppMode::MEDIO; // 08:00, 20:00
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;
}

static void test_scheduler_catchup_boot_within_grace_window(void) {
    initCatchUpFixture();
    // Power outage across 08:00 -> boot at 08:15 local catches up missed 08:00 slot
    setSchedulerTestLocalNow(2026, 6, 15, 8, 15, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();
}

static void test_scheduler_catchup_blocked_by_persisted_trigger_on_reboot(void) {
    initCatchUpFixture();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 15, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // Reboot again at 08:20 local -> _lastTriggerUnix[0] prevents duplicate catch-up
    setSchedulerTestLocalNow(2026, 6, 15, 8, 20, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_catchup_skipped_past_grace_window(void) {
    initCatchUpFixture();
    // Past 30-min window (08:35 local) with cleared triggers -> does NOT catch up
    setSchedulerTestLocalNow(2026, 6, 15, 8, 35, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_catchup_suppressed_by_manual_clock_set(void) {
    initCatchUpFixture();
    // Manual rtclock.set() at 08:10 local MUST NOT fire 08:00 catch-up
    scheduler = Scheduler();
    scheduler.begin();
    rtclock.set(2026, 6, 15, 8, 10, 0);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_catchup_midnight_wrap(void) {
    initCatchUpFixture();
    // Midnight wrap catch-up (23:50 slot caught up at 00:10 local next day)
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 1;
    cs.day_pattern = DayPattern::DAILY;
    cs.slots[0] = { 23, 50 };
    gState.mode = AppMode::PERSONALIZADO;
    setSchedulerTestLocalNow(2026, 6, 16, 0, 10, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();
}

static void test_scheduler_catchup_dst_spring_forward_skipped_slot(void) {
    initCatchUpFixture();
    // DST spring-forward skipped hour (2026-03-29 01:00 UTC) catches up a skipped slot
    gState.auto_dst = true;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 1;
    cs.day_pattern = DayPattern::DAILY;
    const DateTime springGapLocal(DateTime(2026, 3, 29, 1, 30, 0).unixtime() + (int32_t)TIMEZONE_OFFSET * 3600L);
    cs.slots[0] = { springGapLocal.hour(), springGapLocal.minute() };
    gState.mode = AppMode::PERSONALIZADO;

    setSchedulerTestUtcNow(DateTime(2026, 3, 29, 0, 59, 59).unixtime());
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    setSchedulerTestUtcNow(DateTime(2026, 3, 29, 1, 0, 0).unixtime());
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();
}

static void test_scheduler_catchup_exact_1800s_boundary(void) {
    initCatchUpFixture();
    // Exact 1800s vs 1801s catch-up boundary
    setSchedulerTestLocalNow(2026, 6, 15, 8, 30, 1);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    setSchedulerTestLocalNow(2026, 6, 15, 8, 30, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();
}

static void test_scheduler_catchup_continuous_wall_jump_within_window(void) {
    initCatchUpFixture();
    // Continuous 1-minute skip (wallJump == 120s: 07:59 -> 08:01) catches up 08:00
    setSchedulerTestLocalNow(2026, 6, 15, 7, 59, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    setSchedulerTestLocalNow(2026, 6, 15, 8, 1, 1);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();
}

static void test_scheduler_catchup_suppressed_on_clock_set_and_mode_change(void) {
    initCatchUpFixture();
    // Continuous rtclock.set() forward jump across 08:00 (without onModeChanged)
    setSchedulerTestLocalNow(2026, 6, 15, 7, 59, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    rtclock.set(2026, 6, 15, 8, 10, 1);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // onModeChanged() cancels pending catch-up
    setSchedulerTestLocalNow(2026, 6, 15, 8, 10, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.onModeChanged(false);
    setSchedulerTestLocalNow(2026, 6, 15, 8, 11, 1);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_catchup_guards_invalid_rtc_active_recovery_and_retry_abort(void) {
    initCatchUpFixture();
    // rtc_valid == false inhibits catch-up
    gState.rtc_valid = false;
    setSchedulerTestLocalNow(2026, 6, 15, 8, 15, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // Active recovery at begin() suppresses _catchUpPending
    gState.rtc_valid = true;
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    scheduler = Scheduler();
    scheduler.begin();
    TEST_ASSERT_FALSE(scheduler._catchUpPending);
    wateringCtrl.stop();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 16, 0);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // MAX_RECOVERY_RETRIES aborting AUTO stays blocked by _lastTriggerUnix
    scheduler.clearLastTriggers();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    for (int r = 1; r <= MAX_RECOVERY_RETRIES; r++) {
        setSchedulerTestLocalNow(2026, 6, 15, 8, (uint8_t)(r * 5), 0);
        wateringCtrl = WateringController();
        wateringCtrl.begin();
        TEST_ASSERT_TRUE(wateringCtrl.isActive());
    }
    setSchedulerTestLocalNow(2026, 6, 15, 8, 20, 0);
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_catchup_suppressed_after_suspension_expiry(void) {
    initCatchUpFixture();
    // Continuous suspension expiration after missed slot (08:00) must NOT catch up
    gState.suspended = true;
    gState.suspended_until = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 10, 0)).unixtime();
    setSchedulerTestLocalNow(2026, 6, 15, 7, 59, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 5, 1);
    scheduler.update();
    TEST_ASSERT_TRUE(gState.suspended);
    setSchedulerTestLocalNow(2026, 6, 15, 8, 10, 2);
    scheduler.update();
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    setSchedulerTestLocalNow(2026, 6, 15, 8, 11, 3);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_catchup_dst_fallback_boundary_and_second_pass_block(void) {
    initCatchUpFixture();
    // DST fall-back (2026-10-25): missed 1st repeated-hour slot (00:15 UTC) catches up inside 1st hour
    // at exact 1800s boundary (00:45:00 UTC), skips 1801s (00:45:01 UTC), and blocks 2nd pass (01:15 UTC)
    gState.auto_dst = true;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 1;
    cs.day_pattern = DayPattern::DAILY;
    const DateTime fallSlot15Local = RTClock::utcToLocal(DateTime(2026, 10, 25, 0, 15, 0));
    cs.slots[0] = { fallSlot15Local.hour(), fallSlot15Local.minute() };
    gState.mode = AppMode::PERSONALIZADO;

    setSchedulerTestUtcNow(DateTime(2026, 10, 25, 0, 45, 1).unixtime());
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    setSchedulerTestUtcNow(DateTime(2026, 10, 25, 0, 45, 0).unixtime());
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    setSchedulerTestUtcNow(DateTime(2026, 10, 25, 1, 15, 0).unixtime());
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_catchup_dst_spring_forward_bounds_and_pre_transition_guard(void) {
    initCatchUpFixture();
    // DST spring-forward outage bounds (+15m catches up skipped slot; +31m does not)
    // and earlier pre-transition slot already run is NOT re-triggered at the DST jump
    gState.auto_dst = true;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 1;
    cs.day_pattern = DayPattern::DAILY;
    gState.mode = AppMode::PERSONALIZADO;

    const DateTime springGap30Local(DateTime(2026, 3, 29, 1, 30, 0).unixtime() + (int32_t)TIMEZONE_OFFSET * 3600L);
    cs.slots[0] = { springGap30Local.hour(), springGap30Local.minute() };
    setSchedulerTestUtcNow(DateTime(2026, 3, 29, 1, 15, 0).unixtime());
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    scheduler.clearLastTriggers();
    setSchedulerTestUtcNow(DateTime(2026, 3, 29, 1, 31, 0).unixtime()); // >1800s
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    scheduler.clearLastTriggers();
    const DateTime preSpring45Local = RTClock::utcToLocal(DateTime(2026, 3, 29, 0, 45, 0));
    cs.slots[0] = { preSpring45Local.hour(), preSpring45Local.minute() };
    setSchedulerTestUtcNow(DateTime(2026, 3, 29, 0, 45, 0).unixtime());
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();
    setSchedulerTestUtcNow(DateTime(2026, 3, 29, 0, 59, 59).unixtime());
    scheduler.update();
    setSchedulerTestUtcNow(DateTime(2026, 3, 29, 1, 0, 0).unixtime());
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_catchup_dow_mask_midnight_wrap(void) {
    initCatchUpFixture();
    gState.auto_dst = true;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 1;
    cs.slots[0] = { 23, 50 };
    gState.mode = AppMode::PERSONALIZADO;

    // DOW_MASK midnight wrap (2026-06-14 is Sun dow=0, 2026-06-15 is Mon dow=1, 2026-06-16 is Tue dow=2)
    cs.day_pattern = DayPattern::DOW_MASK;
    cs.dow_mask = (1 << 0); // Sunday enabled, Monday disabled
    setSchedulerTestLocalNow(2026, 6, 15, 0, 10, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    scheduler.clearLastTriggers();
    cs.dow_mask = (1 << 2); // Tuesday enabled, Monday disabled -> must NOT catch up Monday 23:50
    setSchedulerTestLocalNow(2026, 6, 16, 0, 10, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_catchup_every_x_days_midnight_wrap(void) {
    initCatchUpFixture();
    gState.auto_dst = true;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 1;
    cs.slots[0] = { 23, 50 };
    gState.mode = AppMode::PERSONALIZADO;

    // EVERY_X_DAYS midnight wrap preserves custom_ref_day and respects off-cycle days
    cs.day_pattern = DayPattern::EVERY_X_DAYS;
    cs.interval_days = 3;
    const uint32_t activeDay = DateTime(2026, 6, 15, 0, 0, 0).unixtime() / 86400UL;
    gState.custom_ref_day = activeDay;
    setSchedulerTestLocalNow(2026, 6, 16, 0, 10, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT32(activeDay, gState.custom_ref_day);
    wateringCtrl.stop();

    scheduler.clearLastTriggers();
    setSchedulerTestLocalNow(2026, 6, 17, 0, 10, 0); // 2026-06-16 was off-cycle
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT32(activeDay, gState.custom_ref_day);

    gState.custom_ref_day = 0xFFFFFFFFUL;
    TEST_ASSERT_FALSE(scheduler._tryCatchUp(gState.now));
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFUL, gState.custom_ref_day);
}

static void test_scheduler_catchup_dense_slots_newest_and_overlap_guard(void) {
    initCatchUpFixture();
    gState.auto_dst = true;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    gState.mode = AppMode::PERSONALIZADO;

    // Dense custom slots (< 2h apart): picks newest missed slot and avoids exact-second collision
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 8, 20 };
    setSchedulerTestLocalNow(2026, 6, 15, 8, 25, 0);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    // Slot 1 (08:20, newest missed) fires at now (08:25), while older missed slot 0 (08:00)
    // is stamped at its own slot UTC so a subsequent reboot cannot double-water.
    TEST_ASSERT_EQUAL_UINT32(RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime(),
                             scheduler._lastTriggerUnix[0]);
    TEST_ASSERT_EQUAL_UINT32(gState.now.unix, scheduler._lastTriggerUnix[1]);
    wateringCtrl.stop();

    // Exact-second / dead-time overlap against 08:30 next slot with 15-min cycle (901s total)
    gState.zones[0].duration_min = 15;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 8, 30 };
    scheduler.clearLastTriggers();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 15, 0); // 08:15:00 + 901s >= 08:30:00 -> blocked
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    scheduler.clearLastTriggers();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 14, 0); // 08:14:00 + 901s < 08:30:00 -> allowed
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();
}

static void test_scheduler_non_manual_rtc_revisions_preserve_triggers(void) {
    storage.begin();
    gState.auto_dst = true;
    gState.mode = AppMode::MEDIO; // 08:00, 20:00
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    // 1. Forward RTC drift (>300s) after completed 08:00 slot must NOT wipe _lastTriggerUnix or catch-up double-run
    const DateTime slot08Utc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0));
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = true;
    mockRtc.mockLostPower = false;
    mockRtc.adjust(slot08Utc);
    rtclock.begin();
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    const uint32_t trig0 = scheduler._lastTriggerUnix[0];
    TEST_ASSERT_TRUE(trig0 > 0UL);
    wateringCtrl.stop();

    // Advance 5 min in software clock (08:05 local), then simulate RTC ahead by +6 min (08:11 local -> >300s drift)
    advanceMockMillis(300000UL);
    mockRtc.adjust(DateTime(slot08Utc.unixtime() + 11UL * 60UL));
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT8(8, gState.now.hour);
    TEST_ASSERT_EQUAL_UINT8(11, gState.now.min);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT32(trig0, scheduler._lastTriggerUnix[0]);

    // 2. Transient I2C glitch + hotplug OSF restore during October DST fall-back preserves sched_tr
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    const DateTime fallSlot15Local = RTClock::utcToLocal(DateTime(2026, 10, 25, 0, 15, 0));
    cs.slots[0] = { fallSlot15Local.hour(), fallSlot15Local.minute() };
    gState.mode = AppMode::PERSONALIZADO;

    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = true;
    mockRtc.mockLostPower = false;
    mockRtc.adjust(DateTime(2026, 10, 25, 0, 15, 0)); // 1st repeated-hour pass
    rtclock.begin();
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.clearLastTriggers();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    const uint32_t dstTrig = scheduler._lastTriggerUnix[0];
    TEST_ASSERT_EQUAL_UINT32(DateTime(2026, 10, 25, 0, 15, 0).unixtime(), dstTrig);
    wateringCtrl.stop();

    // Simulate RTC drop + hotplug OSF restore at 00:30 UTC (preserves revision() and manualRevision())
    rtclock._found = false;
    mockRtc.mockLostPower = true;
    advanceMockMillis(900000UL); // +15 min -> 00:30 UTC
    rtclock.update();
    scheduler.update();
    TEST_ASSERT_EQUAL_UINT32(dstTrig, scheduler._lastTriggerUnix[0]);

    // 45 min later at 01:15 UTC: repeated hour must STILL be blocked
    advanceMockMillis(2700000UL);
    mockRtc.adjust(DateTime(2026, 10, 25, 1, 15, 0));
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT8(fallSlot15Local.hour(), gState.now.hour);
    TEST_ASSERT_EQUAL_UINT8(fallSlot15Local.minute(), gState.now.min);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // 3. Cold-boot with absent RTC followed by hotplug must preserve persisted NVS sched_tr before catch-up
    gState.mode = AppMode::MEDIO;
    uint32_t savedTr[MAX_SLOTS_PER_MODE] = { slot08Utc.unixtime(), 0, 0, 0 }; // 08:00 local already ran
    storage.saveLastTriggers(savedTr, MAX_SLOTS_PER_MODE);

    gState.rtc_valid = false;
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = false;
    rtclock.begin();
    scheduler = Scheduler();
    scheduler.begin(); // loads savedTr from NVS, _catchUpPending = true

    // Hotplug RTC at 08:10 local (within 30-min catch-up window of 08:00)
    mockRtc.mockPresent = true;
    mockRtc.mockLostPower = false;
    mockRtc.adjust(DateTime(slot08Utc.unixtime() + 10UL * 60UL));
    advanceMockMillis(35000UL);
    rtclock.update();
    TEST_ASSERT_TRUE(gState.rtc_valid);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT32(savedTr[0], scheduler._lastTriggerUnix[0]);
}

static void test_scheduler_spring_forward_next_unix_no_zones_and_same_min_jump(void) {
    storage.begin();
    rtclock = RTClock();
    mockRtc.resetMock();
    rtclock.begin();
    gState.auto_dst = true;

    // 1. getNextCycleUnix() matches _tryCatchUp() spring-forward transition instant (01:00 UTC for skipped slot)
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    const DateTime springGap45Local(DateTime(2026, 3, 29, 1, 45, 0).unixtime() + (int32_t)TIMEZONE_OFFSET * 3600L);
    cs.slots[0] = { springGap45Local.hour(), springGap45Local.minute() };
    gState.mode = AppMode::PERSONALIZADO;

    setSchedulerTestUtcNow(DateTime(2026, 3, 29, 0, 30, 0).unixtime());
    uint32_t nextUnix = scheduler.getNextCycleUnix(gState.now);
    TEST_ASSERT_EQUAL_UINT32(DateTime(2026, 3, 29, 1, 0, 0).unixtime(), nextUnix);

    // 2. Exact-minute slot with all zones disabled does NOT write sched_tr to NVS
    for (int i = 0; i < NUM_ZONES; i++) gState.zones[i].enabled = false;
    gState.mode = AppMode::MEDIO; // 08:00, 20:00
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.clearLastTriggers();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 0);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT32(0UL, scheduler._lastTriggerUnix[0]);
    uint32_t persisted[MAX_SLOTS_PER_MODE] = { 99, 99, 99, 99 };
    storage.loadLastTriggers(persisted, MAX_SLOTS_PER_MODE);
    TEST_ASSERT_EQUAL_UINT32(0UL, persisted[0]);

    // 3. Exact 60-minute mid-minute clock jump (07:00:15 -> 08:00:15, same min & sec) evaluates new hour slot immediately
    gState.zones[0] = { "Z1", true, 5 };
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = true;
    mockRtc.mockLostPower = false;
    mockRtc.adjust(RTClock::localToUtc(DateTime(2026, 6, 15, 7, 0, 15)));
    rtclock.begin();
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // Jump exactly +60 min (same min=0, same sec=15) via rtclock.set()
    rtclock.set(2026, 6, 15, 8, 0, 15);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // 4. Mid-run I2C recovery via rtclock.begin() jumping exactly +60 min (19:00:15 -> 20:00:15, same min)
    //    must bump revision() and evaluate 20:00 immediately without clearing sched_tr
    mockRtc.adjust(RTClock::localToUtc(DateTime(2026, 6, 15, 19, 0, 15)));
    rtclock.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    const uint32_t savedTrig = scheduler._lastTriggerUnix[0];
    mockRtc.adjust(RTClock::localToUtc(DateTime(2026, 6, 15, 20, 0, 15)));
    rtclock.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT32(savedTrig, scheduler._lastTriggerUnix[0]);
    wateringCtrl.stop();
}

static void test_scheduler_setup_guard_dst_fallback_next_and_start_bounds(void) {
    storage.begin();
    gState.auto_dst = true;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    // 1. Automatic scheduling and catch-up must stay inhibited while setup_done == false
    gState.setup_done = false;
    gState.mode = AppMode::MEDIO; // 08:00, 20:00
    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 0);
    scheduler = Scheduler();
    scheduler.begin();
    TEST_ASSERT_FALSE(scheduler._catchUpPending);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // Even inside the 30-min catch-up window, setup_done == false must not fire
    setSchedulerTestLocalNow(2026, 6, 15, 8, 10, 0);
    scheduler._catchUpPending = true;
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // Once setup completes and onModeChanged() runs, subsequent exact-minute slots fire normally
    gState.setup_done = true;
    scheduler.onModeChanged(false);
    setSchedulerTestLocalNow(2026, 6, 15, 20, 0, 0);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // 2. computeNext() skips already-triggered October DST fall-back slot during the repeated hour,
    //    and isCycleExpired() honors persisted NVS sched_tr even when called before scheduler.begin()
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    const DateTime fallSlot30Local = RTClock::utcToLocal(DateTime(2026, 10, 25, 0, 30, 0));
    cs.slots[0] = { fallSlot30Local.hour(), fallSlot30Local.minute() };
    gState.mode = AppMode::PERSONALIZADO;

    const uint32_t firstPassUtc = DateTime(2026, 10, 25, 0, 30, 0).unixtime();
    setSchedulerTestUtcNow(firstPassUtc);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.clearLastTriggers();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // After fall-back to 01:05 UTC, 2nd pass at 01:30 UTC will be blocked -> next must advance to next day
    const uint32_t secondPassUtc = DateTime(2026, 10, 25, 1, 5, 0).unixtime();
    setSchedulerTestUtcNow(secondPassUtc);
    uint8_t nextH = 0, nextM = 0;
    uint32_t nextDay = 0;
    TEST_ASSERT_TRUE(scheduler.computeNext(AppMode::PERSONALIZADO, gState.now, nextH, nextM, &nextDay, false));
    const DateTime expectedNextDay(DateTime(fallSlot30Local.year(), fallSlot30Local.month(), fallSlot30Local.day(), 0, 0, 0).unixtime() + 86400UL);
    DateTime nextDt(nextDay * 86400UL);
    TEST_ASSERT_EQUAL_UINT8(expectedNextDay.day(), nextDt.day());
    TEST_ASSERT_EQUAL_UINT8(fallSlot30Local.hour(), nextH);
    TEST_ASSERT_EQUAL_UINT8(fallSlot30Local.minute(), nextM);

    // Simulate cold reboot boot order: fresh Scheduler (before begin()) queried by wateringCtrl.begin()->isCycleExpired()
    scheduler = Scheduler();
    TEST_ASSERT_FALSE(scheduler.isCycleExpired(firstPassUtc, gState.now, 600));

    // 3. isCycleExpired() rejects pre-2020 and post-2099 start_unix safely (guards RTClib underflow)
    setSchedulerTestLocalNow(2026, 6, 15, 10, 0, 0);
    TEST_ASSERT_TRUE(scheduler.isCycleExpired(0UL, gState.now, 300));
    TEST_ASSERT_TRUE(scheduler.isCycleExpired(1000UL, gState.now, 300));
    TEST_ASSERT_TRUE(scheduler.isCycleExpired(4102444800UL, gState.now, 300));
}

static void test_scheduler_cycle_expired_respects_suspension_and_zero_zones(void) {
    storage.begin();
    gState.auto_dst = true;
    gState.setup_done = true;
    gState.mode = AppMode::INTENSO; // 07:00, 13:00, 19:00
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;
    scheduler = Scheduler();

    const uint32_t startUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 12, 45, 0)).unixtime();
    setSchedulerTestLocalNow(2026, 6, 15, 12, 50, 0);

    // 1. Without suspension, 13:00 auto slot is 10 min away (< 2h SAFETY_GAP_SEC) -> expired
    gState.suspended = false;
    gState.suspended_until = 0;
    TEST_ASSERT_TRUE(scheduler.isCycleExpired(startUtc, gState.now, 600));

    // 2. With 5-day suspension active, 13:00 will NOT run -> manual recovery is NOT expired
    gState.suspended = true;
    gState.suspended_until = gState.now.unix + 5UL * 86400UL;
    TEST_ASSERT_FALSE(scheduler.isCycleExpired(startUtc, gState.now, 600));

    // 3. Even if blackout spanned 13:00 while suspended, 13:00 did not run -> still NOT expired
    setSchedulerTestLocalNow(2026, 6, 15, 13, 5, 0);
    TEST_ASSERT_FALSE(scheduler.isCycleExpired(startUtc, gState.now, 600));

    // 4. Suspension expiring at 13:00:30 (same minute as 13:00 slot!) -> 13:00 WILL fire -> expired
    setSchedulerTestLocalNow(2026, 6, 15, 12, 50, 0);
    const uint32_t slot13Utc = RTClock::localToUtc(DateTime(2026, 6, 15, 13, 0, 0)).unixtime();
    gState.suspended_until = slot13Utc + 30UL;
    TEST_ASSERT_TRUE(scheduler.isCycleExpired(startUtc, gState.now, 600));

    // 5. Suspension expiring at 13:05 (past 13:00, next unsuspended slot is 19:00 > 12:50+10m+2h) -> NOT expired
    gState.suspended_until = slot13Utc + 300UL;
    TEST_ASSERT_FALSE(scheduler.isCycleExpired(startUtc, gState.now, 600));

    // 6. When all zones are disabled, no auto cycle can execute -> NOT expired (e.g. CUSTOM manual recovery)
    gState.suspended = false;
    gState.suspended_until = 0;
    for (int i = 0; i < NUM_ZONES; i++) {
        gState.zones[i].enabled = false;
        gState.zones[i].duration_min = 0;
    }
    TEST_ASSERT_FALSE(Scheduler::hasEnabledZones());
    TEST_ASSERT_FALSE(scheduler.isCycleExpired(startUtc, gState.now, 600));
}

static void finishActiveWateringNaturally(void) {
    for (int guard = 0; guard < 16 && wateringCtrl.isActive(); guard++) {
        advanceMockMillis(RELAY_DEADTIME_MS + 1UL);
        wateringCtrl.update();
        if (!wateringCtrl.isActive()) break;
        advanceMockMillis(20UL * 60000UL + ZONE_WAIT_DELAY_MS + 100UL);
        wateringCtrl.update();
    }
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_collision_defers_after_test_and_custom_runs(void) {
    // 1. 5 s TEST overlapping 08:00 defers and triggers AUTO immediately after TEST ends
    scheduler = Scheduler();
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    setSchedulerTestLocalNow(2026, 6, 15, 7, 59, 58);
    scheduler.begin();

    TEST_ASSERT_TRUE(wateringCtrl.startTest(0));
    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 0);
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_FALSE(scheduler.hasSkippedSlot());
    TEST_ASSERT_EQUAL(WaterTrigger::TEST, wateringCtrl.activeTrigger());

    // TEST finishes naturally at 08:00:03 -> next second tick catches up 08:00 AUTO
    finishActiveWateringNaturally();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 4);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl.activeTrigger());
    TEST_ASSERT_FALSE(scheduler.hasSkippedSlot());
    wateringCtrl.stop();

    // 2. CUSTOM spanning multiple minutes (07:58..08:04) preserves deferral across minute rollovers
    scheduler = Scheduler();
    storage.clear();
    setSchedulerTestLocalNow(2026, 6, 15, 7, 58, 0);
    scheduler.begin();
    bool sel[NUM_ZONES] = { false, false, false, true };
    TEST_ASSERT_TRUE(wateringCtrl.startCustom(sel, 6));

    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 0);
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);

    // Minute rollovers while CUSTOM is still running must NOT drop deferral
    setSchedulerTestLocalNow(2026, 6, 15, 8, 1, 1);
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);
    setSchedulerTestLocalNow(2026, 6, 15, 8, 3, 2);
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);

    // CUSTOM finishes naturally at 08:04:00 -> catches up 08:00 AUTO
    finishActiveWateringNaturally();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 4, 3);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl.activeTrigger());
    wateringCtrl.stop();

    // 3. CUSTOM running past SCHED_CATCHUP_WINDOW_S (>30 min) records skipped indicator instead
    scheduler = Scheduler();
    storage.clear();
    setSchedulerTestLocalNow(2026, 6, 15, 7, 55, 0);
    scheduler.begin();
    TEST_ASSERT_TRUE(wateringCtrl.startCustom(sel, 20));
    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 0);
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);
    finishActiveWateringNaturally();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 35, 1);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(scheduler.hasSkippedSlot());
    TEST_ASSERT_EQUAL_UINT8(8, scheduler.skippedHour());
    TEST_ASSERT_EQUAL_UINT8(0, scheduler.skippedMin());
}

static void test_scheduler_collision_manual_sets_skipped_indicator_no_double_water(void) {
    scheduler = Scheduler();
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    setSchedulerTestLocalNow(2026, 6, 15, 7, 58, 0);
    scheduler.begin();

    // Full MANUAL General overlaps 08:00 -> must NOT double-water after it finishes
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 0);
    scheduler.update();
    TEST_ASSERT_FALSE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_TRUE(scheduler.hasSkippedSlot());
    TEST_ASSERT_EQUAL_UINT8(8, scheduler.skippedHour());
    TEST_ASSERT_EQUAL_UINT8(0, scheduler.skippedMin());

    wateringCtrl.stop();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 5, 1);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(scheduler.hasSkippedSlot());

    // Cleared once next scheduled AUTO run fires (20:00)
    setSchedulerTestLocalNow(2026, 6, 15, 20, 0, 0);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_FALSE(scheduler.hasSkippedSlot());
    wateringCtrl.stop();

    // TEST overlapping a slot with zero enabled zones must NOT arm defer or skipped indicator
    scheduler = Scheduler();
    storage.clear();
    for (int i = 0; i < NUM_ZONES; i++) {
        gState.zones[i].enabled = false;
        gState.zones[i].duration_min = 0;
    }
    setSchedulerTestLocalNow(2026, 6, 16, 7, 59, 58);
    scheduler.begin();
    TEST_ASSERT_TRUE(wateringCtrl.startTest(0));
    setSchedulerTestLocalNow(2026, 6, 16, 8, 0, 0);
    scheduler.update();
    TEST_ASSERT_FALSE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_FALSE(scheduler.hasSkippedSlot());
    wateringCtrl.stop();
}

static void test_scheduler_dst_catchup_collision_and_superseded_defer_logging(void) {
    // 1. Spring-forward DST jump skipping custom slot during active TEST defers and runs after TEST
    gState.auto_dst = true;
    gState.mode = AppMode::PERSONALIZADO;
    gState.setup_done = true;
    gState.suspended = false;
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    const uint8_t skipH = (uint8_t)((1 + TIMEZONE_OFFSET + 24) % 24);
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    cs.slots[0] = { skipH, 30 };

    // 2026-03-29 00:59:59 UTC (1 s before EU spring-forward)
    const uint32_t preJumpUtc = DateTime(2026, 3, 29, 0, 59, 59).unixtime();
    auto setUtcNow = [](uint32_t utc) {
        gState.rtc_valid = true;
        DateTime loc = RTClock::utcToLocal(DateTime(utc));
        gState.now = { loc.year(), loc.month(), loc.day(), loc.hour(), loc.minute(), loc.second(),
                       loc.dayOfTheWeek(), utc };
    };
    setUtcNow(preJumpUtc);
    scheduler.begin();
    scheduler.update();

    TEST_ASSERT_TRUE(wateringCtrl.startTest(0));
    // Tick across spring-forward to 01:00:00 UTC (local jumps +1h, skipping skipH:30)
    setUtcNow(preJumpUtc + 1UL);
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_EQUAL_UINT8(skipH, scheduler._collisionHour);
    TEST_ASSERT_EQUAL_UINT8(30, scheduler._collisionMin);

    // Once TEST finishes naturally, deferred DST-skipped slot executes automatically
    finishActiveWateringNaturally();
    setUtcNow(preJumpUtc + 6UL);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl.activeTrigger());
    TEST_ASSERT_FALSE(scheduler.hasSkippedSlot());
    wateringCtrl.stop();

    // 2. Spring-forward DST jump skipping slot during active MANUAL marks skipped without double-water
    scheduler = Scheduler();
    storage.clear();
    setUtcNow(preJumpUtc);
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    setUtcNow(preJumpUtc + 1UL);
    scheduler.update();
    TEST_ASSERT_FALSE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_TRUE(scheduler.hasSkippedSlot());
    TEST_ASSERT_EQUAL_UINT8(skipH, scheduler.skippedHour());
    TEST_ASSERT_EQUAL_UINT8(30, scheduler.skippedMin());
    wateringCtrl.stop();

    // 3. Two custom slots colliding with a long CUSTOM run logs the superseded earlier slot
    scheduler = Scheduler();
    storage.clear();
    cs.slot_count = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 8, 10 };
    setSchedulerTestLocalNow(2026, 6, 15, 7, 59, 59);
    scheduler.begin();
    bool customSel[NUM_ZONES] = { true, false, false, false };
    TEST_ASSERT_TRUE(wateringCtrl.startCustom(customSel, 20));

    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 0);
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_EQUAL_UINT8(8, scheduler._collisionHour);
    TEST_ASSERT_EQUAL_UINT8(0, scheduler._collisionMin);

    setSchedulerTestLocalNow(2026, 6, 15, 8, 9, 59);
    scheduler.update();
    Serial.reset();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 10, 0);
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_EQUAL_UINT8(8, scheduler._collisionHour);
    TEST_ASSERT_EQUAL_UINT8(10, scheduler._collisionMin);
#if LOG_LEVEL >= LVL_WARN
    char skipMsg[96];
    snprintf(skipMsg, sizeof(skipMsg), TXT_LOG_SCHED_COLLISION_SKIP, 8, 0);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(skipMsg) != std::string::npos);
#endif
    wateringCtrl.stop();

    // 4. Deferred slot superseded by a later slot firing directly also logs COLLISION_SKIP
    scheduler = Scheduler();
    storage.clear();
    cs.slot_count = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 8, 10 };
    setSchedulerTestLocalNow(2026, 6, 15, 7, 59, 59);
    scheduler.begin();
    TEST_ASSERT_TRUE(wateringCtrl.startCustom(customSel, 10));

    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 0);
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_EQUAL_UINT8(8, scheduler._collisionHour);
    TEST_ASSERT_EQUAL_UINT8(0, scheduler._collisionMin);

    // CUSTOM still running at 08:09:59, finishes right before 08:10:00 -> slot 1 fires directly and logs superseded 08:00
    setSchedulerTestLocalNow(2026, 6, 15, 8, 9, 59);
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);
    finishActiveWateringNaturally();
    Serial.reset();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 10, 0);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_FALSE(scheduler._collisionCatchUpPending);
#if LOG_LEVEL >= LVL_WARN
    char directSkipMsg[96];
    snprintf(directSkipMsg, sizeof(directSkipMsg), TXT_LOG_SCHED_COLLISION_SKIP, 8, 0);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(directSkipMsg) != std::string::npos);
#endif
    wateringCtrl.stop();
}

static void test_scheduler_compute_next_october_dst_fallback_second_pass(void) {
    // 2026-10-25 is the EU October DST fall-back Sunday (transition at 01:00 UTC).
    // At 00:45 UTC (Pass 1 of the repeated hour), the local hour repeats at 01:45 UTC (Pass 2).
    gState.auto_dst = true;
    gState.mode = AppMode::PERSONALIZADO;

    DateTime pass1Utc(2026, 10, 25, 0, 45, 0);
    DateTime pass1Local = RTClock::utcToLocal(pass1Utc);
    const uint8_t repHour = pass1Local.hour();
    const uint32_t today1970 = DateTime(pass1Local.year(), pass1Local.month(), pass1Local.day(), 0, 0, 0).unixtime() / 86400UL;

    SystemTime stPass1 = {
        pass1Local.year(), pass1Local.month(), pass1Local.day(),
        pass1Local.hour(), pass1Local.minute(), 0,
        pass1Local.dayOfTheWeek(), pass1Utc.unixtime()
    };

    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::EVERY_X_DAYS;
    cs.interval_days = 1;
    cs.slot_count = 1;
    cs.slots[0] = { repHour, 30 };
    gState.custom_ref_day = today1970;
    scheduler.clearLastTriggers();

    // 1. Un-fired slot earlier in the repeated hour MUST be scheduled for today's Pass 2 (01:30 UTC)
    uint8_t nextH = 0, nextM = 0;
    uint32_t nextDay = 0;
    TEST_ASSERT_TRUE(scheduler.computeNext(AppMode::PERSONALIZADO, stPass1, nextH, nextM, &nextDay, false));
    TEST_ASSERT_EQUAL_UINT32(today1970, nextDay);
    TEST_ASSERT_EQUAL_UINT8(repHour, nextH);
    TEST_ASSERT_EQUAL_UINT8(30, nextM);
    TEST_ASSERT_EQUAL_UINT32(DateTime(2026, 10, 25, 1, 30, 0).unixtime(),
                             scheduler.getNextCycleUnix(stPass1));

    // 2. If slot already fired in Pass 1 (00:30 UTC), Pass 2 is suppressed -> advances to tomorrow
    scheduler._lastTriggerUnix[0] = DateTime(2026, 10, 25, 0, 30, 0).unixtime();
    TEST_ASSERT_TRUE(scheduler.computeNext(AppMode::PERSONALIZADO, stPass1, nextH, nextM, &nextDay, false));
    TEST_ASSERT_EQUAL_UINT32(today1970 + 1UL, nextDay);

    // 3. Ordering: un-fired Pass-1 slot (:50 = 00:50 UTC) must beat un-fired Pass-2 slot (:30 = 01:30 UTC)
    scheduler.clearLastTriggers();
    cs.slot_count = 2;
    cs.slots[0] = { repHour, 30 };
    cs.slots[1] = { repHour, 50 };
    TEST_ASSERT_TRUE(scheduler.computeNext(AppMode::PERSONALIZADO, stPass1, nextH, nextM, &nextDay, false));
    TEST_ASSERT_EQUAL_UINT32(today1970, nextDay);
    TEST_ASSERT_EQUAL_UINT8(repHour, nextH);
    TEST_ASSERT_EQUAL_UINT8(50, nextM);

    // 4. In Pass 2 (01:45 UTC), :30 is genuinely in the past -> advances to tomorrow
    cs.slot_count = 1;
    DateTime pass2Utc(2026, 10, 25, 1, 45, 0);
    DateTime pass2Local = RTClock::utcToLocal(pass2Utc);
    SystemTime stPass2 = {
        pass2Local.year(), pass2Local.month(), pass2Local.day(),
        pass2Local.hour(), pass2Local.minute(), 0,
        pass2Local.dayOfTheWeek(), pass2Utc.unixtime()
    };
    TEST_ASSERT_TRUE(scheduler.computeNext(AppMode::PERSONALIZADO, stPass2, nextH, nextM, &nextDay, false));
    TEST_ASSERT_EQUAL_UINT32(today1970 + 1UL, nextDay);

    // 5. With auto_dst == false, no repeated hour exists -> advances to tomorrow
    gState.auto_dst = false;
    TEST_ASSERT_TRUE(scheduler.computeNext(AppMode::PERSONALIZADO, stPass1, nextH, nextM, &nextDay, false));
    TEST_ASSERT_EQUAL_UINT32(today1970 + 1UL, nextDay);
}

static void test_scheduler_begin_preserves_custom_collision_catchup_after_blackout(void) {
    // User starts a CUSTOM run at 08:00:05 while the 08:00 auto slot (MEDIO) has not fired;
    // blackout happens at 08:05 and power returns at 08:06 -> wateringCtrl resumes CUSTOM
    // (next slot from 08:00:05 is 20:00), and scheduler.begin() must re-arm
    // _collisionCatchUpPending so 08:00 catches up once CUSTOM finishes.
    gState.setup_done = true;
    gState.suspended = false;
    gState.mode = AppMode::MEDIO; // slots 08:00, 20:00
    gState.zones[0] = { "Entrada", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 5);
    scheduler.clearLastTriggers();
    bool customSel[NUM_ZONES] = { true, false, false, false };
    TEST_ASSERT_TRUE(wateringCtrl.startCustom(customSel, 10));

    // Simulate reboot at 08:06 (within 30-min catch-up window, CUSTOM resumes from NVS)
    setSchedulerTestLocalNow(2026, 6, 15, 8, 6, 0);
    wateringCtrl = WateringController();
    scheduler = Scheduler();
    scheduler.loadTriggers();
    wateringCtrl.begin();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::CUSTOM, wateringCtrl.activeTrigger());

    scheduler.begin();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_EQUAL_UINT8(8, scheduler._collisionHour);
    TEST_ASSERT_EQUAL_UINT8(0, scheduler._collisionMin);

    // Once CUSTOM finishes naturally at 08:08, the deferred 08:00 AUTO slot immediately catches up
    finishActiveWateringNaturally();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 8, 1);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl.activeTrigger());
    TEST_ASSERT_FALSE(scheduler._collisionCatchUpPending);
    wateringCtrl.stop();
}

static void test_scheduler_setup_incomplete_does_not_persist_custom_ref_day(void) {
    storage.clear();
    gState.setup_done = false;
    gState.mode = AppMode::PERSONALIZADO;
    gState.custom_ref_day = 0xFFFFFFFFUL;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.interval_days = 3;
    cs.slot_count = 1;
    cs.slots[0] = { 6, 0 };
    setSchedulerTestLocalNow(2026, 6, 15, 5, 0, 0);

    // Neither begin() nor refreshNext() may mutate custom_ref_day or write NVS while setup_done == false
    scheduler = Scheduler();
    scheduler.begin();
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFUL, gState.custom_ref_day);
    TEST_ASSERT_EQUAL_UINT8(6, gState.next_hour);
    TEST_ASSERT_EQUAL_UINT8(0, gState.next_min);
    TEST_ASSERT_EQUAL(0, (int)prefs.getBytesLength("cfg"));

    TEST_ASSERT_TRUE(scheduler.refreshNext());
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFUL, gState.custom_ref_day);
    TEST_ASSERT_EQUAL(0, (int)prefs.getBytesLength("cfg"));

    // Once setup completes, refreshNext() initializes and persists custom_ref_day cleanly
    gState.setup_done = true;
    TEST_ASSERT_TRUE(scheduler.refreshNext());
    TEST_ASSERT_NOT_EQUAL(0xFFFFFFFFUL, gState.custom_ref_day);
    TEST_ASSERT_GREATER_THAN(0, (int)prefs.getBytesLength("cfg"));
}

static void test_scheduler_backward_rtc_resync_does_not_retrigger_or_false_skip(void) {
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO; // 08:00, 20:00
    gState.suspended = false;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    // 08:00 fires at 08:00:05 (delta = +5 s due to a brief stall/catch-up)
    setSchedulerTestLocalNow(2026, 6, 15, 7, 59, 58);
    scheduler.begin();
    scheduler.update();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 5);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_FALSE(scheduler.hasSkippedSlot());

    // Non-manual RTC poll pulls clock backward to 07:59:59 (before 08:00:00)
    setSchedulerTestLocalNow(2026, 6, 15, 7, 59, 59);
    scheduler.update();

    // computeNext() must NOT re-display Today 08:00 while already triggered
    uint8_t nh = 0, nm = 0;
    TEST_ASSERT_TRUE(scheduler.computeNext(gState.mode, gState.now, nh, nm, nullptr, false));
    TEST_ASSERT_EQUAL_UINT8(20, nh);
    TEST_ASSERT_EQUAL_UINT8(0, nm);

    // Clock crosses 08:00:00 again while AUTO is still running -> must NOT raise false "Skipped 08:00"
    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 0);
    scheduler.update();
    TEST_ASSERT_FALSE(scheduler.hasSkippedSlot());

    // Even if user stops watering and RTC drifts backward again to 07:59:58 -> 08:00:00,
    // symmetric duplicate guard blocks a duplicate watering cycle.
    wateringCtrl.stop();
    setSchedulerTestLocalNow(2026, 6, 15, 7, 59, 58);
    scheduler.update();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 0);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_FALSE(scheduler.hasSkippedSlot());
}

static void test_scheduler_dst_fallback_catchup_no_self_collision_and_no_phantom_shadow(void) {
    gState.auto_dst = true;
    gState.setup_done = true;
    gState.suspended = false;
    gState.mode = AppMode::PERSONALIZADO;

    auto setUtcNow = [](uint32_t utc) {
        gState.rtc_valid = true;
        DateTime loc = RTClock::utcToLocal(DateTime(utc));
        gState.now = { loc.year(), loc.month(), loc.day(), loc.hour(), loc.minute(), loc.second(),
                       loc.dayOfTheWeek(), utc };
    };

    // 1. Finding #10: EU October DST fall-back Pass 1 (2026-10-25):
    //    Slot 0 sits at local fall-back hour :00 with a 60-min cycle (3 x 20 min).
    //    Missing it by 5 min (Pass 1 :05) leaves 55 min until Pass 2 (:00 again),
    //    which must NOT self-collide and abort the catch-up!
    const uint8_t fbHour = (uint8_t)((1 + TIMEZONE_OFFSET + 24) % 24);
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    cs.slots[0] = { fbHour, 0 };
    gState.zones[0] = { "Z1", true, 20 };
    gState.zones[1] = { "Z2", true, 20 };
    gState.zones[2] = { "Z3", true, 20 };
    gState.zones[3] = { "Z4", false, 0 };

    // 2026-10-25 00:05:00 UTC is Pass 1 of the repeated hour (local fbHour:05)
    const uint32_t pass1_05Utc = DateTime(2026, 10, 25, 0, 5, 0).unixtime();
    setUtcNow(pass1_05Utc);
    scheduler = Scheduler();
    storage.clear();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl.activeTrigger());
    wateringCtrl.stop();

    // 2. Finding #11: EU October DST fall-back Pass 2 (2026-10-25 01:05:00 UTC = local fbHour:05 Pass 2):
    //    Slot 0 = fbHour:00 ALREADY ran in Pass 1 (00:00 UTC).
    //    Slot 1 = fbHour:50 was MISSED in Pass 1 (00:50 UTC, age = 15 min <= 30 min).
    //    _findCatchUpSlot() must skip the Pass-2 phantom of slot 0 (age 5 min) and catch up slot 1!
    cs.slot_count = 2;
    cs.slots[0] = { fbHour, 0 };
    cs.slots[1] = { fbHour, 50 };
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    const uint32_t pass1_00Utc = DateTime(2026, 10, 25, 0, 0, 0).unixtime();
    const uint32_t pass2_05Utc = DateTime(2026, 10, 25, 1, 5, 0).unixtime();
    scheduler = Scheduler();
    storage.clear();
    uint32_t savedTr[MAX_SLOTS_PER_MODE] = { pass1_00Utc, 0, 0, 0 };
    storage.saveLastTriggers(savedTr, MAX_SLOTS_PER_MODE);

    setUtcNow(pass2_05Utc);
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl.activeTrigger());
    TEST_ASSERT_EQUAL_UINT32(pass2_05Utc, scheduler._lastTriggerUnix[1]);
    wateringCtrl.stop();
}

static void test_scheduler_refresh_next_before_dst_spring_forward_preserves_catchup(void) {
    // Finding #12: calling refreshNext() during the minute right before EU spring-forward
    // must initialize _prevLocalWallUnix so the +1h wall jump still arms _catchUpPending.
    gState.auto_dst = true;
    gState.setup_done = true;
    gState.suspended = false;
    gState.mode = AppMode::PERSONALIZADO;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    const uint8_t skipH = (uint8_t)((1 + TIMEZONE_OFFSET + 24) % 24);
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    cs.slots[0] = { skipH, 30 };

    auto setUtcNow = [](uint32_t utc) {
        gState.rtc_valid = true;
        DateTime loc = RTClock::utcToLocal(DateTime(utc));
        gState.now = { loc.year(), loc.month(), loc.day(), loc.hour(), loc.minute(), loc.second(),
                       loc.dayOfTheWeek(), utc };
    };

    // 2026-03-29 00:59:30 UTC (30 s before EU spring-forward)
    const uint32_t preJumpUtc = DateTime(2026, 3, 29, 0, 59, 30).unixtime();
    setUtcNow(preJumpUtc);
    scheduler = Scheduler();
    storage.clear();
    scheduler.begin();
    TEST_ASSERT_TRUE(scheduler.refreshNext()); // e.g. CANCEL_SUSP or mode edit at 00:59:30

    // Roll over across spring-forward to 01:00:00 UTC (local jumps +1h, skipping skipH:30)
    setUtcNow(DateTime(2026, 3, 29, 1, 0, 0).unixtime());
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl.activeTrigger());
    wateringCtrl.stop();
}

static void test_scheduler_suspension_expiry_stamps_suppressed_slots_across_reboot(void) {
    // Finding #13: suspension expires at 08:05 after suppressing 08:00; reboot at 08:15
    // must NOT retroactively fire 08:00 via catch-up!
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO; // 08:00, 20:00
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    const uint32_t suspEndUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 5, 0)).unixtime();
    gState.suspended = true;
    gState.suspended_until = suspEndUtc;

    setSchedulerTestLocalNow(2026, 6, 15, 8, 5, 0);
    scheduler = Scheduler();
    storage.clear();
    scheduler.begin();
    scheduler.update(); // suspension expires normally at 08:05
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // Simulate reboot at 08:15 (within 30-min catch-up window of 08:00)
    scheduler = Scheduler();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 15, 0);
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_explicit_stop_cancels_deferred_collision_catchup(void) {
    // H-1: Explicit stop() during TEST/CUSTOM with a deferred AUTO collision must NOT
    // re-energize relays on the next second, must set skipped indicator, and must block reboot catch-up.
    initCatchUpFixture();
    gState.mode = AppMode::MEDIO; // 08:00, 20:00
    setSchedulerTestLocalNow(2026, 6, 15, 7, 59, 55);
    scheduler.begin();
    scheduler.update();

    TEST_ASSERT_TRUE(wateringCtrl.startTest(0));
    TEST_ASSERT_TRUE(wateringCtrl.isActive());

    // 08:00 arrives during TEST -> deferred collision
    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 0);
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);

    // User explicitly stops TEST at 08:00:03
    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 3);
    wateringCtrl.stop();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_FALSE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_TRUE(scheduler.hasSkippedSlot());
    TEST_ASSERT_EQUAL_UINT8(8, scheduler.skippedHour());
    TEST_ASSERT_EQUAL_UINT8(0, scheduler.skippedMin());

    // Next second: relays MUST stay OFF
    setSchedulerTestLocalNow(2026, 6, 15, 8, 0, 4);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // Reboot 10 min later (within 30-min catch-up): 08:00 was stamped -> still must NOT fire
    scheduler = Scheduler();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 10, 0);
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_mode_change_stamps_recent_slots_and_preserves_custom_dst_guard(void) {
    // H-2: Switching MEDIO -> FRACO or enabling a mode after 08:00 must not retroactively fire 08:00 on reboot;
    // editing an unrelated PERSONALIZADO slot on DST fall-back night must preserve Pass-1 guard on slot 0.
    initCatchUpFixture();
    gState.mode = AppMode::DESATIVADO;
    setSchedulerTestLocalNow(2026, 6, 15, 8, 10, 0);
    scheduler.begin();

    // Enable MEDIO at 08:10 -> 08:00 already passed within 30 min -> stamped
    gState.mode = AppMode::MEDIO;
    scheduler.onModeChanged();

    // Reboot at 08:15 -> must NOT retroactively fire 08:00
    scheduler = Scheduler();
    setSchedulerTestLocalNow(2026, 6, 15, 8, 15, 0);
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // DST fall-back night: Oct 25, 2026 (00:00..00:59 UTC is Pass 1, 01:00..01:59 UTC is Pass 2)
    gState.auto_dst = true;
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.interval_days = 1;
    cs.slot_count = 2;
    const DateTime pass1Local = RTClock::utcToLocal(DateTime(2026, 10, 25, 0, 30, 0));
    const uint8_t repHour = pass1Local.hour();
    cs.slots[0] = { repHour, 30 };
    cs.slots[1] = { 19, 0 };
    DateTime dayStart(pass1Local.year(), pass1Local.month(), pass1Local.day(), 0, 0, 0);
    gState.custom_ref_day = dayStart.unixtime() / 86400UL;
    scheduler.clearLastTriggers();

    // Trigger Pass 1 at 00:30 UTC
    DateTime p1Utc(2026, 10, 25, 0, 30, 0);
    DateTime p1Loc = RTClock::utcToLocal(p1Utc);
    gState.now = { p1Loc.year(), p1Loc.month(), p1Loc.day(), p1Loc.hour(), p1Loc.minute(), 0,
                   p1Loc.dayOfTheWeek(), p1Utc.unixtime() };
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // At 00:50 UTC (Pass 1), edit unrelated slot 1 (19:00 -> 20:00) and call onModeChanged(false)
    DateTime editUtc(2026, 10, 25, 0, 50, 0);
    DateTime editLoc = RTClock::utcToLocal(editUtc);
    gState.now = { editLoc.year(), editLoc.month(), editLoc.day(), editLoc.hour(), editLoc.minute(), 0,
                   editLoc.dayOfTheWeek(), editUtc.unixtime() };
    cs.slots[1] = { 20, 0 };
    scheduler.onModeChanged(false);

    // Pass 2 at 01:30 UTC must still be blocked as duplicate
    DateTime p2Utc(2026, 10, 25, 1, 30, 0);
    DateTime p2Loc = RTClock::utcToLocal(p2Utc);
    gState.now = { p2Loc.year(), p2Loc.month(), p2Loc.day(), p2Loc.hour(), p2Loc.minute(), 0,
                   p2Loc.dayOfTheWeek(), p2Utc.unixtime() };
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_cross_midnight_dup_and_dst_mid_hour_suspension_expiry(void) {
    // M-4: computeNext() checks _isSlotDup() on dayOffset==1 (cross-midnight suppressed slot)
    initCatchUpFixture();
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.interval_days = 1;
    cs.slot_count = 1;
    cs.slots[0] = { 0, 10 };
    DateTime d1(2026, 5, 1, 0, 0, 0);
    gState.custom_ref_day = d1.unixtime() / 86400UL;
    scheduler.clearLastTriggers();

    // Suspension expires at 2026-05-02 00:15, stamping 2026-05-02 00:10
    setSchedulerTestLocalNow(2026, 5, 2, 0, 20, 0);
    const uint32_t suspUntil = RTClock::localToUtc(DateTime(2026, 5, 2, 0, 15, 0)).unixtime();
    scheduler.markSlotsSuppressedUntil(gState.now.unix, suspUntil);

    // Cycle started 2026-05-01 23:55 must NOT be falsely expired by the suppressed 00:10 slot
    const uint32_t startUtc = RTClock::localToUtc(DateTime(2026, 5, 1, 23, 55, 0)).unixtime();
    TEST_ASSERT_FALSE(scheduler.isCycleExpired(startUtc, gState.now, 600));

    // L-12: DST fall-back suspension expiring between Pass 1 (00:30 UTC) and Pass 2 (01:30 UTC)
    // must NOT suppress Pass 2.
    gState.auto_dst = true;
    const DateTime p1Loc = RTClock::utcToLocal(DateTime(2026, 10, 25, 0, 30, 0));
    cs.slots[0] = { p1Loc.hour(), 30 };
    gState.custom_ref_day = DateTime(p1Loc.year(), p1Loc.month(), p1Loc.day(), 0, 0, 0).unixtime() / 86400UL;
    scheduler.clearLastTriggers();

    const uint32_t expUtc = DateTime(2026, 10, 25, 1, 10, 0).unixtime(); // between Pass 1 and Pass 2
    scheduler.markSlotsSuppressedUntil(expUtc, expUtc);
    TEST_ASSERT_EQUAL_UINT32(0, scheduler._lastTriggerUnix[0]);

    // Pass 2 at 01:30 UTC fires cleanly
    DateTime p2Utc(2026, 10, 25, 1, 30, 0);
    DateTime p2Loc = RTClock::utcToLocal(p2Utc);
    gState.now = { p2Loc.year(), p2Loc.month(), p2Loc.day(), p2Loc.hour(), p2Loc.minute(), 0,
                   p2Loc.dayOfTheWeek(), p2Utc.unixtime() };
    scheduler.begin();
    scheduler._catchUpPending = false;
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // DST fall-back boot within 30 min of suppressed Pass 1 (00:30 UTC, susp expired 00:40 UTC, boot 00:45 UTC):
    // Pass 1 must NOT catch up on boot, while Pass 2 at 01:30 UTC must still fire!
    scheduler = Scheduler();
    scheduler.clearLastTriggers();
    const uint32_t suspEndP1 = DateTime(2026, 10, 25, 0, 40, 0).unixtime();
    const DateTime bootP1Utc(2026, 10, 25, 0, 45, 5);
    const DateTime bootP1Loc = RTClock::utcToLocal(bootP1Utc);
    gState.now = { bootP1Loc.year(), bootP1Loc.month(), bootP1Loc.day(), bootP1Loc.hour(),
                   bootP1Loc.minute(), bootP1Loc.second(), bootP1Loc.dayOfTheWeek(), bootP1Utc.unixtime() };
    scheduler.markSlotsSuppressedUntil(bootP1Utc.unixtime(), suspEndP1);
    TEST_ASSERT_EQUAL_UINT32(0, scheduler._lastTriggerUnix[0]);
    scheduler.begin(); // arms _catchUpPending = true
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive()); // Pass 1 suppressed!

    gState.now = { p2Loc.year(), p2Loc.month(), p2Loc.day(), p2Loc.hour(), p2Loc.minute(), 0,
                   p2Loc.dayOfTheWeek(), p2Utc.unixtime() };
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive()); // Pass 2 fires cleanly!
    wateringCtrl.stop();

    // Setup-incomplete guard: manual clock set while setup_done == false must not write sched_tr to NVS
    Preferences::resetStorage();
    storage = Storage();
    storage.begin();
    gState.setup_done = false;
    gState.rtc_valid = true;
    scheduler = Scheduler();
    scheduler.begin();
    rtclock.set(2026, 6, 15, 9, 0, 0, true);
    scheduler.update();
    Preferences pCheck;
    TEST_ASSERT_TRUE(pCheck.begin("rega", true));
    TEST_ASSERT_EQUAL(0, (int)pCheck.getBytesLength("sched_tr"));
    pCheck.end();
}

static void test_scheduler_dst_fallback_pass2_catchup_after_outage_and_custom_ref_midnight(void) {
    // 1. [F3] EU DST fall-back night (2026-10-25): suspension expires between Pass 1 and Pass 2,
    //    and power returns 5 min AFTER Pass 2. markSlotsSuppressedUntil() must NOT stamp Pass 1
    //    into _lastTriggerUnix[0], allowing Pass 2 catch-up to fire once.
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.auto_dst = true;
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    const DateTime pass1Utc(2026, 10, 25, 0, 15, 0);
    const DateTime pass2Utc(2026, 10, 25, 1, 15, 0);
    const DateTime pass1Loc = RTClock::utcToLocal(pass1Utc);
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    cs.slots[0] = { pass1Loc.hour(), pass1Loc.minute() };
    scheduler.clearLastTriggers();

    // Suspension expired at 00:20 UTC (suppressed Pass 1, NOT Pass 2); boot at 01:20 UTC (Pass 2 + 5m)
    const uint32_t suspEndUtc = pass1Utc.unixtime() + 300UL;
    const uint32_t bootUtc = pass2Utc.unixtime() + 300UL;
    const DateTime bootLoc = RTClock::utcToLocal(DateTime(bootUtc));
    gState.now = { bootLoc.year(), bootLoc.month(), bootLoc.day(),
                   bootLoc.hour(), bootLoc.minute(), 0,
                   bootLoc.dayOfTheWeek(), bootUtc };

    scheduler.markSlotsSuppressedUntil(bootUtc, suspEndUtc);
    TEST_ASSERT_EQUAL_UINT32(0UL, scheduler._lastTriggerUnix[0]);
    TEST_ASSERT_EQUAL_UINT32(pass1Utc.unixtime(), scheduler._suppressedCatchUpUtc[0]);

    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // 2. [F7] Uninitialized custom_ref_day (0xFFFFFFFF) + interval_days == 1 across midnight:
    //    onModeChanged() at 00:05 must stamp yesterday's 23:50 slot so a reboot at 00:07 does
    //    NOT retroactively fire it after custom_ref_day anchors to today.
    gState.mode = AppMode::PERSONALIZADO;
    cs.day_pattern = DayPattern::EVERY_X_DAYS;
    cs.interval_days = 1;
    cs.slot_count = 1;
    cs.slots[0] = { 23, 50 };
    gState.custom_ref_day = 0xFFFFFFFFUL;
    scheduler.clearLastTriggers();

    const DateTime t0005Utc = RTClock::localToUtc(DateTime(2026, 6, 2, 0, 5, 0));
    const DateTime t0005Loc = RTClock::utcToLocal(t0005Utc);
    gState.now = { t0005Loc.year(), t0005Loc.month(), t0005Loc.day(),
                   t0005Loc.hour(), t0005Loc.minute(), 0,
                   t0005Loc.dayOfTheWeek(), t0005Utc.unixtime() };
    scheduler.onModeChanged(false);
    TEST_ASSERT_TRUE(scheduler._lastTriggerUnix[0] != 0UL);
    TEST_ASSERT_TRUE(gState.custom_ref_day != 0xFFFFFFFFUL);

    // Reboot at 00:07 (within 30 min of 23:50): must NOT catch up yesterday's 23:50 slot
    const uint32_t t0007Utc = t0005Utc.unixtime() + 120UL;
    const DateTime t0007Loc = RTClock::utcToLocal(DateTime(t0007Utc));
    gState.now = { t0007Loc.year(), t0007Loc.month(), t0007Loc.day(),
                   t0007Loc.hour(), t0007Loc.minute(), 0,
                   t0007Loc.dayOfTheWeek(), t0007Utc };
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_compute_next_custom_1day_dup_skip_cycle_expired_and_collisions(void) {
    // 1. [F8] PERSONALIZADO with interval_days==1 across midnight when today's 00:00 is past
    //    and tomorrow's 00:00 is dup-blocked (after backward drift): computeNext() must advance
    //    to day+2 and return true rather than returning false.
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.auto_dst = false;
    gState.zones[0] = { "Z1", true, 5 };
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::EVERY_X_DAYS;
    cs.interval_days = 1;
    cs.slot_count = 1;
    cs.slots[0] = { 0, 0 };
    const DateTime t2359Utc = RTClock::localToUtc(DateTime(2026, 6, 15, 23, 59, 59));
    const DateTime t2359Loc = RTClock::utcToLocal(t2359Utc);
    gState.custom_ref_day = DateTime(2026, 6, 15, 0, 0, 0).unixtime() / 86400UL;
    gState.now = { t2359Loc.year(), t2359Loc.month(), t2359Loc.day(),
                   t2359Loc.hour(), t2359Loc.minute(), t2359Loc.second(),
                   t2359Loc.dayOfTheWeek(), t2359Utc.unixtime() };
    scheduler.clearLastTriggers();
    // Simulate 00:00 on Jun 16 already triggered 1 s ahead, then clock stepped back to 23:59:59
    scheduler._lastTriggerUnix[0] = t2359Utc.unixtime() + 1UL;
    uint8_t nh = 99, nm = 99;
    uint32_t nday = 0;
    TEST_ASSERT_TRUE(scheduler.computeNext(AppMode::PERSONALIZADO, gState.now, nh, nm, &nday, false));
    TEST_ASSERT_EQUAL_UINT8(0, nh);
    TEST_ASSERT_EQUAL_UINT8(0, nm);
    TEST_ASSERT_EQUAL_UINT32(gState.custom_ref_day + 2UL, nday);

    // 2. [F12] isCycleExpired() Step 2 advances past a suspension-suppressed slot (08:00)
    //    and catches a subsequent unsuppressed slot (09:00) before current_unix (09:00:10).
    scheduler.clearLastTriggers();
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 9, 0 };
    const DateTime start750 = RTClock::localToUtc(DateTime(2026, 6, 15, 7, 50, 0));
    const DateTime susp90030 = RTClock::localToUtc(DateTime(2026, 6, 15, 9, 0, 30));
    const DateTime now90010 = RTClock::localToUtc(DateTime(2026, 6, 15, 9, 0, 10));
    const DateTime now90010Loc = RTClock::utcToLocal(now90010);
    gState.suspended = true;
    gState.suspended_until = susp90030.unixtime();
    SystemTime curST = { now90010Loc.year(), now90010Loc.month(), now90010Loc.day(),
                         now90010Loc.hour(), now90010Loc.minute(), now90010Loc.second(),
                         now90010Loc.dayOfTheWeek(), now90010.unixtime() };
    TEST_ASSERT_TRUE(scheduler.isCycleExpired(start750.unixtime(), curST, 300UL));
    gState.suspended = false;
    gState.suspended_until = 0;

    // 3. [F13] Overwriting a deferred collision stamps the overwritten slot, and starting
    //    a MANUAL run while a deferred collision is armed cancels/skips it cleanly.
    cs.slot_count = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 8, 20 };
    scheduler.clearLastTriggers();
    bool sel[NUM_ZONES] = { true, false, false, false };
    TEST_ASSERT_TRUE(wateringCtrl.startCustom(sel, 5));
    const uint32_t t800 = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime();
    const uint32_t t820 = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 20, 0)).unixtime();
    scheduler._handleSlotCollision(0, 8, 0, t800);
    scheduler._handleSlotCollision(1, 8, 20, t820);
    // Overwritten slot 0 must be stamped so a subsequent reboot cannot catch it up
    TEST_ASSERT_EQUAL_UINT32(t820, scheduler._lastTriggerUnix[0]);
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_EQUAL_UINT8(1, scheduler._collisionSlotIdx);
    wateringCtrl.stop(); // cancels slot 1

    // Sub-second MANUAL start while _collisionCatchUpPending is true must convert it to skipped
    TEST_ASSERT_TRUE(wateringCtrl.startCustom(sel, 5));
    scheduler._handleSlotCollision(1, 8, 20, t820);
    wateringCtrl._phase = WateringController::Phase::IDLE;
    gState.watering.active = false;
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    const DateTime t821Loc = RTClock::utcToLocal(DateTime(t820 + 61UL));
    gState.now = { t821Loc.year(), t821Loc.month(), t821Loc.day(),
                   t821Loc.hour(), t821Loc.minute(), t821Loc.second(),
                   t821Loc.dayOfTheWeek(), (uint32_t)(t820 + 61UL) };
    scheduler.update();
    TEST_ASSERT_FALSE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_TRUE(scheduler.hasSkippedSlot());
    wateringCtrl.stop();
}

static void test_scheduler_p2_dst_suppressed_persists_reboot_and_is_cycle_expired(void) {
    // [H-4, M-12] Suppressed EU DST fall-back Pass-1 slot persists across reboot in KEY_SCHED_SUP,
    // does NOT retroactively fire Pass 1, does NOT cause isCycleExpired() to abort MANUAL/CUSTOM
    // recovery, and allows legitimate Pass 2 to fire 1 hour later.
    storage.clear();
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.auto_dst = true;
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    const DateTime pass1Utc(2026, 10, 25, 0, 30, 0);
    const DateTime pass2Utc(2026, 10, 25, 1, 30, 0);
    const DateTime pass1Loc = RTClock::utcToLocal(pass1Utc);
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    cs.slots[0] = { (uint8_t)pass1Loc.hour(), (uint8_t)pass1Loc.minute() };
    scheduler.clearLastTriggers();

    // Suspension expired at 00:40 UTC (between Pass 1 and Pass 2)
    const uint32_t expUtc = pass1Utc.unixtime() + 600UL;
    scheduler.markSlotsSuppressedUntil(expUtc, expUtc);
    TEST_ASSERT_EQUAL_UINT32(0UL, scheduler._lastTriggerUnix[0]);
    TEST_ASSERT_EQUAL_UINT32(pass1Utc.unixtime(), scheduler._suppressedCatchUpUtc[0]);

    // Simulated power flicker + reboot at 00:45 UTC (15 min after Pass 1, inside 30 min catch-up)
    const uint32_t rebootUtc = pass1Utc.unixtime() + 900UL;
    const DateTime rebootLoc = RTClock::utcToLocal(DateTime(rebootUtc));
    gState.now = { (uint16_t)rebootLoc.year(), (uint8_t)rebootLoc.month(), (uint8_t)rebootLoc.day(),
                   (uint8_t)rebootLoc.hour(), (uint8_t)rebootLoc.minute(), 0,
                   (uint8_t)rebootLoc.dayOfTheWeek(), rebootUtc };
    scheduler = Scheduler();
    scheduler.loadTriggers();
    TEST_ASSERT_EQUAL_UINT32(pass1Utc.unixtime(), scheduler._suppressedCatchUpUtc[0]);

    // [M-12] Interrupted MANUAL/CUSTOM cycle started at 00:25 UTC must NOT be aborted by suppressed Pass 1
    // (Pass 2 is 45 min ahead; use a 5-min remaining cycle with no other slots)
    const uint32_t startUtc = pass1Utc.unixtime() - 300UL; // 00:25 UTC
    // Temporarily verify step 2 ("missed cycle") does not trigger; set Pass 2 gap check aside by checking computeNext
    uint8_t nh = 0, nm = 0;
    uint32_t nd = 0;
    const DateTime startLoc = RTClock::utcToLocal(DateTime(startUtc));
    SystemTime startST = { (uint16_t)startLoc.year(), (uint8_t)startLoc.month(), (uint8_t)startLoc.day(),
                           (uint8_t)startLoc.hour(), (uint8_t)startLoc.minute(), 0,
                           (uint8_t)startLoc.dayOfTheWeek(), startUtc };
    TEST_ASSERT_TRUE(scheduler.computeNext(gState.mode, startST, nh, nm, &nd, false));
    uint32_t nextFromStart = scheduler.getNextCycleUnix(startST);
    TEST_ASSERT_TRUE(nextFromStart > rebootUtc);

    // [H-4] Boot catch-up at 00:45 UTC must NOT retroactively fire suppressed Pass 1
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // At 01:30:01 UTC (Pass 2), legitimate slot MUST fire!
    const DateTime pass2Loc = RTClock::utcToLocal(pass2Utc);
    gState.now = { (uint16_t)pass2Loc.year(), (uint8_t)pass2Loc.month(), (uint8_t)pass2Loc.day(),
                   (uint8_t)pass2Loc.hour(), (uint8_t)pass2Loc.minute(), 1,
                   (uint8_t)pass2Loc.dayOfTheWeek(), (uint32_t)(pass2Utc.unixtime() + 1UL) };
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();
}

static void test_scheduler_p2_direct_fire_stamps_catchup_post_susp_hotplug_midnight_and_collision(void) {
    // 1. [H-6] Direct fire of slot 1 (08:15) stamps earlier un-triggered slot 0 (08:00) within
    //    SCHED_CATCHUP_WINDOW_S so a subsequent reboot at 08:26 cannot double-water.
    storage.clear();
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.auto_dst = false;
    gState.suspended = false;
    gState.suspended_until = 0;
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 8, 15 };
    scheduler.clearLastTriggers();

    const uint32_t t815 = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 15, 0)).unixtime();
    const DateTime t815Loc = RTClock::utcToLocal(DateTime(t815));
    gState.now = { (uint16_t)t815Loc.year(), (uint8_t)t815Loc.month(), (uint8_t)t815Loc.day(),
                   (uint8_t)t815Loc.hour(), (uint8_t)t815Loc.minute(), 0,
                   (uint8_t)t815Loc.dayOfTheWeek(), t815 };
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_NOT_EQUAL(0UL, scheduler._lastTriggerUnix[0]);
    wateringCtrl.stop();

    // Reboot at 08:26 (still within 30 min of 08:00): must NOT double-water slot 0
    const uint32_t t826 = t815 + 11UL * 60UL;
    const DateTime t826Loc = RTClock::utcToLocal(DateTime(t826));
    gState.now = { (uint16_t)t826Loc.year(), (uint8_t)t826Loc.month(), (uint8_t)t826Loc.day(),
                   (uint8_t)t826Loc.hour(), (uint8_t)t826Loc.minute(), 0,
                   (uint8_t)t826Loc.dayOfTheWeek(), t826 };
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // 2. [M-11] Suspension expired at 07:55 while RTC was offline; RTC hotplugs at 08:05:30 ->
    //    must clear suspension AND catch up post-expiry 08:00 slot.
    storage.clear();
    gState.mode = AppMode::MEDIO; // slot 0 = 08:00
    const uint32_t suspExp = RTClock::localToUtc(DateTime(2026, 6, 16, 7, 55, 0)).unixtime();
    const uint32_t hotplugUtc = RTClock::localToUtc(DateTime(2026, 6, 16, 8, 5, 30)).unixtime();
    gState.suspended = true;
    gState.suspended_until = suspExp;
    gState.rtc_valid = false;
    scheduler = Scheduler();
    scheduler.begin();

    gState.rtc_valid = true;
    const DateTime hpLoc = RTClock::utcToLocal(DateTime(hotplugUtc));
    gState.now = { (uint16_t)hpLoc.year(), (uint8_t)hpLoc.month(), (uint8_t)hpLoc.day(),
                   (uint8_t)hpLoc.hour(), (uint8_t)hpLoc.minute(), (uint8_t)hpLoc.second(),
                   (uint8_t)hpLoc.dayOfTheWeek(), hotplugUtc };
    rtclock._revision++;
    scheduler.update();
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // 3. [M-13] Unused _lastTriggerSlot sentinel {0xFF, 0xFF} must NOT collide with a 00:00 slot
    storage.clear();
    const uint32_t t2300 = RTClock::localToUtc(DateTime(2026, 6, 16, 23, 0, 0)).unixtime();
    const uint32_t t2345 = RTClock::localToUtc(DateTime(2026, 6, 16, 23, 45, 0)).unixtime();
    uint32_t staleTr[MAX_SLOTS_PER_MODE] = { 0, t2300, 0, 0 };
    storage.saveLastTriggers(staleTr, MAX_SLOTS_PER_MODE);
    gState.mode = AppMode::DESATIVADO;
    scheduler = Scheduler();
    scheduler.loadTriggers();

    // Switch to PERSONALIZADO with slot 0 = 00:00 at 23:45
    gState.mode = AppMode::PERSONALIZADO;
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    cs.slots[0] = { 0, 0 };
    const DateTime t2345Loc = RTClock::utcToLocal(DateTime(t2345));
    gState.now = { (uint16_t)t2345Loc.year(), (uint8_t)t2345Loc.month(), (uint8_t)t2345Loc.day(),
                   (uint8_t)t2345Loc.hour(), (uint8_t)t2345Loc.minute(), 0,
                   (uint8_t)t2345Loc.dayOfTheWeek(), t2345 };
    scheduler.onModeChanged(false);
    TEST_ASSERT_EQUAL_UINT32(0UL, scheduler._lastTriggerUnix[0]);

    // At 00:00:00, slot 0 MUST fire cleanly (not blocked by stale index 1)
    const uint32_t t0000 = RTClock::localToUtc(DateTime(2026, 6, 17, 0, 0, 0)).unixtime();
    const DateTime t0000Loc = RTClock::utcToLocal(DateTime(t0000));
    gState.now = { (uint16_t)t0000Loc.year(), (uint8_t)t0000Loc.month(), (uint8_t)t0000Loc.day(),
                   (uint8_t)t0000Loc.hour(), (uint8_t)t0000Loc.minute(), 0,
                   (uint8_t)t0000Loc.dayOfTheWeek(), t0000 };
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // 4. [M-14] Deferred CUSTOM collision abandoned on overlap denial stamps _lastTriggerUnix[0],
    //    and onModeChanged(false) while deferred collision is pending marks _hasSkippedSlot=true.
    storage.clear();
    gState.zones[0] = { "Z1", true, 20 };
    gState.mode = AppMode::PERSONALIZADO;
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 8, 25 };
    scheduler = Scheduler();
    scheduler.clearLastTriggers();

    const uint32_t t800 = RTClock::localToUtc(DateTime(2026, 6, 18, 8, 0, 0)).unixtime();
    const DateTime t800Loc = RTClock::utcToLocal(DateTime(t800));
    gState.now = { (uint16_t)t800Loc.year(), (uint8_t)t800Loc.month(), (uint8_t)t800Loc.day(),
                   (uint8_t)t800Loc.hour(), (uint8_t)t800Loc.minute(), 0,
                   (uint8_t)t800Loc.dayOfTheWeek(), t800 };
    bool sel[NUM_ZONES] = { true, false, false, false };
    TEST_ASSERT_TRUE(wateringCtrl.startCustom(sel, 5));
    scheduler.update(); // Defers 08:00 collision
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);

    // End CUSTOM at 08:08 (only 17 min until 08:25, < 20 min cycle -> catch-up overlap-denied)
    wateringCtrl._phase = WateringController::Phase::IDLE;
    gState.watering.active = false;
    const uint32_t t808 = t800 + 8UL * 60UL;
    const DateTime t808Loc = RTClock::utcToLocal(DateTime(t808));
    gState.now = { (uint16_t)t808Loc.year(), (uint8_t)t808Loc.month(), (uint8_t)t808Loc.day(),
                   (uint8_t)t808Loc.hour(), (uint8_t)t808Loc.minute(), 1,
                   (uint8_t)t808Loc.dayOfTheWeek(), t808 };
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(scheduler.hasSkippedSlot());
    TEST_ASSERT_NOT_EQUAL(0UL, scheduler._lastTriggerUnix[0]);

    // onModeChanged(false) while deferred collision is pending preserves skipped-slot warning
    scheduler._collisionCatchUpPending = true;
    scheduler._collisionSlotIdx = 1;
    scheduler._collisionHour = 8;
    scheduler._collisionMin = 25;
    scheduler.onModeChanged(false);
    TEST_ASSERT_FALSE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_TRUE(scheduler.hasSkippedSlot());
    TEST_ASSERT_EQUAL_UINT8(8, scheduler.skippedHour());
    TEST_ASSERT_EQUAL_UINT8(25, scheduler.skippedMin());
}

static void test_scheduler_dst_fallback_long_custom_collision_preserves_pass2_and_catchup_stamps_older_slots(void) {
    // 1. EU DST fall-back night (2026-10-25): CUSTOM run collides with Pass 1 (00:05 UTC) and
    //    finishes 35 min later (00:40 UTC, > 30 min catch-up window, < 60 min before Pass 2).
    //    _stampAbandonedCollisionSlot() must NOT write _lastTriggerUnix[0], so Pass 2 (01:05 UTC) fires!
    storage.clear();
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.auto_dst = true;
    gState.suspended = false;
    gState.suspended_until = 0;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    const DateTime pass1Utc(2026, 10, 25, 0, 5, 0);
    const DateTime pass1End35Utc(2026, 10, 25, 0, 40, 0);
    const DateTime pass2Utc(2026, 10, 25, 1, 5, 0);
    const DateTime pass1Loc = RTClock::utcToLocal(pass1Utc);
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    cs.slots[0] = { (uint8_t)pass1Loc.hour(), (uint8_t)pass1Loc.minute() };
    scheduler = Scheduler();
    scheduler.clearLastTriggers();

    auto setUtcNow = [](uint32_t utc) {
        const DateTime loc = RTClock::utcToLocal(DateTime(utc));
        gState.now = { (uint16_t)loc.year(), (uint8_t)loc.month(), (uint8_t)loc.day(),
                       (uint8_t)loc.hour(), (uint8_t)loc.minute(), (uint8_t)loc.second(),
                       (uint8_t)loc.dayOfTheWeek(), utc };
    };

    bool sel[NUM_ZONES] = { true, false, false, false };
    setUtcNow(pass1Utc.unixtime() - 301UL);
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.startCustom(sel, 20));

    // Pass 1 arrives at 00:05 UTC while CUSTOM is active -> deferred collision
    setUtcNow(pass1Utc.unixtime());
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);

    // CUSTOM finishes naturally 35 min later (00:40 UTC) -> Pass 1 catch-up expired (>30 min),
    // abandoned slot must NOT stamp _lastTriggerUnix[0] and kill Pass 2!
    wateringCtrl._phase = WateringController::Phase::IDLE;
    gState.watering.active = false;
    setUtcNow(pass1End35Utc.unixtime() + 1UL);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(scheduler.hasSkippedSlot());
    TEST_ASSERT_EQUAL_UINT32(0UL, scheduler._lastTriggerUnix[0]);

    // Pass 2 arrives at 01:05 UTC -> MUST fire cleanly!
    setUtcNow(pass2Utc.unixtime());
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl.activeTrigger());
    wateringCtrl.stop();

    // Same scenario with explicit manual stop() at +35 min also preserves Pass 2
    scheduler = Scheduler();
    scheduler.clearLastTriggers();
    setUtcNow(pass1Utc.unixtime() - 301UL);
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.startCustom(sel, 20));
    setUtcNow(pass1Utc.unixtime());
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);
    setUtcNow(pass1End35Utc.unixtime() + 1UL);
    wateringCtrl.stop();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT32(0UL, scheduler._lastTriggerUnix[0]);
    setUtcNow(pass2Utc.unixtime());
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // 2. Catch-up of newer missed slot (07:15) must stamp older missed slot (07:00) within
    //    SCHED_CATCHUP_WINDOW_S so a subsequent reboot at 07:26 cannot double-water.
    storage.clear();
    gState.auto_dst = false;
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 2;
    cs.slots[0] = { 7, 0 };
    cs.slots[1] = { 7, 15 };
    scheduler = Scheduler();
    scheduler.clearLastTriggers();

    const uint32_t t720 = RTClock::localToUtc(DateTime(2026, 6, 15, 7, 20, 0)).unixtime();
    setUtcNow(t720);
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT32(t720, scheduler._lastTriggerUnix[1]);
    TEST_ASSERT_NOT_EQUAL(0UL, scheduler._lastTriggerUnix[0]);
    wateringCtrl.stop();

    // Reboot at 07:26 (still within 30 min of 07:00): must NOT fire slot 0
    const uint32_t t726 = t720 + 6UL * 60UL;
    setUtcNow(t726);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // 3. EU DST Spring-Forward night (2026-03-29): two custom slots inside the skipped hour
    //    (skipH:10 and skipH:30) map to 01:00 UTC. Catching up slot 0 must stamp slot 1 so a
    //    reboot 10 min later does NOT double-water slot 1.
    storage.clear();
    gState.auto_dst = true;
    const uint8_t skipH = (uint8_t)((1 + TIMEZONE_OFFSET + 24) % 24);
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 2;
    cs.slots[0] = { skipH, 10 };
    cs.slots[1] = { skipH, 30 };
    scheduler = Scheduler();
    scheduler.clearLastTriggers();

    const uint32_t preJumpUtc = DateTime(2026, 3, 29, 0, 59, 30).unixtime();
    const uint32_t jumpUtc    = DateTime(2026, 3, 29, 1, 0, 0).unixtime();
    setUtcNow(preJumpUtc);
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    setUtcNow(jumpUtc);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_NOT_EQUAL(0UL, scheduler._lastTriggerUnix[0]);
    TEST_ASSERT_NOT_EQUAL(0UL, scheduler._lastTriggerUnix[1]);
    wateringCtrl.stop();

    // Reboot at 01:10 UTC: slot 1 was stamped -> must NOT fire a second catch-up
    setUtcNow(jumpUtc + 600UL);
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_dst_fallback_manual_collision_blocks_pass2(void) {
    // Full MANUAL watering overlapping an EU DST fall-back Pass-1 slot (directly or by
    // superseding a deferred TEST/CUSTOM collision) must stamp _lastTriggerUnix and block
    // Pass 2 one hour later so all zones are not double-watered.
    initCatchUpFixture();
    gState.auto_dst = true;
    gState.mode = AppMode::PERSONALIZADO;

    auto setUtcNow = [](uint32_t utc) {
        gState.rtc_valid = true;
        DateTime loc = RTClock::utcToLocal(DateTime(utc));
        gState.now = { loc.year(), loc.month(), loc.day(), loc.hour(), loc.minute(), loc.second(),
                       loc.dayOfTheWeek(), utc };
    };

    const DateTime pass1Utc(2026, 10, 25, 0, 5, 0);
    const DateTime pass2Utc(2026, 10, 25, 1, 5, 0);
    const DateTime pass1Loc = RTClock::utcToLocal(pass1Utc);

    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    cs.slots[0] = { pass1Loc.hour(), pass1Loc.minute() };
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    // 1. Direct MANUAL collision on Pass 1 -> must stamp _lastTriggerUnix[0] and block Pass 2
    scheduler = Scheduler();
    scheduler.clearLastTriggers();
    setUtcNow(pass1Utc.unixtime() - 59UL);
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));

    setUtcNow(pass1Utc.unixtime());
    scheduler.update();
    TEST_ASSERT_FALSE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_TRUE(scheduler.hasSkippedSlot());
    TEST_ASSERT_NOT_EQUAL(0UL, scheduler._lastTriggerUnix[0]);
    wateringCtrl.stop();

    setUtcNow(pass2Utc.unixtime() - 1UL);
    scheduler.update();
    setUtcNow(pass2Utc.unixtime());
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // 2. MANUAL starting while a CUSTOM Pass-1 collision is deferred -> must also block Pass 2
    scheduler = Scheduler();
    scheduler.clearLastTriggers();
    setUtcNow(pass1Utc.unixtime() - 59UL);
    scheduler.begin();
    scheduler.update();
    bool sel[NUM_ZONES] = { true, false, false, false };
    TEST_ASSERT_TRUE(wateringCtrl.startCustom(sel, 5));

    setUtcNow(pass1Utc.unixtime());
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);

    // CUSTOM finishes naturally and MANUAL starts before deferred catch-up runs
    wateringCtrl._phase = WateringController::Phase::IDLE;
    gState.watering.active = false;
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    setUtcNow(pass1Utc.unixtime() + 10UL);
    scheduler.update();
    TEST_ASSERT_FALSE(scheduler._collisionCatchUpPending);
    TEST_ASSERT_TRUE(scheduler.hasSkippedSlot());
    TEST_ASSERT_NOT_EQUAL(0UL, scheduler._lastTriggerUnix[0]);
    wateringCtrl.stop();

    setUtcNow(pass2Utc.unixtime() - 1UL);
    scheduler.update();
    setUtcNow(pass2Utc.unixtime());
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_scheduler_mark_suppressed_block_dst_pass2_and_clears_sup_on_fire(void) {
    auto setUtcNow = [](uint32_t utc) {
        gState.rtc_valid = true;
        DateTime loc = RTClock::utcToLocal(DateTime(utc));
        gState.now = { loc.year(), loc.month(), loc.day(), loc.hour(), loc.minute(), loc.second(),
                       loc.dayOfTheWeek(), utc };
    };
    const ModeSchedule origCustom = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    gState.setup_done = true;
    gState.auto_dst = true;
    gState.mode = AppMode::PERSONALIZADO;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    const DateTime pass1Utc(2026, 10, 25, 0, 5, 0);
    const DateTime pass2Utc(2026, 10, 25, 1, 5, 0);
    const DateTime pass1Loc = RTClock::utcToLocal(pass1Utc);

    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    cs.slots[0] = { pass1Loc.hour(), pass1Loc.minute() };

    // 1. Default blockDstPass2=false keeps _lastTriggerUnix[0]==0 and records _suppressedCatchUpUtc[0]
    scheduler = Scheduler();
    scheduler.clearLastTriggers();
    setUtcNow(pass1Utc.unixtime() + 120UL);
    scheduler.markSlotsSuppressedUntil(pass1Utc.unixtime() + 120UL, pass1Utc.unixtime() + 180UL);
    TEST_ASSERT_EQUAL_UINT32(0UL, scheduler._lastTriggerUnix[0]);
    TEST_ASSERT_EQUAL_UINT32(pass1Utc.unixtime(), scheduler._suppressedCatchUpUtc[0]);

    // 2. blockDstPass2=true clears _suppressedCatchUpUtc[0], stamps Pass 1, and blocks Pass 2
    scheduler.markSlotsSuppressedUntil(pass1Utc.unixtime() + 120UL, pass1Utc.unixtime() + 180UL, true);
    TEST_ASSERT_EQUAL_UINT32(0UL, scheduler._suppressedCatchUpUtc[0]);
    TEST_ASSERT_EQUAL_UINT32(pass1Utc.unixtime(), scheduler._lastTriggerUnix[0]);

    scheduler.begin();
    setUtcNow(pass2Utc.unixtime() - 1UL);
    scheduler.update();
    setUtcNow(pass2Utc.unixtime());
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // 3. Normal AUTO trigger clears stale _suppressedCatchUpUtc[0], and rollback restores it
    const DateTime dayUtc(2026, 6, 15, 7, 0, 0); // 08:00 WEST
    const DateTime dayLoc = RTClock::utcToLocal(dayUtc);
    cs.slot_count = 1;
    cs.slots[0] = { dayLoc.hour(), dayLoc.minute() };
    scheduler = Scheduler();
    scheduler.clearLastTriggers();
    setUtcNow(dayUtc.unixtime() - 1UL);
    scheduler.begin();
    scheduler.update();
    scheduler._suppressedCatchUpUtc[0] = 123456UL;

    // Force startGeneral() refusal while gState.watering.active == false -> rollback restores prevSup
    wateringCtrl._phase = WateringController::Phase::RELAY_DEADTIME;
    gState.watering.active = false;
    setUtcNow(dayUtc.unixtime());
    scheduler.update();
    TEST_ASSERT_EQUAL_UINT32(123456UL, scheduler._suppressedCatchUpUtc[0]);

    // Next tick retry with IDLE succeeds (reset _lastMin to simulate fresh minute check) -> clears _suppressedCatchUpUtc[0]
    wateringCtrl._phase = WateringController::Phase::IDLE;
    scheduler._lastMin = 0xFF;
    setUtcNow(dayUtc.unixtime() + 5UL);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT32(0UL, scheduler._suppressedCatchUpUtc[0]);
    wateringCtrl.stop();

    // 4. _tryCatchUp() restores prevSup on overlap abort and clears it on successful catch-up
    cs.slot_count = 2;
    cs.slots[0] = { dayLoc.hour(), dayLoc.minute() };
    cs.slots[1] = { dayLoc.hour(), (uint8_t)(dayLoc.minute() + 5U) };
    gState.zones[0].duration_min = 10;
    scheduler = Scheduler();
    scheduler.clearLastTriggers();
    scheduler._suppressedCatchUpUtc[0] = 654321UL;
    scheduler._catchUpPending = true;
    setUtcNow(dayUtc.unixtime() + 60UL);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT32(654321UL, scheduler._suppressedCatchUpUtc[0]);

    cs.slot_count = 1;
    scheduler._catchUpPending = true;
    scheduler._lastMin = 0xFF;
    setUtcNow(dayUtc.unixtime() + 61UL);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT32(0UL, scheduler._suppressedCatchUpUtc[0]);
    wateringCtrl.stop();

    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO] = origCustom;
}

static void test_scheduler_dst_suppressed_pass1_finds_pass2_susp_expiry_collision_and_pass1_next(void) {
    ModeSchedule origCustom = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    auto setUtcNow = [](uint32_t utc) {
        gState.now = RTClock::toSystemTime(RTClock::utcToLocal(DateTime(utc)), utc);
    };

    // 1. EU DST fall-back night (2026-10-25): Pass 1 suppressed into _suppressedCatchUpUtc[0]
    //    must still resolve Pass 2 in computeNext()/getNextCycleUnix()/isCycleExpired() when queried
    //    before Pass 1, instead of jumping to tomorrow.
    gState.setup_done = true;
    gState.auto_dst = true;
    gState.rtc_valid = true;
    gState.suspended = false;
    gState.suspended_until = 0;
    gState.zones[0] = { "Z1", true, 5 };
    for (int z = 1; z < NUM_ZONES; z++) gState.zones[z].enabled = false;

    const DateTime pass1Utc(2026, 10, 25, 0, 30, 0); // 01:30 local DST (Pass 1)
    const DateTime pass2Utc(2026, 10, 25, 1, 30, 0); // 01:30 local STD (Pass 2)
    const DateTime pass1Loc = RTClock::utcToLocal(pass1Utc);

    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    cs.slots[0] = { pass1Loc.hour(), pass1Loc.minute() };

    scheduler = Scheduler();
    scheduler.clearLastTriggers();
    scheduler._suppressedCatchUpUtc[0] = pass1Utc.unixtime();

    const uint32_t beforePass1Utc = pass1Utc.unixtime() - 300UL; // 00:25 UTC
    const SystemTime startST = RTClock::toSystemTime(RTClock::utcToLocal(DateTime(beforePass1Utc)), beforePass1Utc);
    const uint32_t nextUtc = scheduler.getNextCycleUnix(startST);
    TEST_ASSERT_EQUAL_UINT32(pass2Utc.unixtime(), nextUtc);

    // Blackout spanning across Pass 2 (00:25 UTC -> 01:35 UTC) must be flagged as expired!
    const uint32_t afterPass2Utc = pass2Utc.unixtime() + 300UL; // 01:35 UTC
    const SystemTime nowST = RTClock::toSystemTime(RTClock::utcToLocal(DateTime(afterPass2Utc)), afterPass2Utc);
    TEST_ASSERT_TRUE(scheduler.isCycleExpired(beforePass1Utc, nowST, 300UL));

    // 2. Suspension expiring across a forward clock jump past a slot while a TEST run is active
    //    must defer the missed slot via _handleSlotCollision() and fire it once TEST ends.
    gState.mode = AppMode::FRACO; // 08:00 daily
    scheduler = Scheduler();
    scheduler.clearLastTriggers();
    const uint32_t slot08Utc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime();
    gState.suspended = true;
    gState.suspended_until = slot08Utc - 300UL; // expires at 07:55
    setUtcNow(slot08Utc - 360UL);               // 07:54
    scheduler.begin();

    TEST_ASSERT_TRUE(wateringCtrl.startTest(0));
    TEST_ASSERT_TRUE(wateringCtrl.isActive());

    // Jump clock to 08:02 (past both 07:55 expiry and 08:00 slot) while TEST is active
    setUtcNow(slot08Utc + 120UL);
    scheduler.update();
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_TRUE(scheduler._collisionCatchUpPending);

    // Finish TEST run -> deferred 08:00 AUTO slot fires on next scheduler.update()
    advanceMockMillis(RELAY_DEADTIME_MS + 10UL);
    wateringCtrl.update();
    advanceMockMillis((uint32_t)ZONE_TEST_DURATION_S * 1000UL + 50UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    setUtcNow(slot08Utc + 126UL);
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl.activeTrigger());
    wateringCtrl.stop();

    // 3. Firing DST fall-back Pass 1 in a 2-slot schedule immediately updates next_hour/next_min
    //    past the blocked Pass-2 repeat to the afternoon slot (18:00).
    gState.mode = AppMode::PERSONALIZADO;
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 2;
    cs.slots[0] = { pass1Loc.hour(), pass1Loc.minute() };
    cs.slots[1] = { 18, 0 };
    scheduler = Scheduler();
    scheduler.clearLastTriggers();
    setUtcNow(pass1Utc.unixtime() - 1UL);
    scheduler.begin();
    setUtcNow(pass1Utc.unixtime());
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(18, gState.next_hour);
    TEST_ASSERT_EQUAL_UINT8(0, gState.next_min);
    wateringCtrl.stop();

    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO] = origCustom;
}

};

int main(void) {
    UNITY_BEGIN();
    RUN_UT(test_scheduler_medio_next_slot);
    RUN_UT(test_scheduler_intenso_next_slot);
    RUN_UT(test_scheduler_desativado_returns_false);
    RUN_UT(test_scheduler_custom_every_x_days);
    RUN_UT(test_scheduler_cycle_expired_check);
    RUN_UT(test_scheduler_suspension_auto_wake);
    RUN_UT(test_scheduler_month_end_and_leap_year_rollover);
    RUN_UT(test_scheduler_on_mode_changed_immediate_update);
    RUN_UT(test_scheduler_fraco_next_slot);
    RUN_UT(test_scheduler_dow_mask);
    RUN_UT(test_scheduler_dst_fallback_duplicate_block);
    RUN_UT(test_scheduler_on_watering_done_advances_slot);
    RUN_UT(test_scheduler_exact_minute_boundary);
    RUN_UT(test_scheduler_on_watering_done_does_not_skip_adjacent_minute_slot);
    RUN_UT(test_scheduler_cycle_expired_bounds_and_overflow_safety);
    RUN_UT(test_scheduler_last_triggers_persist_across_reboot);
    RUN_UT(test_scheduler_clock_set_clears_last_triggers);
    RUN_UT(test_scheduler_recovery_max_age_2h);
    RUN_UT(test_scheduler_catchup_boot_within_grace_window);
    RUN_UT(test_scheduler_catchup_blocked_by_persisted_trigger_on_reboot);
    RUN_UT(test_scheduler_catchup_skipped_past_grace_window);
    RUN_UT(test_scheduler_catchup_suppressed_by_manual_clock_set);
    RUN_UT(test_scheduler_catchup_midnight_wrap);
    RUN_UT(test_scheduler_catchup_dst_spring_forward_skipped_slot);
    RUN_UT(test_scheduler_catchup_exact_1800s_boundary);
    RUN_UT(test_scheduler_catchup_continuous_wall_jump_within_window);
    RUN_UT(test_scheduler_catchup_suppressed_on_clock_set_and_mode_change);
    RUN_UT(test_scheduler_catchup_guards_invalid_rtc_active_recovery_and_retry_abort);
    RUN_UT(test_scheduler_catchup_suppressed_after_suspension_expiry);
    RUN_UT(test_scheduler_catchup_dst_fallback_boundary_and_second_pass_block);
    RUN_UT(test_scheduler_catchup_dst_spring_forward_bounds_and_pre_transition_guard);
    RUN_UT(test_scheduler_catchup_dow_mask_midnight_wrap);
    RUN_UT(test_scheduler_catchup_every_x_days_midnight_wrap);
    RUN_UT(test_scheduler_catchup_dense_slots_newest_and_overlap_guard);
    RUN_UT(test_scheduler_non_manual_rtc_revisions_preserve_triggers);
    RUN_UT(test_scheduler_spring_forward_next_unix_no_zones_and_same_min_jump);
    RUN_UT(test_scheduler_setup_guard_dst_fallback_next_and_start_bounds);
    RUN_UT(test_scheduler_cycle_expired_respects_suspension_and_zero_zones);
    RUN_UT(test_scheduler_collision_defers_after_test_and_custom_runs);
    RUN_UT(test_scheduler_collision_manual_sets_skipped_indicator_no_double_water);
    RUN_UT(test_scheduler_dst_catchup_collision_and_superseded_defer_logging);
    RUN_UT(test_scheduler_compute_next_october_dst_fallback_second_pass);
    RUN_UT(test_scheduler_begin_preserves_custom_collision_catchup_after_blackout);
    RUN_UT(test_scheduler_setup_incomplete_does_not_persist_custom_ref_day);
    RUN_UT(test_scheduler_backward_rtc_resync_does_not_retrigger_or_false_skip);
    RUN_UT(test_scheduler_dst_fallback_catchup_no_self_collision_and_no_phantom_shadow);
    RUN_UT(test_scheduler_refresh_next_before_dst_spring_forward_preserves_catchup);
    RUN_UT(test_scheduler_suspension_expiry_stamps_suppressed_slots_across_reboot);
    RUN_UT(test_scheduler_explicit_stop_cancels_deferred_collision_catchup);
    RUN_UT(test_scheduler_mode_change_stamps_recent_slots_and_preserves_custom_dst_guard);
    RUN_UT(test_scheduler_cross_midnight_dup_and_dst_mid_hour_suspension_expiry);
    RUN_UT(test_scheduler_dst_fallback_pass2_catchup_after_outage_and_custom_ref_midnight);
    RUN_UT(test_scheduler_compute_next_custom_1day_dup_skip_cycle_expired_and_collisions);
    RUN_UT(test_scheduler_p2_dst_suppressed_persists_reboot_and_is_cycle_expired);
    RUN_UT(test_scheduler_p2_direct_fire_stamps_catchup_post_susp_hotplug_midnight_and_collision);
    RUN_UT(test_scheduler_dst_fallback_long_custom_collision_preserves_pass2_and_catchup_stamps_older_slots);
    RUN_UT(test_scheduler_dst_fallback_manual_collision_blocks_pass2);
    RUN_UT(test_scheduler_mark_suppressed_block_dst_pass2_and_clears_sup_on_fire);
    RUN_UT(test_scheduler_dst_suppressed_pass1_finds_pass2_susp_expiry_collision_and_pass1_next);
    return UNITY_END();
}
