#include "i18n_serial.h"
#include "AppState.h"
#include <Arduino.h>
#include <esp_timer.h>
#if !defined(UNIT_TEST) && __has_include(<esp_system.h>)
  #include <esp_system.h>
#endif
#include <stdio.h>
#include <string.h>
#include "log.h"

// Compile-time invariants for user-customizable config.h parameters
static_assert(NUM_ZONES == 4, "NUM_ZONES must remain 4 (NVS v6 schema, CSV, and 20x4 UI)");
static_assert(MAX_SLOTS_PER_MODE == 4, "MAX_SLOTS_PER_MODE must remain 4 (NVS v6 schema and UI)");
static_assert((RELAY_ON == LOW && RELAY_OFF == HIGH) ||
              (RELAY_ON == HIGH && RELAY_OFF == LOW),
              "RELAY_ON and RELAY_OFF must be opposite binary logic levels (LOW/HIGH)");
static_assert(ZONE_NAME_MAX_LEN >= 1 && ZONE_NAME_BUF_SIZE == ZONE_NAME_MAX_LEN + 1,
              "ZONE_NAME_BUF_SIZE must equal ZONE_NAME_MAX_LEN + 1");
static_assert(sizeof(ZONE1_NAME) > 1 && sizeof(ZONE1_NAME) <= ZONE_NAME_BUF_SIZE &&
              sizeof(ZONE2_NAME) > 1 && sizeof(ZONE2_NAME) <= ZONE_NAME_BUF_SIZE &&
              sizeof(ZONE3_NAME) > 1 && sizeof(ZONE3_NAME) <= ZONE_NAME_BUF_SIZE &&
              sizeof(ZONE4_NAME) > 1 && sizeof(ZONE4_NAME) <= ZONE_NAME_BUF_SIZE,
              "Zone default names must be 1..ZONE_NAME_MAX_LEN chars to fit 20x4 LCD menus without truncation");
static_assert(ZONE1_DUR <= ZONE_MAX_DUR_MIN && ZONE2_DUR <= ZONE_MAX_DUR_MIN &&
              ZONE3_DUR <= ZONE_MAX_DUR_MIN && ZONE4_DUR <= ZONE_MAX_DUR_MIN,
              "Default zone durations must be <= ZONE_MAX_DUR_MIN");
static_assert(SCHED_INTENSO_SLOT0_H < 24 && SCHED_INTENSO_SLOT0_M < 60 &&
              SCHED_INTENSO_SLOT1_H < 24 && SCHED_INTENSO_SLOT1_M < 60 &&
              SCHED_INTENSO_SLOT2_H < 24 && SCHED_INTENSO_SLOT2_M < 60 &&
              SCHED_MEDIO_SLOT0_H   < 24 && SCHED_MEDIO_SLOT0_M   < 60 &&
              SCHED_MEDIO_SLOT1_H   < 24 && SCHED_MEDIO_SLOT1_M   < 60 &&
              SCHED_FRACO_SLOT0_H   < 24 && SCHED_FRACO_SLOT0_M   < 60 &&
              SCHED_CUSTOM_SLOT0_H  < 24 && SCHED_CUSTOM_SLOT0_M  < 60,
              "Default schedule slot times must be valid HH:MM (0..23, 0..59)");
static_assert(SCHED_CUSTOM_SLOTS >= 1 && SCHED_CUSTOM_SLOTS <= MAX_SLOTS_PER_MODE,
              "SCHED_CUSTOM_SLOTS must be within 1..MAX_SLOTS_PER_MODE");
static_assert(SCHED_CUSTOM_INTERVAL >= 1 && SCHED_CUSTOM_INTERVAL <= CUSTOM_INTERVAL_MAX_DAYS,
              "SCHED_CUSTOM_INTERVAL must be within 1..CUSTOM_INTERVAL_MAX_DAYS days");
static_assert(TIMEZONE_OFFSET >= -12 && TIMEZONE_OFFSET <= 14,
              "TIMEZONE_OFFSET must be within -12..+14 hours");
static_assert(WDT_TIMEOUT_S >= 1 && WDT_TIMEOUT_S <= 60,
              "WDT_TIMEOUT_S must be within 1..60 seconds");
