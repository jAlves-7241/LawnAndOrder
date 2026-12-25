#include <unity.h>
#include "TestCommon.h"
#include "../../test/mocks/TestCommon.cpp"
#include "../../src/AppState.cpp"
#include "../../src/Storage.cpp"

#include "RTClock.h"

#include "../../src/RTClock.cpp"

void setUp(void) {
    resetAllTestMocks();
    rtclock = RTClock();
    mockRtc.resetMock();
}

void tearDown(void) {}

struct UnitTestAccess {
static void test_eu_dst_winter_and_summer_months(void) {
    // January - definitely no DST
    DateTime winter(2026, 1, 15, 12, 0, 0);
    TEST_ASSERT_FALSE(RTClock::_isEU_DST(winter));

    // February - no DST
    DateTime feb(2026, 2, 20, 12, 0, 0);
    TEST_ASSERT_FALSE(RTClock::_isEU_DST(feb));

    // June - definitely DST
    DateTime summer(2026, 6, 21, 12, 0, 0);
    TEST_ASSERT_TRUE(RTClock::_isEU_DST(summer));

    // July - definitely DST
    DateTime july(2026, 7, 15, 12, 0, 0);
    TEST_ASSERT_TRUE(RTClock::_isEU_DST(july));

    // December - definitely no DST
    DateTime dec(2026, 12, 25, 12, 0, 0);
    TEST_ASSERT_FALSE(RTClock::_isEU_DST(dec));
}

static void test_eu_dst_march_transition_boundary(void) {
    // In 2026, March 31 is Tuesday. Last Sunday is March 29.
    // Transition happens at 01:00 UTC.
    
    // Day before transition
    DateTime dayBefore(2026, 3, 28, 23, 59, 59);
    TEST_ASSERT_FALSE(RTClock::_isEU_DST(dayBefore));

    // Transition day before 01:00 UTC
    DateTime march29_0059(2026, 3, 29, 0, 59, 59);
    TEST_ASSERT_FALSE(RTClock::_isEU_DST(march29_0059));

    // Transition exact minute 01:00 UTC -> DST activates
    DateTime march29_0100(2026, 3, 29, 1, 0, 0);
    TEST_ASSERT_TRUE(RTClock::_isEU_DST(march29_0100));

    // Later on transition day
    DateTime march29_1400(2026, 3, 29, 14, 0, 0);
    TEST_ASSERT_TRUE(RTClock::_isEU_DST(march29_1400));

    // Day after transition
    DateTime dayAfter(2026, 3, 30, 0, 0, 0);
    TEST_ASSERT_TRUE(RTClock::_isEU_DST(dayAfter));
}

static void test_eu_dst_october_transition_boundary(void) {
    // In 2026, October 31 is Saturday. Last Sunday is October 25.
    // Transition ends at 01:00 UTC.
    
    // Day before transition
    DateTime dayBefore(2026, 10, 24, 23, 59, 59);
    TEST_ASSERT_TRUE(RTClock::_isEU_DST(dayBefore));

    // Transition day before 01:00 UTC -> still in DST
    DateTime oct25_0059(2026, 10, 25, 0, 59, 59);
    TEST_ASSERT_TRUE(RTClock::_isEU_DST(oct25_0059));

    // Transition exact minute 01:00 UTC -> DST ends
    DateTime oct25_0100(2026, 10, 25, 1, 0, 0);
    TEST_ASSERT_FALSE(RTClock::_isEU_DST(oct25_0100));

    // Day after transition
    DateTime dayAfter(2026, 10, 26, 0, 0, 0);
    TEST_ASSERT_FALSE(RTClock::_isEU_DST(dayAfter));
}

static void test_utc_to_local_conversion(void) {
    gState.auto_dst = true;
    auto expectedHour = [](int h) -> uint8_t { return (uint8_t)(((h % 24) + 24) % 24); };

    // Winter: UTC 10:00 -> Local 10:00 + TIMEZONE_OFFSET (wraps day cleanly for -12..+14)
    DateTime winterUtc(2026, 1, 15, 10, 0, 0);
    DateTime winterLocal = RTClock::utcToLocal(winterUtc);
    TEST_ASSERT_EQUAL_UINT8(expectedHour(10 + TIMEZONE_OFFSET), winterLocal.hour());
    TEST_ASSERT_EQUAL_UINT8(0, winterLocal.minute());

    // Summer: UTC 10:00 -> Local 10:00 + TIMEZONE_OFFSET + 1h (DST)
    DateTime summerUtc(2026, 7, 15, 10, 0, 0);
    DateTime summerLocal = RTClock::utcToLocal(summerUtc);
    TEST_ASSERT_EQUAL_UINT8(expectedHour(10 + TIMEZONE_OFFSET + 1), summerLocal.hour());
    TEST_ASSERT_EQUAL_UINT8(0, summerLocal.minute());

    // Disable auto_dst -> Summer should NOT add DST hour
    gState.auto_dst = false;
    DateTime summerLocalNoDst = RTClock::utcToLocal(summerUtc);
    TEST_ASSERT_EQUAL_UINT8(expectedHour(10 + TIMEZONE_OFFSET), summerLocalNoDst.hour());
}

static void test_rtclock_leap_year_dst_calculation(void) {
    // 2028 is a leap year.
    // In March 2028, March 31 is Friday -> Last Sunday is March 26.
    DateTime march26_before(2028, 3, 26, 0, 59, 59);
    TEST_ASSERT_FALSE(RTClock::_isEU_DST(march26_before));

    DateTime march26_after(2028, 3, 26, 1, 0, 0);
    TEST_ASSERT_TRUE(RTClock::_isEU_DST(march26_after));

    // In October 2028, October 31 is Tuesday -> Last Sunday is October 29.
    DateTime oct29_before(2028, 10, 29, 0, 59, 59);
    TEST_ASSERT_TRUE(RTClock::_isEU_DST(oct29_before));

    DateTime oct29_after(2028, 10, 29, 1, 0, 0);
    TEST_ASSERT_FALSE(RTClock::_isEU_DST(oct29_after));
}

static void test_rtclock_year_end_rollover(void) {
    gState.auto_dst = false;
    // Dec 31 23:59:59 local (adjust UTC by -TIMEZONE_OFFSET so rollover works in any timezone)
    DateTime endOfYearLocalTarget(2026, 12, 31, 23, 59, 59);
    DateTime endOfYearUtc(endOfYearLocalTarget.unixtime() - (int32_t)TIMEZONE_OFFSET * 3600L);
    DateTime local = RTClock::utcToLocal(endOfYearUtc);

    TEST_ASSERT_EQUAL_UINT16(2026, local.year());
    TEST_ASSERT_EQUAL_UINT8(12, local.month());
    TEST_ASSERT_EQUAL_UINT8(31, local.day());
    TEST_ASSERT_EQUAL_UINT8(23, local.hour());
    TEST_ASSERT_EQUAL_UINT8(59, local.minute());
    TEST_ASSERT_EQUAL_UINT8(59, local.second());

    // Midnight rollover +1s into new year
    DateTime newYearUtc = endOfYearUtc + TimeSpan(1);
    DateTime newYearLocal = RTClock::utcToLocal(newYearUtc);
    TEST_ASSERT_EQUAL_UINT16(2027, newYearLocal.year());
    TEST_ASSERT_EQUAL_UINT8(1, newYearLocal.month());
    TEST_ASSERT_EQUAL_UINT8(1, newYearLocal.day());
    TEST_ASSERT_EQUAL_UINT8(0, newYearLocal.hour());
    TEST_ASSERT_EQUAL_UINT8(0, newYearLocal.minute());
    TEST_ASSERT_EQUAL_UINT8(0, newYearLocal.second());
}

static void test_rtclock_throttle_after_internal_set(void) {
    rtclock.begin();
    gState.rtc_valid = true;
    setMockMillis(100000);
    rtclock._lastReadMs = 50000;

    uint32_t nowMs = millis();
    TEST_ASSERT_TRUE(rtclock.set(gState.now.year, gState.now.month, gState.now.day,
                                 gState.now.hour, gState.now.min, gState.now.sec));
    // set() itself must refresh _lastReadMs to throttle subsequent periodic reads
    TEST_ASSERT_EQUAL_UINT32(nowMs, rtclock._lastReadMs);

    advanceMockMillis(10000);
    uint32_t savedMs = rtclock._lastReadMs;
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT32(savedMs, rtclock._lastReadMs);

    advanceMockMillis(25000);
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT32(millis(), rtclock._lastReadMs);
}

static void test_rtclock_local_to_utc_roundtrip_and_ambiguous_hour(void) {
    gState.auto_dst = true;

    // Winter round-trip: 2026-01-15 08:00 local -> UTC -> local
    DateTime winterLocal(2026, 1, 15, 8, 0, 0);
    DateTime winterUtc = RTClock::localToUtc(winterLocal);
    DateTime winterBack = RTClock::utcToLocal(winterUtc);
    TEST_ASSERT_EQUAL_UINT8(8, winterBack.hour());
    TEST_ASSERT_EQUAL_UINT8(0, winterBack.minute());

    // Summer round-trip: 2026-07-15 08:00 local -> 07:00 UTC (for PT/UTC+0) -> 08:00 local
    DateTime summerLocal(2026, 7, 15, 8, 0, 0);
    DateTime summerUtc = RTClock::localToUtc(summerLocal);
    DateTime summerBack = RTClock::utcToLocal(summerUtc);
    TEST_ASSERT_EQUAL_UINT8(8, summerBack.hour());
    TEST_ASSERT_EQUAL_UINT8(0, summerBack.minute());

    // October fall-back ambiguous local hour: 2026-10-25 (last Sunday of Oct 2026)
    // Transition occurs at 01:00 UTC -> repeated local instant matches 01:30 UTC + TIMEZONE_OFFSET.
    DateTime ambigStdUtc(2026, 10, 25, 1, 30, 0);
    DateTime ambigLocal(ambigStdUtc.unixtime() + (int32_t)TIMEZONE_OFFSET * 3600L);

    // Before first occurrence (00:00 UTC): picks summer-time occurrence (00:30 UTC)
    DateTime beforeFirst(2026, 10, 25, 0, 0, 0);
    DateTime firstUtc = RTClock::localToUtc(ambigLocal, beforeFirst.unixtime());
    TEST_ASSERT_EQUAL_UINT8(0, firstUtc.hour());
    TEST_ASSERT_EQUAL_UINT8(30, firstUtc.minute());

    // After first occurrence (00:45 UTC): picks standard-time occurrence (01:30 UTC)
    DateTime afterFirst(2026, 10, 25, 0, 45, 0);
    DateTime secondUtc = RTClock::localToUtc(ambigLocal, afterFirst.unixtime());
    TEST_ASSERT_EQUAL_UINT8(1, secondUtc.hour());
    TEST_ASSERT_EQUAL_UINT8(30, secondUtc.minute());
}

static void test_rtclock_midrun_begin_preserves_ram_and_restores_lost_power(void) {
    TEST_ASSERT_TRUE(rtclock.begin());
    rtclock.set(2026, 6, 15, 14, 30, 0);
    TEST_ASSERT_TRUE(gState.rtc_valid);

    // 1. Mid-run I2C bus recovery when RTC temporarily NACKs must preserve RAM validity
    mockRtc.mockPresent = false;
    TEST_ASSERT_FALSE(rtclock.begin());
    TEST_ASSERT_TRUE(gState.rtc_valid);

    // 2. Mid-run RTC power glitch (lostPower=true) when RAM time is valid restores RTC hardware
    mockRtc.mockPresent = true;
    mockRtc.mockLostPower = true;
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_FALSE(mockRtc.mockLostPower);
}

static void test_rtclock_refresh_local_time_on_dst_toggle(void) {
    gState.auto_dst = true;
    rtclock.begin();
    // Summer local 11:00 (with DST+1 in UTC+0 -> 10:00 UTC)
    rtclock.set(2026, 7, 15, 11, 0, 0);
    TEST_ASSERT_EQUAL_UINT8(11, gState.now.hour);

    // Disable auto_dst and refresh immediately without waiting 30s hardware poll
    gState.auto_dst = false;
    rtclock.refreshLocalTime();
    TEST_ASSERT_EQUAL_UINT8(10, gState.now.hour);
}

static void test_rtclock_initial_lost_power_preserves_osf_and_rejects_invalid_set(void) {
    mockRtc.mockPresent = true;
    mockRtc.mockLostPower = true;
    gState.rtc_valid = false;

    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_FALSE(gState.rtc_valid);
    // Hardware OSF must NOT be cleared on initial boot when RAM time was invalid
    TEST_ASSERT_TRUE(mockRtc.mockLostPower);

    // Invalid calendar date (Feb 30) must return false without changing clock or revision
    uint32_t revBefore = rtclock.revision();
    TEST_ASSERT_FALSE(rtclock.set(2026, 2, 30, 12, 0, 0));
    TEST_ASSERT_FALSE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_UINT32(revBefore, rtclock.revision());

    // Valid set while RTC hardware missing (mockPresent=false) returns false but updates RAM fallback
    mockRtc.mockPresent = false;
    TEST_ASSERT_FALSE(rtclock.set(2026, 6, 15, 10, 0, 0));
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_UINT32(revBefore + 1, rtclock.revision());
}

static void test_rtclock_hotplug_validates_reading_and_tracks_revision(void) {
    mockRtc.mockPresent = false;
    TEST_ASSERT_FALSE(rtclock.begin());
    TEST_ASSERT_FALSE(gState.rtc_valid);

    // Re-attach RTC carrying invalid year (2000) -> hotplug must keep rtc_valid false
    mockRtc.mockPresent = true;
    mockRtc.adjust(DateTime(2000, 1, 1, 0, 0, 0));
    advanceMockMillis(35000);
    rtclock.update();
    TEST_ASSERT_FALSE(gState.rtc_valid);

    // Valid hardware time succeeds and valid set() increments revision
    mockRtc.adjust(DateTime(2026, 6, 15, 9, 0, 0));
    advanceMockMillis(35000);
    rtclock.update();
    TEST_ASSERT_TRUE(gState.rtc_valid);

    uint32_t rev = rtclock.revision();
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 30, 0));
    TEST_ASSERT_EQUAL_UINT32(rev + 1, rtclock.revision());
}

