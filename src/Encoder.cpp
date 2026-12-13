#include "Encoder.h"
#include "log.h"
#include "i18n_serial.h"
#include <soc/gpio_struct.h>
#include <hal/gpio_ll.h>

#ifndef DRAM_ATTR
#define DRAM_ATTR
#endif

Encoder* volatile Encoder::_inst = nullptr;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

// Full 4-state Gray-code quadrature transition table kept in DRAM (IRAM-ISR safe).
// Index = (prev_state << 2) | cur_state, where state = (clk << 1) | dt.
// Preserves polarity: 11->10->00->01->11 (CLK falls with DT==0) yields +4 (+1 detent),
// 11->01->00->10->11 (CLK falls with DT==1) yields -4 (-1 detent).
static const DRAM_ATTR int8_t QEM_TABLE[16] = {
     0, +1, -1,  0,
    -1,  0,  0, +1,
    +1,  0,  0, -1,
     0, -1, +1,  0
};

// ─────────────────────────────────────────────────────────
Encoder::Encoder(uint8_t pin_clk, uint8_t pin_dt, uint8_t pin_sw)
    : _clk(pin_clk), _dt(pin_dt), _sw(pin_sw), _delta(0),
      _btn_prev(false), _last_reading(false), _attached(false), _btn_last_ms(0),
      _qem_state(0x03U), _qem_accum(0), _isr_seq(0),
      _last_seq_seen(0), _last_seq_ms(0)
{
}

Encoder::~Encoder() {
    if (_attached) {
        detachInterrupt(digitalPinToInterrupt(_clk));
        detachInterrupt(digitalPinToInterrupt(_dt));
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
        detachInterrupt(digitalPinToInterrupt(_dt));
        _attached = false;
    }

    const uint8_t initClk = (digitalRead(_clk) != LOW) ? 1U : 0U;
    const uint8_t initDt  = (digitalRead(_dt)  != LOW) ? 1U : 0U;

    portENTER_CRITICAL(&mux);
    _inst = this;
    _delta = 0;
    _qem_state = (uint8_t)((initClk << 1) | initDt);
    _qem_accum = 0;
    _isr_seq = 0;
    portEXIT_CRITICAL(&mux);
    _last_seq_seen = 0;
    _last_seq_ms = millis();

    attachInterrupt(digitalPinToInterrupt(_clk), _isr, CHANGE);
    attachInterrupt(digitalPinToInterrupt(_dt),  _isr, CHANGE);
    _attached = true;
}

void IRAM_ATTR Encoder::_isr() {
    portENTER_CRITICAL_ISR(&mux);
    Encoder* inst = _inst;
    if (!inst) {
        portEXIT_CRITICAL_ISR(&mux);
        return;
    }

    const uint8_t clk = (gpio_ll_get_level(&GPIO, (uint32_t)inst->_clk) != 0) ? 1U : 0U;
    const uint8_t dt  = (gpio_ll_get_level(&GPIO, (uint32_t)inst->_dt)  != 0) ? 1U : 0U;
    const uint8_t cur = (uint8_t)((clk << 1) | dt);
    const uint8_t idx = (uint8_t)(((inst->_qem_state & 0x03U) << 2) | cur);
    inst->_qem_state = cur;
    inst->_isr_seq = inst->_isr_seq + 1UL;

    const int8_t step = QEM_TABLE[idx];
    if (step != 0) {
        int8_t accum = (int8_t)(inst->_qem_accum + step);
        if (accum >= 4) {
            accum = (int8_t)(accum - 4);
            if (inst->_delta < 32000) inst->_delta = (int16_t)(inst->_delta + 1);
        } else if (accum <= -4) {
            accum = (int8_t)(accum + 4);
            if (inst->_delta > -32000) inst->_delta = (int16_t)(inst->_delta - 1);
        }
        inst->_qem_accum = accum;
    }
    portEXIT_CRITICAL_ISR(&mux);
}

int8_t Encoder::getRotation() {
    uint32_t nowMs = millis();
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
    const uint32_t seq = _isr_seq;
    const uint8_t state = _qem_state;
    const int8_t accum = _qem_accum;
    if (seq == _last_seq_seen) {
        if (state == 0x03U && accum != 0 && (nowMs - _last_seq_ms) >= 100UL) {
            _qem_accum = 0;
        }
    } else {
        _last_seq_seen = seq;
        _last_seq_ms = nowMs;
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
