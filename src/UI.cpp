#include "i18n.h"
#include "UI.h"
#include "WateringController.h"
#include "RTClock.h"
#include "Scheduler.h"
#include "Storage.h"
#include "History.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include "log.h"

// Nota: extern wateringCtrl, rtclock, scheduler, storage, history
// já declarados nos respectivos headers (.h) incluídos acima.

static bool parseStrictIndex(const char* s, int minVal, int maxVal, int& out) {
    if (!s || *s < '0' || *s > '9') return false;
    char* endp = nullptr;
    errno = 0;
    long v = strtol(s, &endp, 10);
    if (endp == s || *endp != '\0' || errno == ERANGE) return false;
    if (v < minVal || v > maxVal) return false;
    out = (int)v;
    return true;
}

static char* nextToken(char** strp, char delim) {
    if (!strp || !*strp) return nullptr;
    char* start = *strp;
    char* p = strchr(start, delim);
    if (p) {
        *p = '\0';
        *strp = p + 1;
    } else {
        *strp = nullptr;
    }
    return start;
}

// ─────────────────────────────────────────────────────────
// Constructor / begin
// ─────────────────────────────────────────────────────────
UI::UI(Display& disp, Encoder& enc)
    : _d(disp), _enc(enc),
      _currentScreen(nullptr),
      _inSetup(false), _setupStep(SetupStep::WELCOME),
      _configChanged(false), _prevWateringActive(false),
      _postWaterRecoverPending(false), _lastActivity(0),
      _wateringEndedMs(0),
      _dateYear(2026), _dateMonth(1), _dateDay(1)
{
}

void UI::begin() {
    _lastActivity = millis();
    _prevWateringActive = gState.watering.active;
    _postWaterRecoverPending = false;
    _wateringEndedMs = 0;
    if (!gState.setup_done) {
        if (storage.configLoadFailed()) {
            _inSetup   = true;
            _setupStep = SetupStep::WELCOME;
            _screenSetupWelcome.setup(false);
            _screenInfo.setup(TXT_ERR_CFG_LOST_TITLE,
                              TXT_ERR_CFG_LOST_L1,
                              TXT_ERR_CFG_LOST_L2,
                              TXT_ERR_CFG_LOST_L3,
                              MenuID::MAIN,
                              &_screenSetupWelcome);
            changeScreen(&_screenInfo);
        } else {
            _startSetup();
        }
    } else {
        _inSetup = false;
        goIdle();
    }
}

// ─────────────────────────────────────────────────────────
// State Context
// ─────────────────────────────────────────────────────────
void UI::changeScreen(UIScreen* screen) {
    if (_currentScreen) {
        _currentScreen->onExit(*this);
    }
    _currentScreen = screen;
    if (_currentScreen) {
        _currentScreen->onEnter(*this);
    }
}

void UI::goIdle() {
    if (_configChanged && !_inSetup) {
        _configChanged = false;
        if (!storage.hasPendingSave()) {
            storage.save(); // Storage owns 5 s retry throttling on transient write failure
        }
    }
    changeScreen(&_screenIdle);
}

void UI::goMenu(MenuID mid, bool preserveCursor) {
    if (gState.watering.active || wateringCtrl.isActive()) {
        if (mid == MenuID::MANUAL || mid == MenuID::CUSTOM_ZONAS) {
            showWateringActiveInfo(MenuID::MAIN);
            return;
        }
        if (mid == MenuID::TESTES) {
            showWateringActiveInfo(MenuID::DEF);
            return;
        }
    }
    _screenMenu.setup(mid, preserveCursor);
    changeScreen(&_screenMenu);
}

