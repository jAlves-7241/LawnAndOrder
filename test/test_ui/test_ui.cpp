#include <unity.h>
#include "TestCommon.h"
#include "../../test/mocks/TestCommon.cpp"
#include "../../src/AppState.cpp"
#include "../../src/Storage.cpp"

#include "RTClock.h"
#include "Display.h"
#include "Encoder.h"
#include "WateringController.h"
#include "Scheduler.h"
#include "UI.h"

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

static Display testDisp;
static Encoder testEnc(PIN_CLK, PIN_DT, PIN_SW);
static UI      testUi(testDisp, testEnc);

struct UnitTestAccess {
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
    u._postWaterRecoverRetries = 0;
    u._lastActivity = 0;
    u._wateringEndedMs = 0;
    u._dateYear = 2026;
    u._dateMonth = 1;
    u._dateDay = 1;
}

static void simulateClick(UI& u) {
    digitalWrite(PIN_SW, LOW);
    u.update();
    advanceMockMillis(60);
    u.update();
    digitalWrite(PIN_SW, HIGH);
    u.update();
    advanceMockMillis(60);
    u.update();
}

static void simulateRotate(UI& u, int8_t steps) {
    testEnc._delta = steps;
    u.update();
}

static void test_display_delta_rows_and_nullptr_preservation_across_refresh(void) {
    testDisp.setRows("Row0", "Row1", "Row2", "Row3");
    TEST_ASSERT_EQUAL_STRING("Row0                ", testDisp._lcd.getRow(0));
    TEST_ASSERT_EQUAL_STRING("Row1                ", testDisp._lcd.getRow(1));
    TEST_ASSERT_EQUAL_STRING("Row2                ", testDisp._lcd.getRow(2));
    TEST_ASSERT_EQUAL_STRING("Row3                ", testDisp._lcd.getRow(3));

    // Identical content must perform zero LCD print calls
    testDisp._lcd.printCalls = 0;
    testDisp.setRows("Row0", "Row1", "Row2", "Row3");
    TEST_ASSERT_EQUAL_UINT32(0, testDisp._lcd.printCalls);

    // Partial update with nullptr rows updates only the changed row
    testDisp.setRows(nullptr, "Changed1", nullptr, nullptr);
    TEST_ASSERT_EQUAL_UINT32(1, testDisp._lcd.printCalls);
    TEST_ASSERT_EQUAL_STRING("Changed1            ", testDisp._lcd.getRow(1));
    TEST_ASSERT_EQUAL_STRING("Row2                ", testDisp._lcd.getRow(2));

    // Hardware glitch + recover() followed by nullptr rows must restore shadow (no 0xFF bytes!)
    testDisp._lcd.clear();
    testDisp.recover();
    testDisp.setRows("New0", nullptr, nullptr, nullptr);
    TEST_ASSERT_EQUAL_STRING("New0                ", testDisp._lcd.getRow(0));
    TEST_ASSERT_EQUAL_STRING("Changed1            ", testDisp._lcd.getRow(1));
    TEST_ASSERT_EQUAL_STRING("Row2                ", testDisp._lcd.getRow(2));
    TEST_ASSERT_EQUAL_STRING("Row3                ", testDisp._lcd.getRow(3));

    // 60s anti-corruption refresh with nullptr rows must also preserve all rows cleanly
    advanceMockMillis(61000);
    testDisp.setRows(nullptr, nullptr, nullptr, "Tick3");
    for (uint8_t r = 0; r < LCD_ROWS; r++) {
        const char* rowStr = testDisp._lcd.getRow(r);
        for (size_t c = 0; c < LCD_COLS; c++) {
            TEST_ASSERT_NOT_EQUAL((char)0xFF, rowStr[c]);
        }
    }
    TEST_ASSERT_EQUAL_STRING("Tick3               ", testDisp._lcd.getRow(3));
}

static void test_display_formatting_helpers_and_null_safety(void) {
    char buf[21] = {};

    TEST_ASSERT_EQUAL_UINT32(20, strlen(Display::fx(buf, "Hello")));
    TEST_ASSERT_EQUAL_STRING("Hello               ", buf);

    TEST_ASSERT_EQUAL_UINT32(20, strlen(Display::fx(buf, nullptr)));
    TEST_ASSERT_EQUAL_STRING("                    ", buf);

    TEST_ASSERT_EQUAL_UINT32(20, strlen(Display::cx(buf, "ABCD")));
    TEST_ASSERT_EQUAL_STRING("        ABCD        ", buf);

    TEST_ASSERT_EQUAL_UINT32(20, strlen(Display::hdr(buf, "MENU")));
    TEST_ASSERT_EQUAL_CHAR('~', buf[0]);
    TEST_ASSERT_EQUAL_CHAR('~', buf[19]);

    TEST_ASSERT_EQUAL_UINT32(20, strlen(Display::pbar(buf, 50)));
    TEST_ASSERT_TRUE(strstr(buf, " 50%") != nullptr);

    // Clamp > 100% safely
    TEST_ASSERT_EQUAL_UINT32(20, strlen(Display::pbar(buf, 250)));
    TEST_ASSERT_TRUE(strstr(buf, "100%") != nullptr);
}

static void test_menubuilder_dynamic_stop_watering_and_live_menu_refresh(void) {
    gState.setup_done = true;
    gState.rtc_valid = true;
    testUi.begin();

    // Start manual watering and open MAIN menu -> item 0 must offer stop_now
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 10;
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    testUi.goMenu(MenuID::MAIN);

    TEST_ASSERT_TRUE(testUi.getScreenMenu()._items[0].action == MenuAction::stopNow());

    // Watering stops externally while user stays in MAIN menu -> live update removes stale Stop item
    wateringCtrl.stop();
    testUi.update();
    TEST_ASSERT_TRUE(testUi.getScreenMenu()._items[0].action != MenuAction::stopNow());
}

static void test_menubuilder_history_localization_and_dynamic_test_duration(void) {
    gState.rtc_valid = true;
    history.clear();
    strncpy(gState.zones[0].name, "A|Lawn", sizeof(gState.zones[0].name));
    gState.zones[0].name[sizeof(gState.zones[0].name) - 1] = '\0';

    HistoryEntry e = { 2026, 6, 15, 8, 30, { 10, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(e);

    MenuItem items[MenuBuilder::MAX_ITEMS] = {};
    uint8_t count = 0;
    MenuBuilder::build(MenuID::HISTORICO, items, count);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT8(2, count);
    TEST_ASSERT_TRUE(strstr(items[0].label, TXT_HIST_TRIG_MANUAL) != nullptr);

    // TESTES menu must format ZONE_TEST_DURATION_S dynamically and preserve '|' in zone names safely
    MenuBuilder::build(MenuID::TESTES, items, count);
    char expectedDur[16];
    snprintf(expectedDur, sizeof(expectedDur), "%ds", (int)ZONE_TEST_DURATION_S);
    TEST_ASSERT_TRUE(strstr(items[0].label, expectedDur) != nullptr);
    TEST_ASSERT_TRUE(items[0].action == MenuAction::confirmTestAll());
    TEST_ASSERT_TRUE(items[1].action == MenuAction::confirmTestZone(0));
    testUi.dispatchAction(items[0].action);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenConfirm(), testUi._currentScreen);
    TEST_ASSERT_TRUE(strstr(testUi.getScreenConfirm()._rows[2], expectedDur) != nullptr);
    testUi.dispatchAction(items[1].action);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenConfirm(), testUi._currentScreen);
    TEST_ASSERT_TRUE(strstr(testUi.getScreenConfirm()._rows[1], "A|Lawn") != nullptr);
    TEST_ASSERT_TRUE(testUi.getScreenConfirm()._action == ConfirmAction::testZone(0));
}

static void test_ui_setup_wizard_skip_mode_advances_to_zones_not_complete(void) {
    gState.setup_done = false;
    rtclock.begin();
    rtclock.set(2026, 6, 15, 10, 0, 0);

    testUi.begin();
    TEST_ASSERT_TRUE(testUi.inSetup());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenSetupWelcome(), testUi._currentScreen);

    // 1. Welcome -> Date editor
    simulateClick(testUi);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDateEdit(), testUi._currentScreen);

    // 2. Date editor: Day -> Month -> Year -> Time editor
    simulateClick(testUi);
    simulateClick(testUi);
    simulateClick(testUi);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenTimeEdit(), testUi._currentScreen);

    // 3. Time editor: Hour -> Minute -> SETUP_MODE
    simulateClick(testUi);
    simulateClick(testUi);
    TEST_ASSERT_EQUAL(SetupStep::MODE_SELECT, testUi.getSetupStep());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenMenu(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::SETUP_MODE, testUi.getScreenMenu()._mid);

    // 4. Selecting "Skip >" (setup_advance) on SETUP_MODE MUST advance to ZONE_CONFIG, NOT finish setup!
    testUi.dispatchAction(MenuAction::setupAdvance());
    TEST_ASSERT_FALSE(gState.setup_done);
    TEST_ASSERT_TRUE(testUi.inSetup());
    TEST_ASSERT_EQUAL(SetupStep::ZONE_CONFIG, testUi.getSetupStep());
    TEST_ASSERT_EQUAL(MenuID::SETUP_ZONES, testUi.getScreenMenu()._mid);

    // 5. Selecting "Save & Finish" (setup_advance) on SETUP_ZONES commits setup immediately,
    //    shows Setup Complete screen, and clicking enters Idle without a duplicate save.
    testUi.dispatchAction(MenuAction::setupAdvance());
    TEST_ASSERT_EQUAL(SetupStep::COMPLETE, testUi.getSetupStep());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenSetupWelcome(), testUi._currentScreen);
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_FALSE(testUi.inSetup());
    simulateClick(testUi);
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_FALSE(testUi.inSetup());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenIdle(), testUi._currentScreen);
}

static void test_ui_setup_missing_rtc_skip_clock_back_and_ok_flow(void) {
    mockRtc.mockPresent = false;
    gState.rtc_valid = false;
    gState.setup_done = false;

    testUi.begin();
    simulateClick(testUi); // Welcome -> DateEdit
    simulateClick(testUi); // Year
    simulateClick(testUi); // Month
    simulateClick(testUi); // Day -> TimeEdit
    simulateClick(testUi); // Hour
    simulateClick(testUi); // Minute -> RTC missing -> Confirm(skip_clock)

    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenConfirm(), testUi._currentScreen);
    TEST_ASSERT_TRUE(testUi.getScreenConfirm()._action == ConfirmAction::skipClock());

    // Default selection is >Back (_selectionOk == false): clicking must return to DateEdit!
    TEST_ASSERT_FALSE(testUi.getScreenConfirm()._selectionOk);
    simulateClick(testUi);
    TEST_ASSERT_EQUAL(SetupStep::DATE_TIME, testUi.getSetupStep());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDateEdit(), testUi._currentScreen);

    // Advance again to Confirm(skip_clock), verify 350ms bounce guard, then rotate to >OK and click -> SETUP_MODE
    simulateClick(testUi);
    simulateClick(testUi);
    simulateClick(testUi);
    simulateClick(testUi);
    simulateClick(testUi);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenConfirm(), testUi._currentScreen);
    advanceMockMillis(100);
    simulateRotate(testUi, 1);
    TEST_ASSERT_FALSE(testUi.getScreenConfirm()._selectionOk);
    advanceMockMillis(300);
    simulateRotate(testUi, 1);
    TEST_ASSERT_TRUE(testUi.getScreenConfirm()._selectionOk);
    simulateClick(testUi);

    TEST_ASSERT_EQUAL(SetupStep::MODE_SELECT, testUi.getSetupStep());
    TEST_ASSERT_EQUAL(MenuID::SETUP_MODE, testUi.getScreenMenu()._mid);
}

static void test_ui_info_and_done_post_enter_rotation_bounce_guard(void) {
    gState.setup_done = true;
    testUi.begin();

    testUi.getScreenInfo().setup("H", "L1", "L2", "L3", MenuID::MAIN);
    testUi.changeScreen(&testUi.getScreenInfo());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);

    // Mechanical rotation bounce 100ms after enter (< 350ms) must NOT dismiss ScreenInfo
    advanceMockMillis(100);
    simulateRotate(testUi, 1);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);

    // Deliberate rotation after 400ms (>= 350ms) dismisses ScreenInfo back to MenuID::MAIN
    advanceMockMillis(300);
    simulateRotate(testUi, 1);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenMenu(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::MAIN, testUi.getScreenMenu()._mid);
}

static void test_ui_actions_dst_refresh_custom_respace_zero_dur_and_reset_safety(void) {
    gState.setup_done = true;
    gState.auto_dst = true;
    rtclock.begin();
    rtclock.set(2026, 7, 15, 11, 0, 0); // Summer 11:00 local (10:00 UTC)
    testUi.begin();

    // 1. toggle_dst immediately refreshes gState.now.hour without waiting 30s
    testUi.dispatchAction(MenuAction::toggleDst());
    TEST_ASSERT_FALSE(gState.auto_dst);
    TEST_ASSERT_EQUAL_UINT8(10, gState.now.hour);

    // 2. sel:4 (PERSONALIZADO) auto-respaces overlapping custom slots
    for (int i = 0; i < NUM_ZONES; i++) {
        gState.zones[i].enabled = true;
        gState.zones[i].duration_min = 20; // 81-min cycle
    }
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 8, 15 };
    testUi.dispatchAction(MenuAction::selectMode(4));
    TEST_ASSERT_EQUAL(AppMode::PERSONALIZADO, gState.mode);
    uint16_t m0 = cs.slots[0].hour * 60 + cs.slots[0].minute;
    uint16_t m1 = cs.slots[1].hour * 60 + cs.slots[1].minute;
    TEST_ASSERT_GREATER_OR_EQUAL_UINT16(81, m1 - m0);

    // 3. "general" when enabled=true but duration_min=0 must show Info warning, NOT start watering
    for (int i = 0; i < NUM_ZONES; i++) {
        gState.zones[i].enabled = true;
        gState.zones[i].duration_min = 0;
    }
    TEST_ASSERT_TRUE(testUi.executeConfirmed(ConfirmAction::general()));
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);

    // 4. "reset" while watering is active must stop relays before rebooting
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 10;
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(60);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));

    testUi.executeConfirmed(ConfirmAction::reset());
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_TRUE(ESP.rebooted);
}

static void test_ui_idle_screen_waiting_between_zones_and_backlight_never(void) {
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.zones[0] = { "Zone 1", true, 1 };
    gState.zones[1] = { "Zone 2", true, 2 };
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    testUi.begin();
    testUi.goIdle();

    // Start watering, finish Zone 0 -> inter-zone pause renders TXT_IDLE_WAITING on LCD row 2
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(60);
    wateringCtrl.update();
    advanceMockMillis(60000);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(gState.watering.is_waiting);

    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_WAITING) != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(2), "Z2 Zone 2") != nullptr);

    // Backlight NEVER mode must still wake display if display was turned off
    gState.backlight_timeout_ms = BACKLIGHT_TIMEOUT_NEVER;
    testDisp.backlightOff();
    testDisp.displayOff();
    TEST_ASSERT_FALSE(testDisp.isBacklightOn());
    simulateRotate(testUi, 1);
    TEST_ASSERT_TRUE(testDisp.isBacklightOn());
    TEST_ASSERT_TRUE(testDisp.isDisplayOn());
}

inline static uint8_t _i2cRecoverCallbackCalls = 0;
static void _mockI2cRecoverCb() {
    _i2cRecoverCallbackCalls++;
}

static void test_display_i2c_fault_abort_cooldown_and_recovery_callback(void) {
    _i2cRecoverCallbackCalls = 0;
    testDisp.setErrorCallback(_mockI2cRecoverCb);

    testDisp._lcd.mockI2cError = 1;
    // Trigger 3 consecutive failed frames -> error callback fires once at 3rd error
    Serial.reset();
    for (int i = 0; i < 3; i++) {
        testDisp.setRows("A", "B", "C", "D");
    }
    TEST_ASSERT_TRUE(testDisp.hasBusFault());
    TEST_ASSERT_EQUAL_UINT8(1, _i2cRecoverCallbackCalls);
    TEST_ASSERT_TRUE(testDisp._commErrWarned);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_LCD_COMM_ERR) != std::string::npos);
#endif

    // Additional failures inside 10s cooldown (even >= 3 frames) must NOT re-trigger callback or increment _consecErrors
    advanceMockMillis(2000);
    for (int i = 0; i < 3; i++) {
        testDisp.setRows("E", "F", "G", "H");
    }
    TEST_ASSERT_EQUAL_UINT8(1, _i2cRecoverCallbackCalls);
    TEST_ASSERT_EQUAL_UINT8(0, testDisp._consecErrors);

    // After 10s cooldown, 3 fresh failed frames are required before callback triggers again; warning stays deduplicated
    advanceMockMillis(10000);
    Serial.reset();
    testDisp.setRows("I", "J", "K", "L");
    TEST_ASSERT_EQUAL_UINT8(1, _i2cRecoverCallbackCalls);
    testDisp.setRows("I", "J", "K", "L");
    TEST_ASSERT_EQUAL_UINT8(1, _i2cRecoverCallbackCalls);
    testDisp.setRows("I", "J", "K", "L");
    TEST_ASSERT_EQUAL_UINT8(2, _i2cRecoverCallbackCalls);
    TEST_ASSERT_TRUE(testDisp.hasBusFault());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_LCD_COMM_ERR) == std::string::npos);

    // Wake/sleep helpers preserve _busFault and keep _displayOn=true while _initNeeded is still pending;
    // setRows() runs 4-bit re-init and clears fault
    testDisp._lcd.mockI2cError = 0;
    TEST_ASSERT_TRUE(testDisp._initNeeded);
    testDisp.displayOff();
    TEST_ASSERT_TRUE(testDisp.isDisplayOn());
    TEST_ASSERT_TRUE(testDisp.hasBusFault());
    testDisp.displayOn();
    TEST_ASSERT_TRUE(testDisp.isDisplayOn());
    testDisp.backlightOff();
    TEST_ASSERT_FALSE(testDisp.isBacklightOn());
    testDisp.backlightOn();
    TEST_ASSERT_TRUE(testDisp.isBacklightOn());
    TEST_ASSERT_TRUE(testDisp.hasBusFault());

    // Immediate setRows() inside cooldown (<1s) is throttled to 1 Hz (stages shadow without I2C stall)
    const uint32_t initsBefore = testDisp._lcd.initCalls;
    testDisp.setRows("Row0", "Row1", "Row2", "Row3");
    TEST_ASSERT_EQUAL_UINT32(initsBefore, testDisp._lcd.initCalls);
    TEST_ASSERT_TRUE(testDisp.hasBusFault());

    // After 1 s retry window, setRows() runs 4-bit re-init and clears fault
    advanceMockMillis(1000);
    testDisp.setRows("Row0", "Row1", "Row2", "Row3");
    TEST_ASSERT_EQUAL_UINT32(initsBefore + 1, testDisp._lcd.initCalls);
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    TEST_ASSERT_FALSE(testDisp._initNeeded);
    TEST_ASSERT_FALSE(testDisp._commErrWarned);
    TEST_ASSERT_EQUAL_STRING("Row0                ", testDisp._lcd.getRow(0));
}

static void test_ui_four_cycle_horarios_and_zero_dur_overlap_guard(void) {
    gState.setup_done = true;
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 4;
    cs.interval_days = 3;
    cs.slots[0] = { 6, 0 };
    cs.slots[1] = { 12, 0 };
    cs.slots[2] = { 18, 0 };
    cs.slots[3] = { 22, 0 };

    testUi.begin();
    testUi.dispatchAction(MenuAction::showSchedule());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_EQUAL_STRING("H:06:00 12:00 18:00 ", testUi.getScreenInfo()._rows[2]);
    TEST_ASSERT_EQUAL_STRING("  22:00 (3d)        ", testUi.getScreenInfo()._rows[3]);
    TEST_ASSERT_EQUAL_STRING("H:06:00 12:00 18:00 ", testDisp._lcd.getRow(2));
    TEST_ASSERT_EQUAL_STRING("  22:00 (3d)        ", testDisp._lcd.getRow(3));

    // Zero total zone duration (all zones disabled) must still prevent identical timestamps
    for (int i = 0; i < NUM_ZONES; i++) {
        gState.zones[i].enabled = false;
        gState.zones[i].duration_min = 0;
    }
    cs.slot_count = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 8, 0 };
    testUi.dispatchAction(MenuAction::selectMode(4));
    TEST_ASSERT_TRUE(cs.slots[0].hour != cs.slots[1].hour || cs.slots[0].minute != cs.slots[1].minute);
}

