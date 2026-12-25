#include <unity.h>
#include <stddef.h>
#include "TestCommon.h"
#include "../../test/mocks/TestCommon.cpp"
#include "../../src/AppState.cpp"
#include "Storage.h"

void setUp(void) {
    resetAllTestMocks();
}

void tearDown(void) {}

void test_struct_sizes_and_alignment(void) {
    TEST_ASSERT_EQUAL_UINT32(12, sizeof(HistoryEntry));
    // Verify packed layout of RecoveryState, AppConfigBlob, AppConfigSlot, and Zone::name
    TEST_ASSERT_EQUAL_UINT32(36, sizeof(RecoveryState));
    TEST_ASSERT_EQUAL_UINT32(34, offsetof(RecoveryState, crc16));
    TEST_ASSERT_EQUAL_UINT32(68, sizeof(AppConfigBlob));
    TEST_ASSERT_EQUAL_UINT32(66, offsetof(AppConfigBlob, crc16));
    TEST_ASSERT_EQUAL_UINT32(76, sizeof(AppConfigSlot));
    TEST_ASSERT_EQUAL_UINT32(74, offsetof(AppConfigSlot, slot_crc16));
    TEST_ASSERT_EQUAL_UINT32(ZONE_NAME_BUF_SIZE, sizeof(gState.zones[0].name));
}

void test_init_app_state_defaults(void) {
    initAppState();

    TEST_ASSERT_EQUAL(AppMode::DESATIVADO, gState.mode);
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0, gState.suspended_until);
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFUL, gState.custom_ref_day);
    TEST_ASSERT_FALSE(gState.setup_done);
    TEST_ASSERT_FALSE(gState.rtc_valid);
    TEST_ASSERT_FALSE(gState.watering.active);
    TEST_ASSERT_EQUAL_UINT32(120000UL, gState.backlight_timeout_ms);
    TEST_ASSERT_EQUAL(AUTO_DST_DEFAULT, gState.auto_dst);

    // Verify zones
    for (int i = 0; i < NUM_ZONES; i++) {
        TEST_ASSERT_GREATER_THAN(0, strlen(gState.zones[i].name));
        TEST_ASSERT_EQUAL(gState.zones[i].duration_min > 0, gState.zones[i].enabled);
        TEST_ASSERT_FALSE(gState.custom_sel[i]);
    }
}

