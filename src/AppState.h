#pragma once
#include <stdint.h>
#include "config.h"

// ─────────────────────────────────────────────────────────
// Types
// ─────────────────────────────────────────────────────────

enum class AppMode : uint8_t {
    INTENSO = 0,   // multiple daily slots - defaults set in config.h
    MEDIO,         // two daily slots - defaults set in config.h
    FRACO,         // one daily slot - default set in config.h
    DESATIVADO,    // no automatic watering
    PERSONALIZADO, // user-defined schedule (cycles, interval, times)
    _COUNT
};

struct Zone {
    char    name[ZONE_NAME_BUF_SIZE]; // e.g. "Entrada" (1..ZONE_NAME_MAX_LEN chars + NUL)
    bool    enabled;
    uint8_t duration_min;   // 0–20
};

enum class ZoneNameError : uint8_t {
    OK = 0,
    EMPTY,
    TOO_LONG,
    INVALID_CHAR,
    EDGE_SPACE,
};

struct WateringStatus {
    bool     active;
    bool     is_waiting;
    uint8_t  zone_idx;
    uint8_t  progress_pct;   // 0–100
    uint16_t remaining_sec;  // remaining seconds in current zone or inter-zone pause
    uint8_t  queue_step;     // 1-based current step in queue (0 when inactive)
    uint8_t  queue_total;    // total zones in current queue (0 when inactive)
};

// Current date/time - updated every second by RTClock::update()
// Named SystemTime to avoid collision with RTClib's DateTime class.
struct SystemTime {
    uint16_t year;    // e.g. 2026
    uint8_t  month;   // 1–12
    uint8_t  day;     // 1–31
    uint8_t  hour;    // 0–23
    uint8_t  min;     // 0–59
    uint8_t  sec;     // 0–59
    uint8_t  dow;     // 0=Sun … 6=Sat
    uint32_t unix;    // seconds since 1970
};

// ─────────────────────────────────────────────────────────
// History
// ─────────────────────────────────────────────────────────

// Trigger type for a watering cycle
enum class WaterTrigger : uint8_t {
    AUTO   = 'A',   // fired by Scheduler
    MANUAL = 'M',   // Rega Geral triggered by user
    CUSTOM = 'C',   // Personalizado triggered by user
    TEST   = 'T',   // test run - not written to history file
};

// One history record - one full watering cycle
struct HistoryEntry {
    uint16_t    year;
    uint8_t     month, day, hour, min;
    uint8_t     zone_dur[NUM_ZONES];  // actual minutes run per zone (0 = skipped)
    WaterTrigger trigger;
    uint8_t     _pad = 0;
};
static_assert(sizeof(HistoryEntry) == 12, "HistoryEntry must be 12 bytes");

// ─────────────────────────────────────────────────────────
// Schedule data structures
// ─────────────────────────────────────────────────────────

// When during the day a watering cycle triggers.
struct ScheduleSlot {
    uint8_t hour;    // 0–23
    uint8_t minute;  // 0–59
};

// Which days of the week/month the schedule is active.
enum class DayPattern : uint8_t {
    DAILY,      // every day
    DOW_MASK,   // specific days of week - see dow_mask below
                // bit 0 = Sun, bit 1 = Mon, … bit 6 = Sat
    EVERY_X_DAYS, // every interval_days, starting from custom_ref_day
};

// Full schedule definition for one AppMode.
// DESATIVADO has slot_count == 0 (no automatic watering). Active slots are kept sorted chronologically.
struct ModeSchedule {
    ScheduleSlot slots[MAX_SLOTS_PER_MODE];
    uint8_t      slot_count;   // 0 = no automatic watering
    DayPattern   day_pattern;
    uint8_t      dow_mask;     // only used when day_pattern == DOW_MASK
    uint8_t      interval_days; // only used when day_pattern == EVERY_X_DAYS
};

// Table indexed by (uint8_t)AppMode.
// Declared extern so any module can read/write it; defined once in AppState.cpp.
extern ModeSchedule MODE_SCHEDULES[(uint8_t)AppMode::_COUNT];

// ─────────────────────────────────────────────────────────
// Global state - single source of truth for the whole app
// ─────────────────────────────────────────────────────────

