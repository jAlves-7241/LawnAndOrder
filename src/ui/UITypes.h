#pragma once
#include <stdint.h>

// ─────────────────────────────────────────────────────────
// MenuID
// ─────────────────────────────────────────────────────────
enum class MenuID : uint8_t {
    MAIN,
    MANUAL,
    PROG,
    MODOS,
    CFG_ZONAS,
    CUSTOM_ZONAS,
    CFG_CUSTOM,
    HISTORICO,
    DEF,
    DEF_AVANCADO,
    TESTES,
    BLSEL,    // backlight timeout selector
    SETUP_MODE,   
    SETUP_ZONES,  
    SETUP_CUSTOM, 
    _COUNT
};

// ─────────────────────────────────────────────────────────
// DurContext
// ─────────────────────────────────────────────────────────
enum class DurContext : uint8_t {
    CUSTOM_RUN,  // writes gState.custom_dur_min → confirm screen
    CFG_ZONE,    // writes gState.zones[zoneIdx].duration_min → CFG_ZONAS
    SUSPEND,     // writes gState.suspended_until → IDLE
    FREQ_DAYS,   // writes cs.interval_days (1-14)
    NUM_CYCLES,  // writes cs.slot_count (1-4)
};

// ─────────────────────────────────────────────────────────
// TimeEditContext
// ─────────────────────────────────────────────────────────
enum class TimeEditContext : uint8_t {
    RTC,
    CUSTOM_CYCLE, // edits cs.slots[_teCycleIdx]
};

// ─────────────────────────────────────────────────────────
// SetupStep
// ─────────────────────────────────────────────────────────
enum class SetupStep : uint8_t {
    WELCOME,       // ecrã inicial
    DATE_TIME,     // acertar data/hora
    MODE_SELECT,   // escolher modo de rega
    CUSTOM_CONFIG, // personalizar modo (se aplicavel)
    ZONE_CONFIG,   // configurar zonas
    COMPLETE,      // ecrã final
};

// ─────────────────────────────────────────────────────────
// Typed UI Menu Actions
// ─────────────────────────────────────────────────────────
enum class ActionKind : uint8_t {
    NONE = 0,
    GO_IDLE,
    GO_MENU,
    SELECT_MODE,
    CFG_ZONE,
    TOGGLE_CUSTOM_ZONE,
    DUR_PICK,
    DATE_EDIT_RTC,
    TIME_EDIT_CYCLE,
    TOGGLE_DST,
    SET_BACKLIGHT,
    STOP_NOW,
    CANCEL_SUSP,
    SHOW_SCHEDULE,
    SHOW_FIRMWARE,
    SHOW_HISTORY,
    CONFIRM_GENERAL,
    CONFIRM_RESET,
    CONFIRM_TEST_ALL,
    CONFIRM_TEST_ZONE,
    SETUP_ADVANCE,
    SETUP_BACK,
};

struct MenuAction {
    ActionKind kind  = ActionKind::NONE;
    MenuID     menu  = MenuID::MAIN;
    uint8_t    param = 0;
    uint32_t   value = 0;

    bool operator==(const MenuAction& o) const {
        return kind == o.kind && menu == o.menu && param == o.param && value == o.value;
    }
    bool operator!=(const MenuAction& o) const { return !(*this == o); }
    explicit operator bool() const { return kind != ActionKind::NONE; }

