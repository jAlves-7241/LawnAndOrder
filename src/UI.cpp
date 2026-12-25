#include "i18n.h"
#include "UI.h"
#include "WateringController.h"
#include "RTClock.h"
#include "Scheduler.h"
#include "Storage.h"
#include "History.h"
#include <string.h>
#include <stdio.h>
#include "log.h"

// Nota: extern wateringCtrl, rtclock, scheduler, storage, history
// já declarados nos respectivos headers (.h) incluídos acima.

#if LOG_LEVEL >= LVL_WARN
static const char* confirmKindName(ConfirmKind kind) {
    switch (kind) {
        case ConfirmKind::RESET:      return "reset";
        case ConfirmKind::SKIP_CLOCK: return "skip_clock";
        case ConfirmKind::GENERAL:    return "general";
        case ConfirmKind::CUSTOM:     return "custom";
        case ConfirmKind::TEST_ALL:   return "test_all";
        case ConfirmKind::TEST_ZONE:  return "test_zone";
        case ConfirmKind::NONE:
        default:                      return "none";
    }
}
#endif

// ─────────────────────────────────────────────────────────
// Constructor / begin
// ─────────────────────────────────────────────────────────
UI::UI(Display& disp, Encoder& enc)
    : _d(disp), _enc(enc),
      _currentScreen(nullptr),
      _inSetup(false), _setupStep(SetupStep::WELCOME),
      _configChanged(false), _prevWateringActive(false),
      _postWaterRecoverPending(false), _postWaterRecoverRetries(0),
      _lastActivity(0), _wateringEndedMs(0),
      _dateYear(2026), _dateMonth(1), _dateDay(1)
{
}

