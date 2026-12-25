#define HAS_TERMINAL_AWARE_LOG 1
#include <unity.h>
#include <vector>
#include "TestCommon.h"
#include "../../test/mocks/TestCommon.cpp"
#include "../../src/AppState.cpp"
#include "../../src/Storage.cpp"

#include "RTClock.h"
#include "History.h"
#include "WateringController.h"
#include "Scheduler.h"
#include "Display.h"
#include "Encoder.h"
#include "UI.h"
#include "Terminal.h"

Display display;
static Encoder encoder(PIN_CLK, PIN_DT, PIN_SW);
UI ui(display, encoder);

#include "../../src/RTClock.cpp"
#include "../../src/History.cpp"
#include "../../src/WateringController.cpp"
#include "../../src/Scheduler.cpp"
#include "../../src/Display.cpp"
#include "../../src/Encoder.cpp"
#include "../../src/ui/MenuBuilder.cpp"
#include "../../src/ui/ScreenCommon.cpp"
#include "../../src/ui/ScreenEditors.cpp"
#include "../../src/ui/ScreenIdle.cpp"
#include "../../src/ui/ScreenMenu.cpp"
#include "../../src/ui/ScreenSetup.cpp"
#include "../../src/UI.cpp"
#include "../../src/Terminal.cpp"
#include "../../src/SystemBoot.cpp"

// ─────────────────────────────────────────────────────────
// Simulation helpers
// ─────────────────────────────────────────────────────────

static I2CRecoveryState _soakI2cState = {};

