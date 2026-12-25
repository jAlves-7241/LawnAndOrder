#include <unity.h>
#include "TestCommon.h"
#include "../../test/mocks/TestCommon.cpp"
#include "../../src/AppState.cpp"
#include "../../src/Storage.cpp"
#include "../../src/RTClock.cpp"
#include "../../src/History.cpp"

#include "WateringController.h"
#include "Scheduler.h"

#include "../../src/WateringController.cpp"
#include "../../src/Scheduler.cpp"

void setUp(void) {
    resetAllTestMocks();
    gState.rtc_valid = true;
    gState.setup_done = true;
    rtclock = RTClock();
    storage = Storage();
    history = History();
    wateringCtrl = WateringController();
    scheduler = Scheduler();
    storage.begin();
    history.begin();
    wateringCtrl.begin();
}

void tearDown(void) {
    wateringCtrl.stop();
}

struct UnitTestAccess {
static void test_watering_general_builds_queue_and_skips_disabled(void) {
    // Configure zones: 0 and 2 enabled, 1 and 3 disabled / 0 min
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 10;

    gState.zones[1].enabled = false;
    gState.zones[1].duration_min = 0;

    gState.zones[2].enabled = true;
    gState.zones[2].duration_min = 5;

    gState.zones[3].enabled = true;
    gState.zones[3].duration_min = 0; // 0 duration must be skipped!

    wateringCtrl.startGeneral(WaterTrigger::MANUAL);

    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(gState.watering.active);
    TEST_ASSERT_EQUAL_UINT8(2, wateringCtrl._queueLen);

    // Queue entry 0 should be Zone 0 (10 min = 600,000 ms)
    TEST_ASSERT_EQUAL_UINT8(0, wateringCtrl._queue[0].zone_idx);
    TEST_ASSERT_EQUAL_UINT32(600000UL, wateringCtrl._queue[0].duration_ms);

    // Queue entry 1 should be Zone 2 (5 min = 300,000 ms)
    TEST_ASSERT_EQUAL_UINT8(2, wateringCtrl._queue[1].zone_idx);
    TEST_ASSERT_EQUAL_UINT32(300000UL, wateringCtrl._queue[1].duration_ms);
}

static void test_watering_custom_selection(void) {
    bool selected[NUM_ZONES] = { false, true, false, true };
    uint8_t durMin = 8; // 8 minutes

    wateringCtrl.startCustom(selected, durMin);

    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(2, wateringCtrl._queueLen);

    TEST_ASSERT_EQUAL_UINT8(1, wateringCtrl._queue[0].zone_idx);
    TEST_ASSERT_EQUAL_UINT32(480000UL, wateringCtrl._queue[0].duration_ms);

    TEST_ASSERT_EQUAL_UINT8(3, wateringCtrl._queue[1].zone_idx);
    TEST_ASSERT_EQUAL_UINT32(480000UL, wateringCtrl._queue[1].duration_ms);
}

static void test_watering_dead_time_and_relay_activation(void) {
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 10;
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());

    // During dead-time (first 20ms), relay must be OFF
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME);
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));

    // Advance time past dead-time (e.g. +60ms) and call update()
    advanceMockMillis(60);
    wateringCtrl.update();

    // Dead-time elapsed -> Relay 1 must be ON!
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::WATERING);
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_2));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_3));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_4));
}

static void test_watering_emergency_stop(void) {
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 10;

    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(60);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1)); // Actively watering

    // Emergency stop
    wateringCtrl.stop();

    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::IDLE);
    TEST_ASSERT_FALSE(gState.watering.active);
    // All relays must immediately be OFF
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_2));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_3));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_4));
}

static void test_watering_test_run_does_not_log_to_history(void) {
    history.clear();
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());

    wateringCtrl.startTest(1); // Test Zone 1
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::TEST, wateringCtrl._runTrigger);
    TEST_ASSERT_EQUAL_UINT32(ZONE_TEST_DURATION_S * 1000UL, wateringCtrl._queue[0].duration_ms);

    // Advance past test duration (ZONE_TEST_DURATION_S) + dead-time
    advanceMockMillis(60);
    wateringCtrl.update(); // starts relay
    advanceMockMillis(ZONE_TEST_DURATION_S * 1000UL + 100);
    wateringCtrl.update(); // finishes cycle

    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    // Must NOT have written an entry to history
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());
}

static void test_watering_blackout_recovery_resumes_interrupted_cycle(void) {
    // 1. Prepare interrupted state in storage
    // Slot 0 for MEDIO is 08:00 local time (SCHED_MEDIO_SLOT0_H).
    gState.mode = AppMode::MEDIO;
    gState.auto_dst = true;
    DateTime slotDT(2026, 6, 15, SCHED_MEDIO_SLOT0_H, SCHED_MEDIO_SLOT0_M, 0);
    uint32_t startUnix = RTClock::localToUtc(slotDT).unixtime();

    RecoveryState rs = {};
    rs.version = NVS_VERSION;
    rs.active = true;
    rs.start_unix_time = startUnix;
    rs.queuePos = 1; // Interrupted at 2nd entry (Zone 2)
    rs.queueLen = 2;
    rs.queue[0] = { 0, 600000 };
    rs.queue[1] = { 2, 600000 };
    rs.zone_dur_min[0] = 10;
    rs.zone_dur_min[2] = 0;
    rs.trigger = WaterTrigger::AUTO;
    storage.saveRecoveryState(rs);

    // 2. Set current clock 5 minutes after start (08:05 local, still well before 20:00 next slot)
    DateTime nowLocal = RTClock::utcToLocal(DateTime(startUnix + 300UL));
    gState.now = { nowLocal.year(), nowLocal.month(), nowLocal.day(),
                   nowLocal.hour(), nowLocal.minute(), nowLocal.second(),
                   nowLocal.dayOfTheWeek(), (uint32_t)(startUnix + 300UL) };

    // 3. Re-initialize controller (simulating reboot)
    wateringCtrl.begin();

    // 4. Verify cycle resumed from Zone 2 in inter-zone wait
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::INTER_ZONE_WAIT);
    TEST_ASSERT_EQUAL_UINT8(1, wateringCtrl._queuePos);
    TEST_ASSERT_EQUAL_UINT8(2, wateringCtrl._queue[wateringCtrl._queuePos].zone_idx);
}

static void test_watering_multi_zone_sequence_and_history_logging(void) {
    history.clear();
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());

    // Configure 2 active zones: Zone 0 (1 min) and Zone 2 (2 min)
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 1;
    gState.zones[1].enabled = false;
    gState.zones[1].duration_min = 0;
    gState.zones[2].enabled = true;
    gState.zones[2].duration_min = 2;
    gState.zones[3].enabled = false;
    gState.zones[3].duration_min = 0;

    gState.now = { 2026, 6, 15, 8, 0, 0, 1, 1781500000UL };

    // Start auto cycle
    wateringCtrl.startGeneral(WaterTrigger::AUTO);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME);

    // 1. Pass dead-time for Zone 0
    advanceMockMillis(60);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::WATERING);
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1)); // Zone 0 ON

    // 2. Complete Zone 0 duration (1 min = 60000 ms)
    advanceMockMillis(60000);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1)); // Zone 0 OFF
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::INTER_ZONE_WAIT); // Waiting ZONE_WAIT_DELAY_MS

    // 3. During inter-zone delay (ZONE_WAIT_DELAY_MS = 5000ms), all relays must remain OFF
    advanceMockMillis(2500);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::INTER_ZONE_WAIT);
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_3));

    // 4. Complete inter-zone delay (another 2600ms > 5000ms total)
    advanceMockMillis(2600);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl.phase() == WateringController::Phase::INTER_ZONE_WAIT);
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME);

    // 5. Pass dead-time for Zone 2
    advanceMockMillis(60);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::WATERING);
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_3)); // Zone 2 ON

    // 6. Complete Zone 2 duration (2 min = 120000 ms)
    advanceMockMillis(120000);
    wateringCtrl.update();

    // 7. Verify cycle finished and relays OFF
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::IDLE);
    TEST_ASSERT_FALSE(gState.watering.active);
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_3));

    // 8. Verify History recorded
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    HistoryEntry entries[1] = {};
    TEST_ASSERT_EQUAL_UINT8(1, history.readLast(1, entries));
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, entries[0].trigger);
    TEST_ASSERT_EQUAL_UINT8(1, entries[0].zone_dur[0]);
    TEST_ASSERT_EQUAL_UINT8(0, entries[0].zone_dur[1]);
    TEST_ASSERT_EQUAL_UINT8(2, entries[0].zone_dur[2]);
    TEST_ASSERT_EQUAL_UINT8(0, entries[0].zone_dur[3]);

    // 9. Recovery state cleared
    RecoveryState rs = {};
    storage.loadRecoveryState(rs);
    TEST_ASSERT_FALSE(rs.active);
}

static void test_watering_emergency_stop_partial_duration_recorded(void) {
    history.clear();
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 10;
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;
    gState.now = { 2026, 6, 15, 8, 0, 0, 1, 1781500000UL };

    // Run 1: Stop after 45s (>= 30s) -> should record 1 min
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(60);
    wateringCtrl.update();
    advanceMockMillis(45000);
    wateringCtrl.stop();

    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    HistoryEntry e[1] = {};
    history.readLast(1, e);
    TEST_ASSERT_EQUAL_UINT8(1, e[0].zone_dur[0]);

    // Run 2: Stop after 10s (< 30s) -> should record 0 min (no entry logged)
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(60);
    wateringCtrl.update();
    advanceMockMillis(10000);
    wateringCtrl.stop();

    // Entry count should still be 1 (second run was ignored due to 0 duration)
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
}

