#define HAS_TERMINAL_AWARE_LOG 1
#include <unity.h>
#include "TestCommon.h"
#include "../../test/mocks/TestCommon.cpp"
#include "../../src/AppState.cpp"
#include "../../src/Storage.cpp"

#include "Display.h"
#include "Encoder.h"
#include "RTClock.h"
#include "History.h"
#include "WateringController.h"
#include "Scheduler.h"
#include "UI.h"
#include "Terminal.h"

static Display sysDisp;
static Encoder sysEnc(PIN_CLK, PIN_DT, PIN_SW);
UI ui(sysDisp, sysEnc);

#include "../../src/Display.cpp"
#include "../../src/Encoder.cpp"
#include "../../src/RTClock.cpp"
#include "../../src/History.cpp"
#include "../../src/WateringController.cpp"
#include "../../src/Scheduler.cpp"
#include "../../src/ui/MenuBuilder.cpp"
#include "../../src/ui/ScreenCommon.cpp"
#include "../../src/ui/ScreenEditors.cpp"
#include "../../src/ui/ScreenIdle.cpp"
#include "../../src/ui/ScreenMenu.cpp"
#include "../../src/ui/ScreenSetup.cpp"
#include "../../src/UI.cpp"
#include "../../src/Terminal.cpp"
#include "../../src/SystemBoot.cpp"

static I2CRecoveryState _sysI2cState = {};
static void sysRecoverI2C() {
    recoverI2CWith(sysDisp, rtclock, _sysI2cState);
}

struct UnitTestAccess {
static void resetEncoder(Encoder& e) {
    if (e._attached) {
        detachInterrupt(digitalPinToInterrupt(e._clk));
        detachInterrupt(digitalPinToInterrupt(e._dt));
        e._attached = false;
    }
    if (Encoder::_inst == &e) {
        Encoder::_inst = nullptr;
    }
    e._delta = 0;
    e._btn_prev = false;
    e._last_reading = false;
    e._btn_last_ms = 0;
    e._qem_state = 0x03U;
    e._qem_accum = 0;
    e._isr_seq = 0;
    e._last_seq_seen = 0;
    e._last_seq_ms = 0;
}

static void resetUi(UI& u) {
    u._currentScreen = nullptr;
    u._screenIdle = ScreenIdle();
    u._screenMenu = ScreenMenu();
    u._screenInfo = ScreenInfo();
    u._screenConfirm = ScreenConfirm();
    u._screenDone = ScreenDone();
    u._screenDurPick = ScreenDurPick();
    u._screenDateEdit = ScreenDateEdit();
    u._screenTimeEdit = ScreenTimeEdit();
    u._screenSetupWelcome = ScreenSetupWelcome();
    u._inSetup = false;
    u._setupStep = SetupStep::WELCOME;
    u._configChanged = false;
    u._prevWateringActive = false;
    u._postWaterRecoverPending = false;
    u._lastActivity = 0;
    u._wateringEndedMs = 0;
    u._dateYear = 2026;
    u._dateMonth = 1;
    u._dateDay = 1;
}

static void resetRamForReboot(uint32_t bootUtc, bool resetWire = true) {
    LittleFS.end(); // Mirror real reboot: VFS starts unmounted until History::begin()
    if (resetWire) {
        Wire.reset();
        Wire.enforceInitialized = true;
    }
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.advanceHardwareClock(DateTime(bootUtc));
    storage = Storage();
    history = History();
    wateringCtrl = WateringController();
    scheduler = Scheduler();
    terminal = Terminal();
    sysDisp = Display();
    resetEncoder(sysEnc);
    resetUi(ui);
}

static void test_init_relay_pins_safe_core3_periman(void) {
    // Pre-seed GPIO latch to active state (RELAY_ON) so a glitch onto OUTPUT would be caught
    memset(_mock_gpio, RELAY_ON, sizeof(_mock_gpio));
    memset(_mock_gpio_configured, 0, sizeof(_mock_gpio_configured));
    memset(_mock_gpio_glitch_low, 0, sizeof(_mock_gpio_glitch_low));
    memset(_mock_gpio_glitch_high, 0, sizeof(_mock_gpio_glitch_high));
    _mock_enforce_periman = true;

    initRelayPinsSafe();

    const uint8_t pins[NUM_ZONES] = { PIN_RELAY_1, PIN_RELAY_2, PIN_RELAY_3, PIN_RELAY_4 };
    // Verify default relay pins avoid ESP32 strapping / ROM-boot pull-down pins (e.g. GPIO 13 MTCK)
    TEST_ASSERT_EQUAL_UINT8(19, PIN_RELAY_4);
    for (uint8_t i = 0; i < NUM_ZONES; i++) {
        TEST_ASSERT_TRUE(_mock_gpio_configured[pins[i]]);
        TEST_ASSERT_EQUAL_UINT8(OUTPUT, _mock_gpio_mode[pins[i]]);
        TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(pins[i]));
        TEST_ASSERT_FALSE((RELAY_ON == LOW) ? _mock_gpio_glitch_low[pins[i]]
                                            : _mock_gpio_glitch_high[pins[i]]);
    }
    _mock_enforce_periman = false;
}

