#include <unity.h>
#include <algorithm>
#include <vector>
#include <utility>

#define ARDUINO 10819
#include "TestCommon.h"
#include "../../test/mocks/TestCommon.cpp"
#include "../../src/AppState.cpp"
#include "../../lib/LiquidCrystal_I2C/LiquidCrystal_I2C.h"
#include "../../lib/LiquidCrystal_I2C/LiquidCrystal_I2C.cpp"
#include "Display.h"
#include "../../src/Display.cpp"

namespace {

static const uint8_t TEST_LCD_ADDR = LCD_ADDR;

struct PcfCapture {
    std::vector<uint8_t> rawBytes;
    uint32_t txCount = 0;
    uint32_t failAfterTx = 0;   // 0 = never fail; N = fail on Nth tx and all subsequent
    uint8_t  failCode = 4;

    void reset() {
        rawBytes.clear();
        txCount = 0;
        failAfterTx = 0;
        failCode = 4;
    }
};

static PcfCapture gPcf;

static uint8_t mockPcfTx(uint8_t addr, const uint8_t* txBuf, size_t txLen) {
    if (addr != TEST_LCD_ADDR) return 2;
    const bool present = std::find(Wire.detectedAddresses.begin(),
                                   Wire.detectedAddresses.end(),
                                   addr) != Wire.detectedAddresses.end();
    if (!present) return 2;
    if (txLen == 0) return 0; // 0-byte presence probe ACK without latching data
    gPcf.txCount++;
    if (gPcf.failAfterTx > 0 && gPcf.txCount >= gPcf.failAfterTx) {
        return gPcf.failCode;
    }
    for (size_t i = 0; i < txLen; i++) {
        gPcf.rawBytes.push_back(txBuf[i]);
    }
    return 0;
}

// Reconstruct 4-bit HD44780 nibbles latched on En rising->falling transitions.
// Each pair is {rs_flag (0=cmd, 1=data), 4-bit high-aligned nibble}.
static std::vector<std::pair<uint8_t, uint8_t>> decodeLatchedNibbles(const std::vector<uint8_t>& raw) {
    std::vector<std::pair<uint8_t, uint8_t>> nibbles;
    bool prevEn = false;
    uint8_t latchedByte = 0;
    for (uint8_t b : raw) {
        bool en = (b & En) != 0;
        if (!prevEn && en) {
            latchedByte = b;
        } else if (prevEn && !en) {
            nibbles.push_back({ (uint8_t)(latchedByte & Rs), (uint8_t)(latchedByte & 0xF0U) });
        }
        prevEn = en;
    }
    return nibbles;
}

// Combine consecutive nibbles starting at startIdx into full 8-bit HD44780 transfers.
static std::vector<std::pair<uint8_t, uint8_t>> decodeBytesFrom(
        const std::vector<std::pair<uint8_t, uint8_t>>& nibbles, size_t startIdx) {
    std::vector<std::pair<uint8_t, uint8_t>> out;
    for (size_t i = startIdx; i + 1 < nibbles.size(); i += 2) {
        uint8_t rs = nibbles[i].first;
        uint8_t val = (uint8_t)(nibbles[i].second | (nibbles[i + 1].second >> 4));
        out.push_back({ rs, val });
    }
    return out;
}

} // namespace

void setUp(void) {
    resetAllTestMocks();
    gPcf.reset();
    Wire.setSlaveHandlers(TEST_LCD_ADDR, mockPcfTx, nullptr);
}

void tearDown(void) {
    Wire.setSlaveHandlers(TEST_LCD_ADDR, nullptr, nullptr);
}

