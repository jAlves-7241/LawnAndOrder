#pragma once
#include <Arduino.h>
#include "config.h"

// ISR-based rotary encoder driver.
// getRotation() and getClick() are the only methods needed in the main loop.

class Encoder {
public:
    Encoder(uint8_t pin_clk, uint8_t pin_dt, uint8_t pin_sw);
    ~Encoder();

    Encoder(const Encoder&) = delete;
    Encoder& operator=(const Encoder&) = delete;
    Encoder(Encoder&&) = delete;
    Encoder& operator=(Encoder&&) = delete;

    void begin();

    // Drains up to ±127 detents from the accumulated rotation delta since the last call
    // (any overflow remainder stays queued for subsequent calls).
    int8_t getRotation();

    // Returns true exactly once per physical click (debounced).
    bool getClick();

private:
    UNIT_TEST_FRIEND
    const uint8_t _clk, _dt, _sw;

    volatile int16_t _delta;    // int16 avoids ISR overflow on fast spins

    bool     _btn_prev;
    bool     _last_reading;
    bool     _attached;
    uint32_t _btn_last_ms;
    volatile uint8_t  _qem_state; // 2-bit Gray state: (clk << 1) | dt
    volatile int8_t   _qem_accum; // quarter-detent accumulator (±4 = 1 detent)
    volatile uint32_t _isr_seq;   // monotonic ISR counter for idle detent resync
    uint32_t _last_seq_seen;
    uint32_t _last_seq_ms;

    // Static ISR trampoline - only one Encoder instance is supported.
    static void   IRAM_ATTR _isr();
    static Encoder* volatile _inst;
};