static_assert(WDT_FORMAT_TIMEOUT_S >= WDT_TIMEOUT_S && WDT_FORMAT_TIMEOUT_S <= 120,
              "WDT_FORMAT_TIMEOUT_S must be within WDT_TIMEOUT_S..120 seconds");
static_assert(RELAY_DEADTIME_MS > 0,
              "RELAY_DEADTIME_MS must be > 0 ms");
static_assert(ZONE_WAIT_DELAY_MS >= RELAY_DEADTIME_MS,
              "ZONE_WAIT_DELAY_MS must be >= RELAY_DEADTIME_MS");
static_assert(BACKLIGHT_TIMEOUT_MIN_MS <= BACKLIGHT_TIMEOUT_DEFAULT_MS &&
              BACKLIGHT_TIMEOUT_DEFAULT_MS <= BACKLIGHT_TIMEOUT_MAX_MS &&
              BACKLIGHT_TIMEOUT_MAX_MS < BACKLIGHT_TIMEOUT_NEVER,
              "Backlight timeout bounds must be ordered below BACKLIGHT_TIMEOUT_NEVER");

static constexpr bool _allPinsDistinct(const int* pins, size_t n) {
    for (size_t i = 0; i < n; i++) {
        for (size_t j = i + 1; j < n; j++) {
            if (pins[i] == pins[j]) return false;
        }
    }
    return true;
}
static constexpr int kConfiguredPins[] = {
    PIN_RELAY_1, PIN_RELAY_2, PIN_RELAY_3, PIN_RELAY_4,
    PIN_SDA, PIN_SCL, PIN_CLK, PIN_DT, PIN_SW
};
static_assert(isSafeEsp32RelayPin(PIN_RELAY_1) && isSafeEsp32RelayPin(PIN_RELAY_2) &&
              isSafeEsp32RelayPin(PIN_RELAY_3) && isSafeEsp32RelayPin(PIN_RELAY_4),
              "Configured relay GPIO pins must be valid, non-strapping ESP32 I/O pins");
static_assert(isValidEsp32IoPin(PIN_SDA) && isValidEsp32IoPin(PIN_SCL) &&
              isValidEsp32IoPin(PIN_CLK) && isValidEsp32IoPin(PIN_DT) &&
              isValidEsp32IoPin(PIN_SW),
              "Configured peripheral GPIO pins must be valid ESP32 I/O pins (excluding UART0, SPI flash, and non-existent pins)");
static_assert(_allPinsDistinct(kConfiguredPins, sizeof(kConfiguredPins) / sizeof(kConfiguredPins[0])),
              "Configured GPIO pins (relays, I2C, encoder) must be pairwise distinct");

AppState gState;

// ─────────────────────────────────────────────────────────
// Mode schedule table - indexed by (uint8_t)AppMode
// Built entirely from config.h defines; change those, this follows.
// ─────────────────────────────────────────────────────────
ModeSchedule MODE_SCHEDULES[(uint8_t)AppMode::_COUNT] = {
    // INTENSO - three daily slots
    {
        {{ SCHED_INTENSO_SLOT0_H, SCHED_INTENSO_SLOT0_M },
         { SCHED_INTENSO_SLOT1_H, SCHED_INTENSO_SLOT1_M },
         { SCHED_INTENSO_SLOT2_H, SCHED_INTENSO_SLOT2_M },
         { 0, 0 }},
        3,
        DayPattern::DAILY,
        0, 1
    },
    // MEDIO - two daily slots
    {
        {{ SCHED_MEDIO_SLOT0_H, SCHED_MEDIO_SLOT0_M },
         { SCHED_MEDIO_SLOT1_H, SCHED_MEDIO_SLOT1_M },
         { 0, 0 }, { 0, 0 }},
        2,
        DayPattern::DAILY,
        0, 1
    },
    // FRACO - one daily slot
    {
        {{ SCHED_FRACO_SLOT0_H, SCHED_FRACO_SLOT0_M },
         { 0, 0 }, { 0, 0 }, { 0, 0 }},
        1,
        DayPattern::DAILY,
        0, 1
    },
    // DESATIVADO - no automatic watering
    {
        {{ 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 }},
        0,
        DayPattern::DAILY,
        0, 1
    },
    // PERSONALIZADO - default initial settings
    {
        {{ SCHED_CUSTOM_SLOT0_H, SCHED_CUSTOM_SLOT0_M },
         { 0, 0 }, { 0, 0 }, { 0, 0 }},
        SCHED_CUSTOM_SLOTS,
        DayPattern::EVERY_X_DAYS,
        0, SCHED_CUSTOM_INTERVAL
    },
};