static void test_watering_empty_selection_does_not_activate(void) {
    for (int i = 0; i < NUM_ZONES; i++) {
        gState.zones[i].enabled = false;
        gState.zones[i].duration_min = 0;
    }

    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_FALSE(gState.watering.active);

    bool noZones[NUM_ZONES] = { false, false, false, false };
    wateringCtrl.startCustom(noZones, 10);
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_watering_recovery_rejects_corrupted_and_suspended_states(void) {
    DateTime slotDT(2026, 6, 15, SCHED_MEDIO_SLOT0_H, SCHED_MEDIO_SLOT0_M, 0);
    uint32_t startUnix = slotDT.unixtime() - 3600;
    gState.mode = AppMode::MEDIO;
    gState.auto_dst = true;
    gState.now = { 2026, 6, 15, SCHED_MEDIO_SLOT0_H, (uint8_t)(SCHED_MEDIO_SLOT0_M + 2), 0, 1, startUnix + 120 };

    // 1. Zero duration_ms must be rejected
    RecoveryState rs = {};
    rs.version = NVS_VERSION;
    rs.active = true;
    rs.start_unix_time = startUnix;
    rs.queuePos = 0;
    rs.queueLen = 1;
    rs.queue[0] = { 0, 0 }; // Corrupted 0ms!
    rs.trigger = WaterTrigger::MANUAL;
    storage.saveRecoveryState(rs);
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // 2. Duration > 20 min (1,200,000 ms) must be rejected
    rs.queue[0] = { 0, 2000000UL };
    storage.saveRecoveryState(rs);
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // 3. Duplicate zone_idx in queue must be rejected
    rs.queueLen = 2;
    rs.queue[0] = { 1, 600000UL };
    rs.queue[1] = { 1, 600000UL }; // Duplicate Zone 1!
    storage.saveRecoveryState(rs);
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // 4. AUTO recovery while system is suspended must be skipped
    gState.suspended = true;
    rs.queueLen = 1;
    rs.queue[0] = { 0, 600000UL };
    rs.trigger = WaterTrigger::AUTO;
    storage.saveRecoveryState(rs);
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    RecoveryState cleared = {};
    storage.loadRecoveryState(cleared);
    TEST_ASSERT_FALSE(cleared.active);
}

static void test_watering_inter_zone_wait_updates_upcoming_zone_index(void) {
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 1;
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = true;
    gState.zones[2].duration_min = 2;
    gState.zones[3].enabled = false;

    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(60);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(0, gState.watering.zone_idx);

    // Finish Zone 0 -> enters inter-zone wait before Zone 2
    advanceMockMillis(60000);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(gState.watering.is_waiting);
    TEST_ASSERT_EQUAL_UINT8(2, gState.watering.zone_idx);
    TEST_ASSERT_EQUAL_UINT8(0, gState.watering.progress_pct);
}

static void test_watering_deenergize_relays_preserves_recovery_state(void) {
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 10;
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(60);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));

    wateringCtrl.deenergizeRelays();
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_2));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_3));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_4));

    RecoveryState rs = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rs));
    TEST_ASSERT_TRUE(rs.active);
}

static void test_watering_recovery_retry_cap_and_stable_reset(void) {
    DateTime nowDt(2026, 6, 15, 10, 2, 0);
    uint32_t startUnix = nowDt.unixtime() - 120;
    gState.rtc_valid = true;
    gState.mode = AppMode::DESATIVADO;
    gState.now = { 2026, 6, 15, 10, 2, 0, 1, nowDt.unixtime() };

    RecoveryState rs = {};
    rs.version = NVS_VERSION;
    rs.active = true;
    rs.start_unix_time = startUnix;
    rs.queuePos = 0;
    rs.queueLen = 1;
    rs.queue[0] = { 0, 600000UL }; // 10 min
    rs.zone_dur_min[0] = 0;
    rs.trigger = WaterTrigger::MANUAL;
    rs.retry_count = 0;
    storage.saveRecoveryState(rs);

    // 3 consecutive boots suffering periodic brownouts (even >30s into zone run)
    // still increment retry_count 1..3 instead of looping for 2 hours
    for (uint8_t attempt = 1; attempt <= MAX_RECOVERY_RETRIES; attempt++) {
        wateringCtrl = WateringController();
        wateringCtrl.begin();
        TEST_ASSERT_TRUE(wateringCtrl.isActive());
        advanceMockMillis(RELAY_DEADTIME_MS + 10);
        wateringCtrl.update();
        advanceMockMillis(45000UL);
        wateringCtrl.update();
        RecoveryState cur = {};
        TEST_ASSERT_TRUE(storage.loadRecoveryState(cur));
        TEST_ASSERT_EQUAL_UINT8(attempt, cur.retry_count);
    }

    // Next boot after MAX_RECOVERY_RETRIES aborts recovery and clears state
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    RecoveryState cleared = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(cleared));
    TEST_ASSERT_FALSE(cleared.active);

    // Mid-zone progress checkpoints persist remaining duration & accumulated history,
    // and completing the zone resets retry_count before starting the next zone
    history.clear();
    RecoveryState mrs = {};
    mrs.version = NVS_VERSION;
    mrs.active = true;
    mrs.start_unix_time = startUnix;
    mrs.queuePos = 0;
    mrs.queueLen = 2;
    mrs.queue[0] = { 0, 10UL * 60000UL }; // 10 min
    mrs.queue[1] = { 1, 4UL * 60000UL };  // 4 min
    mrs.trigger = WaterTrigger::MANUAL;
    mrs.retry_count = 1;
    storage.saveRecoveryState(mrs);

    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();

    // Run 4 minutes (crosses 2 checkpoints of RECOVERY_CHECKPOINT_MIN = 2 min)
    advanceMockMillis(2UL * 60000UL);
    wateringCtrl.update();
    advanceMockMillis(2UL * 60000UL);
    wateringCtrl.update();
    RecoveryState mid = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(mid));
    TEST_ASSERT_EQUAL_UINT32(6UL * 60000UL, mid.queue[0].duration_ms);
    TEST_ASSERT_EQUAL_UINT8(4, mid.zone_dur_min[0]);
    TEST_ASSERT_EQUAL_UINT8(2, mid.retry_count);

    // Simulate brownout & reboot: Zone 0 resumes only the remaining 6 min
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT32(6UL * 60000UL, wateringCtrl._zoneDurationMs);
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();

    // Finish Zone 0 (6 min) -> advances to Zone 1 and resets retry_count to 0
    advanceMockMillis(6UL * 60000UL);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::INTER_ZONE_WAIT);
    RecoveryState z1 = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(z1));
    TEST_ASSERT_EQUAL_UINT8(1, z1.queuePos);
    TEST_ASSERT_EQUAL_UINT8(0, z1.retry_count);
    TEST_ASSERT_EQUAL_UINT8(10, z1.zone_dur_min[0]);

    // Finish Zone 1 (4 min) -> history records cumulative 10 min + 4 min
    advanceMockMillis(ZONE_WAIT_DELAY_MS + 10);
    wateringCtrl.update();
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    advanceMockMillis(4UL * 60000UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    HistoryEntry entries[1] = {};
    TEST_ASSERT_EQUAL_UINT8(1, history.readLast(1, entries));
    TEST_ASSERT_EQUAL_UINT8(10, entries[0].zone_dur[0]);
    TEST_ASSERT_EQUAL_UINT8(4, entries[0].zone_dur[1]);
}

static void test_watering_invalid_custom_duration_preserves_active_cycle(void) {
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 10;
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(60);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));

    bool sel[NUM_ZONES] = { false, true, false, false };
    wateringCtrl.startCustom(sel, 0);
    wateringCtrl.startCustom(sel, 21);
    wateringCtrl.startCustom(nullptr, 5);

    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_2));
}

static void test_watering_logs_seconds_for_test_and_clean_stop_during_deadtime(void) {
    // 1. 5 s hardware test completion must log seconds, never "(1 min)"
    wateringCtrl.startTest(0);
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    Serial.reset();

    advanceMockMillis(ZONE_TEST_DURATION_S * 1000UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
#if LOG_LEVEL >= LVL_INFO
    char expectedTestDone[128];
    snprintf(expectedTestDone, sizeof(expectedTestDone),
             TXT_LOG_ZONE_DEACTIVATED_SEC,
             1, gState.zones[0].name, (unsigned long)ZONE_TEST_DURATION_S);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedTestDone) != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find("(1 min)") == std::string::npos);
#endif

    // 2. Stopping during initial pre-Zone-1 dead-time must NOT log inter-zone transition
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 5;
    gState.zones[1].enabled = true;
    gState.zones[1].duration_min = 5;
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME);
    Serial.reset();

    wateringCtrl.stop();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    char unexpectedTrans[128];
    snprintf(unexpectedTrans, sizeof(unexpectedTrans),
             TXT_LOG_STOP_DURING_WAIT, 1, gState.zones[0].name);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(unexpectedTrans) == std::string::npos);
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_WATER_INT) != std::string::npos);
#endif

    // 3. Early stop under 60 s after zone starts must log seconds
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    advanceMockMillis(12000);
    Serial.reset();

    wateringCtrl.stop();
#if LOG_LEVEL >= LVL_INFO
    char expectedIntSec[128];
    snprintf(expectedIntSec, sizeof(expectedIntSec),
             TXT_LOG_ZONE_DEACTIVATED_INT_SEC,
             1, gState.zones[0].name, 12UL);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedIntSec) != std::string::npos);
#endif

    // 4. Stopping during inter-zone pause must log TXT_LOG_STOP_DURING_WAIT for next zone
    gState.zones[0].duration_min = 1;
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    advanceMockMillis(60000);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::INTER_ZONE_WAIT);
    Serial.reset();

    wateringCtrl.stop();
#if LOG_LEVEL >= LVL_INFO
    char expectedWaitStop[128];
    snprintf(expectedWaitStop, sizeof(expectedWaitStop),
             TXT_LOG_STOP_DURING_WAIT, 2, gState.zones[1].name);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedWaitStop) != std::string::npos);
#endif
}

static void test_watering_oob_deadtime_guard_cycle_done_order_and_arg_warnings(void) {
    // 1. startCustom / startTest invalid arguments emit clear warnings
    bool sel[NUM_ZONES] = { true, false, false, false };
    Serial.reset();
    wateringCtrl.startCustom(sel, 0);
#if LOG_LEVEL >= LVL_WARN
    char expectedInvDur[96];
    snprintf(expectedInvDur, sizeof(expectedInvDur), TXT_LOG_START_INV_DUR, 0U);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedInvDur) != std::string::npos);
#endif

    Serial.reset();
    wateringCtrl.startCustom(nullptr, 5);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_START_NO_ZONES) != std::string::npos);
#endif

    Serial.reset();
    wateringCtrl.startTest(NUM_ZONES);
#if LOG_LEVEL >= LVL_ERROR
    char expectedOob[96];
    snprintf(expectedOob, sizeof(expectedOob), TXT_LOG_ZONE_OOB,
             (unsigned)NUM_ZONES + 1U, (unsigned)NUM_ZONES);
