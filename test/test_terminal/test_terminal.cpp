#define HAS_TERMINAL_AWARE_LOG 1
#include <unity.h>
#include "TestCommon.h"
#include "../../test/mocks/TestCommon.cpp"
#include "../../src/AppState.cpp"
#include "../../src/Storage.cpp"
#include "RTClock.h"
#include "History.h"
#include "Terminal.h"
#include "../../src/RTClock.cpp"
#include "../../src/History.cpp"
#include "../../src/WateringController.cpp"
#include "../../src/Scheduler.cpp"

// 1. Include src/UI.h renamed so its #pragma once triggers
#define UI RealUI
#include "UI.h"
#undef UI

// 2. Define lightweight mock UI matching the methods Terminal needs
static bool _ui_went_idle = false;
static bool _ui_in_setup = false;
static bool _ui_synced_setup = false;
static bool _ui_refreshed_clock = false;
static bool _ui_refreshed_zones = false;
static bool _ui_disp_fault = false;
class UI {
public:
    void goIdle() { _ui_went_idle = true; }
    bool inSetup() const { return _ui_in_setup; }
    bool hasDisplayBusFault() const { return _ui_disp_fault; }
    void syncSetupState() {
        _ui_synced_setup = true;
        if (gState.setup_done) {
            _ui_in_setup = false;
            goIdle();
        } else {
            _ui_in_setup = true;
        }
    }
    void refreshClockEditors() { _ui_refreshed_clock = true; }
    void refreshZoneNames() { _ui_refreshed_zones = true; }
};
UI ui;

#include "../../src/Terminal.cpp"

void setUp(void) {
    resetAllTestMocks();
    _ui_went_idle = false;
    _ui_in_setup = false;
    _ui_synced_setup = false;
    _ui_refreshed_clock = false;
    _ui_refreshed_zones = false;
    _ui_disp_fault = false;
    rtclock = RTClock();
    mockRtc.resetMock();
    storage = Storage();
    history = History();
    wateringCtrl = WateringController();
    scheduler = Scheduler();
    terminal = Terminal();
    terminal.begin();
    storage.begin();
    history.begin();
    wateringCtrl.begin();
    gState.rtc_valid = true;
    Serial.reset();
}

void tearDown(void) {
    wateringCtrl.stop();
    TEST_ASSERT_EQUAL_UINT32(0, _mock_wdt_reset_while_paused);
    TEST_ASSERT_FALSE(_mock_wdt_paused);
    if (!history.isExporting() && !history.isRotating()) {
        TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)LittleFS.openFileCount);
    }
}

struct UnitTestAccess {
static void test_terminal_help_command(void) {
    Serial.feedInput("help\r\n");
    terminal.update();

    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WELCOME_HDR) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("TERMINAL SERVICE") == std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("SERVICO TERMINAL") == std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("TERMINAL COMMANDS") != std::string::npos ||
                     Serial.outputBuffer.find("COMANDOS TERMINAL") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("help") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("status") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("set_time") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("stop") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.size() >= 4 &&
                     Serial.outputBuffer.substr(Serial.outputBuffer.size() - 4) == "\r\n\r\n");
}

static void test_terminal_status_command(void) {
    gState.mode = AppMode::MEDIO;
    gState.now = { 2026, 6, 15, 10, 0, 0, 1, 1781500000UL };

    Serial.feedInput("STATUS\r\n");
    terminal.update();

    TEST_ASSERT_TRUE(Serial.outputBuffer.find("STATUS") != std::string::npos ||
                     Serial.outputBuffer.find("ESTADO") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.size() >= 4 &&
                     Serial.outputBuffer.substr(Serial.outputBuffer.size() - 4) == "\r\n\r\n");
}

static void test_terminal_set_time_command(void) {
    Serial.feedInput("set_time 2026-07-20 15:45:00\r\n");
    terminal.update();

    TEST_ASSERT_EQUAL_UINT16(2026, gState.now.year);
    TEST_ASSERT_EQUAL_UINT8(7, gState.now.month);
    TEST_ASSERT_EQUAL_UINT8(20, gState.now.day);
    TEST_ASSERT_EQUAL_UINT8(15, gState.now.hour);
    TEST_ASSERT_EQUAL_UINT8(45, gState.now.min);
    TEST_ASSERT_TRUE(gState.rtc_valid);
}

static void test_terminal_clear_history_confirmation_flow(void) {
    // Clearing when already empty reports empty immediately without prompting or failing
    history.clear();
    Serial.reset();
    Serial.feedInput("clear_history\r\n");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._pendingClearHistory);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_HIST_EMPTY) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WIPE_FAIL) == std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_NOT_READY) == std::string::npos);

    HistoryEntry e = { 2026, 6, 1, 8, 0, { 10, 10, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    Serial.feedInput("clear_history\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(terminal._pendingClearHistory);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    Serial.feedInput("y\r\n");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._pendingClearHistory);
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_TRUE(_ui_went_idle);
}

static void test_terminal_clear_history_cancellation(void) {
    HistoryEntry e = { 2026, 6, 1, 8, 0, { 10, 10, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e);

    Serial.feedInput("clear_history\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(terminal._pendingClearHistory);

    Serial.feedInput("n\r\n");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._pendingClearHistory);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
}

static void test_terminal_ansi_arrow_keys_filtered(void) {
    Serial.feedInput("s\033[Atatus\r\n");
    terminal.update();

    TEST_ASSERT_TRUE(Serial.outputBuffer.find("STATUS") != std::string::npos ||
                     Serial.outputBuffer.find("ESTADO") != std::string::npos);
}

static void test_terminal_buffer_overflow_protection(void) {
    std::string longInput(270, 'x');
    longInput += "\r\n";
    Serial.feedInput(longInput);

    // Terminal reads in 64-byte chunks per update to prevent CPU hogging
    while (Serial.available() > 0) {
        terminal.update();
    }

    TEST_ASSERT_EQUAL_UINT16(0, terminal._bufLen);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("Error") != std::string::npos ||
                     Serial.outputBuffer.find("Erro") != std::string::npos ||
                     Serial.outputBuffer.find("overflow") != std::string::npos ||
                     Serial.outputBuffer.find("too long") != std::string::npos ||
                     Serial.outputBuffer.find("demasiado longo") != std::string::npos);
}

static void test_terminal_reboot_command(void) {
    Serial.feedInput("reboot\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
}

static void test_terminal_i2c_scan_command(void) {
    Wire.detectedAddresses.push_back(0x27);
    Wire.detectedAddresses.push_back(0x68);

    Serial.feedInput("i2c_scan\r\n");
    terminal.update();

    TEST_ASSERT_TRUE(Serial.outputBuffer.find("0x27") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("0x68") != std::string::npos);
}

static void test_terminal_export_and_import_config_commands(void) {
    Serial.reset();
    _ui_went_idle = false;
    _ui_in_setup = false;
    _ui_synced_setup = false;
    _ui_refreshed_clock = false;

    gState.setup_done = true;
    // Export config
    Serial.feedInput("export_config\r\n");
    terminal.update();

    // Verify hex output present
    char validHex[sizeof(AppConfigBlob) * 2 + 1];
    storage.exportConfigHex(validHex, sizeof(validHex));
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(validHex) != std::string::npos);

    // Import valid config
    gState.setup_done = false;
    Serial.reset();
    std::string importCmd = std::string("import_config ") + validHex + "\r\n";
    Serial.feedInput(importCmd);
    while (Serial.available() > 0) {
        terminal.update();
    }
    TEST_ASSERT_TRUE(_ui_went_idle);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_IMP_OK) != std::string::npos);

    // Import missing argument
    Serial.reset();
    Serial.feedInput("import_config\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_IMP_FMT) != std::string::npos);

    // Import invalid blob
    Serial.reset();
    Serial.feedInput("import_config 123456\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_IMP_BLOB) != std::string::npos);
}

static void test_terminal_export_history_command(void) {
    history.clear();
    Serial.reset();

    // Export when empty
    Serial.feedInput("export_history\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_HIST_EMPTY) != std::string::npos);

    // Export with record
    HistoryEntry e = { 2026, 6, 1, 8, 0, { 10, 10, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e);

    Serial.reset();
    Serial.feedInput("export_history\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_START_EXPORT) != std::string::npos);

    int safety = 100;
    while (history.isExporting() && safety-- > 0) {
        history.update();
    }
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-06-01T08:00,A,10,10,0,0") != std::string::npos);
}

static void test_terminal_unknown_and_case_insensitive_commands(void) {
    Serial.reset();

    // Unknown command
    Serial.feedInput("UNKNOWN_FOOBAR\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("UNKNOWN_FOOBAR") != std::string::npos);

    // Case insensitivity with whitespace: "  HeLp  \r\n"
    Serial.reset();
    Serial.feedInput("  HeLp  \r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("status") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("set_time") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("stop") != std::string::npos);

    // Blank line (only CRLF)
    Serial.reset();
    Serial.feedInput("\r\n");
    terminal.update();
    // Must not crash
}

static void test_terminal_stop_command(void) {
    Serial.reset();
    Serial.feedInput("stop\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("No") != std::string::npos ||
                     Serial.outputBuffer.find("Nenhuma") != std::string::npos);

    wateringCtrl.begin();
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 10;
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(gState.watering.active);

    Serial.reset();
    Serial.feedInput("stop\r\n");
    terminal.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_FALSE(gState.watering.active);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("stopped") != std::string::npos ||
                     Serial.outputBuffer.find("parada") != std::string::npos);
}

static void test_terminal_set_time_rejects_trailing_garbage_and_plus_sign(void) {
    rtclock = RTClock();
    mockRtc.resetMock();
    gState.rtc_valid = false;

    // 1. Trailing garbage after valid timestamp
    Serial.reset();
    Serial.feedInput("set_time 2026-07-20 15:45:00PM\r\n");
    terminal.update();
    TEST_ASSERT_FALSE(gState.rtc_valid);

    // 2. Leading '+' sign in numeric token
    Serial.reset();
    Serial.feedInput("set_time +2026-07-20 15:45:00\r\n");
    terminal.update();
    TEST_ASSERT_FALSE(gState.rtc_valid);

    // 3. 5-digit year overflow
    Serial.reset();
    Serial.feedInput("set_time 20260-07-20 15:45:00\r\n");
    terminal.update();
    TEST_ASSERT_FALSE(gState.rtc_valid);
}

static void test_terminal_status_truthful_when_rtc_invalid(void) {
    gState.rtc_valid = false;
    gState.mode = AppMode::MEDIO;
    gState.suspended = true;
    gState.suspended_until = 1781510000UL;
    gState.next_hour = 8;
    gState.next_min = 0;

    // 1. Suspended without valid RTC -> prints SUSP_NO_RTC instead of bogus million-hour countdown
    Serial.reset();
    Serial.feedInput("status\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_SUSP_NO_RTC) != std::string::npos);

    // 2. Active mode without valid RTC (not suspended) -> prints AWAIT_RTC instead of active schedule
    gState.suspended = false;
    gState.suspended_until = 0;
    Serial.reset();
    Serial.feedInput("status\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_AWAIT_RTC) != std::string::npos);
}

static void test_terminal_reboot_deenergizes_active_relays_preserving_recovery(void) {
    wateringCtrl.begin();
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 10;
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(60);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));

    Serial.reset();
    Serial.feedInput("reboot\r\n");
    terminal.update();

    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));

    RecoveryState rs = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rs));
    TEST_ASSERT_TRUE(rs.active);
}

static void test_terminal_pending_clear_expires_and_ctrl_c_clears_overflow(void) {
    HistoryEntry e = { 2026, 6, 1, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    Serial.reset();
    Serial.feedInput("clear_history\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(terminal._pendingClearHistory);

    // Advance >= IDLE_TIMEOUT_MS (30s) then send 'y' -> must expire before processing 'y'
    advanceMockMillis(IDLE_TIMEOUT_MS + 10);
    Serial.reset();
    Serial.feedInput("y\r\n");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._pendingClearHistory);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WIPE_EXPIRED) != std::string::npos);

    // Trigger buffer overflow, then recover immediately with Ctrl+C (0x03) without Enter
    Serial.reset();
    std::string tooLong(270, 'x');
    Serial.feedInput(tooLong);
    while (Serial.available() > 0) {
        terminal.update();
    }
    TEST_ASSERT_TRUE(terminal._ignore_rest);

    Serial.reset();
    Serial.feedInput("\x03help\r\n");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._ignore_rest);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("status") != std::string::npos);
}