void test_lcd_init_fast_abort_on_nack_and_wire_begin_control(void) {
    // 1. Disconnected PCF8574 (NACK on probe) fast-aborts without 50ms/10ms stalls or Wire.begin()
    LiquidCrystal_I2C lcd(TEST_LCD_ADDR, 20, 4);
    uint32_t msBefore = millis();
    uint32_t usBefore = micros();

    lcd.init();
    TEST_ASSERT_EQUAL_UINT8(2, lcd.lastError());
    TEST_ASSERT_EQUAL_UINT32(0, Wire.beginCalls);
    TEST_ASSERT_EQUAL_UINT32(0, gPcf.txCount);
    TEST_ASSERT_EQUAL_UINT32(msBefore, millis());
    TEST_ASSERT_EQUAL_UINT32(usBefore, micros());

    // Explicit init(false) and oled_init() also leave Wire untouched
    lcd.init(false);
    TEST_ASSERT_EQUAL_UINT8(2, lcd.lastError());
    TEST_ASSERT_EQUAL_UINT32(0, Wire.beginCalls);

    lcd.oled_init();
    TEST_ASSERT_EQUAL_UINT8(2, lcd.lastError());
    TEST_ASSERT_EQUAL_UINT32(0, Wire.beginCalls);

    // 2. Explicit init(true) calls Wire.begin() once (for standalone sketches)
    lcd.init(true);
    TEST_ASSERT_EQUAL_UINT8(2, lcd.lastError());
    TEST_ASSERT_EQUAL_UINT32(1, Wire.beginCalls);
    TEST_ASSERT_EQUAL_UINT32(msBefore, millis());
}

void test_lcd_init_4bit_sequence_commands_and_backlight_flag(void) {
    Wire.detectedAddresses.push_back(TEST_LCD_ADDR);
    LiquidCrystal_I2C lcd(TEST_LCD_ADDR, 20, 4);

    uint32_t msBefore = millis();
    lcd.init(false);
    TEST_ASSERT_EQUAL_UINT8(0, lcd.lastError());
    TEST_ASSERT_EQUAL_UINT32(0, Wire.beginCalls);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(60, millis() - msBefore); // 50ms + 10ms init delays

    // First 4 latched nibbles must be the HD44780 4-bit reset sequence: 0x30, 0x30, 0x30, 0x20
    auto initNibbles = decodeLatchedNibbles(gPcf.rawBytes);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(14, (uint32_t)initNibbles.size());
    TEST_ASSERT_EQUAL_HEX8(0x30, initNibbles[0].second);
    TEST_ASSERT_EQUAL_HEX8(0x30, initNibbles[1].second);
    TEST_ASSERT_EQUAL_HEX8(0x30, initNibbles[2].second);
    TEST_ASSERT_EQUAL_HEX8(0x20, initNibbles[3].second);

    // Subsequent 8-bit init commands (HD44780 Figure 24):
    // FunctionSet(0x28), DisplayOff(0x08), Clear(0x01), EntryMode(0x06), DisplayOn(0x0C)
    auto initCmds = decodeBytesFrom(initNibbles, 4);
    TEST_ASSERT_EQUAL_UINT32(5, (uint32_t)initCmds.size());
    TEST_ASSERT_EQUAL_UINT8(0, initCmds[0].first);
    TEST_ASSERT_EQUAL_HEX8(LCD_FUNCTIONSET | LCD_4BITMODE | LCD_2LINE | LCD_5x8DOTS, initCmds[0].second);
    TEST_ASSERT_EQUAL_HEX8(LCD_DISPLAYCONTROL | LCD_DISPLAYOFF | LCD_CURSOROFF | LCD_BLINKOFF, initCmds[1].second);
    TEST_ASSERT_EQUAL_HEX8(LCD_CLEARDISPLAY, initCmds[2].second);
    TEST_ASSERT_EQUAL_HEX8(LCD_ENTRYMODESET | LCD_ENTRYLEFT | LCD_ENTRYSHIFTDECREMENT, initCmds[3].second);
    TEST_ASSERT_EQUAL_HEX8(LCD_DISPLAYCONTROL | LCD_DISPLAYON | LCD_CURSOROFF | LCD_BLINKOFF, initCmds[4].second);

    // Enable backlight and print text; verify LCD_BACKLIGHT bit is set on every single expander write
    gPcf.reset();
    lcd.backlight();
    lcd.setCursor(5, 1);
    size_t written = lcd.print("Hi!");
    TEST_ASSERT_EQUAL_UINT32(3, (uint32_t)written);
    TEST_ASSERT_EQUAL_UINT8(0, lcd.lastError());
    TEST_ASSERT_FALSE(gPcf.rawBytes.empty());
    for (uint8_t b : gPcf.rawBytes) {
        TEST_ASSERT_TRUE((b & LCD_BACKLIGHT) != 0);
        TEST_ASSERT_TRUE((b & Rw) == 0);
    }

    auto textTransfers = decodeBytesFrom(decodeLatchedNibbles(gPcf.rawBytes), 0);
    TEST_ASSERT_EQUAL_UINT32(4, (uint32_t)textTransfers.size());
    TEST_ASSERT_EQUAL_UINT8(0, textTransfers[0].first);
    TEST_ASSERT_EQUAL_HEX8(LCD_SETDDRAMADDR | (5 + 0x40), textTransfers[0].second);
    TEST_ASSERT_EQUAL_UINT8(Rs, textTransfers[1].first);
    TEST_ASSERT_EQUAL_CHAR('H', (char)textTransfers[1].second);
    TEST_ASSERT_EQUAL_UINT8(Rs, textTransfers[2].first);
    TEST_ASSERT_EQUAL_CHAR('i', (char)textTransfers[2].second);
    TEST_ASSERT_EQUAL_UINT8(Rs, textTransfers[3].first);
    TEST_ASSERT_EQUAL_CHAR('!', (char)textTransfers[3].second);

    // noBacklight() clears LCD_BACKLIGHT bit and keeps it clear on subsequent commands
    gPcf.reset();
    lcd.noBacklight();
    lcd.noDisplay();
    lcd.display();
    TEST_ASSERT_EQUAL_UINT8(0, lcd.lastError());
    TEST_ASSERT_FALSE(gPcf.rawBytes.empty());
    for (uint8_t b : gPcf.rawBytes) {
        TEST_ASSERT_TRUE((b & LCD_BACKLIGHT) == 0);
    }
}