#endif
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedOob) != std::string::npos);
#endif

    // 2. Corrupted out-of-bounds _zoneIdx during relay dead-time aborts cleanly without bogus duration/wait logs
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 2;
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    TEST_ASSERT_TRUE(wateringCtrl.phase() == WateringController::Phase::RELAY_DEADTIME);
    wateringCtrl._queuePos = 1;
    wateringCtrl._zoneIdx = NUM_ZONES;
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    Serial.reset();

    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
#if LOG_LEVEL >= LVL_ERROR
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedOob) != std::string::npos);
#endif
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_WATER_INT) != std::string::npos);
#endif
    auto extractMidPhrase = [](const char* fmt) -> std::string {
        const char* afterParen = strstr(fmt, ") ");
        const char* start = afterParen ? (afterParen + 2) : fmt;
        const char* pct = strchr(start, '%');
        return pct ? std::string(start, (size_t)(pct - start)) : std::string(start);
    };
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(extractMidPhrase(TXT_LOG_STOP_DURING_WAIT)) == std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(extractMidPhrase(TXT_LOG_ZONE_DEACTIVATED_INT)) == std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(extractMidPhrase(TXT_LOG_ZONE_DEACTIVATED_INT_SEC)) == std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(extractMidPhrase(TXT_LOG_ZONE_ACTIVE_MIN)) == std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(extractMidPhrase(TXT_LOG_ZONE_ACTIVE_SEC)) == std::string::npos);

    // 3. Normal cycle completion logs TXT_LOG_CYCLE_DONE before _finishCycle() (Schedule / History logs)
    gState.rtc_valid = true;
    gState.now = { 2026, 6, 15, 8, 0, 0, 1, 1781510400UL };
    gState.mode = AppMode::MEDIO;
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 1;
    wateringCtrl.startGeneral(WaterTrigger::AUTO);
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    Serial.reset();

    advanceMockMillis(60000UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
#if LOG_LEVEL >= LVL_INFO
    size_t posCycleDone = Serial.outputBuffer.find(TXT_LOG_CYCLE_DONE);
    size_t posHist = Serial.outputBuffer.find(TXT_LOG_TAG_HIST);
    TEST_ASSERT_TRUE(posCycleDone != std::string::npos);
    TEST_ASSERT_TRUE(posHist != std::string::npos);
    TEST_ASSERT_LESS_THAN_UINT32((uint32_t)posHist, (uint32_t)posCycleDone);
#endif
}

static void test_watering_max_zone_cap_and_periodic_pin_refresh(void) {
    // 1. Periodic idle pin refresh restores corrupted inactive relay GPIO
    wateringCtrl.begin();
    digitalWrite(PIN_RELAY_2, RELAY_ON);
    advanceMockMillis(1000);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_2));

    // 2. Active zone periodic pin refresh restores corrupted active/inactive GPIOs
    gState.rtc_valid = true;
    gState.now = { 2026, 6, 15, 8, 0, 0, 1, 1781510400UL };
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));

    digitalWrite(PIN_RELAY_1, RELAY_OFF);
    digitalWrite(PIN_RELAY_3, RELAY_ON);
    advanceMockMillis(1000);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_3));

    // 3. Corrupted _zoneDurationMs (> 20 min) is forcefully capped at 20 min
    wateringCtrl._zoneDurationMs = 30UL * 60000UL;
    Serial.reset();
    advanceMockMillis(20UL * 60000UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
#if LOG_LEVEL >= LVL_ERROR
    char expectedCap[96];
    snprintf(expectedCap, sizeof(expectedCap), TXT_LOG_ZONE_MAX_CAP, 1U, 1200UL);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedCap) != std::string::npos);
#endif
    HistoryEntry latest[1] = {};
    TEST_ASSERT_EQUAL_UINT8(1, history.readLast(1, latest));
    TEST_ASSERT_EQUAL_UINT8(20, latest[0].zone_dur[0]);

    // 4. Corrupted _zoneDurationMs during TEST run is capped at ZONE_TEST_DURATION_S
    wateringCtrl.startTest(0);
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    wateringCtrl._zoneDurationMs = 60000UL;
    advanceMockMillis((uint32_t)ZONE_TEST_DURATION_S * 1000UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
}

static void test_watering_inter_zone_wait_pin_refresh_and_clamped_start_log(void) {
    gState.rtc_valid = true;
    gState.now = { 2026, 6, 15, 8, 0, 0, 1, 1781510400UL };
    gState.zones[0] = { "Z1", true, 1 };
    gState.zones[1] = { "Z2", true, 1 };
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));

    // Complete Zone 1 -> enter 5 s inter-zone wait (Phase::INTER_ZONE_WAIT)
    advanceMockMillis(60000UL);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(gState.watering.is_waiting);
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));

    // EMI glitch during 5 s wait must be cleared within 1 s while remaining in wait
    digitalWrite(PIN_RELAY_1, RELAY_ON);
    digitalWrite(PIN_RELAY_3, RELAY_ON);
    advanceMockMillis(1000UL);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(gState.watering.is_waiting);
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_3));

    // Advance past remaining 4 s of ZONE_WAIT_DELAY_MS -> Zone 2 dead-time
    advanceMockMillis(ZONE_WAIT_DELAY_MS - 1000UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(gState.watering.is_waiting);

    // Corrupt _zoneDurationMs prior to dead-time completion: activation log must print clamped 20 min
    wateringCtrl._zoneDurationMs = 30UL * 60000UL;
    Serial.reset();
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_2));
#if LOG_LEVEL >= LVL_INFO
    char expectedStart[96];
    snprintf(expectedStart, sizeof(expectedStart), TXT_LOG_ZONE_ACTIVE_MIN, 2, gState.zones[1].name, 20UL);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedStart) != std::string::npos);
#endif
    // Runtime still enforces 20-min hard cap cleanly
    advanceMockMillis(20UL * 60000UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_2));
}

static void test_watering_mid_cycle_rtc_set_and_aborted_recovery_history(void) {
    // 1. Cycle started without valid RTC must NOT log bogus 2026-01-01 if clock is set mid-cycle
    history.clear();
    gState.rtc_valid = false;
    gState.now = { 2026, 1, 1, 0, 0, 0, 4, 0 };
    gState.zones[0] = { "Z1", true, 1 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();

    // User sets clock mid-cycle
    gState.rtc_valid = true;
    gState.now = { 2026, 6, 15, 9, 0, 0, 1, DateTime(2026, 6, 15, 8, 0, 0).unixtime() };
    advanceMockMillis(60000UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());

    // 1b. Cycle started without valid RTC (default initAppState() 2026-01-01 placeholder unix)
    //     interrupted after >2 min checkpoint MUST NOT persist recovery or emit phantom 2026-01-01 history on reboot
    history.clear();
    initAppState(); // gState.rtc_valid = false, gState.now.unix = 1767225600UL (2026-01-01)
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    wateringCtrl.startGeneral(WaterTrigger::MANUAL);
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    advanceMockMillis(3UL * 60000UL); // past 2-min checkpoint
    wateringCtrl.update();

    // Simulate power loss + reboot with valid RTC months later (2026-11-21)
    gState.rtc_valid = true;
    DateTime bootUtc = RTClock::localToUtc(DateTime(2026, 11, 21, 15, 30, 0));
    gState.now = { 2026, 11, 21, 15, 30, 0, 6, bootUtc.unixtime() };
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());

    // 2. Aborted valid blackout recovery (MAX_RECOVERY_RETRIES) logs already-watered partial minutes
    history.clear();
    gState.auto_dst = true;
    DateTime startUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)); // 08:00 local summer
    gState.mode = AppMode::MEDIO;
    gState.now = { 2026, 6, 15, 8, 15, 0, 1, (uint32_t)(startUtc.unixtime() + 900UL) };

    RecoveryState rs = {};
    rs.version = NVS_VERSION;
    rs.active = true;
    rs.start_unix_time = startUtc.unixtime();
    rs.queuePos = 1;
    rs.queueLen = 2;
    rs.queue[0] = { 0, 5UL * 60000UL };
    rs.queue[1] = { 1, 5UL * 60000UL };
    rs.zone_dur_min[0] = 5;
    rs.zone_dur_min[1] = 2;
    rs.trigger = WaterTrigger::AUTO;
    rs.retry_count = MAX_RECOVERY_RETRIES;
    storage.saveRecoveryState(rs);

    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    HistoryEntry partial[1] = {};
    TEST_ASSERT_EQUAL_UINT8(1, history.readLast(1, partial));
    TEST_ASSERT_EQUAL_UINT16(2026, partial[0].year);
    TEST_ASSERT_EQUAL_UINT8(6, partial[0].month);
    TEST_ASSERT_EQUAL_UINT8(15, partial[0].day);
    TEST_ASSERT_EQUAL_UINT8(8, partial[0].hour);
    TEST_ASSERT_EQUAL_UINT8(0, partial[0].min);
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, partial[0].trigger);
    TEST_ASSERT_EQUAL_UINT8(5, partial[0].zone_dur[0]);
    TEST_ASSERT_EQUAL_UINT8(2, partial[0].zone_dur[1]);

    // 3. Aborted expired cycle also logs partial minutes, while corrupt recovery must NOT log
    history.clear();
    rs.retry_count = 0;
    gState.now = { 2026, 6, 15, 11, 0, 0, 1, (uint32_t)(startUtc.unixtime() + 10800UL) }; // 3h > 2h max age
    storage.saveRecoveryState(rs);
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    history.clear();
    rs.queue[1].duration_ms = 0; // structurally invalid!
    rs.retry_count = MAX_RECOVERY_RETRIES;
    storage.saveRecoveryState(rs);
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());

    // 4. Single-zone recovery completion logs TXT_LOG_REC_STABLE, and early stop on resumed zone logs cumulative min
    gState.setup_done = true;
    gState.mode = AppMode::DESATIVADO;
    gState.now = { 2026, 6, 15, 8, 10, 0, 1, (uint32_t)(startUtc.unixtime() + 600UL) };
    RecoveryState srs = {};
    srs.version = NVS_VERSION;
    srs.active = true;
    srs.start_unix_time = startUtc.unixtime();
    srs.queuePos = 0;
    srs.queueLen = 1;
    srs.queue[0] = { 0, 2UL * 60000UL };
    srs.zone_dur_min[0] = 4; // 4 min already watered before blackout
    srs.trigger = WaterTrigger::MANUAL;
    srs.retry_count = 0;
    storage.saveRecoveryState(srs);

    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    Serial.reset();
    advanceMockMillis(2UL * 60000UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_REC_STABLE) != std::string::npos);