static void test_clear_i2c_bus_preloads_scl_and_generates_stop(void) {
    memset(_mock_gpio, LOW, sizeof(_mock_gpio));
    memset(_mock_gpio_configured, 0, sizeof(_mock_gpio_configured));
    memset(_mock_gpio_glitch_low, 0, sizeof(_mock_gpio_glitch_low));
    _mock_gpio[PIN_SDA] = HIGH;
    _mock_enforce_periman = true;

    uint32_t usBefore = micros();
    bool ok = clearI2CBus();

    TEST_ASSERT_TRUE(ok);
    // SCL must be pre-loaded HIGH via gpio_set_level() before pinMode(OUTPUT_OPEN_DRAIN | PULLUP)
    TEST_ASSERT_FALSE(_mock_gpio_glitch_low[PIN_SCL]);
    TEST_ASSERT_EQUAL_UINT8(OUTPUT_OPEN_DRAIN | PULLUP, _mock_gpio_mode[PIN_SCL]);
    TEST_ASSERT_EQUAL_UINT8(INPUT_PULLUP, _mock_gpio_mode[PIN_SDA]);
    TEST_ASSERT_EQUAL_UINT8(HIGH, digitalRead(PIN_SCL));
    TEST_ASSERT_EQUAL_UINT8(HIGH, digitalRead(PIN_SDA));
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(2000UL, micros() - usBefore);

    _mock_enforce_periman = false;
}

static void test_recover_i2c_with_throttle_and_wraparound(void) {
    I2CRecoveryState recState = {};
    Wire.beginCalls = 0;
    setMockMillis(5000);
    Serial.reset();

    // 1. First recovery runs immediately and re-initializes Wire, RTC, and LCD
    recoverI2CWith(sysDisp, rtclock, recState);
    TEST_ASSERT_TRUE(recState.hasRecovered);
    TEST_ASSERT_EQUAL_UINT32(1, Wire.beginCalls);
    TEST_ASSERT_TRUE(gState.rtc_valid);
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_I2C_REC_DONE) != std::string::npos);
#endif

    // 2. Call within 10 s is throttled and notifies Display::onRecoveryThrottled()
    advanceMockMillis(4000);
    sysDisp._inErrorCallback = true;
    sysDisp._errorDeferred = false;
    recoverI2CWith(sysDisp, rtclock, recState);
    sysDisp._inErrorCallback = false;
    TEST_ASSERT_EQUAL_UINT32(1, Wire.beginCalls);
    TEST_ASSERT_TRUE(sysDisp._errorDeferred);

    // 3. After 10 s cooldown expires, recovery runs again
    advanceMockMillis(6000);
    recoverI2CWith(sysDisp, rtclock, recState);
    TEST_ASSERT_EQUAL_UINT32(2, Wire.beginCalls);

    // 4. 32-bit millis() wraparound keeps throttle accurate
    recState = {};
    setMockMillis(0xFFFFFFF0UL);
    recoverI2CWith(sysDisp, rtclock, recState);
    TEST_ASSERT_EQUAL_UINT32(3, Wire.beginCalls);

    advanceMockMillis(5000); // wraps to ~0x1378
    recoverI2CWith(sysDisp, rtclock, recState);
    TEST_ASSERT_EQUAL_UINT32(3, Wire.beginCalls); // still throttled

    advanceMockMillis(5000); // elapsed == 10000 ms across wrap
    recoverI2CWith(sysDisp, rtclock, recState);
    TEST_ASSERT_EQUAL_UINT32(4, Wire.beginCalls);

    // 5. Wire.begin() failure logs TXT_LOG_I2C_REC_FAIL instead of TXT_LOG_I2C_REC_DONE
    advanceMockMillis(10000);
    Wire.beginFail = true;
    Serial.reset();
    recoverI2CWith(sysDisp, rtclock, recState);
    Wire.beginFail = false;
    TEST_ASSERT_EQUAL_UINT32(5, Wire.beginCalls);
#if LOG_LEVEL >= LVL_ERROR
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_I2C_REC_FAIL) != std::string::npos);
#endif
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_I2C_REC_DONE) == std::string::npos);
#endif
}

static void test_evaluate_boot_suspension_all_paths(void) {
    // 1. No suspension stored
    gState.suspended = true;
    gState.suspended_until = 0;
    evaluateBootSuspension();
    TEST_ASSERT_FALSE(gState.suspended);

    // 2. Stored suspension with invalid RTC: keep suspended_until intact without wiping NVS
    const uint32_t targetUnix = DateTime(2026, 6, 20, 12, 0, 0).unixtime();
    gState.rtc_valid = false;
    gState.suspended = false;
    gState.suspended_until = targetUnix;
    TEST_ASSERT_TRUE(storage.save());
    Serial.reset();
    evaluateBootSuspension();
    TEST_ASSERT_TRUE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(targetUnix, gState.suspended_until);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_SUSP_KEPT_NO_CLK) != std::string::npos);
#endif

    // 3. Active future suspension with valid RTC stays active and logs end date
    gState.rtc_valid = true;
    gState.now.unix = targetUnix - 3600UL;
    gState.suspended = false;
    Serial.reset();
    evaluateBootSuspension();
    TEST_ASSERT_TRUE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(targetUnix, gState.suspended_until);
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_SUSP_EXP_CLR) == std::string::npos);
#endif

    // 4. Expired suspension with valid RTC clears RAM and persists cleared state to NVS
    gState.now.unix = targetUnix;
    Serial.reset();
    evaluateBootSuspension();
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0UL, gState.suspended_until);
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_SUSP_EXP_CLR) != std::string::npos);
#endif
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0UL, gState.suspended_until);
}