static void test_rtclock_battery_warning_dedup_export_deferral_and_hotplug_logs(void) {
    TEST_ASSERT_TRUE(rtclock.begin());
    Serial.reset();
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 12, 0, 0));
#if LOG_LEVEL >= LVL_INFO
    char expectedSet[128];
    snprintf(expectedSet, sizeof(expectedSet), TXT_LOG_RTC_TIME_SET, 2026, 6, 15, 12, 0, 0);
    size_t firstPos = Serial.outputBuffer.find(expectedSet);
    TEST_ASSERT_TRUE(firstPos != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedSet, firstPos + 1) == std::string::npos);
#endif
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_RTC_NOT_FOUND) == std::string::npos);

    // 1. Persistent lostPower across repeated 30 s polls logs warning only once until a clean poll
    mockRtc.mockLostPower = true;
    advanceMockMillis(31000);
    Serial.reset();
    rtclock.update();
    TEST_ASSERT_TRUE(rtclock._batRecoveryWarned);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_RTC_BAT_FAIL_REC) != std::string::npos);
#endif

    mockRtc.mockLostPower = true;
    advanceMockMillis(31000);
    Serial.reset();
    rtclock.update();
    TEST_ASSERT_TRUE(rtclock._batRecoveryWarned);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_RTC_BAT_FAIL_REC) == std::string::npos);

    // Clean poll (mockLostPower == false) resets _batRecoveryWarned so a future battery glitch logs again
    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_FALSE(rtclock._batRecoveryWarned);

    // 2. While CSV export is active (_log_suspended = true), 30 s hardware poll is deferred so alerts aren't swallowed
    _log_suspended = true;
    mockRtc.mockLostPower = true;
    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_TRUE(mockRtc.mockLostPower);
    TEST_ASSERT_FALSE(rtclock._batRecoveryWarned);

    _log_suspended = false;
    Serial.reset();
    rtclock.update();
    TEST_ASSERT_TRUE(rtclock._batRecoveryWarned);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_RTC_BAT_FAIL_REC) != std::string::npos);
#endif

    // 3. Hotplug with software-valid clock and lostPower restores RAM time to RTC without
    //    spuriously bumping revision (zero jump) and logs HOT_RESTORED
    rtclock._found = false;
    mockRtc.mockPresent = true;
    mockRtc.mockLostPower = true;
    uint32_t revBefore = rtclock.revision();
    advanceMockMillis(31000);
    Serial.reset();
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT32(revBefore, rtclock.revision());
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_RTC_HOT_RESTORED) != std::string::npos);
#endif

    // 4. Hotplug when RAM clock is invalid and lostPower is set logs TXT_LOG_RTC_BAT_LOW
    rtclock._found = false;
    gState.rtc_valid = false;
    mockRtc.mockLostPower = true;
    advanceMockMillis(31000);
    Serial.reset();
    rtclock.update();
    TEST_ASSERT_FALSE(gState.rtc_valid);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_RTC_BAT_LOW) != std::string::npos);