#endif

    // Resumed zone with 4 prior min stopped early after 20s logs cumulative 4 min (not "20s")
    // Use a distinct start minute so F4 completed-cycle dedup does not subsume it into the run above
    srs.start_unix_time += 60UL;
    storage.saveRecoveryState(srs);
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    advanceMockMillis(20000UL);
    Serial.reset();
    wateringCtrl.stop();
#if LOG_LEVEL >= LVL_INFO
    char expectedCum[128];
    snprintf(expectedCum, sizeof(expectedCum), TXT_LOG_ZONE_DEACTIVATED_INT,
             1, gState.zones[0].name, 4U);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedCum) != std::string::npos);
#endif
}

static void test_watering_begin_core3_periman_glitch_free_relay_off(void) {
    // Pre-seed GPIO latch to RELAY_ON so a glitch onto OUTPUT would be detected for either polarity
    memset(_mock_gpio, RELAY_ON, sizeof(_mock_gpio));
    memset(_mock_gpio_configured, 0, sizeof(_mock_gpio_configured));
    memset(_mock_gpio_glitch_low, 0, sizeof(_mock_gpio_glitch_low));
    memset(_mock_gpio_glitch_high, 0, sizeof(_mock_gpio_glitch_high));
    _mock_enforce_periman = true;

    // Verify periman mock genuinely rejects digitalWrite() before pinMode()
    digitalWrite(PIN_RELAY_1, RELAY_OFF);
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));

    // WateringController::begin() must pre-load RELAY_OFF via gpio_set_level() before pinMode(OUTPUT)
    // so no relay pin glitches RELAY_ON during boot!
    wateringCtrl = WateringController();
    wateringCtrl.begin();

    const uint8_t pins[NUM_ZONES] = { PIN_RELAY_1, PIN_RELAY_2, PIN_RELAY_3, PIN_RELAY_4 };
    for (uint8_t i = 0; i < NUM_ZONES; i++) {
        TEST_ASSERT_TRUE(_mock_gpio_configured[pins[i]]);
        TEST_ASSERT_EQUAL_UINT8(OUTPUT, _mock_gpio_mode[pins[i]]);
        TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(pins[i]));
        TEST_ASSERT_FALSE((RELAY_ON == LOW) ? _mock_gpio_glitch_low[pins[i]]
                                            : _mock_gpio_glitch_high[pins[i]]);
    }
    _mock_enforce_periman = false;
}

static void test_watering_manual_recovery_under_suspension_and_dead_rtc_partial_history(void) {
    // 1. MANUAL cycle interrupted near an INTENSO slot MUST resume while automatic watering is suspended
    history.clear();
    gState.auto_dst = true;
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.mode = AppMode::INTENSO; // 07:00, 13:00, 19:00
    gState.zones[0] = { "Z1", true, 10 };
    for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;

    const uint32_t startUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 12, 45, 0)).unixtime();
    const uint32_t bootUtc  = startUtc + 300UL; // 12:50 (10 min before suspended 13:00 slot)
    gState.now = { 2026, 6, 15, 12, 50, 0, 1, bootUtc };
    gState.suspended = true;
    gState.suspended_until = bootUtc + 5UL * 86400UL;

    RecoveryState rs = {};
    rs.version = NVS_VERSION;
    rs.active = true;
    rs.start_unix_time = startUtc;
    rs.queuePos = 0;
    rs.queueLen = 1;
    rs.queue[0] = { 0, 6UL * 60000UL };
    rs.zone_dur_min[0] = 4;
    rs.trigger = WaterTrigger::MANUAL;
    rs.retry_count = 0;
    storage.saveRecoveryState(rs);

    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // 2. Valid pre-blackout partial watering minutes MUST be preserved in history even if RTC fails on reboot
    history.clear();
    gState.suspended = false;
    gState.suspended_until = 0;
    gState.rtc_valid = false; // e.g., dead DS3231 battery revealed by the blackout!
    gState.now = { 2026, 1, 1, 0, 0, 0, 4, 1767225600UL };

    RecoveryState deadRtcRs = {};
    deadRtcRs.version = NVS_VERSION;
    deadRtcRs.active = true;
    deadRtcRs.start_unix_time = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime();
    deadRtcRs.queuePos = 1;
    deadRtcRs.queueLen = 2;
    deadRtcRs.queue[0] = { 0, 8UL * 60000UL };
    deadRtcRs.queue[1] = { 1, 2UL * 60000UL };
    deadRtcRs.zone_dur_min[0] = 8;
    deadRtcRs.zone_dur_min[1] = 4;
    deadRtcRs.trigger = WaterTrigger::AUTO;
    deadRtcRs.retry_count = 0;
    storage.saveRecoveryState(deadRtcRs);

    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive()); // safely declines to resume without live RTC
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    HistoryEntry partial[1] = {};
    TEST_ASSERT_EQUAL_UINT8(1, history.readLast(1, partial));
    TEST_ASSERT_EQUAL_UINT16(2026, partial[0].year);
    TEST_ASSERT_EQUAL_UINT8(6, partial[0].month);
    TEST_ASSERT_EQUAL_UINT8(15, partial[0].day);
    TEST_ASSERT_EQUAL_UINT8(8, partial[0].hour);
    TEST_ASSERT_EQUAL_UINT8(0, partial[0].min);
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, partial[0].trigger);
    TEST_ASSERT_EQUAL_UINT8(8, partial[0].zone_dur[0]);
    TEST_ASSERT_EQUAL_UINT8(4, partial[0].zone_dur[1]);

    // 3. Recovery must refuse to energize relays if persisting incremented retry_count to NVS fails
    history.clear();
    gState.rtc_valid = true;
    gState.mode = AppMode::DESATIVADO;
    gState.suspended = false;
    gState.now = { 2026, 6, 15, 8, 10, 0, 1, RTClock::localToUtc(DateTime(2026, 6, 15, 8, 10, 0)).unixtime() };
    RecoveryState nvsFailRs = {};
    nvsFailRs.version = NVS_VERSION;
    nvsFailRs.active = true;
    nvsFailRs.start_unix_time = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime();
    nvsFailRs.queuePos = 0;
    nvsFailRs.queueLen = 1;
    nvsFailRs.queue[0] = { 0, 6UL * 60000UL };
    nvsFailRs.zone_dur_min[0] = 4;
    nvsFailRs.trigger = WaterTrigger::MANUAL;
    nvsFailRs.retry_count = 0;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(nvsFailRs));

    Preferences::writeFail = true;
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    Preferences::writeFail = false;

    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    HistoryEntry savedPartial[1] = {};
    TEST_ASSERT_EQUAL_UINT8(1, history.readLast(1, savedPartial));
    TEST_ASSERT_EQUAL_UINT8(4, savedPartial[0].zone_dur[0]);
}

static void test_watering_refuses_preemption_while_active(void) {
    gState.rtc_valid = true;
    gState.now = { 2026, 6, 15, 8, 0, 0, 1, RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime() };
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1] = { "Z2", true, 5 };
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::AUTO));
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl.activeTrigger());

    // Attempting test, custom, or manual general start while active must be refused without interrupting AUTO
    bool customSel[NUM_ZONES] = { false, true, false, false };
    TEST_ASSERT_FALSE(wateringCtrl.startTest(-1));
    TEST_ASSERT_FALSE(wateringCtrl.startTest(1));
    TEST_ASSERT_FALSE(wateringCtrl.startCustom(customSel, 3));
    TEST_ASSERT_FALSE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));

    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl.activeTrigger());
    TEST_ASSERT_EQUAL_UINT8(0, wateringCtrl.currentZone());
    TEST_ASSERT_EQUAL_UINT8(RELAY_ON, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT16(0, history.entryCount());

    RecoveryState rs = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rs));
    TEST_ASSERT_TRUE(rs.active);
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, rs.trigger);
}

static void test_watering_retries_failed_recovery_clear_even_after_test_run(void) {
    gState.rtc_valid = true;
    gState.now = { 2026, 6, 15, 8, 0, 0, 1, RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime() };
    gState.zones[0] = { "Z1", true, 1 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();

    // Simulate transient NVS write failure right when cycle stops and tries to clear RecoveryState
    Preferences::writeFail = true;
    wateringCtrl.stop();
    Preferences::writeFail = false;

    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_TRUE(wateringCtrl._recoveryClearPending);
    RecoveryState rs = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rs));
    TEST_ASSERT_TRUE(rs.active); // still stuck active in NVS

    // Intervening TEST run sets _runTrigger=TEST; clear retry must still work afterwards
    TEST_ASSERT_TRUE(wateringCtrl.startTest(0));
    wateringCtrl.stop();
    TEST_ASSERT_TRUE(wateringCtrl._recoveryClearPending);

    // Within 5 s throttle: still pending
    advanceMockMillis(2000UL);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(wateringCtrl._recoveryClearPending);

    // After 5 s throttle: retries and clears NVS recovery state cleanly
    advanceMockMillis(3500UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl._recoveryClearPending);
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rs));
    TEST_ASSERT_FALSE(rs.active);

    // begin() abort path with NVS writeFail also arms _recoveryClearPending
    rs.active = true;
    rs.queueLen = 0; // invalid
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));
    Preferences::writeFail = true;
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    Preferences::writeFail = false;
    TEST_ASSERT_TRUE(wateringCtrl._recoveryClearPending);
    advanceMockMillis(5500UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl._recoveryClearPending);
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rs));
    TEST_ASSERT_FALSE(rs.active);
}

