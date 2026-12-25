#include "SystemBoot.h"
#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_task_wdt.h>
#include <Wire.h>
#include <RTClib.h>

#include "config.h"
#include "AppState.h"
#include "Display.h"
#include "Encoder.h"
#include "History.h"
#include "RTClock.h"
#include "Scheduler.h"
#include "Storage.h"
#include "Terminal.h"
#include "UI.h"
#include "WateringController.h"
#include "log.h"
#include "i18n_serial.h"

void initRelayPinsSafe() {
    // On Arduino-ESP32 Core 3.x (periman), digitalWrite() before pinMode() is ignored,
    // leaving GPIO.out at reset value 0 (LOW == RELAY_ON). Pre-load the hardware latch
    // via gpio_set_level() before enabling OUTPUT, then re-assert with digitalWrite().
    const uint8_t relayPins[NUM_ZONES] = {
        PIN_RELAY_1, PIN_RELAY_2, PIN_RELAY_3, PIN_RELAY_4
    };
    for (uint8_t i = 0; i < NUM_ZONES; i++) {
        gpio_set_level((gpio_num_t)relayPins[i], RELAY_OFF);
        pinMode(relayPins[i], OUTPUT);
        digitalWrite(relayPins[i], RELAY_OFF);
    }
}

bool clearI2CBus() {
    pinMode(PIN_SDA, INPUT_PULLUP); // SDA como entrada com pull-up
    // Pre-load SCL HIGH before enabling open-drain output so GPIO.out=0 cannot emit a LOW glitch
    gpio_set_level((gpio_num_t)PIN_SCL, 1);
    pinMode(PIN_SCL, OUTPUT_OPEN_DRAIN | PULLUP); // Open-drain com pull-up evita curto e linha flutuante
    digitalWrite(PIN_SCL, HIGH);

    delayMicroseconds(25);
    // Clock out any mid-byte slave (bounded to 9 total SCL clocks) and verify STOP
    // actually leaves SDA released. If a mid-read slave (e.g. DS3231) shifts out a 0
    // bit on the STOP's falling SCL edge, keep clocking until SDA releases and retry STOP.
    int clocks = 0;
    bool sdaHigh = false;
    while (true) {
        while (clocks < 9 && digitalRead(PIN_SDA) == LOW) {
            digitalWrite(PIN_SCL, LOW);
            delayMicroseconds(25);
            digitalWrite(PIN_SCL, HIGH);
            delayMicroseconds(25);
            clocks++;
        }

        // Generate STOP condition
        digitalWrite(PIN_SCL, LOW);
        delayMicroseconds(25);
        pinMode(PIN_SDA, OUTPUT_OPEN_DRAIN | PULLUP);
        digitalWrite(PIN_SDA, LOW);
        delayMicroseconds(25);
        digitalWrite(PIN_SCL, HIGH);
        delayMicroseconds(25);
        digitalWrite(PIN_SDA, HIGH);
        pinMode(PIN_SDA, INPUT_PULLUP);
        delayMicroseconds(25);

        sdaHigh = (digitalRead(PIN_SDA) == HIGH);
        if (sdaHigh || clocks >= 9) {
            break;
        }
        clocks++; // Falling SCL edge inside STOP clocked out a 0 bit from a mid-read slave
    }

    delayMicroseconds(2000);
    sdaHigh = (digitalRead(PIN_SDA) == HIGH);
    bool sclHigh = (digitalRead(PIN_SCL) == HIGH);
    if (!sdaHigh) {
        LOG_W(TXT_LOG_TAG_I2C, TXT_LOG_I2C_SDA_STUCK);
    }
    if (!sclHigh) {
        LOG_W(TXT_LOG_TAG_I2C, TXT_LOG_I2C_SCL_STUCK);
    }
    return sdaHigh && sclHigh;
}

void configureI2CTimeout() {
    Wire.setTimeOut(50);
}