#endif

    // 5. Unexpected RTC time jump (> 300s drift) increments revision and logs TXT_LOG_RTC_TIME_JUMP
    mockRtc.mockLostPower = false;
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 0, 0));
    uint32_t revBeforeJump = rtclock.revision();
    mockRtc.adjust(DateTime(gState.now.unix + 3600UL)); // +1h UTC jump
    advanceMockMillis(31000);
    Serial.reset();
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT32(revBeforeJump + 1, rtclock.revision());
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_RTC_TIME_JUMP) != std::string::npos);
#endif
}

inline static uint8_t _mockRtcErrCbCalls = 0;
static void _mockRtcErrCb() {
    _mockRtcErrCbCalls++;
}

static void test_rtclock_i2c_read_fail_blocks_spurious_adjust_and_hotplug_corrupt_guard(void) {
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 0, 0));
    uint32_t revBefore = rtclock.revision();

    // 1. Even if mockLostPower is spuriously set, an I2C read error must NEVER call _rtc.adjust(),
    //    and 3 consecutive read failures must trigger _errorCb and reset _found = false.
    _mockRtcErrCbCalls = 0;
    rtclock.setErrorCallback(_mockRtcErrCb);
    mockRtc.mockLostPower = true;
    mockRtc.mockI2cReadFail = true;
    DateTime hwBefore = mockRtc.now();

    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_TRUE(mockRtc.mockLostPower); // adjust() was NOT called!
    TEST_ASSERT_EQUAL_UINT32(hwBefore.unixtime(), mockRtc.now().unixtime());
    TEST_ASSERT_EQUAL_UINT8(1, rtclock._consecErrors);
    TEST_ASSERT_EQUAL_UINT8(0, _mockRtcErrCbCalls);

    advanceMockMillis(6000);
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT8(2, rtclock._consecErrors);

    advanceMockMillis(6000);
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT8(0, rtclock._consecErrors);
    TEST_ASSERT_FALSE(rtclock.isPresent());
    TEST_ASSERT_EQUAL_UINT8(1, _mockRtcErrCbCalls);
    TEST_ASSERT_TRUE(gState.rtc_valid); // RAM software clock preserved mid-run

    // 2. Hotplug when wasValid == true, !_lostPower, and corrupt DateTime (year 2000):
    //    must NOT write RAM time to RTC, must NOT bump revision, and must leave _found = false.
    mockRtc.mockI2cReadFail = false;
    mockRtc.mockLostPower = false;
    mockRtc.adjust(DateTime(2000, 1, 1, 0, 0, 0));
    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_FALSE(rtclock.isPresent());
    TEST_ASSERT_EQUAL_UINT32(revBefore, rtclock.revision());
    TEST_ASSERT_EQUAL_UINT16(2000, mockRtc.now().year()); // untouched

    // 3. Hotplug with I2C read fail right after ACK also keeps _found = false
    mockRtc.mockI2cReadFail = true;
    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_FALSE(rtclock.isPresent());
    TEST_ASSERT_EQUAL_UINT32(revBefore, rtclock.revision());

    rtclock.setErrorCallback(nullptr);
}

static void test_rtclock_battery_low_latch_periodic_recheck_and_clear(void) {
    // 1. Cold boot with OSF active sets isBatteryLow() immediately; 30 s check keeps it while OSF stays set
    mockRtc.mockPresent = true;
    mockRtc.mockLostPower = true;
    gState.rtc_valid = false;
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_FALSE(gState.rtc_valid);
    TEST_ASSERT_TRUE(rtclock.isBatteryLow());

    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_FALSE(gState.rtc_valid);
    TEST_ASSERT_TRUE(rtclock.isBatteryLow());

    // 2. If OSF clears on a periodic 30 s recheck while !rtc_valid (contact/fluke resolved), auto-recovers
    mockRtc.mockLostPower = false;
    mockRtc.adjust(DateTime(2026, 6, 15, 9, 0, 0));
    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_FALSE(rtclock.isBatteryLow());

    // 3. Mid-run battery loss when RAM time is valid restores RTC but keeps isBatteryLow() latched across clean polls
    mockRtc.mockLostPower = true;
    advanceMockMillis(31000);
    Serial.reset();
    rtclock.update();
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_FALSE(mockRtc.mockLostPower);
    TEST_ASSERT_TRUE(rtclock.isBatteryLow());
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_RTC_BAT_FAIL_REC) != std::string::npos);
#endif

    // Clean 30 s poll and mid-run recoverI2C (begin() with wasValid=true) must NOT wipe active battery warning
    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_TRUE(rtclock.isBatteryLow());
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(rtclock.isBatteryLow());

    // 4. Failed set() keeps isBatteryLow() latched; successful set() clears it
    mockRtc.mockPresent = false;
    TEST_ASSERT_FALSE(rtclock.set(2026, 6, 15, 10, 0, 0));
    TEST_ASSERT_TRUE(rtclock.isBatteryLow());

    mockRtc.mockPresent = true;
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 5, 0));
    TEST_ASSERT_FALSE(rtclock.isBatteryLow());

    // 5. Hotplug recovery with OSF active latches isBatteryLow() and logs battery warning
    rtclock._found = false;
    mockRtc.mockLostPower = true;
    advanceMockMillis(31000);
    Serial.reset();
    rtclock.update();
    TEST_ASSERT_TRUE(rtclock.isBatteryLow());
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_RTC_BAT_FAIL_REC) != std::string::npos);
#endif
}

static void test_rtclock_manual_revision_only_tracks_valid_sets(void) {
    TEST_ASSERT_EQUAL_UINT32(0, rtclock.manualRevision());
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_EQUAL_UINT32(0, rtclock.manualRevision());

    // Invalid calendar dates/years must NOT increment manualRevision()
    TEST_ASSERT_FALSE(rtclock.set(2026, 2, 30, 12, 0, 0));
    TEST_ASSERT_EQUAL_UINT32(0, rtclock.manualRevision());
    TEST_ASSERT_FALSE(rtclock.set(DATE_YEAR_MIN - 1, 6, 15, 12, 0, 0));
    TEST_ASSERT_EQUAL_UINT32(0, rtclock.manualRevision());

    // Valid set() with hardware present increments manualRevision()
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 0, 0));
    TEST_ASSERT_EQUAL_UINT32(1, rtclock.manualRevision());

    // Valid set() falling back to software RAM clock still increments manualRevision()
    mockRtc.mockPresent = false;
    TEST_ASSERT_FALSE(rtclock.set(2026, 6, 15, 10, 5, 0));
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_UINT32(2, rtclock.manualRevision());

    // Hotplug sync with >300s drift bumps revision() but NOT manualRevision()
    rtclock._found = false;
    mockRtc.mockPresent = true;
    mockRtc.adjust(DateTime(2026, 6, 15, 9, 20, 0));
    uint32_t revBefore = rtclock.revision();
    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT32(revBefore + 1, rtclock.revision());
    TEST_ASSERT_EQUAL_UINT32(2, rtclock.manualRevision());

    // Large >300s jump on hotplug logs TXT_LOG_RTC_TIME_JUMP
    rtclock._found = false;
    mockRtc.adjust(DateTime(gState.now.unix + 7200UL));
    Serial.reset();
    advanceMockMillis(31000);
    rtclock.update();
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_RTC_TIME_JUMP) != std::string::npos);
#endif

    // Hotplug OSF RAM restore keeps revision() and manualRevision() unchanged (zero jump)
    rtclock._found = false;
    mockRtc.mockLostPower = true;
    revBefore = rtclock.revision();
    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT32(revBefore, rtclock.revision());
    TEST_ASSERT_EQUAL_UINT32(2, rtclock.manualRevision());

    // Zero-drift hotplug sync while already valid also avoids spurious revision() bump
    rtclock._found = false;
    mockRtc.mockLostPower = false;
    advanceMockMillis(31000);
    mockRtc.adjust(DateTime(gState.now.unix + 31UL));
    revBefore = rtclock.revision();
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT32(revBefore, rtclock.revision());
    TEST_ASSERT_EQUAL_UINT32(2, rtclock.manualRevision());

    // >300s hardware clock drift bumps revision() but NOT manualRevision()
    mockRtc.adjust(DateTime(2026, 6, 15, 11, 0, 0));
    revBefore = rtclock.revision();
    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT32(revBefore + 1, rtclock.revision());
    TEST_ASSERT_EQUAL_UINT32(2, rtclock.manualRevision());
}