static void test_ui_clock_editor_refresh_and_freq_days_without_rtc(void) {
    gState.setup_done = true;
    rtclock.begin();
    rtclock.set(2026, 6, 15, 10, 0, 0);
    testUi.begin();

    // Open ScreenDateEdit, update RTC externally, call refreshClockEditors()
    testUi.getScreenDateEdit().setup(MenuID::DEF);
    testUi.changeScreen(&testUi.getScreenDateEdit());
    TEST_ASSERT_EQUAL_UINT8(15, testUi.getScreenDateEdit()._deDay);

    rtclock.set(2027, 8, 22, 14, 30, 0);
    testUi.refreshClockEditors();
    TEST_ASSERT_EQUAL_UINT16(2027, testUi.getScreenDateEdit()._deYear);
    TEST_ASSERT_EQUAL_UINT8(8, testUi.getScreenDateEdit()._deMonth);
    TEST_ASSERT_EQUAL_UINT8(22, testUi.getScreenDateEdit()._deDay);

    // Open ScreenTimeEdit(RTC), update RTC externally, call refreshClockEditors()
    testUi.getScreenTimeEdit().setup(TimeEditContext::RTC, 0, MenuID::DEF);
    testUi.changeScreen(&testUi.getScreenTimeEdit());
    rtclock.set(2028, 3, 5, 19, 45, 0);
    testUi.refreshClockEditors();
    TEST_ASSERT_EQUAL_UINT8(19, testUi.getScreenTimeEdit()._teHour);
    TEST_ASSERT_EQUAL_UINT8(45, testUi.getScreenTimeEdit()._teMin);
    TEST_ASSERT_EQUAL_UINT16(2028, testUi.getDateEditYear());

    // Saving FREQ_DAYS without valid RTC keeps custom_ref_day at 0xFFFFFFFFUL
    gState.rtc_valid = false;
    gState.custom_ref_day = 12345UL;
    testUi.getScreenDurPick().setup(3, DurContext::FREQ_DAYS, 0, MenuID::CFG_CUSTOM);
    testUi.changeScreen(&testUi.getScreenDurPick());
    simulateClick(testUi);
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFUL, gState.custom_ref_day);
}

static void test_ui_settings_logs_unknown_confirm_and_missing_rtc_warning(void) {
    gState.setup_done = true;
    rtclock.begin();
    rtclock.set(2026, 6, 15, 10, 0, 0);
    testUi.begin();

    // 1. Backlight timeout actions: seconds, always-on, and invalid format guard
    Serial.reset();
    testUi.dispatchAction(MenuAction::setBacklight(30000UL));
    TEST_ASSERT_EQUAL_UINT32(30000UL, gState.backlight_timeout_ms);
#if LOG_LEVEL >= LVL_INFO
    char expectedBlSec[96];
    snprintf(expectedBlSec, sizeof(expectedBlSec), TXT_LOG_UI_BL_SEC, 30UL);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedBlSec) != std::string::npos);
#endif

    Serial.reset();
    testUi.dispatchAction(MenuAction::setBacklight(BACKLIGHT_TIMEOUT_NEVER));
    TEST_ASSERT_EQUAL_UINT32(BACKLIGHT_TIMEOUT_NEVER, gState.backlight_timeout_ms);
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_UI_BL_NEVER) != std::string::npos);
#endif

    Serial.reset();
    testUi.dispatchAction(MenuAction::setBacklight(1000UL));
#if LOG_LEVEL >= LVL_WARN
    char expectedBadBl[96];
    snprintf(expectedBadBl, sizeof(expectedBadBl), TXT_LOG_UI_UNKNOWN_ACTION, "bl");
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedBadBl) != std::string::npos);
#endif

    // 2. Editor save logs: CFG_ZONE, FREQ_DAYS, NUM_CYCLES, CUSTOM_CYCLE (quiet scheduler refresh)
    Serial.reset();
    testUi.getScreenDurPick().setup(12, DurContext::CFG_ZONE, 0, MenuID::CFG_ZONAS);
    testUi.changeScreen(&testUi.getScreenDurPick());
    simulateClick(testUi);
#if LOG_LEVEL >= LVL_INFO
    char expectedZoneSet[96];
    snprintf(expectedZoneSet, sizeof(expectedZoneSet), TXT_LOG_UI_ZONE_SET,
             1, gState.zones[0].name, TXT_SER_ENABLED, 12U);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedZoneSet) != std::string::npos);
#endif

    Serial.reset();
    testUi.getScreenDurPick().setup(4, DurContext::FREQ_DAYS, 0, MenuID::CFG_CUSTOM);
    testUi.changeScreen(&testUi.getScreenDurPick());
    simulateClick(testUi);
#if LOG_LEVEL >= LVL_INFO
    char expectedFreq[96];
    snprintf(expectedFreq, sizeof(expectedFreq), TXT_LOG_UI_INTERVAL_SET, 4U);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedFreq) != std::string::npos);
#endif

    Serial.reset();
    testUi.getScreenDurPick().setup(2, DurContext::NUM_CYCLES, 0, MenuID::CFG_CUSTOM);
    testUi.changeScreen(&testUi.getScreenDurPick());
    simulateClick(testUi);
#if LOG_LEVEL >= LVL_INFO
    char expectedCycles[96];
    snprintf(expectedCycles, sizeof(expectedCycles), TXT_LOG_UI_CYCLES_SET, 2U);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedCycles) != std::string::npos);
#endif

    Serial.reset();
    testUi.getScreenTimeEdit().setup(TimeEditContext::CUSTOM_CYCLE, 0, MenuID::CFG_CUSTOM);
    testUi.changeScreen(&testUi.getScreenTimeEdit());
    simulateRotate(testUi, 1); // change hour so edit is non-noop
    simulateClick(testUi); // hours -> minutes
    simulateClick(testUi); // save slot
#if LOG_LEVEL >= LVL_INFO
    char expectedSlot[96];
    snprintf(expectedSlot, sizeof(expectedSlot), TXT_LOG_UI_SLOT_SET,
             1, (unsigned)MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].slots[0].hour,
             (unsigned)MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].slots[0].minute);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedSlot) != std::string::npos);
#endif

    // 3. Confirming "general" with all zones disabled logs TXT_LOG_START_NO_ZONES
    for (int i = 0; i < NUM_ZONES; i++) {
        gState.zones[i].enabled = false;
        gState.zones[i].duration_min = 0;
    }
    Serial.reset();
    TEST_ASSERT_TRUE(testUi.executeConfirmed(ConfirmAction::general()));
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_START_NO_ZONES) != std::string::npos);
#endif

    // 4. Unknown/NONE confirm action logs warning and shows error screen instead of "-- EXECUTED --"
    testUi.getScreenConfirm().setup("Test?", "", MenuID::MAIN, ConfirmAction::none());
    testUi.changeScreen(&testUi.getScreenConfirm());
    testUi.getScreenConfirm()._selectionOk = true;
    Serial.reset();
    simulateClick(testUi);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_NOT_NULL(strstr(testUi.getScreenInfo()._rows[0], TXT_ERR_TITLE));
#if LOG_LEVEL >= LVL_WARN
    char expectedUnknown[96];
    snprintf(expectedUnknown, sizeof(expectedUnknown), TXT_LOG_UI_UNKNOWN_ACTION, "none");
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedUnknown) != std::string::npos);
#endif

    // 5. ScreenTimeEdit(RTC) when hardware RTC is disconnected logs TXT_LOG_RTC_NOT_FOUND
    rtclock._found = false;
    mockRtc.mockPresent = false;
    testUi.getScreenTimeEdit().setup(TimeEditContext::RTC, 0, MenuID::DEF);
    testUi.changeScreen(&testUi.getScreenTimeEdit());
    simulateClick(testUi); // hours -> minutes
    Serial.reset();
    simulateClick(testUi); // attempt save -> missing RTC
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_RTC_NOT_FOUND) != std::string::npos);
#endif
}

static void test_display_recover_flushes_shadow_and_sync_catches_always_on_lcd_fault(void) {
    // 1. Display::recover() while _displayOn == true immediately restores _shadow onto LCD
    testDisp.setRows("Line0", "Line1", "Line2", "Line3");
    testDisp._lcd.clear();
    TEST_ASSERT_EQUAL_STRING("                    ", testDisp._lcd.getRow(0));
    testDisp.recover();
    TEST_ASSERT_EQUAL_STRING("Line0               ", testDisp._lcd.getRow(0));
    TEST_ASSERT_EQUAL_STRING("Line1               ", testDisp._lcd.getRow(1));
    TEST_ASSERT_EQUAL_STRING("Line2               ", testDisp._lcd.getRow(2));
    TEST_ASSERT_EQUAL_STRING("Line3               ", testDisp._lcd.getRow(3));

    // 2. In BACKLIGHT_TIMEOUT_NEVER mode on ScreenIdle, an LCD-only I2C failure detected at a
    //    minute tick (or 60s refresh) reaches _consecErrors >= 3 within ~2s via UI::update()
    _i2cRecoverCallbackCalls = 0;
    testDisp.setErrorCallback(_mockI2cRecoverCb);
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.backlight_timeout_ms = BACKLIGHT_TIMEOUT_NEVER;
    gState.now = { 2026, 6, 15, 10, 0, 0, 1, 1781517600UL };
    testUi.begin();
    testUi.goIdle();

    // Inject LCD-only I2C failure and trigger 1 minute rollover (error #1)
    testDisp._lcd.mockI2cError = 1;
    gState.now.min = 1;
    advanceMockMillis(1000);
    testUi.update();
    TEST_ASSERT_TRUE(testDisp.hasBusFault());
    TEST_ASSERT_EQUAL_UINT8(1, testDisp._consecErrors);
    TEST_ASSERT_EQUAL_UINT8(0, _i2cRecoverCallbackCalls);

    // Without another minute change, 1s UI sync retries dirty rows -> hits 3 errors in 2s!
    advanceMockMillis(1000);
    testUi.update();
    TEST_ASSERT_EQUAL_UINT8(2, testDisp._consecErrors);
    TEST_ASSERT_EQUAL_UINT8(0, _i2cRecoverCallbackCalls);

    advanceMockMillis(1000);
    testUi.update();
    TEST_ASSERT_EQUAL_UINT8(1, _i2cRecoverCallbackCalls);

    testDisp._lcd.mockI2cError = 0;
    testDisp.setErrorCallback(nullptr);
}

static void test_ui_idle_displays_battery_low_warning_immediately_and_clears_on_set(void) {
    gState.setup_done = true;
    rtclock.begin();
    rtclock.set(2026, 6, 15, 10, 0, 0);
    testUi.begin();
    testUi.goIdle();

    // Row 1 is blank while battery is healthy
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_RTC_BAT) == nullptr);

    // Mid-run battery loss (mockLostPower=true) surfaces warning immediately on LCD Row 1 while keeping clock
    mockRtc.mockLostPower = true;
    advanceMockMillis(31000);
    rtclock.update();
    testUi.update();
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_TRUE(rtclock.isBatteryLow());
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(0), "10:00") != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_RTC_BAT) != nullptr);

    // Explicitly setting the clock clears the battery warning from ScreenIdle
    TEST_ASSERT_TRUE(rtclock.set(2026, 6, 15, 10, 5, 0));
    testUi.update();
    TEST_ASSERT_FALSE(rtclock.isBatteryLow());
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_RTC_BAT) == nullptr);

    // Cold boot with dead battery (!rtc_valid) shows battery warning alongside time-set prompt
    rtclock = RTClock();
    mockRtc.resetMock();
    gState.rtc_valid = false;
    mockRtc.mockLostPower = true;
    TEST_ASSERT_TRUE(rtclock.begin());
    testUi.goIdle();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(0), "--:--") != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_RTC_BAT) != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(3), TXT_IDLE_SET_TIME) != nullptr);
}

static void initUiIdleFixture(void) {
    gState.setup_done = true;
    rtclock.begin();
    rtclock.set(2026, 6, 15, 10, 0, 0);
    history.clear();
    testUi.begin();
    testUi.goIdle();
}

static void test_ui_immediate_save_on_edit(void) {
    initUiIdleFixture();
    // Immediate save on UI edit without waiting for goIdle()
    gState.backlight_timeout_ms = 120000UL;
    storage.save();
    testUi.dispatchAction(MenuAction::setBacklight(60000UL));
    TEST_ASSERT_EQUAL_UINT32(60000UL, gState.backlight_timeout_ms);
    gState.backlight_timeout_ms = 120000UL;
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL_UINT32(60000UL, gState.backlight_timeout_ms);
}

static void test_ui_quiet_wake_recovery_without_log_spam(void) {
    initUiIdleFixture();
    // Wake from displayOff() runs quiet Display::recover(true) without recovery log spam
    testDisp.displayOff();
    testDisp.backlightOff();
    uint32_t prevClears = testDisp._lcd.clearCalls;
    Serial.reset();
    simulateRotate(testUi, 1);
    TEST_ASSERT_TRUE(testDisp.isDisplayOn());
    TEST_ASSERT_EQUAL_UINT32(prevClears + 1, testDisp._lcd.clearCalls);
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_LCD_RECOVERED) == std::string::npos);
#endif
}

static void test_ui_periodic_6h_lcd_recovery(void) {
    initUiIdleFixture();
    // Periodic 6h LCD re-init while idle, display ON, and not watering
    gState.backlight_timeout_ms = BACKLIGHT_TIMEOUT_NEVER;
    testUi.goIdle();
    uint32_t prevClears = testDisp._lcd.clearCalls;
    advanceMockMillis(6UL * 3600UL * 1000UL);
    Serial.reset();
    testUi.update();
    TEST_ASSERT_EQUAL_UINT32(prevClears + 1, testDisp._lcd.clearCalls);
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_LCD_RECOVERED) == std::string::npos);
#endif
}

static void test_display_exponential_backoff_on_persistent_i2c_fault(void) {
    // Exponential backoff on persistent LCD I2C failure (10s -> 60s -> 300s)
    _i2cRecoverCallbackCalls = 0;
    testDisp.setErrorCallback(_mockI2cRecoverCb);
    testDisp._lcd.mockI2cError = 1;
    for (int i = 0; i < 3; i++) testDisp.setRows("A", "B", "C", "D");
    TEST_ASSERT_EQUAL_UINT8(1, _i2cRecoverCallbackCalls);

    advanceMockMillis(10000);
    for (int i = 0; i < 3; i++) testDisp.setRows("A", "B", "C", "D");
    TEST_ASSERT_EQUAL_UINT8(2, _i2cRecoverCallbackCalls);

    // After 2nd attempt, cooldown becomes 60s (10s is not enough)
    advanceMockMillis(10000);
    for (int i = 0; i < 3; i++) testDisp.setRows("A", "B", "C", "D");
    TEST_ASSERT_EQUAL_UINT8(2, _i2cRecoverCallbackCalls);

    advanceMockMillis(50000);
    for (int i = 0; i < 3; i++) testDisp.setRows("A", "B", "C", "D");
    TEST_ASSERT_EQUAL_UINT8(3, _i2cRecoverCallbackCalls);

    // After 3rd attempt, cooldown becomes 300s (60s is not enough)
    advanceMockMillis(60000);
    for (int i = 0; i < 3; i++) testDisp.setRows("A", "B", "C", "D");
    TEST_ASSERT_EQUAL_UINT8(3, _i2cRecoverCallbackCalls);

    testDisp._lcd.mockI2cError = 0;
    advanceMockMillis(1000);
    testDisp.setRows("OK0", "OK1", "OK2", "OK3");
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    TEST_ASSERT_EQUAL_UINT32(10000UL, testDisp._recoverCooldownMs);
    testDisp.setErrorCallback(nullptr);
}

static void test_ui_idle_last_watering_history_err_and_rtc_missing(void) {
    initUiIdleFixture();
    // ScreenIdle shows Last watering, History unavail, and RTC disconnected
    HistoryEntry he = { 2026, 6, 14, 8, 30, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(he);
    testUi.goIdle();
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(2), "14") != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(2), "08:30") != nullptr);

    history._ready = false;
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(2), TXT_IDLE_HIST_ERR) != nullptr);
    history._ready = true;

    rtclock._found = false;
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_RTC_MISSING) != nullptr);
}

inline static Display* _throttledDispPtr = nullptr;
inline static uint8_t  _throttledCbCalls = 0;
inline static bool     _simulateThrottle = false;
static void _mockThrottledI2cRecoverCb(void) {
    _throttledCbCalls++;
    if (_simulateThrottle && _throttledDispPtr) {
        _throttledDispPtr->onRecoveryThrottled();
    }
}

static void test_ui_setup_wizard_defers_nvs_writes_until_completion(void) {
    // Setup wizard defers NVS writes (including sel:4 custom mode) until completion
    gState.setup_done = false;
    gState.mode = AppMode::DESATIVADO;
    storage.save();
    rtclock.begin();
    rtclock.set(2026, 6, 15, 10, 0, 0);
    testUi.begin();
    TEST_ASSERT_TRUE(testUi.inSetup());
    testUi.dispatchAction(MenuAction::selectMode(4));
    TEST_ASSERT_EQUAL(AppMode::PERSONALIZADO, gState.mode);
    // NVS must still retain pre-wizard state until setup finishes
    AppState snapshot = gState;
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_FALSE(gState.setup_done);
    TEST_ASSERT_EQUAL(AppMode::DESATIVADO, gState.mode);
    gState = snapshot;

    testUi.dispatchAction(MenuAction::setupAdvance()); // CUSTOM_CONFIG -> ZONE_CONFIG
    testUi.dispatchAction(MenuAction::setupAdvance()); // ZONE_CONFIG -> COMPLETE
    simulateClick(testUi);                  // COMPLETE -> save & goIdle
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_FALSE(testUi.inSetup());
    gState.mode = AppMode::DESATIVADO;
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::PERSONALIZADO, gState.mode);
}

static void test_ui_wake_from_display_off_skips_stale_shadow_flush(void) {
    initUiIdleFixture();
    // Wake from displayOff() does NOT flush stale shadow text prior to ScreenIdle::render()
    gState.backlight_timeout_ms = 60000UL;
    testUi.goIdle();
    testDisp.displayOff();
    testDisp.backlightOff();
    rtclock.set(2026, 6, 15, 11, 5, 0);
    uint32_t prevClears = testDisp._lcd.clearCalls;
    testDisp._lcd.printCalls = 0;
    simulateRotate(testUi, 1);
    TEST_ASSERT_TRUE(testDisp.isDisplayOn());
    TEST_ASSERT_EQUAL_UINT32(prevClears + 1, testDisp._lcd.clearCalls);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(4, testDisp._lcd.printCalls);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(0), "11:05") != nullptr);
}

static void test_ui_periodic_6h_recovery_guards(void) {
    initUiIdleFixture();
    // 6h periodic LCD recovery is suppressed when watering, in setup, or under bus fault
    gState.backlight_timeout_ms = BACKLIGHT_TIMEOUT_NEVER;
    testUi.goIdle();
    advanceMockMillis(6UL * 3600UL * 1000UL);
    uint32_t prevClears = testDisp._lcd.clearCalls;
    gState.watering.active = true;
    testUi.update();
    TEST_ASSERT_EQUAL_UINT32(prevClears, testDisp._lcd.clearCalls);
    gState.watering.active = false;

    testUi.setInSetup(true);
    testUi.update();
    TEST_ASSERT_EQUAL_UINT32(prevClears, testDisp._lcd.clearCalls);
    testUi.setInSetup(false);

    testDisp._busFault = true;
    testUi.update();
    TEST_ASSERT_EQUAL_UINT32(prevClears, testDisp._lcd.clearCalls);
    testDisp._busFault = false;
    testUi.update(); // now all guards are clear -> 6h recover executes
    TEST_ASSERT_EQUAL_UINT32(prevClears + 1, testDisp._lcd.clearCalls);
}