static void soakRecoverI2C() {
    recoverI2CWith(display, rtclock, _soakI2cState);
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

static void stepEncoderDetentCW() {
    auto driveQuad = [](uint8_t clk, uint8_t dt) {
        digitalWrite(PIN_CLK, clk ? HIGH : LOW);
        digitalWrite(PIN_DT,  dt  ? HIGH : LOW);
        Encoder::_isr();
    };
    driveQuad(1, 0);
    driveQuad(0, 0);
    driveQuad(0, 1);
    driveQuad(1, 1);
}

static void resetSystem() {
    resetAllTestMocks();
    Wire.enforceInitialized = true;
    _soakI2cState = {};
    digitalWrite(PIN_CLK, HIGH);
    digitalWrite(PIN_DT, HIGH);
    digitalWrite(PIN_SW, HIGH);

    rtclock = RTClock();
    storage = Storage();
    history = History();
    wateringCtrl = WateringController();
    scheduler = Scheduler();
    terminal = Terminal();
    display = Display();
    resetEncoder(encoder);
    resetUi(ui);

    bootSystem({ display, encoder, ui, soakRecoverI2C, nullptr });
}

// Simulates a full ESP32 power cycle preserving NVS (Preferences) and LittleFS,
// while resetting all RAM singletons and mock GPIOs/millis().
static void simulateReboot(uint32_t rtcUtcAtBoot, bool rtcPresent = true, bool rtcLostPower = false) {
    _mock_millis = 0;
    _mock_micros = 0;
    _mock_us_carry = 0;
    _mock_esp_timer_us = 0LL;
    _soakI2cState = {};
    LittleFS.end(); // Mirror real reboot: VFS starts unmounted until History::begin()
    memset(_mock_gpio, LOW, sizeof(_mock_gpio));
    memset(_mock_gpio_mode, 0, sizeof(_mock_gpio_mode));
    memset(_mock_gpio_configured, 0, sizeof(_mock_gpio_configured));
    memset(_mock_gpio_ext_low, 0, sizeof(_mock_gpio_ext_low));
    memset(_mock_gpio_glitch_low, 0, sizeof(_mock_gpio_glitch_low));
    memset(_mock_gpio_glitch_high, 0, sizeof(_mock_gpio_glitch_high));
    _mock_enforce_periman = true;
    digitalWrite(PIN_CLK, HIGH);
    digitalWrite(PIN_DT, HIGH);
    digitalWrite(PIN_SW, HIGH);
    Serial.reset();
    Wire.reset();
    Wire.enforceInitialized = true;
    ESP.reset();
    _log_suspended = false;
    _log_suppressed_total = 0;
    _log_suppressed_warn_err = 0;

    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = rtcPresent;
    mockRtc.mockLostPower = rtcLostPower;
    mockRtc.mockI2cReadFail = false;
    mockRtc.advanceHardwareClock(DateTime(rtcUtcAtBoot));

    storage = Storage();
    history = History();
    wateringCtrl = WateringController();
    scheduler = Scheduler();
    terminal = Terminal();
    display = Display();
    resetEncoder(encoder);
    resetUi(ui);

    bootSystem({ display, encoder, ui, soakRecoverI2C, nullptr });
}

static void stepLoopOnce(uint32_t stepMs) {
    advanceMockMillis(stepMs);
    // Advance mock DS3231 hardware clock in sync with simulated time
    // (handled by caller updating rtclock._rtc when needed or via _rtcUnix tracking)
    tickSystem(ui);
}

static void assertRelaySafetyInvariants(uint32_t& activeZoneTicksSec, uint32_t stepSec, uint8_t& lastActiveZone) {
    const uint8_t pins[NUM_ZONES] = { PIN_RELAY_1, PIN_RELAY_2, PIN_RELAY_3, PIN_RELAY_4 };
    uint8_t onCount = 0;
    uint8_t onZone = 0xFF;
    for (uint8_t i = 0; i < NUM_ZONES; i++) {
        if (digitalRead(pins[i]) == RELAY_ON) {
            onCount++;
            onZone = i;
        }
    }
    TEST_ASSERT_LESS_OR_EQUAL_UINT8(1, onCount);
    if (wateringCtrl.phase() != WateringController::Phase::WATERING) {
        TEST_ASSERT_EQUAL_UINT8(0, onCount);
        activeZoneTicksSec = 0;
        lastActiveZone = 0xFF;
    } else {
        TEST_ASSERT_EQUAL_UINT8(1, onCount);
        if (onZone != lastActiveZone) {
            activeZoneTicksSec = stepSec;
            lastActiveZone = onZone;
        } else {
            activeZoneTicksSec += stepSec;
        }
        // Hard safety cap: never exceed 20 minutes (+ step tolerance)
        TEST_ASSERT_LESS_OR_EQUAL_UINT32(20UL * 60UL + stepSec, activeZoneTicksSec);
    }
}

// ─────────────────────────────────────────────────────────
// 1. Exhaustive 32-bit millis() wraparound across all modules
// ─────────────────────────────────────────────────────────
static void test_wraparound_49_day_millis_all_subsystems(void) {
    gState.setup_done = true;
    gState.backlight_timeout_ms = 120000UL;
    gState.zones[0] = { "Z1", true, 1 };
    gState.zones[1] = { "Z2", true, 1 };
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    storage.save();

    // Start 2048 us before 32-bit micros() wraparound and 256 ms before millis() wraparound
    setMockMillis(0xFFFFFF00UL);
    setMockMicros(0xFFFFF800UL);

    // 1. Encoder 4-state quadrature across micros() wrap & button debounce across millis() wrap
    auto driveQuad = [](uint8_t clk, uint8_t dt) {
        digitalWrite(PIN_CLK, clk ? HIGH : LOW);
        digitalWrite(PIN_DT,  dt  ? HIGH : LOW);
        Encoder::_isr();
    };
    auto stepDetentCW = [&]() {
        driveQuad(1, 0);
        driveQuad(0, 0);
        driveQuad(0, 1);
        driveQuad(1, 1);
    };

    digitalWrite(PIN_CLK, HIGH);
    digitalWrite(PIN_DT, HIGH);
    encoder.begin();
    stepDetentCW(); // at 0xFFFFF800 -> _delta = 1
    TEST_ASSERT_EQUAL_INT16(1, encoder._delta);
    advanceMockMicros(1000UL); // 0xFFFFFBE8 -> rising-edge bounce must self-cancel
    driveQuad(0, 1);
    driveQuad(1, 1);
    TEST_ASSERT_EQUAL_INT16(1, encoder._delta);
    advanceMockMicros(2000UL); // wraps past 0xFFFFFFFF -> ~0x000003B8 -> second detent accepted
    stepDetentCW();
    TEST_ASSERT_EQUAL_INT16(2, encoder._delta);
    advanceMockMicros(500UL); // post-wrap EMI glitch must self-cancel
    driveQuad(0, 1);
    driveQuad(1, 1);
    TEST_ASSERT_EQUAL_INT16(2, encoder._delta);
    advanceMockMicros(2000UL); // post-wrap third detent accepted
    stepDetentCW();
    TEST_ASSERT_EQUAL_INT8(3, encoder.getRotation());

    // Verify quadrature never locks out if a detent straddles 32-bit micros() wrap
    setMockMicros(0xFFFFFF80UL);
    driveQuad(1, 0);
    driveQuad(0, 0);
    advanceMockMicros(300UL); // wraps across 0xFFFFFFFF -> 0x000000AC
    driveQuad(0, 1);
    driveQuad(1, 1);
    TEST_ASSERT_EQUAL_INT8(1, encoder.getRotation());
    (void)encoder.getRotation();

    // Verify Encoder::getRotation() 100 ms idle detent resync across 32-bit millis() wraparound
    setMockMillis(0xFFFFFFC0UL);
    (void)encoder.getRotation();
    driveQuad(1, 0);
    driveQuad(0, 0);
    driveQuad(1, 0);
    driveQuad(1, 1); // back at rest state 0x03
    // Simulate a stray half-detent leaving _qem_accum != 0 at rest state 0x03
    encoder._qem_accum = 2;
    (void)encoder.getRotation(); // records _last_seq_ms = 0xFFFFFFC0
    advanceMockMillis(50UL);     // wraps to 0xFFFFFFF2 (< 100 ms elapsed)
    (void)encoder.getRotation();
    TEST_ASSERT_EQUAL_INT8(2, encoder._qem_accum);
    advanceMockMillis(70UL);     // wraps past 0xFFFFFFFF -> 0x00000038 (>= 100 ms elapsed)
    (void)encoder.getRotation();
    TEST_ASSERT_EQUAL_INT8(0, encoder._qem_accum);
    setMockMillis(0xFFFFFF00UL);

    digitalWrite(PIN_SW, LOW);
    TEST_ASSERT_FALSE(encoder.getClick());
    advanceMockMillis(20); // 0xFFFFFF14
    TEST_ASSERT_FALSE(encoder.getClick());
    advanceMockMillis(250); // wrapped to ~0x0000000E
    TEST_ASSERT_TRUE(encoder.getClick());
    TEST_ASSERT_FALSE(encoder.getClick()); // held button must not double-trigger
    digitalWrite(PIN_SW, HIGH);
    advanceMockMillis(60);
    TEST_ASSERT_FALSE(encoder.getClick());

    // 2. RTClock SW clock & 30s hardware poll & set() near wrap
    setMockMillis(0xFFFFF000UL);
    rtclock.begin();
    rtclock.set(2026, 6, 15, 10, 0, 0);
    uint32_t startUnix = gState.now.unix;
    mockRtc.adjust(DateTime(startUnix + 31));
    // Step across 0xFFFFFFFF -> 0x00000000+ in 1s increments for 35 seconds
    for (int s = 1; s <= 35; s++) {
        advanceMockMillis(1000);
        if (s == 31) {
            mockRtc.adjust(DateTime(startUnix + 31));
        } else {
            mockRtc.adjust(DateTime(startUnix + s));
        }
        rtclock.update();
    }
    TEST_ASSERT_EQUAL_UINT32(startUnix + 35, gState.now.unix);

    // Call RTClock::set() right after wrap (millis() == 100 -> millis() - 30000 underflow)
    // while keeping 64-bit esp_timer_get_time() strictly monotonic (as on real ESP32).
    const uint64_t upBeforeWrapSet = getUptimeMs();
    setMockMillisKeepUptime(100);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(upBeforeWrapSet, getUptimeMs());
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 5, 0));
    advanceMockMillis(500);
    mockRtc.adjust(DateTime(gState.now.unix + 1));
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT32(10, gState.now.hour);

    // 3. Display sync(), 60s full refresh, 10s->60s->300s backoff, and 6h periodic recover across wrap
    setMockMillis(0xFFFFE000UL);
    display.begin();
    display.setRows("A0", "A1", "A2", "A3");
    advanceMockMillis(10000); // wrapped to ~0x00000710
    display._lcd.clear();     // simulate glitch
    advanceMockMillis(60000);
    display.sync();
    TEST_ASSERT_EQUAL_STRING("A0                  ", display._lcd.getRow(0));

    setMockMillis(0xFFFFF000UL);
    display.begin();
    advanceMockMillis(6UL * 3600UL * 1000UL - 1000UL); // 6h minus 1s across wrap
    TEST_ASSERT_FALSE(display.needsPeriodicRecover());
    advanceMockMillis(1000UL);
    TEST_ASSERT_TRUE(display.needsPeriodicRecover());
    display.recover(true);
    TEST_ASSERT_FALSE(display.needsPeriodicRecover());

    setMockMillis(0xFFFFF000UL);
    uint8_t cbCalls = 0;
    static uint8_t* cbPtr = nullptr;
    cbPtr = &cbCalls;
    display.setErrorCallback([]() { (*cbPtr)++; });
    display._lcd.mockI2cError = 1;
    for (int i = 0; i < 3; i++) display.setRows("E0", "E1", "E2", "E3"); // attempt 1 -> 10s cooldown
    TEST_ASSERT_EQUAL_UINT8(1, cbCalls);
    advanceMockMillis(5000); // inside 10s cooldown across wrap (~0x00000388)
    for (int i = 0; i < 3; i++) display.setRows("E0", "E1", "E2", "E3");
    TEST_ASSERT_EQUAL_UINT8(1, cbCalls);
    advanceMockMillis(6000); // past 10s cooldown -> attempt 2 -> 60s cooldown
    for (int i = 0; i < 3; i++) display.setRows("E0", "E1", "E2", "E3");
    TEST_ASSERT_EQUAL_UINT8(2, cbCalls);
    advanceMockMillis(59000); // inside 60s cooldown
    for (int i = 0; i < 3; i++) display.setRows("E0", "E1", "E2", "E3");
    TEST_ASSERT_EQUAL_UINT8(2, cbCalls);
    advanceMockMillis(2000); // past 60s cooldown -> attempt 3 -> 300s cooldown
    for (int i = 0; i < 3; i++) display.setRows("E0", "E1", "E2", "E3");
    TEST_ASSERT_EQUAL_UINT8(3, cbCalls);
    advanceMockMillis(299000); // inside 300s cooldown
    for (int i = 0; i < 3; i++) display.setRows("E0", "E1", "E2", "E3");
    TEST_ASSERT_EQUAL_UINT8(3, cbCalls);
    advanceMockMillis(2000); // past 300s cooldown -> attempt 4
    for (int i = 0; i < 3; i++) display.setRows("E0", "E1", "E2", "E3");
    TEST_ASSERT_EQUAL_UINT8(4, cbCalls);
    display._lcd.mockI2cError = 0;
    display.setErrorCallback(soakRecoverI2C);
    display.recover(true);

    // 4. UI idle timeout (30s), backlightOff (120s), displayOff (140s), 49.7d sleep stability, and wake
    setMockMillis(0xFFFFF000UL);
    ui.begin();
    ui.goMenu(MenuID::MAIN);
    ui.update();
    TEST_ASSERT_TRUE(display.isBacklightOn());
    TEST_ASSERT_TRUE(display.isDisplayOn());

    advanceMockMillis(30000UL); // wrapped past 0 -> returns to Idle
    ui.update();
    TEST_ASSERT_EQUAL_PTR(&ui.getScreenIdle(), ui._currentScreen);

    advanceMockMillis(90000UL); // 120s total -> backlight OFF
    ui.update();
    TEST_ASSERT_FALSE(display.isBacklightOn());
    TEST_ASSERT_TRUE(display.isDisplayOn());

    advanceMockMillis(20000UL); // 140s total -> display OFF
    ui.update();
    TEST_ASSERT_FALSE(display.isDisplayOn());

    // Advance past a full 32-bit wrap while asleep -> must stay OFF cleanly, then wake on rotation
    advanceMockMillis(0xFFFF0000UL);
    ui.update();
    TEST_ASSERT_FALSE(display.isBacklightOn());
    TEST_ASSERT_FALSE(display.isDisplayOn());
    advanceMockMicros(3000UL);
    stepDetentCW();
    ui.update();
    TEST_ASSERT_TRUE(display.isBacklightOn());
    TEST_ASSERT_TRUE(display.isDisplayOn());

    // 5. Terminal pending clear_history timeout across wrap
    HistoryEntry seedHist = { 2026, 6, 15, 8, 0, { 1, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(seedHist);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    setMockMillis(0xFFFFE000UL);
    Serial.reset();
    Serial.feedInput("clear_history\n");
    terminal.update();
    TEST_ASSERT_TRUE(terminal._pendingClearHistory);
    advanceMockMillis(29000UL); // wrapped
    terminal.update();
    TEST_ASSERT_TRUE(terminal._pendingClearHistory);
    advanceMockMillis(2000UL);
    terminal.update();
    TEST_ASSERT_FALSE(terminal._pendingClearHistory);

    // 6. WateringController wraparound across every timer without mutating private timestamps:
    //    6a. Idle 1s EMI pin refresh across wrap
    wateringCtrl.stop();
    setMockMillis(0xFFFFFF00UL);
    wateringCtrl.begin();
    digitalWrite(PIN_RELAY_1, RELAY_ON);
    advanceMockMillis(1000UL); // crosses 0xFFFFFFFF -> 0x000002E8
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));

    //    6b. Relay dead-time across wrap (0xFFFFFFF0 -> 0x00000008)
    history.clear();
    setMockMillis(0xFFFFFFF0UL); // 16 ms before wrap!
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME);
    advanceMockMillis(RELAY_DEADTIME_MS + 4); // crosses 0xFFFFFFFF -> 0x00000008
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));
    wateringCtrl.stop();

    //    6c. Active 1s EMI pin refresh and Zone 0 duration across wrap
    history.clear();
    setMockMillis(0xFFFFFC00UL); // 1024 ms before wrap
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(RELAY_DEADTIME_MS + 4); // 0xFFFFFC18 (1000 ms before wrap)
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));
    digitalWrite(PIN_RELAY_2, RELAY_ON);
    advanceMockMillis(1000UL); // lands at 0x00000000 (crosses wrap during 1s EMI refresh)
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_2));
    advanceMockMillis(59000UL);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(gState.watering.is_waiting);
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    wateringCtrl.stop();

    //    6d. Full natural 2-zone run where Zone 0 completes pre-wrap so 5s inter-zone wait
    //        (including 1s wait-state EMI refresh) and Zone 1 start cross 0xFFFFFFFF naturally
    history.clear();
    setMockMillis(0xFFFF1400UL); // 60416 ms before wrap
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(RELAY_DEADTIME_MS + 4); // 0xFFFF1418 (60392 ms before wrap)
    wateringCtrl.update();
    for (int s = 0; s < 59; s++) {
        advanceMockMillis(1000UL);
        wateringCtrl.update();
    }
    advanceMockMillis(1000UL); // 0xFFFFFE80 (384 ms before wrap) -> enters inter-zone wait pre-wrap
    wateringCtrl.update();
    TEST_ASSERT_TRUE(gState.watering.is_waiting);
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));

    // Inject EMI glitch during inter-zone wait and cross 0xFFFFFFFF -> 1s refresh repairs it
    digitalWrite(PIN_RELAY_1, RELAY_ON);
    advanceMockMillis(1000UL); // crosses 0xFFFFFFFF -> 0x00000268
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));

    // Finish remaining 5s inter-zone wait & Zone 1 dead-time, then complete Zone 1
    advanceMockMillis(ZONE_WAIT_DELAY_MS - 1000UL + 10UL);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME);
    advanceMockMillis(RELAY_DEADTIME_MS + 5);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_2));

    advanceMockMillis(60000UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_2));
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    //    6e. 2-minute mid-zone NVS recovery checkpoint across 32-bit millis() wraparound
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    setMockMillis(0xFFFF0000UL); // ~65.5 s before wrap
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(RELAY_DEADTIME_MS + 4);
    wateringCtrl.update();
    advanceMockMillis((uint32_t)RECOVERY_CHECKPOINT_MIN * 60000UL + 50UL); // crosses 0xFFFFFFFF -> 0x0000D4ED
    wateringCtrl.update();
    RecoveryState ckpt = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(ckpt));
    TEST_ASSERT_TRUE(ckpt.active);
    TEST_ASSERT_EQUAL_UINT8(RECOVERY_CHECKPOINT_MIN, ckpt.zone_dur_min[0]);
    wateringCtrl.stop();

    //    7. Storage retry backoff, History remount backoff & export stall timeout, and
    //       UI post-watering EMI recovery across 32-bit millis() wraparound
    setMockMillis(0xFFFFF000UL); // 4096 ms before wrap
    Preferences::writeFail = true;
    gState.mode = AppMode::FRACO;
    TEST_ASSERT_FALSE(storage.save());
    TEST_ASSERT_TRUE(storage.hasPendingSave());
    Preferences::writeFail = false;
    advanceMockMillis(4900UL); // wrapped past 0xFFFFFFFF -> 0x00000324 (< 5 s backoff)
    storage.update();
    TEST_ASSERT_TRUE(storage.hasPendingSave());
    advanceMockMillis(200UL);  // >= 5 s backoff across wrap -> commits cleanly
    storage.update();
    TEST_ASSERT_FALSE(storage.hasPendingSave());

    // History remount backoff (60 s) across wrap
    setMockMillis(0xFFFF8000UL);
    LittleFS.end();
    LittleFS.mountFail = true;
    history = History();
    TEST_ASSERT_FALSE(history.begin(false));
    LittleFS.mountFail = false;
    advanceMockMillis(59000UL); // crossed wrap, still < 60 s
    history.update();
    TEST_ASSERT_FALSE(history.isReady());
    advanceMockMillis(2000UL);  // >= 60 s across wrap -> remounts cleanly
    history.update();
    TEST_ASSERT_TRUE(history.isReady());

    // History CSV export stall timeout (EXPORT_STALL_TIMEOUT_MS = 15 s) across wrap
    gState.rtc_valid = true;
    HistoryEntry expEntry = { 2026, 6, 15, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(expEntry);
    setMockMillis(0xFFFFE000UL);
    TEST_ASSERT_TRUE(history.startExport(false));
    Serial.mockAvailableForWrite = 0; // simulate stalled TX buffer
    advanceMockMillis(EXPORT_STALL_TIMEOUT_MS - 100UL); // crossed wrap, < 15 s
    history.update();
    TEST_ASSERT_TRUE(history.isExporting());
    advanceMockMillis(200UL); // >= 15 s across wrap -> cancels export and restores logs
    history.update();
    TEST_ASSERT_FALSE(history.isExporting());
    Serial.mockAvailableForWrite = 512;

    // UI post-watering LCD EMI recovery timer (2 s) across wrap
    setMockMillis(0xFFFFFC00UL); // 1024 ms before wrap
    ui.goIdle();
    const uint32_t recSeqBefore = display._recoverExecSeq;
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    ui.update();
    wateringCtrl.stop();
    ui.update();
    advanceMockMillis(POST_WATERING_LCD_RECOVER_MS + 100UL); // crosses wrap
    ui.update();
    TEST_ASSERT_EQUAL_UINT32(recSeqBefore + 1UL, display._recoverExecSeq);
}