void test_mode_schedules_table(void) {
    initAppState();

    // INTENSO: 3 slots daily
    const ModeSchedule& intenso = MODE_SCHEDULES[(uint8_t)AppMode::INTENSO];
    TEST_ASSERT_EQUAL_UINT8(3, intenso.slot_count);
    TEST_ASSERT_EQUAL(DayPattern::DAILY, intenso.day_pattern);
    TEST_ASSERT_EQUAL_UINT8(SCHED_INTENSO_SLOT0_H, intenso.slots[0].hour);
    TEST_ASSERT_EQUAL_UINT8(SCHED_INTENSO_SLOT0_M, intenso.slots[0].minute);
    TEST_ASSERT_EQUAL_UINT8(SCHED_INTENSO_SLOT1_H, intenso.slots[1].hour);
    TEST_ASSERT_EQUAL_UINT8(SCHED_INTENSO_SLOT1_M, intenso.slots[1].minute);
    TEST_ASSERT_EQUAL_UINT8(SCHED_INTENSO_SLOT2_H, intenso.slots[2].hour);
    TEST_ASSERT_EQUAL_UINT8(SCHED_INTENSO_SLOT2_M, intenso.slots[2].minute);

    // MEDIO: 2 slots daily
    const ModeSchedule& medio = MODE_SCHEDULES[(uint8_t)AppMode::MEDIO];
    TEST_ASSERT_EQUAL_UINT8(2, medio.slot_count);
    TEST_ASSERT_EQUAL(DayPattern::DAILY, medio.day_pattern);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT0_H, medio.slots[0].hour);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT0_M, medio.slots[0].minute);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT1_H, medio.slots[1].hour);
    TEST_ASSERT_EQUAL_UINT8(SCHED_MEDIO_SLOT1_M, medio.slots[1].minute);

    // FRACO: 1 slot daily
    const ModeSchedule& fraco = MODE_SCHEDULES[(uint8_t)AppMode::FRACO];
    TEST_ASSERT_EQUAL_UINT8(1, fraco.slot_count);
    TEST_ASSERT_EQUAL(DayPattern::DAILY, fraco.day_pattern);
    TEST_ASSERT_EQUAL_UINT8(SCHED_FRACO_SLOT0_H, fraco.slots[0].hour);
    TEST_ASSERT_EQUAL_UINT8(SCHED_FRACO_SLOT0_M, fraco.slots[0].minute);

    // DESATIVADO: 0 slots
    const ModeSchedule& desativado = MODE_SCHEDULES[(uint8_t)AppMode::DESATIVADO];
    TEST_ASSERT_EQUAL_UINT8(0, desativado.slot_count);

    // PERSONALIZADO: custom interval and slots
    const ModeSchedule& custom = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    TEST_ASSERT_EQUAL_UINT8(SCHED_CUSTOM_SLOTS, custom.slot_count);
    TEST_ASSERT_EQUAL(DayPattern::EVERY_X_DAYS, custom.day_pattern);
    TEST_ASSERT_EQUAL_UINT8(SCHED_CUSTOM_INTERVAL, custom.interval_days);

    // Human-readable serial name helpers (i2cDeviceName, serialTriggerName, serialModeName)
    TEST_ASSERT_EQUAL_STRING(TXT_I2C_DEV_LCD, i2cDeviceName(LCD_ADDR));
    TEST_ASSERT_EQUAL_STRING(TXT_I2C_DEV_LCD, i2cDeviceName(0x3F));
    TEST_ASSERT_EQUAL_STRING(TXT_I2C_DEV_RTC, i2cDeviceName(0x68));
    TEST_ASSERT_EQUAL_STRING(TXT_I2C_DEV_EEPROM, i2cDeviceName(0x57));
    TEST_ASSERT_EQUAL_STRING(TXT_I2C_DEV_UNKNOWN, i2cDeviceName(0x12));
    TEST_ASSERT_EQUAL_STRING(TXT_SER_TRIG_AUTO, serialTriggerName(WaterTrigger::AUTO));
    TEST_ASSERT_EQUAL_STRING(TXT_SER_TRIG_MANUAL, serialTriggerName(WaterTrigger::MANUAL));
    TEST_ASSERT_EQUAL_STRING(TXT_SER_TRIG_CUSTOM, serialTriggerName(WaterTrigger::CUSTOM));
    TEST_ASSERT_EQUAL_STRING(TXT_SER_TRIG_TEST, serialTriggerName(WaterTrigger::TEST));
}

void test_calendar_and_custom_schedule_helpers(void) {
    initAppState();

    // daysInMonth: normal, leap, century non-leap, 400-yr leap, out-of-range
    TEST_ASSERT_EQUAL_UINT8(0, daysInMonth(2026, 0));
    TEST_ASSERT_EQUAL_UINT8(0, daysInMonth(2026, 13));
    TEST_ASSERT_EQUAL_UINT8(28, daysInMonth(2026, 2));
    TEST_ASSERT_EQUAL_UINT8(29, daysInMonth(2024, 2));
    TEST_ASSERT_EQUAL_UINT8(28, daysInMonth(2100, 2));
    TEST_ASSERT_EQUAL_UINT8(29, daysInMonth(2000, 2));
    TEST_ASSERT_EQUAL_UINT8(30, daysInMonth(2026, 4));
    TEST_ASSERT_EQUAL_UINT8(31, daysInMonth(2026, 12));

    // computeMinCustomSpacing: enabled durations + overhead (>=1 min for single-zone dead-time/phase,
    // or 1 min per inter-zone transition for multi-zone queues), min 1 when all off
    for (int i = 0; i < NUM_ZONES; i++) { gState.zones[i].enabled = false; gState.zones[i].duration_min = 0; }
    TEST_ASSERT_EQUAL_UINT16(1, computeMinCustomSpacing());
    gState.zones[0] = { "Z1", true, 5 };
    TEST_ASSERT_EQUAL_UINT16(6, computeMinCustomSpacing()); // 5 + 1 min single-zone safety margin
    gState.zones[2] = { "Z3", true, 10 };
    TEST_ASSERT_EQUAL_UINT16(16, computeMinCustomSpacing()); // 5 + 10 + 1 transition

    // sortCustomSlots, hasCustomSlotOverlap (including midnight wrap), and respaceCustomSlots
    ModeSchedule sched = {};
    sched.slot_count = 3;
    sched.slots[0] = { 23, 55 };
    sched.slots[1] = { 0, 5 };
    sched.slots[2] = { 12, 0 };
    sortCustomSlots(sched);
    TEST_ASSERT_EQUAL_UINT8(0, sched.slots[0].hour);
    TEST_ASSERT_EQUAL_UINT8(12, sched.slots[1].hour);
    TEST_ASSERT_EQUAL_UINT8(23, sched.slots[2].hour);
    TEST_ASSERT_TRUE(hasCustomSlotOverlap(sched, 15));  // 23:55 -> 00:05 is 10 min < 15
    TEST_ASSERT_FALSE(hasCustomSlotOverlap(sched, 10)); // exactly 10 min >= 10

    // EVERY_X_DAYS with interval_days > 1 has no consecutive watering day, so 23:55 and 00:05 do not wrap-overlap
    sched.day_pattern = DayPattern::EVERY_X_DAYS;
    sched.interval_days = 2;
    TEST_ASSERT_FALSE(hasCustomSlotOverlap(sched, 15));
    sched.interval_days = 1;
    TEST_ASSERT_TRUE(hasCustomSlotOverlap(sched, 15));

    sched.slots[3] = { 22, 22 };
    respaceCustomSlots(sched);
    TEST_ASSERT_FALSE(hasCustomSlotOverlap(sched, 16));
    TEST_ASSERT_EQUAL_UINT8(0, sched.slots[3].hour);
    TEST_ASSERT_EQUAL_UINT8(0, sched.slots[3].minute);
}