static void test_display_throttled_recovery_defers_without_escalating_backoff(void) {
    // Shared recoverI2C() throttle defers without escalating backoff; full 300s backoff fires 4th attempt
    _throttledDispPtr = &testDisp;
    _throttledCbCalls = 0;
    _simulateThrottle = true;
    testDisp.setErrorCallback(_mockThrottledI2cRecoverCb);
    testDisp._lcd.mockI2cError = 1;
    for (int i = 0; i < 3; i++) testDisp.setRows("A", "B", "C", "D");
    TEST_ASSERT_EQUAL_UINT8(1, _throttledCbCalls);
    TEST_ASSERT_EQUAL_UINT8(0, testDisp._recoverAttempts);
    TEST_ASSERT_EQUAL_UINT32(10000UL, testDisp._recoverCooldownMs);

    _simulateThrottle = false;
    advanceMockMillis(10000UL);
    for (int i = 0; i < 3; i++) testDisp.setRows("A", "B", "C", "D"); // attempt 1 -> 10s
    TEST_ASSERT_EQUAL_UINT8(2, _throttledCbCalls);
    TEST_ASSERT_EQUAL_UINT8(1, testDisp._recoverAttempts);

    advanceMockMillis(10000UL);
    for (int i = 0; i < 3; i++) testDisp.setRows("A", "B", "C", "D"); // attempt 2 -> 60s
    TEST_ASSERT_EQUAL_UINT8(3, _throttledCbCalls);
    advanceMockMillis(60000UL);
    for (int i = 0; i < 3; i++) testDisp.setRows("A", "B", "C", "D"); // attempt 3 -> 300s
    TEST_ASSERT_EQUAL_UINT8(4, _throttledCbCalls);
    TEST_ASSERT_EQUAL_UINT32(300000UL, testDisp._recoverCooldownMs);

    advanceMockMillis(299999UL);
    for (int i = 0; i < 3; i++) testDisp.setRows("A", "B", "C", "D"); // still inside 300s
    TEST_ASSERT_EQUAL_UINT8(4, _throttledCbCalls);
    advanceMockMillis(1UL);
    for (int i = 0; i < 3; i++) testDisp.setRows("A", "B", "C", "D"); // fires 4th attempt at 300s
    TEST_ASSERT_EQUAL_UINT8(5, _throttledCbCalls);

    testDisp._lcd.mockI2cError = 0;
    testDisp.setRows("OK0", "OK1", "OK2", "OK3");
    testDisp.setErrorCallback(nullptr);
}

static void test_ui_idle_cold_rtc_missing_and_battery_priority(void) {
    // Cold boot missing RTC (!gState.rtc_valid && !isPresent) shows RTC missing on Row 1 + Set Time on Row 3,
    // and battery-low warning takes priority over !isPresent; verify formatted Last watering date
    gState.setup_done = true;
    gState.rtc_valid = true;
    HistoryEntry he = { 2026, 6, 14, 8, 30, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(he);
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = false;
    gState.rtc_valid = false;
    TEST_ASSERT_FALSE(rtclock.begin());
    testUi.begin();
    testUi.goIdle();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(0), "--:--") != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_RTC_MISSING) != nullptr);
    char expectedLast[LCD_COLS + 1];
    snprintf(expectedLast, sizeof(expectedLast), TXT_IDLE_LAST_FMT, 14, TXT_MONTH_JUN, 8, 30);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(2), expectedLast) != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(3), TXT_IDLE_SET_TIME) != nullptr);

    rtclock._batteryLow = true;
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_RTC_BAT) != nullptr);
}

static void test_ui_time_edit_hw_write_fail_leaves_rtc_invalid(void) {
    // Failed hardware write in ScreenTimeEdit leaves rtc_valid == false (no silent SW fallback)
    rtclock = RTClock();
    mockRtc.resetMock();
    mockRtc.mockPresent = true;
    mockRtc.mockAdjustFail = true;
    rtclock._found = true;
    gState.rtc_valid = false;
    gState.now = { 2026, 1, 1, 0, 0, 0, 4, 0 };
    testUi.setInSetup(false);
    testUi.setDateCache(2026, 6, 15);
    testUi.getScreenTimeEdit().setup(TimeEditContext::RTC, 0, MenuID::DEF);
    testUi.changeScreen(&testUi.getScreenTimeEdit());
    simulateClick(testUi); // hour -> min
    simulateClick(testUi); // attempt save -> hwOk == false
    TEST_ASSERT_FALSE(gState.rtc_valid);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
}

static void test_ui_num_cycles_preserves_slots_and_zeroes_trailing(void) {
    // NUM_CYCLES with unchanged slot_count preserves custom times; decreasing zeroes unused trailing slots
    gState.setup_done = true;
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 2;
    cs.slots[0] = { 6, 15 };
    cs.slots[1] = { 19, 45 };
    cs.slots[2] = { 22, 0 };
    testUi.begin();

    testUi.getScreenDurPick().setup(2, DurContext::NUM_CYCLES, 0, MenuID::CFG_CUSTOM);
    testUi.changeScreen(&testUi.getScreenDurPick());
    simulateClick(testUi); // unchanged count -> preserve slots
    TEST_ASSERT_EQUAL_UINT8(2, cs.slot_count);
    TEST_ASSERT_EQUAL_UINT8(6, cs.slots[0].hour);
    TEST_ASSERT_EQUAL_UINT8(15, cs.slots[0].minute);
    TEST_ASSERT_EQUAL_UINT8(19, cs.slots[1].hour);
    TEST_ASSERT_EQUAL_UINT8(45, cs.slots[1].minute);

    testUi.getScreenDurPick().setup(1, DurContext::NUM_CYCLES, 0, MenuID::CFG_CUSTOM);
    testUi.changeScreen(&testUi.getScreenDurPick());
    simulateClick(testUi); // decrease 2 -> 1 -> zeroes trailing slots
    TEST_ASSERT_EQUAL_UINT8(1, cs.slot_count);
    TEST_ASSERT_EQUAL_UINT8(0, cs.slots[1].hour);
    TEST_ASSERT_EQUAL_UINT8(0, cs.slots[1].minute);
    TEST_ASSERT_EQUAL_UINT8(0, cs.slots[2].hour);
}

static void test_ui_custom_cycle_logs_post_sort_index(void) {
    // CUSTOM_CYCLE logs post-sort index when editing slot 2 earlier than slot 1
    gState.setup_done = true;
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 20, 0 };
    testUi.begin();

    testUi.getScreenTimeEdit().setup(TimeEditContext::CUSTOM_CYCLE, 1, MenuID::CFG_CUSTOM);
    testUi.changeScreen(&testUi.getScreenTimeEdit());
    testUi.getScreenTimeEdit()._teHour = 6;
    testUi.getScreenTimeEdit()._teMin = 30;
    testUi.getScreenTimeEdit()._teField = 1;
    Serial.reset();
    simulateClick(testUi);
    TEST_ASSERT_EQUAL_UINT8(6, cs.slots[0].hour);
    TEST_ASSERT_EQUAL_UINT8(30, cs.slots[0].minute);
#if LOG_LEVEL >= LVL_INFO
    char expectedPostSort[96];
    snprintf(expectedPostSort, sizeof(expectedPostSort), TXT_LOG_UI_SLOT_SET, 1, 6U, 30U);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedPostSort) != std::string::npos);
#endif
}

static void test_ui_suspend_clamps_to_max_valid_unix(void) {
    // SUSPEND clamps suspended_until to UNIX_MAX_VALID (4102444799UL) near 2099-12-31
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.mode = AppMode::MEDIO;
    gState.now = { 2099, 12, 30, 12, 0, 0, 3, DateTime(2099, 12, 30, 12, 0, 0).unixtime() };
    testUi.begin();
    testUi.getScreenDurPick().setup(10, DurContext::SUSPEND, 0, MenuID::PROG);
    testUi.changeScreen(&testUi.getScreenDurPick());
    simulateClick(testUi);
    TEST_ASSERT_TRUE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(UNIX_MAX_VALID, gState.suspended_until);
}

static void test_ui_cancel_suspend_recomputes_next_slot(void) {
    // cancel_susp recomputes next_* immediately via scheduler.onModeChanged(false)
    initUiIdleFixture();
    gState.mode = AppMode::MEDIO; // 08:00, 20:00
    gState.suspended = true;
    gState.suspended_until = gState.now.unix + 86400UL;
    gState.next_hour = 0;
    gState.next_min = 0;
    testUi.dispatchAction(MenuAction::cancelSusp());
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT1_H, gState.next_hour);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT1_M, gState.next_min);
}

static void test_ui_idle_rerenders_on_same_minute_hour_change(void) {
    initUiIdleFixture();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(0), "10:00") != nullptr);
    gState.now.hour = 11; // same minute (00)
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(0), "11:00") != nullptr);
}

static void test_ui_menu_live_refresh_clamps_offset_and_updates_prog(void) {
    initUiIdleFixture();
    // ScreenMenu::update() clamps _off on MAIN shrink (no blank row) and live-refreshes PROG on suspension expiry
    gState.watering.active = true;
    testUi.goMenu(MenuID::MAIN); // 5 items (0..4)
    testUi.getScreenMenu()._cur = 4;
    testUi.getScreenMenu()._off = 2;
    testUi.getScreenMenu().render(testUi);
    gState.watering.active = false;
    testUi.update(); // shrinks 5 -> 4 items; _off must clamp to 1 so row 3 is not blank!
    TEST_ASSERT_EQUAL_UINT8(3, testUi.getScreenMenu()._cur);
    TEST_ASSERT_EQUAL_UINT8(1, testUi.getScreenMenu()._off);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(3), TXT_BACK) != nullptr);

    gState.mode = AppMode::MEDIO;
    gState.suspended = true;
    testUi.goMenu(MenuID::PROG);
    gState.suspended = false;
    testUi.update();
    bool hasSuspendOption = false;
    for (uint8_t i = 0; i < testUi.getScreenMenu()._itemCount; i++) {
        if (testUi.getScreenMenu()._items[i].action == MenuAction::durPick(DurContext::SUSPEND)) {
            hasSuspendOption = true;
        }
    }
    TEST_ASSERT_TRUE(hasSuspendOption);
}

static void test_ui_go_idle_during_setup_does_not_flush_config(void) {
    storage.clear();
    gState.setup_done = false;
    gState.mode = AppMode::DESATIVADO;
    testUi.setInSetup(true);
    testUi.flagConfigChanged();
    testUi.goIdle();
    TEST_ASSERT_FALSE(storage.load());
}

static void test_ui_strict_action_parsing_rejects_invalid_inputs(void) {
    initUiIdleFixture();
    // Strict action validation rejects out-of-range indices and backlight timeouts
    uint32_t prevBl = gState.backlight_timeout_ms;
    testUi.dispatchAction(MenuAction::setBacklight(4000000UL)); // > 3600000ms and != NEVER
    TEST_ASSERT_EQUAL_UINT32(prevBl, gState.backlight_timeout_ms);
    testUi.dispatchAction(MenuAction::cfgZone(NUM_ZONES));
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenIdle(), testUi._currentScreen);
    gState.custom_sel[0] = false;
    testUi.dispatchAction(MenuAction::toggleCustomZone(NUM_ZONES));
    TEST_ASSERT_FALSE(gState.custom_sel[0]);
    testUi.dispatchAction(MenuAction::timeEditCycle(MAX_SLOTS_PER_MODE));
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenIdle(), testUi._currentScreen);
    TEST_ASSERT_TRUE(testUi.executeConfirmed(ConfirmAction::testZone(NUM_ZONES)));
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_ui_factory_reset_repairs_unmounted_history_fs(void) {
    // Factory reset calls history.clear(true) and repairs unmounted FS (even while mountFail is active)
    gState.rtc_valid = true;
    HistoryEntry preReset = { 2026, 6, 15, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(preReset);
    LittleFS.mountFail = true;
    history.begin();
    TEST_ASSERT_FALSE(history.isReady());
    ESP.reset();
    TEST_ASSERT_TRUE(testUi.executeConfirmed(ConfirmAction::reset()));
    TEST_ASSERT_TRUE(history.isReady());
    TEST_ASSERT_TRUE(ESP.rebooted);
}

static void test_display_mid_frame_i2c_error_keeps_coherent_shadow(void) {
    // Mid-frame I2C error during setRows() must still stage rows 1..3 so recovery renders a coherent frame
    testDisp.setRows("Old0", "Old1", "Old2", "Old3");
    TEST_ASSERT_EQUAL_STRING("Old0                ", testDisp._lcd.getRow(0));
    TEST_ASSERT_EQUAL_STRING("Old3                ", testDisp._lcd.getRow(3));

    testDisp._lcd.mockI2cError = 1;
    testDisp.setRows("New0", "New1", "New2", "New3");
    TEST_ASSERT_TRUE(testDisp.hasBusFault());

    testDisp._lcd.mockI2cError = 0;
    advanceMockMillis(1000UL);
    testDisp.sync();
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    TEST_ASSERT_EQUAL_STRING("New0                ", testDisp._lcd.getRow(0));
    TEST_ASSERT_EQUAL_STRING("New1                ", testDisp._lcd.getRow(1));
    TEST_ASSERT_EQUAL_STRING("New2                ", testDisp._lcd.getRow(2));
    TEST_ASSERT_EQUAL_STRING("New3                ", testDisp._lcd.getRow(3));
}

static void test_ui_setup_welcome_wakes_with_backlight_never(void) {
    // Switching to Setup Welcome while asleep + BACKLIGHT_TIMEOUT_NEVER wakes and renders new screen cleanly
    gState.setup_done = true;
    gState.backlight_timeout_ms = 60000UL;
    testUi.begin();
    testUi.goIdle();
    testDisp.backlightOff();
    testDisp.displayOff();
    TEST_ASSERT_FALSE(testDisp.isDisplayOn());

    gState.setup_done = false;
    gState.backlight_timeout_ms = BACKLIGHT_TIMEOUT_NEVER;
    testUi.syncSetupState(); // enters ScreenSetupWelcome while display is still OFF
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenSetupWelcome(), testUi._currentScreen);

    testUi.update();
    TEST_ASSERT_TRUE(testDisp.isDisplayOn());
    TEST_ASSERT_TRUE(testDisp.isBacklightOn());
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(0), TXT_WELCOME) != nullptr);
}

static void test_display_sleep_i2c_error_keeps_logical_on_and_recovers(void) {
    // I2C error on backlightOff()/displayOff() keeps logical ON state, avoids retry storm, and recovers after bus clears
    gState.setup_done = true;
    gState.backlight_timeout_ms = 60000UL;
    testUi.begin();
    testDisp._lcd.mockI2cError = 1;
    testDisp.backlightOff();
    TEST_ASSERT_TRUE(testDisp.isBacklightOn());
    TEST_ASSERT_TRUE(testDisp.hasBusFault());
    testDisp.displayOff();
    TEST_ASSERT_TRUE(testDisp.isDisplayOn());

    // Bus clears -> sync() clears _busFault -> backlightOff() & displayOff() succeed cleanly
    testDisp._lcd.mockI2cError = 0;
    advanceMockMillis(1000UL);
    testDisp.sync();
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    testDisp.backlightOff();
    testDisp.displayOff();
    TEST_ASSERT_FALSE(testDisp.isBacklightOn());
    TEST_ASSERT_FALSE(testDisp.isDisplayOn());
}

static void test_ui_freq_days_unchanged_preserves_ref_day_and_triggers(void) {
    // FREQ_DAYS with unchanged interval preserves existing custom_ref_day and scheduler trigger locks
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.now = { 2026, 6, 15, 10, 0, 0, 1, DateTime(2026, 6, 15, 9, 0, 0).unixtime() };
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.interval_days = 3;
    const uint32_t origRefDay = 20000UL;
    gState.custom_ref_day = origRefDay;
    scheduler._lastTriggerUnix[0] = 1781500000UL;
    testUi.begin();

    testUi.getScreenDurPick().setup(3, DurContext::FREQ_DAYS, 0, MenuID::CFG_CUSTOM);
    testUi.changeScreen(&testUi.getScreenDurPick());
    simulateClick(testUi);
    TEST_ASSERT_EQUAL_UINT32(origRefDay, gState.custom_ref_day);
    TEST_ASSERT_EQUAL_UINT32(1781500000UL, scheduler._lastTriggerUnix[0]);
}

static void test_ui_time_edit_displays_normalized_spring_forward_dst_gap(void) {
    // ScreenTimeEdit displays effective normalized local time on spring-forward DST gap
    gState.auto_dst = true;
    rtclock = RTClock();
    mockRtc.resetMock();
    rtclock.begin();
    testUi.setInSetup(false);
    const DateTime gapLocal(DateTime(2026, 3, 29, 1, 30, 0).unixtime() + (int32_t)TIMEZONE_OFFSET * 3600L);
    const DateTime effLocal(gapLocal.unixtime() + 3600UL);
    testUi.setDateCache(gapLocal.year(), gapLocal.month(), gapLocal.day());
    testUi.getScreenTimeEdit().setup(TimeEditContext::RTC, 0, MenuID::DEF);
    testUi.getScreenTimeEdit()._teHour = gapLocal.hour();
    testUi.getScreenTimeEdit()._teMin = gapLocal.minute();
    testUi.getScreenTimeEdit()._teField = 1;
    testUi.changeScreen(&testUi.getScreenTimeEdit());
    simulateClick(testUi);
    char expectedDone[LCD_COLS + 1];
    snprintf(expectedDone, sizeof(expectedDone), TXT_TIME_FMT, (int)effLocal.hour(), (int)effLocal.minute());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDone(), testUi._currentScreen);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), expectedDone) != nullptr);
}

static void test_ui_confirm_post_enter_rotation_bounce_guard(void) {
    initUiIdleFixture();
    // ScreenConfirm 350ms post-enter rotation bounce guard protects destructive confirmation
    testUi.getScreenConfirm().setup("Erase ALL", "settings?", MenuID::DEF_AVANCADO, ConfirmAction::reset());
    testUi.changeScreen(&testUi.getScreenConfirm());
    TEST_ASSERT_FALSE(testUi.getScreenConfirm()._selectionOk);
    advanceMockMillis(200);
    simulateRotate(testUi, 1);
    TEST_ASSERT_FALSE(testUi.getScreenConfirm()._selectionOk);
    advanceMockMillis(200);
    simulateRotate(testUi, 1);
    TEST_ASSERT_TRUE(testUi.getScreenConfirm()._selectionOk);
}

