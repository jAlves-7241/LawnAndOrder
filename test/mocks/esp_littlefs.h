#pragma once

#include "LittleFS.h"

inline int esp_littlefs_format(const char* partition_label) {
    return LittleFS.formatPartition(partition_label) ? 0 : -1;
}