static void test_watering_recovery_blocked_on_config_failure_incomplete_setup_and_disabled_auto(void) {
    const uint32_t startUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime();
    const uint32_t bootUtc  = startUtc + 300UL;
    gState.auto_dst = true;
    gState.rtc_valid = true;
    gState.now = { 2026, 6, 15, 8, 5, 0, 1, bootUtc };

    auto seedRec = [&](WaterTrigger trig) {
        RecoveryState rs = {};
        rs.version = NVS_VERSION;
        rs.active = true;
        rs.start_unix_time = startUtc;
        rs.queuePos = 0;
        rs.queueLen = 1;
        rs.queue[0] = { 0, 6UL * 60000UL };
        rs.zone_dur_min[0] = 4;
        rs.trigger = trig;
        rs.retry_count = 0;
        TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));
    };

    // 1. Incomplete setup (!setup_done) refuses to resume relays, preserves partial history, clears recv
    history.clear();
    gState.setup_done = false;
    gState.mode = AppMode::MEDIO;
    seedRec(WaterTrigger::MANUAL);
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    RecoveryState cleared = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(cleared));
    TEST_ASSERT_FALSE(cleared.active);

    // 2. Corrupt NVS config load failure (storage.configLoadFailed()) refuses to resume relays
    history.clear();
    uint8_t bad[44];
    memset(bad, 0xEE, sizeof(bad));
    prefs.putBytes("cfg", bad, sizeof(bad));
    prefs.putBytes("cfg_b", bad, sizeof(bad));
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_TRUE(storage.configLoadFailed());
    gState.setup_done = true; // Even if RAM flag were true, configLoadFailed() must block resume
    seedRec(WaterTrigger::MANUAL);
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    // 3. AUTO recovery under AppMode::DESATIVADO is skipped (while MANUAL still resumes under DESATIVADO)
    storage.clear();
    history.clear();
    gState.setup_done = true;
    gState.mode = AppMode::DESATIVADO;
    TEST_ASSERT_TRUE(storage.save());
    TEST_ASSERT_FALSE(storage.configLoadFailed());
    seedRec(WaterTrigger::AUTO);
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
}

static void test_watering_live_countdown_queue_step_and_clear_backoff(void) {
    gState.rtc_valid = true;
    gState.now = { 2026, 6, 15, 8, 0, 0, 1, 1781510400UL };
    gState.zones[0] = { "Z1", true, 2 };
    gState.zones[1] = { "Z2", true, 1 };
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    TEST_ASSERT_EQUAL_UINT8(1, gState.watering.queue_step);
    TEST_ASSERT_EQUAL_UINT8(2, gState.watering.queue_total);
    TEST_ASSERT_EQUAL_UINT16(120, gState.watering.remaining_sec);

    // After relay dead-time and 30 s elapsed -> 90 s remaining
    advanceMockMillis(RELAY_DEADTIME_MS + 5);
    wateringCtrl.update();
    advanceMockMillis(30000UL);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT16(90, gState.watering.remaining_sec);

    // Finish Zone 1 -> inter-zone wait shows step 2/2 and 5 s -> 3 s countdown
    advanceMockMillis(90000UL);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(gState.watering.is_waiting);
    TEST_ASSERT_EQUAL_UINT8(2, gState.watering.queue_step);
    TEST_ASSERT_EQUAL_UINT8(2, gState.watering.queue_total);
    TEST_ASSERT_EQUAL_UINT16(5, gState.watering.remaining_sec);
    advanceMockMillis(2000UL);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT16(3, gState.watering.remaining_sec);

    // Simulate persistent NVS writeFail during stop() -> exponential backoff (5 s -> 30 s) without log spam
    Preferences::writeFail = true;
    Serial.reset();
    wateringCtrl.stop();
    TEST_ASSERT_EQUAL_UINT8(0, gState.watering.queue_step);
    TEST_ASSERT_EQUAL_UINT8(0, gState.watering.queue_total);
    TEST_ASSERT_EQUAL_UINT16(0, gState.watering.remaining_sec);
    TEST_ASSERT_TRUE(wateringCtrl._recoveryClearPending);
    TEST_ASSERT_EQUAL_UINT8(0, wateringCtrl._recoveryClearRetries);

    advanceMockMillis(5000UL);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(1, wateringCtrl._recoveryClearRetries);
    advanceMockMillis(15000UL); // inside 30 s backoff
    wateringCtrl.update();
    TEST_ASSERT_EQUAL_UINT8(1, wateringCtrl._recoveryClearRetries);
#if LOG_LEVEL >= LVL_ERROR
    char errMsg[96];
    snprintf(errMsg, sizeof(errMsg), TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_RECV);
    size_t firstPos = Serial.outputBuffer.find(errMsg);
    TEST_ASSERT_TRUE(firstPos != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(errMsg, firstPos + 1) == std::string::npos);
#endif
    Preferences::writeFail = false;
    advanceMockMillis(15000UL); // reaches 30 s -> clears cleanly
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl._recoveryClearPending);
    TEST_ASSERT_EQUAL_UINT8(0, wateringCtrl._recoveryClearRetries);
}

static void test_watering_partial_recovery_history_deduplicates_across_failed_clear_reboots(void) {
    // Finding #17: if NVS recovery-clear fails after recording a partial-recovery entry,
    // subsequent reboots must NOT append duplicate identical history rows.
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.mode = AppMode::MEDIO;
    gState.now = { 2026, 6, 15, 10, 0, 0, 1, RTClock::localToUtc(DateTime(2026, 6, 15, 10, 0, 0)).unixtime() };
    history.clear();

    RecoveryState rs = {};
    rs.active = true;
    rs.retry_count = MAX_RECOVERY_RETRIES; // triggers immediate abort + recordPartialRecovery + _clearRecoveryState
    rs.start_unix_time = gState.now.unix - 600UL;
    rs.queueLen = 1;
    rs.queuePos = 0;
    rs.queue[0] = { 0, 5UL * 60000UL };
    rs.zone_dur_min[0] = 4;
    rs.trigger = WaterTrigger::MANUAL;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));

    // Reboot #1 with NVS writeFail active -> records partial history once, _clearRecoveryState fails
    Preferences::writeFail = true;
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    TEST_ASSERT_TRUE(wateringCtrl.hasPendingRecoveryClear());

    // Reboot #2 (NVS still holds same RecoveryState) -> must NOT append a duplicate row!
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    Preferences::writeFail = false;

    // 2. Stale pre-completion checkpoint subsumed by a completed cycle row:
    //    cycle completed with {5, 5, 0, 0} in history, but NVS recovery-clear failed leaving
    //    stale checkpoint {5, 0, 0, 0} -> reboot must NOT append a ghost partial row.
    history.clear();
    const uint32_t startUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime();
    HistoryEntry completed = { 2026, 6, 15, 8, 0, { 5, 5, 0, 0 }, WaterTrigger::AUTO, 0 };
    history.record(completed);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    RecoveryState stale = {};
    stale.active = true;
    stale.retry_count = 0;
    stale.start_unix_time = startUtc;
    stale.queueLen = 2;
    stale.queuePos = 1;
    stale.queue[0] = { 0, 5UL * 60000UL };
    stale.queue[1] = { 1, 5UL * 60000UL };
    stale.zone_dur_min[0] = 5;
    stale.zone_dur_min[1] = 0;
    stale.trigger = WaterTrigger::AUTO;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(stale));

    // Reboot after RECOVERY_MAX_AGE_S (expired) -> must NOT append ghost {5,0,0,0} row
    gState.now = { 2026, 6, 15, 11, 0, 0, 1, RTClock::localToUtc(DateTime(2026, 6, 15, 11, 0, 0)).unixtime() };
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    HistoryEntry last = {};
    TEST_ASSERT_EQUAL_UINT8(1, history.readLast(1, &last));
    TEST_ASSERT_EQUAL_UINT8(5, last.zone_dur[0]);
    TEST_ASSERT_EQUAL_UINT8(5, last.zone_dur[1]);
}

static void test_watering_max_retry_abort_stamps_auto_slot_and_wait_overhead_safety_gap(void) {
    // M-1: If AUTO recovery aborts at MAX_RECOVERY_RETRIES while KEY_SCHED_TR was missing,
    // WateringController::begin() must stamp the elapsed slot so boot catch-up does not re-fire.
    gState.mode = AppMode::MEDIO; // 08:00, 20:00
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.suspended = false;
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 5;
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    const DateTime slotUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0));
    const DateTime bootUtc(slotUtc.unixtime() + 300UL); // 08:05
    const DateTime bootLoc = RTClock::utcToLocal(bootUtc);
    gState.now = { bootLoc.year(), bootLoc.month(), bootLoc.day(), bootLoc.hour(), bootLoc.minute(),
                   bootLoc.second(), bootLoc.dayOfTheWeek(), bootUtc.unixtime() };
    scheduler.clearLastTriggers(); // simulate brownout before KEY_SCHED_TR was persisted

    RecoveryState rs = {};
    rs.active = true;
    rs.retry_count = MAX_RECOVERY_RETRIES;
    rs.start_unix_time = slotUtc.unixtime();
    rs.queueLen = 1;
    rs.queuePos = 0;
    rs.queue[0] = { 0, 5UL * 60000UL };
    rs.trigger = WaterTrigger::AUTO;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));

    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // Boot scheduler immediately afterward -> must NOT re-fire 08:00 via catch-up
    scheduler = Scheduler();
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // L-13: Inter-zone wait + deadtime overhead counts toward SAFETY_GAP_SEC
    // Next slot is 20:00; place boot at 17:54:55 with 1 zone (5 min) at queuePos==1 (+5s initial wait -> ends 18:00:01)
    const DateTime nextSlotUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 20, 0, 0));
    const DateTime tightUtc(nextSlotUtc.unixtime() - SAFETY_GAP_SEC - 305UL); // 5m05s before 18:00 -> raw 300s would pass, +5s wait +20ms deadtime = 306s -> exceeds gap!
    const DateTime tightLoc = RTClock::utcToLocal(tightUtc);
    gState.now = { tightLoc.year(), tightLoc.month(), tightLoc.day(), tightLoc.hour(), tightLoc.minute(),
                   tightLoc.second(), tightLoc.dayOfTheWeek(), tightUtc.unixtime() };

    RecoveryState rs2 = {};
    rs2.active = true;
    rs2.retry_count = 0;
    rs2.start_unix_time = tightUtc.unixtime() - 600UL;
    rs2.queueLen = 2;
    rs2.queuePos = 1;
    rs2.queue[0] = { 0, 5UL * 60000UL };
    rs2.queue[1] = { 1, 5UL * 60000UL };
    rs2.trigger = WaterTrigger::MANUAL;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rs2));

    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_watering_completed_cycle_with_failed_nvs_clear_does_not_rewater_on_reboot(void) {
    // [F4] If a cycle completes and records to history while NVS recovery-clear fails,
    // rebooting within RECOVERY_MAX_AGE_S must NOT re-energize valves or append a duplicate row.
    history.clear();
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.mode = AppMode::DESATIVADO;
    gState.zones[0] = { "Z1", true, 3 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    const DateTime startUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 10, 0, 0));
    const DateTime startLoc = RTClock::utcToLocal(startUtc);
    gState.now = { startLoc.year(), startLoc.month(), startLoc.day(),
                   startLoc.hour(), startLoc.minute(), 0,
                   startLoc.dayOfTheWeek(), startUtc.unixtime() };

    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    // Advance past 2-minute checkpoint so rs.zone_dur_min[0] == 2 in NVS
    advanceMockMillis(2UL * 60000UL + 100UL);
    wateringCtrl.update();

    // Fail NVS write during _finishCycle() while allowing LittleFS history.record() to succeed
    Preferences::writeFail = true;
    advanceMockMillis(1UL * 60000UL);
    wateringCtrl.update();
    Preferences::writeFail = false;

    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    // Stale active recovery state remains in NVS because NVS write failed
    RecoveryState stale = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(stale));
    TEST_ASSERT_TRUE(stale.active);

    // Reboot 1 minute later: begin() must recognize the cycle is already recorded in history,
    // clear KEY_RECV, NOT re-energize relays, and NOT duplicate the history row.
    const uint32_t bootUtc = startUtc.unixtime() + 240UL;
    const DateTime bootLoc = RTClock::utcToLocal(DateTime(bootUtc));
    gState.now = { bootLoc.year(), bootLoc.month(), bootLoc.day(),
                   bootLoc.hour(), bootLoc.minute(), bootLoc.second(),
                   bootLoc.dayOfTheWeek(), bootUtc };

    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    RecoveryState cleared = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(cleared));
    TEST_ASSERT_FALSE(cleared.active);
}