inline static bool _afterI2cHookCalled = false;
static void testAfterI2cHook() {
    _afterI2cHookCalled = true;
}

static void test_boot_system_full_order_and_recovery_invariants(void) {
    // 1. Seed a saved config + active recovery state + future suspension in NVS,
    //    then run real bootSystem() and verify order-sensitive invariants:
    //    Wire.begin() called, afterI2cInit invoked, suspension evaluated BEFORE recovery,
    //    AUTO recovery blocked by active suspension, and UI starts on Idle.
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    const uint32_t bootUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 5, 0)).unixtime();
    gState.suspended = true;
    gState.suspended_until = bootUtc + 3600UL;
    TEST_ASSERT_TRUE(storage.save());

    RecoveryState rs = {};
    rs.active = true;
    rs.start_unix_time = bootUtc - 300UL;
    rs.queueLen = 1;
    rs.queuePos = 0;
    rs.queue[0] = { 0, 5UL * 60000UL };
    rs.trigger = WaterTrigger::AUTO;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));

    // Reconstruct RAM singletons to simulate power-on while preserving NVS
    _afterI2cHookCalled = false;
    resetRamForReboot(bootUtc);

    bootSystem({ sysDisp, sysEnc, ui, sysRecoverI2C, testAfterI2cHook });

    TEST_ASSERT_TRUE(_afterI2cHookCalled);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1, Wire.beginCalls);
    TEST_ASSERT_TRUE(Wire.initialized);
    TEST_ASSERT_TRUE(gState.suspended);
    TEST_ASSERT_FALSE(wateringCtrl.isActive()); // suspension evaluated BEFORE recovery
    TEST_ASSERT_EQUAL_PTR(&ui.getScreenIdle(), ui._currentScreen);

    // 2. Active recovery suppresses scheduler._catchUpPending (scheduler.begin() runs AFTER wateringCtrl.begin())
    gState.suspended = false;
    gState.suspended_until = 0;
    TEST_ASSERT_TRUE(storage.save());
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));

    resetRamForReboot(bootUtc);

    bootSystem({ sysDisp, sysEnc, ui, sysRecoverI2C, nullptr });
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_FALSE(scheduler._catchUpPending);
    wateringCtrl.stop();

    // 3. Corrupt both NVS config slots while an active RecoveryState exists ->
    //    bootSystem() must refuse to resume watering, preserve partial history, and surface config-lost alert
    history.clear();
    rs.zone_dur_min[0] = 3;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));
    uint8_t bad[sizeof(AppConfigSlot)];
    memset(bad, 0xCC, sizeof(bad));
    prefs.putBytes("cfg", bad, sizeof(bad));
    prefs.putBytes("cfg_b", bad, sizeof(bad));
    resetRamForReboot(bootUtc);

    bootSystem({ sysDisp, sysEnc, ui, sysRecoverI2C, nullptr });
    TEST_ASSERT_TRUE(storage.configLoadFailed());
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    TEST_ASSERT_TRUE(ui.inSetup());
    TEST_ASSERT_EQUAL_PTR(&ui.getScreenInfo(), ui._currentScreen);
    TEST_ASSERT_TRUE(strstr(sysDisp._lcd.getRow(0), TXT_ERR_CFG_LOST_TITLE) != nullptr);

    // 4. tickSystem() advances subsystems without error
    advanceMockMillis(1000);
    tickSystem(ui);
}

static void test_clear_i2c_bus_stuck_sda_runs_nine_clocks(void) {
    // 1. Permanently stuck-LOW SDA (externally clamped) runs all 9 clocks and returns false
    memset(_mock_gpio, LOW, sizeof(_mock_gpio));
    memset(_mock_gpio_configured, 0, sizeof(_mock_gpio_configured));
    memset(_mock_gpio_ext_low, 0, sizeof(_mock_gpio_ext_low));
    memset(_mock_gpio_glitch_low, 0, sizeof(_mock_gpio_glitch_low));
    _mock_gpio_ext_low[PIN_SDA] = true;
    _mock_enforce_periman = true;
    Serial.reset();

    uint32_t usBefore = micros();
    bool ok = clearI2CBus();

    TEST_ASSERT_FALSE(ok);
    TEST_ASSERT_FALSE(_mock_gpio_glitch_low[PIN_SCL]);
    // 25 us settle + 9 * 50 us SCL clocks + 75 us STOP + 2000 us settle = 2550 us
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(2550UL, micros() - usBefore);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_I2C_SDA_STUCK) != std::string::npos);
#endif

    // 2. Permanently stuck-LOW SCL also returns false and logs TXT_LOG_I2C_SCL_STUCK
    _mock_gpio_ext_low[PIN_SDA] = false;
    _mock_gpio_ext_low[PIN_SCL] = true;
    Serial.reset();
    TEST_ASSERT_FALSE(clearI2CBus());
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_I2C_SCL_STUCK) != std::string::npos);
#endif

    _mock_gpio_ext_low[PIN_SCL] = false;
    _mock_enforce_periman = false;
}