static void test_ui_inplace_menu_toggles_preserve_cursor_and_scroll(void) {
    initUiIdleFixture();
    // In-place menu toggles (CUSTOM_ZONAS & toggle_dst) preserve cursor/scroll and copy action safely
    gState.custom_sel[3] = false;
    testUi.goMenu(MenuID::CUSTOM_ZONAS);
    simulateRotate(testUi, 3); // highlight Z4 (scrolls _off to 1)
    TEST_ASSERT_EQUAL_UINT8(3, testUi.getScreenMenu()._cur);
    TEST_ASSERT_EQUAL_UINT8(1, testUi.getScreenMenu()._off);
    simulateClick(testUi);     // toggles Z4 via ScreenMenu::handleClick()
    TEST_ASSERT_TRUE(gState.custom_sel[3]);
    TEST_ASSERT_EQUAL(MenuID::CUSTOM_ZONAS, testUi.getScreenMenu()._mid);
    TEST_ASSERT_EQUAL_UINT8(3, testUi.getScreenMenu()._cur);
    TEST_ASSERT_EQUAL_UINT8(1, testUi.getScreenMenu()._off);

    testUi.goMenu(MenuID::DEF_AVANCADO);
    bool foundDst = false;
    uint8_t dstIdx = 0;
    for (uint8_t i = 0; i < testUi.getScreenMenu()._itemCount; i++) {
        if (testUi.getScreenMenu()._items[i].action == MenuAction::toggleDst()) {
            dstIdx = i;
            foundDst = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(foundDst);
    bool prevDst = gState.auto_dst;
    testUi.getScreenMenu()._cur = dstIdx;
    simulateClick(testUi);
    TEST_ASSERT_EQUAL(!prevDst, gState.auto_dst);
    TEST_ASSERT_EQUAL(MenuID::DEF_AVANCADO, testUi.getScreenMenu()._mid);
    TEST_ASSERT_EQUAL_UINT8(dstIdx, testUi.getScreenMenu()._cur);
}

static void test_ui_time_edit_distinguishes_utc_range_error_from_missing_rtc(void) {
    initUiIdleFixture();
    // ScreenTimeEdit distinguishes UTC range rejection from missing RTC (normal & setup flows)
    gState.auto_dst = false;
    testUi.setInSetup(false);
    // Out-of-range cached year (or TZ-shifted UTC boundary) while hardware RTC is present
#if TIMEZONE_OFFSET > 0
    testUi.setDateCache(2020, 1, 1);
    uint8_t badH = 0;
#elif TIMEZONE_OFFSET < 0
    testUi.setDateCache(2099, 12, 31);
    uint8_t badH = 23;
#else
    testUi.setDateCache(2019, 12, 31);
    uint8_t badH = 23;
#endif
    testUi.getScreenTimeEdit().setup(TimeEditContext::RTC, 0, MenuID::DEF);
    testUi.getScreenTimeEdit()._teHour = badH;
    testUi.getScreenTimeEdit()._teMin = 0;
    testUi.getScreenTimeEdit()._teField = 1;
    testUi.changeScreen(&testUi.getScreenTimeEdit());
    simulateClick(testUi);
    TEST_ASSERT_TRUE(rtclock.isPresent());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_NOT_NULL(strstr(testUi.getScreenInfo()._rows[1], TXT_ERR_INVALID_DATE));
    TEST_ASSERT_NOT_NULL(strstr(testUi.getScreenInfo()._rows[2], TXT_ERR_DATE_RANGE));
    TEST_ASSERT_NULL(strstr(testUi.getScreenInfo()._rows[0], TXT_ERR_NO_RTC));
    simulateClick(testUi); // dismiss -> back to MenuID::DEF
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenMenu(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::DEF, testUi.getScreenMenu()._mid);

    // Same range error during Setup Wizard shows ScreenInfo (NOT skip_clock) and returns to ScreenDateEdit
    testUi.setInSetup(true);
    testUi._setupStep = SetupStep::DATE_TIME;
#if TIMEZONE_OFFSET > 0
    testUi.setDateCache(2020, 1, 1);
#elif TIMEZONE_OFFSET < 0
    testUi.setDateCache(2099, 12, 31);
#else
    testUi.setDateCache(2019, 12, 31);
#endif
    testUi.getScreenTimeEdit().setup(TimeEditContext::RTC, 0, MenuID::MAIN);
    testUi.getScreenTimeEdit()._teHour = badH;
    testUi.getScreenTimeEdit()._teMin = 0;
    testUi.getScreenTimeEdit()._teField = 1;
    testUi.changeScreen(&testUi.getScreenTimeEdit());
    simulateClick(testUi);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_NOT_NULL(strstr(testUi.getScreenInfo()._rows[1], TXT_ERR_INVALID_DATE));
    simulateClick(testUi); // dismiss -> returns to ScreenDateEdit
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDateEdit(), testUi._currentScreen);
}

static void test_ui_horarios_screen_uses_distinct_frequency_prefix(void) {
    initUiIdleFixture();
    // Schedule info screen uses "F:" frequency prefix (never duplicates "H:" on row 3)
    gState.mode = AppMode::MEDIO;
    testUi.dispatchAction(MenuAction::showSchedule());
    TEST_ASSERT_EQUAL_CHAR('H', testUi.getScreenInfo()._rows[2][0]);
    TEST_ASSERT_EQUAL_CHAR('F', testUi.getScreenInfo()._rows[3][0]);
    TEST_ASSERT_NOT_NULL(strstr(testUi.getScreenInfo()._rows[3], TXT_PROG_DAILY));

    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 2;
    cs.interval_days = 3;
    testUi.dispatchAction(MenuAction::showSchedule());
    TEST_ASSERT_EQUAL_CHAR('F', testUi.getScreenInfo()._rows[3][0]);
}

static void test_ui_idle_long_interval_shows_date_short_shows_weekday(void) {
    rtclock.begin();
    rtclock.set(2026, 6, 1, 9, 0, 0); // Monday June 1, 09:00
    gState.setup_done = true;
    gState.suspended = false;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;
    testUi.begin();

    // Custom interval >= 7 days shows explicit date (11Jun) instead of ambiguous weekday
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::EVERY_X_DAYS;
    cs.interval_days = 10;
    cs.slot_count = 1;
    cs.slots[0] = { 8, 0 };
    DateTime monLocal(2026, 6, 1, 0, 0, 0);
    gState.custom_ref_day = monLocal.unixtime() / 86400UL;
    testUi.goIdle();
    char expectedDate[21];
    snprintf(expectedDate, sizeof(expectedDate), "11%s", TXT_MONTH_JUN);
    TEST_ASSERT_NOT_NULL(strstr(testDisp._lcd.getRow(3), expectedDate));

    // Interval 3 days (< 7) keeps friendly weekday name (Thursday)
    cs.interval_days = 3;
    testUi.goIdle();
    TEST_ASSERT_NOT_NULL(strstr(testDisp._lcd.getRow(3), TXT_DOW_THU));
}

static void test_ui_idle_zero_enabled_zones_shows_warning(void) {
    initUiIdleFixture();
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;
    testUi.goIdle();

    // All zones disabled shows TXT_NO_ACTIVE_ZONES on ScreenIdle row 3 (live update too)
    gState.zones[0].enabled = false;
    gState.zones[0].duration_min = 0;
    testUi.update();
    TEST_ASSERT_NOT_NULL(strstr(testDisp._lcd.getRow(3), TXT_NO_ACTIVE_ZONES));
}

static void test_ui_suspend_zero_days_cancels_cleanly(void) {
    initUiIdleFixture();
    // DurContext::SUSPEND value 0 displays TXT_CANCEL and cancels cleanly without suspending
    testUi.getScreenDurPick().setup(SUSPEND_DEFAULT_DAYS, DurContext::SUSPEND, 0, MenuID::PROG);
    testUi.changeScreen(&testUi.getScreenDurPick());
    simulateRotate(testUi, -3); // 3 -> 0
    TEST_ASSERT_NOT_NULL(strstr(testDisp._lcd.getRow(1), TXT_CANCEL));
    simulateClick(testUi);
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0UL, gState.suspended_until);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenMenu(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::PROG, testUi.getScreenMenu()._mid);
}

static void test_ui_settings_date_edit_fails_fast_when_rtc_missing(void) {
    initUiIdleFixture();
    // Settings -> Date/Time fails fast when RTC is missing outside Setup Wizard
    rtclock._found = false;
    mockRtc.mockPresent = false;
    testUi.setInSetup(false);
    testUi.dispatchAction(MenuAction::dateEditRtc());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_NOT_NULL(strstr(testUi.getScreenInfo()._rows[0], TXT_ERR_NO_RTC));
}

static void test_ui_main_menu_live_rebuild_preserves_selected_action(void) {
    initUiIdleFixture();
    // MAIN menu live rebuild preserves cursor on selected action when stop_now inserts/removes
    testUi.goMenu(MenuID::MAIN);
    simulateRotate(testUi, 1); // highlight "Schedule" (go:prog) at index 1
    TEST_ASSERT_TRUE(testUi.getScreenMenu()._items[testUi.getScreenMenu()._cur].action == MenuAction::goMenu(MenuID::PROG));
    gState.watering.active = true;
    testUi.update();
    TEST_ASSERT_TRUE(testUi.getScreenMenu()._items[0].action == MenuAction::stopNow());
    TEST_ASSERT_TRUE(testUi.getScreenMenu()._items[testUi.getScreenMenu()._cur].action == MenuAction::goMenu(MenuID::PROG));
    gState.watering.active = false;
    testUi.update();
    TEST_ASSERT_TRUE(testUi.getScreenMenu()._items[testUi.getScreenMenu()._cur].action == MenuAction::goMenu(MenuID::PROG));
}

static void test_ui_setup_mode_includes_disabled_option(void) {
    initUiIdleFixture();
    // SETUP_MODE includes Disabled (sel:3) option
    testUi.goMenu(MenuID::SETUP_MODE);
    bool foundDisabled = false;
    for (uint8_t i = 0; i < testUi.getScreenMenu()._itemCount; i++) {
        if (testUi.getScreenMenu()._items[i].action == MenuAction::selectMode(3)) {
            foundDisabled = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(foundDisabled);
}

static void test_ui_setup_completion_retries_failed_save_on_throttle(void) {
    initUiIdleFixture();
    // Setup completion delegates failed-save retry solely to Storage (single save attempt, no duplicate goIdle() save)
    Preferences::writeFail = true;
    gState.setup_done = false;
    testUi.setInSetup(true);
    testUi.getScreenSetupWelcome().setup(true);
    testUi.changeScreen(&testUi.getScreenSetupWelcome());
    Serial.reset();
    simulateClick(testUi); // sets setup_done=true, single save() fails -> Storage arms _savePending
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_FALSE(testUi._configChanged);
    TEST_ASSERT_TRUE(storage.hasPendingSave());
#if LOG_LEVEL >= LVL_ERROR
    // Verify only one write-failure log was emitted (goIdle() did not re-call storage.save())
    char errMsg[96];
    snprintf(errMsg, sizeof(errMsg), TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_CFG);
    size_t firstPos = Serial.outputBuffer.find(errMsg);
    TEST_ASSERT_TRUE(firstPos != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(errMsg, firstPos + 1) == std::string::npos);
#endif

    Preferences::writeFail = false;
    advanceMockMillis(2000); // still within 5 s retry throttle
    storage.update();
    TEST_ASSERT_TRUE(storage.hasPendingSave());
    advanceMockMillis(3500); // >= 5 s -> Storage retries and succeeds
    storage.update();
    TEST_ASSERT_FALSE(storage.hasPendingSave());
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_TRUE(gState.setup_done);
}

static void test_display_recover_while_sleeping_keeps_display_off(void) {
    // Display::recover() while sleeping (_displayOn == false) never flips LCD displayState ON
    testDisp.displayOff();
    TEST_ASSERT_FALSE(testDisp._lcd.displayState);
    testDisp.recover(true, false);
    TEST_ASSERT_FALSE(testDisp._lcd.displayState);
}

static void test_display_failed_wake_arms_sync_retry(void) {
    // Failed backlightOn()/displayOn() arms sync retry so Display::sync() turns hardware back ON once I2C clears
    testDisp.displayOn();
    testDisp.backlightOff();
    testDisp.displayOff();
    TEST_ASSERT_FALSE(testDisp._lcd.backlightState);
    TEST_ASSERT_FALSE(testDisp._lcd.displayState);
    testDisp._lcd.mockI2cError = 1;
    testDisp.displayOn();
    testDisp.backlightOn();
    TEST_ASSERT_TRUE(testDisp.hasBusFault());
    TEST_ASSERT_FALSE(testDisp._lcd.displayState);
    TEST_ASSERT_FALSE(testDisp._lcd.backlightState);

    testDisp._lcd.mockI2cError = 0;
    advanceMockMillis(1000UL);
    testDisp.sync();
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    TEST_ASSERT_TRUE(testDisp._lcd.displayState);
    TEST_ASSERT_TRUE(testDisp._lcd.backlightState);
}

static void test_ui_cancel_suspend_preserves_persisted_triggers(void) {
    initUiIdleFixture();
    // cancel_susp refreshes next_* WITHOUT clearing persisted DST fall-back trigger guards
    gState.mode = AppMode::MEDIO;
    gState.suspended = true;
    gState.suspended_until = gState.now.unix + 86400UL;
    const uint32_t savedTrigger = gState.now.unix - 1800UL;
    scheduler._lastTriggerUnix[0] = savedTrigger;
    storage.saveLastTriggers(scheduler._lastTriggerUnix, MAX_SLOTS_PER_MODE);
    testUi.dispatchAction(MenuAction::cancelSusp());
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(savedTrigger, scheduler._lastTriggerUnix[0]);
    uint32_t persistedTr[MAX_SLOTS_PER_MODE] = {};
    TEST_ASSERT_TRUE(storage.loadLastTriggers(persistedTr, MAX_SLOTS_PER_MODE));
    TEST_ASSERT_EQUAL_UINT32(savedTrigger, persistedTr[0]);
}

static void test_ui_confirm_setup_handles_none_action(void) {
    // ScreenConfirm::setup() handles ConfirmAction::none() safely
    testUi.getScreenConfirm().setup("Line1", "Line2", MenuID::MAIN, ConfirmAction::none());
    TEST_ASSERT_TRUE(testUi.getScreenConfirm()._action == ConfirmAction::none());
}

static void test_ui_blocks_manual_and_test_while_watering_active(void) {
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1] = { "Z2", false, 0 };
    gState.zones[2] = { "Z3", false, 0 };
    gState.zones[3] = { "Z4", false, 0 };
    gState.custom_sel[0] = true;
    gState.custom_dur_min = 3;
    testUi.begin();

    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::AUTO));
    TEST_ASSERT_TRUE(gState.watering.active);

    // Early menu gates block entering MANUAL and TESTES while watering is active
    testUi.dispatchAction(MenuAction::goMenu(MenuID::MANUAL));
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_WATERING_ACTIVE) != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(2), TXT_STOP_FIRST) != nullptr);

    testUi.goIdle();
    testUi.dispatchAction(MenuAction::goMenu(MenuID::TESTES));
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_WATERING_ACTIVE) != nullptr);

    // Late confirm gates (e.g. AUTO started while sitting on ScreenConfirm) also block and return true
    const ConfirmAction blockedActions[] = {
        ConfirmAction::general(), ConfirmAction::custom(),
        ConfirmAction::testAll(), ConfirmAction::testZone(0)
    };
    for (size_t i = 0; i < sizeof(blockedActions) / sizeof(blockedActions[0]); i++) {
        testUi.goIdle();
        TEST_ASSERT_TRUE(testUi.executeConfirmed(blockedActions[i]));
        TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
        TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_WATERING_ACTIVE) != nullptr);
    }

    // Active AUTO run remains intact
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl.activeTrigger());
}

static void test_ui_idle_displays_skipped_slot_notice(void) {
    scheduler = Scheduler();
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    rtclock.begin();
    rtclock.set(2026, 6, 15, 7, 59, 0);
    scheduler.begin();
    testUi.begin();

    // MANUAL General overlaps 08:00 -> skipped indicator set
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    rtclock.set(2026, 6, 15, 8, 0, 0);
    scheduler.update();
    TEST_ASSERT_TRUE(scheduler.hasSkippedSlot());
    wateringCtrl.stop();

    testUi.update();
    char expected[LCD_COLS + 1];
    snprintf(expected, sizeof(expected), TXT_IDLE_SKIPPED_FMT, 8, 0);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), expected) != nullptr);
}

static void test_ui_shows_config_lost_alert_only_on_load_failure(void) {
    // 1. Fresh empty NVS -> Setup Welcome directly (no false error screen)
    storage.clear();
    initAppState();
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_FALSE(storage.configLoadFailed());
    testUi.begin();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenSetupWelcome(), testUi._currentScreen);

    // 2. Corrupt NVS load failure -> persistent ScreenInfo alert before Setup Welcome
    uint8_t garbage[44];
    memset(garbage, 0xEE, sizeof(garbage));
    prefs.putBytes("cfg", garbage, sizeof(garbage));
    initAppState();
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_TRUE(storage.configLoadFailed());

    testUi.begin();
    TEST_ASSERT_TRUE(testUi.inSetup());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(0), TXT_ERR_CFG_LOST_TITLE) != nullptr);

    // Must remain visible past IDLE_TIMEOUT_MS until acknowledged
    advanceMockMillis(IDLE_TIMEOUT_MS + 5000UL);
    testUi.update();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);

    // Clicking advances into Setup Welcome
    simulateClick(testUi);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenSetupWelcome(), testUi._currentScreen);
}

static void test_display_late_hotplug_runs_lcd_init_before_writing_rows(void) {
    // Boot with LCD missing (NACK on begin()): HD44780 4-bit init never ran
    Display hotDisp;
    hotDisp._lcd.mockI2cError = 1;
    hotDisp.begin();
    TEST_ASSERT_TRUE(hotDisp.hasBusFault());
    TEST_ASSERT_TRUE(hotDisp._initNeeded);
    TEST_ASSERT_FALSE(hotDisp._lcd.initialized);

    // One frame fails before hitting 3 consecutive errors (stages shadow rows)
    hotDisp.setRows("Row0", "Row1", "Row2", "Row3");
    TEST_ASSERT_TRUE(hotDisp.hasBusFault());
    TEST_ASSERT_TRUE(hotDisp._initNeeded);
    TEST_ASSERT_EQUAL_UINT8(2, hotDisp._consecErrors);

    // LCD comes online before 3rd error -> next sync() MUST run 4-bit init() before printing rows
    hotDisp._lcd.mockI2cError = 0;
    const uint32_t initsBefore = hotDisp._lcd.initCalls;
    advanceMockMillis(1000UL);
    hotDisp.sync();
    TEST_ASSERT_FALSE(hotDisp.hasBusFault());
    TEST_ASSERT_FALSE(hotDisp._initNeeded);
    TEST_ASSERT_TRUE(hotDisp._lcd.initialized);
    TEST_ASSERT_EQUAL_UINT32(initsBefore + 1, hotDisp._lcd.initCalls);
    TEST_ASSERT_TRUE(hotDisp._lcd.displayState);
    TEST_ASSERT_TRUE(hotDisp._lcd.backlightState);
    TEST_ASSERT_EQUAL_STRING("Row0                ", hotDisp._lcd.getRow(0));
    TEST_ASSERT_EQUAL_STRING("Row3                ", hotDisp._lcd.getRow(3));
}

static void test_ui_confirm_done_back_menu_config_lost_no_flash_and_custom_setup_single_save(void) {
    initUiIdleFixture();
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;
    gState.custom_sel[0] = true;
    gState.custom_dur_min = 3;

    // 1. Confirming custom run routes ScreenDone back to MAIN (not MANUAL while watering is active)
    testUi.getScreenConfirm().setup("Zonas: Z1", "Dur: 3 min", MenuID::MANUAL, ConfirmAction::custom());
    testUi.changeScreen(&testUi.getScreenConfirm());
    advanceMockMillis(400UL);
    simulateRotate(testUi, 1); // select OK
    simulateClick(testUi);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDone(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::MAIN, testUi.getScreenDone()._backMenu);
    wateringCtrl.stop();

    // Confirming test run also routes ScreenDone back to MAIN (while Cancel still returns to TESTES)
    testUi.getScreenConfirm().setup("Test Z1", "5s?", MenuID::TESTES, ConfirmAction::testZone(0));
    testUi.changeScreen(&testUi.getScreenConfirm());
    simulateClick(testUi); // Cancel (default selection is Back)
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenMenu(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::TESTES, testUi.getScreenMenu()._mid);

    testUi.getScreenConfirm().setup("Test Z1", "5s?", MenuID::TESTES, ConfirmAction::testZone(0));
    testUi.changeScreen(&testUi.getScreenConfirm());
    advanceMockMillis(400UL);
    simulateRotate(testUi, 1); // select OK
    simulateClick(testUi);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDone(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::MAIN, testUi.getScreenDone()._backMenu);
    wateringCtrl.stop();

    // 2. Corrupt NVS boot does NOT flash Welcome screen before ScreenInfo config-lost alert
    uint8_t garbage[44];
    memset(garbage, 0xEE, sizeof(garbage));
    prefs.putBytes("cfg", garbage, sizeof(garbage));
    initAppState();
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_TRUE(storage.configLoadFailed());
    testDisp.begin();
    testDisp._lcd.printCalls = 0;
    testUi.begin();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(4, testDisp._lcd.printCalls);

    // 3. Completing Setup Wizard in PERSONALIZADO performs a single NVS config save (no double seq bump)
    storage.clear();
    initAppState();
    rtclock.begin();
    rtclock.set(2026, 6, 15, 10, 0, 0);
    gState.mode = AppMode::PERSONALIZADO;
    gState.custom_ref_day = 0xFFFFFFFFUL;
    testUi.setInSetup(true);
    testUi.flagConfigChanged();
    testUi.getScreenSetupWelcome().setup(true);
    testUi.changeScreen(&testUi.getScreenSetupWelcome());
    simulateClick(testUi);
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_NOT_EQUAL(0xFFFFFFFFUL, gState.custom_ref_day);
    TEST_ASSERT_EQUAL_UINT32(1UL, storage._configSeq);
}