static void test_rtclock_adjust_verify_bcd_12h_0xff_and_no_sw_fallback(void) {
    // 1. Successful set() updates _lastReadMs to millis() (no redundant poll on next loop)
    setMockMillis(50000);
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 0, 0));
    TEST_ASSERT_EQUAL_UINT32(50000UL, rtclock._lastReadMs);

    // 2. Silent adjust() failure on an RTC holding an older valid date MUST fail verification
    mockRtc.mockAdjustFail = true;
    uint32_t revBefore = rtclock.revision();
    uint32_t manRevBefore = rtclock.manualRevision();
    TEST_ASSERT_FALSE(rtclock.set(2026, 6, 15, 14, 0, 0, /*allowSwFallback=*/false));
    TEST_ASSERT_EQUAL_UINT8(10, gState.now.hour); // RAM untouched when allowSwFallback=false
    TEST_ASSERT_EQUAL_UINT32(revBefore, rtclock.revision());
    TEST_ASSERT_EQUAL_UINT32(manRevBefore, rtclock.manualRevision());
    mockRtc.mockAdjustFail = false;

    // 3. allowSwFallback=false when RTC is absent keeps rtc_valid=false
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = false;
    gState.rtc_valid = false;
    TEST_ASSERT_FALSE(rtclock.set(2026, 6, 15, 11, 0, 0, /*allowSwFallback=*/false));
    TEST_ASSERT_FALSE(gState.rtc_valid);

    // 4. Raw DS3231 Wire/BCD decoding: 12-hour AM/PM and 0xFF floating-bus rejection
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = true;
    mockRtc.mockRawOverride = true;
    mockRtc.mockRawStatus = 0x00;

    // Helper: sec=05, min=15, dow=2, day=15, month=06, year=26 (2026)
    auto setRaw12h = [&](uint8_t hrReg) {
        mockRtc.mockRawTime[0] = 0x05;
        mockRtc.mockRawTime[1] = 0x15;
        mockRtc.mockRawTime[2] = hrReg;
        mockRtc.mockRawTime[3] = 0x02;
        mockRtc.mockRawTime[4] = 0x15;
        mockRtc.mockRawTime[5] = 0x06;
        mockRtc.mockRawTime[6] = 0x26;
    };

    bool ok = false, lost = false;
    // 12:15 AM (bit6=1, PM=0, BCD 12 = 0x12 -> 0x52) -> 00:15
    setRaw12h(0x52);
    DateTime dt = rtclock._readRtc(ok, lost);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_FALSE(lost);
    TEST_ASSERT_EQUAL_UINT8(0, dt.hour());
    TEST_ASSERT_EQUAL_UINT8(15, dt.minute());

    // 05:15 AM (bit6=1, PM=0, BCD 05 = 0x05 -> 0x45) -> 05:15
    setRaw12h(0x45);
    dt = rtclock._readRtc(ok, lost);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(5, dt.hour());

    // 12:15 PM (bit6=1, PM=1, BCD 12 = 0x12 -> 0x72) -> 12:15
    setRaw12h(0x72);
    dt = rtclock._readRtc(ok, lost);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(12, dt.hour());

    // 05:15 PM (bit6=1, PM=1, BCD 05 = 0x05 -> 0x65) -> 17:15
    setRaw12h(0x65);
    dt = rtclock._readRtc(ok, lost);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(17, dt.hour());

    // All-0xFF floating bus must be rejected (ok=false), NOT mistaken for valid OSF!
    mockRtc.mockRawStatus = 0xFF;
    memset(mockRtc.mockRawTime, 0xFF, 7);
    dt = rtclock._readRtc(ok, lost);
    TEST_ASSERT_FALSE(ok);

    // Invalid reserved status bit (0x10) also rejected
    mockRtc.mockRawStatus = 0x10;
    dt = rtclock._readRtc(ok, lost);
    TEST_ASSERT_FALSE(ok);

    // Genuine OSF (0x80, reserved bits 6..4 == 0) with corrupt BCD returns ok=true, lostPower=true
    mockRtc.mockRawStatus = 0x80;
    dt = rtclock._readRtc(ok, lost);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_TRUE(lost);

    // 5. suspended_until shift clamps to 2099-12-31 23:59:59 UTC (4102444799UL), never UINT32_MAX
    rtclock = RTClock();
    mockRtc.resetMock();
    storage.begin();
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 0, 0));
    gState.suspended = true;
    gState.suspended_until = gState.now.unix + 10UL * 86400UL;
    TEST_ASSERT_TRUE(rtclock.set(2099, 12, 30, 12, 0, 0));
    TEST_ASSERT_EQUAL_UINT32(4102444799UL, gState.suspended_until);
}

static void test_rtclock_osf_recovery_advances_sw_clock_before_restore(void) {
    // 1. Periodic update() OSF restore preserves elapsed seconds since last SW tick
    setMockMillis(1000);
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 0, 0));
    const uint32_t baseUnix = gState.now.unix;

    mockRtc.mockLostPower = true;
    advanceMockMillis(45000UL); // 45s elapsed without intermediate update()
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT32(baseUnix + 45UL, gState.now.unix);
    TEST_ASSERT_EQUAL_UINT32(baseUnix + 45UL, mockRtc.now().unixtime());

    // 2. Hotplug OSF restore also advances SW clock before writing back to DS3231
    rtclock._found = false;
    mockRtc.mockLostPower = true;
    advanceMockMillis(35000UL);
    rtclock.update();
    TEST_ASSERT_TRUE(rtclock.isPresent());
    TEST_ASSERT_EQUAL_UINT32(baseUnix + 80UL, gState.now.unix);
    TEST_ASSERT_EQUAL_UINT32(baseUnix + 80UL, mockRtc.now().unixtime());

    // 3. Mid-run begin() (e.g. recoverI2C()) with OSF advances SW clock before restoring RTC
    mockRtc.mockLostPower = true;
    advanceMockMillis(12000UL);
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_EQUAL_UINT32(baseUnix + 92UL, gState.now.unix);
    TEST_ASSERT_EQUAL_UINT32(baseUnix + 92UL, mockRtc.now().unixtime());

    // 4. Mid-run begin() during recoverI2C() bumps revision() on >300s jump or !wasValid->valid,
    //    without touching manualRevision() or bumping on small (<300s) syncs
    const uint32_t revSmall = rtclock.revision();
    const uint32_t manSmall = rtclock.manualRevision();
    mockRtc.adjust(DateTime(gState.now.unix + 10UL));
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_EQUAL_UINT32(revSmall, rtclock.revision());
    TEST_ASSERT_EQUAL_UINT32(manSmall, rtclock.manualRevision());

    mockRtc.adjust(DateTime(gState.now.unix + 3600UL)); // +1h jump during I2C recovery
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_EQUAL_UINT32(revSmall + 1, rtclock.revision());
    TEST_ASSERT_EQUAL_UINT32(manSmall, rtclock.manualRevision());

    gState.rtc_valid = false;
    const uint32_t revInvalid = rtclock.revision();
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_UINT32(revInvalid + 1, rtclock.revision());
    TEST_ASSERT_EQUAL_UINT32(manSmall, rtclock.manualRevision());

    // 5. Periodic update() applyUtc() also bumps revision() when transitioning !wasRtcValid -> valid
    rtclock._found = true;
    gState.rtc_valid = false;
    mockRtc.mockLostPower = false;
    const uint32_t revBeforeUpdate = rtclock.revision();
    advanceMockMillis(31000UL);
    rtclock.update();
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_UINT32(revBeforeUpdate + 1, rtclock.revision());
    TEST_ASSERT_EQUAL_UINT32(manSmall, rtclock.manualRevision());
}

static void test_rtclock_failed_set_aligns_hotplug_retry_interval(void) {
    setMockMillis(1000);
    mockRtc.mockPresent = false;
    TEST_ASSERT_FALSE(rtclock.begin());

    // Failed set() mid-interval aligns _lastReadMs with _lastRtcRetryMs
    advanceMockMillis(15000UL); // millis = 16000
    TEST_ASSERT_FALSE(rtclock.set(2026, 6, 15, 10, 0, 0, false));

    // Reconnect hardware; hotplug must succeed promptly at +30 s (millis = 46000), not slip to 60 s
    mockRtc.mockPresent = true;
    mockRtc.adjust(DateTime(2026, 6, 15, 10, 0, 0));
    advanceMockMillis(30000UL); // millis = 46000
    rtclock.update();
    TEST_ASSERT_TRUE(rtclock.isPresent());
    TEST_ASSERT_TRUE(gState.rtc_valid);
}

static void test_rtclock_hotplug_osf_restore_reanchors_sw_clock(void) {
    setMockMillis(1000UL);
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 0, 0));
    const uint32_t baseUnix = gState.now.unix;

    // Disconnect and simulate OSF power loss while RAM clock stays valid
    rtclock._found = false;
    mockRtc.mockLostPower = true;
    advanceMockMillis(35500UL); // millis = 36500 (500 ms fractional remainder before hotplug)
    rtclock.update();

    TEST_ASSERT_TRUE(rtclock.isPresent());
    TEST_ASSERT_FALSE(rtclock._lostPower);
    TEST_ASSERT_EQUAL_UINT32(baseUnix + 35UL, gState.now.unix);
    TEST_ASSERT_EQUAL_UINT32(millis(), rtclock._anchorMs);
    TEST_ASSERT_EQUAL_UINT32(gState.now.unix, rtclock._anchorUnix);
    TEST_ASSERT_EQUAL_UINT32(gState.now.unix, rtclock._lastKnownUnix);
}

