#include "TestCommon.h"
#include "log.h"
#include "esp_task_wdt.h"

// Define global mock variables
uint32_t _mock_millis = 1000;
uint32_t _mock_micros = 1000000;
uint32_t _mock_us_carry = 0;
int64_t  _mock_esp_timer_us = 1000000LL;
uint8_t _mock_gpio[64] = {};
uint8_t _mock_gpio_mode[64] = {};
bool    _mock_gpio_configured[64] = {};
bool    _mock_gpio_ext_low[64] = {};
bool    _mock_gpio_glitch_low[64] = {};
bool    _mock_gpio_glitch_high[64] = {};
bool    _mock_enforce_periman = false;
void (*_mock_gpio_write_hook)(uint8_t pin, uint8_t prevVal, uint8_t newVal) = nullptr;
bool    _mock_isr_attached[64] = {};
int     _mock_isr_mode[64] = {};
void (*_mock_isr_fn[64])() = {};
MockSerial Serial;
MockLittleFS LittleFS;
RTC_DS3231 mockRtc;

#ifndef HAS_TERMINAL_AWARE_LOG
// Terminal-aware log stub for tests that do not include Terminal.cpp:
// forward log lines to Serial so unit tests can assert log output.
void terminalAwareLog(const char* msg) {
    Serial.println(msg);
}
#endif

void resetAllTestMocks() {
    _mock_millis = 1000;
    _mock_micros = 1000000;
    _mock_us_carry = 0;
    _mock_esp_timer_us = 1000000LL;
    memset(_mock_gpio, HIGH, sizeof(_mock_gpio));
    memset(_mock_gpio_mode, 0, sizeof(_mock_gpio_mode));
    memset(_mock_gpio_configured, 0, sizeof(_mock_gpio_configured));
    memset(_mock_gpio_ext_low, 0, sizeof(_mock_gpio_ext_low));
    memset(_mock_gpio_glitch_low, 0, sizeof(_mock_gpio_glitch_low));
    memset(_mock_gpio_glitch_high, 0, sizeof(_mock_gpio_glitch_high));
    _mock_enforce_periman = false;
    _mock_gpio_write_hook = nullptr;
    memset(_mock_isr_attached, 0, sizeof(_mock_isr_attached));
    memset(_mock_isr_mode, 0, sizeof(_mock_isr_mode));
    memset(_mock_isr_fn, 0, sizeof(_mock_isr_fn));
    Serial.reset();
    LittleFS.reset();
    Preferences::resetStorage();
    Wire.reset();
    mockRtc.resetMock();
    ESP.reset();
    _log_suspended = false;
    _log_suppressed_total = 0;
    _log_suppressed_warn_err = 0;
    _mock_wdt_delete_calls = 0;
    _mock_wdt_add_calls = 0;
    _mock_wdt_reset_calls = 0;
    _mock_wdt_reset_while_paused = 0;
    _mock_wdt_reconfigure_calls = 0;
    _mock_wdt_timeout_ms = (uint32_t)WDT_TIMEOUT_S * 1000UL;
    _mock_wdt_max_timeout_ms = (uint32_t)WDT_TIMEOUT_S * 1000UL;
    _mock_wdt_paused = false;
    _mock_wdt_add_fail = false;
    _mock_wdt_reconfigure_fail_after = -1;
    resetI2cRecoveryCount();
    setI2cBusReady(true);
    setWdtHealthy(true);
    initAppState();
}