static void test_ui_sync_setup_resets_activity_and_history_menu_live_refreshes(void) {
    // 1. Exiting Setup Wizard via syncSetupState() (e.g. import_config) resets _lastActivity so LCD stays lit
    gState.setup_done = false;
    gState.backlight_timeout_ms = 120000UL;
    testUi.begin();
    TEST_ASSERT_TRUE(testUi.inSetup());

    advanceMockMillis(300000UL); // 5 min sitting in Setup Wizard (> backlight + display off)
    gState.setup_done = true;
    testUi.syncSetupState();
    testUi.update();
    TEST_ASSERT_FALSE(testUi.inSetup());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenIdle(), testUi._currentScreen);
    TEST_ASSERT_TRUE(testDisp.isBacklightOn());
    TEST_ASSERT_TRUE(testDisp.isDisplayOn());

    // 2. MenuID::HISTORICO live-rebuilds when a watering record is added while viewing History
    gState.rtc_valid = true;
    history.clear();
    testUi.goMenu(MenuID::HISTORICO);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_NO_RECORDS) != nullptr);

    HistoryEntry he = { 2026, 6, 18, 9, 45, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(he);
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), "09:45") != nullptr);

    // 3. ScreenIdle updates row 2 on history.revision() change even if entryCount stays unchanged at rotation start
    testUi.goIdle();
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(2), "09:45") != nullptr);
    history._lineCount = HISTORY_MAX_ENTRIES;
    HistoryEntry he2 = { 2026, 6, 19, 11, 20, { 6, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    history.record(he2);
    TEST_ASSERT_TRUE(history.isRotating());
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(2), "11:20") != nullptr);
}

static void test_ui_freq_days_rejects_midnight_wrap_overlap(void) {
    initUiIdleFixture();
    gState.mode = AppMode::PERSONALIZADO;
    gState.zones[0] = { "Z1", true, 15 };
    gState.zones[1] = { "Z2", true, 15 };
    gState.zones[2].enabled = false;
    gState.zones[2].duration_min = 0;
    gState.zones[3].enabled = false;
    gState.zones[3].duration_min = 0;

    // With interval_days == 2, midnight wrap does not apply, so 00:05 and 23:55 are valid
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.interval_days = 2;
    cs.slot_count = 2;
    cs.slots[0] = { 0, 5 };
    cs.slots[1] = { 23, 55 };
    TEST_ASSERT_FALSE(hasCustomSlotOverlap(cs, computeMinCustomSpacing()));
    TEST_ASSERT_TRUE(storage.save());

    // Changing frequency to 1 day enables midnight wrap (10 min gap < 31 min spacing) -> must reject
    testUi.getScreenDurPick().setup(1, DurContext::FREQ_DAYS, 0, MenuID::CFG_CUSTOM);
    testUi.changeScreen(&testUi.getScreenDurPick());
    simulateClick(testUi);

    TEST_ASSERT_EQUAL_UINT8(2, cs.interval_days);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(0), TXT_ERR_OVERLAP) != nullptr);

    // Persisted NVS config must remain valid and loadable across reboot
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::PERSONALIZADO, gState.mode);
    TEST_ASSERT_EQUAL_UINT8(2, MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].interval_days);
}

static void test_ui_post_watering_emi_recover_and_disable_clears_suspend(void) {
    initUiIdleFixture();
    rtclock.set(2026, 6, 15, 8, 5, 0);
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 1 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    // 1. Switching mode to DESATIVADO clears stale suspension state
    gState.suspended = true;
    gState.suspended_until = gState.now.unix + 86400UL;
    testUi.dispatchAction(MenuAction::selectMode(3)); // DESATIVADO
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0UL, gState.suspended_until);

    // 2. Post-watering quiet LCD re-init fires 2 s after watering finishes while awake on Idle
    gState.mode = AppMode::MEDIO;
    testUi.goIdle();
    testUi.update();
    uint32_t recBefore = testDisp._recoverExecSeq;
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    testUi.update();
    wateringCtrl.stop();
    testUi.update(); // schedules post-watering recover
    TEST_ASSERT_EQUAL_UINT32(recBefore, testDisp._recoverExecSeq);
    advanceMockMillis(POST_WATERING_LCD_RECOVER_MS);
    testUi.update();
    TEST_ASSERT_EQUAL_UINT32(recBefore + 1UL, testDisp._recoverExecSeq);
}

static void test_ui_setup_completion_saves_immediately_despite_pending_backup_and_idle_nvs_err(void) {
    initUiIdleFixture();

    // 1. Even if storage.hasPendingSave() was already armed on boot (e.g. backup slot recovery
    //    with setup_done == false), completing the Setup Wizard must save immediately.
    gState.setup_done = false;
    gState.mode = AppMode::MEDIO;
    Preferences::writeFail = true;
    TEST_ASSERT_FALSE(storage.save());
    TEST_ASSERT_TRUE(storage.hasPendingSave());
    Preferences::writeFail = false;

    testUi.setInSetup(true);
    testUi.getScreenSetupWelcome().setup(true);
    testUi.changeScreen(&testUi.getScreenSetupWelcome());
    simulateClick(testUi); // must commit setup_done=true immediately, not wait 5 s
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_FALSE(storage.hasPendingSave());
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_EQUAL(AppMode::MEDIO, gState.mode);

    // 2. ScreenIdle Row 1 surfaces TXT_IDLE_NVS_ERR when persistent save error latches and clears on recovery
    initUiIdleFixture();
    testUi.goIdle();
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_NVS_ERR) == nullptr);

    Preferences::writeFail = true;
    gState.mode = AppMode::FRACO;
    TEST_ASSERT_FALSE(storage.save());
    advanceMockMillis(5000UL);
    storage.update(); // fails retry -> hasPersistentSaveError() == true
    TEST_ASSERT_TRUE(storage.hasPersistentSaveError());
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_NVS_ERR) != nullptr);

    Preferences::writeFail = false;
    advanceMockMillis(30000UL);
    storage.update();
    TEST_ASSERT_FALSE(storage.hasPersistentSaveError());
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_NVS_ERR) == nullptr);

    // 3. Persistent WateringController recovery-clear error also surfaces TXT_IDLE_NVS_ERR on Idle
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    advanceMockMillis(RELAY_DEADTIME_MS + 5);
    wateringCtrl.update();
    Preferences::writeFail = true;
    wateringCtrl.stop();
    advanceMockMillis(5000UL);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(wateringCtrl.hasPersistentRecoveryClearError());
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_NVS_ERR) != nullptr);

    Preferences::writeFail = false;
    wateringCtrl.flushPendingRecoveryClear();
    TEST_ASSERT_FALSE(wateringCtrl.hasPersistentRecoveryClearError());
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_NVS_ERR) == nullptr);
}

static void test_ui_custom_backlight_label_and_date_edit_zero_month_guard(void) {
    // 1. Non-preset imported backlight timeouts format actual minutes/seconds instead of "2 min"
    MenuItem items[MenuBuilder::MAX_ITEMS] = {};
    uint8_t count = 0;

    gState.backlight_timeout_ms = 600000UL; // 10 min
    MenuBuilder::build(MenuID::DEF_AVANCADO, items, count);
    char expectedMin[24];
    snprintf(expectedMin, sizeof(expectedMin), TXT_BL_MIN_FMT, 10UL);
    TEST_ASSERT_EQUAL_STRING(expectedMin, items[1].label);

    gState.backlight_timeout_ms = 45000UL; // 45 s
    MenuBuilder::build(MenuID::DEF_AVANCADO, items, count);
    char expectedSec[24];
    snprintf(expectedSec, sizeof(expectedSec), TXT_BL_SEC_FMT, 45UL);
    TEST_ASSERT_EQUAL_STRING(expectedSec, items[1].label);

    // 2. ScreenDateEdit::handleRotation() guards against invalid month == 0 without looping forever
    ScreenDateEdit& de = testUi.getScreenDateEdit();
    de.setup(MenuID::DEF);
    de._deMonth = 0;
    de._deField = 2; // Day field (Y -> M -> D order)
    de._deDay = 1;
    de.handleRotation(testUi, -1);
    TEST_ASSERT_EQUAL_UINT8(31, de._deDay);
}

static void test_ui_confirm_same_tick_rotate_click_and_reset_nvs_fail(void) {
    initUiIdleFixture();
    testUi.getScreenConfirm().setup("Erase ALL", "settings?", MenuID::DEF_AVANCADO, ConfirmAction::reset());
    testUi.changeScreen(&testUi.getScreenConfirm());
    advanceMockMillis(400UL); // past 350 ms post-enter bounce guard

    // 1. Simultaneous rotation + click in one update() tick toggles selection without confirming
    ESP.reset();
    digitalWrite(PIN_SW, LOW);
    advanceMockMillis(DEBOUNCE_MS + 10);
    testEnc._delta = 1; // shaft bump while pressing
    testUi.update();
    TEST_ASSERT_TRUE(testUi.getScreenConfirm()._selectionOk);
    TEST_ASSERT_FALSE(ESP.rebooted);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenConfirm(), testUi._currentScreen);

    // Release button cleanly
    digitalWrite(PIN_SW, HIGH);
    advanceMockMillis(DEBOUNCE_MS + 10);
    testUi.update();

    // 2. Confirming reset when storage.clear() fails surfaces error, does not reboot,
    //    AND preserves LittleFS history (Finding #7: never wipe history before NVS clear succeeds!)
    HistoryEntry keepEntry = { 2026, 6, 14, 8, 30, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(keepEntry);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    Preferences::writeFail = true;
    simulateClick(testUi);
    TEST_ASSERT_FALSE(ESP.rebooted);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    TEST_ASSERT_TRUE(LittleFS.exists(HISTORY_FILE));
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(0), TXT_ERR_TITLE) != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_NVS_ERR) != nullptr);
    Preferences::writeFail = false;

    // 3. Successful reset wipes history + NVS, skips redundant hblob write, and triggers restart
    testUi.getScreenConfirm().setup("Erase ALL", "settings?", MenuID::DEF_AVANCADO, ConfirmAction::reset());
    testUi.changeScreen(&testUi.getScreenConfirm());
    advanceMockMillis(400UL);
    simulateRotate(testUi, 1);
    TEST_ASSERT_TRUE(testUi.getScreenConfirm()._selectionOk);
    simulateClick(testUi);
    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
    TEST_ASSERT_FALSE(storage.hasHistoryData());
}

static void test_ui_date_edit_ymd_single_pass_leap_day_and_day_31(void) {
    initUiIdleFixture();

    // 1. Finding #4: starting from default 01/01/2026 (!rtc_valid), enter leap day 29/02/2028
    //    in a single pass (Year -> Month -> Day).
    gState.rtc_valid = false;
    ScreenDateEdit& de = testUi.getScreenDateEdit();
    de.setup(MenuID::DEF);
    testUi.changeScreen(&de);
    TEST_ASSERT_EQUAL_UINT8(0, de._deField); // starts on Year
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(2), TXT_CHOOSE_YEAR) != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(3), TXT_CLICK_FOR_MONTH) != nullptr);

    simulateRotate(testUi, 2); // Year: 2026 -> 2028
    TEST_ASSERT_EQUAL_UINT16(2028, de._deYear);
    simulateClick(testUi);     // Year -> Month
    TEST_ASSERT_EQUAL_UINT8(1, de._deField);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(2), TXT_CHOOSE_MONTH) != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(3), TXT_CLICK_FOR_DAY) != nullptr);

    simulateRotate(testUi, 1); // Month: 1 -> 2 (Feb)
    TEST_ASSERT_EQUAL_UINT8(2, de._deMonth);
    simulateClick(testUi);     // Month -> Day
    TEST_ASSERT_EQUAL_UINT8(2, de._deField);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(2), TXT_CHOOSE_DAY) != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(3), TXT_CLICK_FOR_HOUR) != nullptr);

    simulateRotate(testUi, -1); // Day: 1 wraps to 29 (leap year Feb 2028!)
    TEST_ASSERT_EQUAL_UINT8(29, de._deDay);
    simulateClick(testUi);      // commits to TimeEdit with 2028-02-29
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenTimeEdit(), testUi._currentScreen);
    TEST_ASSERT_EQUAL_UINT16(2028, testUi.getDateEditYear());
    TEST_ASSERT_EQUAL_UINT8(2, testUi.getDateEditMonth());
    TEST_ASSERT_EQUAL_UINT8(29, testUi.getDateEditDay());

    // 2. Starting from February (15/02/2026), enter 31/03/2026 in a single pass
    gState.rtc_valid = true;
    rtclock.set(2026, 2, 15, 10, 0, 0);
    de.setup(MenuID::DEF);
    testUi.changeScreen(&de);
    simulateClick(testUi);      // keep Year 2026 -> Month
    simulateRotate(testUi, 1);  // Month: 2 -> 3 (Mar)
    simulateClick(testUi);      // Month -> Day
    simulateRotate(testUi, 16); // Day: 15 -> 31
    TEST_ASSERT_EQUAL_UINT8(31, de._deDay);
    simulateClick(testUi);
    TEST_ASSERT_EQUAL_UINT16(2026, testUi.getDateEditYear());
    TEST_ASSERT_EQUAL_UINT8(3, testUi.getDateEditMonth());
    TEST_ASSERT_EQUAL_UINT8(31, testUi.getDateEditDay());
}

static void test_ui_idle_nvs_err_priority_and_disabled_mode_suspend_guards(void) {
    initUiIdleFixture();
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    // 1. Finding #9: nvsSaveErr must take priority over informational skippedSlot on ScreenIdle Row 1
    scheduler._hasSkippedSlot = true;
    scheduler._skippedHour = 8;
    scheduler._skippedMin = 0;
    testUi.goIdle();
    testUi.update();
    char expectedSkipped[LCD_COLS + 1];
    snprintf(expectedSkipped, sizeof(expectedSkipped), TXT_IDLE_SKIPPED_FMT, 8, 0);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), expectedSkipped) != nullptr);

    Preferences::writeFail = true;
    TEST_ASSERT_FALSE(storage.save());
    advanceMockMillis(5000UL);
    storage.update(); // arms hasPersistentSaveError()
    TEST_ASSERT_TRUE(storage.hasPersistentSaveError());
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), TXT_IDLE_NVS_ERR) != nullptr);

    // Once NVS recovers, skippedSlot becomes visible again
    Preferences::writeFail = false;
    advanceMockMillis(30000UL);
    storage.update();
    TEST_ASSERT_FALSE(storage.hasPersistentSaveError());
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), expectedSkipped) != nullptr);

    // 2. Finding #18: MenuID::PROG omits TXT_MB_SUSPEND when mode == DESATIVADO (keeps RESUME if suspended)
    gState.mode = AppMode::DESATIVADO;
    gState.suspended = false;
    MenuItem items[MenuBuilder::MAX_ITEMS] = {};
    uint8_t count = 0;
    MenuBuilder::build(MenuID::PROG, items, count);
    bool hasSuspend = false, hasResume = false;
    for (uint8_t i = 0; i < count; i++) {
        if (items[i].action == MenuAction::durPick(DurContext::SUSPEND)) hasSuspend = true;
        if (items[i].action == MenuAction::cancelSusp()) hasResume = true;
    }
    TEST_ASSERT_FALSE(hasSuspend);
    TEST_ASSERT_FALSE(hasResume);

    // Direct dispatch of dur_pick:suspend or ScreenDurPick(SUSPEND) while DESATIVADO refuses to suspend
    testUi.dispatchAction(MenuAction::durPick(DurContext::SUSPEND));
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenMenu(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::PROG, testUi.getScreenMenu()._mid);
    testUi.getScreenDurPick().setup(3, DurContext::SUSPEND, 0, MenuID::PROG);
    testUi.changeScreen(&testUi.getScreenDurPick());
    simulateClick(testUi);
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0UL, gState.suspended_until);

    // If gState.suspended is somehow already true while DESATIVADO:
    // PROG still offers cancel_susp (RESUME) and ScreenIdle still reports DESATIVADO (not Suspended)
    gState.suspended = true;
    MenuBuilder::build(MenuID::PROG, items, count);
    hasResume = false;
    for (uint8_t i = 0; i < count; i++) {
        if (items[i].action == MenuAction::cancelSusp()) hasResume = true;
    }
    TEST_ASSERT_TRUE(hasResume);
    testUi.goIdle();
    testUi.update();
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(3), TXT_IDLE_DISABLED) != nullptr);
    gState.suspended = false;
}

static void test_display_transient_fault_resyncs_4bit_init(void) {
    // [H-3] Single transient frameError sets _initNeeded=true so next sync() re-runs 4-bit init()
    testDisp._lcd.mockI2cError = 1;
    testDisp.setRows("X0", "X1", "X2", "X3");
    TEST_ASSERT_TRUE(testDisp.hasBusFault());
    TEST_ASSERT_TRUE(testDisp._initNeeded);
    testDisp._lcd.mockI2cError = 0;
    const uint32_t initsBefore = testDisp._lcd.initCalls;
    advanceMockMillis(1000UL);
    testDisp.sync();
    TEST_ASSERT_EQUAL_UINT32(initsBefore + 1, testDisp._lcd.initCalls);
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    TEST_ASSERT_FALSE(testDisp._initNeeded);
}

static void test_ui_cancel_susp_stamps_suppressed_slot_and_noop_edits_preserve_triggers(void) {
    // 1. [M-2] Manual cancel_susp stamps slots that elapsed during suspension so a reboot within 30 min does not catch them up
    initUiIdleFixture();
    gState.mode = AppMode::MEDIO; // 08:00, 20:00
    gState.zones[0] = { "Z1", true, 5 };
    const DateTime t810 = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 10, 0));
    const DateTime t810Loc = RTClock::utcToLocal(t810);
    gState.now = { t810Loc.year(), t810Loc.month(), t810Loc.day(), t810Loc.hour(), t810Loc.minute(), 0,
                   t810Loc.dayOfTheWeek(), t810.unixtime() };
    gState.suspended = true;
    gState.suspended_until = t810.unixtime() + 86400UL;
    scheduler.clearLastTriggers();

    testUi.dispatchAction(MenuAction::cancelSusp());
    TEST_ASSERT_FALSE(gState.suspended);

    // Reboot at 08:15 -> 08:00 must remain suppressed and NOT fire via catch-up
    const DateTime t815 = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 15, 0));
    const DateTime t815Loc = RTClock::utcToLocal(t815);
    gState.now = { t815Loc.year(), t815Loc.month(), t815Loc.day(), t815Loc.hour(), t815Loc.minute(), 0,
                   t815Loc.dayOfTheWeek(), t815.unixtime() };
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // 2. [M-3] Re-selecting the already-active mode and clicking through unchanged custom slot preserve sched_tr
    initUiIdleFixture();
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 1;
    cs.slots[0] = { 6, 0 };
    const uint32_t guardTs = gState.now.unix - 1800UL;
    scheduler._lastTriggerUnix[0] = guardTs;
    storage.saveLastTriggers(scheduler._lastTriggerUnix, MAX_SLOTS_PER_MODE);

    testUi.dispatchAction(MenuAction::selectMode((uint8_t)AppMode::PERSONALIZADO));
    TEST_ASSERT_EQUAL_UINT32(guardTs, scheduler._lastTriggerUnix[0]);

    testUi.dispatchAction(MenuAction::timeEditCycle(0));
    simulateClick(testUi); // confirm hour unchanged
    simulateClick(testUi); // confirm minute unchanged
    TEST_ASSERT_EQUAL_UINT32(guardTs, scheduler._lastTriggerUnix[0]);

    // 3. [L-16] Cancelling General Watering confirmation routes back to MenuID::MANUAL
    testUi.goMenu(MenuID::MANUAL);
    testUi.dispatchAction(MenuAction::confirmGeneral());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenConfirm(), testUi._currentScreen);
    simulateClick(testUi); // default cursor is >Back
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenMenu(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::MANUAL, testUi.getScreenMenu()._mid);

    // 4. Click-to-wake from sleep swallows the first button click without opening MenuID::MAIN
    initUiIdleFixture();
    testDisp.backlightOff();
    testDisp.displayOff();
    TEST_ASSERT_FALSE(testDisp.isDisplayOn());
    simulateClick(testUi);
    TEST_ASSERT_TRUE(testDisp.isDisplayOn());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenIdle(), testUi._currentScreen);
}