static void test_watering_stop_respects_effective_zone_cap(void) {
    // Even if _zoneDurationMs in RAM were somehow inflated past the 20-min hard cap,
    // stop() must bound ran_min against _effectiveZoneDurationMs() (matching update()).
    history.clear();
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    wateringCtrl._zoneDurationMs = 90UL * 60000UL; // artificially inflated past 20 min cap

    advanceMockMillis(25UL * 60000UL);
    wateringCtrl.stop();

    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    HistoryEntry last = {};
    TEST_ASSERT_EQUAL_UINT8(1, history.readLast(1, &last));
    TEST_ASSERT_EQUAL_UINT8(20, last.zone_dur[0]);
}

static void test_watering_p1_reboot_clear_during_test_retry_fail_suppresses_catchup_and_nvs_reopen(void) {
    // 1. [M-1] flushPendingRecoveryClear() & update() clear stale KEY_RECV even during TEST or no-RTC runs
    gState.setup_done = true;
    gState.rtc_valid = true;
    const uint32_t t0 = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 5, 0)).unixtime();
    gState.now = { 2026, 6, 15, 8, 5, 0, 1, t0 };
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1].enabled = false;
    gState.zones[2].enabled = false;
    gState.zones[3].enabled = false;

    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();

    // Stop < 30 s (not logged to history) with NVS writeFail -> stale active KEY_RECV remains on flash
    Preferences::writeFail = true;
    wateringCtrl.stop();
    Preferences::writeFail = false;
    TEST_ASSERT_TRUE(wateringCtrl.hasPendingRecoveryClear());

    // Start TEST run (does not own KEY_RECV), then flushPendingRecoveryClear() as on reboot
    TEST_ASSERT_TRUE(wateringCtrl.startTest(0));
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.flushPendingRecoveryClear();
    TEST_ASSERT_FALSE(wateringCtrl.hasPendingRecoveryClear());
    RecoveryState rsCheck = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rsCheck));
    TEST_ASSERT_FALSE(rsCheck.active);
    wateringCtrl.stop();

    // Same for a no-RTC MANUAL run: update() clears stale KEY_RECV on 5 s backoff
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    Preferences::writeFail = true;
    wateringCtrl.stop();
    Preferences::writeFail = false;
    TEST_ASSERT_TRUE(wateringCtrl.hasPendingRecoveryClear());
    gState.rtc_valid = false;
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    advanceMockMillis(5500UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl.hasPendingRecoveryClear());
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rsCheck));
    TEST_ASSERT_FALSE(rsCheck.active);
    wateringCtrl.stop();

    // 2. [M-2] NVS write failure persisting retry_count++ in begin() aborts recovery AND suppresses
    //    Scheduler catch-up so boot cannot immediately energize the same relays via catch-up.
    storage.clear();
    history.clear();
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO; // slot 0 = 08:00
    gState.rtc_valid = true;
    const uint32_t slotUtc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0)).unixtime();
    const uint32_t bootUtc = slotUtc + 300UL; // 08:05 (within 30 min catch-up window)
    gState.now = { 2026, 6, 15, 8, 5, 0, 1, bootUtc };
    gState.zones[0] = { "Z1", true, 5 };
    TEST_ASSERT_TRUE(storage.save());

    RecoveryState rec = {};
    rec.active = true;
    rec.start_unix_time = slotUtc;
    rec.queuePos = 0;
    rec.queueLen = 1;
    rec.queue[0] = { 0, 5UL * 60000UL };
    rec.trigger = WaterTrigger::AUTO;
    rec.retry_count = 0;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rec));

    scheduler = Scheduler();
    scheduler.loadTriggers(); // zero triggers in NVS -> would normally catch up 08:00
    wateringCtrl = WateringController();
    Serial.reset();
    Preferences::writeFail = true; // Fail retry_count++ persistence before energizing relays
    wateringCtrl.begin();
    Preferences::writeFail = false;
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
#if LOG_LEVEL >= LVL_ERROR
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_REC_SKIP_NVS) != std::string::npos);
#endif

    // Scheduler boot + first tick must NOT launch a fresh AUTO catch-up cycle
    scheduler.begin();
    gState.now.sec = 1;
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));

    // 3. [M-3] When Storage was !_ready at boot, WateringController's clear backoff calls
    //    storage.tryReopen() and recovers cleanly once NVS becomes available.
    storage = Storage();
    Preferences::beginFail = true;
    TEST_ASSERT_FALSE(storage.begin());
    TEST_ASSERT_FALSE(storage.isReady());
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    wateringCtrl.stop(); // fails _clearRecoveryState because !storage.isReady()
    TEST_ASSERT_TRUE(wateringCtrl.hasPendingRecoveryClear());

    Preferences::beginFail = false;
    advanceMockMillis(5500UL);
    wateringCtrl.update();
    TEST_ASSERT_TRUE(storage.isReady());
    TEST_ASSERT_FALSE(wateringCtrl.hasPendingRecoveryClear());
}

static void test_watering_auto_recovery_skips_user_disabled_zones(void) {
    // 1. Seed an interrupted AUTO cycle with Z0 (5m), Z1 (6m), Z2 (7m)
    gState.mode = AppMode::FRACO; // 08:00 daily
    gState.setup_done = true;
    gState.rtc_valid = true;
    DateTime nowLocal(2026, 6, 15, 8, 5, 0);
    uint32_t nowUtc = RTClock::localToUtc(nowLocal).unixtime();
    gState.now = RTClock::toSystemTime(nowLocal, nowUtc);
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1] = { "Z2", false, 0 }; // User disabled Z1 before reboot
    gState.zones[2] = { "Z3", true, 7 };
    gState.zones[3] = { "Z4", false, 0 };

    RecoveryState rs = {};
    rs.active = true;
    rs.start_unix_time = nowUtc - 300UL;
    rs.queuePos = 0;
    rs.queueLen = 3;
    rs.queue[0] = { 0, 5UL * 60000UL };
    rs.queue[1] = { 1, 6UL * 60000UL };
    rs.queue[2] = { 2, 7UL * 60000UL };
    rs.trigger = WaterTrigger::AUTO;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));

    // Reboot: Z1 must be filtered out, resuming only [Z0, Z2]
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(2, wateringCtrl._queueLen);
    TEST_ASSERT_EQUAL_UINT8(0, wateringCtrl._queue[0].zone_idx);
    TEST_ASSERT_EQUAL_UINT8(2, wateringCtrl._queue[1].zone_idx);
    wateringCtrl.stop();

    // 2. If user disabled ALL zones before reboot, AUTO recovery must abort (and record partial minutes)
    for (int z = 0; z < NUM_ZONES; z++) {
        gState.zones[z].enabled = false;
        gState.zones[z].duration_min = 0;
    }
    rs = {};
    rs.active = true;
    rs.start_unix_time = nowUtc - 300UL;
    rs.queuePos = 1;
    rs.queueLen = 2;
    rs.queue[0] = { 0, 5UL * 60000UL };
    rs.queue[1] = { 1, 6UL * 60000UL };
    rs.zone_dur_min[0] = 5;
    rs.trigger = WaterTrigger::AUTO;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));
    history.clear();

    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_2));
    // Partial Z0 minutes preserved in history and KEY_RECV cleared
    HistoryEntry h = {};
    TEST_ASSERT_EQUAL_UINT8(1, history.readLast(1, &h));
    TEST_ASSERT_EQUAL_UINT8(5, h.zone_dur[0]);
    RecoveryState cleared = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(cleared));
    TEST_ASSERT_FALSE(cleared.active);

    // 3. CUSTOM recovery must still resume its explicitly selected zones even when gState.zones are disabled
    rs.trigger = WaterTrigger::CUSTOM;
    rs.queuePos = 0;
    rs.queueLen = 1;
    rs.queue[0] = { 1, 6UL * 60000UL };
    memset(rs.zone_dur_min, 0, sizeof(rs.zone_dur_min));
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(1, wateringCtrl.currentZone());
}