void test_lcd_mid_print_i2c_error_short_circuits_and_clear_error(void) {
    Wire.detectedAddresses.push_back(TEST_LCD_ADDR);
    LiquidCrystal_I2C lcd(TEST_LCD_ADDR, 20, 4);
    lcd.init(false);
    lcd.backlight();
    TEST_ASSERT_EQUAL_UINT8(0, lcd.lastError());

    // Each character sends 2 nibbles * 3 expanderWrites = 6 I2C transactions.
    // Fail on the 8th transaction (during the 2nd char 'e' of "Hello World"):
    // char 0 ('H') succeeds (tx 1..6), char 1 ('e') fails at tx 8 and aborts immediately!
    gPcf.reset();
    gPcf.failAfterTx = 8;
    gPcf.failCode = 4;

    size_t written = lcd.print("Hello World");
    TEST_ASSERT_EQUAL_UINT32(1, (uint32_t)written);
    TEST_ASSERT_EQUAL_UINT8(4, lcd.lastError());
    TEST_ASSERT_EQUAL_UINT32(8, gPcf.txCount); // ZERO extra I2C transactions for remaining 9 chars!

    // Subsequent commands/writes remain short-circuited while _i2cErr != 0
    lcd.setCursor(0, 2);
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)lcd.print("Skipped"));
    TEST_ASSERT_EQUAL_UINT32(8, gPcf.txCount);

    // clearError() + bus recovery resumes normal printing
    gPcf.reset();
    lcd.clearError();
    TEST_ASSERT_EQUAL_UINT8(0, lcd.lastError());
    lcd.setCursor(2, 2);
    TEST_ASSERT_EQUAL_UINT32(2, (uint32_t)lcd.print("OK"));
    TEST_ASSERT_EQUAL_UINT8(0, lcd.lastError());

    auto transfers = decodeBytesFrom(decodeLatchedNibbles(gPcf.rawBytes), 0);
    TEST_ASSERT_EQUAL_UINT32(3, (uint32_t)transfers.size());
    TEST_ASSERT_EQUAL_HEX8(LCD_SETDDRAMADDR | (2 + 0x14), transfers[0].second);
    TEST_ASSERT_EQUAL_CHAR('O', (char)transfers[1].second);
    TEST_ASSERT_EQUAL_CHAR('K', (char)transfers[2].second);
}