// ─────────────────────────────────────────────────────────
// update()
// ─────────────────────────────────────────────────────────
void UI::update() {
    int8_t rot   = _enc.getRotation();
    bool   click = _enc.getClick();

    bool hadInput = (rot != 0 || click);

    if (hadInput && (!_d.isBacklightOn() || !_d.isDisplayOn())) {
        _d.wake(_currentScreen != nullptr);
        _lastActivity = millis();
        if (_currentScreen) _currentScreen->render(*this);
        return;
    }

    if (hadInput) {
        _lastActivity = millis();
        if (_currentScreen) {
            // Prioritize rotation over click on the same tick so a shaft-bump while pressing
            // cannot toggle a confirmation/menu item and immediately execute it before rendering.
            if (rot != 0) {
                _currentScreen->handleRotation(*this, rot);
            } else if (click) {
                _currentScreen->handleClick(*this);
            }
        }
    }

    if (_currentScreen != &_screenIdle && !_inSetup && (millis() - _lastActivity) >= IDLE_TIMEOUT_MS) {
        goIdle();
    }

    if (_currentScreen == &_screenIdle && !_inSetup && gState.backlight_timeout_ms != BACKLIGHT_TIMEOUT_NEVER) {
        uint32_t elapsed = millis() - _lastActivity;
        if (_d.isBacklightOn() && elapsed >= gState.backlight_timeout_ms) {
            _d.backlightOff();
        }
        if (_d.isDisplayOn() && elapsed > DISPLAY_OFF_DELAY_MS && (elapsed - DISPLAY_OFF_DELAY_MS) >= gState.backlight_timeout_ms) {
            _d.displayOff();
        }
    } else if (gState.backlight_timeout_ms == BACKLIGHT_TIMEOUT_NEVER) {
        if (!_d.isDisplayOn() || !_d.isBacklightOn()) {
            _d.wake(_currentScreen != nullptr);
            _lastActivity = millis();
            if (_currentScreen) _currentScreen->render(*this);
        }
    }

    // Detect watering completion to schedule a quiet LCD re-init against relay-off EMI glitches
    if (_prevWateringActive && !gState.watering.active) {
        _postWaterRecoverPending = true;
        _wateringEndedMs = millis();
    } else if (gState.watering.active) {
        _postWaterRecoverPending = false;
    }
    _prevWateringActive = gState.watering.active;

    if (_currentScreen == &_screenIdle && !_inSetup && !gState.watering.active) {
        if (_postWaterRecoverPending &&
            (millis() - _wateringEndedMs) >= POST_WATERING_LCD_RECOVER_MS) {
            _postWaterRecoverPending = false;
            if (_d.isDisplayOn() && !_d.hasBusFault()) {
                _d.recover(true);
                if (!_d.hasBusFault()) {
                    LOG_D(TXT_LOG_TAG_LCD, TXT_LOG_LCD_EMI_RECOVER);
                }
            }
        } else if (_d.needsPeriodicRecover()) {
            _d.recover(true);
        }
    }

    if (_currentScreen) {
        _currentScreen->update(*this);
    }
    _d.sync();
}

// ─────────────────────────────────────────────────────────
// Setup Logic
// ─────────────────────────────────────────────────────────
void UI::_startSetup() {
    _inSetup   = true;
    _setupStep = SetupStep::WELCOME;
    _screenSetupWelcome.setup(false);
    changeScreen(&_screenSetupWelcome);
}

void UI::advanceSetup() {
    switch (_setupStep) {
        case SetupStep::WELCOME:
            _setupStep = SetupStep::DATE_TIME;
            _screenDateEdit.setup(MenuID::MAIN); // backMenu is ignored in setup
            changeScreen(&_screenDateEdit);
            break;

        case SetupStep::DATE_TIME:
            _setupStep = SetupStep::MODE_SELECT;
            goMenu(MenuID::SETUP_MODE);
            break;

        case SetupStep::MODE_SELECT:
            _setupStep = SetupStep::ZONE_CONFIG;
            goMenu(MenuID::SETUP_ZONES);
            break;

        case SetupStep::CUSTOM_CONFIG:
            _setupStep = SetupStep::ZONE_CONFIG;
            goMenu(MenuID::SETUP_ZONES);
            break;

        case SetupStep::ZONE_CONFIG:
            _setupStep = SetupStep::COMPLETE;
            completeSetup();
            _screenSetupWelcome.setup(true);
            changeScreen(&_screenSetupWelcome);
            break;

        case SetupStep::COMPLETE:
        default:
            break;
    }
}