const char* serialModeName(AppMode m) {
    switch (m) {
        case AppMode::INTENSO:       return TXT_TERM_MODE_INTENSE;
        case AppMode::MEDIO:         return TXT_TERM_MODE_MEDIUM;
        case AppMode::FRACO:         return TXT_TERM_MODE_WEAK;
        case AppMode::DESATIVADO:    return TXT_TERM_MODE_DISABLED;
        case AppMode::PERSONALIZADO: return TXT_TERM_MODE_CUSTOM;
        default:                     return TXT_TERM_MODE_UNKNOWN;
    }
}

const char* serialTriggerName(WaterTrigger t) {
    switch (t) {
        case WaterTrigger::AUTO:   return TXT_SER_TRIG_AUTO;
        case WaterTrigger::MANUAL: return TXT_SER_TRIG_MANUAL;
        case WaterTrigger::CUSTOM: return TXT_SER_TRIG_CUSTOM;
        case WaterTrigger::TEST:   return TXT_SER_TRIG_TEST;
        default:                   return TXT_TERM_MODE_UNKNOWN;
    }
}

const char* i2cDeviceName(uint8_t addr) {
#if LCD_ADDR != 0x27 && LCD_ADDR != 0x3F
    if (addr == LCD_ADDR) return TXT_I2C_DEV_LCD;
#endif
    if (addr == 0x27 || addr == 0x3F) return TXT_I2C_DEV_LCD;
    if (addr == 0x68)                 return TXT_I2C_DEV_RTC;
    if (addr >= 0x50 && addr <= 0x57) return TXT_I2C_DEV_EEPROM;
    return TXT_I2C_DEV_UNKNOWN;
}

const char* systemResetReasonStr() {
#if !defined(UNIT_TEST) && __has_include(<esp_system.h>)
    static char otherBuf[40];
    esp_reset_reason_t r = esp_reset_reason();
    switch (r) {
        case ESP_RST_POWERON:   return TXT_RST_POWERON;
        case ESP_RST_EXT:       return TXT_RST_EXT;
        case ESP_RST_SW:        return TXT_RST_SW;
        case ESP_RST_PANIC:     return TXT_RST_PANIC;
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT:       return TXT_RST_WDT;
        case ESP_RST_DEEPSLEEP: return TXT_RST_DEEPSLEEP;
        case ESP_RST_BROWNOUT:  return TXT_RST_BROWNOUT;
        default:
            snprintf(otherBuf, sizeof(otherBuf), TXT_RST_OTHER, (int)r);
            return otherBuf;
    }
#else
    return TXT_RST_POWERON;
#endif
}

uint8_t daysInMonth(uint16_t year, uint8_t month) {
    if (month < 1 || month > 12) return 0;
    static const uint8_t kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0))) {
        return 29;
    }
    return kDays[month - 1];
}

uint16_t computeMinCustomSpacing(const uint8_t durs[NUM_ZONES], const bool enabled[NUM_ZONES]) {
    uint16_t total = 0;
    uint8_t enCount = 0;
    for (int z = 0; z < NUM_ZONES; z++) {
        if (enabled[z] && durs[z] > 0) {
            total += durs[z];
            enCount++;
        }
    }
    if (enCount > 0) {
        // Reserve at least 1 minute for single-zone relay dead-time + RTC/millis phase drift,
        // and 1 minute per inter-zone transition for multi-zone queues.
        total += (enCount > 1) ? (uint16_t)(enCount - 1U) : 1U;
    }
    return (total > 0) ? total : 1U;
}

uint16_t computeMinCustomSpacing() {
    uint8_t durs[NUM_ZONES];
    bool enabled[NUM_ZONES];
    for (int z = 0; z < NUM_ZONES; z++) {
        durs[z] = gState.zones[z].duration_min;
        enabled[z] = gState.zones[z].enabled;
    }
    return computeMinCustomSpacing(durs, enabled);
}