static void test_terminal_import_active_guard_setup_sync_and_set_time_strict(void) {
    // 1. Export a setup_done=false config, then import while inSetup is true
    gState.setup_done = false;
    char hexSetupFalse[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(hexSetupFalse, sizeof(hexSetupFalse));

    gState.setup_done = true;
    char hexSetupTrue[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(hexSetupTrue, sizeof(hexSetupTrue));

    // Active watering blocks CLI import_config
    wateringCtrl.begin();
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 5;
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    TEST_ASSERT_TRUE(gState.watering.active);

    Serial.reset();
    std::string cmd = std::string("import_config ") + hexSetupTrue + "\r\n";
    Serial.feedInput(cmd);
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_IMP_ACTIVE) != std::string::npos);
    wateringCtrl.stop();

    // Importing valid config calls syncSetupState() and leaves setup if setup_done==true
    _ui_in_setup = true;
    _ui_synced_setup = false;
    _ui_went_idle = false;
    Serial.reset();
    Serial.feedInput(cmd);
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_TRUE(_ui_synced_setup);
    TEST_ASSERT_FALSE(_ui_in_setup);
    TEST_ASSERT_TRUE(_ui_went_idle);

    // clear_history while _ui_in_setup == true must NOT kick UI to goIdle()
    HistoryEntry setupEntry = { 2026, 6, 15, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(setupEntry);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    _ui_in_setup = true;
    _ui_went_idle = false;
    Serial.feedInput("clear_history\r\ny\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_FALSE(_ui_went_idle);

    // Strict set_time rejects internal spaces and calls refreshClockEditors() on success
    _ui_refreshed_clock = false;
    gState.rtc_valid = false;
    Serial.reset();
    Serial.feedInput("set_time 2026- 7-20 15:45:00\r\n");
    terminal.update();
    TEST_ASSERT_FALSE(gState.rtc_valid);
    TEST_ASSERT_FALSE(_ui_refreshed_clock);

    Serial.reset();
    Serial.feedInput("set_time 2026-07-20 15:45:00\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_TRUE(_ui_refreshed_clock);
}

static void test_terminal_midline_batch_coalesces_tail_redraw(void) {
    Serial.reset();
    // Feed "ab", move cursor Left twice to index 0, then insert "XYZ" in one batch
    Serial.feedInput("ab\033[D\033[DXYZ");
    terminal.update();

    TEST_ASSERT_EQUAL_UINT16(5, terminal._bufLen);
    terminal._buffer[terminal._bufLen] = '\0';
    TEST_ASSERT_EQUAL_STRING("XYZab", terminal._buffer);

    // Count erase-to-EOL "\033[K" occurrences -> must be coalesced to 1!
    size_t countK = 0;
    size_t pos = 0;
    while ((pos = Serial.outputBuffer.find("\033[K", pos)) != std::string::npos) {
        countK++;
        pos += 3;
    }
    TEST_ASSERT_EQUAL_UINT32(1, countK);
}

static void test_logging_standardized_format_and_seconds_precision(void) {
    // 1. Pre-RTC uptime format: second precision only (no milliseconds)
    gState.rtc_valid = false;
    advanceMockMillis(5123);
    unsigned long upSec = millis() / 1000UL;
    unsigned long h = upSec / 3600UL;
    unsigned long m = (upSec % 3600UL) / 60UL;
    unsigned long s = upSec % 60UL;

    char expectedUptime[192];
    snprintf(expectedUptime, sizeof(expectedUptime), "[%s %02lu:%02lu:%02lu] [%s] [%s] %s",
             TXT_LOG_UPTIME_PREFIX, h, m, s,
             TXT_LOG_LVL_INFO, TXT_LOG_TAG_SYS, TXT_LOG_SYS_READY);

    Serial.reset();
    _logWrite(false, TXT_LOG_LVL_INFO, TXT_LOG_TAG_SYS, "%s", TXT_LOG_SYS_READY);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedUptime) != std::string::npos);
    TEST_ASSERT_EQUAL_PTR(nullptr, strstr(Serial.outputBuffer.c_str(), ".123"));
    TEST_ASSERT_TRUE(Serial.outputBuffer.size() >= 4 &&
                     Serial.outputBuffer.substr(Serial.outputBuffer.size() - 4) == "\r\n\r\n");

    Serial.reset();
    LOG_I(TXT_LOG_TAG_SYS, TXT_LOG_SYS_READY);
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedUptime) != std::string::npos);
#else
    TEST_ASSERT_TRUE(Serial.outputBuffer.empty());
#endif

    // 2. Post-RTC calendar timestamp format: [YYYY-MM-DD HH:MM:SS] [LEVEL] [Component]
    gState.rtc_valid = true;
    gState.now = { 2026, 6, 15, 9, 5, 7, 1, 1781514307UL };
    char expectedRtc[128];
    snprintf(expectedRtc, sizeof(expectedRtc), "[2026-06-15 09:05:07] [%s] [%s]",
             TXT_LOG_LVL_WARN, TXT_LOG_TAG_CLOCK);

    Serial.reset();
    _logWrite(true, TXT_LOG_LVL_WARN, TXT_LOG_TAG_CLOCK, "%s", TXT_LOG_RTC_BAT_LOW);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedRtc) != std::string::npos);

    Serial.reset();
    LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_BAT_LOW);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedRtc) != std::string::npos);
#else
    TEST_ASSERT_TRUE(Serial.outputBuffer.empty());
#endif

    // 3. Long message indicates truncation cleanly with '...' at exact 255-char cap (LOG_FMT_BUF_SIZE - 1)
    std::string longText(300, 'A');
    Serial.reset();
    _logWrite(false, TXT_LOG_LVL_INFO, TXT_LOG_TAG_SYS, "%s", longText.c_str());
    size_t eol = Serial.outputBuffer.find("\r\n");
    TEST_ASSERT_TRUE(eol != std::string::npos);
    TEST_ASSERT_EQUAL_UINT32(LOG_FMT_BUF_SIZE - 1, (uint32_t)eol);
    TEST_ASSERT_EQUAL_STRING("...", Serial.outputBuffer.substr(eol - 3, 3).c_str());
}

static void test_logging_export_suppression_summary_and_human_modes(void) {
    // Human-readable mode names (never raw enum integers)
    TEST_ASSERT_EQUAL_STRING(TXT_TERM_MODE_DISABLED, serialModeName(AppMode::DESATIVADO));
    TEST_ASSERT_EQUAL_STRING(TXT_TERM_MODE_CUSTOM, serialModeName(AppMode::PERSONALIZADO));

    gState.rtc_valid = true;
    gState.now = { 2026, 6, 1, 8, 5, 0, 1, 1780301100UL };
    history.clear();
    Serial.reset();
    HistoryEntry e = { 2026, 6, 1, 8, 0, { 10, 10, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e);
#if LOG_LEVEL >= LVL_INFO
    char expectedZ1[32];
    snprintf(expectedZ1, sizeof(expectedZ1), TXT_SER_ZONE_DUR_FMT, "", 1, 10U);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedZ1) != std::string::npos);
#endif

    Serial.reset();
    history.startExport();
    TEST_ASSERT_TRUE(_log_suspended);

    // Emit logs while CSV export is active: must NOT appear in CSV, but must be counted
    unsigned expectedTotal = 0;
    unsigned expectedWarnErr = 0;
    _logWrite(false, TXT_LOG_LVL_INFO, TXT_LOG_TAG_SYS, "%s", TXT_LOG_SYS_READY);
    expectedTotal++;
    LOG_I(TXT_LOG_TAG_SYS, TXT_LOG_SYS_READY);
#if LOG_LEVEL >= LVL_INFO
    expectedTotal++;
#endif
    LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_BAT_LOW);
#if LOG_LEVEL >= LVL_WARN
    expectedTotal++;
    expectedWarnErr++;
#endif
    LOG_E(TXT_LOG_TAG_LCD, TXT_LOG_LCD_REC_FAIL);
#if LOG_LEVEL >= LVL_ERROR
    expectedTotal++;
    expectedWarnErr++;