// ─────────────────────────────────────────────────────────
// 2. 520-day continuous soak test (regular usage, all modes,
//    leap day, DST fall-back & spring-forward, 10x millis() wrap,
//    and LittleFS history rotation > 1500 entries)
// ─────────────────────────────────────────────────────────
static void test_soak_520_days_regular_usage_all_modes_dst_leap_and_rotations(void) {
    gState.setup_done = true;
    gState.auto_dst = true;
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1] = { "Z2", true, 4 };
    gState.zones[2] = { "Z3", true, 3 };
    gState.zones[3] = { "Z4", false, 0 };
    gState.mode = AppMode::INTENSO;
    storage.save();

    // Start 2027-09-01 00:00:00 local (UTC+1 summer DST -> 2027-08-31 23:00:00 UTC)
    DateTime startUtc = RTClock::localToUtc(DateTime(2027, 9, 1, 0, 0, 0));
    uint32_t simUtc = startUtc.unixtime();
    mockRtc.adjust(DateTime(simUtc));
    rtclock.begin();
    scheduler.begin();
    ui.goIdle();

    uint32_t totalCycles = 0;
    uint32_t prevCycleStartUtc = 0;
    uint32_t activeZoneTicksSec = 0;
    uint8_t  lastActiveZone = 0xFF;
    bool     wasActive = false;

    uint32_t leapDayCycles = 0;
    uint32_t oct2027DstCycles = 0;
    uint32_t mar2028DstCycles = 0;
    uint32_t oct2028DstCycles = 0;
    uint32_t suspendedCycles = 0;
    bool     suspendStarted = false;
    bool     suspendEnded = false;

    // 520 days total -> triggers ~1,632 cycles, exceeding HISTORY_MAX_ENTRIES (1500)
    const uint32_t totalDays = 520;
    const uint32_t endUtc = simUtc + totalDays * 86400UL;
    uint32_t subSecMsAcc = 0;
    uint32_t lastCheckedDay = 0;
    bool     isDstMonth = false;

    while (simUtc < endUtc) {
        uint32_t curUtcDay = simUtc / 86400UL;
        if (curUtcDay != lastCheckedDay) {
            lastCheckedDay = curUtcDay;
            uint8_t m = DateTime(simUtc).month();
            isDstMonth = (m == 3 || m == 10);
        }

        // Choose adaptive step:
        // - 20 ms during relay dead-time
        // - 1 s during active watering, history rotation/export, or Mar/Oct DST windows (00:25-02:05 UTC)
        // - 30 s during quiet idle (hits :00 and :30 of every minute & exact 30s RTC polls)
        uint32_t stepMs = 30000UL;
        if (wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME) {
            stepMs = 20UL;
        } else if (wateringCtrl.isActive() ||
                   history._rotState != History::RotState::IDLE ||
                   history._exportState != History::ExportState::IDLE) {
            stepMs = 1000UL;
        } else if (isDstMonth) {
            uint32_t todUtc = simUtc % 86400UL;
            if (todUtc >= 1500UL && todUtc < 7500UL) {
                stepMs = 1000UL;
            }
        }

        // Advance simulation time and hardware RTC
        uint32_t prevMs = millis();
        uint32_t newMs = prevMs + stepMs;
        // Track whole seconds elapsed cleanly across sub-second dead-time steps without losing remainder
        subSecMsAcc += stepMs;
        if (subSecMsAcc >= 1000UL) {
            simUtc += subSecMsAcc / 1000UL;
            subSecMsAcc %= 1000UL;
        }
        (void)newMs;

        mockRtc.adjust(DateTime(simUtc));
        stepLoopOnce(stepMs);

        // Mode schedule transitions across the 520-day horizon:
        uint32_t dayNum = (simUtc - startUtc.unixtime()) / 86400UL;
        if (dayNum == 250 && gState.mode == AppMode::INTENSO) {
            // Switch to MEDIO (2x/day)
            gState.mode = AppMode::MEDIO;
            storage.save();
            scheduler.onModeChanged(false);
        } else if (dayNum == 270 && !suspendStarted && !wateringCtrl.isActive() && !gState.suspended) {
            // Suspend for 4 days
            suspendStarted = true;
            gState.suspended = true;
            gState.suspended_until = simUtc + 4UL * 86400UL;
            storage.save();
        } else if (dayNum == 276 && gState.suspended == false) {
            suspendEnded = true;
        } else if (dayNum == 300 && gState.mode == AppMode::MEDIO) {
            // Switch to FRACO (1x/day)
            gState.mode = AppMode::FRACO;
            storage.save();
            scheduler.onModeChanged(false);
        } else if (dayNum == 330 && gState.mode == AppMode::FRACO) {
            // Switch to PERSONALIZADO: 4 cycles/day every 1 day, anchored to the Oct 2028 EU DST fall-back
            // repeated local hour (00:30 UTC -> 01:30 at TZ=0, 02:30 at TZ=+1, 00:30 at TZ=-1).
            ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
            const DateTime fallbackLoc = RTClock::utcToLocal(DateTime(2028, 10, 29, 0, 30, 0));
            const uint8_t baseH = fallbackLoc.hour();
            cs.slot_count = 4;
            cs.interval_days = 1;
            cs.day_pattern = DayPattern::EVERY_X_DAYS;
            cs.slots[0] = { baseH, 30 };
            cs.slots[1] = { (uint8_t)((baseH + 6U) % 24U), 30 };
            cs.slots[2] = { (uint8_t)((baseH + 12U) % 24U), 30 };
            cs.slots[3] = { (uint8_t)((baseH + 18U) % 24U), 30 };
            sortCustomSlots(cs);
            gState.mode = AppMode::PERSONALIZADO;
            storage.save();
            scheduler.onModeChanged(false);
        }

        // Track cycle starts and double-watering invariants
        bool isActive = wateringCtrl.isActive();
        if (isActive && !wasActive) {
            totalCycles++;
            // Two AUTO cycles must never fire back-to-back within 30 minutes
            if (prevCycleStartUtc > 0) {
                TEST_ASSERT_GREATER_OR_EQUAL_UINT32(1800UL, simUtc - prevCycleStartUtc);
            }
            prevCycleStartUtc = simUtc;

            DateTime loc = RTClock::utcToLocal(DateTime(simUtc));
            if (loc.year() == 2028 && loc.month() == 2 && loc.day() == 29) leapDayCycles++;
            if (loc.year() == 2027 && loc.month() == 10 && loc.day() == 31) oct2027DstCycles++;
            if (loc.year() == 2028 && loc.month() == 3 && loc.day() == 26) mar2028DstCycles++;
            if (loc.year() == 2028 && loc.month() == 10 && loc.day() == 29) oct2028DstCycles++;
            if (gState.suspended) suspendedCycles++;
        }
        wasActive = isActive;

        assertRelaySafetyInvariants(activeZoneTicksSec, (stepMs >= 1000UL) ? (stepMs / 1000UL) : 1UL, lastActiveZone);

        // Keep mock Serial buffer bounded during long soak
        if (Serial.outputBuffer.size() > 16384) {
            Serial.outputBuffer.clear();
        }
    }

    // Drain any final active cycle or pending history rotation
    uint32_t drainGuard = 3600;
    while ((wateringCtrl.isActive() || history._rotState != History::RotState::IDLE) && drainGuard-- > 0) {
        uint32_t sMs = (wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME) ? 20UL : 1000UL;
        if (sMs == 1000UL) simUtc++;
        mockRtc.adjust(DateTime(simUtc));
        stepLoopOnce(sMs);
        assertRelaySafetyInvariants(activeZoneTicksSec, 1UL, lastActiveZone);
    }
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(History::RotState::IDLE, history._rotState);

    // Verify expected DST, leap day, and suspension counts
    TEST_ASSERT_TRUE(suspendStarted);
    TEST_ASSERT_TRUE(suspendEnded);
    TEST_ASSERT_EQUAL_UINT32(0, suspendedCycles);
    TEST_ASSERT_EQUAL_UINT32(3, leapDayCycles);    // INTENSO on 2028-02-29
    TEST_ASSERT_EQUAL_UINT32(3, oct2027DstCycles); // INTENSO on fall-back day -> no duplicates
    TEST_ASSERT_EQUAL_UINT32(3, mar2028DstCycles); // INTENSO on spring-forward day -> all 3
    TEST_ASSERT_EQUAL_UINT32(4, oct2028DstCycles); // PERSONALIZADO with 01:30 slot on Oct 2028 fall-back -> 4, NOT 5!
    TEST_ASSERT_GREATER_THAN_UINT32(1500UL, totalCycles);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(520ULL * 86400ULL, getUptimeSeconds());

    // Verify LittleFS history rotated cleanly and survives reboot reload intact
    uint16_t preRebootCount = history.entryCount();
    TEST_ASSERT_LESS_OR_EQUAL_UINT16(HISTORY_MAX_ENTRIES, preRebootCount);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT16(HISTORY_MAX_ENTRIES - (HISTORY_MAX_ENTRIES / 10), preRebootCount);

    HistoryEntry lastBefore[HISTORY_DISPLAY] = {};
    uint8_t nBefore = history.readLast(HISTORY_DISPLAY, lastBefore);
    TEST_ASSERT_EQUAL_UINT8(HISTORY_DISPLAY, nBefore);

    simulateReboot(simUtc, true, false);
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_EQUAL_UINT16(preRebootCount, history.entryCount());
    HistoryEntry lastAfter[HISTORY_DISPLAY] = {};
    uint8_t nAfter = history.readLast(HISTORY_DISPLAY, lastAfter);
    TEST_ASSERT_EQUAL_UINT8(nBefore, nAfter);
    for (uint8_t i = 0; i < nAfter; i++) {
        TEST_ASSERT_EQUAL_UINT16(lastBefore[i].year, lastAfter[i].year);
        TEST_ASSERT_EQUAL_UINT8(lastBefore[i].month, lastAfter[i].month);
        TEST_ASSERT_EQUAL_UINT8(lastBefore[i].day, lastAfter[i].day);
        TEST_ASSERT_EQUAL_UINT8(lastBefore[i].hour, lastAfter[i].hour);
        TEST_ASSERT_EQUAL_UINT8(lastBefore[i].min, lastAfter[i].min);
    }
}

