#pragma once
#include "UIScreen.h"
#include "../AppState.h"
#include <stdint.h>

class ScreenIdle : public UIScreen {
public:
    ScreenIdle() = default;

    void onEnter(UI& ui) override;
    void handleRotation(UI& ui, int8_t dir) override;
    void handleClick(UI& ui) override;
    void update(UI& ui) override;
    void render(UI& ui) override;

private:
    UNIT_TEST_FRIEND
    struct IdleSnapshot {
        bool     wateringActive  = false;
        bool     isWaiting       = false;
        uint8_t  progress        = 0;
        uint8_t  zoneIdx         = 0;
        uint16_t year            = 0;
        uint8_t  month           = 0;
        uint8_t  day             = 0;
        uint8_t  hour            = 0;
        uint8_t  minute          = 0;
        bool     suspended       = false;
        AppMode  mode            = AppMode::DESATIVADO;
        uint8_t  nextH           = 0;
        uint8_t  nextM           = 0;
        bool     rtcValid        = false;
        bool     rtcPresent      = false;
        bool     batteryLow      = false;
        bool     histReady       = false;
        uint16_t histCount       = 0;
        uint32_t histRev         = 0;
        bool     hasEnabledZones = false;
        bool     skippedSlot     = false;
        uint8_t  skippedHour     = 0;
        uint8_t  skippedMin      = 0;
        bool     nvsSaveErr      = false;
        uint32_t clockRev        = 0;
        uint32_t customRefDay    = 0;

        bool operator==(const IdleSnapshot& o) const;
    };

    IdleSnapshot _last;
    bool _hasSnapshot = false;

    static IdleSnapshot _captureSnapshot();
    void fullRender(UI& ui);
};