#endif
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_SYS_READY) == std::string::npos);
    TEST_ASSERT_EQUAL_UINT16(expectedTotal, _log_suppressed_total);
    TEST_ASSERT_EQUAL_UINT16(expectedWarnErr, _log_suppressed_warn_err);

    int safety = 100;
    while (history.isExporting() && safety-- > 0) {
        history.update();
    }
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_FALSE(_log_suspended);
    TEST_ASSERT_EQUAL_UINT16(0, _log_suppressed_total);
    TEST_ASSERT_EQUAL_UINT16(0, _log_suppressed_warn_err);

#if LOG_LEVEL >= LVL_WARN
    char expectedSummary[256];
    snprintf(expectedSummary, sizeof(expectedSummary), TXT_LOG_EXPORT_SUPPRESSED,
             expectedTotal, expectedWarnErr);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedSummary) != std::string::npos);
#endif
}

static void test_terminal_sw_clock_status_pipelined_export_and_wipe_failure(void) {
    // 1. Software clock (rtc_valid == true, mockPresent == false) reports TXT_TERM_STAT_RTC_SW and omits Unix Time
    rtclock._found = false;
    mockRtc.mockPresent = false;
    TEST_ASSERT_FALSE(rtclock.set(2026, 6, 15, 11, 20, 0));
    TEST_ASSERT_TRUE(gState.rtc_valid);

    Serial.reset();
    Serial.feedInput("status\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_RTC_SW) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_RTC_OK) == std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("Unix") == std::string::npos);

    // 2. Blocked export_history (while rotation is running or file missing) prints CLI feedback even if LOG_LEVEL==LVL_NONE
    history.clear();
    HistoryEntry e = { 2026, 6, 15, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e);
    history._rotState = History::RotState::COPYING;
    Serial.reset();
    Serial.feedInput("export_history\n");
    terminal.update();
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_START_EXPORT) == std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_NO_EXPORT_ROT) != std::string::npos);
    history._rotState = History::RotState::IDLE;

    // Missing history file with non-zero cached count prints export-open failure unconditionally
    std::string savedHist = LittleFS.files[HISTORY_FILE];
    LittleFS.remove(HISTORY_FILE);
    Serial.reset();
    Serial.feedInput("export_history\n");
    terminal.update();
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_EXPORT_FAIL) != std::string::npos);
    LittleFS.files[HISTORY_FILE] = savedHist;

    // 3. Pipelined "export_history\nstatus\n" in one batch drains trailing command so CSV stream stays uncorrupted
    Serial.reset();
    Serial.feedInput("export_history\nstatus\n");
    terminal.update();
    TEST_ASSERT_TRUE(history.isExporting());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_START_EXPORT) != std::string::npos);

    // Emit an info-only log during export -> footer logs TXT_LOG_EXPORT_SUPPRESSED_INFO
    _logWrite(false, TXT_LOG_LVL_INFO, TXT_LOG_TAG_SYS, "%s", TXT_LOG_SYS_READY);
    int safety = 100;
    while (history.isExporting() && safety-- > 0) {
        history.update();
    }
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-06-15T08:00,A,10,0,0,0") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_SYS_STATUS_HDR) == std::string::npos);
#if LOG_LEVEL >= LVL_INFO
    char expectedInfoSup[128];
    snprintf(expectedInfoSup, sizeof(expectedInfoSup), TXT_LOG_EXPORT_SUPPRESSED_INFO, 1U);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedInfoSup) != std::string::npos);
#endif

    // 4. clear_history without force when History is not ready prints TXT_TERM_HIST_UNAVAIL immediately without prompting
    history._ready = false;
    Serial.reset();
    Serial.feedInput("clear_history\n");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._pendingClearHistory);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_HIST_UNAVAIL) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WIPE_OK) == std::string::npos);

    // 5. clear_history force repairs failed LittleFS mount after confirmation
    LittleFS.mountFail = true;
    Serial.reset();
    Serial.feedInput("clear_history force\n");
    terminal.update();
    Serial.feedInput("y\n");
    terminal.update();
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WIPE_OK) != std::string::npos);
}

static void test_terminal_status_reports_and_clears_rtc_battery_warning(void) {
    rtclock = RTClock();
    mockRtc.resetMock();
    rtclock.begin();
    rtclock.set(2026, 6, 15, 12, 0, 0);

    // 1. Healthy battery omits RTC battery warning line
    Serial.reset();
    Serial.feedInput("status\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_RTC_OK) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_RTC_BAT) == std::string::npos);

    // 2. Mid-run battery failure restored from RAM still shows battery warning in status
    mockRtc.mockLostPower = true;
    advanceMockMillis(31000);
    rtclock.update();
    TEST_ASSERT_TRUE(rtclock.isBatteryLow());
    Serial.reset();
    Serial.feedInput("status\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_RTC_OK) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_RTC_BAT) != std::string::npos);

    // 3. set_time clears the warning in status
    Serial.reset();
    Serial.feedInput("set_time 2026-06-15 12:05:00\n");
    terminal.update();
    TEST_ASSERT_FALSE(rtclock.isBatteryLow());
    Serial.reset();
    Serial.feedInput("status\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_RTC_BAT) == std::string::npos);
}

static void test_terminal_clear_history_force_args_timeout_and_empty_repair(void) {
    // 1. Unrecognized arguments are rejected without entering confirmation prompt
    Serial.reset();
    Serial.feedInput("clear_history -f\n");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._pendingClearHistory);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_CLEAR_HIST_ARGS) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WIPE_WARN) == std::string::npos);

    Serial.reset();
    Serial.feedInput("clear_history force extra\n");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._pendingClearHistory);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_CLEAR_HIST_ARGS) != std::string::npos);

    // 2. "--force" alias sets _pendingClearForce; "n" cancels and clears _pendingClearForce
    LittleFS.mountFail = true;
    history.begin(false);
    TEST_ASSERT_FALSE(history.isReady());

    Serial.reset();
    Serial.feedInput("clear_history --force\n");
    terminal.update();
    TEST_ASSERT_TRUE(terminal._pendingClearHistory);
    TEST_ASSERT_TRUE(terminal._pendingClearForce);
    Serial.feedInput("n\n");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._pendingClearHistory);
    TEST_ASSERT_FALSE(terminal._pendingClearForce);
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_CANCELLED) != std::string::npos);

    // 3. 30 s timeout resets both _pendingClearHistory and _pendingClearForce
    Serial.reset();
    Serial.feedInput("clear_history force\n");
    terminal.update();
    TEST_ASSERT_TRUE(terminal._pendingClearHistory);
    TEST_ASSERT_TRUE(terminal._pendingClearForce);
    advanceMockMillis(IDLE_TIMEOUT_MS);
    terminal.update();
    TEST_ASSERT_FALSE(terminal._pendingClearHistory);
    TEST_ASSERT_FALSE(terminal._pendingClearForce);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WIPE_EXPIRED) != std::string::npos);

    // Subsequent plain clear_history without force rejects unmounted FS upfront without prompting
    Serial.reset();
    Serial.feedInput("clear_history\n");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._pendingClearHistory);
    TEST_ASSERT_FALSE(terminal._pendingClearForce);
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_HIST_UNAVAIL) != std::string::npos);

    // 4. "--force" repairs mount and also succeeds when mounted FS is already empty
    LittleFS.mountFail = false;
    LittleFS.reset();
    history.begin();
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    Serial.reset();
    Serial.feedInput("clear_history --force\n");
    terminal.update();
    TEST_ASSERT_TRUE(terminal._pendingClearHistory);
    Serial.feedInput("y\n");
    terminal.update();
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WIPE_OK) != std::string::npos);

    // 5. Plain clear_history removes a corrupt-only /history.csv even when entryCount() settled to 0
    LittleFS.files[HISTORY_FILE] = "CORRUPT_ONLY_LINE\r\n";
    history = History();
    TEST_ASSERT_TRUE(history.begin());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_TRUE(history.hasFileData());
    Serial.reset();
    Serial.feedInput("clear_history\n");
    terminal.update();
    TEST_ASSERT_TRUE(terminal._pendingClearHistory);
    Serial.feedInput("y\n");
    terminal.update();
    TEST_ASSERT_FALSE(history.hasFileData());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WIPE_OK) != std::string::npos);
}

static void test_terminal_export_history_unmounted_fs_reports_unavailable(void) {
    HistoryEntry seed = { 2026, 6, 15, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(seed);
    LittleFS.mountFail = true;
    history.begin();
    TEST_ASSERT_FALSE(history.isReady());
    Serial.reset();
    Serial.feedInput("export_history\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_HIST_UNAVAIL) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_HIST_EMPTY) == std::string::npos);
#if LOG_LEVEL >= LVL_ERROR
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_HIST_NOT_READY) != std::string::npos);
#endif
}

static void test_terminal_i2c_scan_rejected_while_watering_active(void) {
    gState.watering.active = true;
    Wire.detectedAddresses.push_back(0x27);
    Serial.reset();
    Serial.feedInput("i2c_scan\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_I2C_ACTIVE) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("0x27") == std::string::npos);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_I2C_SCAN_ACTIVE) != std::string::npos);
#endif
    gState.watering.active = false;
}

static void test_terminal_reboot_during_setup_does_not_go_idle(void) {
    _ui_in_setup = true;
    _ui_went_idle = false;
    ESP.reset();
    Serial.reset();
    Serial.feedInput("reboot\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_FALSE(_ui_went_idle);
    _ui_in_setup = false;
}

static void test_terminal_status_shows_full_next_date_and_setup_standby(void) {
    gState.setup_done = true;
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::EVERY_X_DAYS;
    cs.interval_days = 3;
    cs.slot_count = 1;
    cs.slots[0] = { 7, 30 };
    const uint32_t todayDay = DateTime(2026, 6, 15, 0, 0, 0).unixtime() / 86400UL;
    gState.custom_ref_day = todayDay;
    gState.rtc_valid = true;
    gState.now = { 2026, 6, 15, 10, 0, 0, 1, DateTime(2026, 6, 15, 9, 0, 0).unixtime() };
    Serial.reset();
    Serial.feedInput("status\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-06-18 07:30") != std::string::npos);

    // status reports setup standby instead of ACTIVE while initial setup wizard is incomplete
    gState.setup_done = false;
    Serial.reset();
    Serial.feedInput("status\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_SETUP) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-06-18 07:30") == std::string::npos);
}