void recoverI2CWith(Display& disp, RTClock& clk, I2CRecoveryState& state) {
    uint64_t now = getUptimeMs();
    if (state.hasRecovered && (now - state.lastRecoverMs) < 10000ULL) {
        disp.onRecoveryThrottled();
        clk.onRecoveryThrottled();
        return;
    }
    state.hasRecovered = true;
    state.lastRecoverMs = now;
    if (state.recoverCount < 0xFFFFFFFFUL) state.recoverCount++;
    recordI2cRecovery();
    esp_task_wdt_reset();
    LOG_W(TXT_LOG_TAG_I2C, TXT_LOG_I2C_REC_START);
    bool endOk = true;
    if (isI2cBusReady() || state.wireEndPending) {
        endOk = Wire.end();
        setI2cBusReady(false);
        state.wireEndPending = !endOk;
    }

    bool busOk = false;
    if (endOk) {
        busOk = clearI2CBus();

        bool wireOk = Wire.begin(PIN_SDA, PIN_SCL);
        setI2cBusReady(wireOk);
        busOk = busOk && wireOk;
        if (wireOk) {
            configureI2CTimeout();
            clk.begin();
            esp_task_wdt_reset();
            disp.recover();
        }
    }
    // Timeout ja configurado antes de clk.begin() e preservado por Display::_lcd.init(false)
    if (busOk) {
        LOG_I(TXT_LOG_TAG_I2C, TXT_LOG_I2C_REC_DONE);
    } else {
        LOG_E(TXT_LOG_TAG_I2C, TXT_LOG_I2C_REC_FAIL);
    }
}

void evaluateBootSuspension() {
    if (gState.suspended_until > 0) {
        if (!gState.rtc_valid) {
            // Transient RTC error: retain suspended_until so subsequent NVS saves do not wipe it.
            // Scheduler will evaluate expiration once RTC time is available.
            gState.suspended = true;
            LOG_W(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SUSP_KEPT_NO_CLK);
        } else if (gState.now.unix >= gState.suspended_until) {
            scheduler.markSlotsSuppressedUntil(gState.now.unix, gState.suspended_until);
            gState.suspended = false;
            gState.suspended_until = 0;
            storage.save();
            LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SUSP_EXP_CLR);
        } else {
            gState.suspended = true;
#if LOG_LEVEL >= LVL_INFO
            DateTime suspLocal = RTClock::utcToLocal(DateTime(gState.suspended_until));
            LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SUSP_BOOT_ACTIVE,
                  (int)suspLocal.year(), (int)suspLocal.month(),
                  (int)suspLocal.day(), (int)suspLocal.hour(),
                  (int)suspLocal.minute());
#endif
        }
    } else {
        gState.suspended = false;
    }
}

void bootSystem(const SystemBootContext& ctx) {
    resetI2cRecoveryCount();
    initRelayPinsSafe();

    initAppState();       // load firmware defaults into RAM

    storage.begin();      // open NVS namespace
    storage.load();       // overwrite defaults with persisted values

    esp_task_wdt_reset();
    history.begin();      // mount LittleFS, open/create history file
    esp_task_wdt_reset();

    clearI2CBus();
    const bool wireOk = Wire.begin(PIN_SDA, PIN_SCL);
    setI2cBusReady(wireOk);
    if (!wireOk) {
        LOG_E(TXT_LOG_TAG_I2C, TXT_LOG_I2C_REC_FAIL);
    } else {
        configureI2CTimeout();
    }
    delay(200);           // Allow LCD to boot fully

    if (ctx.afterI2cInit) {
        ctx.afterI2cInit();
    }

    esp_task_wdt_reset();
    ctx.display.begin();
    esp_task_wdt_reset();
    ctx.display.setErrorCallback(ctx.recoverI2c);
    ctx.encoder.begin();

    rtclock.setErrorCallback(ctx.recoverI2c);
    rtclock.begin();

    // Load persisted trigger guards before evaluating boot suspension so expired-suspension
    // suppression stamps merge into persisted guards before recovery checks next slot.
    scheduler.loadTriggers();
    evaluateBootSuspension();

    esp_task_wdt_reset();
    wateringCtrl.begin();

    scheduler.begin();    // computes next_hour/min from live RTC + current mode; reads wateringCtrl.isActive()
    ctx.ui.begin();
    terminal.begin();

    LOG_I(TXT_LOG_TAG_SYS, TXT_LOG_SYS_READY);
}

void tickSystem(UI& ui) {
    esp_task_wdt_reset();   // Alimentar o Watchdog em cada ciclo do loop
    rtclock.update();       // advances software clock once/sec and polls DS3231 every 30 s
    scheduler.update();     // checks trigger, advances next_*, fires watering
    ui.update();            // handles encoder, redraws LCD
    wateringCtrl.update();  // advances zone timer, drives relays
    history.update();       // processes background file rotations
    terminal.update();
    if (!ui.inSetup()) {
        storage.update();   // retries transient NVS config write failures
    }
}