void sortCustomSlots(ModeSchedule& sched) {
    uint8_t count = (sched.slot_count <= MAX_SLOTS_PER_MODE) ? sched.slot_count : MAX_SLOTS_PER_MODE;
    for (uint8_t i = 0; i + 1 < count; i++) {
        for (uint8_t j = (uint8_t)(i + 1); j < count; j++) {
            uint16_t ti = (uint16_t)sched.slots[i].hour * 60U + sched.slots[i].minute;
            uint16_t tj = (uint16_t)sched.slots[j].hour * 60U + sched.slots[j].minute;
            if (tj < ti) {
                ScheduleSlot tmp = sched.slots[i];
                sched.slots[i] = sched.slots[j];
                sched.slots[j] = tmp;
            }
        }
    }
}

bool hasCustomSlotOverlap(const ModeSchedule& sched, uint16_t minSpacingMin) {
    uint8_t count = (sched.slot_count <= MAX_SLOTS_PER_MODE) ? sched.slot_count : MAX_SLOTS_PER_MODE;
    if (count <= 1) return false;
    const bool wrapMidnight = !(sched.day_pattern == DayPattern::EVERY_X_DAYS && sched.interval_days > 1);
    for (uint8_t i = 0; i < count; i++) {
        for (uint8_t j = (uint8_t)(i + 1); j < count; j++) {
            uint16_t s1 = (uint16_t)sched.slots[i].hour * 60U + sched.slots[i].minute;
            uint16_t s2 = (uint16_t)sched.slots[j].hour * 60U + sched.slots[j].minute;
            int16_t diff = (int16_t)s1 - (int16_t)s2;
            if (diff < 0) diff = (int16_t)(-diff);
            if (wrapMidnight && diff > 720) diff = (int16_t)(1440 - diff);
            if ((uint16_t)diff < minSpacingMin) return true;
        }
    }
    return false;
}

void respaceCustomSlots(ModeSchedule& sched) {
    if (sched.slot_count == 0 || sched.slot_count > MAX_SLOTS_PER_MODE) {
        sched.slot_count = 1;
    }
    uint16_t baseMins = (uint16_t)sched.slots[0].hour * 60U + sched.slots[0].minute;
    uint16_t stepMins = 1440U / sched.slot_count;
    for (uint8_t i = 1; i < sched.slot_count; i++) {
        uint16_t nextMins = (uint16_t)((baseMins + (uint16_t)i * stepMins) % 1440U);
        sched.slots[i].hour   = (uint8_t)(nextMins / 60U);
        sched.slots[i].minute = (uint8_t)(nextMins % 60U);
    }
    for (uint8_t i = sched.slot_count; i < MAX_SLOTS_PER_MODE; i++) {
        sched.slots[i].hour   = 0;
        sched.slots[i].minute = 0;
    }
    sortCustomSlots(sched);
}

// ─────────────────────────────────────────────────────────
const char* defaultZoneName(uint8_t zoneIdx) {
    static const char* const kNames[NUM_ZONES] = {
        ZONE1_NAME, ZONE2_NAME, ZONE3_NAME, ZONE4_NAME
    };
    return (zoneIdx < NUM_ZONES) ? kNames[zoneIdx] : "";
}

bool isLcdPrintableChar(char c) {
    // HD44780 ROM A00 faithfully reproduces standard ASCII 0x20..0x7D except
    // 0x5C ('\' renders as Yen '¥'). 0x7E ('~') renders as '→', and anything
    // < 0x20 or >= 0x7F (control chars, DEL, UTF-8/accented bytes) is invalid.
    const unsigned char uc = static_cast<unsigned char>(c);
    return (uc >= 0x20U && uc <= 0x7DU && uc != '\\');
}

ZoneNameError validateZoneName(const char* name) {
    if (!name || name[0] == '\0') {
        return ZoneNameError::EMPTY;
    }

    size_t len = 0;
    for (const char* p = name; *p != '\0'; ++p) {
        if (!isLcdPrintableChar(*p)) {
            return ZoneNameError::INVALID_CHAR;
        }
        len++;
    }

    if (name[0] == ' ' || name[len - 1] == ' ') {
        return ZoneNameError::EDGE_SPACE;
    }
    if (len > ZONE_NAME_MAX_LEN) {
        return ZoneNameError::TOO_LONG;
    }
    return ZoneNameError::OK;
}

