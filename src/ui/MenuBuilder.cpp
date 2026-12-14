#include "../i18n_ui.h"
#include "MenuBuilder.h"
#include "../AppState.h"
#include "../History.h"
#include <string.h>
#include <stdio.h>

uint32_t MenuBuilder::historyEntryKey(const HistoryEntry& e) {
    uint32_t h = 2166136261UL;
    auto mix = [&](uint8_t b) {
        h ^= b;
        h *= 16777619UL;
    };
    mix((uint8_t)(e.year & 0xFFU));
    mix((uint8_t)((e.year >> 8) & 0xFFU));
    mix((e.month <= 12) ? e.month : 0);
    mix(e.day);
    mix(e.hour);
    mix(e.min);
    mix((uint8_t)e.trigger);
    for (uint8_t z = 0; z < NUM_ZONES; z++) {
        mix(e.zone_dur[z]);
    }
    return (h != 0) ? h : 1UL;
}

void MenuBuilder::_addItem(MenuItem* items, uint8_t& count, const char* label, const MenuAction& action) {
    if (!items || count >= MAX_ITEMS) return;
    MenuItem& it = items[count++];
    if (!label) label = "";
    strncpy(it.label, label, sizeof(it.label) - 1);
    it.label[sizeof(it.label) - 1] = '\0';
    it.action = action;
}

void MenuBuilder::_addCustomItems(MenuItem* items, uint8_t& count) {
    char lbuf[32];
    const ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    if (cs.interval_days == 1) {
        snprintf(lbuf, sizeof(lbuf), "%s", TXT_MB_FREQ_1_DAY);
    } else {
        snprintf(lbuf, sizeof(lbuf), TXT_MB_FREQ_DAYS, cs.interval_days);
    }
    _addItem(items, count, lbuf, MenuAction::durPick(DurContext::FREQ_DAYS));
    snprintf(lbuf, sizeof(lbuf), TXT_MB_CYCLES, cs.slot_count);
    _addItem(items, count, lbuf, MenuAction::durPick(DurContext::NUM_CYCLES));
    uint8_t slotCount = (cs.slot_count <= MAX_SLOTS_PER_MODE) ? cs.slot_count : MAX_SLOTS_PER_MODE;
    for (uint8_t i = 0; i < slotCount; i++) {
        snprintf(lbuf, sizeof(lbuf), TXT_MB_CYCLE_TIME, (int)(i + 1), cs.slots[i].hour, cs.slots[i].minute);
        _addItem(items, count, lbuf, MenuAction::timeEditCycle(i));
    }
}

void MenuBuilder::_addZoneCfgItems(MenuItem* items, uint8_t& count) {
    char lbuf[32];
    for (uint8_t i = 0; i < NUM_ZONES; i++) {
        const Zone& z = gState.zones[i];
        if (z.enabled && z.duration_min > 0) {
            snprintf(lbuf, sizeof(lbuf), TXT_MB_ZONE_ON, z.duration_min, (int)(i + 1), z.name);
        } else {
            snprintf(lbuf, sizeof(lbuf), TXT_MB_ZONE_OFF, (int)(i + 1), z.name);
        }
        _addItem(items, count, lbuf, MenuAction::cfgZone(i));
    }
}

void MenuBuilder::_buildHistoryMenu(MenuItem* items, uint8_t& count) {
    static_assert(NUM_ZONES == 4, "History display hardcodes 4 zones");
    HistoryEntry entries[HISTORY_DISPLAY] = {};
    uint8_t n = history.readLast(HISTORY_DISPLAY, entries);
    char lbuf[32];

    if (n == 0) {
        _addItem(items, count, TXT_NO_RECORDS, MenuAction::none());
    } else {
        for (int8_t i = (int8_t)n - 1; i >= 0; i--) {
            const HistoryEntry& e = entries[i];
            uint8_t m = (e.month <= 12) ? e.month : 0;
            snprintf(lbuf, sizeof(lbuf), "%02d%s %02d:%02d %s",
                     e.day, monthAbbrev(m), e.hour, e.min,
                     e.trigger == WaterTrigger::AUTO ? TXT_HIST_TRIG_AUTO :
                     (e.trigger == WaterTrigger::CUSTOM ? TXT_HIST_TRIG_CUSTOM : TXT_HIST_TRIG_MANUAL));
            const uint32_t key = historyEntryKey(e);
            _addItem(items, count, lbuf, MenuAction::showHistory((uint8_t)i, key));
        }
    }
    _addItem(items, count, TXT_BACK, MenuAction::goMenu(MenuID::DEF));
}