void test_lcd_set_cursor_bounds_uninitialized_guard_and_create_char(void) {
    Wire.detectedAddresses.push_back(TEST_LCD_ADDR);
    LiquidCrystal_I2C lcd(TEST_LCD_ADDR, 20, 4);

    // 1. Before init() (_numlines == 0), setCursor() must be a safe no-op (no underflow / no I2C writes)
    lcd.setCursor(0, 0);
    TEST_ASSERT_EQUAL_UINT32(0, gPcf.txCount);

    // 2. After init(), out-of-range row clamps cleanly to row 3 (DDRAM offset 0x54)
    lcd.init(false);
    gPcf.reset();
    lcd.setCursor(1, 99);
    auto cursorCmd = decodeBytesFrom(decodeLatchedNibbles(gPcf.rawBytes), 0);
    TEST_ASSERT_EQUAL_UINT32(1, (uint32_t)cursorCmd.size());
    TEST_ASSERT_EQUAL_UINT8(0, cursorCmd[0].first);
    TEST_ASSERT_EQUAL_HEX8(LCD_SETDDRAMADDR | (1 + 0x54), cursorCmd[0].second);

    // 3. createChar() (both RAM and PROGMEM overloads) masks slot to 0..7 and writes 8 rows
    uint8_t glyph[8] = { 0x04, 0x0E, 0x0E, 0x0E, 0x1F, 0x00, 0x04, 0x00 };
    gPcf.reset();
    lcd.createChar(9, glyph); // 9 & 0x7 == 1 -> CGRAM 0x48
    auto cgram = decodeBytesFrom(decodeLatchedNibbles(gPcf.rawBytes), 0);
    TEST_ASSERT_EQUAL_UINT32(9, (uint32_t)cgram.size());
    TEST_ASSERT_EQUAL_UINT8(0, cgram[0].first);
    TEST_ASSERT_EQUAL_HEX8(LCD_SETCGRAMADDR | (1 << 3), cgram[0].second);
    for (int i = 0; i < 8; i++) {
        TEST_ASSERT_EQUAL_UINT8(Rs, cgram[i + 1].first);
        TEST_ASSERT_EQUAL_HEX8(glyph[i], cgram[i + 1].second);
    }

    const char progGlyph[8] = { 0x01, 0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02 };
    gPcf.reset();
    lcd.createChar(2, progGlyph);
    auto progCgram = decodeBytesFrom(decodeLatchedNibbles(gPcf.rawBytes), 0);
    TEST_ASSERT_EQUAL_UINT32(9, (uint32_t)progCgram.size());
    TEST_ASSERT_EQUAL_HEX8(LCD_SETCGRAMADDR | (2 << 3), progCgram[0].second);
    TEST_ASSERT_EQUAL_HEX8(0x01, progCgram[1].second);
    TEST_ASSERT_EQUAL_HEX8(0x02, progCgram[8].second);

    // 4. init(false, false, 0) keeps LCD_DISPLAYOFF and LCD_NOBACKLIGHT during init (zero flash even after backlight ON)
    lcd.backlight();
    gPcf.reset();
    lcd.init(false, false, 0);
    TEST_ASSERT_EQUAL_UINT8(0, lcd.lastError());
    TEST_ASSERT_FALSE(gPcf.rawBytes.empty());
    for (uint8_t b : gPcf.rawBytes) {
        TEST_ASSERT_TRUE((b & LCD_BACKLIGHT) == 0);
    }
    auto sleepCmds = decodeBytesFrom(decodeLatchedNibbles(gPcf.rawBytes), 4);
    TEST_ASSERT_EQUAL_UINT32(4, (uint32_t)sleepCmds.size());
    TEST_ASSERT_EQUAL_HEX8(LCD_DISPLAYCONTROL | LCD_DISPLAYOFF | LCD_CURSOROFF | LCD_BLINKOFF, sleepCmds[1].second);

    // 4b. Direct begin() resets stale _i2cErr and _displayfunction
    gPcf.reset();
    gPcf.failAfterTx = 1;
    lcd.backlight();
    TEST_ASSERT_NOT_EQUAL(0, lcd.lastError());
    gPcf.reset();
    lcd.begin(20, 4);
    TEST_ASSERT_EQUAL_UINT8(0, lcd.lastError());
    TEST_ASSERT_FALSE(gPcf.rawBytes.empty());

    // 5. setCursor() clamps out-of-range column to _cols - 1
    gPcf.reset();
    lcd.setCursor(99, 1);
    auto colClampCmd = decodeBytesFrom(decodeLatchedNibbles(gPcf.rawBytes), 0);
    TEST_ASSERT_EQUAL_UINT32(1, (uint32_t)colClampCmd.size());
    TEST_ASSERT_EQUAL_HEX8(LCD_SETDDRAMADDR | (19 + 0x40), colClampCmd[0].second);
}