void UI::completeSetup() {
    if (!_inSetup && gState.setup_done) return;
    LOG_I(TXT_LOG_TAG_UI, TXT_SETUP_DONE_LOG);
    _inSetup = false;
    _lastActivity = millis();
    gState.setup_done = true;
    if (gState.mode == AppMode::PERSONALIZADO &&
        gState.custom_ref_day == 0xFFFFFFFFUL && gState.rtc_valid) {
        const ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
        if (cs.day_pattern == DayPattern::EVERY_X_DAYS && cs.slot_count > 0) {
            DateTime localDate(gState.now.year, gState.now.month, gState.now.day, 0, 0, 0);
            gState.custom_ref_day = localDate.unixtime() / 86400UL;
        }
    }
    // Persist setup_done + config (and pre-anchored custom_ref_day) BEFORE
    // scheduler.onModeChanged() updates sched_tr; Storage also defers sched_tr
    // behind _savePending if storage.save() fails transiently.
    flagConfigChanged();
    scheduler.onModeChanged();
}

// ─────────────────────────────────────────────────────────
// Dispatch / Actions
// ─────────────────────────────────────────────────────────
bool UI::flagConfigChanged() {
    if (_inSetup) {
        _configChanged = true;
        return true;
    }
    _configChanged = false;
    return storage.save(); // Storage arms _savePending on failure for 5 s throttled retries
}

void UI::syncSetupState() {
    _configChanged = false;
    _lastActivity = millis();
    if (!_d.isDisplayOn() || !_d.isBacklightOn()) {
        _d.wake(true);
    }
    if (!gState.setup_done) {
        _startSetup();
    } else {
        _inSetup = false;
        goIdle();
    }
}

void UI::refreshClockEditors() {
    if (_currentScreen == &_screenDateEdit) {
        _screenDateEdit.refreshFromClock(*this);
    } else if (_currentScreen == &_screenTimeEdit) {
        _screenTimeEdit.refreshFromClock(*this);
    }
}

void UI::showWateringActiveInfo(MenuID backMenu) {
    _screenInfo.setup(TXT_ATTENTION, TXT_WATERING_ACTIVE, TXT_STOP_FIRST, "", backMenu);
    changeScreen(&_screenInfo);
}

bool UI::executeConfirmed(const char* tag) {
    if (!tag) {
        LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, "(null)");
        _screenInfo.setup(TXT_ERR_TITLE, TXT_UNKNOWN, "", "", MenuID::MAIN);
        changeScreen(&_screenInfo);
        return true;
    }
    LOG_D(TXT_LOG_TAG_UI, TXT_LOG_UI_CONFIRM_TAG, tag);

    if (!strcmp(tag, "reset")) {
        LOG_I(TXT_LOG_TAG_UI, TXT_LOG_UI_RESET);
        wateringCtrl.stop();
        if (!storage.beginFactoryReset()) {
            _screenInfo.setup(TXT_ERR_TITLE, TXT_IDLE_NVS_ERR, "", "", MenuID::DEF_AVANCADO);
            changeScreen(&_screenInfo);
            return true;
        }
        bool histWiped = false;
        history.clear(true, false, &histWiped);
        if (histWiped) {
            // LittleFS is confirmed wiped; erase the entire NVS namespace including rst_p.
            storage.clear();
        } else {
            // LittleFS wipe failed; erase pre-reset NVS data keys while retaining RST_PENDING_HIST
            // so the next boot enters setup cleanly and never resurrects pre-reset history.
            storage.clearDataKeysKeepHistoryWipe();
        }
        wateringCtrl.deenergizeRelays();
        Serial.flush();   // Garantir que logs pendentes no buffer UART são transmitidos
        delay(50);
        ESP.restart();
        return true;
    }

    if (!strcmp(tag, "skip_clock")) {
        LOG_I(TXT_LOG_TAG_UI, TXT_LOG_UI_SKIP_CLOCK);
        scheduler.refreshNext();
        advanceSetup();
        return true;
    }

    if (!strcmp(tag, "general")) {
        if (gState.watering.active || wateringCtrl.isActive()) {
            LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_ALREADY_ACTIVE);
            showWateringActiveInfo(MenuID::MAIN);
            return true;
        }
        bool any = false;
        for (int i = 0; i < NUM_ZONES; i++) {
            if (gState.zones[i].enabled && gState.zones[i].duration_min > 0) any = true;
        }
        if (!any) {
            LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_NO_ZONES);
            _screenInfo.setup(TXT_ERR_ACTIVE_ZONES, TXT_NO_ACTIVE_ZONES,
                              TXT_ERR_ACTIVATE_ZONES, TXT_ERR_SCHEDULE,
                              MenuID::MANUAL);
            changeScreen(&_screenInfo);
            return true;
        }
        if (!wateringCtrl.startGeneral()) {
            showWateringActiveInfo(MenuID::MAIN);
            return true;
        }
        return false;
    }

    if (!strcmp(tag, "custom")) {
        if (gState.watering.active || wateringCtrl.isActive()) {
            LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_ALREADY_ACTIVE);
            showWateringActiveInfo(MenuID::MAIN);
            return true;
        }
        if (!wateringCtrl.startCustom(gState.custom_sel, gState.custom_dur_min)) {
            _screenInfo.setup(TXT_ATTENTION, TXT_SELECT_AT_LEAST, TXT_ONE_ZONE, "", MenuID::CUSTOM_ZONAS);
            changeScreen(&_screenInfo);
            return true;
        }
        return false;
    }

    if (!strcmp(tag, "test_all")) {
        if (gState.watering.active || wateringCtrl.isActive()) {
            LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_ALREADY_ACTIVE);
            showWateringActiveInfo(MenuID::DEF);
            return true;
        }
        if (!wateringCtrl.startTest(-1)) {
            showWateringActiveInfo(MenuID::DEF);
            return true;
        }
        return false;
    }

    if (strncmp(tag, "test_", 5) == 0) {
        int z = 0;
        if (parseStrictIndex(tag + 5, 0, NUM_ZONES - 1, z)) {
            if (gState.watering.active || wateringCtrl.isActive()) {
                LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_ALREADY_ACTIVE);
                showWateringActiveInfo(MenuID::DEF);
                return true;
            }
            if (!wateringCtrl.startTest((int8_t)z)) {
                showWateringActiveInfo(MenuID::DEF);
                return true;
            }
            return false;
        }
    }

    LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, tag);
    _screenInfo.setup(TXT_ERR_TITLE, TXT_UNKNOWN, "", "", MenuID::MAIN);
    changeScreen(&_screenInfo);
    return true;
}