// ─────────────────────────────────────────────────────────
// 3. Double-watering & edge-case regression scenarios (isolated)
// ─────────────────────────────────────────────────────────
static void setupCommonZones(void) {
    gState.setup_done = true;
    gState.auto_dst = true;
    gState.zones[0] = { "Z1", true, 6 };
    gState.zones[1] = { "Z2", true, 6 };
    gState.zones[2] = { "Z3", true, 6 };
    gState.zones[3] = { "Z4", false, 0 };
    storage.save();
}

// A. October DST fall-back repeated hour + reboot inside repeated hour must NOT double-water
static void test_soak_dst_fallback_reboot_no_double_water(void) {
    setupCommonZones();
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 1;
    cs.interval_days = 1;
    cs.day_pattern = DayPattern::DAILY;
    const DateTime fallSlot30Local = RTClock::utcToLocal(DateTime(2026, 10, 25, 0, 30, 0));
    cs.slots[0] = { fallSlot30Local.hour(), fallSlot30Local.minute() };
    gState.mode = AppMode::PERSONALIZADO;
    storage.save();

    // 2026-10-25 00:29:59 UTC == 1 second before 1st pass (DST) in any TIMEZONE_OFFSET
    uint32_t utc = DateTime(2026, 10, 25, 0, 29, 59).unixtime();
    simulateReboot(utc);
    utc++;
    mockRtc.adjust(DateTime(utc));
    stepLoopOnce(1000); // 1st pass (DST) -> fires
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // Reboot inside repeated hour at 01:45:00 UTC (15 min after 2nd pass STD)
    uint32_t rebootUtc = DateTime(2026, 10, 25, 1, 45, 0).unixtime();
    simulateReboot(rebootUtc);
    stepLoopOnce(1000);
    TEST_ASSERT_FALSE(wateringCtrl.isActive()); // blocked by persisted sched_tr!
}