void test_lcd_state_rollback_on_i2c_error_preserves_backlight_and_display(void) {
    Wire.detectedAddresses.push_back(TEST_LCD_ADDR);
    LiquidCrystal_I2C lcd(TEST_LCD_ADDR, 20, 4);
    lcd.init(false, true);
    lcd.backlight();
    TEST_ASSERT_EQUAL_UINT8(0, lcd.lastError());

    // 1. Failed noBacklight() must roll back _backlightval so subsequent prints keep LCD_BACKLIGHT ON
    gPcf.reset();
    gPcf.failAfterTx = 1;
    gPcf.failCode = 4;
    lcd.noBacklight();
    TEST_ASSERT_EQUAL_UINT8(4, lcd.lastError());

    gPcf.reset();
    lcd.clearError();
    lcd.setCursor(0, 0);
    TEST_ASSERT_EQUAL_UINT32(2, (uint32_t)lcd.print("OK"));
    TEST_ASSERT_EQUAL_UINT8(0, lcd.lastError());
    TEST_ASSERT_FALSE(gPcf.rawBytes.empty());
    for (uint8_t b : gPcf.rawBytes) {
        TEST_ASSERT_TRUE((b & LCD_BACKLIGHT) != 0);
    }

    // 2. Failed noDisplay() must roll back _displaycontrol so a subsequent cursor() keeps LCD_DISPLAYON set
    gPcf.reset();
    gPcf.failAfterTx = 1;
    lcd.noDisplay();
    TEST_ASSERT_EQUAL_UINT8(4, lcd.lastError());

    gPcf.reset();
    lcd.clearError();
    lcd.cursor();
    TEST_ASSERT_EQUAL_UINT8(0, lcd.lastError());
    auto ctrlCmds = decodeBytesFrom(decodeLatchedNibbles(gPcf.rawBytes), 0);
    TEST_ASSERT_EQUAL_UINT32(1, (uint32_t)ctrlCmds.size());
    TEST_ASSERT_EQUAL_HEX8(LCD_DISPLAYCONTROL | LCD_DISPLAYON | LCD_CURSORON | LCD_BLINKOFF, ctrlCmds[0].second);

    // 3. Failed backlight() from dark state must roll back _backlightval to LCD_NOBACKLIGHT
    lcd.noBacklight();
    TEST_ASSERT_EQUAL_UINT8(0, lcd.lastError());
    gPcf.reset();
    gPcf.failAfterTx = 1;
    lcd.backlight();
    TEST_ASSERT_EQUAL_UINT8(4, lcd.lastError());

    gPcf.reset();
    lcd.clearError();
    lcd.setCursor(0, 1);
    TEST_ASSERT_EQUAL_UINT8(0, lcd.lastError());
    TEST_ASSERT_FALSE(gPcf.rawBytes.empty());
    for (uint8_t b : gPcf.rawBytes) {
        TEST_ASSERT_TRUE((b & LCD_BACKLIGHT) == 0);
    }

    // 4. [F16] Failed final LCD_DISPLAYON inside begin() must roll back _displaycontrol to LCD_DISPLAYOFF
    LiquidCrystal_I2C lcd2(TEST_LCD_ADDR, 20, 4);
    gPcf.reset();
    lcd2.init(false, true);
    TEST_ASSERT_EQUAL_UINT8(0, lcd2.lastError());
    const uint32_t totalInitTx = gPcf.txCount;
    TEST_ASSERT_GREATER_THAN_UINT32(6, totalInitTx);

    // Fail on the very last I2C byte of begin(displayOn=true) (inside final LCD_DISPLAYON command)
    LiquidCrystal_I2C lcd3(TEST_LCD_ADDR, 20, 4);
    gPcf.reset();
    gPcf.failAfterTx = totalInitTx;
    gPcf.failCode = 4;
    lcd3.init(false, true);
    TEST_ASSERT_EQUAL_UINT8(4, lcd3.lastError());

    // Subsequent cursor() must send LCD_DISPLAYOFF (rolled back) rather than stale LCD_DISPLAYON
    gPcf.reset();
    lcd3.clearError();
    lcd3.cursor();
    TEST_ASSERT_EQUAL_UINT8(0, lcd3.lastError());
    auto rbCmds = decodeBytesFrom(decodeLatchedNibbles(gPcf.rawBytes), 0);
    TEST_ASSERT_EQUAL_UINT32(1, (uint32_t)rbCmds.size());
    TEST_ASSERT_EQUAL_HEX8(LCD_DISPLAYCONTROL | LCD_DISPLAYOFF | LCD_CURSORON | LCD_BLINKOFF, rbCmds[0].second);
}