void UI::dispatchAction(const char* action) {
    if (!action || !*action) return;

    if (strncmp(action, "go:", 3) == 0) {
        const char* target = action + 3;
        if (!strcmp(target, "idle")) {
            goIdle();
        } else if (!strcmp(target, "manual") && (gState.watering.active || wateringCtrl.isActive())) {
            showWateringActiveInfo(MenuID::MAIN);
        } else if (!strcmp(target, "testes") && (gState.watering.active || wateringCtrl.isActive())) {
            showWateringActiveInfo(MenuID::DEF);
        } else {
            goMenu(MenuBuilder::parseMenuID(target));
        }
        return;
    }

    if (strncmp(action, "sel:", 4) == 0) {
        int m = 0;
        if (!parseStrictIndex(action + 4, 0, (int)AppMode::_COUNT - 1, m)) {
            LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, action);
            return;
        }
        const AppMode newMode = (AppMode)m;
        const bool modeChanged = (gState.mode != newMode);
        const bool suspCleared = (newMode == AppMode::DESATIVADO && gState.suspended);
        gState.mode = newMode;
        if (suspCleared) {
            gState.suspended = false;
            gState.suspended_until = 0;
        }
        bool customRespaced = false;
        if (gState.mode == AppMode::PERSONALIZADO) {
            ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
            if (hasCustomSlotOverlap(cs, computeMinCustomSpacing())) {
                LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_NVS_CUSTOM_RESPACED);
                respaceCustomSlots(cs);
                customRespaced = true;
            }
        }
        if (!_inSetup && !modeChanged && !suspCleared && !customRespaced) {
            goMenu(MenuID::PROG);
            return;
        }
        if (!_inSetup && gState.mode == AppMode::PERSONALIZADO &&
            gState.custom_ref_day == 0xFFFFFFFFUL && gState.rtc_valid && gState.setup_done) {
            const ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
            if (cs.day_pattern == DayPattern::EVERY_X_DAYS && cs.slot_count > 0) {
                DateTime localDate(gState.now.year, gState.now.month, gState.now.day, 0, 0, 0);
                gState.custom_ref_day = localDate.unixtime() / 86400UL;
            }
        }
        // Persist new mode (and pre-anchored custom_ref_day) BEFORE onModeChanged()
        // updates/wipes sched_tr so a crash or NVS failure between writes cannot reload
        // the previous mode with wiped trigger guards.
        flagConfigChanged();
        if (!_inSetup) {
            scheduler.onModeChanged();
        }
        
        if (_inSetup) {
            if (gState.mode == AppMode::PERSONALIZADO) {
                _setupStep = SetupStep::CUSTOM_CONFIG;
                goMenu(MenuID::SETUP_CUSTOM);
            } else {
                _setupStep = SetupStep::ZONE_CONFIG;
                goMenu(MenuID::SETUP_ZONES);
            }
        } else {
            goMenu(MenuID::PROG);
        }
        return;
    }

    if (strncmp(action, "cfgz:", 5) == 0) {
        int zi = 0;
        if (parseStrictIndex(action + 5, 0, NUM_ZONES - 1, zi)) {
            _screenDurPick.setup(gState.zones[zi].duration_min, DurContext::CFG_ZONE, (uint8_t)zi, _inSetup ? MenuID::SETUP_ZONES : MenuID::CFG_ZONAS);
            changeScreen(&_screenDurPick);
            return;
        }
        LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, action);
        return;
    }

    if (strncmp(action, "cz:", 3) == 0) {
        int zi = 0;
        if (parseStrictIndex(action + 3, 0, NUM_ZONES - 1, zi)) {
            gState.custom_sel[zi] = !gState.custom_sel[zi];
            goMenu(MenuID::CUSTOM_ZONAS, true);
            return;
        }
        LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, action);
        return;
    }

    if (strncmp(action, "dur_pick:", 9) == 0) {
        const char* type = action + 9;
        if (!strcmp(type, "custom")) {
            if (gState.watering.active || wateringCtrl.isActive()) {
                showWateringActiveInfo(MenuID::MAIN);
                return;
            }
            bool anySel = false;
            for (uint8_t i = 0; i < NUM_ZONES; i++) {
                if (gState.custom_sel[i]) { anySel = true; break; }
            }
            if (!anySel) {
                _screenInfo.setup(TXT_ATTENTION, TXT_SELECT_AT_LEAST, TXT_ONE_ZONE, "", MenuID::CUSTOM_ZONAS);
                changeScreen(&_screenInfo);
                return;
            }
            _screenDurPick.setup(gState.custom_dur_min > 0 ? gState.custom_dur_min : 5, DurContext::CUSTOM_RUN, 0, MenuID::CUSTOM_ZONAS);
        } else if (!strcmp(type, "suspend")) {
            if (gState.mode == AppMode::DESATIVADO) {
                goMenu(MenuID::PROG);
                return;
            }
            _screenDurPick.setup(SUSPEND_DEFAULT_DAYS, DurContext::SUSPEND, 0, MenuID::PROG);
        } else if (!strcmp(type, "freq")) {
            ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
            _screenDurPick.setup(cs.interval_days, DurContext::FREQ_DAYS, 0, _inSetup ? MenuID::SETUP_CUSTOM : MenuID::CFG_CUSTOM);
        } else if (!strcmp(type, "cycles")) {
            ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
            _screenDurPick.setup(cs.slot_count, DurContext::NUM_CYCLES, 0, _inSetup ? MenuID::SETUP_CUSTOM : MenuID::CFG_CUSTOM);
        } else {
            return; // unknown type — don't enter uninitialized screen
        }
        changeScreen(&_screenDurPick);
        return;
    }

    if (strncmp(action, "date_edit:", 10) == 0) {
        if (!_inSetup && !rtclock.isPresent() && !rtclock.probe()) {
            LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_NOT_FOUND);
            _screenInfo.setup(TXT_ERR_NO_RTC, TXT_MODULE_NOT, TXT_FOUND, "", MenuID::DEF);
            changeScreen(&_screenInfo);
            return;
        }
        _screenDateEdit.setup(MenuID::DEF);
        changeScreen(&_screenDateEdit);
        return;
    }

    if (strncmp(action, "time_edit:", 10) == 0) {
        const char* type = action + 10;
        int ci = 0;
        if (type[0] == 'c' && parseStrictIndex(type + 1, 0, MAX_SLOTS_PER_MODE - 1, ci)) {
            _screenTimeEdit.setup(TimeEditContext::CUSTOM_CYCLE, (uint8_t)ci, _inSetup ? MenuID::SETUP_CUSTOM : MenuID::CFG_CUSTOM);
            changeScreen(&_screenTimeEdit);
            return;
        }
        LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, action);
        return;
    }

    if (!strcmp(action, "toggle_dst")) {
        gState.auto_dst = !gState.auto_dst;
        LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_DST_TOGGLED,
              gState.auto_dst ? TXT_SER_ENABLED : TXT_SER_DISABLED);
        flagConfigChanged();
        if (gState.rtc_valid) {
            rtclock.refreshLocalTime();
        }
        scheduler.onModeChanged(false);
        goMenu(MenuID::DEF_AVANCADO, true);
        return;
    }

    if (strncmp(action, "bl:", 3) == 0) {
        char* endp = nullptr;
        errno = 0;
        unsigned long ms = strtoul(action + 3, &endp, 10);
        if (action[3] < '0' || action[3] > '9' || endp == action + 3 ||
            *endp != '\0' || errno == ERANGE || ms > BACKLIGHT_TIMEOUT_NEVER ||
            (ms != BACKLIGHT_TIMEOUT_NEVER && (ms < 30000UL || ms > 3600000UL))) {
            LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, action);
            return;
        }
        if (gState.backlight_timeout_ms == (uint32_t)ms) {
            _d.displayOn();
            _d.backlightOn();
            _lastActivity = millis();
            goMenu(MenuID::DEF_AVANCADO);
            return;
        }
        gState.backlight_timeout_ms = (uint32_t)ms;
        if (gState.backlight_timeout_ms == BACKLIGHT_TIMEOUT_NEVER) {
            LOG_I(TXT_LOG_TAG_UI, TXT_LOG_UI_BL_NEVER);
        } else {
            LOG_I(TXT_LOG_TAG_UI, TXT_LOG_UI_BL_SEC,
                  (unsigned long)(gState.backlight_timeout_ms / 1000UL));
        }
        flagConfigChanged();
        _d.displayOn();
        _d.backlightOn();
        _lastActivity = millis();
        goMenu(MenuID::DEF_AVANCADO);
        return;
    }

    if (!strcmp(action, "stop_now")) {
        wateringCtrl.stop();                 // no-op if already inactive
        _screenDone.setup(TXT_WATERING_STOPPED, "", MenuID::MAIN);
        changeScreen(&_screenDone);
        return;
    }

    if (!strcmp(action, "cancel_susp")) {
        if (!gState.suspended) {
            goMenu(MenuID::PROG);
            return;
        }
        if (gState.rtc_valid) {
            const uint32_t cancelEnd = (gState.now.unix <= UNIX_MAX_VALID - 60UL)
                ? (gState.now.unix + 60UL) : UNIX_MAX_VALID;
            const uint32_t supUntil = (gState.suspended_until > 0 && gState.suspended_until < cancelEnd)
                ? gState.suspended_until : cancelEnd;
            scheduler.markSlotsSuppressedUntil(gState.now.unix, supUntil);
        }
        gState.suspended = false;
        gState.suspended_until = 0;
        LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SUSP_CANCELED);
        flagConfigChanged();
        scheduler.refreshNext();
        _screenDone.setup(TXT_PAUSE_CANCELED, "", MenuID::MAIN);
        changeScreen(&_screenDone);
        return;
    }

    if (!strcmp(action, "horarios")) {
        char l1[LCD_COLS+1], l2[LCD_COLS+1], l3[LCD_COLS+1];

        snprintf(l1, sizeof(l1), TXT_PROG_MODE, MenuBuilder::modeName((uint8_t)gState.mode));

        if (gState.mode == AppMode::DESATIVADO) {
            snprintf(l2, sizeof(l2), "%s", TXT_PROG_OFF);
            l3[0] = '\0';

        } else if (gState.mode == AppMode::PERSONALIZADO) {
            ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];

            if (cs.slot_count <= 2) {
                // Cabe numa linha: "H: 06:00+18:00"
                char hbuf[32];
                MenuBuilder::modeHours((uint8_t)gState.mode, hbuf, sizeof(hbuf));
                snprintf(l2, sizeof(l2), "H: %.17s", hbuf);
                if (cs.interval_days == 1) {
                    snprintf(l3, sizeof(l3), "%s", TXT_PROG_EVERY_1_DAY);
                } else {
                    snprintf(l3, sizeof(l3), TXT_PROG_EVERY_DAYS, cs.interval_days);
                }
            } else {
                // 3 ou 4 ciclos: dividir em duas linhas de horas
                // Linha horas A: ciclos 0 a 2
                snprintf(l2, sizeof(l2), "H:%02d:%02d %02d:%02d %02d:%02d",
                         (int)(cs.slots[0].hour % 24U), (int)(cs.slots[0].minute % 60U),
                         (int)(cs.slots[1].hour % 24U), (int)(cs.slots[1].minute % 60U),
                         (int)(cs.slots[2].hour % 24U), (int)(cs.slots[2].minute % 60U));
                // Linha horas B: ciclo 3 + frequência (ou só frequência para 3 ciclos)
                if (cs.slot_count == 4) {
                    snprintf(l3, sizeof(l3), "  %02d:%02d (%dd)",
                             (int)(cs.slots[3].hour % 24U), (int)(cs.slots[3].minute % 60U),
                             cs.interval_days);
                } else {
                    if (cs.interval_days == 1) snprintf(l3, sizeof(l3), "%s", TXT_PROG_EVERY_1_DAY);
                    else snprintf(l3, sizeof(l3), TXT_PROG_EVERY_DAYS, cs.interval_days);
                }

            }

        } else {
            // Modos fixos (Intenso, Médio, Fraco): no máximo 3 slots, sempre cabem
            char hbuf[32];
            MenuBuilder::modeHours((uint8_t)gState.mode, hbuf, sizeof(hbuf));
            snprintf(l2, sizeof(l2), "H: %.17s", hbuf);
            snprintf(l3, sizeof(l3), "%s", TXT_PROG_DAILY);
        }

        _screenInfo.setup(TXT_CURRENT_SCHED, l1, l2, l3, MenuID::PROG);
        changeScreen(&_screenInfo);
        return;
    }

    if (strncmp(action, "info:", 5) == 0) {
        char buf[80];
        strncpy(buf, action + 5, sizeof(buf) - 1);
        buf[sizeof(buf)-1] = '\0';
        char* saveptr = buf;
        char* t0 = nextToken(&saveptr, '|');
        char* t1 = nextToken(&saveptr, '|');
        char* t2 = nextToken(&saveptr, '|');
        char* t3 = nextToken(&saveptr, '|');
        char* back = nextToken(&saveptr, '|');
        if (t0 && t1 && t2 && t3 && back) {
            _screenInfo.setup(t0, t1, t2, t3, MenuBuilder::parseMenuID(back));
            changeScreen(&_screenInfo);
        }
        return;
    }

    if (strncmp(action, "confirm:", 8) == 0) {
        char buf[80];
        strncpy(buf, action + 8, sizeof(buf) - 1);
        buf[sizeof(buf)-1] = '\0';
        char* saveptr = buf;
        char* t1 = nextToken(&saveptr, '|');
        char* t2 = nextToken(&saveptr, '|');
        char* back = nextToken(&saveptr, '|');
        char* tag = nextToken(&saveptr, '|');
        if (t1 && t2 && back && tag) {
            _screenConfirm.setup(t1, t2, MenuBuilder::parseMenuID(back), tag);
            changeScreen(&_screenConfirm);
        }
        return;
    }

    if (!strcmp(action, "setup_advance")) {
        advanceSetup();
        return;
    }

    if (!strcmp(action, "setup_back")) {
        if (_setupStep == SetupStep::MODE_SELECT) {
            _setupStep = SetupStep::DATE_TIME;
            _screenDateEdit.setup(MenuID::MAIN);
            changeScreen(&_screenDateEdit);
        } else if (_setupStep == SetupStep::ZONE_CONFIG) {
            if (gState.mode == AppMode::PERSONALIZADO) {
                _setupStep = SetupStep::CUSTOM_CONFIG;
                goMenu(MenuID::SETUP_CUSTOM);
            } else {
                _setupStep = SetupStep::MODE_SELECT;
                goMenu(MenuID::SETUP_MODE);
            }
        } else if (_setupStep == SetupStep::CUSTOM_CONFIG) {
            _setupStep = SetupStep::MODE_SELECT;
            goMenu(MenuID::SETUP_MODE);
        }
        return;
    }

    LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, action);
}