// B. Outage spanning 1st pass (DST) and 2nd pass (STD) -> reboot at 01:45 UTC catches up ONCE
static void test_soak_dst_fallback_outage_catches_up_once(void) {
    setupCommonZones();
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 1;
    cs.interval_days = 1;
    cs.day_pattern = DayPattern::DAILY;
    const DateTime fallSlot30Local = RTClock::utcToLocal(DateTime(2026, 10, 25, 0, 30, 0));
    cs.slots[0] = { fallSlot30Local.hour(), fallSlot30Local.minute() };
    gState.mode = AppMode::PERSONALIZADO;
    storage.save();

    uint32_t rebootUtc = DateTime(2026, 10, 25, 1, 45, 0).unixtime();
    simulateReboot(rebootUtc);
    stepLoopOnce(1000);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // Reboot again at 01:55 UTC -> must NOT fire a 2nd time
    simulateReboot(DateTime(2026, 10, 25, 1, 55, 0).unixtime());
    stepLoopOnce(1000);
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

// C. Brownout retry loop hits MAX_RECOVERY_RETRIES (3) -> aborts AND catch-up must NOT restart it
static void test_soak_brownout_retry_limit_blocks_catchup(void) {
    setupCommonZones();
    gState.mode = AppMode::MEDIO; // 08:00, 20:00
    storage.save();

    uint32_t slotUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 7, 59, 59)).unixtime();
    simulateReboot(slotUtc);
    slotUtc++;
    mockRtc.adjust(DateTime(slotUtc));
    stepLoopOnce(1000); // 08:00:00 -> AUTO starts
    TEST_ASSERT_TRUE(wateringCtrl.isActive());

    // 3 consecutive brownout reboots within 2 min (08:01, 08:02, 08:03)
    for (int r = 1; r <= MAX_RECOVERY_RETRIES; r++) {
        simulateReboot(slotUtc + (uint32_t)r * 60UL);
        stepLoopOnce(1000);
        TEST_ASSERT_TRUE(wateringCtrl.isActive());
    }
    // 4th boot at 08:04 -> recovery aborts AND Scheduler catch-up stays blocked by sched_tr!
    simulateReboot(slotUtc + 240UL);
    stepLoopOnce(1000);
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

