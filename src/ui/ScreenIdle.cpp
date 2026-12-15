#include "../i18n_ui.h"
#include "ScreenIdle.h"
#include "../UI.h"
#include "../AppState.h"
#include <stdio.h>
#include "../Scheduler.h"
#include "../RTClock.h"
#include "../History.h"
#include "../Storage.h"
#include "../WateringController.h"
#include "MenuBuilder.h"
#include <RTClib.h>

bool ScreenIdle::IdleSnapshot::operator==(const IdleSnapshot& o) const {
    return wateringActive  == o.wateringActive &&
           isWaiting       == o.isWaiting &&
           progress        == o.progress &&
           zoneIdx         == o.zoneIdx &&
           year            == o.year &&
           month           == o.month &&
           day             == o.day &&
           hour            == o.hour &&
           minute          == o.minute &&
           suspended       == o.suspended &&
           mode            == o.mode &&
           nextH           == o.nextH &&
           nextM           == o.nextM &&
           rtcValid        == o.rtcValid &&
           rtcPresent      == o.rtcPresent &&
           batteryLow      == o.batteryLow &&
           histReady       == o.histReady &&
           histCount       == o.histCount &&
           histRev         == o.histRev &&
           hasEnabledZones == o.hasEnabledZones &&
           skippedSlot     == o.skippedSlot &&
           skippedHour     == o.skippedHour &&
           skippedMin      == o.skippedMin &&
           nvsSaveErr      == o.nvsSaveErr &&
           clockRev        == o.clockRev &&
           customRefDay    == o.customRefDay;
}

ScreenIdle::IdleSnapshot ScreenIdle::_captureSnapshot() {
    IdleSnapshot s;
    s.wateringActive  = gState.watering.active;
    s.isWaiting       = gState.watering.is_waiting;
    s.progress        = s.wateringActive ? gState.watering.progress_pct : 0;
    s.zoneIdx         = s.wateringActive ? gState.watering.zone_idx : 0;
    s.year            = gState.now.year;
    s.month           = gState.now.month;
    s.day             = gState.now.day;
    s.hour            = gState.now.hour;
    s.minute          = gState.now.min;
    s.suspended       = gState.suspended;
    s.mode            = gState.mode;
    s.nextH           = gState.next_hour;
    s.nextM           = gState.next_min;
    s.rtcValid        = gState.rtc_valid;
    s.rtcPresent      = rtclock.isPresent();
    s.batteryLow      = rtclock.isBatteryLow();
    s.histReady       = history.isReady();
    s.histCount       = history.entryCount();
    s.histRev         = history.revision();
    s.hasEnabledZones = Scheduler::hasEnabledZones();
    s.skippedSlot     = scheduler.hasSkippedSlot();
    s.skippedHour     = s.skippedSlot ? scheduler.skippedHour() : 0;
    s.skippedMin      = s.skippedSlot ? scheduler.skippedMin() : 0;
    s.nvsSaveErr      = storage.hasPersistentSaveError() || wateringCtrl.hasPersistentRecoveryClearError();
    s.clockRev        = rtclock.revision();
    s.customRefDay    = gState.custom_ref_day;
    return s;
}

void ScreenIdle::onEnter(UI& ui) {
    _hasSnapshot = false;
    render(ui);
}

void ScreenIdle::handleRotation(UI& /*ui*/, int8_t /*dir*/) {
    // Rotation doesn't do anything on idle
}

void ScreenIdle::handleClick(UI& ui) {
    ui.goMenu(MenuID::MAIN);
}

void ScreenIdle::update(UI& ui) {
    const IdleSnapshot cur = _captureSnapshot();
    if (!_hasSnapshot || !(cur == _last)) {
        render(ui);
    }
}

void ScreenIdle::render(UI& ui) {
    fullRender(ui);
}