struct MockMidReadI2cSlave {
    uint8_t byteVal;
    int     bitIdx;    // 7..0 = data bits, -1 = master ACK/NACK bit, -2 = idle (released)
    bool    slavePullingLow;

    void applySda() {
        if (bitIdx >= 0 && ((byteVal >> bitIdx) & 1U) == 0U) {
            slavePullingLow = true;
            _mock_gpio[PIN_SDA] = LOW;
        } else {
            slavePullingLow = false;
            // Open-drain pull-up releases SDA HIGH when master is not driving it LOW
            if (_mock_gpio_mode[PIN_SDA] == INPUT_PULLUP) {
                _mock_gpio[PIN_SDA] = HIGH;
            }
        }
    }
};

inline static MockMidReadI2cSlave _midReadSlave = { 0x26, 5, false };
static void _midReadSlaveHook(uint8_t pin, uint8_t prevVal, uint8_t newVal) {
    if (pin == PIN_SCL && prevVal == HIGH && newVal == LOW) {
        // Falling SCL clocks out the next bit from the mid-read slave
        if (_midReadSlave.bitIdx >= 0) {
            _midReadSlave.bitIdx--;
        } else if (_midReadSlave.bitIdx == -1) {
            // After master NACK rising edge, slave returns to idle
            _midReadSlave.bitIdx = -2;
        }
        _midReadSlave.applySda();
    } else if (pin == PIN_SDA && prevVal == LOW && newVal == HIGH) {
        // Master released SDA HIGH: if slave is holding 0, SDA stays LOW;
        // otherwise if SCL is HIGH this is a valid STOP and resets the slave to idle.
        if (_midReadSlave.slavePullingLow) {
            _mock_gpio[PIN_SDA] = LOW;
        } else if (_mock_gpio[PIN_SCL] == HIGH) {
            _midReadSlave.bitIdx = -2;
        }
    }
}

static void test_clear_i2c_bus_recovers_mid_read_ds3231_slave(void) {
    // 1. DS3231 stuck mid-read of 0x26 (0010_0110) starting on bit 5 ('1'), next bit 4 is '0'
    memset(_mock_gpio, LOW, sizeof(_mock_gpio));
    memset(_mock_gpio_configured, 0, sizeof(_mock_gpio_configured));
    memset(_mock_gpio_glitch_low, 0, sizeof(_mock_gpio_glitch_low));
    _midReadSlave = { 0x26, 5, false };
    _mock_gpio[PIN_SDA] = HIGH; // bit 5 of 0x26 is 1
    _mock_gpio_write_hook = _midReadSlaveHook;

    TEST_ASSERT_TRUE(clearI2CBus());
    TEST_ASSERT_EQUAL_INT(-2, _midReadSlave.bitIdx);
    TEST_ASSERT_EQUAL_UINT8(HIGH, digitalRead(PIN_SDA));
    TEST_ASSERT_EQUAL_UINT8(HIGH, digitalRead(PIN_SCL));

    // 2. Worst-case alternating bits 0xAA (1010_1010) starting on bit 7 ('1')
    memset(_mock_gpio, LOW, sizeof(_mock_gpio));
    memset(_mock_gpio_configured, 0, sizeof(_mock_gpio_configured));
    _midReadSlave = { 0xAA, 7, false };
    _mock_gpio[PIN_SDA] = HIGH;
    TEST_ASSERT_TRUE(clearI2CBus());
    TEST_ASSERT_EQUAL_INT(-2, _midReadSlave.bitIdx);
    TEST_ASSERT_EQUAL_UINT8(HIGH, digitalRead(PIN_SDA));
    TEST_ASSERT_EQUAL_UINT8(HIGH, digitalRead(PIN_SCL));

    _mock_gpio_write_hook = nullptr;
}

static void test_boot_power_outage_across_suspension_expiry_suppresses_slot_and_allows_manual_resume(void) {
    // 1. Outage spans suspension expiry at 08:05 (which suppressed 08:00), returning at 08:10:
    //    bootSystem() must stamp 08:00 so scheduler.update() does NOT retroactively fire 08:00.
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO; // 08:00, 20:00
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;
    const uint32_t suspEndUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 5, 0)).unixtime();
    const uint32_t bootUtc    = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 10, 0)).unixtime();
    gState.suspended = true;
    gState.suspended_until = suspEndUtc;
    TEST_ASSERT_TRUE(storage.save());

    resetRamForReboot(bootUtc);

    bootSystem({ sysDisp, sysEnc, ui, sysRecoverI2C, nullptr });
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0UL, gState.suspended_until);
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // 2. Same outage across 08:05 with an interrupted MANUAL cycle started at 07:55:
    //    stamping suppressed 08:00 BEFORE wateringCtrl.begin() prevents isCycleExpired() from
    //    treating suppressed 08:00 as a missed slot, so MANUAL recovery resumes cleanly!
    gState.suspended = true;
    gState.suspended_until = suspEndUtc;
    TEST_ASSERT_TRUE(storage.save());
    uint32_t zeroTr[MAX_SLOTS_PER_MODE] = {};
    storage.saveLastTriggers(zeroTr, MAX_SLOTS_PER_MODE);

    RecoveryState rs = {};
    rs.active = true;
    rs.start_unix_time = RTClock::localToUtc(DateTime(2026, 6, 15, 7, 55, 0)).unixtime();
    rs.queueLen = 1;
    rs.queuePos = 0;
    rs.queue[0] = { 0, 5UL * 60000UL };
    rs.trigger = WaterTrigger::MANUAL;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));

    resetRamForReboot(bootUtc);

    bootSystem({ sysDisp, sysEnc, ui, sysRecoverI2C, nullptr });
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::MANUAL, wateringCtrl.activeTrigger());
    wateringCtrl.stop();
}

