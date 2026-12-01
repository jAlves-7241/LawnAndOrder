#include "Encoder.h"
#include "log.h"
#include "i18n.h"
#include <esp_timer.h>
#include <soc/gpio_struct.h>
#include <hal/gpio_ll.h>

Encoder* volatile Encoder::_inst = nullptr;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

// ─────────────────────────────────────────────────────────
Encoder::Encoder(uint8_t pin_clk, uint8_t pin_dt, uint8_t pin_sw)
    : _clk(pin_clk), _dt(pin_dt), _sw(pin_sw), _delta(0),
      _btn_prev(false), _last_reading(false), _attached(false), _btn_last_ms(0),
      _last_isr_us(0), _has_last_isr(false)
{
}

Encoder::~Encoder() {
    if (_attached) {
        detachInterrupt(digitalPinToInterrupt(_clk));
        _attached = false;
    }
    portENTER_CRITICAL(&mux);
    if (_inst == this) {
        _inst = nullptr;
    }
    portEXIT_CRITICAL(&mux);
}

void Encoder::begin() {
    pinMode(_clk, INPUT_PULLUP);
    pinMode(_dt,  INPUT_PULLUP);
    pinMode(_sw,  INPUT_PULLUP);
    delayMicroseconds(50); // Allow internal pull-up to charge wire/RC capacitance before sampling

    _btn_prev = (digitalRead(_sw) == LOW);
    _last_reading = _btn_prev;
    _btn_last_ms = millis();
    if (_btn_prev) {
        LOG_W(TXT_LOG_TAG_SYS, TXT_LOG_BTN_STUCK_BOOT);
    }

    if (_attached) {
        detachInterrupt(digitalPinToInterrupt(_clk));
        _attached = false;
    }

    portENTER_CRITICAL(&mux);
    _inst = this;
    _delta = 0;
    _last_isr_us = 0;
    _has_last_isr = false;
    portEXIT_CRITICAL(&mux);

    attachInterrupt(digitalPinToInterrupt(_clk), _isr, FALLING);
    _attached = true;
}

void IRAM_ATTR Encoder::_isr() {
    portENTER_CRITICAL_ISR(&mux);
    Encoder* inst = _inst;
    if (!inst) {
        portEXIT_CRITICAL_ISR(&mux);
        return;
    }

    uint64_t now_us = (uint64_t)esp_timer_get_time();
    if (inst->_has_last_isr && now_us >= inst->_last_isr_us &&
        (now_us - inst->_last_isr_us) < 2000ULL) {
        portEXIT_CRITICAL_ISR(&mux);
        return;
    }
    inst->_last_isr_us = now_us;
    inst->_has_last_isr = true;

    int16_t d = (gpio_ll_get_level(&GPIO, (uint32_t)inst->_dt) == 0) ? 1 : -1;
    if (d > 0) {
        if (inst->_delta < 32000) inst->_delta += d;
    } else {
        if (inst->_delta > -32000) inst->_delta += d;
    }
    portEXIT_CRITICAL_ISR(&mux);
}

int8_t Encoder::getRotation() {
    portENTER_CRITICAL(&mux);
    int16_t raw = _delta;
    if (raw > 127) {
        _delta = raw - 127;
        raw = 127;
    } else if (raw < -127) {
        _delta = raw + 127;
        raw = -127;
    } else {
        _delta = 0;
    }
    portEXIT_CRITICAL(&mux);

    return (int8_t)raw;
}

bool Encoder::getClick() {
    bool     reading = (digitalRead(_sw) == LOW);
    uint32_t now     = millis();

    if (reading != _last_reading) {
        _btn_last_ms = now;
    }

    if ((now - _btn_last_ms) > DEBOUNCE_MS) {
        if (reading != _btn_prev) {
            _btn_prev = reading;
            if (_btn_prev) {
                _last_reading = reading;
                return true;
            }
        }
    }

    _last_reading = reading;
    return false;
}