static void test_rtclock_begin_osf_restore_accepts_valid_utc_across_year_2100_local(void) {
    // 2099-12-31 23:30:00 UTC is valid (<= UNIX_MAX_VALID), even if a positive timezone maps local year to 2100
    const uint32_t late2099Utc = DateTime(2099, 12, 31, 23, 30, 0).unixtime();
    gState.rtc_valid = true;
    gState.now = { 2100, 1, 1, 0, 30, 0, 5, late2099Utc };
    rtclock._anchorMs = millis();
    rtclock._anchorUnix = late2099Utc;
    rtclock._lastKnownUnix = late2099Utc;

    mockRtc.mockLostPower = true;
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_FALSE(rtclock._lostPower);
    TEST_ASSERT_EQUAL_UINT32(late2099Utc, mockRtc.now().unixtime());
}

static void test_rtclock_set_clears_consec_errors_and_update_osf_bounds(void) {
    // 1. Successful hardware set() resets _consecErrors so one later glitch does not trigger bus recovery
    static int errCbCalls = 0;
    errCbCalls = 0;
    rtclock.setErrorCallback([]() { errCbCalls++; });
    TEST_ASSERT_TRUE(rtclock.begin());
    rtclock._consecErrors = 2;

    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 0, 0));
    TEST_ASSERT_EQUAL_UINT8(0, rtclock._consecErrors);

    mockRtc.mockI2cReadFail = true;
    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_EQUAL_INT(0, errCbCalls);
    TEST_ASSERT_EQUAL_UINT8(1, rtclock._consecErrors);
    mockRtc.mockI2cReadFail = false;

    // 2. update() OSF restore falls back to localToUtc() when gState.now.unix > UNIX_MAX_VALID
    gState.rtc_valid = true;
    gState.now = { 2026, 6, 15, 12, 0, 0, 1, UNIX_MAX_VALID + 100UL };
    rtclock._anchorMs = millis();
    rtclock._anchorUnix = gState.now.unix;
    rtclock._lastKnownUnix = gState.now.unix;
    mockRtc.mockLostPower = true;
    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_FALSE(rtclock._lostPower);
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_UINT16(2026, gState.now.year);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(UNIX_MAX_VALID, gState.now.unix);
}

static void test_rtclock_software_clock_clamps_at_2099_max_valid(void) {
    gState.rtc_valid = true;
    gState.now.unix = UNIX_MAX_VALID - 4UL;
    rtclock._anchorUnix = 0;
    rtclock._lastKnownUnix = 0;

    // Initial anchor sync at UNIX_MAX_VALID - 4
    rtclock._incrementSoftwareClock();
    TEST_ASSERT_EQUAL_UINT32(UNIX_MAX_VALID - 4UL, gState.now.unix);

    // Normal 2 s advance within bounds
    advanceMockMillis(2000UL);
    rtclock._incrementSoftwareClock();
    TEST_ASSERT_EQUAL_UINT32(UNIX_MAX_VALID - 2UL, gState.now.unix);

    // Overshoot past 2099-12-31 23:59:59 UTC clamps cleanly at UNIX_MAX_VALID
    advanceMockMillis(10000UL);
    rtclock._incrementSoftwareClock();
    TEST_ASSERT_EQUAL_UINT32(UNIX_MAX_VALID, gState.now.unix);

    // Further time elapsing stays saturated at UNIX_MAX_VALID without wrapping
    advanceMockMillis(60000UL);
    rtclock._incrementSoftwareClock();
    TEST_ASSERT_EQUAL_UINT32(UNIX_MAX_VALID, gState.now.unix);
}

static void test_rtclock_fallback_placeholder_respects_timezone_offset(void) {
    DateTime expected = RTClock::utcToLocal(DateTime(UNIX_DEFAULT_FALLBACK));

    // 1. begin() with OSF and out-of-range hardware year aligns initAppState() placeholder to local TZ
    initAppState();
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = true;
    mockRtc.adjust(DateTime(2000, 1, 1, 0, 0, 0));
    mockRtc.mockLostPower = true;

    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_FALSE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_UINT32(UNIX_DEFAULT_FALLBACK, gState.now.unix);
    TEST_ASSERT_EQUAL_UINT16(expected.year(), gState.now.year);
    TEST_ASSERT_EQUAL_UINT8(expected.month(), gState.now.month);
    TEST_ASSERT_EQUAL_UINT8(expected.day(), gState.now.day);
    TEST_ASSERT_EQUAL_UINT8(expected.hour(), gState.now.hour);
    TEST_ASSERT_EQUAL_UINT8(expected.minute(), gState.now.min);

    // 2. begin() with missing RTC after initAppState() also immediately aligns placeholder to local TZ
    initAppState();
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = false;
    TEST_ASSERT_FALSE(rtclock.begin());
    TEST_ASSERT_FALSE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_UINT32(UNIX_DEFAULT_FALLBACK, gState.now.unix);
    TEST_ASSERT_EQUAL_UINT16(expected.year(), gState.now.year);
    TEST_ASSERT_EQUAL_UINT8(expected.month(), gState.now.month);
    TEST_ASSERT_EQUAL_UINT8(expected.day(), gState.now.day);
    TEST_ASSERT_EQUAL_UINT8(expected.hour(), gState.now.hour);
    TEST_ASSERT_EQUAL_UINT8(expected.minute(), gState.now.min);

    // 3. update() hotplug-missing fallback also seeds local TZ consistently
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = false;
    gState.rtc_valid = false;
    gState.now = {};
    advanceMockMillis(31000UL);
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT32(UNIX_DEFAULT_FALLBACK, gState.now.unix);
    TEST_ASSERT_EQUAL_UINT16(expected.year(), gState.now.year);
    TEST_ASSERT_EQUAL_UINT8(expected.hour(), gState.now.hour);

    // 4. begin() on cold-boot corrupt I2C read (!readOk) and invalid non-OSF date also aligns fallback TZ
    initAppState();
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = true;
    mockRtc.mockRawOverride = true;
    mockRtc.mockRawStatus = 0xFF; // floating bus -> !readOk
    TEST_ASSERT_FALSE(rtclock.begin());
    TEST_ASSERT_FALSE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_UINT32(UNIX_DEFAULT_FALLBACK, gState.now.unix);
    TEST_ASSERT_EQUAL_UINT16(expected.year(), gState.now.year);
    TEST_ASSERT_EQUAL_UINT8(expected.hour(), gState.now.hour);

    initAppState();
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = true;
    mockRtc.adjust(DateTime(2000, 1, 1, 0, 0, 0)); // out-of-range without OSF -> commitUtc fails
    mockRtc.mockLostPower = false;
    TEST_ASSERT_FALSE(rtclock.begin());
    TEST_ASSERT_FALSE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_UINT32(UNIX_DEFAULT_FALLBACK, gState.now.unix);
    TEST_ASSERT_EQUAL_UINT16(expected.year(), gState.now.year);
    TEST_ASSERT_EQUAL_UINT8(expected.hour(), gState.now.hour);

    // 5. Repeated begin() during I2C recovery while !wasValid preserves elapsed software-clock time
    advanceMockMillis(120000UL); // +2 min on software clock
    mockRtc.mockPresent = false;
    TEST_ASSERT_FALSE(rtclock.begin());
    TEST_ASSERT_FALSE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_UINT32(UNIX_DEFAULT_FALLBACK + 120UL, gState.now.unix);

    advanceMockMillis(60000UL); // +1 min more, OSF + year 2000 on recovery
    mockRtc.mockPresent = true;
    mockRtc.adjust(DateTime(2000, 1, 1, 0, 0, 0));
    mockRtc.mockLostPower = true;
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_FALSE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_UINT32(UNIX_DEFAULT_FALLBACK + 180UL, gState.now.unix);
}