static void test_terminal_real_ui_integration_set_time_import_and_clear_history(void) {
    // 1. Mock fidelity sanity: Preferences read-only open on nonexistent namespace fails (ESP_ERR_NVS_NOT_FOUND),
    //    and LittleFS enforces maxOpenFiles (default 5 on ESP32).
    Preferences pMissing;
    TEST_ASSERT_FALSE(pMissing.begin("no_such_ns", true));

    // Boot cleanly into Setup Wizard (fresh NVS, setup_done == false)
    const uint32_t bootUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime();
    resetRamForReboot(bootUtc);
    bootSystem({ sysDisp, sysEnc, ui, sysRecoverI2C, nullptr });
    TEST_ASSERT_TRUE(ui.inSetup());
    TEST_ASSERT_EQUAL_PTR(&ui.getScreenSetupWelcome(), ui._currentScreen);

    // Build a valid 72-hex config blob with setup_done = true to import via Serial
    AppState saved = gState;
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 5 };
    char validHex[sizeof(AppConfigBlob) * 2 + 1];
    storage.exportConfigHex(validHex, sizeof(validHex));
    gState = saved;

    // 2. import_config over Serial transitions real UI out of Setup Wizard directly to ScreenIdle
    Serial.reset();
    Serial.feedInput(std::string("import_config ") + validHex + "\r\n");
    while (Serial.available() > 0) {
        terminal.update();
    }
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_FALSE(ui.inSetup());
    TEST_ASSERT_EQUAL_PTR(&ui.getScreenIdle(), ui._currentScreen);

    // 3. set_time over Serial live-refreshes open real ScreenDateEdit and ScreenTimeEdit
    ui.dispatchAction(MenuAction::dateEditRtc());
    TEST_ASSERT_EQUAL_PTR(&ui.getScreenDateEdit(), ui._currentScreen);
    Serial.reset();
    Serial.feedInput("set_time 2026-07-20 14:35:00\r\n");
    terminal.update();
    TEST_ASSERT_EQUAL_UINT16(2026, ui.getScreenDateEdit()._deYear);
    TEST_ASSERT_EQUAL_UINT8(7, ui.getScreenDateEdit()._deMonth);
    TEST_ASSERT_EQUAL_UINT8(20, ui.getScreenDateEdit()._deDay);
    TEST_ASSERT_TRUE(strstr(sysDisp._lcd.getRow(1), "2026") != nullptr);

    ui.getScreenTimeEdit().setup(TimeEditContext::RTC, 0, MenuID::DEF, false);
    ui.changeScreen(&ui.getScreenTimeEdit());
    Serial.reset();
    Serial.feedInput("set_time 2026-07-21 09:42:00\r\n");
    terminal.update();
    TEST_ASSERT_EQUAL_UINT8(9, ui.getScreenTimeEdit()._teHour);
    TEST_ASSERT_EQUAL_UINT8(42, ui.getScreenTimeEdit()._teMin);
    TEST_ASSERT_TRUE(strstr(sysDisp._lcd.getRow(1), "[09] : 42") != nullptr);

    // 4. clear_history over Serial clears history and returns real UI to ScreenIdle
    HistoryEntry he = { 2026, 7, 21, 9, 42, { 5, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(he);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    ui.goMenu(MenuID::HISTORICO);
    TEST_ASSERT_EQUAL_PTR(&ui.getScreenMenu(), ui._currentScreen);
    Serial.reset();
    Serial.feedInput("clear_history\r\n");
    terminal.update();
    Serial.feedInput("y\r\n");
    terminal.update();
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_EQUAL_PTR(&ui.getScreenIdle(), ui._currentScreen);

    // 5. stop over Serial aborts active watering and lets real UI return cleanly
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    tickSystem(ui);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    Serial.reset();
    Serial.feedInput("stop\r\n");
    terminal.update();
    tickSystem(ui);
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));

    // 6. Verify LittleFS open-file handle cap (maxOpenFiles = 5) and RAII release
    {
        File f1 = LittleFS.open("/t1.txt", "w");
        File f2 = LittleFS.open("/t2.txt", "w");
        File f3 = LittleFS.open("/t3.txt", "w");
        File f4 = LittleFS.open("/t4.txt", "w");
        File f5 = LittleFS.open("/t5.txt", "w");
        File f6 = LittleFS.open("/t6.txt", "w");
        TEST_ASSERT_TRUE((bool)f1);
        TEST_ASSERT_TRUE((bool)f5);
        TEST_ASSERT_FALSE((bool)f6); // 6th simultaneous handle rejected
        TEST_ASSERT_EQUAL_UINT32(5, (uint32_t)LittleFS.openFileCount);
    }
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)LittleFS.openFileCount);
}