int8_t findDuplicateZoneName(const char* name, int8_t excludeZoneIdx) {
    if (!name || name[0] == '\0') return -1;
    for (uint8_t i = 0; i < NUM_ZONES; i++) {
        if ((int8_t)i == excludeZoneIdx) continue;
        if (strcasecmp(gState.zones[i].name, name) == 0) {
            return (int8_t)i;
        }
    }
    return -1;
}

// ─────────────────────────────────────────────────────────
void initAppState() {
    // ── Zone defaults ────────────────────────────────────
    const uint8_t durs[NUM_ZONES] = { ZONE1_DUR, ZONE2_DUR, ZONE3_DUR, ZONE4_DUR };

    for (uint8_t i = 0; i < NUM_ZONES; i++) {
        memset(gState.zones[i].name, 0, sizeof(gState.zones[i].name));
        strncpy(gState.zones[i].name, defaultZoneName(i), sizeof(gState.zones[i].name) - 1);
        gState.zones[i].name[sizeof(gState.zones[i].name) - 1] = '\0';
        gState.zones[i].enabled      = (durs[i] > 0);
        gState.zones[i].duration_min = durs[i];
    }

    // ── Mode & schedule ──────────────────────────────────
    gState.mode            = AppMode::DESATIVADO;
    gState.suspended       = false;
    gState.suspended_until = 0;
    gState.custom_ref_day  = CUSTOM_REF_DAY_UNSET; // sentinel: "not yet set" - Scheduler will initialise on first use
    // next_hour/next_min are computed by Scheduler after RTC is ready.
    // Set a visible placeholder so the IDLE screen is never blank.
    gState.next_hour = SCHED_MEDIO_SLOT0_H;
    gState.next_min  = SCHED_MEDIO_SLOT0_M;

    gState.backlight_timeout_ms = BACKLIGHT_TIMEOUT_DEFAULT_MS;  // default: 2 minutes
    gState.auto_dst = AUTO_DST_DEFAULT;
    gState.setup_done = false;

    // ── RTC ──────────────────────────────────────────────
    gState.rtc_valid = false;
    gState.now = { 2026, 1, 1, 0, 0, 0, 4, UNIX_DEFAULT_FALLBACK };  // placeholder until RTC is read

    // ── Watering ─────────────────────────────────────────
    gState.watering = { false, false, 0, 0, 0, 0, 0 };

    // ── Custom run defaults ──────────────────────────────
    for (int i = 0; i < NUM_ZONES; i++) gState.custom_sel[i] = false;
    gState.custom_dur_min = 10;
    
    // Reset custom mode to defaults to avoid tainted schedules
    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].slot_count = SCHED_CUSTOM_SLOTS;
    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].interval_days = SCHED_CUSTOM_INTERVAL;
    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].day_pattern = DayPattern::EVERY_X_DAYS;
    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].dow_mask = 0;
    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].slots[0].hour = SCHED_CUSTOM_SLOT0_H;
    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].slots[0].minute = SCHED_CUSTOM_SLOT0_M;
    for(int i = 1; i < MAX_SLOTS_PER_MODE; i++) {
        MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].slots[i].hour = 0;
        MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].slots[i].minute = 0;
    }
    if (SCHED_CUSTOM_SLOTS > 1) {
        respaceCustomSlots(MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO]);
    }

    LOG_D(TXT_LOG_TAG_SYS, TXT_LOG_DEFAULTS_LOADED,
          serialModeName(gState.mode), NUM_ZONES);
}

uint64_t getUptimeMs() {
    int64_t us = esp_timer_get_time();
    return (us > 0) ? ((uint64_t)us / 1000ULL) : 0ULL;
}

uint64_t getUptimeSeconds() {
    return getUptimeMs() / 1000ULL;
}

static uint32_t sTotalI2cRecoveries = 0;
static bool     sI2cBusReady = false;
static bool     sWdtHealthy = true;

uint32_t getI2cRecoveryCount() { return sTotalI2cRecoveries; }
void     recordI2cRecovery()   { if (sTotalI2cRecoveries < 0xFFFFFFFFUL) sTotalI2cRecoveries++; }
void     resetI2cRecoveryCount() { sTotalI2cRecoveries = 0; }

bool     isI2cBusReady()           { return sI2cBusReady; }
void     setI2cBusReady(bool ready) { sI2cBusReady = ready; }

bool     isWdtHealthy()            { return sWdtHealthy; }
void     setWdtHealthy(bool healthy) { sWdtHealthy = healthy; }