static void test_watering_recovery_abort_blocks_dst_pass2(void) {
    const ModeSchedule origCustom = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    const DateTime pass1Utc(2026, 10, 25, 0, 5, 0); // 01:05 WEST (EU DST fall-back Pass 1)
    const DateTime pass2Utc(2026, 10, 25, 1, 5, 0); // 01:05 WET  (Pass 2, 1 h later)
    const DateTime pass1Loc = RTClock::utcToLocal(pass1Utc);
    const DateTime pass2Loc = RTClock::utcToLocal(pass2Utc);

    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 1;
    cs.slots[0] = { pass1Loc.hour(), pass1Loc.minute() };

    auto runCase = [&](uint8_t startRetryCount, bool failRetrySave) {
        storage.clear();
        history.clear();
        gState.setup_done = true;
        gState.auto_dst = true;
        gState.mode = AppMode::PERSONALIZADO;
        gState.rtc_valid = true;
        gState.now = RTClock::toSystemTime(RTClock::utcToLocal(DateTime(pass1Utc.unixtime() + 120UL)),
                                           pass1Utc.unixtime() + 120UL);
        gState.zones[0] = { "Z1", true, 5 };
        for (int i = 1; i < NUM_ZONES; i++) gState.zones[i].enabled = false;
        TEST_ASSERT_TRUE(storage.save());

        RecoveryState rec = {};
        rec.active = true;
        rec.start_unix_time = pass1Utc.unixtime();
        rec.queuePos = 0;
        rec.queueLen = 1;
        rec.queue[0] = { 0, 5UL * 60000UL };
        rec.trigger = WaterTrigger::AUTO;
        rec.retry_count = startRetryCount;
        TEST_ASSERT_TRUE(storage.saveRecoveryState(rec));

        scheduler = Scheduler();
        scheduler.loadTriggers(); // KEY_SCHED_TR empty
        wateringCtrl = WateringController();
        Preferences::writeFail = failRetrySave;
        wateringCtrl.begin();
        Preferences::writeFail = false;

        TEST_ASSERT_FALSE(wateringCtrl.isActive());
        TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));

        // Advance to EU DST fall-back Pass 2: must stay blocked by blockDstPass2=true
        scheduler.begin();
        gState.now = RTClock::toSystemTime(pass2Loc, pass2Utc.unixtime());
        scheduler.update();
        TEST_ASSERT_FALSE(wateringCtrl.isActive());
        TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    };

    // 1. MAX_RECOVERY_RETRIES exhausted on Pass 1
    runCase(MAX_RECOVERY_RETRIES, false);
    // 2. Expired AUTO recovery on Pass 1 (Pass 2 inside 2 h safety gap) with NVS write failure
    runCase(0, true);

    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO] = origCustom;
}

static void test_watering_expired_auto_recovery_does_not_suppress_newer_missed_slot(void) {
    const ModeSchedule origCustom = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.day_pattern = DayPattern::DAILY;
    cs.slot_count = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 9, 0 };

    storage.clear();
    history.clear();
    gState.setup_done = true;
    gState.mode = AppMode::PERSONALIZADO;
    gState.rtc_valid = true;
    gState.zones[0] = { "Z1", true, 5 };
    for (int i = 1; i < NUM_ZONES; i++) {
        gState.zones[i].enabled = false;
        gState.zones[i].duration_min = 0;
    }
    TEST_ASSERT_TRUE(storage.save());

    // 08:00 AUTO cycle started and lost power at 08:05; power returns at 09:05 (5 min after 09:00 slot)
    const DateTime slot0Utc = RTClock::localToUtc(DateTime(2026, 6, 15, 8, 0, 0));
    const DateTime bootUtc  = RTClock::localToUtc(DateTime(2026, 6, 15, 9, 5, 0));
    gState.now = RTClock::toSystemTime(RTClock::utcToLocal(bootUtc), bootUtc.unixtime());

    RecoveryState rec = {};
    rec.active = true;
    rec.start_unix_time = slot0Utc.unixtime();
    rec.queuePos = 0;
    rec.queueLen = 1;
    rec.queue[0] = { 0, 5UL * 60000UL };
    rec.trigger = WaterTrigger::AUTO;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rec));

    scheduler = Scheduler();
    scheduler.loadTriggers();
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    // 08:00 recovery is expired because 09:00 passed while powered off
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // Scheduler must still catch up the missed 09:00 slot (must NOT be suppressed by 08:00 abort)
    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, wateringCtrl.activeTrigger());
    wateringCtrl.stop();

    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO] = origCustom;
}

static void test_watering_auto_recovery_clamps_reduced_zone_durations(void) {
    const DateTime nowDt(2026, 6, 15, 10, 5, 0);
    const uint32_t nowUtc = RTClock::localToUtc(nowDt).unixtime();
    gState.now = RTClock::toSystemTime(nowDt, nowUtc);
    gState.rtc_valid = true;
    gState.setup_done = true;
    gState.mode = AppMode::FRACO;

    // 1. Active Z0 ran 4 min out of 10 min, user reduced Z0 to 5 min and Z1 from 12 min to 3 min
    gState.zones[0] = { "Z1", true, 5 };
    gState.zones[1] = { "Z2", true, 3 };
    gState.zones[2] = { "Z3", true, 15 }; // increased from 6 min -> must not extend beyond 6 min
    gState.zones[3] = { "Z4", false, 0 };

    RecoveryState rs = {};
    rs.active = true;
    rs.start_unix_time = nowUtc - 300UL;
    rs.queuePos = 0;
    rs.queueLen = 3;
    rs.queue[0] = { 0, 6UL * 60000UL };  // 6 min remaining in NVS, but 5 - 4 = 1 min left
    rs.queue[1] = { 1, 12UL * 60000UL }; // clamped to 3 min
    rs.queue[2] = { 2, 6UL * 60000UL };  // stays 6 min (<= 15 min)
    rs.zone_dur_min[0] = 4;
    rs.trigger = WaterTrigger::AUTO;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));

    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(3, wateringCtrl._queueLen);
    TEST_ASSERT_EQUAL_UINT32(1UL * 60000UL, wateringCtrl._queue[0].duration_ms);
    TEST_ASSERT_EQUAL_UINT32(3UL * 60000UL, wateringCtrl._queue[1].duration_ms);
    TEST_ASSERT_EQUAL_UINT32(6UL * 60000UL, wateringCtrl._queue[2].duration_ms);
    wateringCtrl.stop();

    // 2. Active Z0 already ran 4 min and user reduced Z0 to 3 min -> Z0 skipped, resumes directly at Z1
    history.clear();
    gState.zones[0] = { "Z1", true, 3 };
    gState.zones[1] = { "Z2", true, 4 };
    gState.zones[2] = { "Z3", false, 0 };
    rs = {};
    rs.active = true;
    rs.start_unix_time = nowUtc - 300UL;
    rs.queuePos = 0;
    rs.queueLen = 2;
    rs.queue[0] = { 0, 6UL * 60000UL };
    rs.queue[1] = { 1, 10UL * 60000UL };
    rs.zone_dur_min[0] = 4;
    rs.trigger = WaterTrigger::AUTO;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(rs));

    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(1, wateringCtrl._queueLen);
    TEST_ASSERT_EQUAL_UINT8(1, wateringCtrl.currentZone());
    TEST_ASSERT_EQUAL_UINT32(4UL * 60000UL, wateringCtrl._queue[0].duration_ms);
    wateringCtrl.stop();
}

static void test_watering_failed_checkpoint_rolls_back_retries_and_flushes_on_reboot(void) {
    const DateTime nowDt(2026, 6, 15, 10, 0, 0);
    const uint32_t nowUtc = RTClock::localToUtc(nowDt).unixtime();
    gState.now = RTClock::toSystemTime(nowDt, nowUtc);
    gState.rtc_valid = true;
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 10 };
    gState.zones[1] = { "Z2", false, 0 };
    gState.zones[2] = { "Z3", false, 0 };
    gState.zones[3] = { "Z4", false, 0 };

    // 1. Initial _activateQueue() NVS write fails -> checkpointBeforeReboot() in min 0 still flushes KEY_RECV
    Preferences::writeFail = true;
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    TEST_ASSERT_TRUE(wateringCtrl._recoverySaveDirty);
    Preferences::writeFail = false;

    // Even during RELAY_DEADTIME, checkpointBeforeReboot() flushes dirty initial save
    wateringCtrl.checkpointBeforeReboot();
    TEST_ASSERT_FALSE(wateringCtrl._recoverySaveDirty);
    RecoveryState rs = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rs));
    TEST_ASSERT_TRUE(rs.active);
    TEST_ASSERT_EQUAL_UINT32(10UL * 60000UL, rs.queue[0].duration_ms);

    // Advance into WATERING and fail the 2-min periodic checkpoint
    advanceMockMillis(RELAY_DEADTIME_MS + 5);
    wateringCtrl.update();
    TEST_ASSERT_EQUAL(WateringController::Phase::WATERING, wateringCtrl.phase());

    Preferences::writeFail = true;
    advanceMockMillis(120000UL); // min 2
    wateringCtrl.update();
    // _checkpointedMin and duration_ms must roll back cleanly on write failure
    TEST_ASSERT_EQUAL_UINT8(0, wateringCtrl._checkpointedMin);
    TEST_ASSERT_EQUAL_UINT32(10UL * 60000UL, wateringCtrl._queue[0].duration_ms);
    TEST_ASSERT_TRUE(wateringCtrl._recoverySaveDirty);

    // Within 30 s retry backoff, update() must NOT spam NVS writes; once NVS recovers, checkpointBeforeReboot() flushes min 2
    Preferences::writeFail = false;
    advanceMockMillis(5000UL);
    wateringCtrl.update(); // still within 30 s backoff
    TEST_ASSERT_TRUE(wateringCtrl._recoverySaveDirty);

    wateringCtrl.checkpointBeforeReboot();
    TEST_ASSERT_FALSE(wateringCtrl._recoverySaveDirty);
    TEST_ASSERT_EQUAL_UINT8(2, wateringCtrl._checkpointedMin);
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rs));
    TEST_ASSERT_EQUAL_UINT8(2, rs.zone_dur_min[0]);
    TEST_ASSERT_EQUAL_UINT32(8UL * 60000UL, rs.queue[0].duration_ms);

    // 2. Fail min-4 checkpoint, then let 30 s backoff elapse -> update() retries automatically and succeeds
    Preferences::writeFail = true;
    advanceMockMillis(120000UL); // min 4
    wateringCtrl.update();
    TEST_ASSERT_TRUE(wateringCtrl._recoverySaveDirty);
    TEST_ASSERT_EQUAL_UINT8(2, wateringCtrl._checkpointedMin);
    Preferences::writeFail = false;

    advanceMockMillis(30000UL);
    wateringCtrl.update();
    TEST_ASSERT_FALSE(wateringCtrl._recoverySaveDirty);
    TEST_ASSERT_EQUAL_UINT8(4, wateringCtrl._checkpointedMin);
    TEST_ASSERT_TRUE(storage.loadRecoveryState(rs));
    TEST_ASSERT_EQUAL_UINT8(4, rs.zone_dur_min[0]);
    TEST_ASSERT_EQUAL_UINT32(6UL * 60000UL, rs.queue[0].duration_ms);
    wateringCtrl.stop();
}