// D. Multi-zone blackout recovery: mid-Z1 checkpoint + outage during inter-zone wait -> exact Z1/Z2/Z3 mins
static void test_soak_multizone_blackout_checkpoint_and_interzone_resume(void) {
    setupCommonZones();
    gState.mode = AppMode::MEDIO;
    storage.save();

    uint32_t utc = RTClock::localToUtc(DateTime(2026, 6, 15, 7, 59, 59)).unixtime();
    simulateReboot(utc);
    utc++;
    mockRtc.adjust(DateTime(utc));
    stepLoopOnce(1000); // 08:00:00 -> AUTO starts
    stepLoopOnce(RELAY_DEADTIME_MS + 5);
    // Run Z1 for 3 minutes (triggers 2-min checkpoint: Z1 recorded=2, remaining=4m)
    for (int s = 0; s < 180; s++) {
        utc++;
        mockRtc.adjust(DateTime(utc));
        stepLoopOnce(1000);
    }

    // Power outage for 1 minute -> reboot at 08:04
    utc += 60;
    simulateReboot(utc);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(0, wateringCtrl.currentZone());
    stepLoopOnce(RELAY_DEADTIME_MS + 5);
    // Run remaining 4 minutes of Z1 until inter-zone wait starts
    for (int s = 0; s < 240; s++) {
        utc++;
        mockRtc.adjust(DateTime(utc));
        stepLoopOnce(1000);
    }
    TEST_ASSERT_TRUE(gState.watering.is_waiting);
    TEST_ASSERT_EQUAL_UINT8(1, wateringCtrl.currentZone()); // upcoming Z2

    // Second blackout DURING inter-zone wait -> reboot resumes at Z2 (never re-runs Z1!)
    utc += 30;
    simulateReboot(utc);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(gState.watering.is_waiting);
    TEST_ASSERT_EQUAL_UINT8(1, wateringCtrl.currentZone());

    // Drain rest of cycle (Z2 + Z3)
    while (wateringCtrl.isActive()) {
        uint32_t sMs = (wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME) ? 20UL : 1000UL;
        if (sMs == 1000UL) utc++;
        mockRtc.adjust(DateTime(utc));
        stepLoopOnce(sMs);
    }
    HistoryEntry latest[1] = {};
    TEST_ASSERT_EQUAL_UINT8(1, history.readLast(1, latest));
    TEST_ASSERT_EQUAL_UINT8(6, latest[0].zone_dur[0]);
    TEST_ASSERT_EQUAL_UINT8(6, latest[0].zone_dur[1]);
    TEST_ASSERT_EQUAL_UINT8(6, latest[0].zone_dur[2]);
}

// E. MANUAL collision at 08:00 + blackout on MANUAL before 08:00 -> aborts stale MANUAL, catches AUTO once
static void test_soak_manual_blackout_across_auto_slot_catches_up_once(void) {
    setupCommonZones();
    gState.mode = AppMode::MEDIO;
    storage.save();

    uint32_t utc = RTClock::localToUtc(DateTime(2026, 6, 15, 7, 58, 0)).unixtime();
    simulateReboot(utc);
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    stepLoopOnce(RELAY_DEADTIME_MS + 5);

    // Power outage at 07:59 -> back at 08:05 (crossed 08:00 AUTO slot)
    utc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 5, 0)).unixtime();
    simulateReboot(utc);
    // Recovery of MANUAL aborted because 08:00 scheduled slot passed during outage;
    // Scheduler catch-up runs 08:00 AUTO ONCE.
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    stepLoopOnce(1000);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl._runTrigger);
    wateringCtrl.stop();
}