static void test_factory_reset_power_loss_and_flash_failure_never_resurrect_history(void) {
    const uint32_t bootUtc = DateTime(2026, 7, 15, 7, 30, 0).unixtime();

    auto bootFresh = [&]() {
        resetRamForReboot(bootUtc);
        bootSystem({ sysDisp, sysEnc, ui, sysRecoverI2C, nullptr });
    };

    // Seed an active configured device with config, triggers, recovery state, and LittleFS history
    auto seedPopulatedDevice = [&]() {
        Preferences::resetStorage();
        LittleFS.reset();
        bootFresh();
        gState.setup_done = true;
        gState.mode = AppMode::INTENSO;
        gState.zones[0] = { "Zone 1", true, 10 };
        TEST_ASSERT_TRUE(storage.save());

        uint32_t tr[MAX_SLOTS_PER_MODE] = { bootUtc - 300U, 0, 0, 0 };
        storage.saveLastTriggers(tr, MAX_SLOTS_PER_MODE);

        RecoveryState rs = {};
        rs.active = true;
        rs.start_unix_time = bootUtc - 60UL;
        rs.queueLen = 1;
        rs.queuePos = 0;
        rs.queue[0] = { 0, 600000UL };
        rs.trigger = WaterTrigger::MANUAL;
        TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));

        HistoryEntry old1 = { 2026, 7, 10, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
        history.record(old1);
        LittleFS.files["/hist_pend.txt"] = "2026-07-11T08:00,M,6,0,0,0\r\n";
        TEST_ASSERT_TRUE(LittleFS.exists(HISTORY_FILE));
    };

    // 1. Power loss right after beginFactoryReset() (before history.clear() and storage.clear() ran):
    //    Reboot must enter clean Setup Wizard, never resume old recovery/triggers, and wipe both stores.
    seedPopulatedDevice();
    TEST_ASSERT_TRUE(storage.beginFactoryReset());
    LittleFS.end(); // simulate power loss before history.clear() ran

    bootFresh();
    TEST_ASSERT_FALSE(gState.setup_done);
    TEST_ASSERT_FALSE(storage.configLoadFailed());
    TEST_ASSERT_TRUE(ui.inSetup());
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_FALSE(LittleFS.exists(HISTORY_FILE));
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_FALSE(storage.isFactoryResetPending());
    TEST_ASSERT_FALSE(storage.isHistoryWipePending());
    TEST_ASSERT_FALSE(storage.hasHistoryData());

    // 2. Power loss after history.clear() succeeded, before storage.clear() ran:
    //    Reboot finishes storage.clear() cleanly without pausing WDT to format healthy empty FS.
    seedPopulatedDevice();
    TEST_ASSERT_TRUE(storage.beginFactoryReset());
    bool wiped = false;
    TEST_ASSERT_TRUE(history.clear(true, false, &wiped));
    TEST_ASSERT_TRUE(wiped);
    LittleFS.end(); // power loss before storage.clear()
    _mock_wdt_delete_calls = 0;
    _mock_wdt_reconfigure_calls = 0;

    bootFresh();
    TEST_ASSERT_EQUAL_UINT32(0, _mock_wdt_delete_calls);
    TEST_ASSERT_EQUAL_UINT32(0, _mock_wdt_reconfigure_calls);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)WDT_TIMEOUT_S * 1000UL, _mock_wdt_timeout_ms);
    TEST_ASSERT_FALSE(gState.setup_done);
    TEST_ASSERT_TRUE(ui.inSetup());
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_FALSE(storage.isFactoryResetPending());
    TEST_ASSERT_FALSE(storage.isHistoryWipePending());

    // 3. Factory reset during LittleFS removeFail + formatFail:
    //    Reboot enters clean Setup Wizard with History offline (zero resurrected history!).
    //    User completes setup and saves new settings; once LittleFS recovers, history.update()
    //    completes the pending wipe, preserves newly saved settings, and clears RST_PENDING_HIST.
    seedPopulatedDevice();
    LittleFS.removeFail = true;
    LittleFS.formatFail = true;
    ESP.reset();
    TEST_ASSERT_TRUE(ui.executeConfirmed(ConfirmAction::reset()));
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_TRUE(storage.isHistoryWipePending());

    // Reboot while flash fault persists -> clean setup, History offline, NO resurrected history
    setMockMillis(10000UL);
    bootFresh();
    TEST_ASSERT_FALSE(gState.setup_done);
    TEST_ASSERT_FALSE(storage.configLoadFailed());
    TEST_ASSERT_TRUE(ui.inSetup());
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_TRUE(storage.isHistoryWipePending());

    // User completes setup while LittleFS is still unavailable
    gState.mode = AppMode::FRACO;
    ui.completeSetup();
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_FALSE(ui.inSetup());

    // Transient flash fault clears; backoff retry wipes old files without touching new config
    LittleFS.removeFail = false;
    LittleFS.formatFail = false;
    advanceMockMillis(60000UL);
    history.update();
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_FALSE(LittleFS.exists(HISTORY_FILE));
    TEST_ASSERT_FALSE(LittleFS.exists("/hist_pend.txt"));
    TEST_ASSERT_FALSE(storage.isHistoryWipePending());

    // Subsequent reboot preserves the new post-reset config and clean empty history
    LittleFS.end();
    bootFresh();
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_EQUAL(AppMode::FRACO, gState.mode);
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
}