static uint32_t _dispErrCbCalls = 0;
static void testDispErrCb() {
    _dispErrCbCalls++;
}

void test_display_real_lcd_wire_integration_delta_fault_and_recover(void) {
    // End-to-end integration: real Display.cpp -> real lib/LiquidCrystal_I2C.cpp -> Wire -> PCF8574
    Wire.enforceInitialized = true;
    Wire.begin();
    Wire.detectedAddresses.push_back(TEST_LCD_ADDR);
    _dispErrCbCalls = 0;

    Display disp;
    disp.setErrorCallback(testDispErrCb);
    disp.begin();
    TEST_ASSERT_FALSE(disp.hasBusFault());
    TEST_ASSERT_TRUE(disp.isBacklightOn());

    // Verify 4-bit HD44780 reset nibbles were sent by Display::begin()
    auto initNibbles = decodeLatchedNibbles(gPcf.rawBytes);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(14, (uint32_t)initNibbles.size());
    TEST_ASSERT_EQUAL_HEX8(0x30, initNibbles[0].second);
    TEST_ASSERT_EQUAL_HEX8(0x20, initNibbles[3].second);

    // 1. setRows() writes all 4 rows with exact DDRAM offsets (0x00, 0x40, 0x14, 0x54) and backlight ON
    gPcf.reset();
    disp.setRows("Row0", "Row1", "Row2", "Row3");
    TEST_ASSERT_FALSE(disp.hasBusFault());
    auto frameBytes = decodeBytesFrom(decodeLatchedNibbles(gPcf.rawBytes), 0);
    // 4 rows * (1 setCursor cmd + 20 data chars) = 84 HD44780 bytes
    TEST_ASSERT_EQUAL_UINT32(84, (uint32_t)frameBytes.size());
    TEST_ASSERT_EQUAL_HEX8(LCD_SETDDRAMADDR | 0x00, frameBytes[0].second);
    TEST_ASSERT_EQUAL_CHAR('R', (char)frameBytes[1].second);
    TEST_ASSERT_EQUAL_CHAR('0', (char)frameBytes[4].second);
    TEST_ASSERT_EQUAL_HEX8(LCD_SETDDRAMADDR | 0x40, frameBytes[21].second);
    TEST_ASSERT_EQUAL_HEX8(LCD_SETDDRAMADDR | 0x14, frameBytes[42].second);
    TEST_ASSERT_EQUAL_HEX8(LCD_SETDDRAMADDR | 0x54, frameBytes[63].second);
    for (uint8_t b : gPcf.rawBytes) {
        TEST_ASSERT_TRUE((b & LCD_BACKLIGHT) != 0);
    }

    // 2. Identical setRows() emits ZERO I2C transactions (shadow delta dedup)
    gPcf.reset();
    disp.setRows("Row0", "Row1", "Row2", "Row3");
    TEST_ASSERT_EQUAL_UINT32(0, gPcf.txCount);

    // 3. Partial row update emits ONLY row 1 changed column span ("Changed1" = cols 0..7 -> 1 setCursor + 8 chars = 9 bytes)
    gPcf.reset();
    disp.setRows(nullptr, "Changed1", nullptr, nullptr);
    auto deltaBytes = decodeBytesFrom(decodeLatchedNibbles(gPcf.rawBytes), 0);
    TEST_ASSERT_EQUAL_UINT32(9, (uint32_t)deltaBytes.size());
    TEST_ASSERT_EQUAL_HEX8(LCD_SETDDRAMADDR | 0x40, deltaBytes[0].second);
    TEST_ASSERT_EQUAL_CHAR('C', (char)deltaBytes[1].second);
    TEST_ASSERT_EQUAL_CHAR('1', (char)deltaBytes[8].second);

    // 4. Mid-frame I2C fault trips hasBusFault(); 3 consecutive failures invoke recovery callback,
    //    and recover() re-runs real 4-bit HD44780 init + flushes all 4 shadow rows coherently
    gPcf.reset();
    gPcf.failAfterTx = 10; // fail midway through row 2 write
    gPcf.failCode = 4;
    disp.setRows(nullptr, nullptr, "FaultRow2", "FaultRow3");
    TEST_ASSERT_TRUE(disp.hasBusFault());
    // 2 more failed retries across cooldown reach the 3-error recovery threshold
    for (int retry = 0; retry < 2; retry++) {
        advanceMockMillis(1100);
        gPcf.reset();
        gPcf.failAfterTx = 1;
        gPcf.failCode = 4;
        disp.sync();
    }
    TEST_ASSERT_EQUAL_UINT32(1, _dispErrCbCalls);

    // Bus recovers: recover() re-runs real 4-bit HD44780 init and flushes all 4 shadow rows coherently
    gPcf.reset();
    disp.recover();
    TEST_ASSERT_FALSE(disp.hasBusFault());
    auto recNibbles = decodeLatchedNibbles(gPcf.rawBytes);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(14 + 84 * 2, (uint32_t)recNibbles.size());
    TEST_ASSERT_EQUAL_HEX8(0x30, recNibbles[0].second);
    TEST_ASSERT_EQUAL_HEX8(0x20, recNibbles[3].second);

    // 5. backlightOff() + displayOff() emit LCD_NOBACKLIGHT and LCD_DISPLAYOFF over real PCF8574 I2C
    gPcf.reset();
    disp.backlightOff();
    TEST_ASSERT_FALSE(disp.isBacklightOn());
    for (uint8_t b : gPcf.rawBytes) {
        TEST_ASSERT_TRUE((b & LCD_BACKLIGHT) == 0);
    }
    gPcf.reset();
    disp.displayOff();
    TEST_ASSERT_FALSE(disp.isDisplayOn());
    auto sleepCmds = decodeBytesFrom(decodeLatchedNibbles(gPcf.rawBytes), 0);
    TEST_ASSERT_EQUAL_UINT32(1, (uint32_t)sleepCmds.size());
    TEST_ASSERT_EQUAL_HEX8(LCD_DISPLAYCONTROL | LCD_DISPLAYOFF | LCD_CURSOROFF | LCD_BLINKOFF, sleepCmds[0].second);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_lcd_init_fast_abort_on_nack_and_wire_begin_control);
    RUN_TEST(test_lcd_init_4bit_sequence_commands_and_backlight_flag);
    RUN_TEST(test_lcd_mid_print_i2c_error_short_circuits_and_clear_error);
    RUN_TEST(test_lcd_set_cursor_bounds_uninitialized_guard_and_create_char);
    RUN_TEST(test_lcd_state_rollback_on_i2c_error_preserves_backlight_and_display);
    RUN_TEST(test_display_real_lcd_wire_integration_delta_fault_and_recover);
    return UNITY_END();
}