static void test_terminal_expired_clear_history_appends_blank_line(void) {
    HistoryEntry he = { 2026, 6, 15, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(he);
    Serial.reset();
    Serial.feedInput("clear_history\r\n");
    terminal.update();
    advanceMockMillis(IDLE_TIMEOUT_MS);
    Serial.reset();
    Serial.feedInput("y\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WIPE_EXPIRED) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.size() >= 4 &&
                     Serial.outputBuffer.substr(Serial.outputBuffer.size() - 4) == "\r\n\r\n");
}

static void test_terminal_set_time_reports_effective_dst_gap_and_utc_range_rejection(void) {
    rtclock = RTClock();
    mockRtc.resetMock();
    rtclock.begin();
    gState.auto_dst = true;

    // Spring-forward gap at 2026-03-29 01:30 UTC + TIMEZONE_OFFSET shifts forward by +1h
    const DateTime gapLocal(DateTime(2026, 3, 29, 1, 30, 0).unixtime() + (int32_t)TIMEZONE_OFFSET * 3600L);
    const DateTime effLocal(gapLocal.unixtime() + 3600UL);
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "set_time %04u-%02u-%02u %02u:%02u:00\r\n",
             (unsigned)gapLocal.year(), (unsigned)gapLocal.month(), (unsigned)gapLocal.day(),
             (unsigned)gapLocal.hour(), (unsigned)gapLocal.minute());
    char expectedEff[32];
    snprintf(expectedEff, sizeof(expectedEff), "%04u-%02u-%02u %02u:%02u:00",
             (unsigned)effLocal.year(), (unsigned)effLocal.month(), (unsigned)effLocal.day(),
             (unsigned)effLocal.hour(), (unsigned)effLocal.minute());

    Serial.reset();
    Serial.feedInput(cmd);
    terminal.update();
    TEST_ASSERT_EQUAL_UINT8(effLocal.hour(), gState.now.hour);
    TEST_ASSERT_EQUAL_UINT8(effLocal.minute(), gState.now.min);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedEff) != std::string::npos);

#if TIMEZONE_OFFSET != 0
    // Boundary local time whose UTC conversion falls outside [2020..2099] must reject, not claim SW fallback
    _ui_refreshed_clock = false;
    uint32_t revBefore = rtclock.manualRevision();
    Serial.reset();
#if TIMEZONE_OFFSET > 0
    Serial.feedInput("set_time 2020-01-01 00:00:00\r\n");
#else
    Serial.feedInput("set_time 2099-12-31 23:00:00\r\n");
#endif
    terminal.update();
    TEST_ASSERT_EQUAL_UINT32(revBefore, rtclock.manualRevision());
    TEST_ASSERT_FALSE(_ui_refreshed_clock);
    char expectedErr[96];
    snprintf(expectedErr, sizeof(expectedErr), TXT_TERM_ERR_YEAR, DATE_YEAR_MIN, DATE_YEAR_MAX);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedErr) != std::string::npos);
#endif
}

static void test_terminal_import_config_clears_expired_suspension_immediately(void) {
    rtclock = RTClock();
    mockRtc.resetMock();
    rtclock.begin();
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 0, 0));
    const uint32_t nowUnix = gState.now.unix;

    // 1. Export config with an already-expired suspended_until timestamp
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO;
    gState.suspended = true;
    gState.suspended_until = nowUnix - 3600UL;
    char expiredHex[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(expiredHex, sizeof(expiredHex));

    // Import via terminal -> expired suspension must clear immediately in RAM and NVS
    gState.suspended = false;
    gState.suspended_until = 0;
    Serial.reset();
    std::string cmd = std::string("import_config ") + expiredHex + "\r\n";
    Serial.feedInput(cmd);
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_IMP_OK) != std::string::npos);
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0UL, gState.suspended_until);

    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0UL, gState.suspended_until);

    // 2. Future suspended_until must remain active after import
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 0, 0));
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO;
    gState.suspended = true;
    gState.suspended_until = gState.now.unix + 7200UL;
    char futureHex[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(futureHex, sizeof(futureHex));

    gState.suspended = false;
    gState.suspended_until = 0;
    Serial.reset();
    cmd = std::string("import_config ") + futureHex + "\r\n";
    Serial.feedInput(cmd);
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_IMP_OK) != std::string::npos);
    TEST_ASSERT_TRUE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(gState.now.unix + 7200UL, gState.suspended_until);
}

static void test_terminal_ansi_control_abort_and_zero_zones_status(void) {
    // 1. Incomplete CSI (ESC [) followed by Enter or Ctrl+C must abort ANSI state and execute control key
    Serial.reset();
    Serial.feedInput("help\033[\r");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._in_ansi);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WELCOME_HDR) != std::string::npos);

    Serial.reset();
    Serial.feedInput("abc\033[\x03help\r");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._in_ansi);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WELCOME_HDR) != std::string::npos);

    // 1b. ECMA-48 non-alpha CSI final bytes (0x40..0x7E, e.g. '@' = 0x40) must terminate cleanly without swallowing the next char
    Serial.reset();
    Serial.feedInput("\033[@help\r");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._in_ansi);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WELCOME_HDR) != std::string::npos);

    // 2. status must report TXT_TERM_STAT_NO_ZONES instead of ACTIVE when all zones are disabled
    gState.rtc_valid = true;
    gState.setup_done = true;
    gState.suspended = false;
    gState.mode = AppMode::MEDIO;
    gState.now = { 2026, 6, 15, 10, 0, 0, 1, DateTime(2026, 6, 15, 9, 0, 0).unixtime() };
    for (int i = 0; i < NUM_ZONES; i++) {
        gState.zones[i].enabled = false;
        gState.zones[i].duration_min = 0;
    }
    Serial.reset();
    Serial.feedInput("status\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_NO_ZONES) != std::string::npos);
}

static void test_terminal_lone_esc_preserves_next_char(void) {
    // 1. Lone ESC followed immediately by a printable non-CSI/SS3 char must not swallow it
    Serial.reset();
    Serial.feedInput("\033help\r");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._in_ansi);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WELCOME_HDR) != std::string::npos);

    // 2. Lone ESC followed by >= 50 ms pause before 'O' or '[' expires ANSI state cleanly
    Serial.reset();
    Serial.feedInput("\033");
    terminal.update();
    TEST_ASSERT_TRUE(terminal._in_ansi);
    advanceMockMillis(60);
    Serial.feedInput("Open");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._in_ansi);
    TEST_ASSERT_EQUAL_UINT16(4, terminal._bufLen);
    TEST_ASSERT_EQUAL_MEMORY("Open", terminal._buffer, 4);
    Serial.feedInput("\x03");
    terminal.update();

    // 3. Real SS3 Home (ESC O H) arriving promptly still executes cursor move
    Serial.reset();
    Serial.feedInput("bc\033OHa");
    terminal.update();
    TEST_ASSERT_EQUAL_UINT16(3, terminal._bufLen);
    TEST_ASSERT_EQUAL_MEMORY("abc", terminal._buffer, 3);
}

static void test_terminal_status_reports_config_lost_and_skipped_slot(void) {
    // 1. Trigger a real MANUAL collision at 08:00 via public APIs
    gState.rtc_valid = true;
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    rtclock.begin();
    rtclock.set(2026, 6, 15, 7, 59, 0);
    scheduler.begin();
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    rtclock.set(2026, 6, 15, 8, 0, 0);
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler.hasSkippedSlot());
    wateringCtrl.stop();

    // 2. Corrupt NVS so storage.configLoadFailed() latches true
    uint8_t garbage[44];
    memset(garbage, 0xEE, sizeof(garbage));
    prefs.putBytes("cfg", garbage, sizeof(garbage));
    prefs.putBytes("cfg_b", garbage, sizeof(garbage));
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_TRUE(storage.configLoadFailed());

    Serial.reset();
    Serial.feedInput("status\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_CFG_LOST) != std::string::npos);
    char expectedSkip[96];
    snprintf(expectedSkip, sizeof(expectedSkip), TXT_TERM_STAT_SKIPPED, 8, 0);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedSkip) != std::string::npos);
}

static void test_terminal_truncated_csi_timeout_and_reboot_flushes_pending_save(void) {
    // 1. Truncated CSI sequence (ESC [) expires after 200 ms instead of swallowing next letter
    Serial.reset();
    Serial.feedInput("\033[");
    terminal.update();
    TEST_ASSERT_TRUE(terminal._in_ansi);
    TEST_ASSERT_EQUAL_UINT8(1, terminal._ansi_bytes);

    advanceMockMillis(250UL);
    Serial.feedInput("help\r");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._in_ansi);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WELCOME_HDR) != std::string::npos);

    // 2. reboot flushes a pending failed storage.save() when not in setup
    gState.setup_done = true;
    gState.mode = AppMode::INTENSO;
    ui.syncSetupState();
    Preferences::writeFail = true;
    TEST_ASSERT_FALSE(storage.save());
    TEST_ASSERT_TRUE(storage.hasPendingSave());
    Preferences::writeFail = false;

    ESP.reset();
    Serial.reset();
    Serial.feedInput("reboot\r");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_FALSE(storage.hasPendingSave());
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::INTENSO, gState.mode);
}