void test_wdt_and_i2c_health_flags(void) {
    TEST_ASSERT_TRUE(isWdtHealthy());
    setWdtHealthy(false);
    TEST_ASSERT_FALSE(isWdtHealthy());
    setWdtHealthy(true);
    TEST_ASSERT_TRUE(isWdtHealthy());

    TEST_ASSERT_TRUE(isI2cBusReady());
    setI2cBusReady(false);
    TEST_ASSERT_FALSE(isI2cBusReady());
    setI2cBusReady(true);
    TEST_ASSERT_TRUE(isI2cBusReady());
}

void test_esp32_gpio_pin_safety_predicates(void) {
    // Reject out-of-range, input-only (>=34), UART0 (1, 3), SPI flash (6..11), and non-existent pins (20, 24, 28..31)
    TEST_ASSERT_FALSE(isValidEsp32IoPin(-1));
    TEST_ASSERT_FALSE(isValidEsp32IoPin(1));
    TEST_ASSERT_FALSE(isValidEsp32IoPin(3));
    for (int p = 6; p <= 11; p++) TEST_ASSERT_FALSE(isValidEsp32IoPin(p));
    TEST_ASSERT_FALSE(isValidEsp32IoPin(20));
    TEST_ASSERT_FALSE(isValidEsp32IoPin(24));
    for (int p = 28; p <= 31; p++) TEST_ASSERT_FALSE(isValidEsp32IoPin(p));
    for (int p = 34; p <= 39; p++) TEST_ASSERT_FALSE(isValidEsp32IoPin(p));

    // Strapping pins are valid I/O pins in general, but rejected for relay outputs
    TEST_ASSERT_TRUE(isValidEsp32IoPin(0));
    TEST_ASSERT_TRUE(isValidEsp32IoPin(2));
    TEST_ASSERT_TRUE(isValidEsp32IoPin(12));
    TEST_ASSERT_TRUE(isValidEsp32IoPin(15));
    TEST_ASSERT_FALSE(isSafeEsp32RelayPin(0));
    TEST_ASSERT_FALSE(isSafeEsp32RelayPin(2));
    TEST_ASSERT_FALSE(isSafeEsp32RelayPin(12));
    TEST_ASSERT_FALSE(isSafeEsp32RelayPin(15));

    // Default firmware pin assignments must all pass
    TEST_ASSERT_TRUE(isSafeEsp32RelayPin(PIN_RELAY_1));
    TEST_ASSERT_TRUE(isSafeEsp32RelayPin(PIN_RELAY_2));
    TEST_ASSERT_TRUE(isSafeEsp32RelayPin(PIN_RELAY_3));
    TEST_ASSERT_TRUE(isSafeEsp32RelayPin(PIN_RELAY_4));
    TEST_ASSERT_TRUE(isValidEsp32IoPin(PIN_SDA));
    TEST_ASSERT_TRUE(isValidEsp32IoPin(PIN_SCL));
    TEST_ASSERT_TRUE(isValidEsp32IoPin(PIN_CLK));
    TEST_ASSERT_TRUE(isValidEsp32IoPin(PIN_DT));
    TEST_ASSERT_TRUE(isValidEsp32IoPin(PIN_SW));
}

