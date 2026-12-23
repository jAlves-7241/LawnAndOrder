#pragma once

#include <stdint.h>

typedef struct {
    uint32_t timeout_ms;
    uint32_t idle_core_mask;
    bool     trigger_panic;
} esp_task_wdt_config_t;

inline uint32_t _mock_wdt_delete_calls = 0;
inline uint32_t _mock_wdt_add_calls = 0;
inline uint32_t _mock_wdt_reset_calls = 0;
inline uint32_t _mock_wdt_reset_while_paused = 0;
inline uint32_t _mock_wdt_reconfigure_calls = 0;
inline uint32_t _mock_wdt_timeout_ms = 8000UL;
inline uint32_t _mock_wdt_max_timeout_ms = 8000UL;
inline bool     _mock_wdt_paused = false;
inline bool     _mock_wdt_add_fail = false;
inline int      _mock_wdt_reconfigure_fail_after = -1;

inline void esp_task_wdt_reset() {
    _mock_wdt_reset_calls++;
    if (_mock_wdt_paused) _mock_wdt_reset_while_paused++;
}
inline int esp_task_wdt_add(void* handle) {
    (void)handle;
    _mock_wdt_add_calls++;
    if (_mock_wdt_add_fail) return -1;
    _mock_wdt_paused = false;
    return 0;
}
inline int esp_task_wdt_delete(void* handle) {
    (void)handle;
    _mock_wdt_delete_calls++;
    _mock_wdt_paused = true;
    return 0;
}
inline int esp_task_wdt_reconfigure(const esp_task_wdt_config_t* config) {
    _mock_wdt_reconfigure_calls++;
    if (!config || config->timeout_ms == 0) return -1;
    if (_mock_wdt_reconfigure_fail_after >= 0) {
        if (_mock_wdt_reconfigure_fail_after == 0) return -1;
        _mock_wdt_reconfigure_fail_after--;
    }
    _mock_wdt_timeout_ms = config->timeout_ms;
    if (config->timeout_ms > _mock_wdt_max_timeout_ms) {
        _mock_wdt_max_timeout_ms = config->timeout_ms;
    }
    return 0;
}