static void test_rtclock_osf_out_of_range_bcd_begin_fallthrough_and_local_to_utc_clamp(void) {
    // 1. [L-8] Valid BCD but out-of-range fields (month=0, day=39) under genuine OSF (0x80)
    //    must report chip present + batteryLow (substituting 2000-01-01) instead of disconnected.
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = true;
    mockRtc.mockRawOverride = true;
    mockRtc.mockRawStatus = 0x80; // genuine OSF
    uint8_t badCal[7] = { 0x00, 0x00, 0x00, 0x01, 0x39, 0x00, 0x26 }; // day=39, month=0
    memcpy(mockRtc.mockRawTime, badCal, 7);
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(rtclock.isPresent());
    TEST_ASSERT_TRUE(rtclock.isBatteryLow());
    TEST_ASSERT_FALSE(gState.rtc_valid);

    // 2. [L-7] begin() when _lostPower && wasValid with corrupted/invalid prevTime must NOT fall through
    //    to commitUtc() and mark rtc_valid = true
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = true;
    mockRtc.adjust(DateTime(2000, 1, 1, 0, 0, 0));
    mockRtc.mockLostPower = true;
    gState.rtc_valid = true;
    gState.now = { 1999, 1, 1, 0, 0, 0, 5, 0 }; // invalid prevTime
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_FALSE(gState.rtc_valid);

    // 3. [L-9 / F20] localToUtc() clamps to SECONDS_FROM_1970_TO_2000 (avoiding RTClib year-2106 underflow)
    //    and refreshLocalTime() guards UNIX_MAX_VALID
    DateTime clamped = RTClock::localToUtc(DateTime(0UL));
    TEST_ASSERT_EQUAL_UINT32((uint32_t)SECONDS_FROM_1970_TO_2000, clamped.unixtime());
    TEST_ASSERT_EQUAL_UINT16(2000, clamped.year());

    gState.now.unix = UNIX_MAX_VALID + 100UL;
    gState.now.year = 2026;
    rtclock.refreshLocalTime();
    TEST_ASSERT_EQUAL_UINT16(2026, gState.now.year);

    // 4. [F14] begin() must NOT clear _batteryLow when an all-zero corrupt read fails _isValidDateTime()
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = true;
    mockRtc.mockLostPower = true;
    gState.rtc_valid = false;
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(rtclock.isBatteryLow());
    TEST_ASSERT_FALSE(gState.rtc_valid);

    mockRtc.mockRawOverride = true;
    mockRtc.mockRawStatus = 0x00; // OSF=0
    memset(mockRtc.mockRawTime, 0x00, sizeof(mockRtc.mockRawTime)); // month=0, day=0 (corrupt)
    TEST_ASSERT_FALSE(rtclock.begin());
    TEST_ASSERT_TRUE(rtclock.isBatteryLow());
    TEST_ASSERT_FALSE(gState.rtc_valid);
    mockRtc.mockRawOverride = false;
}

static void test_rtclock_p2_recovery_throttle_eosc_clear_and_dst_pass2_disambiguation(void) {
    // 1. [H-5] When recoverI2CWith() is throttled during RTClock's 3rd read error,
    //    onRecoveryThrottled() keeps _found=true and retries in 10 s instead of permanently
    //    dropping out of bus recovery. Also verifies 10-miss hotplug backoff triggers recovery.
    static int sCbCalls = 0;
    static bool sSimulateThrottle = true;
    sCbCalls = 0;
    sSimulateThrottle = true;

    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.adjust(DateTime(2026, 6, 15, 10, 0, 0));
    TEST_ASSERT_TRUE(rtclock.begin());
    rtclock.setErrorCallback([]() {
        sCbCalls++;
        if (sSimulateThrottle) {
            rtclock.onRecoveryThrottled();
        }
    });

    mockRtc.mockI2cReadFail = true;
    advanceMockMillis(30000UL); rtclock.update(); // error 1 (backoff -> 5 s)
    advanceMockMillis(5000UL);  rtclock.update(); // error 2 (backoff -> 5 s)
    advanceMockMillis(5000UL);  rtclock.update(); // error 3 -> _errorCb throttled!
    TEST_ASSERT_EQUAL_INT(1, sCbCalls);
    TEST_ASSERT_TRUE(rtclock.isPresent());        // Must remain _found=true!
    TEST_ASSERT_EQUAL_UINT8(2, rtclock._consecErrors);

    // 10 s later, throttle clears -> next read error immediately invokes _errorCb unthrottled
    sSimulateThrottle = false;
    advanceMockMillis(10000UL);
    rtclock.update();
    TEST_ASSERT_EQUAL_INT(2, sCbCalls);
    TEST_ASSERT_FALSE(rtclock.isPresent());

    // Even while !_found (e.g. a single unthrottled recovery failed), 10 x 30 s misses invoke _errorCb
    mockRtc.mockPresent = false;
    for (int i = 0; i < 10; i++) {
        advanceMockMillis(30000UL);
        rtclock.update();
    }
    TEST_ASSERT_EQUAL_INT(3, sCbCalls);

    // 2. [M-9] _adjustAndVerify() clears DS3231 /EOSC (bit 7 of 0x0E) and OSF (bit 7 of 0x0F)
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockControlReg = 0x9C; // /EOSC=1 (oscillator disabled on VBAT!)
    mockRtc.mockLostPower = true;
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 12, 0, 0));
    TEST_ASSERT_EQUAL_HEX8(0x1C, mockRtc.mockControlReg); // /EOSC cleared, other bits preserved
    TEST_ASSERT_FALSE(mockRtc.mockLostPower);

    // 3. [M-10] RTClock::set() during EU DST fall-back Pass 2 stays in Pass 2 instead of jumping -1 h
    rtclock = RTClock();
    mockRtc.resetMock();
    gState.auto_dst = true;
    const DateTime pass2InitUtc(2026, 10, 25, 1, 30, 0); // Pass 2 (STD)
    mockRtc.adjust(pass2InitUtc);
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_EQUAL_UINT32(pass2InitUtc.unixtime(), gState.now.unix);
    const DateTime pass2InitLoc = RTClock::utcToLocal(pass2InitUtc);
    // Adjust 1 minute forward inside Pass 2 (same ambiguous local hour)
    TEST_ASSERT_TRUE(rtclock.set(pass2InitLoc.year(), pass2InitLoc.month(), pass2InitLoc.day(),
                                 pass2InitLoc.hour(), (uint8_t)(pass2InitLoc.minute() + 1U), 0));
    TEST_ASSERT_EQUAL_UINT32(pass2InitUtc.unixtime() + 60UL, gState.now.unix);
}

static void test_rtclock_hotplug_throttled_recovery_retries_on_next_poll(void) {
    // F2: When _pollHotplug() hits 10 misses and the shared I2C throttle defers recovery,
    // _hotplugMisses stays at 9 so the next 30 s poll retries instead of waiting 5 min.
    static int sCalls = 0;
    static bool sThrottle = true;
    sCalls = 0;
    sThrottle = true;

    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.adjust(DateTime(2026, 6, 15, 10, 0, 0));
    TEST_ASSERT_TRUE(rtclock.begin());

    rtclock.setErrorCallback([]() {
        sCalls++;
        if (sThrottle) {
            rtclock.onRecoveryThrottled();
        }
    });

    // Drop RTC so _pollHotplug runs on subsequent 30 s polls
    rtclock._found = false;
    mockRtc.mockPresent = false;
    for (int i = 0; i < 10; i++) {
        advanceMockMillis(30000UL);
        rtclock.update();
    }
    TEST_ASSERT_EQUAL_INT(1, sCalls);
    TEST_ASSERT_EQUAL_UINT8(9, rtclock._hotplugMisses);

    // Next single 30 s poll retries immediately (instead of waiting 10 more polls)
    sThrottle = false;
    advanceMockMillis(30000UL);
    rtclock.update();
    TEST_ASSERT_EQUAL_INT(2, sCalls);
    TEST_ASSERT_EQUAL_UINT8(0, rtclock._hotplugMisses);
}

