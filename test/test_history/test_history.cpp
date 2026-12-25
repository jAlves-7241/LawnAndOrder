#include <unity.h>
#include "TestCommon.h"
#include "../../test/mocks/TestCommon.cpp"
#include "../../src/AppState.cpp"
#include "../../src/Storage.cpp"

#include "History.h"

#include "../../src/History.cpp"

void setUp(void) {
    resetAllTestMocks();
    gState.rtc_valid = true;
    storage = Storage();
    storage.begin();
    history = History();
    history.begin();
}

void tearDown(void) {
    TEST_ASSERT_EQUAL_UINT32(0, _mock_wdt_reset_while_paused);
    TEST_ASSERT_FALSE(_mock_wdt_paused);
    if (!history.isExporting() && !history.isRotating()) {
        TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)LittleFS.openFileCount);
    }
}

struct UnitTestAccess {
static void test_history_entry_to_line_format(void) {
    HistoryEntry e = {};
    e.year = 2026;
    e.month = 4;
    e.day = 26;
    e.hour = 18;
    e.min = 2;
    e.trigger = WaterTrigger::MANUAL;
    e.zone_dur[0] = 15;
    e.zone_dur[1] = 15;
    e.zone_dur[2] = 10;
    e.zone_dur[3] = 0;

    char line[128] = {};
    History::_entryToLine(e, line, sizeof(line));

    TEST_ASSERT_EQUAL_STRING("2026-04-26T18:02,M,15,15,10,0", line);

    // Test with AUTO trigger
    e.trigger = WaterTrigger::AUTO;
    History::_entryToLine(e, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("2026-04-26T18:02,A,15,15,10,0", line);

    // Test with CUSTOM trigger
    e.trigger = WaterTrigger::CUSTOM;
    History::_entryToLine(e, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("2026-04-26T18:02,C,15,15,10,0", line);
}

static void test_history_line_to_entry_valid(void) {
    const char* csv = "2026-07-14T06:30,A,10,12,8,0";
    HistoryEntry e = {};

    bool ok = History::_lineToEntry(csv, e);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT16(2026, e.year);
    TEST_ASSERT_EQUAL_UINT8(7, e.month);
    TEST_ASSERT_EQUAL_UINT8(14, e.day);
    TEST_ASSERT_EQUAL_UINT8(6, e.hour);
    TEST_ASSERT_EQUAL_UINT8(30, e.min);
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, e.trigger);
    TEST_ASSERT_EQUAL_UINT8(10, e.zone_dur[0]);
    TEST_ASSERT_EQUAL_UINT8(12, e.zone_dur[1]);
    TEST_ASSERT_EQUAL_UINT8(8, e.zone_dur[2]);
    TEST_ASSERT_EQUAL_UINT8(0, e.zone_dur[3]);
}

static void test_history_line_to_entry_rejects_corrupted(void) {
    HistoryEntry e = {};

    // 1. Invalid date separators
    TEST_ASSERT_FALSE(History::_lineToEntry("2026/07/14 06:30,A,10,10,10,10", e));

    // 2. Year before 2020
    TEST_ASSERT_FALSE(History::_lineToEntry("2015-05-10T10:00,A,10,10,10,10", e));

    // 3. Year after 2099
    TEST_ASSERT_FALSE(History::_lineToEntry("2105-05-10T10:00,A,10,10,10,10", e));

    // 4. Invalid month (> 12)
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-13-10T10:00,A,10,10,10,10", e));

    // 5. Invalid day (> 31)
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-05-32T10:00,A,10,10,10,10", e));

    // 6. Invalid hour (> 23)
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-05-10T25:00,A,10,10,10,10", e));

    // 7. Invalid minute (> 59)
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-05-10T10:60,A,10,10,10,10", e));
}

static void test_history_record_and_read_last(void) {
    history.clear();
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());

    HistoryEntry e1 = { 2026, 5, 1, 7, 0, { 10, 10, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e1);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    HistoryEntry e2 = { 2026, 5, 2, 7, 0, { 12, 12, 5, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e2);
    TEST_ASSERT_EQUAL_UINT16(2, history.entryCount());

    // TEST trigger must be ignored
    HistoryEntry eTest = { 2026, 5, 3, 7, 0, { 1, 0, 0, 0 }, WaterTrigger::TEST, 0 };
    history.record(eTest);
    TEST_ASSERT_EQUAL_UINT16(2, history.entryCount());

    // Read back last entries
    HistoryEntry out[4] = {};
    uint8_t count = history.readLast(4, out);
    TEST_ASSERT_EQUAL_UINT8(2, count);
    TEST_ASSERT_EQUAL_UINT8(1, out[0].day);
    TEST_ASSERT_EQUAL_UINT8(2, out[1].day);

    // Clear
    history.clear();
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_EQUAL_UINT8(0, history.readLast(4, out));
}

static void test_history_rotation_triggered_at_capacity(void) {
    history.clear();

    // Populate file with lines directly using bulk pre-allocation for speed
    std::string fullFile;
    fullFile.reserve(HISTORY_MAX_ENTRIES * 32);
    for (int i = 0; i < HISTORY_MAX_ENTRIES; i++) {
        fullFile.append("2026-06-01T08:00,A,10,10,0,0\r\n");
    }
    LittleFS.files[HISTORY_FILE] = std::move(fullFile);
    history._lineCount = HISTORY_MAX_ENTRIES;

    // Recording entry at capacity triggers async rotation
    HistoryEntry e = { 2026, 6, 2, 8, 0, { 15, 15, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e);

    // Rotation state machine should be active
    TEST_ASSERT_TRUE(history.isRotating());
    TEST_ASSERT_TRUE(history._rotState != History::RotState::IDLE);

    // Run update iterations until rotation completes
    int safetyLimit = 500;
    while (history.isRotating() && safetyLimit-- > 0) {
        history.update();
    }

    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_EQUAL(History::RotState::IDLE, history._rotState);
    uint16_t expectedRemaining = HISTORY_MAX_ENTRIES - (HISTORY_MAX_ENTRIES / 10) + 1;
    TEST_ASSERT_EQUAL_UINT16(expectedRemaining, history.entryCount());
}

static void test_history_rejects_missing_columns(void) {
    HistoryEntry e = {};
    // 1. Torn / truncated lines with fewer than NUM_ZONES columns must be rejected
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-06-01T08:00,A,10", e));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-06-01T08:00,A,10,5", e));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-06-01T08:00,A,10,5,3", e));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-04-26T18:02,M,1", e));

    // Complete 4-zone CSV line parses cleanly
    TEST_ASSERT_TRUE(History::_lineToEntry("2026-06-01T08:00,A,10,0,0,0", e));
    TEST_ASSERT_EQUAL_UINT8(10, e.zone_dur[0]);
    TEST_ASSERT_EQUAL_UINT8(0, e.zone_dur[1]);
    TEST_ASSERT_EQUAL_UINT8(0, e.zone_dur[2]);
    TEST_ASSERT_EQUAL_UINT8(0, e.zone_dur[3]);

    // 2. Truncated line without trigger: must be rejected
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-06-01T08:00", e));

    // 3. Truncated date: must be rejected
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-06", e));
}

static void test_history_cache_fifo_eviction(void) {
    history.clear();
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());

    // Record 7 entries (HISTORY_DISPLAY is 3)
    for (uint8_t day = 1; day <= 7; day++) {
        HistoryEntry e = { 2026, 7, day, 8, 0, { day, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
        history.record(e);
    }

    TEST_ASSERT_EQUAL_UINT16(7, history.entryCount());

    // Cache should hold the latest HISTORY_DISPLAY (3) entries: days 5, 6, 7
    HistoryEntry out[5] = {};
    uint8_t count = history.readLast(5, out);
    TEST_ASSERT_EQUAL_UINT8(HISTORY_DISPLAY, count);
    TEST_ASSERT_EQUAL_UINT8(5, out[0].day);
    TEST_ASSERT_EQUAL_UINT8(6, out[1].day);
    TEST_ASSERT_EQUAL_UINT8(7, out[2].day);
}

static void test_history_deferred_queue_when_busy(void) {
    history.clear();

    // Seed 1 record so export can run
    HistoryEntry base = { 2026, 8, 1, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(base);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    // Start async export so disk is busy, then queue 3 deferred entries (full 3-slot ring)
    TEST_ASSERT_TRUE(history.startExport());
    TEST_ASSERT_TRUE(history.isExporting());

    HistoryEntry d1 = { 2026, 8, 10, 8, 0, { 11, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    HistoryEntry d2 = { 2026, 8, 11, 8, 0, { 12, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    HistoryEntry d3 = { 2026, 8, 12, 8, 0, { 13, 0, 0, 0 }, WaterTrigger::CUSTOM, 0 };
    history.record(d1);
    history.record(d2);
    history.record(d3);

    // None written yet while exporting
    TEST_ASSERT_NOT_EQUAL(history._defHead, history._defTail);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    // Finish export -> FOOTER drains d1 immediately; d2 and d3 stay queued
    int safety = 100;
    while (history.isExporting() && safety-- > 0) {
        history.update();
    }
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_EQUAL_UINT16(2, history.entryCount());
    TEST_ASSERT_NOT_EQUAL(history._defHead, history._defTail);

    // Enqueue d4 while d2/d3 are still waiting -> must stay strictly behind d3 (no reordering)
    HistoryEntry d4 = { 2026, 8, 13, 8, 0, { 14, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(d4);

    // Subsequent IDLE update() ticks drain d2, d3, d4 one per tick without stranding
    history.update();
    TEST_ASSERT_EQUAL_UINT16(3, history.entryCount());
    history.update();
    TEST_ASSERT_EQUAL_UINT16(4, history.entryCount());
    history.update();
    TEST_ASSERT_EQUAL_UINT16(5, history.entryCount());
    TEST_ASSERT_EQUAL_UINT8(history._defHead, history._defTail);

    // Cache holds the latest 3 entries in exact chronological order: days 11, 12, 13
    HistoryEntry out[3] = {};
    TEST_ASSERT_EQUAL_UINT8(3, history.readLast(3, out));
    TEST_ASSERT_EQUAL_UINT8(11, out[0].day);
    TEST_ASSERT_EQUAL_UINT8(12, out[1].day);
    TEST_ASSERT_EQUAL_UINT8(13, out[2].day);
}

static void test_history_export_stream(void) {
    history.clear();
    Serial.reset();

    HistoryEntry e1 = { 2026, 6, 1, 8, 0, { 10, 10, 0, 0 }, WaterTrigger::AUTO, 0 };
    HistoryEntry e2 = { 2026, 6, 2, 8, 0, { 12, 12, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e1);
    history.record(e2);

    history.startExport();
    TEST_ASSERT_TRUE(history._exportState != History::ExportState::IDLE);

    int safety = 100;
    while (history._exportState != History::ExportState::IDLE && safety-- > 0) {
        history.update();
    }

    TEST_ASSERT_EQUAL(History::ExportState::IDLE, history._exportState);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-06-01T08:00,A,10,10,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-06-02T08:00,M,12,12,0,0") != std::string::npos);
}

static void test_history_guarded_format_on_mount_failure(void) {
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    LittleFS.mountFail = true;

    bool ok = history.begin(true);
    TEST_ASSERT_TRUE(ok);

    HistoryEntry sample[HISTORY_DISPLAY] = {};
    sample[0].year = 2026;
    sample[0].month = 5;
    sample[0].day = 10;
    storage.saveHistoryCache(sample, sizeof(sample), 5);

    LittleFS.mountFail = true;
    bool guarded = history.begin(true);
    TEST_ASSERT_FALSE(guarded);
}

static void test_history_line_to_entry_negative_and_overflow_bounds(void) {
    HistoryEntry e = {};

    // Negative hour or minute must be rejected
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-05-10T-1:00,A,10,10,10,10", e));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-05-10T10:-5,A,10,10,10,10", e));

    // Negative and >255 zone durations must be strictly rejected
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-05-10T10:30,M,-5,10,20,0", e));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-05-10T10:30,M,5,256,20,0", e));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-05-10T10:30,M,5,999,20,0", e));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-05-10T10:30,M,5,999999999999,20,0", e));

    // Exact [0, 255] boundaries parse cleanly
    TEST_ASSERT_TRUE(History::_lineToEntry("2026-05-10T10:30,M,0,255,20,0", e));
    TEST_ASSERT_EQUAL_UINT8(0, e.zone_dur[0]);
    TEST_ASSERT_EQUAL_UINT8(255, e.zone_dur[1]);
    TEST_ASSERT_EQUAL_UINT8(20, e.zone_dur[2]);
    TEST_ASSERT_EQUAL_UINT8(0, e.zone_dur[3]);

    // Null output buffer guard
    TEST_ASSERT_EQUAL_UINT8(0, history.readLast(3, nullptr));
}

static void test_history_rotation_write_failure_preserves_original_file(void) {
    history.clear();

    std::string fullFile;
    fullFile.reserve(HISTORY_MAX_ENTRIES * 32);
    for (int i = 0; i < HISTORY_MAX_ENTRIES; i++) {
        fullFile.append("2026-06-01T08:00,A,10,10,0,0\r\n");
    }
    const size_t origSize = fullFile.size();
    LittleFS.files[HISTORY_FILE] = std::move(fullFile);
    history._lineCount = HISTORY_MAX_ENTRIES;

    HistoryEntry e = { 2026, 6, 2, 8, 0, { 15, 15, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e);
    TEST_ASSERT_TRUE(history._rotState != History::RotState::IDLE);

    // Simulate flash write failure mid-rotation
    LittleFS.writeFail = true;
    int safetyLimit = 500;
    while (history._rotState != History::RotState::IDLE && safetyLimit-- > 0) {
        history.update();
    }
    LittleFS.writeFail = false;

    TEST_ASSERT_EQUAL(History::RotState::IDLE, history._rotState);
    // Original file must still exist intact; temp file must be cleaned up
    TEST_ASSERT_TRUE(LittleFS.exists(HISTORY_FILE));
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_tmp.csv"));
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(origSize, LittleFS.files[HISTORY_FILE].size());
}

static void test_history_corrupted_nvs_cache_rebuilds_from_fs(void) {
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();

    LittleFS.files[HISTORY_FILE] =
        "2026-07-01T07:00,A,10,0,0,0\r\n"
        "2026-07-02T07:00,M,12,5,0,0\r\n";

    // Corrupt NVS cache entry (year = 9999)
    HistoryEntry badCache[HISTORY_DISPLAY] = {};
    badCache[0] = { 9999, 99, 99, 99, 99, { 1, 1, 1, 1 }, WaterTrigger::AUTO, 0 };
    storage.saveHistoryCache(badCache, sizeof(badCache), 50);

    TEST_ASSERT_TRUE(history.begin(false));
    TEST_ASSERT_EQUAL_UINT16(2, history.entryCount());

    HistoryEntry out[3] = {};
    uint8_t n = history.readLast(3, out);
    TEST_ASSERT_EQUAL_UINT8(2, n);
    TEST_ASSERT_EQUAL_UINT16(2026, out[0].year);
    TEST_ASSERT_EQUAL_UINT8(1, out[0].day);
    TEST_ASSERT_EQUAL_UINT8(2, out[1].day);
}

static void test_history_begin_detects_truncated_file_via_filesize(void) {
    HistoryEntry e1 = { 2026, 7, 1, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    HistoryEntry e2 = { 2026, 7, 2, 8, 0, { 12, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e1);
    history.record(e2);
    TEST_ASSERT_EQUAL_UINT16(2, history.entryCount());

    // Mutate file in LittleFS (truncate to first line) leaving stale NVS cache
    LittleFS.files[HISTORY_FILE] = "2026-07-01T08:00,A,10,0,0,0\r\n";

    History fresh;
    TEST_ASSERT_TRUE(fresh.begin(false));
    TEST_ASSERT_EQUAL_UINT16(1, fresh.entryCount());

    HistoryEntry out[3] = {};
    TEST_ASSERT_EQUAL_UINT8(1, fresh.readLast(3, out));
    TEST_ASSERT_EQUAL_UINT8(1, out[0].day);
}

static void test_history_pending_record_persisted_and_replayed_across_rotation(void) {
    history.clear();

    // Over-capacity file (HISTORY_MAX_ENTRIES + 5 lines) -> dynamic _rotDiscard trims to ~90%
    std::string bigFile;
    bigFile.reserve((HISTORY_MAX_ENTRIES + 5) * 32);
    for (int i = 0; i < HISTORY_MAX_ENTRIES + 5; i++) {
        bigFile.append("2026-06-01T08:00,A,10,0,0,0\r\n");
    }
    LittleFS.files[HISTORY_FILE] = std::move(bigFile);
    history._lineCount = HISTORY_MAX_ENTRIES + 5;

    HistoryEntry triggerRot = { 2026, 6, 2, 8, 0, { 11, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(triggerRot);
    TEST_ASSERT_TRUE(history._rotState != History::RotState::IDLE);

    // Record another entry while rotation is active -> persisted in /hist_pend.txt
    HistoryEntry deferred = { 2026, 6, 3, 9, 30, { 14, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(deferred);
    TEST_ASSERT_TRUE(LittleFS.exists("/hist_pend.txt"));

    int safety = 1000;
    while (history._rotState != History::RotState::IDLE && safety-- > 0) {
        history.update();
    }
    TEST_ASSERT_EQUAL(History::RotState::IDLE, history._rotState);

    // Simulate power loss after pending file write by re-creating /hist_pend.txt and restarting
    LittleFS.files["/hist_pend.txt"] = "2026-06-04T07:45,C,6,0,0,0\r\n";
    History recovered;
    TEST_ASSERT_TRUE(recovered.begin(false));
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));

    HistoryEntry latest[1] = {};
    TEST_ASSERT_EQUAL_UINT8(1, recovered.readLast(1, latest));
    TEST_ASSERT_EQUAL_UINT8(4, latest[0].day);
    TEST_ASSERT_EQUAL(WaterTrigger::CUSTOM, latest[0].trigger);
}

static void test_history_rejects_test_trigger_and_long_corrupt_line(void) {
    HistoryEntry e = {};
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-06-01T08:00,T,5,0,0,0", e));

    // Overlong line (>= LINE_BUF) must not splice trailing bytes into a phantom entry
    std::string corrupt(127, 'X');
    corrupt += "2026-06-01T08:00,M,5,0,0,0\r\n";
    corrupt += "2026-06-05T10:00,A,8,0,0,0\r\n";
    LittleFS.files[HISTORY_FILE] = corrupt;

    History fresh;
    TEST_ASSERT_TRUE(fresh.begin(false));
    HistoryEntry out[2] = {};
    TEST_ASSERT_EQUAL_UINT8(1, fresh.readLast(2, out));
    TEST_ASSERT_EQUAL_UINT8(5, out[0].day);
}

static void test_history_rotation_double_fail_export_suppression_and_guards(void) {
    // 1. record() without valid RTC logs TXT_LOG_HIST_SKIP_NO_RTC and drops entry
    history.clear();
    gState.rtc_valid = false;
    Serial.reset();
    HistoryEntry e1 = { 2026, 6, 1, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e1);
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_SKIP_NO_RTC) != std::string::npos);
#endif
    gState.rtc_valid = true;

    // 2. clear() and startExport() when !_ready return false and log TXT_LOG_HIST_NOT_READY
    history._ready = false;
    Serial.reset();
    TEST_ASSERT_FALSE(history.clear());
    TEST_ASSERT_FALSE(history.startExport(true));
#if LOG_LEVEL >= LVL_ERROR
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_NOT_READY) != std::string::npos);
#endif
    history._ready = true;

    // 3. Rotation fallback double-failure (_rotSrc missing + writeFail = true) logs FILE_ERR without false ROT_OPEN_FAIL
    history._lineCount = HISTORY_MAX_ENTRIES;
    LittleFS.remove(HISTORY_FILE);
    LittleFS.writeFail = true;
    Serial.reset();
    history.record(e1);
    TEST_ASSERT_EQUAL_UINT16(HISTORY_MAX_ENTRIES, history.entryCount());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_ROT_OPEN_FAIL) == std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_LOGGED) == std::string::npos);
#if LOG_LEVEL >= LVL_ERROR
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_FILE_ERR) != std::string::npos);
#endif
    LittleFS.writeFail = false;

    // When fallback append succeeds (_rotSrc missing, writeFail = false), ROT_OPEN_FAIL is logged
    LittleFS.remove(HISTORY_FILE);
    Serial.reset();
    history.record(e1);
    TEST_ASSERT_EQUAL_UINT16(HISTORY_MAX_ENTRIES + 1, history.entryCount());
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_ROT_OPEN_FAIL) != std::string::npos);
#endif

    // 4. record() during CSV export defers cleanly without triggering warn/err suppression alert
    history.clear();
    history.record(e1);
    Serial.reset();
    TEST_ASSERT_TRUE(history.startExport(true));
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_START_EXPORT) != std::string::npos);

    HistoryEntry e2 = { 2026, 6, 2, 8, 0, { 12, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e2);
    TEST_ASSERT_EQUAL_UINT16(0, _log_suppressed_warn_err);

    // Emit an info-only log during export -> footer logs TXT_LOG_EXPORT_SUPPRESSED_INFO, not warning
    _logWrite(false, TXT_LOG_LVL_INFO, TXT_LOG_TAG_SYS, "%s", TXT_LOG_SYS_READY);
    int safety = 100;
    while (history.isExporting() && safety-- > 0) {
        history.update();
    }
    TEST_ASSERT_EQUAL_UINT16(2, history.entryCount());
#if LOG_LEVEL >= LVL_INFO
    char expectedInfoSup[128];
    snprintf(expectedInfoSup, sizeof(expectedInfoSup), TXT_LOG_EXPORT_SUPPRESSED_INFO, 1U);
    // Note: if LOG_LEVEL == LVL_DEBUG, record() also emitted 1 debug log -> count is 2
#if LOG_LEVEL >= LVL_DEBUG
    snprintf(expectedInfoSup, sizeof(expectedInfoSup), TXT_LOG_EXPORT_SUPPRESSED_INFO, 2U);
#endif
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedInfoSup) != std::string::npos);
#endif
}