void MenuBuilder::_buildAdvancedMenu(MenuItem* items, uint8_t& count) {
    char lbuf[32];
    _addItem(items, count, gState.auto_dst ? TXT_TZ_AUTO : TXT_TZ_FIXED, MenuAction::toggleDst());
    const char* blLabel;
    switch (gState.backlight_timeout_ms) {
        case 30000UL:                 blLabel = TXT_BL_30S; break;
        case 60000UL:                 blLabel = TXT_BL_1M; break;
        case 120000UL:                blLabel = TXT_BL_2M; break;
        case 300000UL:                blLabel = TXT_BL_5M; break;
        case BACKLIGHT_TIMEOUT_NEVER: blLabel = TXT_BL_ALWAYS; break;
        default:
            if (gState.backlight_timeout_ms >= 60000UL &&
                (gState.backlight_timeout_ms % 60000UL) == 0UL) {
                snprintf(lbuf, sizeof(lbuf), TXT_BL_MIN_FMT,
                         (unsigned long)(gState.backlight_timeout_ms / 60000UL));
                blLabel = lbuf;
            } else if (gState.backlight_timeout_ms >= 1000UL) {
                snprintf(lbuf, sizeof(lbuf), TXT_BL_SEC_FMT,
                         (unsigned long)(gState.backlight_timeout_ms / 1000UL));
                blLabel = lbuf;
            } else {
                blLabel = TXT_BL_2M;
            }
            break;
    }
    _addItem(items, count, blLabel, MenuAction::goMenu(MenuID::BLSEL));
    _addItem(items, count, TXT_FIRMWARE_VER, MenuAction::showFirmware());
    _addItem(items, count, TXT_FACTORY_RESET, MenuAction::confirmReset());
    _addItem(items, count, TXT_BACK, MenuAction::goMenu(MenuID::DEF));
}

void MenuBuilder::_buildTestsMenu(MenuItem* items, uint8_t& count) {
    char lbuf[32];
    snprintf(lbuf, sizeof(lbuf), TXT_TEST_ALL_FMT, (int)ZONE_TEST_DURATION_S);
    _addItem(items, count, lbuf, MenuAction::confirmTestAll());
    for (uint8_t i = 0; i < NUM_ZONES; i++) {
        snprintf(lbuf, sizeof(lbuf), TXT_TEST_ZONE_ITEM_FMT,
                 (int)(i + 1), gState.zones[i].name, (int)ZONE_TEST_DURATION_S);
        _addItem(items, count, lbuf, MenuAction::confirmTestZone(i));
    }
    _addItem(items, count, TXT_BACK, MenuAction::goMenu(MenuID::DEF));
}

void MenuBuilder::_buildBacklightMenu(MenuItem* items, uint8_t& count) {
    char lbuf[32];
    auto blmc = [&](uint32_t ms) -> const char* {
        return (gState.backlight_timeout_ms == ms) ? "[*]" : "[ ]";
    };
    snprintf(lbuf, sizeof(lbuf), TXT_MB_BL_30S, blmc(30000UL));
    _addItem(items, count, lbuf, MenuAction::setBacklight(30000UL));
    snprintf(lbuf, sizeof(lbuf), TXT_MB_BL_1M, blmc(60000UL));
    _addItem(items, count, lbuf, MenuAction::setBacklight(60000UL));
    snprintf(lbuf, sizeof(lbuf), TXT_MB_BL_2M, blmc(120000UL));
    _addItem(items, count, lbuf, MenuAction::setBacklight(120000UL));
    snprintf(lbuf, sizeof(lbuf), TXT_MB_BL_5M, blmc(300000UL));
    _addItem(items, count, lbuf, MenuAction::setBacklight(300000UL));
    snprintf(lbuf, sizeof(lbuf), TXT_MB_BL_ALWAYS, blmc(BACKLIGHT_TIMEOUT_NEVER));
    _addItem(items, count, lbuf, MenuAction::setBacklight(BACKLIGHT_TIMEOUT_NEVER));
    _addItem(items, count, TXT_BACK, MenuAction::goMenu(MenuID::DEF_AVANCADO));
}