static void test_rtclock_single_read_emi_jump_rejected_and_confirmed_jump_accepted(void) {
    // 1. Sync healthy hardware clock to 2026-06-15 07:00:00 UTC
    DateTime realUtc(2026, 6, 15, 7, 0, 0);
    mockRtc.adjust(realUtc);
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(gState.rtc_valid);
    const uint32_t revBefore = rtclock.revision();

    // 2. Inject a single-read EMI bit-flip returning a valid BCD date +10 years in the future
    //    (2036-06-15 07:00:30 UTC), while the immediate confirmation re-read returns real time.
    advanceMockMillis(30000UL);
    mockRtc.advanceHardwareClock(DateTime(2026, 6, 15, 7, 0, 30));
    mockRtc.mockRawStatus = 0x00;
    mockRtc.mockRawTime[0] = 0x30; // 30 s
    mockRtc.mockRawTime[1] = 0x00; // 00 m
    mockRtc.mockRawTime[2] = 0x07; // 07 h
    mockRtc.mockRawTime[3] = 0x01; // dow
    mockRtc.mockRawTime[4] = 0x15; // 15 day
    mockRtc.mockRawTime[5] = 0x06; // 06 month
    mockRtc.mockRawTime[6] = 0x36; // 2036 (valid BCD, +10 yr glitch!)
    mockRtc.mockRawOverride = true;
    mockRtc.mockRawOverrideOnce = true;

    rtclock.update();
    // Single-read glitch must be rejected: gState.now stays at 2026 and _revision unchanged
    TEST_ASSERT_EQUAL_UINT16(2026, gState.now.year);
    TEST_ASSERT_EQUAL_UINT32(revBefore, rtclock.revision());
    TEST_ASSERT_EQUAL_UINT8(1, rtclock._consecErrors);

    // 3. Same protection during hotplug and begin() when clock is already valid
    rtclock._found = false;
    advanceMockMillis(30000UL);
    mockRtc.advanceHardwareClock(DateTime(2026, 6, 15, 7, 1, 0));
    mockRtc.mockRawOverride = true;
    mockRtc.mockRawOverrideOnce = true;
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT16(2026, gState.now.year);
    TEST_ASSERT_EQUAL_UINT32(revBefore, rtclock.revision());
    TEST_ASSERT_FALSE(rtclock.isPresent());

    mockRtc.mockRawOverride = true;
    mockRtc.mockRawOverrideOnce = true;
    TEST_ASSERT_FALSE(rtclock.begin());
    TEST_ASSERT_EQUAL_UINT16(2026, gState.now.year);
    TEST_ASSERT_EQUAL_UINT32(revBefore, rtclock.revision());

    // 4. Genuine sustained hardware jump (+10 min) passes confirmation re-read and syncs
    DateTime genuineJump(2026, 6, 15, 7, 11, 0);
    mockRtc.advanceHardwareClock(genuineJump);
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_EQUAL_UINT32(genuineJump.unixtime(), gState.now.unix);
    TEST_ASSERT_EQUAL_UINT32(revBefore + 1UL, rtclock.revision());
}

static void test_rtclock_h4_m5_l4_strict_bcd_bits_sw_fallback_age_and_setup_set_guard(void) {
    // 1. [H4] _readRtc() rejects CH/reserved bit 7 (buf[0]), Century bit (buf[5]), and invalid DOW (buf[3])
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockRawOverride = true;
    mockRtc.mockRawStatus = 0x00; // !lostPower
    const uint8_t goodRaw[7] = { 0x00, 0x30, 0x10, 0x02, 0x15, 0x06, 0x26 }; // 2026-06-15 10:30:00 Mon
    memcpy(mockRtc.mockRawTime, goodRaw, 7);
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(gState.rtc_valid);

    // Reject buf[0] bit 7 (CH / reserved bit)
    rtclock = RTClock();
    memcpy(mockRtc.mockRawTime, goodRaw, 7);
    mockRtc.mockRawTime[0] |= 0x80;
    TEST_ASSERT_FALSE(rtclock.begin());

    // Reject buf[5] bit 7 (DS3231 Century bit)
    rtclock = RTClock();
    memcpy(mockRtc.mockRawTime, goodRaw, 7);
    mockRtc.mockRawTime[5] |= 0x80;
    TEST_ASSERT_FALSE(rtclock.begin());

    // Reject invalid DOW (0 and 8)
    rtclock = RTClock();
    memcpy(mockRtc.mockRawTime, goodRaw, 7);
    mockRtc.mockRawTime[3] = 0x00;
    TEST_ASSERT_FALSE(rtclock.begin());

    rtclock = RTClock();
    memcpy(mockRtc.mockRawTime, goodRaw, 7);
    mockRtc.mockRawTime[3] = 0x08;
    TEST_ASSERT_FALSE(rtclock.begin());
    mockRtc.mockRawOverride = false;

    // 2. [M5] SW fallback duration tracking + 24 h periodic warning + reset on HW recovery
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.adjust(DateTime(2026, 6, 15, 10, 0, 0));
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_EQUAL_UINT32(0UL, rtclock.swFallbackMinutes());

    mockRtc.mockI2cReadFail = true;
    advanceMockMillis(30000UL); rtclock.update();
    advanceMockMillis(5000UL);  rtclock.update();
    advanceMockMillis(5000UL);  rtclock.update(); // 3 errors -> _found = false
    TEST_ASSERT_FALSE(rtclock.isPresent());
    TEST_ASSERT_EQUAL_UINT32(0UL, rtclock.swFallbackMinutes());

    // Advance 24 h in crystal fallback -> hotplug poll emits 24 h drift warning
    Serial.reset();
    mockRtc.mockPresent = false;
    advanceMockMillis(24UL * 3600UL * 1000UL);
    rtclock.update();
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1440UL, rtclock.swFallbackMinutes());
#if LOG_LEVEL >= LVL_WARN
    char warnNeedle[96];
    snprintf(warnNeedle, sizeof(warnNeedle), TXT_LOG_RTC_SW_FALLBACK_AGE, 24UL);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_TAG_CLOCK) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(warnNeedle) != std::string::npos);
#endif

    // Recover HW RTC -> swFallbackMinutes() resets to 0
    mockRtc.mockI2cReadFail = false;
    mockRtc.mockPresent = true;
    mockRtc.advanceHardwareClock(DateTime(2026, 6, 16, 10, 0, 40));
    advanceMockMillis(30000UL);
    rtclock.update();
    TEST_ASSERT_TRUE(rtclock.isPresent());
    TEST_ASSERT_EQUAL_UINT32(0UL, rtclock.swFallbackMinutes());

    // 3. [L4] RTClock::set() while setup_done == false does not prematurely persist to NVS
    Preferences::resetStorage();
    storage = Storage();
    TEST_ASSERT_TRUE(storage.begin());
    gState.setup_done = false;
    gState.suspended = true;
    gState.suspended_until = gState.now.unix + 86400UL;
    const uint32_t origSuspUntil = gState.suspended_until;
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 16, 14, 0, 0));
    TEST_ASSERT_NOT_EQUAL(origSuspUntil, gState.suspended_until);
    TEST_ASSERT_EQUAL_UINT32(0UL, prefs.getBytesLength(KEY_CFG));
}

static void test_rtclock_sw_set_preserves_fallback_age_and_clear_bit_readback(void) {
    // 1. Software-only RTClock::set() while HW RTC is absent must preserve swFallbackMinutes()
    //    and the 24 h drift warning timer.
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.adjust(DateTime(2026, 6, 15, 10, 0, 0));
    TEST_ASSERT_TRUE(rtclock.begin());
    mockRtc.mockI2cReadFail = true;
    mockRtc.mockPresent = false;
    advanceMockMillis(30000UL); rtclock.update();
    advanceMockMillis(5000UL);  rtclock.update();
    advanceMockMillis(5000UL);  rtclock.update(); // 3 errors -> _found = false
    TEST_ASSERT_FALSE(rtclock.isPresent());

    advanceMockMillis(120000UL); // 2 min in SW fallback
    TEST_ASSERT_EQUAL_UINT32(2UL, rtclock.swFallbackMinutes());
    TEST_ASSERT_FALSE(rtclock.set(2026, 6, 15, 11, 0, 0)); // RAM fallback only
    TEST_ASSERT_EQUAL_UINT32(2UL, rtclock.swFallbackMinutes());

    // Advance remaining 23 h 58 m -> 24 h warning fires right on schedule
    Serial.reset();
    advanceMockMillis((24UL * 60UL - 2UL) * 60UL * 1000UL);
    rtclock.update();
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1440UL, rtclock.swFallbackMinutes());
#if LOG_LEVEL >= LVL_WARN
    {
        char warnNeedle[96];
        snprintf(warnNeedle, sizeof(warnNeedle), TXT_LOG_RTC_SW_FALLBACK_AGE, 24UL);
        TEST_ASSERT_TRUE(Serial.outputBuffer.find(warnNeedle) != std::string::npos);
    }
#endif

    // 2. _clearDs3231Bit() readback failure: stuck /EOSC bit 7 on 0x0E rejects hardware set()
    StuckEoscMock::reset();
    Wire.setSlaveHandlers(0x68, &StuckEoscMock::tx, &StuckEoscMock::rx);

    rtclock = RTClock();
    TEST_ASSERT_FALSE(rtclock.set(2026, 6, 16, 12, 0, 0, false));
    TEST_ASSERT_EQUAL_UINT32(1UL, StuckEoscMock::ctrlWriteCount);

    // Restore standard mockRtc Wire handler
    RTC_DS3231::reregisterActive();
    mockRtc.resetMock();
    mockRtc.adjust(DateTime(2026, 6, 16, 12, 0, 0));
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 16, 12, 0, 0, false));
}