static void test_wire_begin_failure_avoids_core3_mutex_deadlock_and_recovers(void) {
    const uint32_t bootUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime();
    resetRamForReboot(bootUtc, true);
    Wire.simulateCore3MutexLeak = true;
    Wire.beginFail = true;
    _sysI2cState = {};

    // 1. Boot while Wire.begin() fails: Display, RTClock, and i2c_scan must NOT touch
    //    uninitialized TwoWire (which would leak TwoWire::lock in Core 3.x and deadlock Wire.end()).
    bootSystem({ sysDisp, sysEnc, ui, sysRecoverI2C, nullptr });
    TEST_ASSERT_FALSE(isI2cBusReady());
    TEST_ASSERT_FALSE(Wire.mutexLeaked);
    TEST_ASSERT_FALSE(Wire.deadlockDetected);
    TEST_ASSERT_TRUE(sysDisp.hasBusFault());
    TEST_ASSERT_FALSE(rtclock.isPresent());

    // 2. Drive i2c_scan and multiple Display::sync() / tickSystem() error cycles while Wire stays failed
    Serial.feedInput("i2c_scan\r\n");
    for (int i = 0; i < 4; i++) {
        advanceMockMillis(1500UL);
        tickSystem(ui);
    }
    TEST_ASSERT_FALSE(Wire.mutexLeaked);
    TEST_ASSERT_FALSE(Wire.deadlockDetected);
    // Recovery was triggered via Display::sync() without ever calling Wire.end() while !wireReady
    TEST_ASSERT_EQUAL_UINT32(0, Wire.endCalls);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(2, Wire.beginCalls);

    // 3. Once Wire.begin() can succeed again, throttled recovery re-initializes I2C, RTC, and LCD cleanly
    Wire.beginFail = false;
    advanceMockMillis(10000UL);
    for (int i = 0; i < 4; i++) {
        advanceMockMillis(1500UL);
        tickSystem(ui);
    }
    TEST_ASSERT_TRUE(isI2cBusReady());
    TEST_ASSERT_TRUE(Wire.initialized);
    TEST_ASSERT_FALSE(Wire.mutexLeaked);
    TEST_ASSERT_FALSE(Wire.deadlockDetected);
    TEST_ASSERT_FALSE(sysDisp.hasBusFault());
    TEST_ASSERT_TRUE(rtclock.isPresent());
    TEST_ASSERT_TRUE(gState.rtc_valid);
}

static void test_single_zone_custom_min_spacing_prevents_daily_slot_collision(void) {
    // Configure 1 enabled zone (5 min) and PERSONALIZADO with 2 slots spaced by computeMinCustomSpacing() (6 min)
    gState.setup_done = true;
    gState.mode = AppMode::PERSONALIZADO;
    gState.zones[0] = { "Z1", true, 5 };
    for (int z = 1; z < NUM_ZONES; z++) {
        gState.zones[z].enabled = false;
        gState.zones[z].duration_min = 0;
    }
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::EVERY_X_DAYS;
    cs.interval_days = 1;
    cs.slot_count = 2;

    // 5 min spacing (diff == zone_dur) must be rejected as overlapping
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 8, 5 };
    TEST_ASSERT_TRUE(hasCustomSlotOverlap(cs, computeMinCustomSpacing()));

    // 6 min spacing (zone_dur + 1 min margin) is accepted and both slots fire cleanly via tickSystem()
    cs.slots[1] = { 8, 6 };
    TEST_ASSERT_FALSE(hasCustomSlotOverlap(cs, computeMinCustomSpacing()));
    TEST_ASSERT_TRUE(storage.save());

    const uint32_t startUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 7, 59, 59)).unixtime();
    resetRamForReboot(startUtc);
    _sysI2cState = {};
    bootSystem({ sysDisp, sysEnc, ui, sysRecoverI2C, nullptr });

    // 08:00:00 -> Slot 0 fires
    advanceMockMillis(1000UL);
    mockRtc.advanceHardwareClock(DateTime(startUtc + 1UL));
    tickSystem(ui);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());

    // Advance past relay dead-time (20 ms) + 5 min watering -> Slot 0 finishes around 08:05:00.020
    advanceMockMillis(50UL);
    tickSystem(ui);
    TEST_ASSERT_EQUAL(WateringController::Phase::WATERING, wateringCtrl.phase());
    advanceMockMillis(5UL * 60000UL);
    mockRtc.advanceHardwareClock(DateTime(startUtc + 1UL + 300UL));
    tickSystem(ui);
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // 08:05:59 -> 08:06:00 -> Slot 1 fires cleanly with zero collision
    advanceMockMillis(59000UL);
    mockRtc.advanceHardwareClock(DateTime(startUtc + 1UL + 359UL));
    tickSystem(ui);
    advanceMockMillis(1000UL);
    mockRtc.advanceHardwareClock(DateTime(startUtc + 1UL + 360UL));
    tickSystem(ui);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_FALSE(scheduler.hasSkippedSlot());
}