void ScreenIdle::fullRender(UI& ui) {
    _last = _captureSnapshot();
    _hasSnapshot = true;

    char b0[LCD_COLS+1], b1[LCD_COLS+1], b2[LCD_COLS+1], b3[LCD_COLS+1];

    if (_last.rtcValid) {
        char tstr[8];
        snprintf(tstr, sizeof(tstr), "%02d:%02d", _last.hour, _last.minute);
        ui.getDisplay().cx(b0, tstr);
    } else {
        ui.getDisplay().cx(b0, "--:--");
    }

    if (_last.wateringActive) {
        uint8_t zi = _last.zoneIdx;
        char zrow[LCD_COLS+1], pb[LCD_COLS+1];
        if (zi >= NUM_ZONES) {
            snprintf(zrow, sizeof(zrow), TXT_IDLE_ERR_ZONE, zi + 1);
        } else {
            snprintf(zrow, sizeof(zrow), "Z%d %s", zi + 1, gState.zones[zi].name);
        }
        ui.getDisplay().pbar(pb, _last.progress);
        const char* statusLine = _last.isWaiting ? TXT_IDLE_WAITING : TXT_IDLE_WATERING;
        ui.getDisplay().setRows(b0, statusLine, zrow, pb);
    } else {
        const char* warnLine = "";
        if (_last.batteryLow) {
            warnLine = ui.getDisplay().cx(b1, TXT_IDLE_RTC_BAT);
        } else if (!_last.rtcPresent) {
            warnLine = ui.getDisplay().cx(b1, TXT_IDLE_RTC_MISSING);
        } else if (_last.nvsSaveErr) {
            warnLine = ui.getDisplay().cx(b1, TXT_IDLE_NVS_ERR);
        } else if (_last.skippedSlot) {
            char sstr[LCD_COLS + 1];
            snprintf(sstr, sizeof(sstr), TXT_IDLE_SKIPPED_FMT,
                     (int)_last.skippedHour, (int)_last.skippedMin);
            warnLine = ui.getDisplay().cx(b1, sstr);
        }

        const char* lastLine = "";
        if (!_last.histReady) {
            lastLine = ui.getDisplay().cx(b2, TXT_IDLE_HIST_ERR);
        } else {
            HistoryEntry lastEntry = {};
            if (history.readLast(1, &lastEntry) == 1) {
                char lstr[LCD_COLS + 1];
                snprintf(lstr, sizeof(lstr), TXT_IDLE_LAST_FMT,
                         (int)lastEntry.day, MenuBuilder::monthAbbrev(lastEntry.month),
                         (int)lastEntry.hour, (int)lastEntry.min);
                lastLine = ui.getDisplay().cx(b2, lstr);
            }
        }

        if (!_last.rtcValid) {
            ui.getDisplay().setRows(b0, warnLine, lastLine, ui.getDisplay().cx(b3, TXT_IDLE_SET_TIME));
        } else if (_last.mode == AppMode::DESATIVADO) {
            ui.getDisplay().setRows(b0, warnLine, lastLine, ui.getDisplay().cx(b3, TXT_IDLE_DISABLED));
        } else if (_last.suspended) {
            ui.getDisplay().setRows(b0, warnLine, lastLine, ui.getDisplay().cx(b3, TXT_IDLE_SUSPENDED));
        } else if (!_last.hasEnabledZones) {
            ui.getDisplay().setRows(b0, warnLine, lastLine, ui.getDisplay().cx(b3, TXT_NO_ACTIVE_ZONES));
        } else {
            char nxstr[LCD_COLS+1];
            uint32_t nextDay1970 = 0;
            uint8_t h = 0, m = 0;
            if (scheduler.computeNext(gState.mode, gState.now, h, m, &nextDay1970, false)) {
                uint32_t currentDay1970 = RTClock::localDay1970(gState.now.year, gState.now.month, gState.now.day);
                char dateBuf[10];
                const char* dayStr = "";
                if (nextDay1970 == currentDay1970) {
                    dayStr = TXT_TODAY;
                } else if (nextDay1970 == currentDay1970 + 1) {
                    dayStr = TXT_TOMORROW;
                } else if (nextDay1970 > currentDay1970 && (nextDay1970 - currentDay1970) < 7UL) {
                    static const char* kUiDowNames[] = {TXT_DOW_SUN, TXT_DOW_MON, TXT_DOW_TUE, TXT_DOW_WED, TXT_DOW_THU, TXT_DOW_FRI, TXT_DOW_SAT};
                    uint8_t dow = (nextDay1970 + 4) % 7;
                    dayStr = kUiDowNames[dow];
                } else {
                    DateTime nextDt(nextDay1970 * 86400UL);
                    snprintf(dateBuf, sizeof(dateBuf), "%02d%s",
                             (int)nextDt.day(), MenuBuilder::monthAbbrev(nextDt.month()));
                    dayStr = dateBuf;
                }
                snprintf(nxstr, sizeof(nxstr), TXT_NEXT_DAY_TIME, dayStr, h, m);
            } else {
                snprintf(nxstr, sizeof(nxstr), TXT_NEXT_NONE);
            }
            ui.getDisplay().setRows(b0, warnLine, lastLine, ui.getDisplay().cx(b3, nxstr));
        }
    }
}
