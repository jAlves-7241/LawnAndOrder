#include <unity.h>
#include "TestCommon.h"
#include "../../test/mocks/TestCommon.cpp"
#include "../../src/AppState.cpp"

#include "Encoder.h"

#include "../../src/Encoder.cpp"

static Encoder encoder(PIN_CLK, PIN_DT, PIN_SW);

struct UnitTestAccess {
static void setUpImpl(void) {
    resetAllTestMocks();
    digitalWrite(PIN_CLK, HIGH);
    digitalWrite(PIN_DT, HIGH);
    digitalWrite(PIN_SW, HIGH);
    encoder.begin();
    encoder._delta = 0;
}

static void test_encoder_click_debounce_and_single_trigger(void) {
    // Initial state: button released (HIGH)
    TEST_ASSERT_FALSE(encoder.getClick());

    // 1. Press button (goes LOW)
    digitalWrite(PIN_SW, LOW);

    // Immediate read (< DEBOUNCE_MS=50ms) -> must NOT trigger yet
    TEST_ASSERT_FALSE(encoder.getClick());

    // Advance 20ms (< 50ms) -> still false
    advanceMockMillis(20);
    TEST_ASSERT_FALSE(encoder.getClick());

    // Advance another 35ms (total 55ms > 50ms) -> triggers exactly once
    advanceMockMillis(35);
    TEST_ASSERT_TRUE(encoder.getClick());

    // While holding button down -> subsequent reads return false
    advanceMockMillis(100);
    TEST_ASSERT_FALSE(encoder.getClick());
    advanceMockMillis(500);
    TEST_ASSERT_FALSE(encoder.getClick());

    // 2. Release button (goes HIGH)
    digitalWrite(PIN_SW, HIGH);
    TEST_ASSERT_FALSE(encoder.getClick());
    advanceMockMillis(60);
    TEST_ASSERT_FALSE(encoder.getClick()); // Release must not fire a click

    // 3. Press again -> second click triggers after debounce
    digitalWrite(PIN_SW, LOW);
    TEST_ASSERT_FALSE(encoder.getClick());
    advanceMockMillis(60);
    TEST_ASSERT_TRUE(encoder.getClick());
}

static void driveQuadState(uint8_t clk, uint8_t dt) {
    digitalWrite(PIN_CLK, clk ? HIGH : LOW);
    digitalWrite(PIN_DT,  dt  ? HIGH : LOW);
    Encoder::_isr();
}

static void stepDetentCW() {
    // Forward (+1): 11 -> 10 -> 00 -> 01 -> 11 (CLK falls while DT == 0)
    driveQuadState(1, 0);
    driveQuadState(0, 0);
    driveQuadState(0, 1);
    driveQuadState(1, 1);
}

static void stepDetentCCW() {
    // Reverse (-1): 11 -> 01 -> 00 -> 10 -> 11 (CLK falls while DT == 1)
    driveQuadState(0, 1);
    driveQuadState(0, 0);
    driveQuadState(1, 0);
    driveQuadState(1, 1);
}

static void test_encoder_rotation_delta_and_clamping(void) {
    // Initial delta should be 0
    TEST_ASSERT_EQUAL_INT8(0, encoder.getRotation());

    // 1. Complete forward (+1) detent via 4-state Gray-code quadrature
    stepDetentCW();
    TEST_ASSERT_EQUAL_INT8(1, encoder.getRotation());
    // Second read should be 0 (resets on read)
    TEST_ASSERT_EQUAL_INT8(0, encoder.getRotation());

    // 2. Complete reverse (-1) detent via 4-state Gray-code quadrature
    stepDetentCCW();
    TEST_ASSERT_EQUAL_INT8(-1, encoder.getRotation());
    TEST_ASSERT_EQUAL_INT8(0, encoder.getRotation());

    // 3. Positive clamping (> 127) with preserved remainder
    encoder._delta = 150;
    int8_t rot = encoder.getRotation();
    TEST_ASSERT_EQUAL_INT8(127, rot);
    TEST_ASSERT_EQUAL_INT16(23, encoder._delta); // 150 - 127 = 23 remainder

    rot = encoder.getRotation();
    TEST_ASSERT_EQUAL_INT8(23, rot);
    TEST_ASSERT_EQUAL_INT16(0, encoder._delta);

    // 4. Negative clamping (< -127) with preserved remainder
    encoder._delta = -200;
    rot = encoder.getRotation();
    TEST_ASSERT_EQUAL_INT8(-127, rot);
    TEST_ASSERT_EQUAL_INT16(-73, encoder._delta); // -200 - (-127) = -73

    rot = encoder.getRotation();
    TEST_ASSERT_EQUAL_INT8(-73, rot);
    TEST_ASSERT_EQUAL_INT16(0, encoder._delta);
}

static void test_encoder_quadrature_bounce_and_emi_immunity(void) {
    encoder._delta = 0;

    // 1. Forward detent followed by rising-edge CLK contact bounce (11 -> 01 -> 11 -> 01 -> 11)
    //    Old single-edge FALLING decoder reversed this into -1; quadrature must stay +1.
    stepDetentCW();
    for (int i = 0; i < 4; i++) {
        advanceMockMicros(5000); // even well past old 2 ms lockout
        driveQuadState(0, 1);
        driveQuadState(1, 1);
    }
    TEST_ASSERT_EQUAL_INT8(1, encoder.getRotation());

    // 2. Mid-detent contact bounce on every edge still produces exactly +1
    driveQuadState(1, 0);
    driveQuadState(1, 1); // bounce back
    driveQuadState(1, 0);
    driveQuadState(0, 0);
    driveQuadState(1, 0); // bounce back
    driveQuadState(0, 0);
    driveQuadState(0, 1);
    driveQuadState(1, 1);
    TEST_ASSERT_EQUAL_INT8(1, encoder.getRotation());

    // 3. Narrow EMI glitch on CLK (already back HIGH when ISR reads, or single pulse 11->01->11)
    driveQuadState(1, 1); // glitch already gone
    TEST_ASSERT_EQUAL_INT8(0, encoder.getRotation());
    driveQuadState(0, 1);
    driveQuadState(1, 1);
    TEST_ASSERT_EQUAL_INT8(0, encoder.getRotation());

    // 4. Simultaneous 2-bit noise jump (11 -> 00 -> 11) is ignored by Gray table
    driveQuadState(0, 0);
    driveQuadState(1, 1);
    TEST_ASSERT_EQUAL_INT8(0, encoder.getRotation());

    // 5. Missed edge leaving _qem_accum non-zero at rest detent (0x03) resyncs after 100 ms idle
    driveQuadState(1, 0); // +1
    driveQuadState(0, 0); // +2
    driveQuadState(1, 1); // diagonal missed edge back to rest detent: _qem_accum stays +2
    TEST_ASSERT_EQUAL_UINT8(0x03U, encoder._qem_state);
    TEST_ASSERT_EQUAL_INT8(2, encoder._qem_accum);
    TEST_ASSERT_EQUAL_INT8(0, encoder.getRotation()); // records _last_seq_seen
    advanceMockMillis(100);
    TEST_ASSERT_EQUAL_INT8(0, encoder.getRotation()); // idle >= 100 ms at detent -> resyncs to 0
    TEST_ASSERT_EQUAL_INT8(0, encoder._qem_accum);
}

static void test_encoder_begin_resets_isr_and_accepts_early_boot_pulse(void) {
    // Simulate boot at micros() = 500 with stale _delta and _qem_accum
    setMockMillis(50);
    setMockMicros(500);
    encoder._delta = 42;
    encoder._qem_accum = 3;
    digitalWrite(PIN_CLK, HIGH);
    digitalWrite(PIN_DT, HIGH);

    encoder.begin();
    TEST_ASSERT_EQUAL_INT16(0, encoder._delta);
    TEST_ASSERT_EQUAL_UINT8(0x03U, encoder._qem_state);
    TEST_ASSERT_EQUAL_INT8(0, encoder._qem_accum);

    // Complete detent immediately at boot (micros=500) must be accepted cleanly
    stepDetentCW();
    TEST_ASSERT_EQUAL_INT16(1, encoder._delta);

    // Partial half-detent that returns to rest produces 0 net delta
    driveQuadState(1, 0);
    driveQuadState(0, 0);
    driveQuadState(1, 0);
    driveQuadState(1, 1);
    TEST_ASSERT_EQUAL_INT16(1, encoder._delta);

    // Stuck button at boot (PIN_SW held LOW) logs TXT_LOG_BTN_STUCK_BOOT
    digitalWrite(PIN_SW, LOW);
    Serial.reset();
    uint32_t usBeforeBegin = micros();
    encoder.begin();
    TEST_ASSERT_TRUE(encoder._btn_prev);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(50UL, micros() - usBeforeBegin); // pull-up settling delay
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_BTN_STUCK_BOOT) != std::string::npos);
#endif

    // Unstarted temporary Encoder must NOT hijack _inst or detach active instance on destruction
    {
        Encoder unstarted(PIN_CLK, PIN_DT, PIN_SW);
        TEST_ASSERT_EQUAL_PTR(&encoder, Encoder::_inst);
        TEST_ASSERT_FALSE(unstarted._attached);
    }
    TEST_ASSERT_EQUAL_PTR(&encoder, Encoder::_inst);

    // Verify attachInterrupt registered both quadrature pins with CHANGE mode
    TEST_ASSERT_TRUE(_mock_isr_attached[PIN_CLK]);
    TEST_ASSERT_TRUE(_mock_isr_attached[PIN_DT]);
    TEST_ASSERT_EQUAL_INT(CHANGE, _mock_isr_mode[PIN_CLK]);
    TEST_ASSERT_EQUAL_INT(CHANGE, _mock_isr_mode[PIN_DT]);

    // Active temporary Encoder's destructor clears _inst safely and detaches both interrupts
    digitalWrite(PIN_SW, HIGH);
    {
        Encoder tempEnc(PIN_CLK, PIN_DT, PIN_SW);
        tempEnc.begin();
        TEST_ASSERT_EQUAL_PTR(&tempEnc, Encoder::_inst);
        TEST_ASSERT_TRUE(tempEnc._attached);
        TEST_ASSERT_TRUE(_mock_isr_attached[PIN_CLK]);
        TEST_ASSERT_TRUE(_mock_isr_attached[PIN_DT]);
    }
    TEST_ASSERT_NULL(Encoder::_inst);
    TEST_ASSERT_FALSE(_mock_isr_attached[PIN_CLK]);
    TEST_ASSERT_FALSE(_mock_isr_attached[PIN_DT]);
    Encoder::_isr(); // must be a safe no-op when _inst == nullptr
    encoder.begin();
    TEST_ASSERT_EQUAL_PTR(&encoder, Encoder::_inst);
    TEST_ASSERT_TRUE(_mock_isr_attached[PIN_CLK]);
    TEST_ASSERT_TRUE(_mock_isr_attached[PIN_DT]);
}

};

void setUp(void) { UnitTestAccess::setUpImpl(); }
void tearDown(void) {}

int main(void) {
    UNITY_BEGIN();
    RUN_UT(test_encoder_click_debounce_and_single_trigger);
    RUN_UT(test_encoder_rotation_delta_and_clamping);
    RUN_UT(test_encoder_quadrature_bounce_and_emi_immunity);
    RUN_UT(test_encoder_begin_resets_isr_and_accepts_early_boot_pulse);
    return UNITY_END();
}