// F. SUSPEND expiration boundaries:
//    1) expires mid-minute (08:00:30) -> triggers 08:00 once
//    2) expires AFTER slot (08:15:00) -> does NOT catch up stale slot from suspension period
static void test_soak_suspend_expiration_boundaries(void) {
    setupCommonZones();
    gState.mode = AppMode::MEDIO;
    uint32_t slotUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime();
    gState.suspended = true;
    gState.suspended_until = slotUtc + 30;
    storage.save();

    simulateReboot(slotUtc + 20);
    stepLoopOnce(1000);
    TEST_ASSERT_TRUE(gState.suspended);
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // Step second-by-second across suspension expiry at 08:00:30 -> triggers 08:00 once
    for (uint32_t u = slotUtc + 22; u <= slotUtc + 35; u++) {
        mockRtc.adjust(DateTime(u));
        stepLoopOnce(1000);
    }
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // Next second at 08:00:36 -> must not re-trigger
    mockRtc.adjust(DateTime(slotUtc + 36));
    stepLoopOnce(1000);
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // Case F2: suspension spans 08:00 and expires at 08:15 -> NO catch-up
    resetSystem();
    setupCommonZones();
    gState.mode = AppMode::MEDIO;
    gState.suspended = true;
    gState.suspended_until = slotUtc + 900; // 08:15:00
    storage.save();
    simulateReboot(slotUtc + 895);
    stepLoopOnce(1000);
    TEST_ASSERT_TRUE(gState.suspended);
    for (uint32_t u = slotUtc + 897; u <= slotUtc + 905; u++) {
        mockRtc.adjust(DateTime(u));
        stepLoopOnce(1000);
    }
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

// G. EVERY_X_DAYS (interval=3) midnight wrap catch-up maintains exact 3-day cadence
static void test_soak_every_x_days_midnight_wrap_preserves_cadence(void) {
    setupCommonZones();
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 1;
    cs.interval_days = 3;
    cs.day_pattern = DayPattern::EVERY_X_DAYS;
    cs.slots[0] = { 23, 50 };
    gState.mode = AppMode::PERSONALIZADO;
    gState.custom_ref_day = DateTime(2026, 6, 15, 0, 0, 0).unixtime() / 86400UL;
    storage.save();

    // Day 3 (2026-06-18): outage at 23:45 -> reboot 2026-06-19 00:10 -> catches up Day 3's 23:50!
    uint32_t catchUtc = RTClock::localToUtc(DateTime(2026, 6, 19, 0, 10, 0)).unixtime();
    simulateReboot(catchUtc);
    stepLoopOnce(1000);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // Step continuously through Day 4 (Jun 19), Day 5 (Jun 20), and Day 6 (Jun 21 23:51):
    // Day 4 & Day 5 must NOT fire; Day 6 MUST fire once at 23:50.
    uint32_t u = catchUtc + 1;
    uint32_t day6TriggerUtc = RTClock::localToUtc(DateTime(2026, 6, 21, 23, 50, 0)).unixtime();
    uint32_t endDay6Utc = day6TriggerUtc + 60UL;
    uint32_t firedAtUtc = 0;
    uint32_t fireCount = 0;
    while (u < endDay6Utc) {
        uint32_t sMs = (u + 30 >= day6TriggerUtc) ? 1000UL : 10000UL;
        u += sMs / 1000UL;
        mockRtc.adjust(DateTime(u));
        stepLoopOnce(sMs);
        if (wateringCtrl.isActive()) {
            fireCount++;
            firedAtUtc = u;
            wateringCtrl.stop();
        }
    }
    TEST_ASSERT_EQUAL_UINT32(1, fireCount);
    TEST_ASSERT_EQUAL_UINT32(day6TriggerUtc, firedAtUtc);
}

// H. Dead RTC battery on cold boot inhibits AUTO watering, and export_history defers recording cleanly
static void test_soak_cold_rtc_battery_inhibits_auto_and_defers_history_during_export(void) {
    setupCommonZones();
    gState.mode = AppMode::MEDIO;
    storage.save();

    uint32_t utc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime();
    simulateReboot(utc, true, true); // lostPower = true on cold boot
    TEST_ASSERT_FALSE(gState.rtc_valid);
    stepLoopOnce(1000);
    TEST_ASSERT_FALSE(wateringCtrl.isActive()); // fail-safe: no AUTO without valid clock

    // Manual run + export_history active simultaneously -> deferred entry flushes once export ends
    rtclock.set(2026, 6, 15, 9, 0, 0);
    HistoryEntry seed = { 2026, 6, 14, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(seed);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    Serial.feedInput("export_history\n");
    terminal.update();
    TEST_ASSERT_TRUE(history.isExporting());

    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    stepLoopOnce(RELAY_DEADTIME_MS + 5);
    // Stop after 1 minute so history records while export is still active
    advanceMockMillis(60000UL);
    wateringCtrl.stop();
    TEST_ASSERT_NOT_EQUAL(history._defHead, history._defTail);

    // Drain export -> deferred history record flushes automatically
    int guard = 100;
    while ((history.isExporting() || history._defHead != history._defTail) && guard-- > 0) {
        history.update();
    }
    TEST_ASSERT_FALSE(history.isExporting());
    TEST_ASSERT_EQUAL_UINT16(2, history.entryCount());
}

// I. Transient DS3231 disconnect + hotplug reconnect must NOT clear sched_tr or double-water
static void test_soak_transient_rtc_disconnect_preserves_triggers(void) {
    setupCommonZones();
    gState.mode = AppMode::MEDIO; // 08:00, 20:00
    storage.save();

    uint32_t utc = RTClock::localToUtc(DateTime(2026, 6, 15, 7, 59, 59)).unixtime();
    simulateReboot(utc);
    utc++;
    mockRtc.adjust(DateTime(utc));
    stepLoopOnce(1000); // 08:00:00 -> fires once
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // Transient RTC disconnect (3 failed polls -> _found=false) + I2C hotplug reconnect
    // (zero-drift reconnect preserves revision(); >300 s drift bumps revision(), never manualRevision())
    mockRtc.mockPresent = false;
    utc += 29;
    mockRtc.adjust(DateTime(utc));
    stepLoopOnce(29000UL); // poll 1 fail (_consecErrors=1)
    for (int i = 0; i < 2; i++) {
        utc += 5;
        mockRtc.advanceHardwareClock(DateTime(utc));
        stepLoopOnce(5000UL); // poll 2, poll 3 fail -> _found=false via RTClock::update()
    }
    TEST_ASSERT_FALSE(rtclock.isPresent());
    utc += 30;
    mockRtc.advanceHardwareClock(DateTime(utc));
    stepLoopOnce(30000UL);

    uint32_t revBefore = rtclock.revision();
    uint32_t manBefore = rtclock.manualRevision();
    mockRtc.mockPresent = true;
    utc += 30;
    mockRtc.advanceHardwareClock(DateTime(utc));
    stepLoopOnce(30000UL);
    TEST_ASSERT_TRUE(rtclock.isPresent());
    // Zero-drift hotplug reconnect preserves revision() and triggers without spurious re-eval
    TEST_ASSERT_EQUAL_UINT32(revBefore, rtclock.revision());
    TEST_ASSERT_EQUAL_UINT32(manBefore, rtclock.manualRevision());

    // >300s hardware jump on reconnect bumps revision() without touching manualRevision() or triggers
    rtclock._found = false;
    utc += 360;
    mockRtc.adjust(DateTime(utc));
    stepLoopOnce(30000UL);
    TEST_ASSERT_TRUE(rtclock.isPresent());
    TEST_ASSERT_EQUAL_UINT32(revBefore + 1, rtclock.revision());
    TEST_ASSERT_EQUAL_UINT32(manBefore, rtclock.manualRevision());

    // Blackout & reboot at 08:15 (inside 30-min catch-up window) MUST NOT re-fire 08:00!
    uint32_t rebootUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 15, 0)).unixtime();
    simulateReboot(rebootUtc);
    stepLoopOnce(1000);
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

// J. Blackout mid-cycle during October DST fall-back (1st 01:30 WEST) + reboot at 01:05 WET
//    must resume cleanly (not falsely abort due to unloaded sched_tr) and NOT double-water at 2nd 01:30 WET!
static void test_soak_dst_fallback_mid_cycle_blackout_resumes_without_double_water(void) {
    setupCommonZones();
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 1;
    cs.interval_days = 1;
    cs.day_pattern = DayPattern::DAILY;
    DateTime fallFirstSlotLocal = RTClock::utcToLocal(DateTime(2026, 10, 25, 0, 30, 0));
    cs.slots[0] = { fallFirstSlotLocal.hour(), fallFirstSlotLocal.minute() };
    gState.mode = AppMode::PERSONALIZADO;
    storage.save();

    uint32_t utc = DateTime(2026, 10, 25, 0, 29, 59).unixtime();
    simulateReboot(utc);
    utc++;
    mockRtc.adjust(DateTime(utc));
    stepLoopOnce(1000); // 1st occurrence fires -> persists sched_tr + RecoveryState
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    stepLoopOnce(RELAY_DEADTIME_MS + 5);

    // Power loss 5 min in; power returns 35 min after start (01:05 UTC, 25 min before 2nd occurrence)
    uint32_t resumeUtc = DateTime(2026, 10, 25, 1, 5, 0).unixtime();
    simulateReboot(resumeUtc);
    TEST_ASSERT_TRUE(wateringCtrl.isActive()); // Must resume!

    // Drain resumed cycle before 01:30 UTC
    uint32_t u = resumeUtc;
    while (wateringCtrl.isActive()) {
        uint32_t sMs = (wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME) ? 20UL : 1000UL;
        if (sMs == 1000UL) u++;
        mockRtc.adjust(DateTime(u));
        stepLoopOnce(sMs);
    }

    // Advance across 2nd occurrence (01:30 UTC) -> MUST stay blocked by sched_tr!
    uint32_t secondSlotUtc = DateTime(2026, 10, 25, 1, 30, 0).unixtime();
    while (u <= secondSlotUtc + 60UL) {
        u++;
        mockRtc.adjust(DateTime(u));
        stepLoopOnce(1000UL);
        TEST_ASSERT_FALSE(wateringCtrl.isActive());
    }
}

// ─────────────────────────────────────────────────────────
// 4. 120-day chaotic fault-injection soak test
//    (random power outages, RTC drops/corrupt reads/OSF,
//     LCD faults under Always-On, user menu/terminal inputs)
// ─────────────────────────────────────────────────────────
static void test_soak_120_days_chaotic_blackouts_and_faults(void) {
    gState.setup_done = true;
    gState.auto_dst = true;
    gState.backlight_timeout_ms = BACKLIGHT_TIMEOUT_NEVER;
    gState.zones[0] = { "Z1", true, 4 };
    gState.zones[1] = { "Z2", true, 3 };
    gState.zones[2] = { "Z3", false, 0 };
    gState.zones[3] = { "Z4", false, 0 };
    gState.mode = AppMode::INTENSO; // 07:00, 13:00, 19:00
    storage.save();

    // Span Feb 1 2026 -> Jun 1 2026 (covers March DST spring-forward across ~120 days of faults/reboots)
    uint32_t simUtc = RTClock::localToUtc(DateTime(2026, 2, 1, 0, 0, 0)).unixtime();
    const uint32_t endUtc = simUtc + 120UL * 86400UL;
    simulateReboot(simUtc);

    uint32_t rng = 0xCAFEBABEUL;
    auto nextRand = [&rng]() -> uint32_t {
        rng = rng * 1664525UL + 1013904223UL;
        return rng;
    };

    uint32_t activeZoneTicksSec = 0;
    uint8_t  lastActiveZone = 0xFF;
    uint32_t prevAutoStartUtc = 0;
    bool     wasActive = false;
    uint32_t subSecMsAcc = 0;
    uint32_t osfInjectedCount = 0;
    uint32_t nvsFailCount = 0;
    uint32_t fsFailCount = 0;
    uint32_t isrDetentCount = 0;

    auto advanceAndCheck = [&](uint32_t stepMs) {
        subSecMsAcc += stepMs;
        if (subSecMsAcc >= 1000UL) {
            simUtc += subSecMsAcc / 1000UL;
            subSecMsAcc %= 1000UL;
        }
        // Advance simulated DS3231 oscillator WITHOUT wiping mockLostPower (OSF)!
        mockRtc.advanceHardwareClock(DateTime(simUtc));
        stepLoopOnce(stepMs);

        bool isActive = wateringCtrl.isActive();
        if (isActive && !wasActive) {
            if (wateringCtrl._runTrigger == WaterTrigger::AUTO && prevAutoStartUtc > 0) {
                // INTENSO slots are 6h apart; never allow duplicate AUTO trigger within < 2h
                TEST_ASSERT_GREATER_OR_EQUAL_UINT32(7200UL, simUtc - prevAutoStartUtc);
            }
            if (wateringCtrl._runTrigger == WaterTrigger::AUTO) {
                prevAutoStartUtc = simUtc;
            }
        }
        wasActive = isActive;

        assertRelaySafetyInvariants(activeZoneTicksSec, (stepMs >= 1000UL) ? (stepMs / 1000UL) : 1UL, lastActiveZone);
        if (Serial.outputBuffer.size() > 16384) Serial.outputBuffer.clear();
    };

    while (simUtc < endUtc) {
        uint32_t r = nextRand();

        // ~0.16% chance per step -> ~550+ faults across 120 days across all 8 fault classes
        if ((r % 631U) == 0U) {
            uint32_t kind = (r >> 12) % 8U;
            if (kind == 0) {
                // Short blackout (15s - 25min) across arbitrary states (idle, active, or slot)
                uint32_t outageSec = 15UL + ((r >> 16) % 1500UL);
                simUtc += outageSec;
                subSecMsAcc = 0;
                simulateReboot(simUtc, true, false);
                wasActive = wateringCtrl.isActive();
                activeZoneTicksSec = 0;
                lastActiveZone = 0xFF;
                continue;
            } else if (kind == 1) {
                // Transient RTC disconnect for 3 minutes, then hotplug reconnect
                mockRtc.mockPresent = false;
                uint32_t faultEndUtc = simUtc + 180UL;
                while (simUtc < faultEndUtc) {
                    uint32_t sMs = (wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME)
                        ? 20UL
                        : (wateringCtrl.isActive() ? 1000UL : 30000UL);
                    advanceAndCheck(sMs);
                }
                mockRtc.mockPresent = true;
            } else if (kind == 2) {
                // Transient I2C read corruption burst, then clear
                mockRtc.mockI2cReadFail = true;
                uint32_t faultEndUtc = simUtc + 40UL;
                while (simUtc < faultEndUtc) {
                    uint32_t sMs = (wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME)
                        ? 20UL
                        : (wateringCtrl.isActive() ? 1000UL : 10000UL);
                    advanceAndCheck(sMs);
                }
                mockRtc.mockI2cReadFail = false;
            } else if (kind == 3) {
                // LCD transient I2C fault under Always-On mode, followed by natural sync() recovery
                display._lcd.mockI2cError = 1;
                display._invalidateShadow(); // ensure fault is observed even mid-minute
                uint32_t faultEndUtc = simUtc + 4UL;
                while (simUtc < faultEndUtc) {
                    uint32_t sMs = (wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME)
                        ? 20UL : 1000UL;
                    advanceAndCheck(sMs);
                }
                display._lcd.mockI2cError = 0;
                uint32_t recEndUtc = simUtc + 2UL;
                while (simUtc < recEndUtc) {
                    uint32_t sMs = (wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME)
                        ? 20UL : 1000UL;
                    advanceAndCheck(sMs);
                }
                TEST_ASSERT_FALSE(display.hasBusFault());
            } else if (kind == 4) {
                // Genuine mid-run DS3231 OSF (battery drop) — advanceHardwareClock preserves OSF
                // so RTClock's 30s poll genuinely detects OSF and restores hardware time from RAM!
                mockRtc.mockLostPower = true;
                osfInjectedCount++;
                uint32_t faultEndUtc = simUtc + 60UL;
                while (simUtc < faultEndUtc) {
                    uint32_t sMs = (wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME)
                        ? 20UL
                        : (wateringCtrl.isActive() ? 1000UL : 30000UL);
                    advanceAndCheck(sMs);
                }
                TEST_ASSERT_FALSE(mockRtc.mockLostPower);
                TEST_ASSERT_TRUE(gState.rtc_valid);
            } else if (kind == 5) {
                // Transient NVS write failure burst (90s), then clear and let deferred saves/triggers commit
                Preferences::writeFail = true;
                nvsFailCount++;
                uint32_t faultEndUtc = simUtc + 90UL;
                while (simUtc < faultEndUtc) {
                    uint32_t sMs = (wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME)
                        ? 20UL
                        : (wateringCtrl.isActive() ? 1000UL : 30000UL);
                    advanceAndCheck(sMs);
                }
                Preferences::writeFail = false;
            } else if (kind == 6) {
                // Transient LittleFS write failure burst (90s), then clear
                LittleFS.writeFail = true;
                fsFailCount++;
                uint32_t faultEndUtc = simUtc + 90UL;
                while (simUtc < faultEndUtc) {
                    uint32_t sMs = (wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME)
                        ? 20UL
                        : (wateringCtrl.isActive() ? 1000UL : 30000UL);
                    advanceAndCheck(sMs);
                }
                LittleFS.writeFail = false;
            } else {
                // User serial status check & real quadrature Gray-code ISR detent
                Serial.feedInput("status\n");
                stepEncoderDetentCW();
                isrDetentCount++;
            }
        }

        uint32_t stepMs = (wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME)
            ? 20UL
            : (wateringCtrl.isActive() ? 1000UL : 30000UL);
        advanceAndCheck(stepMs);
    }

    // Cleanly finish any in-flight watering at end of soak
    uint32_t drain = 1200;
    while (wateringCtrl.isActive() && drain-- > 0) {
        uint32_t sMs = (wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME) ? 20UL : 1000UL;
        advanceAndCheck(sMs);
    }

    TEST_ASSERT_GREATER_THAN_UINT32(0, osfInjectedCount);
    TEST_ASSERT_GREATER_THAN_UINT32(0, nvsFailCount);
    TEST_ASSERT_GREATER_THAN_UINT32(0, fsFailCount);
    TEST_ASSERT_GREATER_THAN_UINT32(0, isrDetentCount);
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_FALSE(display.hasBusFault());
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_GREATER_THAN_UINT16(250, history.entryCount());
    TEST_ASSERT_LESS_OR_EQUAL_UINT16(HISTORY_MAX_ENTRIES, history.entryCount());
}

};

void setUp(void) {
    UnitTestAccess::resetSystem();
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
    RUN_UT(test_wraparound_49_day_millis_all_subsystems);
    RUN_UT(test_soak_520_days_regular_usage_all_modes_dst_leap_and_rotations);
    RUN_UT(test_soak_dst_fallback_reboot_no_double_water);
    RUN_UT(test_soak_dst_fallback_outage_catches_up_once);
    RUN_UT(test_soak_brownout_retry_limit_blocks_catchup);
    RUN_UT(test_soak_multizone_blackout_checkpoint_and_interzone_resume);
    RUN_UT(test_soak_manual_blackout_across_auto_slot_catches_up_once);
    RUN_UT(test_soak_suspend_expiration_boundaries);
    RUN_UT(test_soak_every_x_days_midnight_wrap_preserves_cadence);
    RUN_UT(test_soak_cold_rtc_battery_inhibits_auto_and_defers_history_during_export);
    RUN_UT(test_soak_transient_rtc_disconnect_preserves_triggers);
    RUN_UT(test_soak_dst_fallback_mid_cycle_blackout_resumes_without_double_water);
    RUN_UT(test_soak_120_days_chaotic_blackouts_and_faults);
    return UNITY_END();
}