void test_zone_name_validation_and_duplicate_helpers(void) {
    initAppState();

    // Default names must all be valid and unique
    for (uint8_t i = 0; i < NUM_ZONES; i++) {
        TEST_ASSERT_EQUAL(ZoneNameError::OK, validateZoneName(defaultZoneName(i)));
        TEST_ASSERT_EQUAL_INT8(-1, findDuplicateZoneName(gState.zones[i].name, (int8_t)i));
    }
    TEST_ASSERT_EQUAL_STRING("", defaultZoneName(NUM_ZONES));

    // Valid HD44780 names (1..7 chars, internal space, safe punctuation)
    TEST_ASSERT_EQUAL(ZoneNameError::OK, validateZoneName("A"));
    TEST_ASSERT_EQUAL(ZoneNameError::OK, validateZoneName("1234567"));
    TEST_ASSERT_EQUAL(ZoneNameError::OK, validateZoneName("Z Sul"));
    TEST_ASSERT_EQUAL(ZoneNameError::OK, validateZoneName("A|Lawn"));
    TEST_ASSERT_EQUAL(ZoneNameError::OK, validateZoneName("Horta-1"));

    // Empty & null
    TEST_ASSERT_EQUAL(ZoneNameError::EMPTY, validateZoneName(nullptr));
    TEST_ASSERT_EQUAL(ZoneNameError::EMPTY, validateZoneName(""));

    // Too long (>7 chars)
    TEST_ASSERT_EQUAL(ZoneNameError::TOO_LONG, validateZoneName("12345678"));

    // Leading/trailing spaces
    TEST_ASSERT_EQUAL(ZoneNameError::EDGE_SPACE, validateZoneName(" Relva"));
    TEST_ASSERT_EQUAL(ZoneNameError::EDGE_SPACE, validateZoneName("Relva "));
    TEST_ASSERT_EQUAL(ZoneNameError::EDGE_SPACE, validateZoneName("   "));

    // Non-HD44780 characters ('\' -> Yen, '~' -> arrow, control chars, DEL, UTF-8)
    TEST_ASSERT_FALSE(isLcdPrintableChar('\\'));
    TEST_ASSERT_FALSE(isLcdPrintableChar('~'));
    TEST_ASSERT_FALSE(isLcdPrintableChar('\x1F'));
    TEST_ASSERT_FALSE(isLcdPrintableChar('\x7F'));
    TEST_ASSERT_FALSE(isLcdPrintableChar((char)0xC3));
    TEST_ASSERT_TRUE(isLcdPrintableChar(' '));
    TEST_ASSERT_TRUE(isLcdPrintableChar('}'));
    TEST_ASSERT_EQUAL(ZoneNameError::INVALID_CHAR, validateZoneName("A\\B"));
    TEST_ASSERT_EQUAL(ZoneNameError::INVALID_CHAR, validateZoneName("A~B"));
    TEST_ASSERT_EQUAL(ZoneNameError::INVALID_CHAR, validateZoneName("A\tB"));
    TEST_ASSERT_EQUAL(ZoneNameError::INVALID_CHAR, validateZoneName("Port\xC3\xA3o"));

    // Case-insensitive duplicate detection
    TEST_ASSERT_EQUAL_INT8(0, findDuplicateZoneName("entrada", -1));
    TEST_ASSERT_EQUAL_INT8(0, findDuplicateZoneName("ENTRADA", 1));
    TEST_ASSERT_EQUAL_INT8(-1, findDuplicateZoneName("ENTRADA", 0));
    TEST_ASSERT_EQUAL_INT8(-1, findDuplicateZoneName("Horta", -1));
    TEST_ASSERT_EQUAL_INT8(-1, findDuplicateZoneName("", -1));
    TEST_ASSERT_EQUAL_INT8(-1, findDuplicateZoneName(nullptr, -1));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_struct_sizes_and_alignment);
    RUN_TEST(test_init_app_state_defaults);
    RUN_TEST(test_mode_schedules_table);
    RUN_TEST(test_calendar_and_custom_schedule_helpers);
    RUN_TEST(test_wdt_and_i2c_health_flags);
    RUN_TEST(test_esp32_gpio_pin_safety_predicates);
    RUN_TEST(test_zone_name_validation_and_duplicate_helpers);
    return UNITY_END();
}