void MenuBuilder::build(MenuID mid, MenuItem* items, uint8_t& itemCount) {
    itemCount = 0;
    auto add = [&](const char* label, const MenuAction& action) {
        _addItem(items, itemCount, label, action);
    };
    auto mc = [&](uint8_t i) -> const char* {
        return ((uint8_t)gState.mode == i) ? "[*]" : "[ ]";
    };
    char lbuf[32];

    switch (mid) {
    case MenuID::MAIN:
        if (gState.watering.active) add(TXT_STOP_WATERING, MenuAction::stopNow());
        add(TXT_MANUAL_WATERING, MenuAction::goMenu(MenuID::MANUAL));
        add(TXT_PROG,            MenuAction::goMenu(MenuID::PROG));
        add(TXT_MB_SETTINGS,     MenuAction::goMenu(MenuID::DEF));
        add(TXT_BACK,            MenuAction::goIdle());
        break;

    case MenuID::MANUAL:
        add(TXT_MB_GEN_WATERING, MenuAction::confirmGeneral());
        add(TXT_CUSTOM,          MenuAction::goMenu(MenuID::CUSTOM_ZONAS));
        add(TXT_BACK,            MenuAction::goMenu(MenuID::MAIN));
        break;

    case MenuID::PROG:
        add(TXT_MB_VIEW_SCHED,  MenuAction::showSchedule());
        add(TXT_MENU_CHANGE_MODE, MenuAction::goMenu(MenuID::MODOS));
        if (gState.mode == AppMode::PERSONALIZADO) {
            add(TXT_MENU_CUSTOMIZE, MenuAction::goMenu(MenuID::CFG_CUSTOM));
        }
        add(TXT_CONFIG_ZONES, MenuAction::goMenu(MenuID::CFG_ZONAS));
        if (gState.suspended) {
            add(TXT_MB_RESUME, MenuAction::cancelSusp());
        } else if (gState.mode != AppMode::DESATIVADO) {
            add(TXT_MB_SUSPEND, MenuAction::durPick(DurContext::SUSPEND));
        }
        add(TXT_BACK, MenuAction::goMenu(MenuID::MAIN));
        break;

    case MenuID::CFG_CUSTOM:
        _addCustomItems(items, itemCount);
        add(TXT_FINISH_BACK, MenuAction::goMenu(MenuID::PROG));
        break;

    case MenuID::SETUP_CUSTOM:
        _addCustomItems(items, itemCount);
        add(TXT_MB_ADVANCE, MenuAction::setupAdvance());
        add(TXT_BACK,       MenuAction::setupBack());
        break;

    case MenuID::MODOS:
        snprintf(lbuf, sizeof(lbuf), TXT_MB_INTENSE,  mc(0)); add(lbuf, MenuAction::selectMode(0));
        snprintf(lbuf, sizeof(lbuf), TXT_MB_MEDIUM,   mc(1)); add(lbuf, MenuAction::selectMode(1));
        snprintf(lbuf, sizeof(lbuf), TXT_MB_WEAK,     mc(2)); add(lbuf, MenuAction::selectMode(2));
        snprintf(lbuf, sizeof(lbuf), TXT_MB_DISABLED, mc(3)); add(lbuf, MenuAction::selectMode(3));
        snprintf(lbuf, sizeof(lbuf), TXT_MB_CUSTOM,   mc(4)); add(lbuf, MenuAction::selectMode(4));
        add(TXT_BACK, MenuAction::goMenu(MenuID::PROG));
        break;

    case MenuID::CFG_ZONAS:
        _addZoneCfgItems(items, itemCount);
        add(TXT_BACK, MenuAction::goMenu(MenuID::PROG));
        break;

    case MenuID::CUSTOM_ZONAS:
        for (uint8_t i = 0; i < NUM_ZONES; i++) {
            snprintf(lbuf, sizeof(lbuf), TXT_MB_ZONE_CUSTOM,
                     gState.custom_sel[i] ? "[X]" : "[ ]",
                     (int)(i + 1), gState.zones[i].name);
            add(lbuf, MenuAction::toggleCustomZone(i));
        }
        add(TXT_SET_DURATION, MenuAction::durPick(DurContext::CUSTOM_RUN));
        add(TXT_BACK,         MenuAction::goMenu(MenuID::MANUAL));
        break;

    case MenuID::HISTORICO:
        _buildHistoryMenu(items, itemCount);
        break;

    case MenuID::DEF:
        add(TXT_TEST_ZONES,        MenuAction::goMenu(MenuID::TESTES));
        add(TXT_HISTORY,           MenuAction::goMenu(MenuID::HISTORICO));
        add(TXT_DATETIME,          MenuAction::dateEditRtc());
        add(TXT_ADVANCED_SETTINGS, MenuAction::goMenu(MenuID::DEF_AVANCADO));
        add(TXT_BACK,              MenuAction::goMenu(MenuID::MAIN));
        break;

    case MenuID::DEF_AVANCADO:
        _buildAdvancedMenu(items, itemCount);
        break;

    case MenuID::TESTES:
        _buildTestsMenu(items, itemCount);
        break;

    case MenuID::SETUP_MODE:
        add(TXT_INTENSE,  MenuAction::selectMode(0));
        add(TXT_MEDIUM,   MenuAction::selectMode(1));
        add(TXT_WEAK,     MenuAction::selectMode(2));
        add(TXT_DISABLED, MenuAction::selectMode(3));
        add(TXT_CUSTOM,   MenuAction::selectMode(4));
        add(TXT_SKIP,     MenuAction::setupAdvance());
        add(TXT_BACK,     MenuAction::setupBack());
        break;

    case MenuID::SETUP_ZONES:
        _addZoneCfgItems(items, itemCount);
        add(TXT_FINISH, MenuAction::setupAdvance());
        add(TXT_BACK,   MenuAction::setupBack());
        break;

    case MenuID::BLSEL:
        _buildBacklightMenu(items, itemCount);
        break;

    default:
        add(TXT_BACK, MenuAction::goMenu(MenuID::MAIN));
        break;
    }
}