static void test_watering_short_manual_subsumption_and_filtered_auto_suppresses_slot(void) {
    // 1. Completed 2-min single-zone MANUAL cycle (zero mid-zone checkpoints -> zone_dur_min={0,0,0,0})
    //    with failed NVS clear must NOT re-water or duplicate history on reboot.
    const DateTime startDt(2026, 6, 15, 10, 0, 40);
    const uint32_t startUtc = RTClock::localToUtc(startDt).unixtime();
    gState.now = RTClock::toSystemTime(startDt, startUtc);
    gState.rtc_valid = true;
    gState.setup_done = true;
    gState.mode = AppMode::FRACO;
    gState.zones[0] = { "Z1", true, 2 };
    for (int i = 1; i < NUM_ZONES; i++) {
        gState.zones[i].enabled = false;
        gState.zones[i].duration_min = 0;
    }
    history.clear();

    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();

    Preferences::writeFail = true;
    advanceMockMillis(2UL * 60000UL + 50UL);
    wateringCtrl.update();
    Preferences::writeFail = false;

    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    RecoveryState stale = {};
    TEST_ASSERT_TRUE(storage.loadRecoveryState(stale));
    TEST_ASSERT_TRUE(stale.active);
    TEST_ASSERT_EQUAL_UINT8(0, stale.zone_dur_min[0]); // never checkpointed before completion

    const uint32_t bootUtc = startUtc + 180UL;
    gState.now = RTClock::toSystemTime(RTClock::utcToLocal(DateTime(bootUtc)), bootUtc);
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
    TEST_ASSERT_EQUAL_UINT8(RELAY_OFF, digitalRead(PIN_RELAY_1));
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());
    TEST_ASSERT_TRUE(storage.loadRecoveryState(stale));
    TEST_ASSERT_FALSE(stale.active);

    // 2. Completed 1-min MANUAL cycle started at :10 (second < 30) with failed NVS clear is also subsumed,
    //    while a genuine back-to-back manual run started at :45 in the same minute after a 1-min run still resumes.
    history.clear();
    const DateTime s1Dt(2026, 6, 15, 11, 0, 10);
    const uint32_t s1Utc = RTClock::localToUtc(s1Dt).unixtime();
    gState.now = RTClock::toSystemTime(s1Dt, s1Utc);
    gState.zones[0] = { "Z1", true, 1 };
    TEST_ASSERT_TRUE(wateringCtrl.startGeneral(WaterTrigger::MANUAL));
    advanceMockMillis(RELAY_DEADTIME_MS + 10);
    wateringCtrl.update();
    Preferences::writeFail = true;
    advanceMockMillis(60000UL + 50UL);
    wateringCtrl.update();
    Preferences::writeFail = false;
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    gState.now = RTClock::toSystemTime(RTClock::utcToLocal(DateTime(s1Utc + 90UL)), s1Utc + 90UL);
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    // Back-to-back manual run started at :45 in the same minute (11:00) after the 1-min run
    RecoveryState b2b = {};
    b2b.active = true;
    b2b.start_unix_time = s1Utc + 35UL; // 11:00:45
    b2b.queuePos = 0;
    b2b.queueLen = 1;
    b2b.queue[0] = { 0, 2UL * 60000UL };
    b2b.trigger = WaterTrigger::MANUAL;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(b2b));
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();

    // 3. Aborted AUTO recovery when _filterAutoRecoveryQueue() drops all remaining zones
    //    (e.g. Z0 already ran 4 min, user shortened Z0 to 3 min) must stamp the slot so scheduler
    //    cannot retroactively catch up and re-run Z0 after reboot.
    storage.clear();
    history.clear();
    const DateTime slotDt(2026, 6, 15, 8, 0, 0);
    const uint32_t slotUtc = RTClock::localToUtc(slotDt).unixtime();
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.mode = AppMode::FRACO; // single daily slot at 08:00
    gState.zones[0] = { "Z1", true, 3 }; // shortened below already-ran 4 min
    for (int i = 1; i < NUM_ZONES; i++) {
        gState.zones[i].enabled = false;
        gState.zones[i].duration_min = 0;
    }
    gState.now = RTClock::toSystemTime(RTClock::utcToLocal(DateTime(slotUtc + 300UL)), slotUtc + 300UL);
    TEST_ASSERT_TRUE(storage.save());

    RecoveryState autoRec = {};
    autoRec.active = true;
    autoRec.start_unix_time = slotUtc;
    autoRec.queuePos = 0;
    autoRec.queueLen = 1;
    autoRec.queue[0] = { 0, 4UL * 60000UL };
    autoRec.zone_dur_min[0] = 4; // already exceeded 3-min configured duration
    autoRec.trigger = WaterTrigger::AUTO;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(autoRec));

    scheduler = Scheduler();
    scheduler.loadTriggers(); // KEY_SCHED_TR empty
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());

    scheduler.begin();
    scheduler.update();
    TEST_ASSERT_FALSE(wateringCtrl.isActive());
}

static void test_watering_dst_pass2_manual_recovery_not_subsumed_by_pass1_history(void) {
    // Complete a 2-min MANUAL run during EU DST fall-back Pass 1 (2026-10-25 00:30 UTC -> local 01:30).
    // Then start a second MANUAL run 60 min later during Pass 2 (01:30 UTC -> local 01:30) and
    // reboot before the 2-min checkpoint: Pass 2 MUST resume and NOT be subsumed by Pass 1's history.
    storage.clear();
    history.clear();
    gState.setup_done = true;
    gState.rtc_valid = true;
    gState.auto_dst = true;
    gState.mode = AppMode::DESATIVADO;
    gState.zones[0] = { "Z1", true, 5 };
    for (int z = 1; z < NUM_ZONES; z++) {
        gState.zones[z].enabled = false;
        gState.zones[z].duration_min = 0;
    }
    TEST_ASSERT_TRUE(storage.save());

    const uint32_t pass1Utc = DateTime(2026, 10, 25, 0, 30, 0).unixtime();
    const uint32_t pass2Utc = DateTime(2026, 10, 25, 1, 30, 0).unixtime();
    const DateTime pass1Loc = RTClock::utcToLocal(DateTime(pass1Utc));

    HistoryEntry p1Entry = {};
    p1Entry.year = pass1Loc.year();
    p1Entry.month = pass1Loc.month();
    p1Entry.day = pass1Loc.day();
    p1Entry.hour = pass1Loc.hour();
    p1Entry.min = pass1Loc.minute();
    p1Entry.zone_dur[0] = 5;
    p1Entry.trigger = WaterTrigger::MANUAL;
    history.record(p1Entry, false);
    TEST_ASSERT_EQUAL_UINT16(1, history.entryCount());

    RecoveryState p2Rec = {};
    p2Rec.active = true;
    p2Rec.start_unix_time = pass2Utc + 10UL; // 01:30:10 UTC (Pass 2, same local HH:MM)
    p2Rec.queuePos = 0;
    p2Rec.queueLen = 1;
    p2Rec.queue[0] = { 0, 5UL * 60000UL };
    p2Rec.trigger = WaterTrigger::MANUAL;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(p2Rec));

    gState.now = RTClock::toSystemTime(RTClock::utcToLocal(DateTime(pass2Utc + 40UL)), pass2Utc + 40UL);
    wateringCtrl = WateringController();
    wateringCtrl.begin();
    TEST_ASSERT_TRUE(wateringCtrl.isActive());
    wateringCtrl.stop();
}

};

int main(void) {
    UNITY_BEGIN();
    RUN_UT(test_watering_general_builds_queue_and_skips_disabled);
    RUN_UT(test_watering_custom_selection);
    RUN_UT(test_watering_dead_time_and_relay_activation);
    RUN_UT(test_watering_emergency_stop);
    RUN_UT(test_watering_test_run_does_not_log_to_history);
    RUN_UT(test_watering_blackout_recovery_resumes_interrupted_cycle);
    RUN_UT(test_watering_multi_zone_sequence_and_history_logging);
    RUN_UT(test_watering_emergency_stop_partial_duration_recorded);
    RUN_UT(test_watering_empty_selection_does_not_activate);
    RUN_UT(test_watering_recovery_rejects_corrupted_and_suspended_states);
    RUN_UT(test_watering_inter_zone_wait_updates_upcoming_zone_index);
    RUN_UT(test_watering_deenergize_relays_preserves_recovery_state);
    RUN_UT(test_watering_recovery_retry_cap_and_stable_reset);
    RUN_UT(test_watering_invalid_custom_duration_preserves_active_cycle);
    RUN_UT(test_watering_logs_seconds_for_test_and_clean_stop_during_deadtime);
    RUN_UT(test_watering_oob_deadtime_guard_cycle_done_order_and_arg_warnings);
    RUN_UT(test_watering_max_zone_cap_and_periodic_pin_refresh);
    RUN_UT(test_watering_inter_zone_wait_pin_refresh_and_clamped_start_log);
    RUN_UT(test_watering_mid_cycle_rtc_set_and_aborted_recovery_history);
    RUN_UT(test_watering_begin_core3_periman_glitch_free_relay_off);
    RUN_UT(test_watering_manual_recovery_under_suspension_and_dead_rtc_partial_history);
    RUN_UT(test_watering_refuses_preemption_while_active);
    RUN_UT(test_watering_retries_failed_recovery_clear_even_after_test_run);
    RUN_UT(test_watering_recovery_blocked_on_config_failure_incomplete_setup_and_disabled_auto);
    RUN_UT(test_watering_live_countdown_queue_step_and_clear_backoff);
    RUN_UT(test_watering_partial_recovery_history_deduplicates_across_failed_clear_reboots);
    RUN_UT(test_watering_max_retry_abort_stamps_auto_slot_and_wait_overhead_safety_gap);
    RUN_UT(test_watering_completed_cycle_with_failed_nvs_clear_does_not_rewater_on_reboot);
    RUN_UT(test_watering_stop_respects_effective_zone_cap);
    RUN_UT(test_watering_p1_reboot_clear_during_test_retry_fail_suppresses_catchup_and_nvs_reopen);
    RUN_UT(test_watering_auto_recovery_skips_user_disabled_zones);
    RUN_UT(test_watering_recovery_abort_blocks_dst_pass2);
    RUN_UT(test_watering_expired_auto_recovery_does_not_suppress_newer_missed_slot);
    RUN_UT(test_watering_auto_recovery_clamps_reduced_zone_durations);
    RUN_UT(test_watering_failed_checkpoint_rolls_back_retries_and_flushes_on_reboot);
    RUN_UT(test_watering_short_manual_subsumption_and_filtered_auto_suppresses_slot);
    RUN_UT(test_watering_dst_pass2_manual_recovery_not_subsumed_by_pass1_history);
    return UNITY_END();
}