static void test_terminal_overlong_ansi_swallowed_and_reboot_flushes_deferred_history(void) {
    // 1. Overlong CSI sequence (>7 bytes, e.g. SGR mouse event) is swallowed cleanly without leaking trailing chars
    Serial.reset();
    Serial.feedInput("\033[<0;45;12Mhelp\r");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._in_ansi);
    TEST_ASSERT_FALSE(terminal._ansi_overflow);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WELCOME_HDR) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(";12M") == std::string::npos);

    // Unterminated overlong CSI expires after 200 ms without leaking subsequent commands
    Serial.reset();
    Serial.feedInput("\033[<0;45;12");
    terminal.update();
    TEST_ASSERT_TRUE(terminal._in_ansi);
    TEST_ASSERT_TRUE(terminal._ansi_overflow);
    advanceMockMillis(250UL);
    Serial.feedInput("help\r");
    terminal.update();
    TEST_ASSERT_FALSE(terminal._in_ansi);
    TEST_ASSERT_FALSE(terminal._ansi_overflow);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WELCOME_HDR) != std::string::npos);

    // 2. reboot persists deferred RAM history entries while inSetup() WITHOUT flushing uncommitted wizard NVS state
    gState.rtc_valid = true;
    HistoryEntry seed = { 2026, 6, 10, 7, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(seed);
    history._lineCount = HISTORY_MAX_ENTRIES;
    HistoryEntry rotTrig = { 2026, 6, 11, 7, 0, { 6, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(rotTrig);
    TEST_ASSERT_TRUE(history.isRotating());
    HistoryEntry deferred = { 2026, 6, 12, 8, 30, { 9, 0, 0, 0 }, WaterTrigger::CUSTOM, 0 };
    history.record(deferred); // queued in RAM while rotating

    storage.clear();
    _ui_in_setup = true;
    _ui_went_idle = false;
    gState.setup_done = false;
    gState.mode = AppMode::FRACO;
    Preferences::writeFail = true;
    TEST_ASSERT_FALSE(storage.save());
    TEST_ASSERT_TRUE(storage.hasPendingSave());
    Preferences::writeFail = false;

    ESP.reset();
    Serial.reset();
    Serial.feedInput("reboot\r");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_FALSE(_ui_went_idle);
    TEST_ASSERT_TRUE(storage.hasPendingSave()); // must NOT flush partial setup state to NVS
    TEST_ASSERT_FALSE(storage.load());          // NVS remains empty (no half-configured setup persisted)
    TEST_ASSERT_TRUE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_TRUE(LittleFS.files["/hist_pend.txt"].find("2026-06-12T08:30,C,9,0,0,0") != std::string::npos);
    _ui_in_setup = false;
}

static void test_terminal_enhanced_status_diagnostics_and_wrap_safe_uptime(void) {
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO;
    gState.auto_dst = true;
    gState.zones[0] = { "Entrada", true, 5 };
    gState.zones[1] = { "Portao", true, 3 };
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    rtclock.set(2026, 6, 15, 10, 0, 0);

    // Advance uptime past 49.7-day 32-bit millis() wraparound (> 50 days)
    setMockMillis(0x00001000UL);
    for (int i = 0; i < 6; i++) {
        advanceMockMillis(10UL * 86400UL * 1000UL); // 10 days per step -> 60 days total
    }
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(60ULL * 86400ULL, getUptimeSeconds());

    HistoryEntry he = { 2026, 6, 15, 8, 0, { 5, 3, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(he);
    _ui_disp_fault = true;
    recordI2cRecovery();
    recordI2cRecovery();
    Preferences::writeFail = true;
    storage.save();
    advanceMockMillis(5000UL);
    storage.update(); // fails retry -> hasPersistentSaveError() == true

    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    advanceMockMillis(RELAY_DEADTIME_MS + 5);
    wateringCtrl.update();

    Serial.reset();
    Serial.feedInput("status\n");
    terminal.update();

    TEST_ASSERT_TRUE(Serial.outputBuffer.find(FW_VERSION) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("60d ") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("08:00, 20:00") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_NVS_PEND) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_LCD_ERR) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-06-15 08:00") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("Entrada") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("1/2") != std::string::npos);

    Preferences::writeFail = false;
    wateringCtrl.stop();
}

static void test_terminal_clear_history_rejected_while_watering_active(void) {
    gState.setup_done = true;
    gState.zones[0] = { "Entrada", true, 5 };
    rtclock.set(2026, 6, 15, 10, 0, 0);
    HistoryEntry he = { 2026, 6, 15, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(he);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    // 1. Reject clear_history and clear_history force immediately while watering is active
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    Serial.reset();
    Serial.feedInput("clear_history force\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_CLEAR_ACTIVE) != std::string::npos);
    TEST_ASSERT_FALSE(terminal._pendingClearHistory);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    wateringCtrl.stop();

    // 2. Reject at confirmation ('y') if watering starts during the 30 s confirmation window
    Serial.reset();
    Serial.feedInput("clear_history force\n");
    terminal.update();
    TEST_ASSERT_TRUE(terminal._pendingClearHistory);
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    Serial.reset();
    Serial.feedInput("y\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_CLEAR_ACTIVE) != std::string::npos);
    TEST_ASSERT_FALSE(terminal._pendingClearHistory);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    wateringCtrl.stop();
}

static void test_terminal_reboot_flushes_pending_triggers(void) {
    gState.setup_done = true;
    uint32_t tr[MAX_SLOTS_PER_MODE] = { 1781510400UL, 0, 0, 0 };
    Preferences::writeFail = true;
    storage.saveLastTriggers(tr, MAX_SLOTS_PER_MODE);
    TEST_ASSERT_TRUE(storage.hasPendingTriggersSave());
    Preferences::writeFail = false;

    ESP.reset();
    Serial.reset();
    Serial.feedInput("reboot\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_FALSE(storage.hasPendingTriggersSave());
    uint32_t loaded[MAX_SLOTS_PER_MODE] = {};
    TEST_ASSERT_TRUE(storage.loadLastTriggers(loaded, MAX_SLOTS_PER_MODE));
    TEST_ASSERT_EQUAL_UINT32(1781510400UL, loaded[0]);
}

static void test_terminal_reboot_flushes_pending_recovery_clear_and_status(void) {
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Entrada", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    rtclock.set(2026, 6, 15, 10, 0, 0);

    // 1. Start watering (persists active RecoveryState), then fail NVS clear on stop()
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    advanceMockMillis(RELAY_DEADTIME_MS + 5);
    wateringCtrl.update();
    Preferences::writeFail = true;
    wateringCtrl.stop();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(wateringCtrl.hasPendingRecoveryClear());
    TEST_ASSERT_FALSE(wateringCtrl.hasPersistentRecoveryClearError());

    // After first failed 5 s retry -> status surfaces TXT_TERM_STAT_NVS_PEND
    advanceMockMillis(5000UL);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(wateringCtrl.hasPersistentRecoveryClearError());
    Serial.reset();
    Serial.feedInput("status\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_NVS_PEND) != std::string::npos);

    // 2. When NVS recovers before reboot, `reboot` flushes the stale active RecoveryState so
    //    the stopped cycle cannot resume and double-water after restart
    Preferences::writeFail = false;
    ESP.reset();
    Serial.reset();
    Serial.feedInput("reboot\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_FALSE(wateringCtrl.hasPendingRecoveryClear());
    RecoveryState rs = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rs));
    TEST_ASSERT_FALSE(rs.active);

    // Confirm a simulated boot does not resume the stopped cycle
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // Finding #18: Terminal status reports INACTIVE (Disabled) when mode == DESATIVADO
    // even if gState.suspended was somehow set.
    gState.rtc_valid = true;
    gState.mode = AppMode::DESATIVADO;
    gState.suspended = true;
    gState.suspended_until = gState.now.unix + 3600UL;
    Serial.reset();
    Serial.feedInput("status\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_INACTIVE) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_SUSP_NO_RTC) == std::string::npos);
    gState.suspended = false;
    gState.suspended_until = 0;
}

static void test_terminal_no_arg_commands_reject_trailing_arguments(void) {
    // [L-14] Commands taking no arguments must reject unexpected trailing tokens (e.g. "reboot cancel")
    ESP.reset();
    gState.zones[0] = { "Z1", true, 5 };
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    TEST_ASSERT_TRUE(wateringCtrl.isActive());

    const char* badCmds[] = {
        "reboot cancel\r\n",
        "stop help\r\n",
        "i2c_scan extra\r\n",
        "export_config extra\r\n",
        "export_history extra\r\n",
        "status extra\r\n",
        "help extra\r\n"
    };
    for (const char* cmd : badCmds) {
        Serial.reset();
        Serial.feedInput(cmd);
        terminal.update();
        TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_NO_ARGS) != std::string::npos);
    }
    TEST_ASSERT_FALSE(ESP.rebooted);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();
}

static void test_terminal_export_drain_resets_last_cr_and_set_time_setup_guard(void) {
    // 1. [F18] _drainInput() during export_history must clear _last_c so a bare '\n' after export
    //    is not swallowed by stale '\r' from CRLF "export_history\r\n".
    gState.rtc_valid = true;
    HistoryEntry e = { 2026, 6, 15, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e);
    Serial.reset();
    Serial.feedInput("export_history\r\n");
    terminal.update();
    // Drain export completely
    int guard = 100;
    while (history.isExporting() && guard-- > 0) {
        terminal.update();
        history.update();
    }
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_EQUAL_CHAR(0, terminal._last_c);

    // 2. [F18] set_time via Serial while setup_done == false must NOT write sched_tr to NVS
    Preferences::resetStorage();
    storage = Storage();
    storage.begin();
    gState.setup_done = false;
    _ui_in_setup = true;
    Serial.reset();
    Serial.feedInput("set_time 2026-06-15 09:00:00\r\n");
    terminal.update();
    Preferences pCheck;
    TEST_ASSERT_TRUE(pCheck.begin("rega", true));
    TEST_ASSERT_EQUAL(0, (int)pCheck.getBytesLength("sched_tr"));
    pCheck.end();
    _ui_in_setup = false;
}

static void test_terminal_reboot_active_notice_and_log_clears_tail_dirty(void) {
    // 1. reboot while a recoverable MANUAL cycle is active with hardware RTC prints TXT_TERM_REBOOT_ACTIVE
    TEST_ASSERT_TRUE(rtclock.begin());
    wateringCtrl.begin();
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();

    ESP.reset();
    Serial.reset();
    Serial.feedInput("reboot\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_REBOOT_ACTIVE) != std::string::npos);

    // 1b. reboot while setup_done is false or AUTO is disabled/suspended omits TXT_TERM_REBOOT_ACTIVE
    gState.setup_done = false;
    ESP.reset();
    Serial.reset();
    Serial.feedInput("reboot\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_REBOOT_ACTIVE) == std::string::npos);
    gState.setup_done = true;
    wateringCtrl.stop();

    gState.mode = AppMode::DESATIVADO;
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::AUTO));
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    ESP.reset();
    Serial.reset();
    Serial.feedInput("reboot\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_REBOOT_ACTIVE) == std::string::npos);

    gState.mode = AppMode::MEDIO;
    gState.suspended = true;
    ESP.reset();
    Serial.reset();
    Serial.feedInput("reboot\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_REBOOT_ACTIVE) == std::string::npos);
    gState.suspended = false;
    wateringCtrl.stop();

    // 2. reboot while a non-recoverable TEST cycle is active (even if stale active recovery
    //    remains in NVS from an earlier failed clear) must omit TXT_TERM_REBOOT_ACTIVE
    RecoveryState staleRec = {};
    staleRec.active = true;
    staleRec.trigger = WaterTrigger::MANUAL;
    staleRec.queueLen = 1;
    staleRec.queue[0] = { 0, 5UL * 60000UL };
    TEST_ASSERT_TRUE(storage.saveRecoveryState(staleRec));
    TEST_ASSERT_TRUE(wateringCtrl.startTest(0));
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    ESP.reset();
    Serial.reset();
    Serial.feedInput("reboot\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_REBOOT_ACTIVE) == std::string::npos);
    wateringCtrl.stop();

    // 3. terminalAwareLog() redraws partial mid-line buffer cleanly and clears _tailDirty
    //    so the next update() does not emit a redundant tail redraw.
    Serial.reset();
    Serial.feedInput("ab\033[D");
    terminal.update();
    // Simulate mid-line edit dirtied before flush
    terminal._insertChar('X');
    TEST_ASSERT_TRUE(terminal._tailDirty);
    Serial.reset();
    terminalAwareLog("test log");
    TEST_ASSERT_FALSE(terminal._tailDirty);
    Serial.reset();
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("\033[K") == std::string::npos);
}

static void test_terminal_import_config_setup_done_guard_and_preanchors_custom_ref_day(void) {
    // 1. [H-7A] Importing a config with setup_done=false must NOT write KEY_SCHED_TR to NVS
    storage.clear();
    initAppState();
    rtclock.begin();
    const uint32_t nowUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 10, 0)).unixtime();
    const DateTime nowLoc = RTClock::utcToLocal(DateTime(nowUtc));
    gState.rtc_valid = true;
    gState.now = { (uint16_t)nowLoc.year(), (uint8_t)nowLoc.month(), (uint8_t)nowLoc.day(),
                   (uint8_t)nowLoc.hour(), (uint8_t)nowLoc.minute(), (uint8_t)nowLoc.second(),
                   (uint8_t)nowLoc.dayOfTheWeek(), nowUtc };
    gState.setup_done = false;
    gState.mode = AppMode::MEDIO; // 08:00 slot within 30 min catch-up window
    char hexIncomplete[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(hexIncomplete, sizeof(hexIncomplete));

    storage.clear();
    Serial.reset();
    std::string cmd = std::string("import_config ") + hexIncomplete + "\n";
    Serial.feedInput(cmd.c_str());
    while (Serial.available()) terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_IMP_OK) != std::string::npos);
    uint32_t trLoaded[MAX_SLOTS_PER_MODE] = {};
    TEST_ASSERT_FALSE(storage.loadLastTriggers(trLoaded, MAX_SLOTS_PER_MODE));

    // 2. [H-7B] Importing setup_done=true PERSONALIZADO with unset custom_ref_day pre-anchors
    //    custom_ref_day BEFORE cfg save (single NVS config write ahead of sched_tr).
    storage.clear();
    initAppState();
    gState.rtc_valid = true;
    gState.now = { (uint16_t)nowLoc.year(), (uint8_t)nowLoc.month(), (uint8_t)nowLoc.day(),
                   (uint8_t)nowLoc.hour(), (uint8_t)nowLoc.minute(), (uint8_t)nowLoc.second(),
                   (uint8_t)nowLoc.dayOfTheWeek(), nowUtc };
    gState.setup_done = true;
    gState.mode = AppMode::PERSONALIZADO;
    gState.custom_ref_day = 0xFFFFFFFFUL;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::EVERY_X_DAYS;
    cs.interval_days = 2;
    cs.slot_count = 1;
    cs.slots[0] = { 8, 0 };
    char hexCustom[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(hexCustom, sizeof(hexCustom));

    storage.clear();
    initAppState();
    gState.rtc_valid = true;
    gState.now = { (uint16_t)nowLoc.year(), (uint8_t)nowLoc.month(), (uint8_t)nowLoc.day(),
                   (uint8_t)nowLoc.hour(), (uint8_t)nowLoc.minute(), (uint8_t)nowLoc.second(),
                   (uint8_t)nowLoc.dayOfTheWeek(), nowUtc };

    // Only allow 1st putBytes (cfg); sched_tr fails, proving cfg+anchored ref_day committed first in 1 write
    Preferences::writeFailAfter = 1;
    Serial.reset();
    cmd = std::string("import_config ") + hexCustom + "\n";
    Serial.feedInput(cmd.c_str());
    while (Serial.available()) terminal.update();
    Preferences::writeFailAfter = -1;

    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_IMP_OK) != std::string::npos);
    TEST_ASSERT_NOT_EQUAL(0xFFFFFFFFUL, gState.custom_ref_day);
    TEST_ASSERT_EQUAL_UINT32(1UL, storage._configSeq);
    const uint32_t expectedRefDay = gState.custom_ref_day;
    {
        Storage rebootSt;
        TEST_ASSERT_TRUE(rebootSt.begin());
        initAppState();
        TEST_ASSERT_TRUE(rebootSt.load());
        TEST_ASSERT_TRUE(gState.setup_done);
        TEST_ASSERT_EQUAL(AppMode::PERSONALIZADO, gState.mode);
        TEST_ASSERT_EQUAL_UINT32(expectedRefDay, gState.custom_ref_day);
    }

    // 3. [M-1 via Terminal reboot] Rebooting during an active TEST run still flushes stale KEY_RECV
    storage.clear();
    initAppState();
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.now = { (uint16_t)nowLoc.year(), (uint8_t)nowLoc.month(), (uint8_t)nowLoc.day(),
                   (uint8_t)nowLoc.hour(), (uint8_t)nowLoc.minute(), (uint8_t)nowLoc.second(),
                   (uint8_t)nowLoc.dayOfTheWeek(), nowUtc };
    gState.zones[0] = { "Entrada", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    TEST_ASSERT_TRUE(storage.save());

    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    Preferences::writeFail = true;
    wateringCtrl.stop();
    Preferences::writeFail = false;
    TEST_ASSERT_TRUE(wateringCtrl.hasPendingRecoveryClear());

    TEST_ASSERT_TRUE(wateringCtrl.startTest(0));
    ESP.reset();
    Serial.reset();
    Serial.feedInput("reboot\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_FALSE(wateringCtrl.hasPendingRecoveryClear());
    RecoveryState postRebootRec = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(postRebootRec));
    TEST_ASSERT_FALSE(postRebootRec.active);
}

static void test_terminal_p2_single_cmd_per_tick_and_tab_separator(void) {
    // 1. [M-15b] Multi-command serial burst dispatches at most one command per loop() tick
    gState.setup_done = true;
    Serial.reset();
    Serial.feedInput("help\nstatus\n");
    terminal.update(); // Tick 1: ONLY help runs
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("help") != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_SYS_STATUS_HDR) == std::string::npos);

    Serial.outputBuffer.clear();
    terminal.update(); // Tick 2: status runs
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_SYS_STATUS_HDR) != std::string::npos);

    // 2. [M-15c] TAB character is normalized to space so tab-delimited commands parse cleanly
    Serial.reset();
    Serial.feedInput("set_time\t2026-06-20 14:30:00\n");
    while (Serial.available()) terminal.update();
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_UINT16(2026, gState.now.year);
    TEST_ASSERT_EQUAL_UINT8(6, gState.now.month);
    TEST_ASSERT_EQUAL_UINT8(20, gState.now.day);
    TEST_ASSERT_EQUAL_UINT8(14, gState.now.hour);
    TEST_ASSERT_EQUAL_UINT8(30, gState.now.min);
}

static void test_terminal_clear_history_retries_leftover_pending_and_clears_reset_marker(void) {
    gState.rtc_valid = true;

    // 1. After partial clear_history deletes /history.csv but fails on /hist_pend.txt,
    //    retrying plain clear_history must NOT report "History is empty." — it must delete /hist_pend.txt.
    HistoryEntry e1 = { 2026, 6, 15, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(e1);
    LittleFS.files["/hist_pend.txt"] = "2026-06-16T08:00,M,6,0,0,0\r\n";

    LittleFS.removeFailPath = "/hist_pend.txt";
    Serial.reset();
    Serial.feedInput("clear_history\n");
    terminal.update();
    Serial.feedInput("y\n");
    terminal.update();
    LittleFS.removeFailPath.clear();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WIPE_FAIL) != std::string::npos);
    TEST_ASSERT_FALSE(LittleFS.exists(HISTORY_FILE));
    TEST_ASSERT_TRUE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_TRUE(history.hasFileData());

    Serial.reset();
    Serial.feedInput("clear_history\n");
    terminal.update();
    TEST_ASSERT_TRUE(terminal._pendingClearHistory);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_HIST_EMPTY) == std::string::npos);
    Serial.feedInput("y\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WIPE_OK) != std::string::npos);
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_FALSE(history.hasFileData());

    // 2. clear_history force while RST_PENDING_HIST is set repairs FS and clears the reset marker
    //    so newly recorded history survives the next reboot.
    TEST_ASSERT_TRUE(storage.beginFactoryReset());
    TEST_ASSERT_TRUE(storage.clearDataKeysKeepHistoryWipe());
    LittleFS.end();
    history._ready = false;

    Serial.reset();
    Serial.feedInput("clear_history force\n");
    terminal.update();
    Serial.feedInput("y\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_WIPE_OK) != std::string::npos);
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_FALSE(storage.isHistoryWipePending());

    HistoryEntry postRepair = { 2026, 6, 17, 9, 0, { 7, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(postRepair);
    history = History();
    TEST_ASSERT_TRUE(history.begin(true));
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
}

static void test_terminal_reboot_omits_active_notice_when_safety_gap_blocks_resume(void) {
    // F1: reboot must not promise automatic resume when SAFETY_GAP_SEC will abort recovery on boot
    gState.setup_done = true;
    gState.mode = AppMode::FRACO; // single daily slot at 08:00
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    TEST_ASSERT_TRUE(storage.save());

    // 1. Start MANUAL at 07:00 (only 1 h before 08:00 slot -> < SAFETY_GAP_SEC 2 h)
    rtclock.set(2026, 6, 15, 7, 0, 0);
    scheduler.begin();
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    TEST_ASSERT_FALSE(wateringCtrl.willResumeAfterReboot());

    Serial.reset();
    ESP.reset();
    Serial.feedInput("reboot\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_REBOOT_ACTIVE) == std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_SCHED_REC_GAP) == std::string::npos);
    wateringCtrl.stop();

    // 2. Start MANUAL at 09:00 (23 h before next 08:00 slot -> > SAFETY_GAP_SEC 2 h)
    rtclock.set(2026, 6, 15, 9, 0, 0);
    scheduler.begin();
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    TEST_ASSERT_TRUE(wateringCtrl.willResumeAfterReboot());

    Serial.reset();
    ESP.reset();
    Serial.feedInput("reboot\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_REBOOT_ACTIVE) != std::string::npos);
    wateringCtrl.stop();

    // 3. Software-only clock (no hardware RTC present) loses time on ESP.restart(), so
    //    willResumeAfterReboot() must be false and reboot must omit TXT_TERM_REBOOT_ACTIVE.
    mockRtc.mockPresent = false;
    rtclock = RTClock();
    TEST_ASSERT_FALSE(rtclock.begin());
    TEST_ASSERT_FALSE(rtclock.set(2026, 6, 15, 9, 0, 0)); // RAM fallback succeeds, hwOk == false
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_FALSE(rtclock.isPresent());
    scheduler.begin();
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    TEST_ASSERT_FALSE(wateringCtrl.willResumeAfterReboot());

    Serial.reset();
    ESP.reset();
    Serial.feedInput("reboot\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_REBOOT_ACTIVE) == std::string::npos);
    wateringCtrl.stop();
}

static void test_terminal_h2_m2_m5_l1_set_time_guard_reboot_checkpoint_and_status(void) {
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Entrada", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    rtclock.set(2026, 6, 15, 10, 0, 0);
    const uint32_t unixBefore = gState.now.unix;

    // 1. [H2] set_time is rejected while watering is active
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    advanceMockMillis(RELAY_DEADTIME_MS + 5);
    wateringCtrl.update();

    Serial.reset();
    Serial.feedInput("set_time 2026-06-15 11:00\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_TIME_ACTIVE) != std::string::npos);
    TEST_ASSERT_EQUAL_UINT32(unixBefore, gState.now.unix);

    // 2. [M2] reboot checkpoints whole elapsed minutes of active zone before restart
    //    (even on odd/intermediate minutes between 2-min periodic checkpoints) and does NOT force ui.goIdle()
    advanceMockMillis(180000UL); // 3 full minutes elapsed out of 5 min
    wateringCtrl.update();       // periodic checkpoint saves up to min 3 (since elapsedMin - 0 >= 2)
    // Now advance 1 more minute (min 4): elapsedMin - _checkpointedMin == 1 < RECOVERY_CHECKPOINT_MIN (2),
    // so wateringCtrl.update() must NOT checkpoint min 4 yet; reboot's checkpointBeforeReboot() MUST.
    advanceMockMillis(60000UL);  // 4 full minutes elapsed out of 5 min
    wateringCtrl.update();
    {
        RecoveryState beforeReboot = {};
        TEST_ASSERT_TRUE(storage.loadRecoveryState(beforeReboot));
        TEST_ASSERT_EQUAL_UINT32(2UL * 60000UL, beforeReboot.queue[0].duration_ms);
        TEST_ASSERT_EQUAL_UINT8(3, beforeReboot.zone_dur_min[0]);
    }
    _ui_went_idle = false;

    ESP.reset();
    Serial.reset();
    Serial.feedInput("reboot\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_FALSE(_ui_went_idle);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_REBOOT_ACTIVE) != std::string::npos);

    RecoveryState rs = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rs));
    TEST_ASSERT_TRUE(rs.active);
    TEST_ASSERT_EQUAL_UINT8(0, rs.queuePos);
    TEST_ASSERT_EQUAL_UINT32(1UL * 60000UL, rs.queue[0].duration_ms);
    TEST_ASSERT_EQUAL_UINT8(4, rs.zone_dur_min[0]);
    wateringCtrl.stop();

    // 3. [M5 + L1] status reports reset reason and SW clock fallback age when HW RTC is lost
    mockRtc.mockI2cReadFail = true;
    advanceMockMillis(30000UL); rtclock.update();
    advanceMockMillis(5000UL);  rtclock.update();
    advanceMockMillis(5000UL);  rtclock.update(); // 3 errors -> _found = false
    TEST_ASSERT_FALSE(rtclock.isPresent());
    advanceMockMillis(120000UL); // 2 minutes in SW fallback
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(2UL, rtclock.swFallbackMinutes());

    Serial.reset();
    Serial.feedInput("status\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(systemResetReasonStr()) != std::string::npos);
    const uint32_t swMins = rtclock.swFallbackMinutes();
    char swNeedle[96];
    snprintf(swNeedle, sizeof(swNeedle), TXT_TERM_STAT_RTC_SW_AGE,
             (unsigned long)(swMins / 60UL), (unsigned long)(swMins % 60UL));
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(swNeedle) != std::string::npos);
    mockRtc.mockI2cReadFail = false;
}

static void test_terminal_status_wdt_err_and_reboot_flush_before_resume_check(void) {
    // 1. status reports TXT_TERM_STAT_WDT_ERR only when !isWdtHealthy()
    setWdtHealthy(false);
    Serial.reset();
    Serial.feedInput("status\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_WDT_ERR) != std::string::npos);

    setWdtHealthy(true);
    Serial.reset();
    Serial.feedInput("status\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_WDT_ERR) == std::string::npos);

    // 2. reboot reopens closed NVS & flushes pending save BEFORE checkpointBeforeReboot()
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Entrada", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    rtclock.set(2026, 6, 15, 10, 0, 0);
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    advanceMockMillis(RELAY_DEADTIME_MS + 5);
    wateringCtrl.update();
    advanceMockMillis(180000UL); // min 3 periodic checkpoint
    wateringCtrl.update();
    advanceMockMillis(60000UL);  // min 4 (only saved by checkpointBeforeReboot)
    wateringCtrl.update();

    Preferences::beginFail = true;
    storage = Storage();
    TEST_ASSERT_FALSE(storage.begin());
    TEST_ASSERT_FALSE(storage.isReady());
    gState.mode = AppMode::INTENSO;
    TEST_ASSERT_FALSE(storage.save());
    TEST_ASSERT_TRUE(storage.hasPendingSave());
    Preferences::beginFail = false;

    ESP.reset();
    Serial.reset();
    Serial.feedInput("reboot\r\n");
    terminal.update();
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_TRUE(storage.isReady());
    TEST_ASSERT_FALSE(storage.hasPendingSave());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_REBOOT_ACTIVE) != std::string::npos);

    RecoveryState rs = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rs));
    TEST_ASSERT_TRUE(rs.active);
    TEST_ASSERT_EQUAL_UINT8(4, rs.zone_dur_min[0]);
    TEST_ASSERT_EQUAL_UINT32(1UL * 60000UL, rs.queue[0].duration_ms);
    wateringCtrl.stop();

    // Reloading persisted config must reflect INTENSO flushed before reboot
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::INTENSO, gState.mode);
}

static void test_terminal_i2c_scan_aborts_on_stuck_bus_and_export_replays_pending(void) {
    // 1. i2c_scan aborts after 2 consecutive I2C timeouts (err == 5) instead of probing all 112 addresses
    static int timeoutProbes = 0;
    timeoutProbes = 0;
    for (uint8_t addr = 8; addr < 120; addr++) {
        Wire.setSlaveHandlers(addr, [](uint8_t, const uint8_t*, size_t) -> uint8_t {
            timeoutProbes++;
            return 5; // I2C_ERROR_TIMEOUT
        }, nullptr);
    }
    Serial.reset();
    Serial.feedInput("i2c_scan\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_INT(2, timeoutProbes);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_I2C_NONE) != std::string::npos);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_I2C_SCL_STUCK) != std::string::npos);
#endif
    Wire.reset();
    Wire.begin(PIN_SDA, PIN_SCL);
    setI2cBusReady(true);

    // 2. export_history exports surviving /hist_pend.txt records even when entryCount() was 0
    history.clear();
    LittleFS.files["/hist_pend.txt"] = "2026-06-15T10:30,C,7,0,0,0\r\n";
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    Serial.reset();
    Serial.feedInput("export_history\r\n");
    while (Serial.available() > 0) terminal.update();
    int guard = 0;
    while (history.isExporting() && guard++ < 500) {
        history.update();
    }
    TEST_ASSERT_EQUAL_UINT16(1, history.exportSent());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("2026-06-15T10:30,C,7,0,0,0") != std::string::npos);
}

static void test_terminal_set_zone_name_valid_persistence_and_ui_refresh(void) {
    // 1. help output documents set_zone_name
    Serial.reset();
    Serial.feedInput("help\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("set_zone_name") != std::string::npos);

    // 2. Valid rename persists to NVS, shows in status, and survives reload
    Serial.reset();
    Serial.feedInput("set_zone_name 1 Horta\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING("Horta", gState.zones[0].name);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("Horta") != std::string::npos);

    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL_STRING("Horta", gState.zones[0].name);

    Serial.reset();
    Serial.feedInput("status\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("Horta") != std::string::npos);

    // 3. Internal space (5 chars), exact 7 chars, tab separator, and case-only change on same zone
    Serial.reset();
    Serial.feedInput("set_zone_name\t2\tZ Sul\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING("Z Sul", gState.zones[1].name);

    Serial.reset();
    Serial.feedInput("set_zone_name 3 Patio-3\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING("Patio-3", gState.zones[2].name);

    Serial.reset();
    Serial.feedInput("set_zone_name 1 HORTA\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING("HORTA", gState.zones[0].name);

    // Exact same name -> unchanged notice, no error and no UI refresh needed
    _ui_refreshed_zones = false;
    Serial.reset();
    Serial.feedInput("set_zone_name 1 HORTA\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING("HORTA", gState.zones[0].name);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("HORTA") != std::string::npos);
    TEST_ASSERT_FALSE(_ui_refreshed_zones);

    // 4. Valid rename triggers ui.refreshZoneNames()
    _ui_refreshed_zones = false;
    Serial.reset();
    Serial.feedInput("set_zone_name 2 Norte\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING("Norte", gState.zones[1].name);
    TEST_ASSERT_TRUE(_ui_refreshed_zones);
}

static void test_terminal_set_zone_name_validation_duplicates_and_guards(void) {
    // 1. Missing arguments & invalid zone indices
    const char* badArgs[] = {
        "set_zone_name\r\n",
        "set_zone_name 1\r\n",
        "set_zone_name 1    \r\n",
        "set_zone_name 0 Horta\r\n",
        "set_zone_name 5 Horta\r\n",
        "set_zone_name 1a Horta\r\n",
        "set_zone_name x Horta\r\n"
    };
    for (size_t i = 0; i < sizeof(badArgs) / sizeof(badArgs[0]); i++) {
        Serial.reset();
        Serial.feedInput(badArgs[i]);
        while (Serial.available() > 0) terminal.update();
        TEST_ASSERT_EQUAL_STRING(ZONE1_NAME, gState.zones[0].name);
    }

    // 2. Name too long (>7 chars) rejected
    Serial.reset();
    Serial.feedInput("set_zone_name 1 12345678\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING(ZONE1_NAME, gState.zones[0].name);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("8") != std::string::npos);

    // 3. Unsupported HD44780 ASCII characters ('\' and '~') rejected
    Serial.reset();
    Serial.feedInput("set_zone_name 1 A\\B\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING(ZONE1_NAME, gState.zones[0].name);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_ZNAME_CHARS) != std::string::npos);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_ZONE_NAME_BAD_CHAR) != std::string::npos);
#endif

    Serial.reset();
    Serial.feedInput("set_zone_name 1 A~B\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING(ZONE1_NAME, gState.zones[0].name);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_ZNAME_CHARS) != std::string::npos);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_ZONE_NAME_BAD_CHAR) != std::string::npos);
#endif

    // 4. UTF-8 / accented bytes MUST be rejected instead of silently stripping to "Porto"
    Serial.reset();
    Serial.feedInput("set_zone_name 1 Port\xC3\xA3o\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING(ZONE1_NAME, gState.zones[0].name);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_ZNAME_CHARS) != std::string::npos);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_ZONE_NAME_BAD_CHAR) != std::string::npos);
#endif

    // Only non-ASCII byte as name -> rejected as unsupported char (not missing arg)
    Serial.reset();
    Serial.feedInput("set_zone_name 1 \xC3\xA3\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING(ZONE1_NAME, gState.zones[0].name);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_ZNAME_CHARS) != std::string::npos);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_ZONE_NAME_BAD_CHAR) != std::string::npos);
#endif

    // Flag must NOT leak into the subsequent valid command
    Serial.reset();
    Serial.feedInput("set_zone_name 1 Patio\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING("Patio", gState.zones[0].name);

    // Ctrl+U clears _hadUnsupportedChar so a retyped command on the same session succeeds
    Serial.reset();
    Serial.feedInput("set_zone_name 1 \xC3\xA3\x15set_zone_name 1 Jardim\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING("Jardim", gState.zones[0].name);

    // 5. Duplicate name on ANOTHER zone (case-insensitive) logs ERROR (LOG_E) and rejects
    Serial.reset();
    Serial.feedInput("set_zone_name 2 jardim\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING(ZONE2_NAME, gState.zones[1].name);
#if LOG_LEVEL >= LVL_ERROR
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_LVL_ERROR) != std::string::npos);
#endif
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("Jardim") != std::string::npos);

    // 6. Active watering blocks set_zone_name
    gState.watering.active = true;
    Serial.reset();
    Serial.feedInput("set_zone_name 2 Sul\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING(ZONE2_NAME, gState.zones[1].name);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_ZNAME_ACTIVE) != std::string::npos);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_ZONE_NAME_ACTIVE) != std::string::npos);
#endif
    gState.watering.active = false;

    // 7. NVS write failure rolls back RAM name cleanly
    Preferences::putBytesFail = true;
    _ui_refreshed_zones = false;
    Serial.reset();
    Serial.feedInput("set_zone_name 2 Sul\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_STRING(ZONE2_NAME, gState.zones[1].name);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_ERR_ZNAME_SAVE) != std::string::npos);
    TEST_ASSERT_FALSE(_ui_refreshed_zones);
    Preferences::putBytesFail = false;
}

static void test_terminal_rejects_noisy_binary_bytes_and_setup_status_precedence(void) {
    // 1. Binary/non-ASCII UART noise mixed with "y" must NOT confirm clear_history
    gState.rtc_valid = true;
    HistoryEntry e = { 2026, 6, 15, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    Serial.reset();
    Serial.feedInput("clear_history\r\n");
    while (Serial.available() > 0) terminal.update();
    Serial.reset();
    Serial.feedInput("\x80\xFFy\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_CANCELLED) != std::string::npos);

    // 2. Binary/non-ASCII UART noise mixed with destructive commands ("stop", "reboot") is rejected
    gState.zones[0] = { "Z1", true, 5 };
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    Serial.reset();
    Serial.feedInput("\x80\xFFstop\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());

    ESP.reset();
    Serial.reset();
    Serial.feedInput("\xFEreboot\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_FALSE(ESP.rebooted);
    wateringCtrl.stop();

    // 3. When setup_done == false, rtc_valid == true, and suspended == true, status reports
    //    TXT_TERM_STAT_SETUP (matching Scheduler::update() precedence).
    gState.setup_done = false;
    gState.rtc_valid = true;
    gState.mode = AppMode::MEDIO;
    gState.suspended = true;
    gState.suspended_until = gState.now.unix + 86400UL;
    Serial.reset();
    Serial.feedInput("status\r\n");
    while (Serial.available() > 0) terminal.update();
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_TERM_STAT_SETUP) != std::string::npos);
}

};

int main(void) {
    UNITY_BEGIN();
    RUN_UT(test_terminal_help_command);
    RUN_UT(test_terminal_status_command);
    RUN_UT(test_terminal_stop_command);
    RUN_UT(test_terminal_set_time_command);
    RUN_UT(test_terminal_clear_history_confirmation_flow);
    RUN_UT(test_terminal_clear_history_cancellation);
    RUN_UT(test_terminal_ansi_arrow_keys_filtered);
    RUN_UT(test_terminal_buffer_overflow_protection);
    RUN_UT(test_terminal_reboot_command);
    RUN_UT(test_terminal_i2c_scan_command);
    RUN_UT(test_terminal_export_and_import_config_commands);
    RUN_UT(test_terminal_export_history_command);
    RUN_UT(test_terminal_unknown_and_case_insensitive_commands);
    RUN_UT(test_terminal_set_time_rejects_trailing_garbage_and_plus_sign);
    RUN_UT(test_terminal_status_truthful_when_rtc_invalid);
    RUN_UT(test_terminal_reboot_deenergizes_active_relays_preserving_recovery);
    RUN_UT(test_terminal_pending_clear_expires_and_ctrl_c_clears_overflow);
    RUN_UT(test_terminal_import_active_guard_setup_sync_and_set_time_strict);
    RUN_UT(test_terminal_midline_batch_coalesces_tail_redraw);
    RUN_UT(test_logging_standardized_format_and_seconds_precision);
    RUN_UT(test_logging_export_suppression_summary_and_human_modes);
    RUN_UT(test_terminal_sw_clock_status_pipelined_export_and_wipe_failure);
    RUN_UT(test_terminal_status_reports_and_clears_rtc_battery_warning);
    RUN_UT(test_terminal_clear_history_force_args_timeout_and_empty_repair);
    RUN_UT(test_terminal_export_history_unmounted_fs_reports_unavailable);
    RUN_UT(test_terminal_i2c_scan_rejected_while_watering_active);
    RUN_UT(test_terminal_reboot_during_setup_does_not_go_idle);
    RUN_UT(test_terminal_status_shows_full_next_date_and_setup_standby);
    RUN_UT(test_terminal_expired_clear_history_appends_blank_line);
    RUN_UT(test_terminal_set_time_reports_effective_dst_gap_and_utc_range_rejection);
    RUN_UT(test_terminal_import_config_clears_expired_suspension_immediately);
    RUN_UT(test_terminal_ansi_control_abort_and_zero_zones_status);
    RUN_UT(test_terminal_lone_esc_preserves_next_char);
    RUN_UT(test_terminal_status_reports_config_lost_and_skipped_slot);
    RUN_UT(test_terminal_truncated_csi_timeout_and_reboot_flushes_pending_save);
    RUN_UT(test_terminal_overlong_ansi_swallowed_and_reboot_flushes_deferred_history);
    RUN_UT(test_terminal_enhanced_status_diagnostics_and_wrap_safe_uptime);
    RUN_UT(test_terminal_clear_history_rejected_while_watering_active);
    RUN_UT(test_terminal_reboot_flushes_pending_triggers);
    RUN_UT(test_terminal_reboot_flushes_pending_recovery_clear_and_status);
    RUN_UT(test_terminal_no_arg_commands_reject_trailing_arguments);
    RUN_UT(test_terminal_export_drain_resets_last_cr_and_set_time_setup_guard);
    RUN_UT(test_terminal_reboot_active_notice_and_log_clears_tail_dirty);
    RUN_UT(test_terminal_import_config_setup_done_guard_and_preanchors_custom_ref_day);
    RUN_UT(test_terminal_p2_single_cmd_per_tick_and_tab_separator);
    RUN_UT(test_terminal_clear_history_retries_leftover_pending_and_clears_reset_marker);
    RUN_UT(test_terminal_reboot_omits_active_notice_when_safety_gap_blocks_resume);
    RUN_UT(test_terminal_h2_m2_m5_l1_set_time_guard_reboot_checkpoint_and_status);
    RUN_UT(test_terminal_status_wdt_err_and_reboot_flush_before_resume_check);
    RUN_UT(test_terminal_i2c_scan_aborts_on_stuck_bus_and_export_replays_pending);
    RUN_UT(test_terminal_set_zone_name_valid_persistence_and_ui_refresh);
    RUN_UT(test_terminal_set_zone_name_validation_duplicates_and_guards);
    RUN_UT(test_terminal_rejects_noisy_binary_bytes_and_setup_status_precedence);
    return UNITY_END();
}