const char* MenuBuilder::modeName(uint8_t m) {
    switch ((AppMode)m) {
        case AppMode::INTENSO:       return TXT_INTENSE;
        case AppMode::MEDIO:         return TXT_MEDIUM;
        case AppMode::FRACO:         return TXT_WEAK;
        case AppMode::DESATIVADO:    return TXT_DISABLED;
        case AppMode::PERSONALIZADO: return TXT_CUSTOM;
        default:                     return "?";
    }
}

const char* MenuBuilder::monthAbbrev(uint8_t month) {
    static const char* const MON[13] = {
        "", TXT_MONTH_JAN, TXT_MONTH_FEB, TXT_MONTH_MAR, TXT_MONTH_APR, TXT_MONTH_MAY, TXT_MONTH_JUN,
        TXT_MONTH_JUL, TXT_MONTH_AUG, TXT_MONTH_SEP, TXT_MONTH_OCT, TXT_MONTH_NOV, TXT_MONTH_DEC
    };
    return (month >= 1 && month <= 12) ? MON[month] : MON[0];
}

void MenuBuilder::modeHours(uint8_t m, char* dest, size_t maxLen) {
    if (!dest || maxLen == 0) return;
    if (m >= (uint8_t)AppMode::_COUNT) {
        snprintf(dest, maxLen, "?");
        return;
    }
    const ModeSchedule& sched = MODE_SCHEDULES[m];

    if (sched.slot_count == 0) {
        snprintf(dest, maxLen, "---");
        return;
    }

    size_t pos = 0;
    uint8_t slotCount = (sched.slot_count <= MAX_SLOTS_PER_MODE) ? sched.slot_count : MAX_SLOTS_PER_MODE;
    for (uint8_t i = 0; i < slotCount && pos < maxLen - 1; i++) {
        if (i > 0) {
            int n = snprintf(dest + pos, maxLen - pos, "+");
            if (n > 0) pos += ((size_t)n < maxLen - pos) ? n : (maxLen - pos - 1);
        }
        if (pos < maxLen - 1) {
            int n = snprintf(dest + pos, maxLen - pos, "%02d:%02d", 
                             sched.slots[i].hour, sched.slots[i].minute);
            if (n > 0) pos += ((size_t)n < maxLen - pos) ? n : (maxLen - pos - 1);
        }
    }
}