static void test_ui_display_off_fault_recovery_and_noop_edits_preserve_backoff(void) {
    // 1. [F9] Display::displayOff() while _initNeeded == true must keep _displayOn = true
    //    so sync() continues throttled recovery instead of deadlocking with physical LCD ON.
    initUiIdleFixture();
    testDisp._lcd.mockI2cError = 1;
    testDisp.setRows("A", "B", "C", "D"); // sets _initNeeded = true, _busFault = true
    TEST_ASSERT_TRUE(testDisp._initNeeded);
    TEST_ASSERT_TRUE(testDisp.hasBusFault());

    testDisp.backlightOff(); // fails while bus faulted -> keeps _backlightOn = true
    TEST_ASSERT_TRUE(testDisp.isBacklightOn());
    testDisp.displayOff();   // must keep _displayOn = true (not deadlock recovery)
    TEST_ASSERT_TRUE(testDisp.isDisplayOn());
    TEST_ASSERT_TRUE(testDisp.hasBusFault());

    // [F16] displayOn() while _initNeeded == true must NOT transmit raw 4-bit display()
    testDisp._lcd.mockI2cError = 0;
    testDisp._lcd.displayState = false;
    testDisp.displayOn();
    TEST_ASSERT_FALSE(testDisp._lcd.displayState); // deferred to 4-bit init inside sync()

    // Once bus clears, sync() re-runs 4-bit init and clears fault, then sleep succeeds cleanly
    advanceMockMillis(1000UL);
    testDisp.sync();
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    TEST_ASSERT_FALSE(testDisp._initNeeded);
    testDisp.backlightOff();
    testDisp.displayOff();
    TEST_ASSERT_FALSE(testDisp.isBacklightOn());
    TEST_ASSERT_FALSE(testDisp.isDisplayOn());

    // 2. [F10] No-op CFG_ZONE and bl: edits must NOT call storage.save() or reset retry backoff
    initUiIdleFixture();
    Preferences::writeFail = true;
    TEST_ASSERT_FALSE(storage.save());
    advanceMockMillis(5000UL);
    storage.update(); // increments _saveRetryAttempts to 1
    TEST_ASSERT_EQUAL_UINT8(1, storage._saveRetryAttempts);

    // Click CFG_ZONE without changing duration
    testUi.getScreenDurPick().setup(gState.zones[0].duration_min, DurContext::CFG_ZONE, 0, MenuID::CFG_ZONAS);
    testUi.changeScreen(&testUi.getScreenDurPick());
    testUi.getScreenDurPick().handleClick(testUi);
    TEST_ASSERT_EQUAL_UINT8(1, storage._saveRetryAttempts);

    // Dispatch backlight with unchanged backlight_timeout_ms
    testUi.dispatchAction(MenuAction::setBacklight(gState.backlight_timeout_ms));
    TEST_ASSERT_EQUAL_UINT8(1, storage._saveRetryAttempts);
    Preferences::writeFail = false;
}

static void test_ui_dst_cancel_susp_pass2_menu_wrap_and_nav_guards(void) {
    // 1. [F6] Manual cancel_susp between EU DST fall-back Pass 1 and Pass 2 must NOT block Pass 2
    initUiIdleFixture();
    gState.auto_dst = true;
    gState.zones[0] = { "Z1", true, 5 };
    const DateTime pass1Utc(2026, 10, 25, 0, 15, 0);
    const DateTime pass2Utc(2026, 10, 25, 1, 15, 0);
    const DateTime pass1Loc = RTClock::utcToLocal(pass1Utc);
    gState.mode = AppMode::PERSONALIZADO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    cs.slots[0] = { pass1Loc.hour(), pass1Loc.minute() };
    scheduler.clearLastTriggers();

    // Cancel suspension at 00:30 UTC (between Pass 1 and Pass 2) with suspended_until 3 days ahead
    const uint32_t cancelUtc = pass1Utc.unixtime() + 900UL;
    const DateTime cancelLoc = RTClock::utcToLocal(DateTime(cancelUtc));
    gState.now = { cancelLoc.year(), cancelLoc.month(), cancelLoc.day(),
                   cancelLoc.hour(), cancelLoc.minute(), 0,
                   cancelLoc.dayOfTheWeek(), cancelUtc };
    gState.suspended = true;
    gState.suspended_until = cancelUtc + 3UL * 86400UL;
    testUi.dispatchAction(MenuAction::cancelSusp());
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0UL, scheduler._lastTriggerUnix[0]); // Pass 1 not stamped -> Pass 2 runs!

    // Advance to Pass 2 -> slot must fire normally
    const DateTime pass2Loc = RTClock::utcToLocal(pass2Utc);
    gState.now = { pass2Loc.year(), pass2Loc.month(), pass2Loc.day(),
                   pass2Loc.hour(), pass2Loc.minute(), 0,
                   pass2Loc.dayOfTheWeek(), pass2Utc.unixtime() };
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // 2. [F17] cancel_susp when suspension already auto-expired is a clean no-op (returns to PROG)
    gState.suspended = false;
    testUi.dispatchAction(MenuAction::cancelSusp());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenMenu(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::PROG, testUi.getScreenMenu()._mid);

    // 3. [F17] goMenu() enforces active-watering guard on MANUAL, CUSTOM_ZONAS, and TESTES
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    testUi.goMenu(MenuID::MANUAL);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    testUi.goMenu(MenuID::CUSTOM_ZONAS);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    testUi.goMenu(MenuID::TESTES);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    wateringCtrl.stop();

    // 4. [F17] dur_pick:custom validates >=1 selected zone BEFORE opening ScreenDurPick
    for (uint8_t i = 0; i < NUM_ZONES; i++) gState.custom_sel[i] = false;
    testUi.dispatchAction(MenuAction::durPick(DurContext::CUSTOM_RUN));
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);

    // 5. [F17] ScreenDateEdit::setup() clamps out-of-range local year (e.g. TZ boundary 2100/2019)
    gState.rtc_valid = true;
    gState.now.year = 2100;
    gState.now.month = 2;
    gState.now.day = 31;
    testUi.getScreenDateEdit().setup(MenuID::DEF);
    TEST_ASSERT_EQUAL_UINT16(DATE_YEAR_MAX, testUi.getScreenDateEdit()._deYear);
    TEST_ASSERT_EQUAL_UINT8(28, testUi.getScreenDateEdit()._deDay);

    // 6. [F17] Switching to PERSONALIZADO with unset custom_ref_day performs single NVS save (seq + 1),
    //    and mode switches persist KEY_CFG BEFORE onModeChanged() overwrites/wipes KEY_SCHED_TR.
    cs.day_pattern = DayPattern::EVERY_X_DAYS;
    cs.interval_days = 1;
    gState.mode = AppMode::MEDIO;
    gState.custom_ref_day = 0xFFFFFFFFUL;
    gState.now = { 2026, 6, 15, 10, 0, 0, 1, RTClock::localToUtc(DateTime(2026, 6, 15, 10, 0, 0)).unixtime() };
    storage.save();
    const uint32_t seqBefore = storage._configSeq;
    testUi.dispatchAction(MenuAction::selectMode(4));
    TEST_ASSERT_EQUAL(AppMode::PERSONALIZADO, gState.mode);
    TEST_ASSERT_TRUE(gState.custom_ref_day != 0xFFFFFFFFUL);
    TEST_ASSERT_EQUAL_UINT32(seqBefore + 1UL, storage._configSeq);

    // Switching MEDIO -> DESATIVADO with a 1-write NVS budget must persist DESATIVADO first
    // so a crash/failure before sched_tr is written cannot reload MEDIO with wiped triggers.
    gState.mode = AppMode::MEDIO;
    const uint32_t trigUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime();
    gState.now = { 2026, 6, 15, 8, 10, 0, 1, (uint32_t)(trigUtc + 600UL) };
    TEST_ASSERT_TRUE(storage.save());
    scheduler._lastTriggerUnix[0] = trigUtc;
    scheduler._lastTriggerSlot[0] = { 8, 0 };
    storage.saveLastTriggers(scheduler._lastTriggerUnix, MAX_SLOTS_PER_MODE);
    Preferences::writeFailAfter = 1;
    testUi.dispatchAction(MenuAction::selectMode(3));
    Preferences::writeFailAfter = -1;
    TEST_ASSERT_EQUAL(AppMode::DESATIVADO, gState.mode);
    {
        Storage rebootSt;
        TEST_ASSERT_TRUE(rebootSt.begin());
        initAppState();
        TEST_ASSERT_TRUE(rebootSt.load());
        TEST_ASSERT_EQUAL(AppMode::DESATIVADO, gState.mode);
    }
    // Restore live fixture state for step 7
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.mode = AppMode::DESATIVADO;

    // 7. ScreenMenu rotation boundary behavior under MENU_WRAP_AROUND (1=wrap, 0=clamp)
    testUi.goMenu(MenuID::MAIN);
    ScreenMenu& sm = testUi.getScreenMenu();
    TEST_ASSERT_GREATER_THAN_UINT8(1, sm._itemCount);
    TEST_ASSERT_EQUAL_UINT8(0, sm._cur);
    sm.handleRotation(testUi, -1);
#if MENU_WRAP_AROUND
    TEST_ASSERT_EQUAL_UINT8(sm._itemCount - 1, sm._cur);
    sm.handleRotation(testUi, 1);
    TEST_ASSERT_EQUAL_UINT8(0, sm._cur);
#else
    TEST_ASSERT_EQUAL_UINT8(0, sm._cur);
    for (uint8_t k = 0; k < sm._itemCount + 2; k++) sm.handleRotation(testUi, 1);
    TEST_ASSERT_EQUAL_UINT8(sm._itemCount - 1, sm._cur);
#endif
}

static void test_ui_setup_completion_persists_cfg_before_triggers(void) {
    // Completing Setup Wizard must persist setup_done + mode config BEFORE scheduler.onModeChanged()
    // writes KEY_SCHED_TR so a 1-write NVS budget/power-cut cannot leave sched_tr written while
    // setup_done remains false in flash.
    storage.clear();
    initAppState();
    rtclock.begin();
    const uint32_t nowUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 10, 0)).unixtime();
    const DateTime nowLoc = RTClock::utcToLocal(DateTime(nowUtc));
    gState.rtc_valid = true;
    gState.now = { nowLoc.year(), nowLoc.month(), nowLoc.day(),
                   nowLoc.hour(), nowLoc.minute(), nowLoc.second(),
                   nowLoc.dayOfTheWeek(), nowUtc };
    gState.setup_done = false;
    gState.mode = AppMode::MEDIO; // 08:00 slot is within 30 min catch-up window -> triggers sched_tr write

    testUi.setInSetup(true);
    testUi.flagConfigChanged();
    testUi.getScreenSetupWelcome().setup(true);
    testUi.changeScreen(&testUi.getScreenSetupWelcome());

    Preferences::writeFailAfter = 1; // Only the 1st NVS putBytes succeeds (must be KEY_CFG, not KEY_SCHED_TR)
    simulateClick(testUi);
    Preferences::writeFailAfter = -1;

    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_FALSE(storage._savePending);
    TEST_ASSERT_TRUE(storage._healPending);
    TEST_ASSERT_TRUE(storage.hasPendingTriggersSave());
    {
        Storage rebootSt;
        TEST_ASSERT_TRUE(rebootSt.begin());
        initAppState();
        TEST_ASSERT_TRUE(rebootSt.load());
        TEST_ASSERT_TRUE(gState.setup_done);
        TEST_ASSERT_EQUAL(AppMode::MEDIO, gState.mode);
    }

    // Also verify PERSONALIZADO with interval_days > 1 and unset custom_ref_day pre-anchors
    // custom_ref_day and persists KEY_CFG first in a single NVS config save.
    storage.clear();
    initAppState();
    gState.rtc_valid = true;
    gState.now = { nowLoc.year(), nowLoc.month(), nowLoc.day(),
                   nowLoc.hour(), nowLoc.minute(), nowLoc.second(),
                   nowLoc.dayOfTheWeek(), nowUtc };
    gState.setup_done = false;
    gState.mode = AppMode::PERSONALIZADO;
    gState.custom_ref_day = 0xFFFFFFFFUL;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::EVERY_X_DAYS;
    cs.interval_days = 2;
    cs.slot_count = 1;
    cs.slots[0] = { 8, 0 };

    testUi.setInSetup(true);
    testUi.flagConfigChanged();
    testUi.getScreenSetupWelcome().setup(true);
    testUi.changeScreen(&testUi.getScreenSetupWelcome());

    Preferences::writeFailAfter = 1;
    simulateClick(testUi);
    Preferences::writeFailAfter = -1;

    TEST_ASSERT_TRUE(gState.setup_done);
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
}

static void test_ui_setup_finish_commits_before_complete_screen_and_defers_triggers_on_cfg_fail(void) {
    // 1. [H-1] Clicking "Finish >" in SETUP_ZONES persists setup_done + config + activates Scheduler
    //    BEFORE showing "Config complete! / System ready.", and auto-returns to Idle after 30 s.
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
    gState.mode = AppMode::MEDIO;

    testUi.begin();
    testUi._setupStep = SetupStep::ZONE_CONFIG;
    testUi.goMenu(MenuID::SETUP_ZONES);
    testUi.flagConfigChanged();

    // Advance from SETUP_ZONES -> SetupStep::COMPLETE ("Finish >")
    testUi.dispatchAction(MenuAction::setupAdvance());
    TEST_ASSERT_EQUAL(SetupStep::COMPLETE, testUi.getSetupStep());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenSetupWelcome(), testUi._currentScreen);
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_FALSE(testUi.inSetup());
    TEST_ASSERT_FALSE(storage.hasPendingSave());
    TEST_ASSERT_EQUAL_UINT32(1UL, storage._configSeq);

    // Simulated power loss BEFORE user clicks on "System ready." must preserve complete setup
    {
        Storage rebootSt;
        TEST_ASSERT_TRUE(rebootSt.begin());
        initAppState();
        TEST_ASSERT_TRUE(rebootSt.load());
        TEST_ASSERT_TRUE(gState.setup_done);
        TEST_ASSERT_EQUAL(AppMode::MEDIO, gState.mode);
    }

    // Walking away for IDLE_TIMEOUT_MS auto-transitions from "System ready." to ScreenIdle
    advanceMockMillis(IDLE_TIMEOUT_MS + 100UL);
    testUi.update();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenIdle(), testUi._currentScreen);

    // Also verify immediate click on "System ready." does not trigger a duplicate NVS save
    gState.setup_done = false;
    storage.clear();
    testUi.begin();
    testUi._setupStep = SetupStep::ZONE_CONFIG;
    testUi.goMenu(MenuID::SETUP_ZONES);
    testUi.dispatchAction(MenuAction::setupAdvance());
    TEST_ASSERT_EQUAL_UINT32(1UL, storage._configSeq);
    simulateClick(testUi);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenIdle(), testUi._currentScreen);
    TEST_ASSERT_EQUAL_UINT32(1UL, storage._configSeq);

    // 2. [M-8] Failed UI::flagConfigChanged() returns false and Storage defers sched_tr behind cfg
    gState.mode = AppMode::MEDIO;
    TEST_ASSERT_TRUE(storage.save());
    uint32_t prevTr[MAX_SLOTS_PER_MODE] = { 1781500000UL, 0, 0, 0 };
    storage.saveLastTriggers(prevTr, MAX_SLOTS_PER_MODE);

    gState.mode = AppMode::FRACO;
    Preferences::writeFail = true;
    TEST_ASSERT_FALSE(testUi.flagConfigChanged());
    Preferences::writeFail = false;
    scheduler.onModeChanged();
    TEST_ASSERT_TRUE(storage.hasPendingSave());
    TEST_ASSERT_TRUE(storage.hasPendingTriggersSave());

    // Flash still holds consistent MEDIO + old triggers until cfg commits
    {
        Storage rebootSt;
        TEST_ASSERT_TRUE(rebootSt.begin());
        initAppState();
        TEST_ASSERT_TRUE(rebootSt.load());
        TEST_ASSERT_EQUAL(AppMode::MEDIO, gState.mode);
        uint32_t loadedTr[MAX_SLOTS_PER_MODE] = {};
        TEST_ASSERT_TRUE(rebootSt.loadLastTriggers(loadedTr, MAX_SLOTS_PER_MODE));
        TEST_ASSERT_EQUAL_UINT32(1781500000UL, loadedTr[0]);
    }
}

static void test_ui_p2_noop_clock_edit_preserves_dst_guards_and_active_watering_evicts_menus(void) {
    // 1. [M-15a] Clicking through Date/Time outside setup without rotating any field returns to
    //    MenuID::DEF without calling rtclock.set(), preserving seconds and 2-hour DST guards.
    initUiIdleFixture();
    mockRtc.resetMock();
    mockRtc.adjust(DateTime(2026, 10, 25, 0, 45, 45));
    TEST_ASSERT_TRUE(rtclock.begin());
    const uint32_t revBefore = rtclock.manualRevision();
    const uint8_t secBefore = gState.now.sec;
    scheduler._lastTriggerUnix[0] = gState.now.unix - 900UL;
    scheduler._lastTriggerSlot[0] = { 1, 30 };

    testUi.dispatchAction(MenuAction::dateEditRtc());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDateEdit(), testUi._currentScreen);
    simulateClick(testUi); // Y -> M
    simulateClick(testUi); // M -> D
    simulateClick(testUi); // D -> TimeEdit
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenTimeEdit(), testUi._currentScreen);
    simulateClick(testUi); // H -> M
    simulateClick(testUi); // M -> unchanged exit!
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenMenu(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::DEF, testUi.getScreenMenu()._mid);
    TEST_ASSERT_EQUAL_UINT32(revBefore, rtclock.manualRevision());
    TEST_ASSERT_EQUAL_UINT8(secBefore, gState.now.sec);
    TEST_ASSERT_NOT_EQUAL(0UL, scheduler._lastTriggerUnix[0]);

    // Rotating a field DOES commit to RTC and increment manualRevision
    testUi.dispatchAction(MenuAction::dateEditRtc());
    simulateClick(testUi); // Y -> M
    simulateClick(testUi); // M -> D
    simulateClick(testUi); // D -> TimeEdit
    simulateClick(testUi); // H -> M
    simulateRotate(testUi, +1);
    simulateClick(testUi); // commits!
    TEST_ASSERT_EQUAL_UINT32(revBefore + 1UL, rtclock.manualRevision());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDone(), testUi._currentScreen);

    // 2. [M-15d] Background watering immediately evicts CUSTOM_ZONAS / MANUAL / TESTES menus
    //    and blocks dur_pick:custom directly.
    initUiIdleFixture();
    gState.watering.active = false;
    testUi.goMenu(MenuID::CUSTOM_ZONAS);
    gState.watering.active = true;
    testUi.update();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);

    gState.watering.active = false;
    testUi.goMenu(MenuID::TESTES);
    gState.watering.active = true;
    testUi.update();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::DEF, testUi.getScreenInfo()._backMenu);

    gState.custom_sel[0] = true;
    testUi.dispatchAction(MenuAction::durPick(DurContext::CUSTOM_RUN));
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    gState.watering.active = false;
}