struct AppState {
    Zone           zones[NUM_ZONES];
    AppMode        mode;
    WateringStatus watering;

    // Current time (written by RTClock, read by UI and Scheduler)
    SystemTime now;
    bool       rtc_valid;   // false = RTC lost power or not found

    // Custom manual-run selection (set by UI, consumed by WateringController)
    bool    custom_sel[NUM_ZONES];
    uint8_t custom_dur_min;

    // Schedule
    bool     suspended;
    uint32_t suspended_until;
    uint32_t custom_ref_day; // epoch (days since 1970) for EVERY_X_DAYS

    uint8_t next_hour;
    uint8_t next_min;

    // Backlight - timeout in ms after last activity (BACKLIGHT_TIMEOUT_NEVER = always on)
    uint32_t backlight_timeout_ms;

    // DST (Daylight Saving Time)
    bool auto_dst;

    // Setup wizard - true after first-boot wizard completes
    bool setup_done;
};

extern AppState gState;

void initAppState();

// Zone name helpers shared across Terminal, Storage & AppState
const char*   defaultZoneName(uint8_t zoneIdx);
bool          isLcdPrintableChar(char c);
ZoneNameError validateZoneName(const char* name);
int8_t        findDuplicateZoneName(const char* name, int8_t excludeZoneIdx = -1);

// Calendar & custom-schedule helpers shared across Storage, UI, RTClock, History & Terminal
uint8_t  daysInMonth(uint16_t year, uint8_t month);
uint16_t computeMinCustomSpacing(const uint8_t durs[NUM_ZONES], const bool enabled[NUM_ZONES]);
uint16_t computeMinCustomSpacing();
void     sortCustomSlots(ModeSchedule& sched);
bool     hasCustomSlotOverlap(const ModeSchedule& sched, uint16_t minSpacingMin);
void     respaceCustomSlots(ModeSchedule& sched);

// Localized plain-language names for Serial logs & terminal output
const char* serialModeName(AppMode m);
const char* serialTriggerName(WaterTrigger t);
const char* i2cDeviceName(uint8_t addr);
const char* systemResetReasonStr();

// Exponential backoff (5 s -> 30 s -> 5 min -> 30 min) for NVS write/clear retries.
inline uint32_t nvsRetryBackoffMs(uint8_t attempts) {
    if (attempts == 0) return 5000UL;    // 5 s
    if (attempts == 1) return 30000UL;   // 30 s
    if (attempts == 2) return 300000UL;  // 5 min
    return 1800000UL;                    // 30 min cap
}

// Wrap-safe 64-bit monotonic uptime tracking (immune to 49.7-day millis() wraparound)
uint64_t getUptimeMs();
uint64_t getUptimeSeconds();

// Total I2C bus recoveries executed since boot (diagnostic metric for Terminal status)
uint32_t getI2cRecoveryCount();
void     recordI2cRecovery();
void     resetI2cRecoveryCount();

// Tracks whether Wire.begin() succeeded so I2C clients never call Wire.beginTransmission()
// on an uninitialized TwoWire (which leaks TwoWire::lock in Arduino-ESP32 Core 3.x and
// deadlocks a subsequent Wire.end()).
bool     isI2cBusReady();
void     setI2cBusReady(bool ready);

// Compile-time / runtime ESP32 GPIO safety predicates (ESP32-WROOM/WROVER).
// Excludes non-existent pins (20, 24, 28..31), SPI flash (6..11), UART0 (1, 3),
// and input-only GPIOs (>=34). Relay outputs additionally exclude strapping pins (0, 2, 12, 15).
constexpr bool isValidEsp32IoPin(int pin) {
    return (pin >= 0 && pin < 34) &&
           pin != 1 && pin != 3 &&
           !(pin >= 6 && pin <= 11) &&
           pin != 20 && pin != 24 &&
           !(pin >= 28 && pin <= 31);
}

constexpr bool isSafeEsp32RelayPin(int pin) {
    return isValidEsp32IoPin(pin) &&
           pin != 0 && pin != 2 && pin != 12 && pin != 15;
}

// Tracks whether the Task Watchdog Timer (TWDT) is initialized and watching loopTask.
bool     isWdtHealthy();
void     setWdtHealthy(bool healthy);
