#pragma once
#include <stdint.h>
#include "Arduino.h"

inline int64_t esp_timer_get_time() {
    return _mock_esp_timer_us;
}