static void test_ui_factory_reset_history_fail_post_format_remount_and_nvs_clear_fail(void) {
    initUiIdleFixture();
    gState.setup_done = true;
    gState.mode = AppMode::INTENSO;
    TEST_ASSERT_TRUE(storage.save());

    // 1. Factory reset when LittleFS unlink + format both fail:
    //    erases old config keys, retains RST_PENDING_HIST (not RST_PENDING_ALL),
    //    de-energizes relays, and reboots so next boot never resurrects old history.
    HistoryEntry oldEntry = { 2026, 6, 10, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(oldEntry);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    digitalWrite(PIN_RELAY_1, RELAY_ON); // simulate stray latch while idle

    LittleFS.removeFail = true;
    LittleFS.formatFail = true;
    ESP.reset();
    TEST_ASSERT_TRUE(testUi.executeConfirmed(ConfirmAction::reset()));
    LittleFS.removeFail = false;
    LittleFS.formatFail = false;

    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_FALSE(storage.isFactoryResetPending());
    TEST_ASSERT_TRUE(storage.isHistoryWipePending());
    TEST_ASSERT_FALSE(storage.hasHistoryData());
    initAppState();
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_EQUAL(ConfigLoadResult::EMPTY, storage.lastLoadResult());

    // 2. Factory reset when LittleFS.format() succeeds but post-format remount fails:
    //    outWiped == true -> entire NVS namespace is cleared (zero keys, including rst_p).
    TEST_ASSERT_TRUE(storage.clearHistoryWipePending());
    LittleFS.mountFail = false;
    TEST_ASSERT_TRUE(history.begin(true));
    gState.setup_done = true;
    TEST_ASSERT_TRUE(storage.save());
    history.record(oldEntry);

    LittleFS.removeFail = true;
    LittleFS.postFormatMountFail = true;
    ESP.reset();
    TEST_ASSERT_TRUE(testUi.executeConfirmed(ConfirmAction::reset()));
    LittleFS.removeFail = false;
    LittleFS.mountFail = false;

    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_FALSE(history.isReady());
    TEST_ASSERT_FALSE(LittleFS.exists(HISTORY_FILE));
    TEST_ASSERT_FALSE(storage.isFactoryResetPending());
    TEST_ASSERT_FALSE(storage.isHistoryWipePending());
    TEST_ASSERT_FALSE(storage.hasHistoryData());

    // 3. Factory reset when beginFactoryReset() commits rst_p, LittleFS wipes cleanly,
    //    but final storage.clear() fails -> RST_PENDING_ALL stays durably in NVS for boot recovery.
    TEST_ASSERT_TRUE(history.begin(true));
    gState.setup_done = true;
    TEST_ASSERT_TRUE(storage.save());
    history.record(oldEntry);

    Preferences::writeFailAfter = 1; // 1st NVS write (beginFactoryReset) succeeds; storage.clear() fails
    ESP.reset();
    TEST_ASSERT_TRUE(testUi.executeConfirmed(ConfirmAction::reset()));
    Preferences::writeFailAfter = -1;

    TEST_ASSERT_TRUE(ESP.rebooted);
    TEST_ASSERT_FALSE(LittleFS.exists(HISTORY_FILE));
    TEST_ASSERT_TRUE(storage.isFactoryResetPending());
    TEST_ASSERT_TRUE(storage.isHistoryWipePending());
}

static void test_ui_battery_low_allows_noop_clock_save_and_dur_pick_evicts_on_watering(void) {
    // 1. When rtclock.isBatteryLow() is latched while gState.rtc_valid is true (runtime OSF
    //    recovery), confirming Date/Time without changing fields must call rtclock.set() so
    //    the "Check RTC battery!" warning clears.
    initUiIdleFixture();
    mockRtc.resetMock();
    mockRtc.adjust(DateTime(2026, 6, 15, 10, 30, 20));
    TEST_ASSERT_TRUE(rtclock.begin());
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_FALSE(rtclock.isBatteryLow());

    // Trigger runtime OSF recovery so gState.rtc_valid stays true while _batteryLow latches true
    mockRtc.mockLostPower = true;
    advanceMockMillis(30001UL);
    rtclock.update();
    TEST_ASSERT_TRUE(gState.rtc_valid);
    TEST_ASSERT_TRUE(rtclock.isBatteryLow());
    testUi._lastActivity = millis();

    const uint32_t revBefore = rtclock.manualRevision();
    testUi.dispatchAction(MenuAction::dateEditRtc());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDateEdit(), testUi._currentScreen);
    simulateClick(testUi); // Y -> M
    simulateClick(testUi); // M -> D
    simulateClick(testUi); // D -> TimeEdit
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenTimeEdit(), testUi._currentScreen);
    simulateClick(testUi); // H -> M
    simulateClick(testUi); // M -> commits because batteryLow is true!
    TEST_ASSERT_EQUAL_UINT32(revBefore + 1UL, rtclock.manualRevision());
    TEST_ASSERT_FALSE(rtclock.isBatteryLow());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDone(), testUi._currentScreen);

    // 2. Background watering starting while on ScreenDurPick(CUSTOM_RUN) evicts immediately
    //    on update() and also blocks same-tick handleClick().
    initUiIdleFixture();
    gState.watering.active = false;
    gState.custom_sel[0] = true;
    testUi.dispatchAction(MenuAction::durPick(DurContext::CUSTOM_RUN));
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDurPick(), testUi._currentScreen);
    gState.watering.active = true;
    testUi.update();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::MAIN, testUi.getScreenInfo()._backMenu);

    // Same-tick handleClick() guard on ScreenDurPick(CUSTOM_RUN)
    gState.watering.active = false;
    testUi.dispatchAction(MenuAction::durPick(DurContext::CUSTOM_RUN));
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDurPick(), testUi._currentScreen);
    gState.watering.active = true;
    testUi.getScreenDurPick().handleClick(testUi);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::MAIN, testUi.getScreenInfo()._backMenu);

    // Non-CUSTOM_RUN ScreenDurPick (e.g. CFG_ZONE) is NOT evicted when watering is active
    testUi.dispatchAction(MenuAction::cfgZone(0));
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDurPick(), testUi._currentScreen);
    testUi.update();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDurPick(), testUi._currentScreen);
    gState.watering.active = false;
}

static void test_ui_show_history_key_resolution_and_cursor_anchoring(void) {
    initUiIdleFixture();
    gState.rtc_valid = true;
    history.clear();

    // Populate 3 full RAM cache entries (e0 oldest -> e2 newest)
    HistoryEntry e0 = { 2026, 6, 15, 8, 10, { 4, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    HistoryEntry e1 = { 2026, 6, 15, 9, 20, { 0, 7, 0, 0 }, WaterTrigger::MANUAL, 0 };
    HistoryEntry e2 = { 2026, 6, 15, 9, 20, { 0, 0, 9, 0 }, WaterTrigger::CUSTOM, 0 }; // same minute, distinct trigger/dur
    history.record(e0);
    history.record(e1);
    history.record(e2);

    // Same-minute entries with distinct triggers/durations must yield distinct keys
    TEST_ASSERT_NOT_EQUAL_UINT32(MenuBuilder::historyEntryKey(e1), MenuBuilder::historyEntryKey(e2));

    // Open MenuID::HISTORICO: item 0 = e2 (newest), item 1 = e1, item 2 = e0, item 3 = Back
    testUi.goMenu(MenuID::HISTORICO);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenMenu(), testUi._currentScreen);
    TEST_ASSERT_EQUAL_UINT8(4, testUi.getScreenMenu()._itemCount);
    const MenuAction actE2 = testUi.getScreenMenu()._items[0].action;
    const MenuAction actE1 = testUi.getScreenMenu()._items[1].action;
    const MenuAction actE0 = testUi.getScreenMenu()._items[2].action;
    TEST_ASSERT_EQUAL(ActionKind::SHOW_HISTORY, actE1.kind);

    // 1. Direct dispatch opens ScreenInfo with exact entry header & zone durations
    testUi.dispatchAction(actE1);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(0), "15/06 09:20") != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(1), "7m") != nullptr);

    // 2. Live-rebuild cursor anchoring when viewing MenuID::HISTORICO on e1 and a new record arrives
    testUi.goMenu(MenuID::HISTORICO);
    testUi.getScreenMenu()._cur = 1; // pointing at e1 (key == actE1.value)
    HistoryEntry e3 = { 2026, 6, 16, 10, 30, { 0, 0, 0, 12 }, WaterTrigger::AUTO, 0 };
    history.record(e3); // evicts e0; cache is now [e1, e2, e3], menu items [e3, e2, e1, Back]
    testUi.update();
    TEST_ASSERT_EQUAL_UINT8(2, testUi.getScreenMenu()._cur); // cursor stayed anchored on e1!
    TEST_ASSERT_EQUAL_UINT32(actE1.value, testUi.getScreenMenu()._items[2].action.value);

    // 3. Same-tick cache shift: stale action built before e3 arrived (actE2 had idx=2, now at idx=1)
    //    must still resolve to e2 via its expectedKey instead of opening e3 at idx=2
    testUi.dispatchAction(actE2);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(0), "15/06 09:20") != nullptr);
    TEST_ASSERT_TRUE(strstr(testDisp._lcd.getRow(2), "9m") != nullptr);

    // 4. Evicted entry: stale action for e0 (no longer in 3-entry cache) falls back cleanly to MenuID::HISTORICO
    testUi.dispatchAction(actE0);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenMenu(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::HISTORICO, testUi.getScreenMenu()._mid);
}

static void test_ui_confirm_evicts_on_watering_midnight_rollover_and_singular_labels(void) {
    initUiIdleFixture();
    gState.zones[0] = { "Z1", true, 5 };

    // 1. F4: ScreenConfirm::update() proactively evicts watering-start confirmations when watering starts
    const ConfirmAction evictActions[] = {
        ConfirmAction::general(), ConfirmAction::custom(),
        ConfirmAction::testAll(), ConfirmAction::testZone(0)
    };
    for (size_t i = 0; i < sizeof(evictActions) / sizeof(evictActions[0]); i++) {
        gState.watering.active = false;
        testUi.getScreenConfirm().setup("Run?", "", MenuID::MANUAL, evictActions[i]);
        testUi.changeScreen(&testUi.getScreenConfirm());
        gState.watering.active = true;
        testUi.update();
        TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
        TEST_ASSERT_NOT_NULL(strstr(testDisp._lcd.getRow(1), TXT_WATERING_ACTIVE));
    }
    // Non-watering confirmation (factory reset) is NOT evicted by watering
    testUi.getScreenConfirm().setup("Erase ALL", "settings?", MenuID::DEF_AVANCADO, ConfirmAction::reset());
    testUi.changeScreen(&testUi.getScreenConfirm());
    testUi.update();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenConfirm(), testUi._currentScreen);
    gState.watering.active = false;

    // 2. F3: Midnight rollover while on ScreenDateEdit (without touching date fields) syncs date cache
    //        to live gState.now so ScreenTimeEdit does not pair yesterday's date with 00:xx.
    rtclock.set(2026, 6, 15, 23, 59, 58);
    testUi.getScreenDateEdit().setup(MenuID::DEF);
    testUi.changeScreen(&testUi.getScreenDateEdit());
    TEST_ASSERT_EQUAL_UINT8(15, testUi.getScreenDateEdit()._deDay);
    // Advance clock past midnight into 2026-06-16 00:00:02
    advanceMockMillis(4000UL);
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT8(16, gState.now.day);
    TEST_ASSERT_EQUAL_UINT8(0, gState.now.hour);
    // Click through Year -> Month -> Day without rotating
    simulateClick(testUi);
    simulateClick(testUi);
    simulateClick(testUi);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenTimeEdit(), testUi._currentScreen);
    TEST_ASSERT_EQUAL_UINT16(2026, testUi.getDateEditYear());
    TEST_ASSERT_EQUAL_UINT8(6, testUi.getDateEditMonth());
    TEST_ASSERT_EQUAL_UINT8(16, testUi.getDateEditDay());

    // When user explicitly edits the date before midnight rollover, their chosen date is preserved
    rtclock.set(2026, 6, 15, 23, 59, 58);
    testUi.getScreenDateEdit().setup(MenuID::DEF);
    testUi.changeScreen(&testUi.getScreenDateEdit());
    simulateClick(testUi); // Year -> Month
    simulateClick(testUi); // Month -> Day
    simulateRotate(testUi, -1); // Day 15 -> 14 (explicit edit)
    advanceMockMillis(4000UL);
    rtclock.update();
    simulateClick(testUi); // Day -> TimeEdit
    TEST_ASSERT_EQUAL_UINT8(14, testUi.getDateEditDay());

    // 3. A5: Singular/plural LCD labels for value == 1
    MenuItem items[MenuBuilder::MAX_ITEMS];
    uint8_t count = 0;
    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].interval_days = 1;
    MenuBuilder::build(MenuID::CFG_CUSTOM, items, count);
    TEST_ASSERT_EQUAL_STRING(TXT_MB_FREQ_1_DAY, items[0].label);

    testUi.getScreenDurPick().setup(1, DurContext::CFG_ZONE, 0, MenuID::CFG_ZONAS);
    testUi.changeScreen(&testUi.getScreenDurPick());
    char expectedUnit[24];
    snprintf(expectedUnit, sizeof(expectedUnit), "1 %s", TXT_MINUTE);
    TEST_ASSERT_NOT_NULL(strstr(testDisp._lcd.getRow(1), expectedUnit));

    testUi.getScreenDurPick().setup(1, DurContext::NUM_CYCLES, 0, MenuID::CFG_CUSTOM);
    testUi.changeScreen(&testUi.getScreenDurPick());
    snprintf(expectedUnit, sizeof(expectedUnit), "1 %s", TXT_CYCLE);
    TEST_ASSERT_NOT_NULL(strstr(testDisp._lcd.getRow(1), expectedUnit));

    gState.mode = AppMode::MEDIO;
    testUi.getScreenDurPick().setup(1, DurContext::SUSPEND, 0, MenuID::PROG);
    testUi.changeScreen(&testUi.getScreenDurPick());
    snprintf(expectedUnit, sizeof(expectedUnit), "1 %s", TXT_DAY);
    TEST_ASSERT_NOT_NULL(strstr(testDisp._lcd.getRow(1), expectedUnit));
    simulateClick(testUi);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenDone(), testUi._currentScreen);
    TEST_ASSERT_NOT_NULL(strstr(testDisp._lcd.getRow(2), TXT_PAUSE_DAY_1));
}

static void test_ui_time_edit_midnight_rollover_and_idle_snapshot_clock_rev(void) {
    // 1. Midnight rollover while on ScreenTimeEdit (after clicking through ScreenDateEdit
    //    without changing the date) must use the live post-midnight date on save.
    gState.setup_done = true;
    rtclock.set(2026, 6, 15, 23, 59, 55);
    testUi.begin();
    testUi.getScreenDateEdit().setup(MenuID::DEF);
    testUi.changeScreen(&testUi.getScreenDateEdit());
    simulateClick(testUi); // Year -> Month
    simulateClick(testUi); // Month -> Day
    simulateClick(testUi); // Day -> TimeEdit (date unchanged at 23:59:55 -> cached 2026-06-15)
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenTimeEdit(), testUi._currentScreen);
    TEST_ASSERT_EQUAL_UINT8(15, testUi.getDateEditDay());

    // Advance clock past midnight while user is on ScreenTimeEdit, then edit hour 23 -> 00 and save
    advanceMockMillis(7000UL);
    rtclock.update();
    TEST_ASSERT_EQUAL_UINT8(16, gState.now.day);
    simulateRotate(testUi, +1); // Hour 23 -> 00
    simulateClick(testUi);      // Hour -> Minute
    simulateClick(testUi);      // Save
    TEST_ASSERT_EQUAL_UINT16(2026, gState.now.year);
    TEST_ASSERT_EQUAL_UINT8(6, gState.now.month);
    TEST_ASSERT_EQUAL_UINT8(16, gState.now.day);
    TEST_ASSERT_EQUAL_UINT8(0, gState.now.hour);

    // Explicitly editing the date before midnight rollover still honors the chosen date on TimeEdit save
    rtclock.set(2026, 6, 15, 23, 59, 55);
    testUi.getScreenDateEdit().setup(MenuID::DEF);
    testUi.changeScreen(&testUi.getScreenDateEdit());
    simulateClick(testUi);      // Year -> Month
    simulateClick(testUi);      // Month -> Day
    simulateRotate(testUi, -1); // Day 15 -> 14 (explicit)
    simulateClick(testUi);      // Day -> TimeEdit
    advanceMockMillis(7000UL);
    rtclock.update();
    simulateRotate(testUi, +1); // Hour 23 -> 00
    simulateClick(testUi);      // Hour -> Minute
    simulateClick(testUi);      // Save
    TEST_ASSERT_EQUAL_UINT8(14, gState.now.day);

    // 2. IdleSnapshot tracks clockRev and customRefDay so same-minute set_time clearing DST
    //    Pass-1 trigger guards immediately refreshes the displayed next-run day on ScreenIdle.
    gState.auto_dst = true;
    gState.mode = AppMode::PERSONALIZADO;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;
    const DateTime pass1_02Utc(2026, 10, 25, 0, 2, 0);
    const DateTime pass1_05Utc(2026, 10, 25, 0, 5, 30);
    const DateTime pass1_02Loc = RTClock::utcToLocal(pass1_02Utc);
    const DateTime pass1_05Loc = RTClock::utcToLocal(pass1_05Utc);
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::EVERY_X_DAYS;
    cs.interval_days = 1;
    cs.slot_count = 1;
    cs.slots[0] = { pass1_02Loc.hour(), pass1_02Loc.minute() };
    gState.custom_ref_day = RTClock::localDay1970(pass1_05Loc);

    // Start on Pass 1 at 01:05:30 with 01:02 already triggered in Pass 1 -> next is Tomorrow
    uint32_t tr[MAX_SLOTS_PER_MODE] = { pass1_02Utc.unixtime(), 0, 0, 0 };
    storage.saveLastTriggers(tr, MAX_SLOTS_PER_MODE);
    mockRtc.adjust(pass1_05Utc);
    TEST_ASSERT_TRUE(rtclock.begin());
    scheduler = Scheduler();
    scheduler.begin();
    testUi.goIdle();
    TEST_ASSERT_NOT_NULL(strstr(testDisp._lcd.getRow(3), TXT_TOMORROW));

    // Same-minute set_time resets seconds (01:05:30 -> 01:05:00) and clears triggers -> Pass 2 (Today) is now next
    TEST_ASSERT_TRUE(rtclock.set(pass1_05Loc.year(), pass1_05Loc.month(), pass1_05Loc.day(),
                                 pass1_05Loc.hour(), pass1_05Loc.minute(), 0));
    scheduler.onModeChanged(false);
    testUi.update();
    TEST_ASSERT_NOT_NULL(strstr(testDisp._lcd.getRow(3), TXT_TODAY));
}

static void test_ui_blocks_clock_dst_during_watering_and_sleep_emi_recovery(void) {
    initUiIdleFixture();
    rtclock.set(2026, 6, 15, 8, 5, 0);
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO;
    gState.auto_dst = true;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    // 1. [H2] Dispatching DATE_EDIT_RTC or TOGGLE_DST while watering is active is blocked
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    testUi.update();

    testUi.dispatchAction(MenuAction{ ActionKind::DATE_EDIT_RTC, MenuID::MAIN, 0, 0 });
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);

    testUi.dispatchAction(MenuAction{ ActionKind::TOGGLE_DST, MenuID::MAIN, 0, 0 });
    TEST_ASSERT_TRUE(gState.auto_dst); // unchanged
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);

    wateringCtrl.stop();
    testUi.update();

    // 2. [H2] TOCTOU guard: if watering starts while user is inside ScreenTimeEdit,
    //    committing refuses to mutate the clock and shows watering-active info.
    testUi.getScreenTimeEdit().setup(TimeEditContext::RTC, 0, MenuID::DEF, false);
    testUi.changeScreen(&testUi.getScreenTimeEdit());
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenTimeEdit(), testUi._currentScreen);
    const uint32_t unixBefore = gState.now.unix;
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::AUTO));
    simulateRotate(testUi, +1); // Hour +1
    simulateClick(testUi);      // Hour -> Minute
    simulateClick(testUi);      // Commit -> blocked!
    TEST_ASSERT_EQUAL_UINT32(unixBefore, gState.now.unix);
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);

    // 3. [M1] Unattended auto-watering while LCD is asleep still runs quiet EMI LCD recovery
    //    with display and backlight kept OFF.
    testUi.goIdle();
    testDisp.displayOff();
    testDisp.backlightOff();
    TEST_ASSERT_FALSE(testDisp.isDisplayOn());
    TEST_ASSERT_FALSE(testDisp.isBacklightOn());
    TEST_ASSERT_FALSE(testDisp._lcd.backlightState);
    testUi.update();
    const uint32_t recBefore = testDisp._recoverExecSeq;

    wateringCtrl.stop();
    testUi.update(); // schedules post-watering quiet recovery
    TEST_ASSERT_EQUAL_UINT32(recBefore, testDisp._recoverExecSeq);
    advanceMockMillis(POST_WATERING_LCD_RECOVER_MS);
    testUi.update();
    TEST_ASSERT_EQUAL_UINT32(recBefore + 1UL, testDisp._recoverExecSeq);
    TEST_ASSERT_FALSE(testDisp.isDisplayOn());
    TEST_ASSERT_FALSE(testDisp.isBacklightOn());
    TEST_ASSERT_FALSE(testDisp._lcd.backlightState);
}