static void test_wire_end_failure_avoids_core3_deadlock_and_boot_wire_fail_recovers_while_lcd_asleep(void) {
    // 1. Wire.end() failure in recoverI2CWith() must NOT call Wire.begin()/clk.begin() with
    //    freed Core 3.x TX/RX buffers (which would leak TwoWire::lock and deadlock).
    const uint32_t bootUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime();
    resetRamForReboot(bootUtc, true);
    Wire.simulateCore3MutexLeak = true;
    _sysI2cState = {};
    bootSystem({ sysDisp, sysEnc, ui, sysRecoverI2C, nullptr });
    TEST_ASSERT_TRUE(isI2cBusReady());
    TEST_ASSERT_TRUE(Wire.initialized);

    Wire.endFail = true;
    recoverI2CWith(sysDisp, rtclock, _sysI2cState);
    TEST_ASSERT_FALSE(isI2cBusReady());
    TEST_ASSERT_TRUE(_sysI2cState.wireEndPending);
    TEST_ASSERT_FALSE(Wire.mutexLeaked);
    TEST_ASSERT_FALSE(Wire.deadlockDetected);

    // Once Wire.end() can succeed again after the 10 s throttle, recovery retries Wire.end()
    // and cleanly restores I2C, RTC, and Display with zero mutex leaks.
    Wire.endFail = false;
    advanceMockMillis(10000UL);
    recoverI2CWith(sysDisp, rtclock, _sysI2cState);
    TEST_ASSERT_FALSE(_sysI2cState.wireEndPending);
    TEST_ASSERT_TRUE(isI2cBusReady());
    TEST_ASSERT_FALSE(Wire.mutexLeaked);
    TEST_ASSERT_FALSE(Wire.deadlockDetected);
    TEST_ASSERT_FALSE(sysDisp.hasBusFault());
    TEST_ASSERT_TRUE(rtclock.isPresent());

    // 2. Boot-time Wire.begin() failure (_hadHardwareRtc == false, !isI2cBusReady()) followed
    //    by LCD sleep must still recover via RTClock::_pollHotplug() after 10 x 30 s misses.
    resetRamForReboot(bootUtc, true);
    Wire.simulateCore3MutexLeak = true;
    Wire.beginFail = true;
    _sysI2cState = {};
    bootSystem({ sysDisp, sysEnc, ui, sysRecoverI2C, nullptr });
    TEST_ASSERT_FALSE(isI2cBusReady());
    TEST_ASSERT_FALSE(rtclock.isPresent());
    TEST_ASSERT_FALSE(gState.rtc_valid);

    // Force LCD asleep so Display::sync() is inactive (headless/sleeping unattended unit)
    sysDisp._displayOn = false;
    sysDisp._backlightOn = false;

    Wire.beginFail = false;
    for (int i = 0; i < 10; i++) {
        advanceMockMillis(30000UL);
        tickSystem(ui);
    }
    TEST_ASSERT_TRUE(isI2cBusReady());
    TEST_ASSERT_FALSE(Wire.mutexLeaked);
    TEST_ASSERT_FALSE(Wire.deadlockDetected);
    TEST_ASSERT_TRUE(rtclock.isPresent());
    TEST_ASSERT_TRUE(gState.rtc_valid);
}

};

void setUp(void) {
    resetAllTestMocks();
    _sysI2cState = {};
    digitalWrite(PIN_CLK, HIGH);
    digitalWrite(PIN_DT, HIGH);
    digitalWrite(PIN_SW, HIGH);
    rtclock = RTClock();
    storage = Storage();
    history = History();
    wateringCtrl = WateringController();
    scheduler = Scheduler();
    terminal = Terminal();
    storage.begin();
    sysDisp = Display();
    sysDisp.begin();
    UnitTestAccess::resetEncoder(sysEnc);
    UnitTestAccess::resetUi(ui);
}

void tearDown(void) {
    wateringCtrl.stop();
    TEST_ASSERT_EQUAL_UINT32(0, _mock_wdt_reset_while_paused);
    TEST_ASSERT_FALSE(_mock_wdt_paused);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)WDT_TIMEOUT_S * 1000UL, _mock_wdt_timeout_ms);
    TEST_ASSERT_TRUE(isWdtHealthy());
    if (!history.isExporting() && !history.isRotating()) {
        TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)LittleFS.openFileCount);
    }
}

int main(void) {
    UNITY_BEGIN();
    RUN_UT(test_init_relay_pins_safe_core3_periman);
    RUN_UT(test_clear_i2c_bus_preloads_scl_and_generates_stop);
    RUN_UT(test_recover_i2c_with_throttle_and_wraparound);
    RUN_UT(test_evaluate_boot_suspension_all_paths);
    RUN_UT(test_boot_system_full_order_and_recovery_invariants);
    RUN_UT(test_clear_i2c_bus_stuck_sda_runs_nine_clocks);
    RUN_UT(test_clear_i2c_bus_recovers_mid_read_ds3231_slave);
    RUN_UT(test_boot_power_outage_across_suspension_expiry_suppresses_slot_and_allows_manual_resume);
    RUN_UT(test_terminal_real_ui_integration_set_time_import_and_clear_history);
    RUN_UT(test_factory_reset_power_loss_and_flash_failure_never_resurrect_history);
    RUN_UT(test_wire_begin_failure_avoids_core3_mutex_deadlock_and_recovers);
    RUN_UT(test_single_zone_custom_min_spacing_prevents_daily_slot_collision);
    RUN_UT(test_wire_end_failure_avoids_core3_deadlock_and_boot_wire_fail_recovers_while_lcd_asleep);
    return UNITY_END();
}