static void test_history_rotation_read_failure_preserves_original_file(void) {
    history.clear();

    std::string fullFile;
    fullFile.reserve(HISTORY_MAX_ENTRIES * 32);
    for (int i = 0; i < HISTORY_MAX_ENTRIES; i++) {
        fullFile.append("2026-06-01T08:00,A,10,10,0,0\r\n");
    }
    const size_t origSize = fullFile.size();
    LittleFS.files[HISTORY_FILE] = std::move(fullFile);
    history._lineCount = HISTORY_MAX_ENTRIES;

    HistoryEntry e = { 2026, 6, 2, 8, 0, { 15, 15, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e);
    TEST_ASSERT_EQUAL(History::RotState::SCANNING, history._rotState);

    // Advance through SCANNING into COPYING, read a chunk, then trigger mid-file LittleFS read error
    int scanGuard = 50;
    while (history._rotState == History::RotState::SCANNING && scanGuard-- > 0) {
        history.update();
    }
    TEST_ASSERT_EQUAL(History::RotState::COPYING, history._rotState);
    history.update();
    LittleFS.readFail = true;
    int safetyLimit = 500;
    while (history._rotState != History::RotState::IDLE && safetyLimit-- > 0) {
        history.update();
        LittleFS.readFail = false;
    }

    TEST_ASSERT_EQUAL(History::RotState::IDLE, history._rotState);
    TEST_ASSERT_TRUE(LittleFS.exists(HISTORY_FILE));
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_tmp.csv"));
    TEST_ASSERT_EQUAL_UINT16(HISTORY_MAX_ENTRIES + 1, history.entryCount());
    TEST_ASSERT_GREATER_THAN_UINT32(origSize, LittleFS.files[HISTORY_FILE].size());

    HistoryEntry latest[1] = {};
    TEST_ASSERT_EQUAL_UINT8(1, history.readLast(1, latest));
    TEST_ASSERT_EQUAL_UINT8(2, latest[0].day);
    TEST_ASSERT_EQUAL(WaterTrigger::MANUAL, latest[0].trigger);
}

static void test_history_periodic_remount_and_force_repair(void) {
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();

    // Seed NVS history cache so guarded begin() refuses auto-format
    HistoryEntry sample[HISTORY_DISPLAY] = {};
    sample[0] = { 2026, 5, 10, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    storage.saveHistoryCache(sample, sizeof(sample), 1, 28);

    LittleFS.mountFail = true;
    TEST_ASSERT_FALSE(history.begin(true));
    TEST_ASSERT_FALSE(history.isReady());

    // Plain clear() remains blocked while unmounted
    TEST_ASSERT_FALSE(history.clear(false));
    TEST_ASSERT_FALSE(history.isReady());

    // Clear transient mount error -> progressive backoff starts at 60 s, then 5 min, 30 min, 24 h
    LittleFS.files[HISTORY_FILE] = "2026-05-10T08:00,A,10,0,0,0\r\n";
    advanceMockMillis(60000UL - 1000UL);
    history.update();
    TEST_ASSERT_FALSE(history.isReady());

    // First retry fails -> escalates backoff to 300 s (5 min)
    advanceMockMillis(1000UL);
    history.update();
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_EQUAL_UINT8(1, history._mountRetryAttempts);

    // Clear mount error: must wait full 300 s before second retry
    LittleFS.mountFail = false;
    advanceMockMillis(300000UL - 1000UL);
    history.update();
    TEST_ASSERT_FALSE(history.isReady());

    advanceMockMillis(1000UL);
    history.update();
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT8(0, history._mountRetryAttempts);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    // Persistent mount failure can be explicitly repaired via clear(true) with TWDT extended/restored
    LittleFS.mountFail = true;
    TEST_ASSERT_FALSE(history.begin(true));
    TEST_ASSERT_FALSE(history.isReady());
    const uint32_t wdtReconfBefore = _mock_wdt_reconfigure_calls;
    _mock_wdt_max_timeout_ms = (uint32_t)WDT_TIMEOUT_S * 1000UL;
    TEST_ASSERT_TRUE(history.clear(true));
    TEST_ASSERT_EQUAL_UINT32(0, _mock_wdt_delete_calls);
    TEST_ASSERT_EQUAL_UINT32(wdtReconfBefore + 2, _mock_wdt_reconfigure_calls);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)WDT_FORMAT_TIMEOUT_S * 1000UL, _mock_wdt_max_timeout_ms);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)WDT_TIMEOUT_S * 1000UL, _mock_wdt_timeout_ms);
    TEST_ASSERT_FALSE(_mock_wdt_paused);
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_FALSE(storage.hasHistoryData());
}

static void test_history_remount_watering_guard_and_clear_edge_cases(void) {
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();

    // 1. Seed NVS history cache and fail initial mount -> 24h remount waits while watering is active
    HistoryEntry sample[HISTORY_DISPLAY] = {};
    sample[0] = { 2026, 5, 10, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    storage.saveHistoryCache(sample, sizeof(sample), 1, 28);
    LittleFS.mountFail = true;
    TEST_ASSERT_FALSE(history.begin(true));

    LittleFS.mountFail = false;
    LittleFS.files[HISTORY_FILE] = "2026-05-10T08:00,A,10,0,0,0\r\n";
    gState.watering.active = true;
    advanceMockMillis(86400000UL);
    history.update();
    TEST_ASSERT_FALSE(history.isReady());

    // Once watering stops, overdue 24h remount executes non-destructively
    gState.watering.active = false;
    history.update();
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    // 2. Orphaned /hist_tmp.csv is cleaned by clear(false) even when rotation is IDLE
    LittleFS.files["/hist_tmp.csv"] = "stale temp line\r\n";
    TEST_ASSERT_TRUE(history.clear(false));
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_tmp.csv"));

    // 3. Mounted FS unlink failure blocks clear(false), while clear(true) falls back to format()
    gState.rtc_valid = true;
    HistoryEntry e = { 2026, 5, 11, 9, 0, { 5, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    LittleFS.removeFail = true;
    TEST_ASSERT_FALSE(history.clear(false));
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_TRUE(history.clear(true));
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_FALSE(LittleFS.exists(HISTORY_FILE));

    // 4. Permanent format failure makes clear(true) fail cleanly and log TXT_LOG_HIST_FORMAT_FAIL
    LittleFS.mountFail = true;
    LittleFS.formatFail = true;
    TEST_ASSERT_FALSE(history.begin(true));
    Serial.reset();
    TEST_ASSERT_FALSE(history.clear(true));
    TEST_ASSERT_FALSE(history.isReady());
#if LOG_LEVEL >= LVL_ERROR
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_FORMAT_FAIL) != std::string::npos);
#endif
}

static void test_history_buffered_filesize_partial_writes_rotation_tail_and_strict_csv(void) {
    // 1. Buffered VFSFileImpl::size() emulation: record() must flush/close before saving fsize to NVS
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    LittleFS.bufferedSize = true;
    gState.rtc_valid = true;
    TEST_ASSERT_TRUE(history.begin(true));

    HistoryEntry e1 = { 2026, 9, 1, 7, 30, { 8, 6, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e1);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    // Stored NVS fileSize must equal actual flushed file size (NOT 0!)
    HistoryEntry nvsCache[HISTORY_DISPLAY] = {};
    uint16_t nvsCount = 0;
    uint32_t nvsFsize = 0;
    TEST_ASSERT_TRUE(storage.loadHistoryCache(nvsCache, sizeof(nvsCache), nvsCount, &nvsFsize));
    TEST_ASSERT_EQUAL_UINT16(1, nvsCount);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)LittleFS.files[HISTORY_FILE].size(), nvsFsize);
    TEST_ASSERT_GREATER_THAN_UINT32(0, nvsFsize);

    // Fresh boot must load directly from NVS quick cache without FS rebuild
    Serial.reset();
    History fresh;
    TEST_ASSERT_TRUE(fresh.begin(false));
    TEST_ASSERT_EQUAL_UINT16(1, fresh.entryCount());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_FS_REASON_REBUILD) == std::string::npos);

    // 2. Partial write failure must be rejected cleanly in both sync record() and async rotation
    LittleFS.partialWriteFail = true;
    HistoryEntry ePartial = { 2026, 9, 2, 7, 30, { 10, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(ePartial);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount()); // NOT incremented on partial write
    LittleFS.partialWriteFail = false;

    // 3. Rotation when file has more valid lines than _lineCount preserves newest tail entries
    history.clear();
    std::string oversized;
    oversized.reserve((HISTORY_MAX_ENTRIES + 12) * 32);
    for (int i = 0; i < HISTORY_MAX_ENTRIES + 10; i++) {
        oversized.append("2026-06-01T08:00,A,10,0,0,0\r\n");
    }
    oversized.append("2026-06-29T09:15,M,7,0,0,0\r\n");
    oversized.append("2026-06-30T10:20,C,9,0,0,0\r\n");
    LittleFS.files[HISTORY_FILE] = std::move(oversized);
    history._lineCount = HISTORY_MAX_ENTRIES; // Deliberately underestimated by 12 lines

    HistoryEntry newest = { 2026, 7, 1, 11, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(newest);
    int safety = 1000;
    while (history._rotState != History::RotState::IDLE && safety-- > 0) {
        history.update();
    }
    TEST_ASSERT_EQUAL(History::RotState::IDLE, history._rotState);
    // Tail entries 2026-06-29 and 2026-06-30 must NOT have been cut off!
    TEST_ASSERT_TRUE(LittleFS.files[HISTORY_FILE].find("2026-06-29T09:15,M,7,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(LittleFS.files[HISTORY_FILE].find("2026-06-30T10:20,C,9,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(LittleFS.files[HISTORY_FILE].find("2026-07-01T11:00,A,5,0,0,0") != std::string::npos);

    // 4. Stricter _lineToEntry() checks: missing zone comma, trigger garbage, non-numeric dur, invalid calendar day,
    //    empty zone section, trailing garbage/extra columns, and signed/spaced prefix fields
    HistoryEntry parsed = {};
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-04-26T18:02,A", parsed));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-04-26T18:02,A,", parsed));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-04-26T18:02,A,10,", parsed));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-04-26T18:02,A,8,6,7,0,", parsed));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-04-26T18:02,A,8,6,7,0,GARBAGE", parsed));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-04-26T18:02,A,8,6,7,0,99", parsed));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-+5-10T10:00,A,5,0,0,0", parsed));
    TEST_ASSERT_FALSE(History::_lineToEntry(" 2026-05-10T10:00,A,5,0,0,0", parsed));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-05-10T10:00,A,+5,0,0,0", parsed));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-05-10T10:00,A, 5,0,0,0", parsed));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-04-26T18:02,Mabc,10,0,0,0", parsed));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-04-26T18:02,M,abc,0,0,0", parsed));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-04-26T18:02,M,10x,0,0,0", parsed));
    TEST_ASSERT_FALSE(History::_lineToEntry("2026-02-29T10:00,A,10,0,0,0", parsed)); // 2026 not leap
    TEST_ASSERT_TRUE(History::_lineToEntry("2028-02-29T10:00,A,10,0,0,0", parsed));  // 2028 leap
}