static void test_ui_sleep_post_watering_emi_recover_retries_once_on_transient_fault(void) {
    initUiIdleFixture();
    rtclock.set(2026, 6, 15, 8, 5, 0);
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    // 1. Transient I2C failure during sleeping post-watering quiet recovery retries once after 10 s and clears _busFault
    testUi.goIdle();
    testDisp.displayOff();
    testDisp.backlightOff();
    TEST_ASSERT_FALSE(testDisp.isDisplayOn());
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    testUi.update();

    wateringCtrl.stop();
    testUi.update(); // schedules post-watering quiet recovery
    testDisp._lcd.mockI2cError = 2; // transient I2C NACK
    const uint32_t recBefore = testDisp._recoverExecSeq;
    advanceMockMillis(POST_WATERING_LCD_RECOVER_MS);
    testUi.update();
    TEST_ASSERT_EQUAL_UINT32(recBefore + 1UL, testDisp._recoverExecSeq);
    TEST_ASSERT_TRUE(testDisp.hasBusFault());
    TEST_ASSERT_TRUE(testUi._postWaterRecoverPending);
    TEST_ASSERT_EQUAL_UINT8(1, testUi._postWaterRecoverRetries);

    // Clear transient fault and advance 10 s -> delayed retry clears _busFault while staying asleep
    testDisp._lcd.mockI2cError = 0;
    advanceMockMillis(10000UL);
    testUi.update();
    TEST_ASSERT_EQUAL_UINT32(recBefore + 2UL, testDisp._recoverExecSeq);
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    TEST_ASSERT_FALSE(testUi._postWaterRecoverPending);
    TEST_ASSERT_FALSE(testDisp.isDisplayOn());

    // 2. Persistent fault while asleep stops after the single retry (no infinite polling while asleep)
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    testUi.update();
    wateringCtrl.stop();
    testUi.update();
    testDisp._lcd.mockI2cError = 2;
    const uint32_t recBefore2 = testDisp._recoverExecSeq;
    advanceMockMillis(POST_WATERING_LCD_RECOVER_MS);
    testUi.update();
    TEST_ASSERT_EQUAL_UINT32(recBefore2 + 1UL, testDisp._recoverExecSeq);
    TEST_ASSERT_TRUE(testUi._postWaterRecoverPending);
    advanceMockMillis(10000UL);
    testUi.update();
    TEST_ASSERT_EQUAL_UINT32(recBefore2 + 2UL, testDisp._recoverExecSeq);
    TEST_ASSERT_TRUE(testDisp.hasBusFault());
    TEST_ASSERT_FALSE(testUi._postWaterRecoverPending);
    advanceMockMillis(60000UL);
    testUi.update();
    TEST_ASSERT_EQUAL_UINT32(recBefore2 + 2UL, testDisp._recoverExecSeq);
    testDisp._lcd.mockI2cError = 0;

    // 3. Waking screen during the 10 s retry wait clears pending retry cleanly without redundant recover
    testDisp.recover(true, false);
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    testUi.update();
    wateringCtrl.stop();
    testUi.update();
    testDisp._lcd.mockI2cError = 2;
    advanceMockMillis(POST_WATERING_LCD_RECOVER_MS);
    testUi.update();
    TEST_ASSERT_TRUE(testUi._postWaterRecoverPending);
    TEST_ASSERT_EQUAL_UINT8(1, testUi._postWaterRecoverRetries);
    testDisp._lcd.mockI2cError = 0;
    simulateClick(testUi); // wakes display and runs wake()->recover()
    TEST_ASSERT_TRUE(testDisp.isDisplayOn());
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    TEST_ASSERT_FALSE(testUi._postWaterRecoverPending);
    TEST_ASSERT_EQUAL_UINT8(0, testUi._postWaterRecoverRetries);
}

static void test_ui_sleep_emi_retry_escalates_bus_recovery_complete_setup_clears_susp_and_editors_evict(void) {
    // 1. Sleeping post-watering EMI retry escalates through Display's _onError bus recovery callback
    initUiIdleFixture();
    rtclock.set(2026, 6, 15, 8, 5, 0);
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    static int busRecoverCalls = 0;
    busRecoverCalls = 0;
    testDisp.setErrorCallback([]() {
        busRecoverCalls++;
        testDisp._lcd.mockI2cError = 0; // simulate clearI2CBus() unsticking the bus
        testDisp.recover(true, testDisp.isDisplayOn());
    });

    testUi.goIdle();
    testDisp.displayOff();
    testDisp.backlightOff();
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    testUi.update();
    wateringCtrl.stop();
    testUi.update();

    testDisp._lcd.mockI2cError = 2;
    advanceMockMillis(POST_WATERING_LCD_RECOVER_MS);
    testUi.update();
    TEST_ASSERT_EQUAL_INT(0, busRecoverCalls); // first attempt stays quiet LCD-only
    TEST_ASSERT_TRUE(testDisp.hasBusFault());
    TEST_ASSERT_TRUE(testUi._postWaterRecoverPending);

    advanceMockMillis(10000UL);
    testUi.update();
    TEST_ASSERT_EQUAL_INT(1, busRecoverCalls); // delayed retry escalates to full I2C recovery
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    TEST_ASSERT_FALSE(testUi._postWaterRecoverPending);
    TEST_ASSERT_FALSE(testDisp.isDisplayOn());
    testDisp.setErrorCallback(nullptr);

    // 2. UI::completeSetup() clears any stale suspension state before leaving Setup Wizard
    initUiIdleFixture();
    gState.setup_done = false;
    gState.mode = AppMode::MEDIO;
    gState.suspended = true;
    gState.suspended_until = gState.now.unix + 86400UL;
    testUi.setInSetup(true);
    testUi.completeSetup();
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0UL, gState.suspended_until);

    // 3. ScreenDateEdit and ScreenTimeEdit (RTC) evict immediately when watering starts mid-edit
    initUiIdleFixture();
    gState.zones[0] = { "Z1", true, 5 };
    testUi.getScreenDateEdit().setup(MenuID::DEF);
    testUi.changeScreen(&testUi.getScreenDateEdit());
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    testUi.update();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);
    wateringCtrl.stop();

    testUi.getScreenTimeEdit().setup(TimeEditContext::RTC, 0, MenuID::DEF);
    testUi.changeScreen(&testUi.getScreenTimeEdit());
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    testUi.update();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenInfo(), testUi._currentScreen);

    // Custom cycle time editing remains allowed while watering is active
    testUi.getScreenTimeEdit().setup(TimeEditContext::CUSTOM_CYCLE, 0, MenuID::CFG_CUSTOM);
    testUi.changeScreen(&testUi.getScreenTimeEdit());
    testUi.update();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenTimeEdit(), testUi._currentScreen);
    wateringCtrl.stop();
}

static void test_ui_refresh_zone_names_updates_menus_and_confirm(void) {
    gState.setup_done = true;
    testUi.setInSetup(false);

    // 1. CFG_ZONAS menu refreshes labels while preserving cursor position
    testUi.goMenu(MenuID::CFG_ZONAS);
    testUi.getScreenMenu().handleRotation(testUi, 1); // select Zone 2
    TEST_ASSERT_EQUAL_UINT8(1, testUi.getScreenMenu()._cur);
    strcpy(gState.zones[1].name, "Norte");
    testUi.refreshZoneNames();
    TEST_ASSERT_EQUAL_UINT8(1, testUi.getScreenMenu()._cur);
    TEST_ASSERT_TRUE(strstr(testUi.getScreenMenu()._items[1].label, "Norte") != nullptr);

    // 2. CUSTOM_ZONAS and SETUP_ZONES menus also refresh in place
    testUi.goMenu(MenuID::CUSTOM_ZONAS);
    strcpy(gState.zones[0].name, "Horta");
    testUi.refreshZoneNames();
    TEST_ASSERT_TRUE(strstr(testUi.getScreenMenu()._items[0].label, "Horta") != nullptr);

    testUi.goMenu(MenuID::SETUP_ZONES);
    strcpy(gState.zones[2].name, "Patio");
    testUi.refreshZoneNames();
    TEST_ASSERT_TRUE(strstr(testUi.getScreenMenu()._items[2].label, "Patio") != nullptr);

    // 3. ScreenConfirm (TEST_ZONE) updates confirmation label without losing selection state
    testUi.goMenu(MenuID::TESTES);
    testUi.dispatchAction(MenuAction::confirmTestZone(1));
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenConfirm(), testUi._currentScreen);
    strcpy(gState.zones[1].name, "Oeste");
    testUi.refreshZoneNames();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenConfirm(), testUi._currentScreen);
    TEST_ASSERT_TRUE(strstr(testUi.getScreenConfirm()._rows[1], "Oeste") != nullptr);

    // 4. Unrelated screens (MAIN, general confirm, idle) remain untouched
    testUi.goMenu(MenuID::MAIN);
    testUi.refreshZoneNames();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenMenu(), testUi._currentScreen);
    TEST_ASSERT_EQUAL(MenuID::MAIN, testUi.getScreenMenu().currentMenu());

    testUi.goIdle();
    testUi.refreshZoneNames();
    TEST_ASSERT_EQUAL_PTR(&testUi.getScreenIdle(), testUi._currentScreen);
}

static void test_ui_display_on_unready_bus_recover_opts_and_sleeping_emi_no_permanent_latch(void) {
    // 1. Display::displayOn() when !isI2cBusReady() and _initNeeded == false must arm _initNeeded
    //    so sync() runs full 4-bit init and turns the physical LCD ON once the bus recovers.
    initUiIdleFixture();
    testDisp.displayOff();
    TEST_ASSERT_FALSE(testDisp.isDisplayOn());
    TEST_ASSERT_FALSE(testDisp._initNeeded);
    testDisp._lcd.displayState = false;

    setI2cBusReady(false);
    testDisp.displayOn();
    TEST_ASSERT_TRUE(testDisp.isDisplayOn());
    TEST_ASSERT_TRUE(testDisp._initNeeded);
    TEST_ASSERT_TRUE(testDisp._displaySyncNeeded);
    TEST_ASSERT_FALSE(testDisp._lcd.displayState);

    setI2cBusReady(true);
    advanceMockMillis(1000UL);
    testDisp.sync();
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    TEST_ASSERT_FALSE(testDisp._initNeeded);
    TEST_ASSERT_FALSE(testDisp._displaySyncNeeded);
    TEST_ASSERT_TRUE(testDisp._lcd.displayState);

    // 2. Display::recoverBusIfPossible(true, false) preserves quiet=true & flushShadow=false via _onError
    static bool sCbRan = false;
    sCbRan = false;
    testDisp.setErrorCallback([]() {
        sCbRan = true;
        testDisp.recover(); // default args (quiet=false, flushShadow=true) overridden by caller options
    });
    Serial.reset();
    testDisp.recoverBusIfPossible(true, false);
    TEST_ASSERT_TRUE(sCbRan);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_LCD_RECOVERED) == std::string::npos);
    testDisp.setErrorCallback(nullptr);

    // 3. Sleeping post-watering EMI recovery: throttle collision on retry #1 triggers retry #2,
    //    and a latched _busFault while asleep is STILL retried on the next watering cycle.
    initUiIdleFixture();
    rtclock.set(2026, 6, 15, 8, 5, 0);
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    static int sRecCalls = 0;
    static bool sThrottleOnce = true;
    sRecCalls = 0;
    sThrottleOnce = true;
    testDisp.setErrorCallback([]() {
        sRecCalls++;
        if (sThrottleOnce) {
            sThrottleOnce = false;
            testDisp.onRecoveryThrottled();
            return;
        }
        testDisp._lcd.mockI2cError = 0;
        testDisp.recover();
    });

    testUi.goIdle();
    testDisp.displayOff();
    testDisp.backlightOff();

    // Cycle 1: EMI fault at T+2s, throttle collision at T+12s, unthrottled recovery succeeds at T+22s
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    testUi.update();
    wateringCtrl.stop();
    testUi.update();

    testDisp._lcd.mockI2cError = 2;
    advanceMockMillis(POST_WATERING_LCD_RECOVER_MS);
    testUi.update();
    TEST_ASSERT_TRUE(testDisp.hasBusFault());
    TEST_ASSERT_EQUAL_UINT8(1, testUi._postWaterRecoverRetries);

    advanceMockMillis(10000UL);
    testUi.update();
    TEST_ASSERT_EQUAL_INT(1, sRecCalls);
    TEST_ASSERT_TRUE(testDisp.hasBusFault());
    TEST_ASSERT_EQUAL_UINT8(2, testUi._postWaterRecoverRetries);

    advanceMockMillis(10000UL);
    testUi.update();
    TEST_ASSERT_EQUAL_INT(2, sRecCalls);
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    TEST_ASSERT_FALSE(testUi._postWaterRecoverPending);

    // Cycle 2 starting with _busFault ALREADY latched while asleep must STILL escalate recovery
    testDisp._busFault = true;
    testDisp._lcd.mockI2cError = 2;
    sRecCalls = 0;
    sThrottleOnce = false;
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    testUi.update();
    wateringCtrl.stop();
    testUi.update();
    advanceMockMillis(POST_WATERING_LCD_RECOVER_MS);
    testUi.update();
    TEST_ASSERT_EQUAL_INT(1, sRecCalls);
    TEST_ASSERT_FALSE(testDisp.hasBusFault());
    TEST_ASSERT_FALSE(testDisp.isDisplayOn());
    testDisp.setErrorCallback(nullptr);
}

};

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
    digitalWrite(PIN_CLK, HIGH);
    digitalWrite(PIN_DT, HIGH);
    digitalWrite(PIN_SW, HIGH);
    testDisp = Display();
    testDisp.begin();
    testEnc.begin();
    UnitTestAccess::resetUi(testUi);
}

void tearDown(void) {
    wateringCtrl.stop();
}

int main(void) {
    UNITY_BEGIN();
    RUN_UT(test_display_delta_rows_and_nullptr_preservation_across_refresh);
    RUN_UT(test_display_formatting_helpers_and_null_safety);
    RUN_UT(test_menubuilder_dynamic_stop_watering_and_live_menu_refresh);
    RUN_UT(test_menubuilder_history_localization_and_dynamic_test_duration);
    RUN_UT(test_ui_setup_wizard_skip_mode_advances_to_zones_not_complete);
    RUN_UT(test_ui_setup_missing_rtc_skip_clock_back_and_ok_flow);
    RUN_UT(test_ui_info_and_done_post_enter_rotation_bounce_guard);
    RUN_UT(test_ui_actions_dst_refresh_custom_respace_zero_dur_and_reset_safety);
    RUN_UT(test_ui_idle_screen_waiting_between_zones_and_backlight_never);
    RUN_UT(test_display_i2c_fault_abort_cooldown_and_recovery_callback);
    RUN_UT(test_ui_four_cycle_horarios_and_zero_dur_overlap_guard);
    RUN_UT(test_ui_clock_editor_refresh_and_freq_days_without_rtc);
    RUN_UT(test_ui_settings_logs_unknown_confirm_and_missing_rtc_warning);
    RUN_UT(test_display_recover_flushes_shadow_and_sync_catches_always_on_lcd_fault);
    RUN_UT(test_ui_idle_displays_battery_low_warning_immediately_and_clears_on_set);
    RUN_UT(test_ui_immediate_save_on_edit);
    RUN_UT(test_ui_quiet_wake_recovery_without_log_spam);
    RUN_UT(test_ui_periodic_6h_lcd_recovery);
    RUN_UT(test_display_exponential_backoff_on_persistent_i2c_fault);
    RUN_UT(test_ui_idle_last_watering_history_err_and_rtc_missing);
    RUN_UT(test_ui_setup_wizard_defers_nvs_writes_until_completion);
    RUN_UT(test_ui_wake_from_display_off_skips_stale_shadow_flush);
    RUN_UT(test_ui_periodic_6h_recovery_guards);
    RUN_UT(test_display_throttled_recovery_defers_without_escalating_backoff);
    RUN_UT(test_ui_idle_cold_rtc_missing_and_battery_priority);
    RUN_UT(test_ui_time_edit_hw_write_fail_leaves_rtc_invalid);
    RUN_UT(test_ui_num_cycles_preserves_slots_and_zeroes_trailing);
    RUN_UT(test_ui_custom_cycle_logs_post_sort_index);
    RUN_UT(test_ui_suspend_clamps_to_max_valid_unix);
    RUN_UT(test_ui_cancel_suspend_recomputes_next_slot);
    RUN_UT(test_ui_idle_rerenders_on_same_minute_hour_change);
    RUN_UT(test_ui_menu_live_refresh_clamps_offset_and_updates_prog);
    RUN_UT(test_ui_go_idle_during_setup_does_not_flush_config);
    RUN_UT(test_ui_strict_action_parsing_rejects_invalid_inputs);
    RUN_UT(test_ui_factory_reset_repairs_unmounted_history_fs);
    RUN_UT(test_display_mid_frame_i2c_error_keeps_coherent_shadow);
    RUN_UT(test_ui_setup_welcome_wakes_with_backlight_never);
    RUN_UT(test_display_sleep_i2c_error_keeps_logical_on_and_recovers);
    RUN_UT(test_ui_freq_days_unchanged_preserves_ref_day_and_triggers);
    RUN_UT(test_ui_time_edit_displays_normalized_spring_forward_dst_gap);
    RUN_UT(test_ui_confirm_post_enter_rotation_bounce_guard);
    RUN_UT(test_ui_inplace_menu_toggles_preserve_cursor_and_scroll);
    RUN_UT(test_ui_time_edit_distinguishes_utc_range_error_from_missing_rtc);
    RUN_UT(test_ui_horarios_screen_uses_distinct_frequency_prefix);
    RUN_UT(test_ui_idle_long_interval_shows_date_short_shows_weekday);
    RUN_UT(test_ui_idle_zero_enabled_zones_shows_warning);
    RUN_UT(test_ui_suspend_zero_days_cancels_cleanly);
    RUN_UT(test_ui_settings_date_edit_fails_fast_when_rtc_missing);
    RUN_UT(test_ui_main_menu_live_rebuild_preserves_selected_action);
    RUN_UT(test_ui_setup_mode_includes_disabled_option);
    RUN_UT(test_ui_setup_completion_retries_failed_save_on_throttle);
    RUN_UT(test_display_recover_while_sleeping_keeps_display_off);
    RUN_UT(test_display_failed_wake_arms_sync_retry);
    RUN_UT(test_ui_cancel_suspend_preserves_persisted_triggers);
    RUN_UT(test_ui_confirm_setup_handles_none_action);
    RUN_UT(test_ui_blocks_manual_and_test_while_watering_active);
    RUN_UT(test_ui_idle_displays_skipped_slot_notice);
    RUN_UT(test_ui_shows_config_lost_alert_only_on_load_failure);
    RUN_UT(test_display_late_hotplug_runs_lcd_init_before_writing_rows);
    RUN_UT(test_ui_confirm_done_back_menu_config_lost_no_flash_and_custom_setup_single_save);
    RUN_UT(test_ui_sync_setup_resets_activity_and_history_menu_live_refreshes);
    RUN_UT(test_ui_freq_days_rejects_midnight_wrap_overlap);
    RUN_UT(test_ui_post_watering_emi_recover_and_disable_clears_suspend);
    RUN_UT(test_ui_setup_completion_saves_immediately_despite_pending_backup_and_idle_nvs_err);
    RUN_UT(test_ui_custom_backlight_label_and_date_edit_zero_month_guard);
    RUN_UT(test_ui_confirm_same_tick_rotate_click_and_reset_nvs_fail);
    RUN_UT(test_ui_date_edit_ymd_single_pass_leap_day_and_day_31);
    RUN_UT(test_ui_idle_nvs_err_priority_and_disabled_mode_suspend_guards);
    RUN_UT(test_display_transient_fault_resyncs_4bit_init);
    RUN_UT(test_ui_cancel_susp_stamps_suppressed_slot_and_noop_edits_preserve_triggers);
    RUN_UT(test_ui_display_off_fault_recovery_and_noop_edits_preserve_backoff);
    RUN_UT(test_ui_dst_cancel_susp_pass2_menu_wrap_and_nav_guards);
    RUN_UT(test_ui_setup_completion_persists_cfg_before_triggers);
    RUN_UT(test_ui_setup_finish_commits_before_complete_screen_and_defers_triggers_on_cfg_fail);
    RUN_UT(test_ui_p2_noop_clock_edit_preserves_dst_guards_and_active_watering_evicts_menus);
    RUN_UT(test_ui_factory_reset_history_fail_post_format_remount_and_nvs_clear_fail);
    RUN_UT(test_ui_battery_low_allows_noop_clock_save_and_dur_pick_evicts_on_watering);
    RUN_UT(test_ui_show_history_key_resolution_and_cursor_anchoring);
    RUN_UT(test_ui_confirm_evicts_on_watering_midnight_rollover_and_singular_labels);
    RUN_UT(test_ui_time_edit_midnight_rollover_and_idle_snapshot_clock_rev);
    RUN_UT(test_ui_blocks_clock_dst_during_watering_and_sleep_emi_recovery);
    RUN_UT(test_ui_sleep_post_watering_emi_recover_retries_once_on_transient_fault);
    RUN_UT(test_ui_sleep_emi_retry_escalates_bus_recovery_complete_setup_clears_susp_and_editors_evict);
    RUN_UT(test_ui_refresh_zone_names_updates_menus_and_confirm);
    RUN_UT(test_ui_display_on_unready_bus_recover_opts_and_sleeping_emi_no_permanent_latch);
    return UNITY_END();
}
