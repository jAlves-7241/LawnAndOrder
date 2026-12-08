#pragma once
#ifndef LiquidCrystal_I2C_h
#define LiquidCrystal_I2C_h

#include <stdint.h>
#include <string.h>
#include "Wire.h"

class LiquidCrystal_I2C {
public:
    inline static LiquidCrystal_I2C* lastInstance = nullptr;

    uint8_t _cols;
    uint8_t _rows;
    uint8_t cursorCol = 0;
    uint8_t cursorRow = 0;
    bool backlightState = false;
    bool displayState = false;
    bool initialized = false;
    uint32_t initCalls = 0;
    uint32_t printCalls = 0;
    uint32_t clearCalls = 0;
    uint32_t initWireCalls = 0;
    uint8_t mockI2cError = 0;
    uint8_t _i2cErr = 0;
    char screen[4][21];

    LiquidCrystal_I2C(uint8_t addr = 0x27, uint8_t cols = 20, uint8_t rows = 4)
        : _cols(cols), _rows(rows) {
        (void)addr;
        lastInstance = this;
        clear();
        clearCalls = 0;
    }

    void init() {
        init(false, true);
    }

    void init(bool initWire, bool displayOn = true, int8_t backlightOn = -1) {
        lastInstance = this;
        if (initWire) {
            initWireCalls++;
            Wire.begin();
        }
        initCalls++;
        if (Wire.enforceInitialized && !Wire.initialized) {
            _i2cErr = 4;
            initialized = false;
            return;
        }
        _i2cErr = mockI2cError;
        if (_i2cErr != 0) {
            initialized = false;
            return;
        }
        initialized = true;
        displayState = displayOn;
        if (backlightOn >= 0) {
            backlightState = (backlightOn != 0);
        }
        clear();
    }

    uint8_t lastError() const { return _i2cErr; }
    void clearError() { _i2cErr = 0; }

    void backlight() {
        if (!_checkBus()) return;
        backlightState = true;
    }
    void noBacklight() {
        if (!_checkBus()) return;
        backlightState = false;
    }
    void display() {
        if (!_checkBus()) return;
        displayState = true;
    }
    void noDisplay() {
        if (!_checkBus()) return;
        displayState = false;
    }

    void clear() {
        if (!_checkBus()) return;
        for (int r = 0; r < 4; r++) {
            memset(screen[r], ' ', 20);
            screen[r][20] = '\0';
        }
        cursorCol = 0;
        cursorRow = 0;
        clearCalls++;
    }

    void setCursor(uint8_t col, uint8_t row) {
        if (!_checkBus()) return;
        uint8_t maxCol = (_cols > 0) ? (uint8_t)(_cols - 1) : 0;
        cursorCol = (col < _cols) ? col : maxCol;
        cursorRow = (row < 4) ? row : 3;
    }

    size_t print(const char* s) {
        if (_i2cErr != 0) return 0;
        if (Wire.enforceInitialized && !Wire.initialized) {
            _i2cErr = 4;
            printCalls++;
            return 0;
        }
        if (mockI2cError != 0) {
            _i2cErr = mockI2cError;
            printCalls++;
            return 0;
        }
        printCalls++;
        if (!s || cursorRow >= 4) return 0;
        size_t written = 0;
        for (size_t i = 0; s[i] != '\0' && cursorCol < 20; i++) {
            screen[cursorRow][cursorCol++] = s[i];
            written++;
        }
        screen[cursorRow][20] = '\0';
        return written;
    }

    const char* getRow(uint8_t row) const {
        return (row < 4) ? screen[row] : "";
    }

    void createChar(uint8_t location, uint8_t charmap[]) { (void)location; (void)charmap; }

private:
    bool _checkBus() {
        if (_i2cErr != 0) return false;
        if (Wire.enforceInitialized && !Wire.initialized) {
            _i2cErr = 4;
            return false;
        }
        if (mockI2cError != 0) {
            _i2cErr = mockI2cError;
            return false;
        }
        return true;
    }
};

#endif // LiquidCrystal_I2C_h