struct StuckEoscMock {
    static inline uint8_t regPtr = 0;
    static inline uint8_t ctrlReg = 0x9C; // bit 7 (/EOSC) stuck at 1
    static inline uint32_t ctrlWriteCount = 0;
    static inline uint8_t timeRegs[7] = {};
    static void reset() {
        regPtr = 0;
        ctrlReg = 0x9C;
        ctrlWriteCount = 0;
        memset(timeRegs, 0, sizeof(timeRegs));
    }
    static uint8_t tx(uint8_t /*addr*/, const uint8_t* txBuf, size_t txLen) {
        if (txLen == 0) return 0;
        regPtr = txBuf[0];
        if (txBuf[0] == 0x00 && txLen == 8) {
            memcpy(timeRegs, txBuf + 1, 7);
        } else if (txBuf[0] == 0x0E && txLen == 2) {
            ctrlWriteCount++;
            ctrlReg = (uint8_t)(txBuf[1] | 0x80U); // simulate /EOSC failing to clear
        }
        return 0;
    }
    static size_t rx(uint8_t /*addr*/, uint8_t* rxBuf, size_t qty) {
        if (regPtr == 0x0E && qty == 1) { rxBuf[0] = ctrlReg; return 1; }
        if (regPtr == 0x0F && qty == 1) { rxBuf[0] = 0x00; return 1; }
        if (regPtr == 0x00 && qty == 7) { memcpy(rxBuf, timeRegs, 7); return 7; }
        return 0;
    }
};

static void test_rtclock_set_recovers_transient_bus_fault_and_skips_when_never_present(void) {
    static int recCalls = 0;
    recCalls = 0;

    // 1. Hardware RTC present on boot, then bus goes transiently down before RTClock::set():
    //    set() must invoke _errorCb once and succeed on hardware without falling back to SW clock.
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(rtclock.isPresent());
    mockRtc.mockPresent = false;
    rtclock.setErrorCallback([]() {
        recCalls++;
        mockRtc.mockPresent = true;
    });
    TEST_ASSERT_TRUE(rtclock.set(2026, 7, 1, 14, 30, 0, false));
    TEST_ASSERT_EQUAL_INT(1, recCalls);
    TEST_ASSERT_TRUE(rtclock.isPresent());
    TEST_ASSERT_EQUAL_UINT16(2026, gState.now.year);
    TEST_ASSERT_EQUAL_UINT8(7, gState.now.month);
    TEST_ASSERT_EQUAL_UINT8(1, gState.now.day);

    // 2. Hardware RTC never present on a healthy I2C bus: set() must NOT trigger spurious bus recovery.
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = false;
    setI2cBusReady(true);
    recCalls = 0;
    rtclock.setErrorCallback([]() { recCalls++; });
    TEST_ASSERT_FALSE(rtclock.begin());
    TEST_ASSERT_FALSE(rtclock.set(2026, 7, 2, 10, 0, 0, true));
    TEST_ASSERT_EQUAL_INT(0, recCalls);
    rtclock.setErrorCallback(nullptr);
}

static void test_rtclock_minute_emi_flip_rejected_utc_to_local_clamp_and_unready_bus_hotplug(void) {
    // 1. Single-read +60 s (1-minute BCD bit-flip EMI) is rejected by the ±10 s confirmation window
    DateTime realUtc(2026, 6, 15, 7, 59, 0);
    mockRtc.adjust(realUtc);
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(gState.rtc_valid);

    advanceMockMillis(30000UL);
    mockRtc.advanceHardwareClock(DateTime(2026, 6, 15, 7, 59, 30));
    mockRtc.mockRawStatus = 0x00;
    mockRtc.mockRawTime[0] = 0x30; // 30 s
    mockRtc.mockRawTime[1] = 0x00; // 00 m (+1 min -> 08:00:30!)
    mockRtc.mockRawTime[2] = 0x08; // 08 h
    mockRtc.mockRawTime[3] = 0x01; // dow
    mockRtc.mockRawTime[4] = 0x15; // 15
    mockRtc.mockRawTime[5] = 0x06; // 06
    mockRtc.mockRawTime[6] = 0x26; // 2026
    mockRtc.mockRawOverride = true;
    mockRtc.mockRawOverrideOnce = true;

    rtclock.update();
    // Must reject the unconfirmed +60 s jump (stay at 07:59:30 UTC, not 08:00:30 UTC)
    TEST_ASSERT_EQUAL_UINT32(DateTime(2026, 6, 15, 7, 59, 30).unixtime(), gState.now.unix);
    TEST_ASSERT_EQUAL_UINT8(1, rtclock._consecErrors);

    // 2. utcToLocal() clamps lower bound to SECONDS_FROM_1970_TO_2000 (no unsigned underflow)
    DateTime clampedLoc = RTClock::utcToLocal(DateTime(0UL));
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32((uint32_t)SECONDS_FROM_1970_TO_2000, clampedLoc.unixtime());
    TEST_ASSERT_EQUAL_UINT16(2000, clampedLoc.year());

    // 3. Hotplug recovery invokes _errorCb when !isI2cBusReady() even if _hadHardwareRtc == false
    static int sUnreadyRec = 0;
    sUnreadyRec = 0;
    rtclock = RTClock();
    mockRtc.resetMock();
    setI2cBusReady(false);
    rtclock.setErrorCallback([]() {
        sUnreadyRec++;
        setI2cBusReady(true);
    });
    TEST_ASSERT_FALSE(rtclock.begin());
    TEST_ASSERT_FALSE(rtclock._hadHardwareRtc);
    for (int i = 0; i < 10; i++) {
        advanceMockMillis(30000UL);
        rtclock.update();
    }
    TEST_ASSERT_EQUAL_INT(1, sUnreadyRec);
    TEST_ASSERT_TRUE(isI2cBusReady());
    rtclock.setErrorCallback(nullptr);
}

};

int main(void) {
    UNITY_BEGIN();
    RUN_UT(test_eu_dst_winter_and_summer_months);
    RUN_UT(test_eu_dst_march_transition_boundary);
    RUN_UT(test_eu_dst_october_transition_boundary);
    RUN_UT(test_utc_to_local_conversion);
    RUN_UT(test_rtclock_leap_year_dst_calculation);
    RUN_UT(test_rtclock_year_end_rollover);
    RUN_UT(test_rtclock_throttle_after_internal_set);
    RUN_UT(test_rtclock_local_to_utc_roundtrip_and_ambiguous_hour);
    RUN_UT(test_rtclock_midrun_begin_preserves_ram_and_restores_lost_power);
    RUN_UT(test_rtclock_refresh_local_time_on_dst_toggle);
    RUN_UT(test_rtclock_initial_lost_power_preserves_osf_and_rejects_invalid_set);
    RUN_UT(test_rtclock_hotplug_validates_reading_and_tracks_revision);
    RUN_UT(test_rtclock_battery_warning_dedup_export_deferral_and_hotplug_logs);
    RUN_UT(test_rtclock_i2c_read_fail_blocks_spurious_adjust_and_hotplug_corrupt_guard);
    RUN_UT(test_rtclock_battery_low_latch_periodic_recheck_and_clear);
    RUN_UT(test_rtclock_manual_revision_only_tracks_valid_sets);
    RUN_UT(test_rtclock_adjust_verify_bcd_12h_0xff_and_no_sw_fallback);
    RUN_UT(test_rtclock_osf_recovery_advances_sw_clock_before_restore);
    RUN_UT(test_rtclock_failed_set_aligns_hotplug_retry_interval);
    RUN_UT(test_rtclock_hotplug_osf_restore_reanchors_sw_clock);
    RUN_UT(test_rtclock_begin_osf_restore_accepts_valid_utc_across_year_2100_local);
    RUN_UT(test_rtclock_set_clears_consec_errors_and_update_osf_bounds);
    RUN_UT(test_rtclock_software_clock_clamps_at_2099_max_valid);
    RUN_UT(test_rtclock_fallback_placeholder_respects_timezone_offset);
    RUN_UT(test_rtclock_osf_out_of_range_bcd_begin_fallthrough_and_local_to_utc_clamp);
    RUN_UT(test_rtclock_p2_recovery_throttle_eosc_clear_and_dst_pass2_disambiguation);
    RUN_UT(test_rtclock_hotplug_throttled_recovery_retries_on_next_poll);
    RUN_UT(test_rtclock_single_read_emi_jump_rejected_and_confirmed_jump_accepted);
    RUN_UT(test_rtclock_h4_m5_l4_strict_bcd_bits_sw_fallback_age_and_setup_set_guard);
    RUN_UT(test_rtclock_sw_set_preserves_fallback_age_and_clear_bit_readback);
    RUN_UT(test_rtclock_set_recovers_transient_bus_fault_and_skips_when_never_present);
    RUN_UT(test_rtclock_minute_emi_flip_rejected_utc_to_local_clamp_and_unready_bus_hotplug);
    return UNITY_END();
}