static void test_history_partial_write_isolation_pending_dedup_corrupt_settle_export_overflow_and_tail_fallback(void) {
    // 1. [M-5] Partial write without newline is isolated before next valid record()
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    gState.rtc_valid = true;
    TEST_ASSERT_TRUE(history.begin(true));

    HistoryEntry e1 = { 2026, 9, 1, 7, 30, { 8, 6, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e1);
    LittleFS.partialWriteFail = true;
    HistoryEntry eFail = { 2026, 9, 2, 7, 30, { 9, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(eFail); // leaves unterminated partial fragment in /history.csv
    LittleFS.partialWriteFail = false;

    HistoryEntry e2 = { 2026, 9, 3, 8, 15, { 12, 4, 0, 0 }, WaterTrigger::CUSTOM, 0 };
    history.record(e2);
    TEST_ASSERT_EQUAL_UINT16(2, history.entryCount());

    // Force full FS rebuild on fresh boot -> both e1 and e2 must survive cleanly!
    Preferences::resetStorage();
    storage.begin();
    History rebuilt;
    TEST_ASSERT_TRUE(rebuilt.begin(false));
    HistoryEntry out[3] = {};
    TEST_ASSERT_EQUAL_UINT8(2, rebuilt.readLast(3, out));
    TEST_ASSERT_EQUAL_UINT8(1, out[0].day);
    TEST_ASSERT_EQUAL_UINT8(3, out[1].day);
    TEST_ASSERT_EQUAL(WaterTrigger::CUSTOM, out[1].trigger);

    // Export of file with isolated partial-write fragment must skip corrupt line and emit only valid rows
    Serial.reset();
    TEST_ASSERT_TRUE(rebuilt.startExport());
    int expSafety = 100;
    while (rebuilt.isExporting() && expSafety-- > 0) {
        rebuilt.update();
    }
    TEST_ASSERT_FALSE(rebuilt.isExporting());
    TEST_ASSERT_EQUAL_UINT16(2, rebuilt.exportSent());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-09-01T07:30,A,8,6,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-09-03T08:15,C,12,4,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-09-02") == std::string::npos);

    // 2. [M-6] Pending replay skips duplicate when last line of HISTORY_FILE already matches
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    LittleFS.files[HISTORY_FILE] =
        "2026-09-01T07:30,A,8,6,0,0\r\n"
        "2026-09-03T08:15,C,12,4,0,0\r\n";
    LittleFS.files["/hist_pend.txt"] = "2026-09-03T08:15,C,12,4,0,0\r\n";
    History dedup;
    TEST_ASSERT_TRUE(dedup.begin(false));
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_EQUAL_UINT16(2, dedup.entryCount());
    // Ensure the matching line appears exactly once
    const std::string& content = LittleFS.files[HISTORY_FILE];
    size_t firstPos = content.find("2026-09-03T08:15,C,12,4,0,0");
    TEST_ASSERT_TRUE(firstPos != std::string::npos);
    TEST_ASSERT_TRUE(content.find("2026-09-03T08:15,C,12,4,0,0", firstPos + 1) == std::string::npos);

    // 3. [M-7a] Corrupt-only file settles to _lineCount == 0 and avoids boot rebuild loop
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    LittleFS.files[HISTORY_FILE] = "CORRUPT_LINE_ONE\r\nCORRUPT_LINE_TWO\r\n";
    History corruptBoot1;
    TEST_ASSERT_TRUE(corruptBoot1.begin(false));
    TEST_ASSERT_EQUAL_UINT16(0, corruptBoot1.entryCount());
    TEST_ASSERT_EQUAL_UINT8(0, corruptBoot1.readLast(3, out));

    Serial.reset();
    History corruptBoot2;
    TEST_ASSERT_TRUE(corruptBoot2.begin(false));
    TEST_ASSERT_EQUAL_UINT16(0, corruptBoot2.entryCount());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_FS_REASON_REBUILD) == std::string::npos);

    // 4. [M-7b] Serial export discards overlong >= LINE_BUF lines, short corrupt rows, and corrupt EOF tail
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    std::string overlong(160, 'Z');
    LittleFS.files[HISTORY_FILE] =
        "2026-09-10T06:00,A,10,0,0,0\r\n" +
        overlong + "\r\n" +
        "CORRUPT_SHORT_ROW\r\n" +
        "2026-09-11T06:00,M,15,0,0,0\r\n" +
        "2026-09-12T06:00,A,5,0,0,0,EXTRA"; // unterminated corrupt EOF line
    History expHist;
    TEST_ASSERT_TRUE(expHist.begin(false));
    Serial.reset();
    TEST_ASSERT_TRUE(expHist.startExport());
    int safety = 100;
    while (expHist.isExporting() && safety-- > 0) {
        expHist.update();
    }
    TEST_ASSERT_EQUAL_UINT16(2, expHist.exportSent());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-09-10T06:00,A,10,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-09-11T06:00,M,15,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("ZZZZZZZZ") == std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("CORRUPT_SHORT_ROW") == std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("EXTRA") == std::string::npos);

    // 5. [L-8] _populateCache() falls back to full scan when >512 bytes of tail corruption follow valid entries
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    std::string tailCorrupt =
        "2026-09-01T06:00,A,10,0,0,0\r\n"
        "2026-09-02T06:00,M,12,0,0,0\r\n"
        "2026-09-03T06:00,C,14,0,0,0\r\n";
    for (int i = 0; i < 40; i++) {
        tailCorrupt += "INVALID_TAIL_GARBAGE_ROW\r\n"; // >1000 bytes (> tailSize 512)
    }
    LittleFS.files[HISTORY_FILE] = tailCorrupt;
    History fallbackHist;
    TEST_ASSERT_TRUE(fallbackHist.begin(false));
    TEST_ASSERT_EQUAL_UINT8(3, fallbackHist.readLast(3, out));
    TEST_ASSERT_EQUAL_UINT8(1, out[0].day);
    TEST_ASSERT_EQUAL_UINT8(2, out[1].day);
    TEST_ASSERT_EQUAL_UINT8(3, out[2].day);

    // 6. Rename-only failure during rotation preserves original file and appends pending entry cleanly
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    gState.rtc_valid = true;
    TEST_ASSERT_TRUE(history.begin(true));
    std::string fullFile;
    fullFile.reserve(HISTORY_MAX_ENTRIES * 32);
    for (int i = 0; i < HISTORY_MAX_ENTRIES; i++) {
        fullFile.append("2026-06-01T08:00,A,10,0,0,0\r\n");
    }
    LittleFS.files[HISTORY_FILE] = std::move(fullFile);
    history._lineCount = HISTORY_MAX_ENTRIES;
    LittleFS.renameFail = true;

    HistoryEntry eRen = { 2026, 9, 20, 9, 0, { 11, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(eRen);
    safety = 500;
    while (history._rotState != History::RotState::IDLE && safety-- > 0) {
        history.update();
    }
    LittleFS.renameFail = false;
    TEST_ASSERT_EQUAL(History::RotState::IDLE, history._rotState);
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_tmp.csv"));
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_EQUAL_UINT16(HISTORY_MAX_ENTRIES + 1, history.entryCount());
    TEST_ASSERT_EQUAL_UINT8(1, history.readLast(1, out));
    TEST_ASSERT_EQUAL_UINT8(20, out[0].day);
}

static void test_history_clear_failure_preserves_pending_and_calendar_validation(void) {
    // 1. Failed clear(false) during active rotation must NOT delete /hist_pend.txt before /history.csv is removed
    history.clear();
    HistoryEntry e1 = { 2026, 6, 1, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e1);
    history._lineCount = HISTORY_MAX_ENTRIES;

    HistoryEntry e2 = { 2026, 6, 2, 8, 0, { 7, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e2);
    TEST_ASSERT_TRUE(history.isRotating());
    TEST_ASSERT_TRUE(LittleFS.exists("/hist_pend.txt"));

    LittleFS.removeFail = true;
    TEST_ASSERT_FALSE(history.clear(false));
    LittleFS.removeFail = false;

    // Pending journal and original file remain intact; RAM cache rebuilt coherently from disk
    TEST_ASSERT_TRUE(LittleFS.exists(HISTORY_FILE));
    TEST_ASSERT_TRUE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    // Reboot replay recovers e2 from /hist_pend.txt with zero loss
    history = History();
    TEST_ASSERT_TRUE(history.begin());
    TEST_ASSERT_EQUAL_UINT16(2, history.entryCount());
    HistoryEntry latest[2] = {};
    TEST_ASSERT_EQUAL_UINT8(2, history.readLast(2, latest));
    TEST_ASSERT_EQUAL_UINT8(2, latest[1].day);

    // 2. record(..., false) persists valid pre-blackout timestamp without live RTC,
    //    while rejecting impossible calendar dates (e.g. Feb 30)
    history.clear();
    gState.rtc_valid = false;
    HistoryEntry validHist = { 2026, 6, 15, 8, 0, { 8, 4, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(validHist, false);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    HistoryEntry badDate = { 2026, 2, 30, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(badDate, false);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    // 3. Subsequent rotation after failed clear(false) appends to /hist_pend.txt and preserves BOTH pending records
    gState.rtc_valid = true;
    history.clear();
    HistoryEntry base = { 2026, 6, 1, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(base);
    history._lineCount = HISTORY_MAX_ENTRIES;

    HistoryEntry p1 = { 2026, 6, 2, 8, 0, { 6, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(p1); // starts rotation and creates /hist_pend.txt with p1
    TEST_ASSERT_TRUE(history.isRotating());

    LittleFS.removeFail = true;
    TEST_ASSERT_FALSE(history.clear(false)); // aborts rotation, keeps /hist_pend.txt with p1
    LittleFS.removeFail = false;
    TEST_ASSERT_TRUE(LittleFS.exists("/hist_pend.txt"));

    history._lineCount = HISTORY_MAX_ENTRIES;
    HistoryEntry p2 = { 2026, 6, 3, 8, 0, { 9, 0, 0, 0 }, WaterTrigger::CUSTOM, 0 };
    history.record(p2); // triggers 2nd rotation — must append p2 without truncating p1!
    TEST_ASSERT_TRUE(history.isRotating());
    int safety = 200;
    while (history.isRotating() && safety-- > 0) {
        history.update();
    }
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_TRUE(LittleFS.files[HISTORY_FILE].find("2026-06-02T08:00,M,6,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(LittleFS.files[HISTORY_FILE].find("2026-06-03T08:00,C,9,0,0,0") != std::string::npos);
    HistoryEntry mergedTail[2] = {};
    TEST_ASSERT_EQUAL_UINT8(2, history.readLast(2, mergedTail));
    TEST_ASSERT_EQUAL_UINT8(2, mergedTail[0].day);
    TEST_ASSERT_EQUAL_UINT8(3, mergedTail[1].day);

    // 4. Multi-line /hist_pend.txt post-rename reboot dedup does not duplicate already-committed entries
    LittleFS.files["/hist_pend.txt"] = "2026-06-02T08:00,M,6,0,0,0\r\n2026-06-03T08:00,C,9,0,0,0\r\n";
    uint16_t countBefore = history.entryCount();
    history = History();
    TEST_ASSERT_TRUE(history.begin());
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_EQUAL_UINT16(countBefore, history.entryCount());
}

static void test_history_rotation_finishing_pending_read_failure_preserves_entries(void) {
    // 1. Single-entry rotation: read failure on /hist_pend.txt during FINISHING falls back to _rotPendingLine
    history.clear();
    HistoryEntry base = { 2026, 6, 1, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(base);
    history._lineCount = HISTORY_MAX_ENTRIES;

    HistoryEntry newest = { 2026, 6, 10, 8, 0, { 9, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(newest);
    TEST_ASSERT_TRUE(history.isRotating());

    // Advance SCANNING + COPYING until FINISHING
    int guard = 100;
    while ((history._rotState == History::RotState::SCANNING ||
            history._rotState == History::RotState::COPYING) && guard-- > 0) {
        history.update();
    }
    TEST_ASSERT_EQUAL((int)History::RotState::FINISHING, (int)history._rotState);

    // Inject read failure on /hist_pend.txt during FINISHING
    LittleFS.readFail = true;
    history.update();
    LittleFS.readFail = false;

    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_TRUE(LittleFS.files[HISTORY_FILE].find("2026-06-10T08:00,M,9,0,0,0") != std::string::npos);

    // 2. Prior-pending rotation: read failure on /hist_pend.txt during FINISHING preserves original + journal
    history.clear();
    history.record(base);
    LittleFS.files["/hist_pend.txt"] = "2026-06-05T08:00,C,4,0,0,0\r\n";
    history._lineCount = HISTORY_MAX_ENTRIES;
    history.record(newest);
    TEST_ASSERT_TRUE(history.isRotating());
    TEST_ASSERT_TRUE(history._rotHadPriorPending);

    guard = 100;
    while ((history._rotState == History::RotState::SCANNING ||
            history._rotState == History::RotState::COPYING) && guard-- > 0) {
        history.update();
    }
    TEST_ASSERT_EQUAL((int)History::RotState::FINISHING, (int)history._rotState);

    LittleFS.readFail = true;
    history.update();
    LittleFS.readFail = false;

    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_TRUE(LittleFS.exists("/hist_pend.txt")); // must NOT be deleted when unreadable

    // 3. Boot replay with readFail on /hist_pend.txt must NOT delete /hist_pend.txt
    LittleFS.readFail = true;
    history = History();
    TEST_ASSERT_TRUE(history.begin());
    LittleFS.readFail = false;
    TEST_ASSERT_TRUE(LittleFS.exists("/hist_pend.txt"));

    // Next clean boot replays both pending entries without loss
    history = History();
    TEST_ASSERT_TRUE(history.begin());
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_TRUE(LittleFS.files[HISTORY_FILE].find("2026-06-05T08:00,C,4,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(LittleFS.files[HISTORY_FILE].find("2026-06-10T08:00,M,9,0,0,0") != std::string::npos);
}

static void test_history_corrupt_rotation_preserves_valid_and_multi_pending_dedup(void) {
    // 1. [H-2] Rotation on a file with 1400 corrupt lines + 100 valid lines preserves ALL 100 valid lines
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    gState.rtc_valid = true;
    TEST_ASSERT_TRUE(history.begin(true));

    std::string degraded;
    degraded.reserve(HISTORY_MAX_ENTRIES * 30);
    for (int i = 0; i < 50; i++) {
        char buf[40];
        snprintf(buf, sizeof(buf), "2026-05-01T%02d:%02d,A,5,0,0,0\r\n", i / 60, i % 60);
        degraded.append(buf);
    }
    for (int i = 0; i < 1400; i++) {
        degraded.append("CORRUPT_GARBAGE_ROW\r\n");
    }
    for (int i = 50; i < 100; i++) {
        char buf[40];
        snprintf(buf, sizeof(buf), "2026-05-02T%02d:%02d,M,6,0,0,0\r\n", i / 60, i % 60);
        degraded.append(buf);
    }
    LittleFS.files[HISTORY_FILE] = std::move(degraded);
    history._lineCount = HISTORY_MAX_ENTRIES;

    HistoryEntry trig = { 2026, 5, 3, 7, 0, { 8, 0, 0, 0 }, WaterTrigger::CUSTOM, 0 };
    history.record(trig);
    TEST_ASSERT_TRUE(history.isRotating());
    int guard = 2000;
    while (history.isRotating() && guard-- > 0) {
        history.update();
    }
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_EQUAL_UINT16(101, history.entryCount());
    TEST_ASSERT_TRUE(LittleFS.files[HISTORY_FILE].find("2026-05-01T00:00,A,5,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(LittleFS.files[HISTORY_FILE].find("2026-05-02T01:39,M,6,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(LittleFS.files[HISTORY_FILE].find("2026-05-03T07:00,C,8,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(LittleFS.files[HISTORY_FILE].find("CORRUPT_GARBAGE_ROW") == std::string::npos);

    // 2. [H-3] Multi-entry /hist_pend.txt partial replay deduplicates [E1, E2] and appends only E3
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    LittleFS.files[HISTORY_FILE] =
        "2026-06-01T07:00,A,5,0,0,0\r\n"
        "2026-06-02T07:00,M,6,0,0,0\r\n"
        "2026-06-03T07:00,C,7,0,0,0\r\n";
    LittleFS.files["/hist_pend.txt"] =
        "2026-06-02T07:00,M,6,0,0,0\r\n"
        "2026-06-03T07:00,C,7,0,0,0\r\n"
        "2026-06-04T07:00,A,8,0,0,0\r\n";
    History replay;
    TEST_ASSERT_TRUE(replay.begin(false));
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_EQUAL_UINT16(4, replay.entryCount());
    const std::string& histData = LittleFS.files[HISTORY_FILE];
    size_t p1 = histData.find("2026-06-02T07:00,M,6,0,0,0");
    TEST_ASSERT_TRUE(p1 != std::string::npos);
    TEST_ASSERT_TRUE(histData.find("2026-06-02T07:00,M,6,0,0,0", p1 + 1) == std::string::npos);
    TEST_ASSERT_TRUE(histData.find("2026-06-04T07:00,A,8,0,0,0") != std::string::npos);

    // Identical consecutive entries in /hist_pend.txt are both preserved when not yet committed
    LittleFS.files["/hist_pend.txt"] =
        "2026-06-05T08:00,M,1,0,0,0\r\n"
        "2026-06-05T08:00,M,1,0,0,0\r\n";
    History dupSame;
    TEST_ASSERT_TRUE(dupSame.begin(false));
    TEST_ASSERT_EQUAL_UINT16(6, dupSame.entryCount());

    // 3. [M-1] flushDeferredBeforeReboot() persists queued RAM entries to /hist_pend.txt during export
    gState.rtc_valid = true;
    TEST_ASSERT_TRUE(dupSame.startExport());
    HistoryEntry defEntry = { 2026, 6, 6, 9, 15, { 4, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    dupSame.record(defEntry);
    TEST_ASSERT_NOT_EQUAL(dupSame._defHead, dupSame._defTail);
    dupSame.flushDeferredBeforeReboot();
    TEST_ASSERT_EQUAL_UINT8(dupSame._defHead, dupSame._defTail);
    TEST_ASSERT_TRUE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_TRUE(LittleFS.files["/hist_pend.txt"].find("2026-06-06T09:15,M,4,0,0,0") != std::string::npos);

    History afterReboot;
    TEST_ASSERT_TRUE(afterReboot.begin(false));
    TEST_ASSERT_EQUAL_UINT16(7, afterReboot.entryCount());
    HistoryEntry last[1] = {};
    TEST_ASSERT_EQUAL_UINT8(1, afterReboot.readLast(1, last));
    TEST_ASSERT_EQUAL_UINT8(6, last[0].day);
}

static void test_history_export_backpressure_fallback_revision_and_reboot_pending_flush(void) {
    // 1. Export backpressure: when Serial.availableForWrite() < 64, ExportState::SENDING yields without emitting
    gState.rtc_valid = true;
    history.clear();
    HistoryEntry e1 = { 2026, 6, 10, 7, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e1);

    Serial.reset();
    TEST_ASSERT_TRUE(history.startExport());
    Serial.outputBuffer.clear();
    Serial.mockAvailableForWrite = 32;
    history.update();
    TEST_ASSERT_TRUE(history.isExporting());
    TEST_ASSERT_EQUAL_UINT16(0, history.exportSent());
    TEST_ASSERT_TRUE(Serial.outputBuffer.empty());

    Serial.mockAvailableForWrite = 128;
    int guard = 20;
    while (history.isExporting() && guard-- > 0) {
        history.update();
    }
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_EQUAL_UINT16(1, history.exportSent());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-06-10T07:00,A,5,0,0,0") != std::string::npos);

    // 2. Rotation failure fallback to 0 valid entries still increments revision() so UI live-refreshes
    history.clear();
    LittleFS.files[HISTORY_FILE] = "CORRUPT_ONLY_LINE\r\n";
    history._lineCount = HISTORY_MAX_ENTRIES;
    HistoryEntry e2 = { 2026, 6, 11, 8, 0, { 6, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e2);
    TEST_ASSERT_TRUE(history.isRotating());
    const uint32_t revAtRotStart = history.revision();

    guard = 20;
    while ((history._rotState == History::RotState::SCANNING ||
            history._rotState == History::RotState::COPYING) && guard-- > 0) {
        history.update();
    }
    TEST_ASSERT_EQUAL((int)History::RotState::FINISHING, (int)history._rotState);

    // Force rename + fallback append failure so original file has 0 valid entries
    LittleFS.renameFail = true;
    LittleFS.writeFail = true;
    history.update();
    LittleFS.renameFail = false;
    LittleFS.writeFail = false;
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_GREATER_THAN_UINT32(revAtRotStart, history.revision());

    // 3. flushDeferredBeforeReboot() persists unjournaled _rotPendingLine when _rotPendingInFile == false
    history.clear();
    history.record(e1);
    history._lineCount = HISTORY_MAX_ENTRIES;
    history.record(e2);
    TEST_ASSERT_TRUE(history.isRotating());
    LittleFS.remove("/hist_pend.txt");
    history._rotPendingInFile = false;

    history.flushDeferredBeforeReboot();
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_FALSE(history._rotPendingInFile);
    TEST_ASSERT_FALSE(history._rotHadPriorPending);
    TEST_ASSERT_TRUE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_TRUE(LittleFS.files["/hist_pend.txt"].find("2026-06-11T08:00,M,6,0,0,0") != std::string::npos);
}

static void test_history_finishing_partial_pend_read_err_reboot_close_and_count_clamp(void) {
    // 1. Mid-read error in /hist_pend.txt after >=1 line was written must NOT duplicate _rotPendingLine
    gState.rtc_valid = true;
    history.clear();
    std::string seed;
    for (int i = 0; i < 5; i++) {
        seed.append("2026-06-01T08:00,A,5,0,0,0\r\n");
    }
    LittleFS.files[HISTORY_FILE] = seed;
    history._lineCount = HISTORY_MAX_ENTRIES;

    HistoryEntry e1 = { 2026, 6, 12, 7, 30, { 4, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e1);
    TEST_ASSERT_TRUE(history.isRotating());
    TEST_ASSERT_FALSE(history._rotHadPriorPending);
    TEST_ASSERT_TRUE(history._rotPendingInFile);

    // Advance through SCANNING + COPYING into FINISHING
    int guard = 20;
    while ((history._rotState == History::RotState::SCANNING ||
            history._rotState == History::RotState::COPYING) && guard-- > 0) {
        history.update();
    }
    TEST_ASSERT_EQUAL((int)History::RotState::FINISHING, (int)history._rotState);

    // Pad /hist_pend.txt past 256 bytes so chunk 1 writes e1 (pendingWritten==1) and chunk 2 returns -1
    LittleFS.files["/hist_pend.txt"].append(300, ' ');
    LittleFS.readFailAfter = 1;
    history.update();
    LittleFS.readFailAfter = -1;
    TEST_ASSERT_FALSE(history.isRotating());
    // Rotation aborted safely and fell back to appending e1 once (never duplicated)
    const std::string& content = LittleFS.files[HISTORY_FILE];
    size_t firstPos = content.find("2026-06-12T07:30,M,4,0,0,0");
    TEST_ASSERT_TRUE(firstPos != std::string::npos);
    TEST_ASSERT_TRUE(content.find("2026-06-12T07:30,M,4,0,0,0", firstPos + 1) == std::string::npos);

    // 2. flushDeferredBeforeReboot() journals _rotPendingLine before deferred entries and closes open streams
    history.clear();
    history.record(e1);
    history._lineCount = HISTORY_MAX_ENTRIES;
    HistoryEntry e2 = { 2026, 6, 13, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    HistoryEntry e3 = { 2026, 6, 14, 9, 0, { 6, 0, 0, 0 }, WaterTrigger::CUSTOM, 0 };
    history.record(e2);
    TEST_ASSERT_TRUE(history.isRotating());
    TEST_ASSERT_TRUE((bool)history._rotSrc);
    TEST_ASSERT_TRUE((bool)history._rotDst);
    history.record(e3); // queued in _deferredQueue
    history.flushDeferredBeforeReboot();
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_FALSE((bool)history._rotSrc);
    TEST_ASSERT_FALSE((bool)history._rotDst);
    const std::string& pend = LittleFS.files["/hist_pend.txt"];
    size_t p2 = pend.find("2026-06-13T08:00,A,5,0,0,0");
    size_t p3 = pend.find("2026-06-14T09:00,C,6,0,0,0");
    TEST_ASSERT_TRUE(p2 != std::string::npos && p3 != std::string::npos && p2 < p3);

    // Also closes export stream and unsuspends logging on reboot during export
    history = History();
    TEST_ASSERT_TRUE(history.begin());
    TEST_ASSERT_TRUE(history.startExport());
    TEST_ASSERT_TRUE(history.isExporting());
    TEST_ASSERT_TRUE((bool)history._exportFile);
    TEST_ASSERT_TRUE(_log_suspended);
    history.flushDeferredBeforeReboot();
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_FALSE((bool)history._exportFile);
    TEST_ASSERT_FALSE(_log_suspended);

    // 3. fallbackAppend saturates _lineCount at 0xFFFF instead of wrapping to 0
    history.clear();
    history._lineCount = 0xFFFFU;
    LittleFS.remove(HISTORY_FILE); // force _rotSrc open failure -> fallbackAppend
    history.record(e1);
    TEST_ASSERT_EQUAL_UINT16(0xFFFFU, history.entryCount());
}

static void test_history_export_stall_timeout_recovers_logs_and_deferred_queue(void) {
    gState.rtc_valid = true;
    history.clear();
    HistoryEntry e1 = { 2026, 6, 15, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    HistoryEntry e2 = { 2026, 6, 15, 20, 0, { 6, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e1);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    TEST_ASSERT_TRUE(history.startExport(false));
    TEST_ASSERT_TRUE(history.isExporting());
    TEST_ASSERT_TRUE(_log_suspended);

    // Queue a new watering record while export is active, then stall Serial TX buffer
    history.record(e2);
    Serial.mockAvailableForWrite = 0;

    // Before timeout (10 s < 15 s) export remains active
    advanceMockMillis(10000UL);
    history.update();
    TEST_ASSERT_TRUE(history.isExporting());
    TEST_ASSERT_TRUE(_log_suspended);

    // Past EXPORT_STALL_TIMEOUT_MS -> export cleanly aborts, logs resume, and deferred entry drains
    Serial.reset();
    Serial.mockAvailableForWrite = 0;
    advanceMockMillis(EXPORT_STALL_TIMEOUT_MS);
    history.update();
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_FALSE(_log_suspended);
    TEST_ASSERT_EQUAL_UINT16(2, history.entryCount());
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_EXPORT_TIMEOUT) != std::string::npos);
#endif
    Serial.mockAvailableForWrite = 128;
}

static void test_history_clear_force_guard_during_watering_wdt_balance_and_chunk_yield(void) {
    // 1. History::clear(true) refuses blocking format while watering is active (zero WDT pauses)
    LittleFS.mountFail = true;
    TEST_ASSERT_FALSE(history.begin(false));
    TEST_ASSERT_FALSE(history.isReady());

    _mock_wdt_delete_calls = 0;
    _mock_wdt_add_calls = 0;
    _mock_wdt_reconfigure_calls = 0;
    _mock_wdt_max_timeout_ms = (uint32_t)WDT_TIMEOUT_S * 1000UL;
    gState.watering.active = true;
    TEST_ASSERT_FALSE(history.clear(true));
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_EQUAL_UINT32(0, _mock_wdt_delete_calls);
    TEST_ASSERT_EQUAL_UINT32(0, _mock_wdt_reconfigure_calls);
    TEST_ASSERT_FALSE(_mock_wdt_paused);

    // 2. Once watering stops, clear(true) formats cleanly and extends/restores TWDT without deleting loopTask
    gState.watering.active = false;
    TEST_ASSERT_TRUE(history.clear(true));
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT32(0, _mock_wdt_delete_calls);
    TEST_ASSERT_EQUAL_UINT32(2, _mock_wdt_reconfigure_calls);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)WDT_FORMAT_TIMEOUT_S * 1000UL, _mock_wdt_max_timeout_ms);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)WDT_TIMEOUT_S * 1000UL, _mock_wdt_timeout_ms);
    TEST_ASSERT_FALSE(_mock_wdt_paused);

    // 3. Multi-line export within a single 64-byte chunk preserves all lines cleanly across ticks
    gState.rtc_valid = true;
    HistoryEntry e1 = { 2026, 6, 1, 7, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    HistoryEntry e2 = { 2026, 6, 2, 7, 0, { 6, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    HistoryEntry e3 = { 2026, 6, 3, 7, 0, { 7, 0, 0, 0 }, WaterTrigger::CUSTOM, 0 };
    history.record(e1);
    history.record(e2);
    history.record(e3);
    TEST_ASSERT_EQUAL_UINT16(3, history.entryCount());

    Serial.reset();
    Serial.mockAvailableForWrite = 64;
    TEST_ASSERT_TRUE(history.startExport(false));
    int guard = 0;
    while (history.isExporting() && guard++ < 20) {
        history.update();
    }
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_EQUAL_UINT16(3, history.exportSent());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-06-01T07:00,A,5,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-06-02T07:00,M,6,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-06-03T07:00,C,7,0,0,0") != std::string::npos);
    Serial.mockAvailableForWrite = 512;
}

static void test_history_rotation_dedups_prior_pending_and_footer_backpressure(void) {
    gState.rtc_valid = true;

    // 1. Prior /hist_pend.txt contains [L0, L1] where L0 is already committed at tail of /history.csv
    //    (e.g. after a partial fallback append without reboot). Next rotation must deduplicate L0
    //    so L0 appears once, while preserving L1 and new L2 in order.
    std::string csv;
    for (int i = 0; i < 4; i++) {
        char buf[64];
        snprintf(buf, sizeof(buf), "2026-05-%02dT07:00,A,5,0,0,0\r\n", i + 1);
        csv += buf;
    }
    csv += "2026-05-10T08:00,M,6,0,0,0\r\n"; // L0 already at tail of /history.csv
    LittleFS.files[HISTORY_FILE] = csv;
    LittleFS.files["/hist_pend.txt"] =
        "2026-05-10T08:00,M,6,0,0,0\r\n"   // L0 (already in /history.csv)
        "2026-05-11T09:00,C,7,0,0,0\r\n";  // L1 (not yet in /history.csv)

    history._lineCount = HISTORY_MAX_ENTRIES; // force rotation on next record()
    HistoryEntry l2 = { 2026, 5, 12, 10, 0, { 8, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(l2);
    TEST_ASSERT_TRUE(history.isRotating());

    int guard = 0;
    while (history.isRotating() && guard++ < 32) {
        history.update();
    }
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));

    const std::string& finalCsv = LittleFS.files[HISTORY_FILE];
    size_t posL0 = finalCsv.find("2026-05-10T08:00,M,6,0,0,0");
    TEST_ASSERT_TRUE(posL0 != std::string::npos);
    TEST_ASSERT_TRUE(finalCsv.find("2026-05-10T08:00,M,6,0,0,0", posL0 + 1) == std::string::npos);
    TEST_ASSERT_TRUE(finalCsv.find("2026-05-11T09:00,C,7,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(finalCsv.find("2026-05-12T10:00,A,8,0,0,0") != std::string::npos);
    TEST_ASSERT_EQUAL_UINT16(7, history.entryCount()); // 4 + L0 + L1 + L2

    // 2. ExportState::FOOTER respects Serial.availableForWrite() < 64 and aborts on stall timeout
    history.clear();
    HistoryEntry ex = { 2026, 6, 1, 7, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(ex);
    Serial.reset();
    Serial.mockAvailableForWrite = 128;
    TEST_ASSERT_TRUE(history.startExport(false));
    // Advance until SENDING hits EOF and enters FOOTER
    guard = 0;
    while (history._exportState == History::ExportState::SENDING && guard++ < 20) {
        history.update();
    }
    TEST_ASSERT_EQUAL((int)History::ExportState::FOOTER, (int)history._exportState);

    // Block TX before FOOTER can flush -> stays in FOOTER until stall timeout expires
    Serial.mockAvailableForWrite = 16;
    advanceMockMillis(5000UL);
    history.update();
    TEST_ASSERT_EQUAL((int)History::ExportState::FOOTER, (int)history._exportState);
    TEST_ASSERT_TRUE(_log_suspended);

    Serial.reset();
    Serial.mockAvailableForWrite = 0;
    advanceMockMillis(EXPORT_STALL_TIMEOUT_MS);
    history.update();
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_FALSE(_log_suspended);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_EXPORT_TIMEOUT) != std::string::npos);
#endif
    Serial.mockAvailableForWrite = 512;
}

static void test_history_clear_partial_unlink_resyncs_cache_and_persist_nvs_opt(void) {
    gState.rtc_valid = true;

    // 1. Non-forced clear() where /history.csv is deleted but /hist_pend.txt fails to unlink
    //    must still resync RAM cache, entryCount, and NVS hblob with actual disk state.
    HistoryEntry e1 = { 2026, 6, 1, 7, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    HistoryEntry e2 = { 2026, 6, 2, 7, 0, { 6, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e1);
    history.record(e2);
    TEST_ASSERT_EQUAL_UINT16(2, history.entryCount());
    LittleFS.files["/hist_pend.txt"] = "2026-06-03T08:00,C,7,0,0,0\r\n";

    const uint32_t revBefore = history.revision();
    LittleFS.removeFailPath = "/hist_pend.txt";
    TEST_ASSERT_FALSE(history.clear(false));
    LittleFS.removeFailPath.clear();

    TEST_ASSERT_FALSE(LittleFS.exists(HISTORY_FILE));
    TEST_ASSERT_TRUE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_TRUE(history.revision() != revBefore);
    HistoryEntry out[HISTORY_DISPLAY] = {};
    TEST_ASSERT_EQUAL_UINT8(0, history.readLast(HISTORY_DISPLAY, out));

    uint16_t nvsLines = 99;
    uint32_t nvsSize = 99;
    TEST_ASSERT_TRUE(storage.loadHistoryCache(out, sizeof(out), nvsLines, &nvsSize));
    TEST_ASSERT_EQUAL_UINT16(0, nvsLines);
    TEST_ASSERT_EQUAL_UINT32(0UL, nvsSize);

    // 2. clear(true, /*persistNvs=*/false) wipes FS without writing an hblob entry into NVS
    LittleFS.remove("/hist_pend.txt");
    history.record(e1);
    storage.clear();
    TEST_ASSERT_FALSE(storage.hasHistoryData());
    TEST_ASSERT_TRUE(history.clear(true, false));
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_FALSE(storage.hasHistoryData());
    uint16_t afterLines = 0;
    TEST_ASSERT_FALSE(storage.loadHistoryCache(out, sizeof(out), afterLines));
}

static void test_history_pending_buffered_enospc_and_populate_cache_zeroing(void) {
    gState.rtc_valid = true;

    // 1. Finding #3: _appendPendingLine() detects buffered ENOSPC on flush/close via file size check
    LittleFS.files["/hist_pend.txt"] = "2026-06-01T08:00,M,5,0,0,0\r\n";
    const size_t priorSize = LittleFS.files["/hist_pend.txt"].size();
    LittleFS.maxTotalBytes = priorSize + 10U; // println() succeeds in RAM buffer, flush/close drops bytes
    TEST_ASSERT_FALSE(history._appendPendingLine("2026-06-02T09:00,A,10,0,0,0"));
    TEST_ASSERT_EQUAL_UINT32((uint32_t)priorSize, (uint32_t)LittleFS.files["/hist_pend.txt"].size());
    LittleFS.maxTotalBytes = 0;
    TEST_ASSERT_TRUE(history._appendPendingLine("2026-06-02T09:00,A,10,0,0,0"));

    // 2. Finding #5: _populateCache() unconditionally zeroes _cache[] on early returns
    //    so partial unlink failure or missing file never persists (lineCount=0, stale non-zero _cache[])
    //    into NVS hblob (which would cause a permanent boot-time FS rebuild loop).
    LittleFS.remove("/hist_pend.txt");
    history.clear();
    HistoryEntry e1 = { 2026, 6, 1, 7, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e1);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    LittleFS.files["/hist_pend.txt"] = "2026-06-02T08:00,C,6,0,0,0\r\n";
    LittleFS.removeFailPath = "/hist_pend.txt";
    TEST_ASSERT_FALSE(history.clear(false));
    LittleFS.removeFailPath.clear();
    LittleFS.remove("/hist_pend.txt");

    // Verify every slot of NVS hblob is zeroed when lineCount == 0
    HistoryEntry persisted[HISTORY_DISPLAY] = {};
    uint16_t nvsLines = 99;
    TEST_ASSERT_TRUE(storage.loadHistoryCache(persisted, sizeof(persisted), nvsLines));
    TEST_ASSERT_EQUAL_UINT16(0, nvsLines);
    for (int i = 0; i < HISTORY_DISPLAY; i++) {
        TEST_ASSERT_EQUAL_UINT16(0, persisted[i].year);
    }

    // Next boot must accept NVS hblob cleanly (no rebuild loop!)
    Serial.reset();
    history = History();
    TEST_ASSERT_TRUE(history.begin());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_FS_REASON_REBUILD) == std::string::npos);
#endif
}

static void test_history_rotation_preserves_duplicate_newline_in_merge_and_fallback(void) {
    gState.rtc_valid = true;

    // 1. Finding #6 (<= PEND_DEDUP_MAX): prior pending file contains only corrupt text,
    //    and newLine matches the exact last line of HISTORY_FILE (e.g., two 1-min runs in same minute).
    //    _mergePendingIntoRotation() must NOT consume newLine via tail-overlap dedup!
    history.clear();
    const std::string dupLine = "2026-06-15T08:00,M,1,0,0,0";
    std::string content;
    for (uint16_t i = 0; i + 1 < HISTORY_MAX_ENTRIES; i++) {
        char buf[64];
        snprintf(buf, sizeof(buf), "2026-05-%02uT%02u:%02u,A,5,0,0,0\r\n",
                 (unsigned)((i % 28U) + 1U), (unsigned)((i / 60U) % 24U), (unsigned)(i % 60U));
        content += buf;
    }
    content += dupLine + "\r\n";
    LittleFS.files[HISTORY_FILE] = content;
    LittleFS.files["/hist_pend.txt"] = "CORRUPT_FRAGMENT\r\n";
    history._lineCount = HISTORY_MAX_ENTRIES;

    HistoryEntry dupEntry = { 2026, 6, 15, 8, 0, { 1, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(dupEntry);
    TEST_ASSERT_TRUE(history.isRotating());
    int guard = 0;
    while (history.isRotating() && guard++ < 500) history.update();
    TEST_ASSERT_FALSE(history.isRotating());

    // Both the original tail copy AND the newly appended dupEntry must exist at the tail of HISTORY_FILE
    char tail[4][HIST_CANON_BUF] = {};
    uint8_t tailCount = history._readTailLines(tail, 4);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT8(2, tailCount);
    TEST_ASSERT_EQUAL_STRING(dupLine.c_str(), tail[tailCount - 1]);
    TEST_ASSERT_EQUAL_STRING(dupLine.c_str(), tail[tailCount - 2]);

    // 2. Finding #6 (> PEND_DEDUP_MAX): 9 prior pending entries + newLine matching HISTORY_FILE tail
    //    must NOT trigger priorAllPresent and drop all 10 entries!
    LittleFS.files[HISTORY_FILE] = content;
    std::string manyPend;
    for (int i = 1; i <= 9; i++) {
        char buf[64];
        snprintf(buf, sizeof(buf), "2026-06-14T%02d:00,C,3,0,0,0\r\n", i);
        manyPend += buf;
    }
    LittleFS.files["/hist_pend.txt"] = manyPend;
    history._lineCount = HISTORY_MAX_ENTRIES;
    history.record(dupEntry);
    guard = 0;
    while (history.isRotating() && guard++ < 500) history.update();
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_TRUE(LittleFS.files[HISTORY_FILE].find("2026-06-14T09:00,C,3,0,0,0") != std::string::npos);

    // 3. Finding #6 (rename-failure fallback): keepLastCount=1 protects newLine when rename fails
    LittleFS.files[HISTORY_FILE] = content;
    LittleFS.files["/hist_pend.txt"] = "CORRUPT_FRAGMENT\r\n";
    history._lineCount = HISTORY_MAX_ENTRIES;
    LittleFS.renameFail = true;
    history.record(dupEntry);
    guard = 0;
    while (history.isRotating() && guard++ < 500) history.update();
    LittleFS.renameFail = false;
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_EQUAL_UINT16(HISTORY_MAX_ENTRIES + 1U, history.entryCount());
}

static void test_history_reboot_flush_reclaims_tmp_before_journaling_and_skips_doomed_rotation(void) {
    gState.rtc_valid = true;

    // 1. Finding #15 (reclaim HIST_TMP_FILE before journaling):
    //    Mid-rotation with _rotPendingInFile == false and a tight FS quota that only allows
    //    journaling once HIST_TMP_FILE is removed.
    history.clear();
    std::string content;
    for (uint16_t i = 0; i < HISTORY_MAX_ENTRIES; i++) {
        char buf[64];
        snprintf(buf, sizeof(buf), "2026-05-%02uT%02u:%02u,A,5,0,0,0\r\n",
                 (unsigned)((i % 28U) + 1U), (unsigned)((i / 60U) % 24U), (unsigned)(i % 60U));
        content += buf;
    }
    LittleFS.files[HISTORY_FILE] = content;
    history._lineCount = HISTORY_MAX_ENTRIES;

    // Start rotation; advance past the discard window so chunks are written into HIST_TMP_FILE
    HistoryEntry rotEntry = { 2026, 6, 20, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(rotEntry);
    TEST_ASSERT_TRUE(history.isRotating());
    for (int i = 0; i < 30; i++) history.update();
    const size_t tmpSize = LittleFS.files["/hist_tmp.csv"].size();
    TEST_ASSERT_GREATER_THAN(100, (int)tmpSize);

    // Simulate earlier ENOSPC on _appendPendingLine (so _rotPendingInFile == false and no pending file)
    LittleFS.remove("/hist_pend.txt");
    history._rotPendingInFile = false;

    // Enqueue a deferred entry too
    HistoryEntry defEntry = { 2026, 6, 20, 9, 0, { 12, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(defEntry);

    // Set FS quota so journaling FAILS if HIST_TMP_FILE is still present, but SUCCEEDS once freed!
    LittleFS.maxTotalBytes = content.size() + 200U;
    history.flushDeferredBeforeReboot();
    LittleFS.maxTotalBytes = 0;

    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_FALSE(history._rotPendingInFile);
    TEST_ASSERT_FALSE(history._rotHadPriorPending);
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_tmp.csv"));
    TEST_ASSERT_TRUE(LittleFS.exists("/hist_pend.txt"));
    const std::string& pend = LittleFS.files["/hist_pend.txt"];
    size_t pos1 = pend.find("2026-06-20T08:00,A,10,0,0,0");
    size_t pos2 = pend.find("2026-06-20T09:00,M,12,0,0,0");
    TEST_ASSERT_TRUE(pos1 != std::string::npos);
    TEST_ASSERT_TRUE(pos2 != std::string::npos);
    TEST_ASSERT_TRUE(pos1 < pos2); // chronological order preserved

    // 2. Finding #15 (at capacity, idle, with deferred entry): must journal directly without starting rotation
    LittleFS.remove("/hist_pend.txt");
    history._lineCount = HISTORY_MAX_ENTRIES;
    history._deferredQueue[0] = defEntry;
    history._deferredRequireRtc[0] = true;
    history._defTail = 0;
    history._defHead = 1;
    history.flushDeferredBeforeReboot();
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_tmp.csv"));
    TEST_ASSERT_TRUE(LittleFS.files["/hist_pend.txt"].find("2026-06-20T09:00,M,12,0,0,0") != std::string::npos);
}

static void test_history_over_8_pending_dedup_corrupt_cache_resync_canonical_export_and_rot_backoff(void) {
    // 1. [H-4] Partial replay of >8 pending entries deduplicates leading prefix without duplicating entries 1..5
    history.clear();
    std::string hist;
    std::string pend;
    for (int i = 1; i <= 5; i++) {
        char buf[40];
        snprintf(buf, sizeof(buf), "2026-08-%02dT08:00,A,5,0,0,0\r\n", i);
        hist += buf;
        pend += buf;
    }
    for (int i = 6; i <= 10; i++) {
        char buf[40];
        snprintf(buf, sizeof(buf), "2026-08-%02dT08:00,A,5,0,0,0\r\n", i);
        pend += buf;
    }
    LittleFS.files[HISTORY_FILE] = hist;
    LittleFS.files["/hist_pend.txt"] = pend;
    TEST_ASSERT_TRUE(history.begin());
    TEST_ASSERT_EQUAL_UINT16(10, history.entryCount());
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));

    // 2. [H-4] Rotation merge with >8 prior pending entries already in HISTORY_FILE + newLine (_rotPendingInFile=true)
    history.clear();
    std::string base;
    std::string priorPend;
    for (int i = 0; i < HISTORY_MAX_ENTRIES - 9; i++) {
        base += "2026-06-01T08:00,A,1,0,0,0\r\n";
    }
    for (int i = 1; i <= 9; i++) {
        char buf[40];
        snprintf(buf, sizeof(buf), "2026-09-%02dT08:00,M,3,0,0,0\r\n", i);
        base += buf;
        priorPend += buf;
    }
    LittleFS.files[HISTORY_FILE] = base;
    LittleFS.files["/hist_pend.txt"] = priorPend;
    history._lineCount = HISTORY_MAX_ENTRIES;

    HistoryEntry newest = { 2026, 9, 20, 8, 0, { 7, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(newest);
    TEST_ASSERT_TRUE(history.isRotating());
    int guard = 500;
    while (history.isRotating() && guard-- > 0) history.update();
    TEST_ASSERT_FALSE(history.isRotating());
    // Must not duplicate the 9 prior pending entries!
    const std::string& rotated = LittleFS.files[HISTORY_FILE];
    size_t pos1 = rotated.find("2026-09-01T08:00,M,3,0,0,0");
    TEST_ASSERT_NOT_EQUAL(std::string::npos, pos1);
    TEST_ASSERT_EQUAL(std::string::npos, rotated.find("2026-09-01T08:00,M,3,0,0,0", pos1 + 1));
    TEST_ASSERT_NOT_EQUAL(std::string::npos, rotated.find("2026-09-20T08:00,M,7,0,0,0"));

    // 3. [M-6] Scrubbing corrupt lines during rotation resyncs RAM/NVS cache so _cacheCount <= _lineCount
    history.clear();
    HistoryEntry seed = { 2026, 10, 1, 8, 0, { 4, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(seed);
    history.record(seed);
    history.record(seed);
    TEST_ASSERT_EQUAL_UINT8(3, history._cacheCount);
    std::string corruptOnly;
    for (int i = 0; i < HISTORY_MAX_ENTRIES; i++) corruptOnly += "CORRUPT_LINE\r\n";
    LittleFS.files[HISTORY_FILE] = corruptOnly;
    history._lineCount = HISTORY_MAX_ENTRIES;
    HistoryEntry afterCorrupt = { 2026, 10, 2, 9, 0, { 6, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(afterCorrupt);
    guard = 500;
    while (history.isRotating() && guard-- > 0) history.update();
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    TEST_ASSERT_EQUAL_UINT8(1, history._cacheCount);

    // 4. [M-5/H-2] Export emits canonical normalized 6-column CSV and strictly skips torn/negative/overflow rows
    history.clear();
    LittleFS.files[HISTORY_FILE] =
        "2026-05-10T10:30,M,-5,999,20,0\r\n"
        "2026-05-11T08:00,A,10\r\n"
        "2026-05-12T07:15,C,05,00,20,00\r\n";
    history._lineCount = 1;
    Serial.reset();
    TEST_ASSERT_TRUE(history.startExport(false));
    guard = 50;
    while (history.isExporting() && guard-- > 0) history.update();
    TEST_ASSERT_EQUAL_UINT16(1, history.exportSent());
    TEST_ASSERT_EQUAL(std::string::npos, Serial.outputBuffer.find("2026-05-10T10:30"));
    TEST_ASSERT_EQUAL(std::string::npos, Serial.outputBuffer.find("2026-05-11T08:00"));
    TEST_ASSERT_NOT_EQUAL(std::string::npos, Serial.outputBuffer.find("2026-05-12T07:15,C,5,0,20,0"));

    // 5. [M-7] Failed rotation activates backoff so immediate next record falls back without thrashing HIST_TMP_FILE
    history.clear();
    std::string full;
    for (int i = 0; i < HISTORY_MAX_ENTRIES; i++) full += "2026-06-01T08:00,A,5,0,0,0\r\n";
    LittleFS.files[HISTORY_FILE] = full;
    history._lineCount = HISTORY_MAX_ENTRIES;
    LittleFS.renameFail = true;
    HistoryEntry r1 = { 2026, 10, 5, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(r1);
    guard = 500;
    while (history.isRotating() && guard-- > 0) history.update();
    LittleFS.renameFail = false;
    TEST_ASSERT_EQUAL_UINT8(1, history._rotFailAttempts);
    // Immediate next record within 60 s backoff skips temp rotation and appends directly
    HistoryEntry r2 = { 2026, 10, 6, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(r2);
    TEST_ASSERT_FALSE(history.isRotating());
    // After 60 s backoff elapses, rotation resumes normally
    advanceMockMillis(60000UL);
    HistoryEntry r3 = { 2026, 10, 7, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(r3);
    TEST_ASSERT_TRUE(history.isRotating());
    guard = 500;
    while (history.isRotating() && guard-- > 0) history.update();
    TEST_ASSERT_EQUAL_UINT8(0, history._rotFailAttempts);

    // 6. Forced clear() whose fallback format() fails must zero RAM count/cache rather than leaking stale entryCount()
    history.clear();
    HistoryEntry preFail = { 2026, 10, 8, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(preFail);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    const uint32_t revBefore = history.revision();
    LittleFS.removeFail = true;
    LittleFS.formatFail = true;
    TEST_ASSERT_FALSE(history.clear(true, false));
    LittleFS.removeFail = false;
    LittleFS.formatFail = false;
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_EQUAL_UINT8(0, history._cacheCount);
    TEST_ASSERT_TRUE(history.revision() != revBefore);
}

static void test_history_force_clear_unready_still_wipes_mountable_fs_and_fail_closed_nvs(void) {
    // 1. [F1] When !_ready (e.g. preserved after transient boot mount failure) and LittleFS is now
    //    mountable, history.clear(true) must unconditionally format and wipe existing files rather
    //    than mounting cleanly via LittleFS.begin(true) and leaving /history.csv intact.
    gState.rtc_valid = true;
    HistoryEntry e = { 2026, 6, 10, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    TEST_ASSERT_TRUE(LittleFS.exists("/history.csv"));

    // Simulate transient mount failure at boot while NVS knows history exists -> _ready == false
    LittleFS.end();
    LittleFS.mountFail = true;
    history = History();
    TEST_ASSERT_FALSE(history.begin(true));
    TEST_ASSERT_FALSE(history.isReady());

    // Transient fault clears before user invokes Factory Reset / clear_history force
    LittleFS.mountFail = false;
    TEST_ASSERT_TRUE(history.clear(true, false));
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_FALSE(LittleFS.exists("/history.csv"));
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));

    // Reboot: history must remain empty (no resurrected rows)
    history = History();
    TEST_ASSERT_TRUE(history.begin(true));
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());

    // 2. [F5] When NVS is unavailable (!_ready), History::begin(true) must preserve LittleFS
    //    on mount failure instead of formatting destructively.
    LittleFS.files["/history.csv"] = "2026-06-10,08:00,AUTO,10,0,0,0\n";
    LittleFS.end();
    LittleFS.mountFail = true;
    storage = Storage(); // !_ready
    history = History();
    TEST_ASSERT_FALSE(history.begin(true));
    TEST_ASSERT_FALSE(history.isReady());
    // Underlying file must survive for later remount
    TEST_ASSERT_TRUE(LittleFS.files.find("/history.csv") != LittleFS.files.end());
}

static void test_history_mounted_format_nvs_clear_early_rot_backoff_and_valid_line_count(void) {
    // 1. Mounted clear(true, true): if unlink fails and format() wipes flash but post-format
    //    begin(false) fails, NVS hblob must still be zeroed so next boot is not stuck preserving nothing.
    gState.rtc_valid = true;
    HistoryEntry e1 = { 2026, 6, 10, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e1);
    TEST_ASSERT_TRUE(storage.hasHistoryData());

    LittleFS.removeFail = true;
    LittleFS.postFormatMountFail = true;
    TEST_ASSERT_FALSE(history.clear(true, true));
    LittleFS.mountFail = false;
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_FALSE(storage.hasHistoryData());

    // Conversely, if format() itself fails, NVS hblob must remain intact
    TEST_ASSERT_TRUE(history.begin(true));
    history.record(e1);
    TEST_ASSERT_TRUE(storage.hasHistoryData());
    LittleFS.removeFail = true;
    LittleFS.formatFail = true;
    TEST_ASSERT_FALSE(history.clear(true, true));
    LittleFS.removeFail = false;
    LittleFS.formatFail = false;
    TEST_ASSERT_TRUE(storage.hasHistoryData());

    // 2. Early _rotateAndAppend() failure (HIST_TMP_FILE open fail) must arm rotation backoff
    //    so immediate subsequent records append directly without thrashing full-file scans.
    TEST_ASSERT_TRUE(history.begin(true));
    history.clear();
    std::string full;
    full.reserve(HISTORY_MAX_ENTRIES * 30);
    for (int i = 0; i < HISTORY_MAX_ENTRIES; i++) {
        full += "2026-06-01T08:00,A,5,0,0,0\r\n";
    }
    LittleFS.files[HISTORY_FILE] = full;
    history._lineCount = HISTORY_MAX_ENTRIES;

    LittleFS.openFailPath = "/hist_tmp.csv";
    HistoryEntry r1 = { 2026, 11, 1, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(r1);
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_EQUAL_UINT8(1, history._rotFailAttempts);
    TEST_ASSERT_EQUAL_UINT16(HISTORY_MAX_ENTRIES + 1U, history.entryCount());

    // Even after openFailPath clears, immediate next record stays within 60 s backoff
    LittleFS.openFailPath.clear();
    HistoryEntry r2 = { 2026, 11, 2, 8, 0, { 6, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(r2);
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_EQUAL_UINT8(1, history._rotFailAttempts);
    TEST_ASSERT_EQUAL_UINT16(HISTORY_MAX_ENTRIES + 2U, history.entryCount());

    // After 60 s backoff expires, rotation resumes cleanly and resets _rotFailAttempts
    advanceMockMillis(60000UL);
    HistoryEntry r3 = { 2026, 11, 3, 8, 0, { 7, 0, 0, 0 }, WaterTrigger::CUSTOM, 0 };
    history.record(r3);
    TEST_ASSERT_TRUE(history.isRotating());
    int guard = 500;
    while (history.isRotating() && guard-- > 0) history.update();
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_EQUAL_UINT8(0, history._rotFailAttempts);

    // 3. _countLines() during rebuild counts only _lineToEntry()-valid rows, matching exportSent()
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    std::string overlong(150, 'X');
    LittleFS.files[HISTORY_FILE] =
        "\r\n"
        "2026-07-01T08:00,A,5,0,0,0\r\n"
        "CORRUPT_FRAGMENT\r\n" +
        overlong + "\r\n"
        "2026-07-02T09:00,M,6,0,0,0\r\n"
        "   \r\n"
        "2026-07-03T10:00,C,7,0,0,0";
    History rebuilt;
    TEST_ASSERT_TRUE(rebuilt.begin(false));
    TEST_ASSERT_EQUAL_UINT16(3, rebuilt.entryCount());
    Serial.reset();
    TEST_ASSERT_TRUE(rebuilt.startExport(false));
    guard = 100;
    while (rebuilt.isExporting() && guard-- > 0) rebuilt.update();
    TEST_ASSERT_EQUAL_UINT16(3, rebuilt.exportSent());
}

static void test_history_rebuild_read_error_does_not_poison_nvs_hblob(void) {
    // 1. Transient read failure during begin() cache rebuild must NOT persist (lineCount=0, fileSize=fsize)
    //    into NVS hblob, otherwise subsequent healthy boots would permanently hide all history rows.
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    std::string validCsv;
    for (int d = 1; d <= 5; d++) {
        char row[40];
        snprintf(row, sizeof(row), "2026-06-%02dT08:00,A,5,4,3,0\r\n", d);
        validCsv += row;
    }
    LittleFS.files[HISTORY_FILE] = validCsv;

    LittleFS.readFail = true;
    History faultBoot;
    TEST_ASSERT_TRUE(faultBoot.begin(false));
    LittleFS.readFail = false;

    // NVS hblob must NOT have been written with poisoned (0, validCsv.size())
    HistoryEntry persisted[HISTORY_DISPLAY] = {};
    uint16_t nvsLines = 99;
    uint32_t nvsSize = 99;
    TEST_ASSERT_FALSE(storage.loadHistoryCache(persisted, sizeof(persisted), nvsLines, &nvsSize));

    // Next healthy boot rebuilds all 5 entries cleanly and persists accurate hblob
    History healthyBoot;
    TEST_ASSERT_TRUE(healthyBoot.begin(false));
    TEST_ASSERT_EQUAL_UINT16(5, healthyBoot.entryCount());
    HistoryEntry out[HISTORY_DISPLAY] = {};
    TEST_ASSERT_EQUAL_UINT8(3, healthyBoot.readLast(3, out));
    TEST_ASSERT_EQUAL_UINT8(3, out[0].day);
    TEST_ASSERT_EQUAL_UINT8(4, out[1].day);
    TEST_ASSERT_EQUAL_UINT8(5, out[2].day);
    TEST_ASSERT_TRUE(storage.loadHistoryCache(persisted, sizeof(persisted), nvsLines, &nvsSize));
    TEST_ASSERT_EQUAL_UINT16(5, nvsLines);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)validCsv.size(), nvsSize);

    // 2. Transient read failure during clear(false) partial-unlink resync must also leave NVS unpoisoned
    LittleFS.files["/hist_pend.txt"] = "2026-06-10T09:00,M,6,0,0,0\r\n";
    LittleFS.removeFailPath = HISTORY_FILE;
    LittleFS.readFail = true;
    TEST_ASSERT_FALSE(healthyBoot.clear(false));
    LittleFS.readFail = false;
    LittleFS.removeFailPath.clear();
    LittleFS.remove("/hist_pend.txt");

    // Existing valid hblob (5 lines) was not overwritten with (0, fsize)
    TEST_ASSERT_TRUE(storage.loadHistoryCache(persisted, sizeof(persisted), nvsLines, &nvsSize));
    TEST_ASSERT_EQUAL_UINT16(5, nvsLines);
}

static void test_history_p2_pending_truncate_fallback_and_large_partial_replay_dedup(void) {
    // 1. [M-6a] When LittleFS.remove(HIST_PENDING_FILE) fails after successful rotation rename,
    //    truncating HIST_PENDING_FILE prevents stale rows from replaying on subsequent boots.
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    gState.rtc_valid = true;
    history = History();
    TEST_ASSERT_TRUE(history.begin(true));

    std::string full;
    full.reserve(HISTORY_MAX_ENTRIES * 32);
    for (int i = 0; i < HISTORY_MAX_ENTRIES; i++) {
        full += "2026-06-01T08:00,A,5,0,0,0\r\n";
    }
    LittleFS.files[HISTORY_FILE] = std::move(full);
    history._lineCount = HISTORY_MAX_ENTRIES;

    LittleFS.removeFailPath = "/hist_pend.txt";
    HistoryEntry rotNew = { 2026, 6, 20, 9, 0, { 7, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(rotNew);
    int guard = 600;
    while (history.isRotating() && guard-- > 0) history.update();
    LittleFS.removeFailPath.clear();
    TEST_ASSERT_FALSE(history.isRotating());
    // Pending file may still exist (remove failed), but MUST be truncated to 0 bytes
    TEST_ASSERT_EQUAL_UINT32(0UL, (uint32_t)LittleFS.files["/hist_pend.txt"].size());

    // 2. [M-6b] >8 pending entries (P1..P10) where P1..P9 already replayed before crash
    //    (tailLines = [P2..P9], P1 scrolled past 8-line tail window): reboot must replay ONLY P10.
    Preferences::resetStorage();
    storage.begin();
    LittleFS.reset();
    std::string histRows;
    std::string pendRows;
    for (int i = 1; i <= 10; i++) {
        char line[40];
        snprintf(line, sizeof(line), "2026-07-%02dT08:00,A,%d,0,0,0\r\n", i, i);
        pendRows += line;
        if (i <= 9) histRows += line;
    }
    LittleFS.files[HISTORY_FILE] = histRows;
    LittleFS.files["/hist_pend.txt"] = pendRows;

    History rebootHist;
    TEST_ASSERT_TRUE(rebootHist.begin(false));
    TEST_ASSERT_EQUAL_UINT16(10, rebootHist.entryCount());
    HistoryEntry last3[HISTORY_DISPLAY] = {};
    TEST_ASSERT_EQUAL_UINT8(3, rebootHist.readLast(3, last3));
    TEST_ASSERT_EQUAL_UINT8(8, last3[0].day);
    TEST_ASSERT_EQUAL_UINT8(9, last3[1].day);
    TEST_ASSERT_EQUAL_UINT8(10, last3[2].day);
}

static void test_history_clear_out_wiped_backoff_and_pending_reset_enforcement(void) {
    gState.rtc_valid = true;

    // 1. outWiped distinguishes format() success + post-format remount fail (wiped=true)
    //    from format() failure (wiped=false), and updates _lastMountRetryMs on both paths.
    HistoryEntry e1 = { 2026, 6, 10, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e1);
    setMockMillis(500000UL);
    LittleFS.removeFail = true;
    LittleFS.formatFail = true;
    bool wiped = true;
    TEST_ASSERT_FALSE(history.clear(true, false, &wiped));
    TEST_ASSERT_FALSE(wiped);
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_EQUAL_UINT32(500000UL, history._lastMountRetryMs);
    TEST_ASSERT_EQUAL_UINT8(0, history._mountRetryAttempts);

    // Immediate next update() tick must respect backoff instead of thrashing remount
    LittleFS.removeFail = false;
    LittleFS.formatFail = false;
    advanceMockMillis(1000UL);
    history.update();
    TEST_ASSERT_FALSE(history.isReady());

    // Unmounted clear(true) with postFormatMountFail: flash IS wiped (wiped=true) while !_ready
    advanceMockMillis(5000UL);
    LittleFS.postFormatMountFail = true;
    wiped = false;
    TEST_ASSERT_FALSE(history.clear(true, false, &wiped));
    TEST_ASSERT_TRUE(wiped);
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_EQUAL_UINT32(millis(), history._lastMountRetryMs);
    TEST_ASSERT_FALSE(LittleFS.exists(HISTORY_FILE));

    // 2. hasFileData() detects leftover /hist_pend.txt, /hist_tmp.csv, and deferred RAM queue
    LittleFS.mountFail = false;
    TEST_ASSERT_TRUE(history.begin(false));
    TEST_ASSERT_FALSE(history.hasFileData());

    LittleFS.files["/hist_pend.txt"] = "2026-06-11T08:00,M,5,0,0,0\r\n";
    TEST_ASSERT_TRUE(history.hasFileData());
    LittleFS.remove("/hist_pend.txt");
    TEST_ASSERT_FALSE(history.hasFileData());

    LittleFS.files["/hist_tmp.csv"] = "stale\r\n";
    TEST_ASSERT_TRUE(history.hasFileData());
    LittleFS.remove("/hist_tmp.csv");
    TEST_ASSERT_FALSE(history.hasFileData());

    history._deferredQueue[0] = e1;
    history._defHead = 1;
    history._defTail = 0;
    TEST_ASSERT_TRUE(history.hasFileData());
    TEST_ASSERT_TRUE(history.clear(false));
    TEST_ASSERT_FALSE(history.hasFileData());

    // 3. History::begin() enforces pending factory-reset wipe: refuses to resurrect old files
    //    when LittleFS fails, preserves update() exponential backoff, respects watering guard,
    //    and fails closed if clearing rst_p in NVS fails.
    history.record(e1);
    LittleFS.files["/hist_pend.txt"] = "2026-06-12T08:00,C,6,0,0,0\r\n";
    TEST_ASSERT_TRUE(storage.beginFactoryReset());
    TEST_ASSERT_TRUE(storage.clearDataKeysKeepHistoryWipe());

    // Watering active guard during pending wipe: must not format or resurrect
    gState.watering.active = true;
    history = History();
    TEST_ASSERT_FALSE(history.begin(true));
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    gState.watering.active = false;

    // Repeated removeFail + formatFail: never resurrects old history and escalates backoff
    LittleFS.removeFail = true;
    LittleFS.formatFail = true;
    setMockMillis(100000UL);
    history = History();
    TEST_ASSERT_FALSE(history.begin(true));
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_TRUE(storage.isHistoryWipePending());

    advanceMockMillis(60000UL);
    history.update();
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_EQUAL_UINT8(1, history._mountRetryAttempts);

    // LittleFS recovers, but NVS writeFail blocks clearing rst_p -> must stay offline (fail-closed)
    LittleFS.removeFail = false;
    LittleFS.formatFail = false;
    Preferences::writeFail = true;
    advanceMockMillis(300000UL);
    history.update();
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_FALSE(LittleFS.exists(HISTORY_FILE));
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_TRUE(storage.isHistoryWipePending());
    TEST_ASSERT_EQUAL_UINT8(2, history._mountRetryAttempts);

    // NVS recovers -> next backoff retry clears rst_p cleanly and brings History online empty
    Preferences::writeFail = false;
    advanceMockMillis(1800000UL);
    history.update();
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_FALSE(storage.isHistoryWipePending());
    TEST_ASSERT_EQUAL_UINT8(0, history._mountRetryAttempts);

    // 4. clear(true, /*persistNvs=*/true) while RST_PENDING_HIST is set also fails closed on NVS fail
    TEST_ASSERT_TRUE(storage.beginFactoryReset());
    TEST_ASSERT_TRUE(storage.clearDataKeysKeepHistoryWipe());
    Preferences::writeFail = true;
    TEST_ASSERT_FALSE(history.clear(true, true));
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_TRUE(storage.isHistoryWipePending());
    Preferences::writeFail = false;
    TEST_ASSERT_TRUE(history.clear(true, true));
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_FALSE(storage.isHistoryWipePending());
}

static void test_history_flush_deferred_before_reboot_resets_export_suppression_counters(void) {
    // F5: flushDeferredBeforeReboot() reuses _resetExportState() so suppression counters and flags clear
    HistoryEntry e = { 2026, 6, 15, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e);
    TEST_ASSERT_TRUE(history.startExport(false));
    TEST_ASSERT_TRUE(history.isExporting());
    TEST_ASSERT_TRUE(_log_suspended);

    _log_suppressed_total = 7;
    _log_suppressed_warn_err = 2;
    history._exportReadErr = true;
    history._exportLineOverflow = true;

    history.flushDeferredBeforeReboot();
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_FALSE(_log_suspended);
    TEST_ASSERT_EQUAL_UINT16(0, _log_suppressed_total);
    TEST_ASSERT_EQUAL_UINT16(0, _log_suppressed_warn_err);
    TEST_ASSERT_FALSE(history._exportReadErr);
    TEST_ASSERT_FALSE(history._exportLineOverflow);
}

static void test_history_populate_cache_reports_seek_failure(void) {
    // When _populateCache() encounters a seek() failure on either the initial tail seek
    // or the full-file fallback seek(0), it must set *outReadErr = true so callers do not
    // persist an empty RAM cache into NVS hblob.
    history.clear();
    std::string content = "2026-06-15T08:00,A,5,0,0,0\r\n";
    // Append > tailSize bytes of corrupt lines so tail scan finds 0 valid entries and triggers fallback seek(0)
    for (int i = 0; i < 40; i++) {
        content += "CORRUPT_LINE_PADDING_DATA_0123456789\r\n";
    }
    LittleFS.files[HISTORY_FILE] = content;
    history._lineCount = 1;

    // 1. Fail on 1st seek (initial tail seek)
    bool readErr = false;
    LittleFS.seekFailAfter = 0;
    history._populateCache(&readErr);
    LittleFS.seekFailAfter = -1;
    TEST_ASSERT_TRUE(readErr);

    // 2. Allow tail seek (1st seek), fail full-file fallback seek(0) (2nd seek)
    readErr = false;
    LittleFS.seekFailAfter = 1;
    history._populateCache(&readErr);
    LittleFS.seekFailAfter = -1;
    TEST_ASSERT_TRUE(readErr);

    // 3. Healthy seek succeeds and recovers the early valid entry via full-file fallback
    readErr = false;
    history._populateCache(&readErr);
    TEST_ASSERT_FALSE(readErr);
    TEST_ASSERT_EQUAL_UINT8(1, history._cacheCount);
    TEST_ASSERT_EQUAL_UINT8(15, history._cache[0].day);
}

static void test_history_rotation_backoff_preserves_pending_fifo_order(void) {
    // Seed HISTORY_FILE at capacity so rotation triggers
    history.clear();
    std::string content;
    content.reserve((size_t)HISTORY_MAX_ENTRIES * 32U);
    for (int i = 0; i < HISTORY_MAX_ENTRIES; i++) {
        char buf[40];
        snprintf(buf, sizeof(buf), "2026-05-%02dT%02d:%02d,A,5,0,0,0\r\n",
                 1 + (i / 1440), (i / 60) % 24, i % 60);
        content += buf;
    }
    LittleFS.files[HISTORY_FILE] = content;
    // Simulate earlier failed rotation that left E1 in HIST_PENDING_FILE and armed backoff
    LittleFS.files[HIST_PENDING_FILE] = "2026-06-01T08:00,A,8,0,0,0\r\n";
    history._lineCount = HISTORY_MAX_ENTRIES;
    history._rotFailAttempts = 2;
    history._lastRotFailMs = millis();

    // Record newer E2 during backoff: E1 must be replayed BEFORE E2 so E2 remains newest
    HistoryEntry e2 = { 2026, 6, 2, 9, 0, { 9, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e2);

    TEST_ASSERT_FALSE(LittleFS.exists(HIST_PENDING_FILE));
    HistoryEntry last2[2] = {};
    TEST_ASSERT_EQUAL_UINT8(2, history.readLast(2, last2));
    TEST_ASSERT_EQUAL_UINT8(1, last2[0].day);
    TEST_ASSERT_EQUAL_UINT8(8, last2[0].hour);
    TEST_ASSERT_EQUAL_UINT8(2, last2[1].day);
    TEST_ASSERT_EQUAL_UINT8(9, last2[1].hour);
}

static void test_history_read_tail_lines_fails_closed_on_seek_and_read_error(void) {
    history.clear();
    // Create a file larger than tailWindow (8 * 128 + 128 = 1152 B) so _readTailLines() calls seek()
    std::string content;
    for (int i = 0; i < 60; i++) {
        char buf[40];
        snprintf(buf, sizeof(buf), "2026-05-01T%02d:%02d,A,5,0,0,0\r\n", i / 60, i % 60);
        content += buf;
    }
    LittleFS.files[HISTORY_FILE] = content;
    // Pending file holds the exact last line already in HISTORY_FILE
    LittleFS.files[HIST_PENDING_FILE] = "2026-05-01T00:59,A,5,0,0,0\r\n";
    const size_t sizeBefore = LittleFS.files[HISTORY_FILE].size();

    // 1. Fail seek() inside _readTailLines() -> _replayPendingToHistory() must fail closed (no duplicate!)
    LittleFS.seekFailAfter = 0;
    File pf = LittleFS.open(HIST_PENDING_FILE, "r");
    TEST_ASSERT_TRUE((bool)pf);
    int replayed = -1;
    bool ok = history._replayPendingToHistory(pf, &replayed);
    pf.close();
    LittleFS.seekFailAfter = -1;
    TEST_ASSERT_FALSE(ok);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)sizeBefore, (uint32_t)LittleFS.files[HISTORY_FILE].size());

    // 2. Healthy seek succeeds and deduplicates the already-present entry
    pf = LittleFS.open(HIST_PENDING_FILE, "r");
    TEST_ASSERT_TRUE((bool)pf);
    bool alreadyPresent = false;
    ok = history._replayPendingToHistory(pf, &replayed, &alreadyPresent);
    pf.close();
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_TRUE(alreadyPresent);
    TEST_ASSERT_EQUAL_INT(0, replayed);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)sizeBefore, (uint32_t)LittleFS.files[HISTORY_FILE].size());
}

static void test_history_over_8_pending_dedup_no_loss_and_cap_enforcement(void) {
    // 1. [H3] >8 pending lines where ONLY the last line matches the history tail must NOT drop
    //    earlier distinct lines on boot replay.
    history.clear();
    LittleFS.files[HISTORY_FILE] = "2026-06-10T08:00,A,10,0,0,0\r\n";
    std::string pend;
    for (int d = 1; d <= 10; d++) {
        char buf[64];
        snprintf(buf, sizeof(buf), "2026-06-%02dT08:00,A,%d,0,0,0\r\n", d, d);
        pend.append(buf);
    }
    LittleFS.files[HIST_PENDING_FILE] = pend;

    history = History();
    TEST_ASSERT_TRUE(history.begin());
    TEST_ASSERT_FALSE(LittleFS.exists(HIST_PENDING_FILE));
    // All 9 earlier lines (days 1..9) must be preserved in /hist.csv
    const std::string& content = LittleFS.files[HISTORY_FILE];
    for (int d = 1; d <= 9; d++) {
        char needle[64];
        snprintf(needle, sizeof(needle), "2026-06-%02dT08:00,A,%d,0,0,0", d, d);
        TEST_ASSERT_TRUE(content.find(needle) != std::string::npos);
    }

    // 2. [H3] _resolvePendingSkip() enforces maxSkipCap even when totalValidPend > 8 and all lines match
    history.clear();
    LittleFS.files[HISTORY_FILE] = pend;
    LittleFS.files[HIST_PENDING_FILE] = pend;
    File pf = LittleFS.open(HIST_PENDING_FILE, "r");
    TEST_ASSERT_TRUE((bool)pf);
    char pendLines[8][HIST_CANON_BUF] = {};
    uint8_t pendCount = 0;
    uint16_t totalValid = 0;
    bool scanErr = false;
    history._scanPendingFile(pf, pendLines, pendCount, totalValid, scanErr);
    TEST_ASSERT_FALSE(scanErr);
    TEST_ASSERT_EQUAL_UINT16(10, totalValid);

    bool allPresent = false;
    bool readErr = false;
    uint16_t skip = history._resolvePendingSkip(
        pf, pendLines, pendCount, totalValid,
        /*keepLastCount=*/0, /*maxSkipCap=*/3, allPresent, readErr);
    pf.close();
    TEST_ASSERT_FALSE(readErr);
    TEST_ASSERT_FALSE(allPresent);
    TEST_ASSERT_LESS_OR_EQUAL_UINT16(3, skip);
}

static void test_history_async_scan_read_error_active_watering_defer_and_64bit_backoff(void) {
    // 1. [M3] Read failure during SCANNING aborts rotation cleanly and preserves original file
    history.clear();
    std::string fullFile;
    fullFile.reserve(HISTORY_MAX_ENTRIES * 32);
    for (int i = 0; i < HISTORY_MAX_ENTRIES; i++) {
        fullFile.append("2026-06-01T08:00,A,10,0,0,0\r\n");
    }
    LittleFS.files[HISTORY_FILE] = fullFile;
    history._lineCount = HISTORY_MAX_ENTRIES;

    HistoryEntry e1 = { 2026, 6, 2, 8, 0, { 12, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e1);
    TEST_ASSERT_EQUAL(History::RotState::SCANNING, history._rotState);

    LittleFS.readFail = true;
    history.update(); // SCANNING detects read error -> transitions to FINISHING with _rotWriteErr
    LittleFS.readFail = false;
    TEST_ASSERT_EQUAL(History::RotState::FINISHING, history._rotState);
    history.update(); // FINISHING aborts cleanly back to IDLE and falls back to appending e1
    TEST_ASSERT_EQUAL(History::RotState::IDLE, history._rotState);
    TEST_ASSERT_TRUE(LittleFS.exists(HISTORY_FILE));
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_tmp.csv"));
    TEST_ASSERT_EQUAL_UINT16(HISTORY_MAX_ENTRIES + 1, history.entryCount());

    // 2. [M3] Deferred rotation does NOT start while gState.watering.active == true
    history.clear();
    LittleFS.files[HISTORY_FILE] = fullFile;
    history._lineCount = HISTORY_MAX_ENTRIES;
    history._lastRotFailMs = 0;
    // Queue a deferred entry while busy, then become idle with watering active
    history._deferredQueue[0] = e1;
    history._deferredRequireRtc[0] = false;
    history._defHead = 1;
    history._defTail = 0;
    gState.watering.active = true;
    history.update();
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_NOT_EQUAL(history._defHead, history._defTail);

    // Once watering finishes, deferred entry drains and starts async rotation
    gState.watering.active = false;
    history.update();
    TEST_ASSERT_TRUE(history.isRotating());
    TEST_ASSERT_EQUAL(History::RotState::SCANNING, history._rotState);
    TEST_ASSERT_EQUAL_UINT8(history._defHead, history._defTail);

    // Finish rotation cleanly
    int guard = 200;
    while (history.isRotating() && guard-- > 0) {
        history.update();
    }
    TEST_ASSERT_FALSE(history.isRotating());

    // 3. [M4] 64-bit _lastRotFailMs stays wrap-safe across 49.7-day millis() rollover
    history.clear();
    LittleFS.files[HISTORY_FILE] = fullFile;
    history._lineCount = HISTORY_MAX_ENTRIES;
    setMockMillis(0xFFFFF000UL);
    (void)getUptimeMs(); // sync monotonic accumulator before rollover

    LittleFS.openFailPath = HISTORY_FILE; // force immediate rotation open failure
    history.record(e1);
    LittleFS.openFailPath.clear();
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_GREATER_THAN_UINT64(0ULL, history._lastRotFailMs);

    // Wrap millis() by +10 s (now ~0x1710): still inside 60 s backoff -> must NOT start rotation
    advanceMockMillis(10000UL);
    HistoryEntry e2 = { 2026, 6, 3, 8, 0, { 11, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e2);
    TEST_ASSERT_FALSE(history.isRotating());

    // Advance another 55 s (total 65 s past failure): backoff expires -> rotation starts
    advanceMockMillis(55000UL);
    HistoryEntry e3 = { 2026, 6, 4, 8, 0, { 9, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e3);
    TEST_ASSERT_TRUE(history.isRotating());
    guard = 200;
    while (history.isRotating() && guard-- > 0) {
        history.update();
    }
    TEST_ASSERT_FALSE(history.isRotating());
}

static void test_history_wdt_resume_fail_tail_fallback_and_fault_paths(void) {
    // 1. ScopedWdtExtend restore failure sets isWdtHealthy(false) and logs TXT_LOG_WDT_RESUME_FAIL
    history.clear();
    LittleFS.files[HISTORY_FILE] = "2026-06-01T08:00,A,10,0,0,0\r\n";
    _mock_wdt_reconfigure_fail_after = 1; // extend succeeds (call 0), restore fails (call 1)
    LittleFS.removeFail = true;
    Serial.reset();
    (void)history.clear(true); // invokes _formatAndRemount() -> ScopedWdtExtend
    LittleFS.removeFail = false;
    _mock_wdt_reconfigure_fail_after = -1;
    TEST_ASSERT_FALSE(isWdtHealthy());
#if LOG_LEVEL >= LVL_ERROR
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_WDT_RESUME_FAIL) != std::string::npos);
#endif
    esp_task_wdt_config_t restoreCfg = { (uint32_t)WDT_TIMEOUT_S * 1000UL, (1 << 0), true };
    TEST_ASSERT_EQUAL(0, esp_task_wdt_reconfigure(&restoreCfg));
    setWdtHealthy(true);

    // 2. _readTailLines() falls back to full-file scan past >1152 B of corrupt tail
    history.clear();
    std::string tailCorrupt = "2026-06-01T08:00,A,10,0,0,0\r\n";
    for (int i = 0; i < 260; i++) {
        tailCorrupt.append("CORRUPT!\r\n"); // ~2600 B > tailWindow
    }
    LittleFS.files[HISTORY_FILE] = tailCorrupt;
    char tailOut[8][HIST_CANON_BUF] = {};
    bool readErr = true;
    uint8_t tailCount = history._readTailLines(tailOut, 8, &readErr);
    TEST_ASSERT_FALSE(readErr);
    TEST_ASSERT_EQUAL_UINT8(1, tailCount);
    TEST_ASSERT_EQUAL_STRING("2026-06-01T08:00,A,10,0,0,0", tailOut[0]);

    // 3. fallbackAppend() journals newLine into /hist_pend.txt when HISTORY_FILE open fails
    history.clear();
    std::string fullFile;
    fullFile.reserve(HISTORY_MAX_ENTRIES * 30);
    for (int i = 0; i < HISTORY_MAX_ENTRIES; i++) {
        fullFile.append("2026-06-01T08:00,A,10,0,0,0\r\n");
    }
    LittleFS.files[HISTORY_FILE] = fullFile;
    history._lineCount = HISTORY_MAX_ENTRIES;
    history._lastRotFailMs = 0;
    history._rotFailAttempts = 0;
    LittleFS.openFailPath = HISTORY_FILE;
    HistoryEntry e1 = { 2026, 6, 2, 9, 0, { 7, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    Serial.reset();
    history.record(e1);
    LittleFS.openFailPath.clear();
    TEST_ASSERT_EQUAL_UINT16(HISTORY_MAX_ENTRIES, history.entryCount());
    TEST_ASSERT_TRUE(LittleFS.exists(HIST_PENDING_FILE));
    TEST_ASSERT_TRUE(LittleFS.files[HIST_PENDING_FILE].find("2026-06-02T09:00,M,7,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_FILE_ERR) == std::string::npos);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_ROT_OPEN_FAIL) != std::string::npos);
#endif

    // 4. flushDeferredBeforeReboot() logs TXT_LOG_HIST_FILE_ERR on pending append failure
    // (a) Active rotation with in-RAM-only pending line
    history.clear();
    history._rotState = History::RotState::SCANNING;
    history._rotPendingInFile = false;
    strlcpy(history._rotPendingLine, "2026-06-03T07:00,A,5,0,0,0", sizeof(history._rotPendingLine));
    LittleFS.writeFail = true;
    Serial.reset();
    history.flushDeferredBeforeReboot();
    LittleFS.writeFail = false;
#if LOG_LEVEL >= LVL_ERROR
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_FILE_ERR) != std::string::npos);
#endif

    // (b) Deferred RAM queue entry failing pending append
    history._deferredQueue[0] = e1;
    history._deferredRequireRtc[0] = false;
    history._defHead = 1;
    history._defTail = 0;
    history._lineCount = HISTORY_MAX_ENTRIES; // bypass direct HISTORY_FILE drain
    LittleFS.writeFail = true;
    Serial.reset();
    history.flushDeferredBeforeReboot();
    LittleFS.writeFail = false;
#if LOG_LEVEL >= LVL_ERROR
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_FILE_ERR) != std::string::npos);
#endif
}

static void test_history_sync_record_replays_pending_fifo_and_handles_replay_fail(void) {
    // 1. Surviving /hist_pend.txt below HISTORY_MAX_ENTRIES must be replayed BEFORE appending new entry
    history.clear();
    gState.rtc_valid = true;
    HistoryEntry e0 = { 2026, 6, 1, 7, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e0);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    // Simulate surviving pending entry left behind after a failed boot replay or clear(false)
    LittleFS.files[HIST_PENDING_FILE] = "2026-06-02T07:00,A,6,0,0,0\r\n";

    HistoryEntry e2 = { 2026, 6, 3, 7, 0, { 7, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e2);

    TEST_ASSERT_FALSE(LittleFS.exists(HIST_PENDING_FILE));
    TEST_ASSERT_EQUAL_UINT16(3, history.entryCount());
    HistoryEntry last[3] = {};
    TEST_ASSERT_EQUAL_UINT8(3, history.readLast(3, last));
    // Verify strict FIFO chronological order: e0 (Jun 1) -> pending (Jun 2) -> e2 (Jun 3)
    TEST_ASSERT_EQUAL_UINT8(1, last[0].day);
    TEST_ASSERT_EQUAL_UINT8(2, last[1].day);
    TEST_ASSERT_EQUAL_UINT8(3, last[2].day);
    const size_t pos1 = LittleFS.files[HISTORY_FILE].find("2026-06-01T07:00,A,5,0,0,0");
    const size_t pos2 = LittleFS.files[HISTORY_FILE].find("2026-06-02T07:00,A,6,0,0,0");
    const size_t pos3 = LittleFS.files[HISTORY_FILE].find("2026-06-03T07:00,M,7,0,0,0");
    TEST_ASSERT_TRUE(pos1 != std::string::npos && pos2 != std::string::npos && pos3 != std::string::npos);
    TEST_ASSERT_TRUE(pos1 < pos2 && pos2 < pos3);

    // 2. If HISTORY_FILE is transiently unreadable/unwritable during pending replay, new entry is
    //    journaled behind the older pending line to preserve FIFO order instead of being lost/reordered.
    LittleFS.files[HIST_PENDING_FILE] = "2026-06-04T07:00,A,8,0,0,0\r\n";
    LittleFS.openFailPath = HISTORY_FILE;
    HistoryEntry e4 = { 2026, 6, 5, 7, 0, { 9, 0, 0, 0 }, WaterTrigger::CUSTOM, 0 };
    Serial.reset();
    history.record(e4);
    LittleFS.openFailPath.clear();
    TEST_ASSERT_TRUE(LittleFS.exists(HIST_PENDING_FILE));
    const size_t p4 = LittleFS.files[HIST_PENDING_FILE].find("2026-06-04T07:00,A,8,0,0,0");
    const size_t p5 = LittleFS.files[HIST_PENDING_FILE].find("2026-06-05T07:00,C,9,0,0,0");
    TEST_ASSERT_TRUE(p4 != std::string::npos && p5 != std::string::npos && p4 < p5);

    // Once HISTORY_FILE recovers, next record replays both pending entries before appending e5
    HistoryEntry e5 = { 2026, 6, 6, 7, 0, { 4, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e5);
    TEST_ASSERT_FALSE(LittleFS.exists(HIST_PENDING_FILE));
    TEST_ASSERT_EQUAL_UINT16(6, history.entryCount());
    TEST_ASSERT_EQUAL_UINT8(3, history.readLast(3, last));
    TEST_ASSERT_EQUAL_UINT8(4, last[0].day);
    TEST_ASSERT_EQUAL_UINT8(5, last[1].day);
    TEST_ASSERT_EQUAL_UINT8(6, last[2].day);

    // 3. When replaying /hist_pend.txt pushes _lineCount to HISTORY_MAX_ENTRIES, the new record
    //    seamlessly enters async rotation rather than appending past capacity synchronously.
    history.clear();
    std::string almostFull;
    almostFull.reserve((HISTORY_MAX_ENTRIES - 1) * 30);
    for (int i = 0; i < HISTORY_MAX_ENTRIES - 1; i++) {
        almostFull.append("2026-06-01T07:00,A,5,0,0,0\r\n");
    }
    LittleFS.files[HISTORY_FILE] = almostFull;
    history._lineCount = HISTORY_MAX_ENTRIES - 1;
    LittleFS.files[HIST_PENDING_FILE] = "2026-06-07T07:00,A,5,0,0,0\r\n";
    HistoryEntry eCap = { 2026, 6, 8, 7, 0, { 6, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(eCap);
    TEST_ASSERT_TRUE(history.isRotating());
    int guard = 0;
    while (history.isRotating() && guard++ < 5000) {
        history.update();
    }
    TEST_ASSERT_FALSE(history.isRotating());
    TEST_ASSERT_FALSE(LittleFS.exists(HIST_PENDING_FILE));
    TEST_ASSERT_EQUAL_UINT8(2, history.readLast(2, last));
    TEST_ASSERT_EQUAL_UINT8(7, last[0].day);
    TEST_ASSERT_EQUAL_UINT8(8, last[1].day);
}

static void test_history_format_after_end_explicit_label_and_export_replays_pending(void) {
    // 1. MockLittleFS mirrors Arduino-ESP32 Core 3.x: LittleFS.format() fails after LittleFS.end()
    //    because partitionLabel_ is cleared, whereas History::clear(true) formats via explicit label.
    gState.rtc_valid = true;
    HistoryEntry e1 = { 2026, 6, 15, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e1);
    TEST_ASSERT_TRUE(LittleFS.exists(HISTORY_FILE));

    LittleFS.end();
    TEST_ASSERT_FALSE(LittleFS.format()); // partitionLabel_ cleared by end()
    history._ready = false;
    TEST_ASSERT_TRUE(history.clear(true, false));
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_FALSE(LittleFS.exists(HISTORY_FILE));

    // 2. startExport() replays surviving /hist_pend.txt entries into /history.csv before streaming,
    //    even when /history.csv was empty (_lineCount == 0).
    LittleFS.files[HIST_PENDING_FILE] = "2026-06-15T09:15,M,6,0,0,0\r\n";
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    Serial.reset();
    TEST_ASSERT_TRUE(history.startExport(true));
    TEST_ASSERT_FALSE(LittleFS.exists(HIST_PENDING_FILE));
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    int guard = 0;
    while (history.isExporting() && guard++ < 500) {
        history.update();
    }
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_EQUAL_UINT16(1, history.exportSent());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-06-15T09:15,M,6,0,0,0") != std::string::npos);
}

static void test_history_index_invalid_prevents_hblob_poison_and_double_fault_journals_pending(void) {
    // 1. Transient disk read error during _rebuildIndexFromDisk() marks _indexValid=false
    //    so a subsequent record() never persists a truncated (partialCount, fullFileSize) hblob,
    //    and self-heals once LittleFS reads recover.
    gState.rtc_valid = true;
    for (int d = 1; d <= 5; d++) {
        HistoryEntry e = { 2026, 6, (uint8_t)d, 8, 0, { (uint8_t)d, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
        history.record(e);
    }
    TEST_ASSERT_EQUAL_UINT16(5, history.entryCount());

    LittleFS.readFail = true;
    TEST_ASSERT_FALSE(history._rebuildIndexFromDisk(true));
    TEST_ASSERT_FALSE(history._indexValid);
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());

    // Record while read still fails: append succeeds, but hblob MUST NOT be poisoned with count=1!
    HistoryEntry e6 = { 2026, 6, 6, 8, 0, { 6, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e6);
    LittleFS.readFail = false;

    HistoryEntry nvsCache[HISTORY_DISPLAY] = {};
    uint16_t nvsCount = 0;
    uint32_t nvsSize = 0;
    TEST_ASSERT_TRUE(storage.loadHistoryCache(nvsCache, sizeof(nvsCache), nvsCount, &nvsSize));
    TEST_ASSERT_EQUAL_UINT16(5, nvsCount); // still the pre-fault hblob, NOT poisoned count=1!

    // Next record self-heals _indexValid and updates hblob to the true count (7)
    HistoryEntry e7 = { 2026, 6, 7, 8, 0, { 7, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e7);
    TEST_ASSERT_TRUE(history._indexValid);
    TEST_ASSERT_EQUAL_UINT16(7, history.entryCount());
    TEST_ASSERT_TRUE(storage.loadHistoryCache(nvsCache, sizeof(nvsCache), nvsCount, &nvsSize));
    TEST_ASSERT_EQUAL_UINT16(7, nvsCount);

    // 2. Partial NVS cache (1 entry when _lineCount == 7) is rejected on boot and rebuilt cleanly
    HistoryEntry partialCache[HISTORY_DISPLAY] = {};
    partialCache[0] = e7;
    storage.saveHistoryCache(partialCache, sizeof(partialCache), 7, nvsSize);
    history = History();
    TEST_ASSERT_TRUE(history.begin());
    TEST_ASSERT_EQUAL_UINT16(7, history.entryCount());
    HistoryEntry last3[HISTORY_DISPLAY] = {};
    TEST_ASSERT_EQUAL_UINT8(HISTORY_DISPLAY, history.readLast(HISTORY_DISPLAY, last3));
    TEST_ASSERT_EQUAL_UINT8(5, last3[0].day);
    TEST_ASSERT_EQUAL_UINT8(6, last3[1].day);
    TEST_ASSERT_EQUAL_UINT8(7, last3[2].day);

    // 3. Double-fault in _stepRotationFinish() (_rotPendingInFile == false, rename fails,
    //    and _appendCsvLine to HISTORY_FILE fails) journals _rotPendingLine to HIST_PENDING_FILE.
    history.clear();
    std::string fullCsv;
    fullCsv.reserve(HISTORY_MAX_ENTRIES * 30);
    for (int i = 0; i < HISTORY_MAX_ENTRIES; i++) {
        fullCsv.append("2026-06-01T07:00,A,5,0,0,0\r\n");
    }
    LittleFS.files[HISTORY_FILE] = fullCsv;
    history._rebuildIndexFromDisk(true);
    TEST_ASSERT_EQUAL_UINT16(HISTORY_MAX_ENTRIES, history.entryCount());

    // Fail opening HIST_PENDING_FILE at rotation start so _rotPendingInFile == false
    LittleFS.openFailPath = HIST_PENDING_FILE;
    HistoryEntry eRot = { 2026, 6, 20, 9, 30, { 9, 0, 0, 0 }, WaterTrigger::CUSTOM, 0 };
    history.record(eRot);
    LittleFS.openFailPath.clear();
    TEST_ASSERT_TRUE(history.isRotating());
    TEST_ASSERT_FALSE(history._rotPendingInFile);

    // Step until FINISHING, then fail rename AND fail opening HISTORY_FILE for fallback append
    int guard = 0;
    while (history._rotState != History::RotState::FINISHING && guard++ < 5000) {
        history.update();
    }
    LittleFS.renameFail = true;
    LittleFS.openFailPath = HISTORY_FILE;
    history.update();
    LittleFS.renameFail = false;
    LittleFS.openFailPath.clear();

    // _rotPendingLine must have been journaled to HIST_PENDING_FILE instead of dropped
    TEST_ASSERT_TRUE(LittleFS.exists(HIST_PENDING_FILE));
    TEST_ASSERT_TRUE(LittleFS.files[HIST_PENDING_FILE].find("2026-06-20T09:30,C,9,0,0,0") != std::string::npos);

    // 4. Deferred factory-reset wipe in History::begin() preserves post-reset _savePending in Storage
    TEST_ASSERT_TRUE(storage.beginFactoryReset());
    storage._savePending = true;
    history = History();
    TEST_ASSERT_TRUE(history.begin());
    TEST_ASSERT_TRUE(storage._savePending);
    storage._resetRamMetadata();
}

};

int main(void) {
    UNITY_BEGIN();
    RUN_UT(test_history_entry_to_line_format);
    RUN_UT(test_history_line_to_entry_valid);
    RUN_UT(test_history_line_to_entry_rejects_corrupted);
    RUN_UT(test_history_record_and_read_last);
    RUN_UT(test_history_rotation_triggered_at_capacity);
    RUN_UT(test_history_rejects_missing_columns);
    RUN_UT(test_history_cache_fifo_eviction);
    RUN_UT(test_history_deferred_queue_when_busy);
    RUN_UT(test_history_export_stream);
    RUN_UT(test_history_guarded_format_on_mount_failure);
    RUN_UT(test_history_line_to_entry_negative_and_overflow_bounds);
    RUN_UT(test_history_rotation_write_failure_preserves_original_file);
    RUN_UT(test_history_corrupted_nvs_cache_rebuilds_from_fs);
    RUN_UT(test_history_begin_detects_truncated_file_via_filesize);
    RUN_UT(test_history_pending_record_persisted_and_replayed_across_rotation);
    RUN_UT(test_history_rejects_test_trigger_and_long_corrupt_line);
    RUN_UT(test_history_rotation_double_fail_export_suppression_and_guards);
    RUN_UT(test_history_rotation_read_failure_preserves_original_file);
    RUN_UT(test_history_periodic_remount_and_force_repair);
    RUN_UT(test_history_remount_watering_guard_and_clear_edge_cases);
    RUN_UT(test_history_buffered_filesize_partial_writes_rotation_tail_and_strict_csv);
    RUN_UT(test_history_partial_write_isolation_pending_dedup_corrupt_settle_export_overflow_and_tail_fallback);
    RUN_UT(test_history_clear_failure_preserves_pending_and_calendar_validation);
    RUN_UT(test_history_rotation_finishing_pending_read_failure_preserves_entries);
    RUN_UT(test_history_corrupt_rotation_preserves_valid_and_multi_pending_dedup);
    RUN_UT(test_history_export_backpressure_fallback_revision_and_reboot_pending_flush);
    RUN_UT(test_history_finishing_partial_pend_read_err_reboot_close_and_count_clamp);
    RUN_UT(test_history_export_stall_timeout_recovers_logs_and_deferred_queue);
    RUN_UT(test_history_clear_force_guard_during_watering_wdt_balance_and_chunk_yield);
    RUN_UT(test_history_rotation_dedups_prior_pending_and_footer_backpressure);
    RUN_UT(test_history_clear_partial_unlink_resyncs_cache_and_persist_nvs_opt);
    RUN_UT(test_history_pending_buffered_enospc_and_populate_cache_zeroing);
    RUN_UT(test_history_rotation_preserves_duplicate_newline_in_merge_and_fallback);
    RUN_UT(test_history_reboot_flush_reclaims_tmp_before_journaling_and_skips_doomed_rotation);
    RUN_UT(test_history_over_8_pending_dedup_corrupt_cache_resync_canonical_export_and_rot_backoff);
    RUN_UT(test_history_force_clear_unready_still_wipes_mountable_fs_and_fail_closed_nvs);
    RUN_UT(test_history_mounted_format_nvs_clear_early_rot_backoff_and_valid_line_count);
    RUN_UT(test_history_rebuild_read_error_does_not_poison_nvs_hblob);
    RUN_UT(test_history_p2_pending_truncate_fallback_and_large_partial_replay_dedup);
    RUN_UT(test_history_clear_out_wiped_backoff_and_pending_reset_enforcement);
    RUN_UT(test_history_flush_deferred_before_reboot_resets_export_suppression_counters);
    RUN_UT(test_history_populate_cache_reports_seek_failure);
    RUN_UT(test_history_rotation_backoff_preserves_pending_fifo_order);
    RUN_UT(test_history_read_tail_lines_fails_closed_on_seek_and_read_error);
    RUN_UT(test_history_over_8_pending_dedup_no_loss_and_cap_enforcement);
    RUN_UT(test_history_async_scan_read_error_active_watering_defer_and_64bit_backoff);
    RUN_UT(test_history_wdt_resume_fail_tail_fallback_and_fault_paths);
    RUN_UT(test_history_sync_record_replays_pending_fifo_and_handles_replay_fail);
    RUN_UT(test_history_format_after_end_explicit_label_and_export_replays_pending);
    RUN_UT(test_history_index_invalid_prevents_hblob_poison_and_double_fault_journals_pending);
    return UNITY_END();
}