    static MenuAction none() { return {}; }
    static MenuAction goIdle() { return { ActionKind::GO_IDLE, MenuID::MAIN, 0, 0 }; }
    static MenuAction goMenu(MenuID m) { return { ActionKind::GO_MENU, m, 0, 0 }; }
    static MenuAction selectMode(uint8_t m) { return { ActionKind::SELECT_MODE, MenuID::MAIN, m, 0 }; }
    static MenuAction cfgZone(uint8_t z) { return { ActionKind::CFG_ZONE, MenuID::MAIN, z, 0 }; }
    static MenuAction toggleCustomZone(uint8_t z) { return { ActionKind::TOGGLE_CUSTOM_ZONE, MenuID::MAIN, z, 0 }; }
    static MenuAction durPick(DurContext ctx) { return { ActionKind::DUR_PICK, MenuID::MAIN, (uint8_t)ctx, 0 }; }
    static MenuAction dateEditRtc() { return { ActionKind::DATE_EDIT_RTC, MenuID::MAIN, 0, 0 }; }
    static MenuAction timeEditCycle(uint8_t c) { return { ActionKind::TIME_EDIT_CYCLE, MenuID::MAIN, c, 0 }; }
    static MenuAction toggleDst() { return { ActionKind::TOGGLE_DST, MenuID::MAIN, 0, 0 }; }
    static MenuAction setBacklight(uint32_t ms) { return { ActionKind::SET_BACKLIGHT, MenuID::MAIN, 0, ms }; }
    static MenuAction stopNow() { return { ActionKind::STOP_NOW, MenuID::MAIN, 0, 0 }; }
    static MenuAction cancelSusp() { return { ActionKind::CANCEL_SUSP, MenuID::MAIN, 0, 0 }; }
    static MenuAction showSchedule() { return { ActionKind::SHOW_SCHEDULE, MenuID::MAIN, 0, 0 }; }
    static MenuAction showFirmware() { return { ActionKind::SHOW_FIRMWARE, MenuID::MAIN, 0, 0 }; }
    static MenuAction showHistory(uint8_t entryIdx, uint32_t key) {
        return { ActionKind::SHOW_HISTORY, MenuID::HISTORICO, entryIdx, key };
    }
    static MenuAction confirmGeneral() { return { ActionKind::CONFIRM_GENERAL, MenuID::MANUAL, 0, 0 }; }
    static MenuAction confirmReset() { return { ActionKind::CONFIRM_RESET, MenuID::DEF_AVANCADO, 0, 0 }; }
    static MenuAction confirmTestAll() { return { ActionKind::CONFIRM_TEST_ALL, MenuID::TESTES, 0, 0 }; }
    static MenuAction confirmTestZone(uint8_t z) { return { ActionKind::CONFIRM_TEST_ZONE, MenuID::TESTES, z, 0 }; }
    static MenuAction setupAdvance() { return { ActionKind::SETUP_ADVANCE, MenuID::MAIN, 0, 0 }; }
    static MenuAction setupBack() { return { ActionKind::SETUP_BACK, MenuID::MAIN, 0, 0 }; }
};

// ─────────────────────────────────────────────────────────
// Typed UI Confirmation Actions
// ─────────────────────────────────────────────────────────
enum class ConfirmKind : uint8_t {
    NONE = 0,
    RESET,
    SKIP_CLOCK,
    GENERAL,
    CUSTOM,
    TEST_ALL,
    TEST_ZONE,
};

struct ConfirmAction {
    ConfirmKind kind  = ConfirmKind::NONE;
    uint8_t     param = 0;

    bool operator==(const ConfirmAction& o) const {
        return kind == o.kind && param == o.param;
    }
    bool operator!=(const ConfirmAction& o) const { return !(*this == o); }
    explicit operator bool() const { return kind != ConfirmKind::NONE; }

    static ConfirmAction none() { return {}; }
    static ConfirmAction reset() { return { ConfirmKind::RESET, 0 }; }
    static ConfirmAction skipClock() { return { ConfirmKind::SKIP_CLOCK, 0 }; }
    static ConfirmAction general() { return { ConfirmKind::GENERAL, 0 }; }
    static ConfirmAction custom() { return { ConfirmKind::CUSTOM, 0 }; }
    static ConfirmAction testAll() { return { ConfirmKind::TEST_ALL, 0 }; }
    static ConfirmAction testZone(uint8_t z) { return { ConfirmKind::TEST_ZONE, z }; }
};