void UI::begin() {
    _lastActivity = millis();
    _prevWateringActive = gState.watering.active;
    _postWaterRecoverPending = false;
    _postWaterRecoverRetries = 0;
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
        if (_postWaterRecoverRetries > 0 && !_d.hasBusFault()) {
            _postWaterRecoverPending = false;
            _postWaterRecoverRetries = 0;
        }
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
        _postWaterRecoverRetries = 0;
        _wateringEndedMs = millis();
    } else if (gState.watering.active) {
        _postWaterRecoverPending = false;
        _postWaterRecoverRetries = 0;
    }
    _prevWateringActive = gState.watering.active;

    if (_currentScreen == &_screenIdle && !_inSetup && !gState.watering.active) {
        if (_postWaterRecoverPending && _postWaterRecoverRetries > 0 && !_d.hasBusFault()) {
            _postWaterRecoverPending = false;
            _postWaterRecoverRetries = 0;
        }
        const uint32_t postDelayMs = (_postWaterRecoverRetries == 0)
            ? POST_WATERING_LCD_RECOVER_MS : 10000UL;
        if (_postWaterRecoverPending && (millis() - _wateringEndedMs) >= postDelayMs) {
            const bool wasFault = _d.hasBusFault();
            const bool sleeping = !_d.isDisplayOn();
            if (!wasFault || sleeping || _postWaterRecoverRetries > 0) {
                if (_postWaterRecoverRetries > 0 || (wasFault && sleeping)) {
                    _d.recoverBusIfPossible(true, _d.isDisplayOn());
                } else {
                    _d.recover(true, _d.isDisplayOn());
                }
                if (!_d.hasBusFault()) {
                    _postWaterRecoverPending = false;
                    _postWaterRecoverRetries = 0;
                    LOG_D(TXT_LOG_TAG_LCD, TXT_LOG_LCD_EMI_RECOVER);
                } else if (sleeping &&
                           (_postWaterRecoverRetries == 0 ||
                            (_postWaterRecoverRetries == 1 && _d.wasRecoveryDeferred()))) {
                    // Transient EMI glitch while asleep: schedule delayed 10 s bus-recovery retry,
                    // plus one extra 10 s retry if the shared I2C throttle collided with RTClock.
                    _postWaterRecoverRetries++;
                    _wateringEndedMs = millis();
                } else {
                    _postWaterRecoverPending = false;
                    _postWaterRecoverRetries = 0;
                }
            } else {
                _postWaterRecoverPending = false;
                _postWaterRecoverRetries = 0;
            }
        } else if (_d.needsPeriodicRecover()) {
            _d.recover(true);
            if (!_d.hasBusFault()) {
                _postWaterRecoverPending = false;
                _postWaterRecoverRetries = 0;
            }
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
    gState.suspended = false;
    gState.suspended_until = 0;
    Scheduler::anchorCustomRefDayIfNeeded();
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

void UI::refreshZoneNames() {
    if (_currentScreen == &_screenMenu) {
        const MenuID mid = _screenMenu.currentMenu();
        if (mid == MenuID::CFG_ZONAS ||
            mid == MenuID::SETUP_ZONES ||
            mid == MenuID::CUSTOM_ZONAS ||
            mid == MenuID::TESTES) {
            goMenu(mid, true);
        }
    } else if (_currentScreen == &_screenConfirm) {
        _screenConfirm.refreshZoneName(*this);
    }
}

void UI::showWateringActiveInfo(MenuID backMenu) {
    _screenInfo.setup(TXT_ATTENTION, TXT_WATERING_ACTIVE, TXT_STOP_FIRST, "", backMenu);
    changeScreen(&_screenInfo);
}

bool UI::_confirmFactoryReset() {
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

bool UI::executeConfirmed(const ConfirmAction& action) {
    LOG_D(TXT_LOG_TAG_UI, TXT_LOG_UI_CONFIRM_TAG, confirmKindName(action.kind));

    auto guardNotWatering = [&](MenuID backMenu) -> bool {
        if (gState.watering.active || wateringCtrl.isActive()) {
            LOG_W(TXT_LOG_TAG_WATER, TXT_LOG_START_ALREADY_ACTIVE);
            showWateringActiveInfo(backMenu);
            return false;
        }
        return true;
    };

    switch (action.kind) {
    case ConfirmKind::RESET:
        return _confirmFactoryReset();

    case ConfirmKind::SKIP_CLOCK:
        LOG_I(TXT_LOG_TAG_UI, TXT_LOG_UI_SKIP_CLOCK);
        scheduler.refreshNext();
        advanceSetup();
        return true;

    case ConfirmKind::GENERAL:
        if (!guardNotWatering(MenuID::MAIN)) return true;
        if (!Scheduler::hasEnabledZones()) {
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

    case ConfirmKind::CUSTOM:
        if (!guardNotWatering(MenuID::MAIN)) return true;
        if (!wateringCtrl.startCustom(gState.custom_sel, gState.custom_dur_min)) {
            _screenInfo.setup(TXT_ATTENTION, TXT_SELECT_AT_LEAST, TXT_ONE_ZONE, "", MenuID::CUSTOM_ZONAS);
            changeScreen(&_screenInfo);
            return true;
        }
        return false;

    case ConfirmKind::TEST_ALL:
        if (!guardNotWatering(MenuID::DEF)) return true;
        if (!wateringCtrl.startTest(-1)) {
            showWateringActiveInfo(MenuID::DEF);
            return true;
        }
        return false;

    case ConfirmKind::TEST_ZONE:
        if (action.param < NUM_ZONES) {
            if (!guardNotWatering(MenuID::DEF)) return true;
            if (!wateringCtrl.startTest((int8_t)action.param)) {
                showWateringActiveInfo(MenuID::DEF);
                return true;
            }
            return false;
        }
        break;

    case ConfirmKind::NONE:
    default:
        break;
    }

    LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, confirmKindName(action.kind));
    _screenInfo.setup(TXT_ERR_TITLE, TXT_UNKNOWN, "", "", MenuID::MAIN);
    changeScreen(&_screenInfo);
    return true;
}

void UI::_actSelectMode(uint8_t modeIdx) {
    if (modeIdx >= (uint8_t)AppMode::_COUNT) {
        LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, "sel");
        return;
    }
    const AppMode newMode = (AppMode)modeIdx;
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
    if (!_inSetup && gState.setup_done) {
        Scheduler::anchorCustomRefDayIfNeeded();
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
}

void UI::_actDurPick(DurContext ctx) {
    switch (ctx) {
    case DurContext::CUSTOM_RUN: {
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
        break;
    }
    case DurContext::SUSPEND:
        if (gState.mode == AppMode::DESATIVADO) {
            goMenu(MenuID::PROG);
            return;
        }
        _screenDurPick.setup(SUSPEND_DEFAULT_DAYS, DurContext::SUSPEND, 0, MenuID::PROG);
        break;
    case DurContext::FREQ_DAYS: {
        ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
        _screenDurPick.setup(cs.interval_days, DurContext::FREQ_DAYS, 0, _inSetup ? MenuID::SETUP_CUSTOM : MenuID::CFG_CUSTOM);
        break;
    }
    case DurContext::NUM_CYCLES: {
        ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
        _screenDurPick.setup(cs.slot_count, DurContext::NUM_CYCLES, 0, _inSetup ? MenuID::SETUP_CUSTOM : MenuID::CFG_CUSTOM);
        break;
    }
    default:
        return; // unsupported context — don't enter uninitialized screen
    }
    changeScreen(&_screenDurPick);
}

void UI::_actBacklight(uint32_t ms) {
    if (ms != BACKLIGHT_TIMEOUT_NEVER &&
        (ms < BACKLIGHT_TIMEOUT_MIN_MS || ms > BACKLIGHT_TIMEOUT_MAX_MS)) {
        LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, "bl");
        return;
    }
    if (gState.backlight_timeout_ms != ms) {
        gState.backlight_timeout_ms = ms;
        if (gState.backlight_timeout_ms == BACKLIGHT_TIMEOUT_NEVER) {
            LOG_I(TXT_LOG_TAG_UI, TXT_LOG_UI_BL_NEVER);
        } else {
            LOG_I(TXT_LOG_TAG_UI, TXT_LOG_UI_BL_SEC,
                  (unsigned long)(gState.backlight_timeout_ms / 1000UL));
        }
        flagConfigChanged();
    }
    _d.displayOn();
    _d.backlightOn();
    _lastActivity = millis();
    goMenu(MenuID::DEF_AVANCADO);
}

void UI::_actCancelSuspension() {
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
}

void UI::_actShowSchedule() {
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
            snprintf(l2, sizeof(l2), "H:%02d:%02d %02d:%02d %02d:%02d",
                     (int)(cs.slots[0].hour % 24U), (int)(cs.slots[0].minute % 60U),
                     (int)(cs.slots[1].hour % 24U), (int)(cs.slots[1].minute % 60U),
                     (int)(cs.slots[2].hour % 24U), (int)(cs.slots[2].minute % 60U));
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
}

void UI::_actShowHistory(uint8_t entryIdx, uint32_t expectedKey) {
    static_assert(NUM_ZONES == 4, "History detail hardcodes 4 zones");
    HistoryEntry entries[HISTORY_DISPLAY] = {};
    uint8_t n = history.readLast(HISTORY_DISPLAY, entries);
    int8_t matchedIdx = -1;
    if (entryIdx < n &&
        (expectedKey == 0 || MenuBuilder::historyEntryKey(entries[entryIdx]) == expectedKey)) {
        matchedIdx = (int8_t)entryIdx;
    } else if (expectedKey != 0) {
        for (int8_t i = (int8_t)n - 1; i >= 0; i--) {
            if (MenuBuilder::historyEntryKey(entries[i]) == expectedKey) {
                matchedIdx = i;
                break;
            }
        }
    }
    if (matchedIdx < 0) {
        goMenu(MenuID::HISTORICO);
        return;
    }
    const HistoryEntry& e = entries[matchedIdx];
    uint8_t m = (e.month <= 12) ? e.month : 0;
    char hdr[LCD_COLS + 1], l1[24], l2[24];
    snprintf(hdr, sizeof(hdr), "%02d/%02d %02d:%02d", e.day, m, e.hour, e.min);
    snprintf(l1, sizeof(l1), TXT_MB_Z1_Z2, e.zone_dur[0], e.zone_dur[1]);
    snprintf(l2, sizeof(l2), TXT_MB_Z3_Z4, e.zone_dur[2], e.zone_dur[3]);
    _screenInfo.setup(hdr, l1, l2, " ", MenuID::HISTORICO);
    changeScreen(&_screenInfo);
}

void UI::_actConfirmTestZone(uint8_t zoneIdx) {
    if (zoneIdx >= NUM_ZONES) {
        LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, "test_zone");
        return;
    }
    char l1[32], l2[32];
    snprintf(l1, sizeof(l1), TXT_CONFIRM_TEST_ZONE_L1, (int)(zoneIdx + 1), gState.zones[zoneIdx].name);
    snprintf(l2, sizeof(l2), TXT_CONFIRM_TEST_ZONE_L2, (int)ZONE_TEST_DURATION_S);
    _screenConfirm.setup(l1, l2, MenuID::TESTES, ConfirmAction::testZone(zoneIdx));
    changeScreen(&_screenConfirm);
}

void UI::_actSetupBack() {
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
}

void UI::dispatchAction(const MenuAction& action) {
    switch (action.kind) {
    case ActionKind::NONE:
        return;
    case ActionKind::GO_IDLE:
        goIdle();
        return;
    case ActionKind::GO_MENU:
        goMenu(action.menu);
        return;
    case ActionKind::SELECT_MODE:
        _actSelectMode(action.param);
        return;
    case ActionKind::CFG_ZONE:
        if (action.param < NUM_ZONES) {
            _screenDurPick.setup(gState.zones[action.param].duration_min, DurContext::CFG_ZONE,
                                 action.param, _inSetup ? MenuID::SETUP_ZONES : MenuID::CFG_ZONAS);
            changeScreen(&_screenDurPick);
        } else {
            LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, "cfgz");
        }
        return;
    case ActionKind::TOGGLE_CUSTOM_ZONE:
        if (action.param < NUM_ZONES) {
            gState.custom_sel[action.param] = !gState.custom_sel[action.param];
            goMenu(MenuID::CUSTOM_ZONAS, true);
        } else {
            LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, "cz");
        }
        return;
    case ActionKind::DUR_PICK:
        _actDurPick((DurContext)action.param);
        return;
    case ActionKind::DATE_EDIT_RTC:
        if (!_inSetup && (gState.watering.active || wateringCtrl.isActive())) {
            showWateringActiveInfo(MenuID::DEF);
            return;
        }
        if (!_inSetup && !rtclock.isPresent() && !rtclock.probe()) {
            LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_NOT_FOUND);
            _screenInfo.setup(TXT_ERR_NO_RTC, TXT_MODULE_NOT, TXT_FOUND, "", MenuID::DEF);
            changeScreen(&_screenInfo);
            return;
        }
        _screenDateEdit.setup(MenuID::DEF);
        changeScreen(&_screenDateEdit);
        return;
    case ActionKind::TIME_EDIT_CYCLE:
        if (action.param < MAX_SLOTS_PER_MODE) {
            _screenTimeEdit.setup(TimeEditContext::CUSTOM_CYCLE, action.param,
                                  _inSetup ? MenuID::SETUP_CUSTOM : MenuID::CFG_CUSTOM);
            changeScreen(&_screenTimeEdit);
        } else {
            LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, "time_edit");
        }
        return;
    case ActionKind::TOGGLE_DST:
        if (gState.watering.active || wateringCtrl.isActive()) {
            showWateringActiveInfo(MenuID::DEF_AVANCADO);
            return;
        }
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
    case ActionKind::SET_BACKLIGHT:
        _actBacklight(action.value);
        return;
    case ActionKind::STOP_NOW:
        wateringCtrl.stop(); // no-op if already inactive
        _screenDone.setup(TXT_WATERING_STOPPED, "", MenuID::MAIN);
        changeScreen(&_screenDone);
        return;
    case ActionKind::CANCEL_SUSP:
        _actCancelSuspension();
        return;
    case ActionKind::SHOW_SCHEDULE:
        _actShowSchedule();
        return;
    case ActionKind::SHOW_FIRMWARE:
        _screenInfo.setup("FIRMWARE", FW_VERSION, FW_BUILD_DATE, "ESP32", MenuID::DEF_AVANCADO);
        changeScreen(&_screenInfo);
        return;
    case ActionKind::SHOW_HISTORY:
        _actShowHistory(action.param, action.value);
        return;
    case ActionKind::CONFIRM_GENERAL:
        _screenConfirm.setup(TXT_CONFIRM_GEN_L1, TXT_CONFIRM_GEN_L2, MenuID::MANUAL, ConfirmAction::general());
        changeScreen(&_screenConfirm);
        return;
    case ActionKind::CONFIRM_RESET:
        _screenConfirm.setup(TXT_CONFIRM_RESET_L1, TXT_CONFIRM_RESET_L2, MenuID::DEF_AVANCADO, ConfirmAction::reset());
        changeScreen(&_screenConfirm);
        return;
    case ActionKind::CONFIRM_TEST_ALL: {
        char l2[32];
        snprintf(l2, sizeof(l2), TXT_CONFIRM_TEST_ALL_L2, (int)ZONE_TEST_DURATION_S);
        _screenConfirm.setup(TXT_CONFIRM_TEST_ALL_L1, l2, MenuID::TESTES, ConfirmAction::testAll());
        changeScreen(&_screenConfirm);
        return;
    }
    case ActionKind::CONFIRM_TEST_ZONE:
        _actConfirmTestZone(action.param);
        return;
    case ActionKind::SETUP_ADVANCE:
        advanceSetup();
        return;
    case ActionKind::SETUP_BACK:
        _actSetupBack();
        return;
    }

    LOG_W(TXT_LOG_TAG_UI, TXT_LOG_UI_UNKNOWN_ACTION, "unknown");
}
