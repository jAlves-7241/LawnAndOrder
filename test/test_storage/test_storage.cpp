#include <unity.h>
#include "TestCommon.h"
#include "../../test/mocks/TestCommon.cpp"
#include "../../src/AppState.cpp"
#include "Storage.h"
#include "../../src/Storage.cpp"

struct UnitTestAccess {
static void recomputeHexCrc(char* hex) {
    size_t nBytes = sizeof(AppConfigBlob);
    uint8_t raw[sizeof(AppConfigBlob)] = {};
    for (size_t i = 0; i < nBytes; i++) {
        char tmp[3] = { hex[i * 2], hex[i * 2 + 1], '\0' };
        raw[i] = (uint8_t)strtoul(tmp, nullptr, 16);
    }
    uint16_t crc = Storage::_crc16(raw, offsetof(AppConfigBlob, crc16));
    raw[offsetof(AppConfigBlob, crc16)]     = (uint8_t)(crc & 0xFF);
    raw[offsetof(AppConfigBlob, crc16) + 1] = (uint8_t)((crc >> 8) & 0xFF);
    for (size_t i = 0; i < nBytes; i++) {
        snprintf(&hex[i * 2], 3, "%02X", raw[i]);
    }
}

static void test_storage_export_hex_length_and_format(void) {
    char hex[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(hex, sizeof(hex));

    // Must be exactly sizeof(AppConfigBlob) * 2 characters (136 for v6)
    size_t expectedLen = sizeof(AppConfigBlob) * 2;
    TEST_ASSERT_EQUAL_UINT32(expectedLen, strlen(hex));

    // Verify all characters are valid uppercase hexadecimal
    for (size_t i = 0; i < expectedLen; i++) {
        char c = hex[i];
        bool isHex = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
        TEST_ASSERT_TRUE(isHex);
    }
}

static void test_storage_export_and_import_roundtrip(void) {
    // 1. Set specific configuration in gState
    gState.mode = AppMode::INTENSO;
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 12;
    gState.zones[1].enabled = false;
    gState.zones[1].duration_min = 0;
    gState.zones[2].enabled = true;
    gState.zones[2].duration_min = 18;
    gState.zones[3].enabled = true;
    gState.zones[3].duration_min = 5;
    gState.backlight_timeout_ms = 60000;
    gState.auto_dst = true;
    gState.setup_done = true;
    gState.suspended_until = 1770000000UL;

    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.interval_days = 3;
    cs.slot_count = 2;
    cs.slots[0].hour = 6;
    cs.slots[0].minute = 15;
    cs.slots[1].hour = 20;
    cs.slots[1].minute = 45;

    // 2. Export to hex
    char hex[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(hex, sizeof(hex));

    // 3. Reset gState to default values
    initAppState();
    TEST_ASSERT_EQUAL(AppMode::DESATIVADO, gState.mode);
    TEST_ASSERT_FALSE(gState.setup_done);

    // 4. Import hex and verify restored state
    bool ok = storage.importConfigHex(hex);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL(AppMode::INTENSO, gState.mode);
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_TRUE(gState.auto_dst);
    TEST_ASSERT_EQUAL_UINT32(60000, gState.backlight_timeout_ms);
    TEST_ASSERT_EQUAL_UINT32(1770000000UL, gState.suspended_until);
    TEST_ASSERT_TRUE(gState.suspended);

    TEST_ASSERT_TRUE(gState.zones[0].enabled);
    TEST_ASSERT_EQUAL_UINT8(12, gState.zones[0].duration_min);
    TEST_ASSERT_FALSE(gState.zones[1].enabled);
    TEST_ASSERT_EQUAL_UINT8(0, gState.zones[1].duration_min);
    TEST_ASSERT_TRUE(gState.zones[2].enabled);
    TEST_ASSERT_EQUAL_UINT8(18, gState.zones[2].duration_min);

    // Verify custom schedule restored
    const ModeSchedule& restoredCs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    TEST_ASSERT_EQUAL_UINT8(3, restoredCs.interval_days);
    TEST_ASSERT_EQUAL_UINT8(2, restoredCs.slot_count);
    TEST_ASSERT_EQUAL_UINT8(6, restoredCs.slots[0].hour);
    TEST_ASSERT_EQUAL_UINT8(15, restoredCs.slots[0].minute);
    TEST_ASSERT_EQUAL_UINT8(20, restoredCs.slots[1].hour);
    TEST_ASSERT_EQUAL_UINT8(45, restoredCs.slots[1].minute);
}

static void test_storage_import_rejects_invalid_inputs(void) {
    // 1. Null pointer
    TEST_ASSERT_FALSE(storage.importConfigHex(nullptr));

    // 2. Wrong length
    TEST_ASSERT_FALSE(storage.importConfigHex("0102030405"));

    // 3. Non-hex characters
    std::string invalidHex(sizeof(AppConfigBlob) * 2, 'G');
    TEST_ASSERT_FALSE(storage.importConfigHex(invalidHex.c_str()));

    // 4. Invalid mode byte (> _COUNT) with recomputed valid CRC must be rejected by _validateImportBlob()
    char hex[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(hex, sizeof(hex));
    // Blob byte 1 is mode (chars 2 and 3 in hex string)
    hex[2] = 'F';
    hex[3] = 'F'; // Mode 255
    recomputeHexCrc(hex);
    Serial.reset();
    TEST_ASSERT_FALSE(storage.importConfigHex(hex));
#if LOG_LEVEL >= LVL_WARN
    char expectedModeErr[64];
    snprintf(expectedModeErr, sizeof(expectedModeErr), TXT_LOG_NVS_IMP_INV_MODE, 255);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedModeErr) != std::string::npos);
#endif
}

static void test_storage_recovery_state_roundtrip(void) {
    RecoveryState rs = {};
    rs.version = NVS_VERSION;
    rs.active = true;
    rs.start_unix_time = 1768000000UL;
    rs.queuePos = 1;
    rs.queueLen = 3;
    rs.queue[0] = { 0, 600000 };
    rs.queue[1] = { 2, 900000 };
    rs.queue[2] = { 3, 300000 };
    rs.zone_dur_min[0] = 10;
    rs.zone_dur_min[2] = 15;
    rs.zone_dur_min[3] = 5;
    rs.trigger = WaterTrigger::AUTO;
    rs.retry_count = 2;

    storage.saveRecoveryState(rs);

    RecoveryState loaded = {};
    bool ok = storage.loadRecoveryState(loaded);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_TRUE(loaded.active);
    TEST_ASSERT_EQUAL_UINT32(1768000000UL, loaded.start_unix_time);
    TEST_ASSERT_EQUAL_UINT8(1, loaded.queuePos);
    TEST_ASSERT_EQUAL_UINT8(3, loaded.queueLen);
    TEST_ASSERT_EQUAL_UINT8(2, loaded.queue[1].zone_idx);
    TEST_ASSERT_EQUAL_UINT32(900000, loaded.queue[1].duration_ms);
    TEST_ASSERT_EQUAL(WaterTrigger::AUTO, loaded.trigger);
    TEST_ASSERT_EQUAL_UINT8(2, loaded.retry_count);

    // Corrupting a byte in NVS KEY_RECV without recomputing CRC must be rejected
    RecoveryState rawRs = {};
    TEST_ASSERT_EQUAL_UINT32(sizeof(rawRs), prefs.getBytes(KEY_RECV, &rawRs, sizeof(rawRs)));
    rawRs.queuePos = 0;
    prefs.putBytes(KEY_RECV, &rawRs, sizeof(rawRs));
    TEST_ASSERT_FALSE(storage.loadRecoveryState(loaded));
}

static void test_storage_recovery_state_rejects_legacy_size_ver_bool_and_crc_bitflip(void) {
    RecoveryState rs = {};
    rs.version = NVS_VERSION;
    rs.active = true;
    rs.start_unix_time = 1768000000UL;
    rs.queuePos = 0;
    rs.queueLen = 1;
    rs.queue[0] = { 0, 600000UL };
    rs.trigger = WaterTrigger::AUTO;
    rs.retry_count = 1;
    storage.saveRecoveryState(rs);

    RecoveryState sentinel = {};
    sentinel.queuePos = 3;
    sentinel.retry_count = 7;
    sentinel.start_unix_time = 999UL;

    // 1. Legacy pre-CRC 34-byte blob must be rejected without mutating caller's struct
    uint8_t legacy[34] = {};
    legacy[0] = NVS_VERSION;
    legacy[1] = 1;
    prefs.putBytes(KEY_RECV, legacy, sizeof(legacy));
    RecoveryState loaded = sentinel;
    Serial.reset();
    TEST_ASSERT_FALSE(storage.loadRecoveryState(loaded));
    TEST_ASSERT_EQUAL_UINT8(3, loaded.queuePos);
    TEST_ASSERT_EQUAL_UINT8(7, loaded.retry_count);
    TEST_ASSERT_EQUAL_UINT32(999UL, loaded.start_unix_time);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_NVS_RSN_SIZE) != std::string::npos);
#endif

    // 2. Wrong NVS_VERSION rejected
    storage.saveRecoveryState(rs);
    RecoveryState rawRs = {};
    TEST_ASSERT_EQUAL_UINT32(sizeof(rawRs), prefs.getBytes(KEY_RECV, &rawRs, sizeof(rawRs)));
    rawRs.version = NVS_VERSION - 1;
    prefs.putBytes(KEY_RECV, &rawRs, sizeof(rawRs));
    Serial.reset();
    TEST_ASSERT_FALSE(storage.loadRecoveryState(loaded));
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_NVS_RSN_VER) != std::string::npos);
#endif

    // 3. Invalid active bool byte (> 1) rejected
    storage.saveRecoveryState(rs);
    uint8_t rawBytes[sizeof(RecoveryState)] = {};
    TEST_ASSERT_EQUAL_UINT32(sizeof(rawBytes), prefs.getBytes(KEY_RECV, rawBytes, sizeof(rawBytes)));
    rawBytes[offsetof(RecoveryState, active)] = 2;
    prefs.putBytes(KEY_RECV, rawBytes, sizeof(rawBytes));
    Serial.reset();
    TEST_ASSERT_FALSE(storage.loadRecoveryState(loaded));
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_NVS_RSN_BOOL) != std::string::npos);
#endif

    // 4. Single-bit flip in crc16 itself rejected
    storage.saveRecoveryState(rs);
    TEST_ASSERT_EQUAL_UINT32(sizeof(rawRs), prefs.getBytes(KEY_RECV, &rawRs, sizeof(rawRs)));
    rawRs.crc16 ^= 0x0001U;
    prefs.putBytes(KEY_RECV, &rawRs, sizeof(rawRs));
    Serial.reset();
    TEST_ASSERT_FALSE(storage.loadRecoveryState(loaded));
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_NVS_PART_RECV) != std::string::npos);
#endif
}

static void test_storage_save_and_load_persistence(void) {
    gState.mode = AppMode::FRACO;
    gState.zones[0].duration_min = 14;
    gState.setup_done = true;

    bool saved = storage.save();
    TEST_ASSERT_TRUE(saved);

    // Wipe RAM state
    initAppState();
    TEST_ASSERT_EQUAL(AppMode::DESATIVADO, gState.mode);

    // Load from mock NVS
    bool loaded = storage.load();
    TEST_ASSERT_TRUE(loaded);
    TEST_ASSERT_EQUAL(AppMode::FRACO, gState.mode);
    TEST_ASSERT_EQUAL_UINT8(14, gState.zones[0].duration_min);
    TEST_ASSERT_TRUE(gState.setup_done);
}

static void test_storage_rejects_corrupted_boolean_bytes(void) {
    char hex[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(hex, sizeof(hex));

    // Find offset of auto_dst in hex string (offsetof * 2)
    size_t autoDstHexOffset = offsetof(AppConfigBlob, auto_dst) * 2;
    hex[autoDstHexOffset] = '0';
    hex[autoDstHexOffset + 1] = '2'; // Invalid bool byte (value 2)
    recomputeHexCrc(hex);

    bool ok = storage.importConfigHex(hex);
    TEST_ASSERT_FALSE(ok);
}

static void test_storage_duration_clamping_on_import(void) {
    char hex[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(hex, sizeof(hex));

    // Zone 0 duration is at offsetof(AppConfigBlob, zones[0].duration_min)
    size_t durOffset = (offsetof(AppConfigBlob, zones) + 1) * 2;
    hex[durOffset] = '1';
    hex[durOffset + 1] = 'E'; // 30 minutes in hex (0x1E > 20)

    uint8_t origDur = gState.zones[0].duration_min;
    TEST_ASSERT_FALSE(storage.importConfigHex(hex)); // Bad CRC rejected
    recomputeHexCrc(hex);
    TEST_ASSERT_FALSE(storage.importConfigHex(hex)); // Valid CRC but >20m duration strictly rejected
    TEST_ASSERT_EQUAL_UINT8(origDur, gState.zones[0].duration_min);

    // Valid export must also be rejected while watering is active
    storage.exportConfigHex(hex, sizeof(hex));
    gState.watering.active = true;
    TEST_ASSERT_FALSE(storage.importConfigHex(hex));
    gState.watering.active = false;
    TEST_ASSERT_TRUE(storage.importConfigHex(hex));
}

static void test_storage_import_rejects_version_mismatch(void) {
    char hex[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(hex, sizeof(hex));

    // Change version (first byte / 2 hex chars) to 0xFE
    hex[0] = 'F';
    hex[1] = 'E';
    TEST_ASSERT_FALSE(storage.importConfigHex(hex));
    recomputeHexCrc(hex);
    TEST_ASSERT_FALSE(storage.importConfigHex(hex));
}

static void test_storage_clear_wipes_all(void) {
    gState.mode = AppMode::INTENSO;
    storage.save();

    // Verify it was saved
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::INTENSO, gState.mode);

    // Clear storage
    storage.clear();

    // After clear, load should fail (clean state)
    initAppState();
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::DESATIVADO, gState.mode);
}

static void test_storage_history_cache_persistence(void) {
    HistoryEntry sample[3] = {};
    sample[0] = { 2026, 6, 1, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    sample[1] = { 2026, 6, 2, 8, 0, { 12, 0, 0, 0 }, WaterTrigger::MANUAL, 0 };
    sample[2] = { 2026, 6, 3, 8, 0, { 15, 0, 0, 0 }, WaterTrigger::CUSTOM, 0 };

    storage.saveHistoryCache(sample, sizeof(sample), 99);

    HistoryEntry loaded[3] = {};
    uint16_t loadedCount = 0;
    bool ok = storage.loadHistoryCache(loaded, sizeof(loaded), loadedCount);
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT16(99, loadedCount);
    TEST_ASSERT_EQUAL_UINT8(1, loaded[0].day);
    TEST_ASSERT_EQUAL_UINT8(2, loaded[1].day);
    TEST_ASSERT_EQUAL_UINT8(3, loaded[2].day);
    TEST_ASSERT_EQUAL(WaterTrigger::CUSTOM, loaded[2].trigger);
}

static void test_storage_dormant_custom_overlap_auto_respaced_vs_active_rejected(void) {
    // 1. Fixed mode (MEDIO) with dormant overlapping PERSONALIZADO slots + edited 20m zones
    gState.mode = AppMode::MEDIO;
    for (int i = 0; i < NUM_ZONES; i++) {
        gState.zones[i].enabled = true;
        gState.zones[i].duration_min = 20; // Total cycle ~81 min
    }
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 2;
    cs.interval_days = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 8, 30 }; // Overlaps 81-min cycle!

    TEST_ASSERT_TRUE(storage.save());
    initAppState();

    // Must NOT wipe user config on load when PERSONALIZADO is dormant; must auto-respace
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::MEDIO, gState.mode);
    const ModeSchedule& loadedCs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    uint16_t m0 = loadedCs.slots[0].hour * 60 + loadedCs.slots[0].minute;
    uint16_t m1 = loadedCs.slots[1].hour * 60 + loadedCs.slots[1].minute;
    TEST_ASSERT_GREATER_OR_EQUAL_UINT16(81, m1 - m0);

    // 2. When PERSONALIZADO IS the active mode, overlapping slots in imported hex MUST be rejected
    gState.mode = AppMode::PERSONALIZADO;
    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].slot_count = 2;
    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].slots[0] = { 8, 0 };
    MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO].slots[1] = { 8, 10 };
    char badHex[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(badHex, sizeof(badHex));
    TEST_ASSERT_FALSE(storage.importConfigHex(badHex));
}

static void test_storage_zero_duration_normalizes_enabled_false(void) {
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 0;
    TEST_ASSERT_TRUE(storage.save());
    // Persistence must not mutate caller RAM state; normalization occurs in _stateToBlob() / _blobToState()
    TEST_ASSERT_TRUE(gState.zones[0].enabled);

    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_FALSE(gState.zones[0].enabled);
    TEST_ASSERT_EQUAL_UINT8(0, gState.zones[0].duration_min);
}

static void test_storage_nvs_load_crc_rejection_and_clamping(void) {
    gState.mode = AppMode::FRACO;
    gState.zones[0].enabled = true;
    gState.zones[0].duration_min = 12;
    TEST_ASSERT_TRUE(storage.save());

    AppConfigSlot slot = {};
    TEST_ASSERT_EQUAL_UINT32(sizeof(slot), prefs.getBytes(KEY_CFG, &slot, sizeof(slot)));

    // 1. Corrupt byte in BOTH slots without updating CRC -> load() rejects with CORRUPT
    slot.blob.zones[0].duration_min = 9;
    prefs.putBytes(KEY_CFG, &slot, sizeof(slot));
    prefs.putBytes(KEY_CFG_B, &slot, sizeof(slot));
    initAppState();
    Serial.reset();
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_EQUAL(ConfigLoadResult::CORRUPT, storage.lastLoadResult());
    TEST_ASSERT_TRUE(storage.configLoadFailed());
    TEST_ASSERT_EQUAL(AppMode::DESATIVADO, gState.mode);
#if LOG_LEVEL >= LVL_ERROR
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_NVS_LOAD_FAILED) != std::string::npos);
#endif

    // 2. Corrupted duration > 20 in NVS WITH valid inner & outer CRC -> load() logs warning and fail-safe disables zone
    slot.blob.zones[0].duration_min = 30;
    slot.blob.crc16 = Storage::_crc16((const uint8_t*)&slot.blob, offsetof(AppConfigBlob, crc16));
    slot.slot_crc16 = Storage::_crc16((const uint8_t*)&slot, offsetof(AppConfigSlot, slot_crc16));
    prefs.putBytes(KEY_CFG, &slot, sizeof(slot));
    prefs.putBytes(KEY_CFG_B, &slot, sizeof(slot));
    initAppState();
    Serial.reset();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(ConfigLoadResult::OK, storage.lastLoadResult());
    TEST_ASSERT_FALSE(storage.configLoadFailed());
    TEST_ASSERT_EQUAL_UINT8(0, gState.zones[0].duration_min);
    TEST_ASSERT_FALSE(gState.zones[0].enabled);
#if LOG_LEVEL >= LVL_WARN
    {
        char durWarn[128];
        snprintf(durWarn, sizeof(durWarn), TXT_LOG_NVS_ZONE_DUR_INV,
                 1, 30U, (unsigned)ZONE_MAX_DUR_MIN);
        TEST_ASSERT_TRUE(Serial.outputBuffer.find(durWarn) != std::string::npos);
    }
#endif
}

static void test_storage_dual_slot_ping_pong_backup_and_legacy_compat(void) {
    // 1. Empty NVS (first boot) is EMPTY, NOT a load failure
    initAppState();
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_EQUAL(ConfigLoadResult::EMPTY, storage.lastLoadResult());
    TEST_ASSERT_FALSE(storage.configLoadFailed());

    // 2. First save seeds both cfg and cfg_b (seq=1); second save alternates to newer seq=2
    gState.mode = AppMode::MEDIO;
    gState.setup_done = true;
    TEST_ASSERT_TRUE(storage.save());
    TEST_ASSERT_EQUAL_UINT32(sizeof(AppConfigSlot), prefs.getBytesLength(KEY_CFG));
    TEST_ASSERT_EQUAL_UINT32(sizeof(AppConfigSlot), prefs.getBytesLength(KEY_CFG_B));

    gState.mode = AppMode::INTENSO;
    TEST_ASSERT_TRUE(storage.save());

    AppConfigSlot sA = {}, sB = {};
    TEST_ASSERT_EQUAL_UINT32(sizeof(sA), prefs.getBytes(KEY_CFG, &sA, sizeof(sA)));
    TEST_ASSERT_EQUAL_UINT32(sizeof(sB), prefs.getBytes(KEY_CFG_B, &sB, sizeof(sB)));
    TEST_ASSERT_TRUE((sA.seq == 2 && sB.seq == 1) || (sB.seq == 2 && sA.seq == 1));

    // Reload picks newer seq=2 (INTENSO)
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::INTENSO, gState.mode);

    // 3. Corrupt newer slot -> automatically recovers older valid slot (MEDIO) with warning
    const char* newerKey = (sA.seq > sB.seq) ? KEY_CFG : KEY_CFG_B;
    AppConfigSlot badNewer = (sA.seq > sB.seq) ? sA : sB;
    badNewer.blob.mode ^= 0xFF; // breaks both inner & outer CRC
    prefs.putBytes(newerKey, &badNewer, sizeof(badNewer));

    initAppState();
    Serial.reset();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::MEDIO, gState.mode);
    TEST_ASSERT_FALSE(storage.configLoadFailed());
    TEST_ASSERT_TRUE(storage.hasPendingSave());
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_NVS_BACKUP_USED) != std::string::npos);
#endif
    // Delayed self-heal via Storage::update() restores dual-slot redundancy after 5 s
    advanceMockMillis(5000UL);
    storage.update();
    TEST_ASSERT_FALSE(storage.hasPendingSave());
    TEST_ASSERT_TRUE(storage._backupSeeded);
    AppConfigSlot healedA = {}, healedB = {};
    TEST_ASSERT_EQUAL_UINT32(sizeof(healedA), prefs.getBytes(KEY_CFG, &healedA, sizeof(healedA)));
    TEST_ASSERT_EQUAL_UINT32(sizeof(healedB), prefs.getBytes(KEY_CFG_B, &healedB, sizeof(healedB)));
    TEST_ASSERT_EQUAL_UINT8((uint8_t)AppMode::MEDIO, healedA.blob.mode);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)AppMode::MEDIO, healedB.blob.mode);

    // 4. Version mismatch on stored config reports VERSION_MISMATCH (configLoadFailed == true),
    //    while seq == 0 on a version-mismatched envelope is rejected as CORRUPT.
    storage.clear();
    AppConfigSlot oldVer = sA;
    oldVer.version = NVS_VERSION - 1;
    oldVer.blob.version = NVS_VERSION - 1;
    oldVer.blob.crc16 = Storage::_crc16((const uint8_t*)&oldVer.blob, offsetof(AppConfigBlob, crc16));
    oldVer.slot_crc16 = Storage::_crc16((const uint8_t*)&oldVer, offsetof(AppConfigSlot, slot_crc16));
    prefs.putBytes(KEY_CFG, &oldVer, sizeof(oldVer));
    initAppState();
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_EQUAL(ConfigLoadResult::VERSION_MISMATCH, storage.lastLoadResult());
    TEST_ASSERT_TRUE(storage.configLoadFailed());

    oldVer.seq = 0;
    oldVer.slot_crc16 = Storage::_crc16((const uint8_t*)&oldVer, offsetof(AppConfigSlot, slot_crc16));
    prefs.putBytes(KEY_CFG, &oldVer, sizeof(oldVer));
    initAppState();
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_EQUAL(ConfigLoadResult::CORRUPT, storage.lastLoadResult());
    TEST_ASSERT_TRUE(storage.configLoadFailed());

    // 5. Legacy single-slot 36-byte v5 AppConfigBlob in KEY_CFG still loads cleanly
    storage.clear();
    AppConfigBlob legacy = sA.blob;
    legacy.mode = (uint8_t)AppMode::FRACO;
    legacy.crc16 = Storage::_crc16((const uint8_t*)&legacy, offsetof(AppConfigBlob, crc16));
    prefs.putBytes(KEY_CFG, &legacy, sizeof(legacy));
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::FRACO, gState.mode);
    TEST_ASSERT_EQUAL(ConfigLoadResult::OK, storage.lastLoadResult());
}

static void test_storage_history_blob_atomic_and_filesize(void) {
    TEST_ASSERT_FALSE(storage.hasHistoryData());

    HistoryEntry sample[2] = {};
    sample[0] = { 2026, 6, 1, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    sample[1] = { 2026, 6, 2, 9, 15, { 5, 5, 0, 0 }, WaterTrigger::MANUAL, 0 };
    storage.saveHistoryCache(sample, sizeof(sample), 42, 1234UL);
    TEST_ASSERT_TRUE(storage.hasHistoryData());

    HistoryEntry loaded[2] = {};
    uint16_t lineCount = 0;
    uint32_t fileSize = 0;
    TEST_ASSERT_TRUE(storage.loadHistoryCache(loaded, sizeof(loaded), lineCount, &fileSize));
    TEST_ASSERT_EQUAL_UINT16(42, lineCount);
    TEST_ASSERT_EQUAL_UINT32(1234UL, fileSize);
    TEST_ASSERT_EQUAL_UINT8(2, loaded[1].day);

    // Flip last CRC byte of KEY_HBLOB in NVS -> loadHistoryCache must reject cleanly
    uint8_t raw[128] = {};
    size_t sz = prefs.getBytes(KEY_HBLOB, raw, sizeof(raw));
    TEST_ASSERT_GREATER_THAN_UINT32(sizeof(HistoryNvsHeader) + 2, sz);
    raw[sz - 1] ^= 0xFF;
    prefs.putBytes(KEY_HBLOB, raw, sz);
    TEST_ASSERT_FALSE(storage.loadHistoryCache(loaded, sizeof(loaded), lineCount, &fileSize));
}

static void test_storage_last_triggers_roundtrip(void) {
    uint32_t ts[MAX_SLOTS_PER_MODE] = { 1781500000UL, 1781510000UL, 0UL, 1781520000UL };
    storage.saveLastTriggers(ts, MAX_SLOTS_PER_MODE);

    uint32_t loaded[MAX_SLOTS_PER_MODE] = {};
    TEST_ASSERT_TRUE(storage.loadLastTriggers(loaded, MAX_SLOTS_PER_MODE));
    TEST_ASSERT_EQUAL_UINT32(1781500000UL, loaded[0]);
    TEST_ASSERT_EQUAL_UINT32(1781510000UL, loaded[1]);
    TEST_ASSERT_EQUAL_UINT32(0UL, loaded[2]);
    TEST_ASSERT_EQUAL_UINT32(1781520000UL, loaded[3]);

    storage.clear();
    TEST_ASSERT_FALSE(storage.loadLastTriggers(loaded, MAX_SLOTS_PER_MODE));
}

static void test_storage_clear_guard_invalid_hist_cache_and_respace_logs(void) {
    // 1. storage.clear() when !_ready attempts tryReopen(): fails + logs NS_FAIL if NVS still unavailable,
    //    and succeeds cleanly once NVS recovers.
    storage._ready = false;
    Preferences::beginFail = true;
    Serial.reset();
    TEST_ASSERT_FALSE(storage.clear());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_MEM_CLEARED) == std::string::npos);
#if LOG_LEVEL >= LVL_ERROR
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_NVS_NS_FAIL) != std::string::npos);
#endif
    Preferences::beginFail = false;
    TEST_ASSERT_TRUE(storage.clear());
    TEST_ASSERT_TRUE(storage.isReady());

    // 2. loadHistoryCache() with truncated/invalid header logs TXT_LOG_NVS_HIST_INV
    uint8_t badByte = 0xAA;
    prefs.putBytes(KEY_HBLOB, &badByte, 1);
    HistoryEntry loaded[2] = {};
    uint16_t lineCount = 0;
    uint32_t fileSize = 0;
    Serial.reset();
    TEST_ASSERT_FALSE(storage.loadHistoryCache(loaded, sizeof(loaded), lineCount, &fileSize));
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_NVS_HIST_INV) != std::string::npos);
#endif

    // 3. Dormant custom slots overlapping on load() auto-respace and log TXT_LOG_NVS_CUSTOM_RESPACED
    gState.mode = AppMode::MEDIO;
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 8, 10 };
    TEST_ASSERT_TRUE(storage.save());

    Serial.reset();
    TEST_ASSERT_TRUE(storage.load());
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_NVS_CUSTOM_RESPACED) != std::string::npos);
#endif
}

static void test_storage_backlight_upper_bound_import_and_load(void) {
    char hexBuf[sizeof(AppConfigBlob) * 2 + 1];

    // 1. importConfigHex rejects backlight_timeout_ms > 3600000ms (unless BACKLIGHT_TIMEOUT_NEVER)
    gState.backlight_timeout_ms = 0xFFFFFFFEUL;
    storage.exportConfigHex(hexBuf, sizeof(hexBuf));
    initAppState();
    TEST_ASSERT_FALSE(storage.importConfigHex(hexBuf));

    gState.backlight_timeout_ms = 3600001UL;
    storage.exportConfigHex(hexBuf, sizeof(hexBuf));
    initAppState();
    TEST_ASSERT_FALSE(storage.importConfigHex(hexBuf));

    // Accepts valid upper bound 3600000UL and BACKLIGHT_TIMEOUT_NEVER
    gState.backlight_timeout_ms = 3600000UL;
    storage.exportConfigHex(hexBuf, sizeof(hexBuf));
    initAppState();
    TEST_ASSERT_TRUE(storage.importConfigHex(hexBuf));
    TEST_ASSERT_EQUAL_UINT32(3600000UL, gState.backlight_timeout_ms);

    gState.backlight_timeout_ms = BACKLIGHT_TIMEOUT_NEVER;
    storage.exportConfigHex(hexBuf, sizeof(hexBuf));
    initAppState();
    TEST_ASSERT_TRUE(storage.importConfigHex(hexBuf));
    TEST_ASSERT_EQUAL_UINT32(BACKLIGHT_TIMEOUT_NEVER, gState.backlight_timeout_ms);

    // 2. NVS load() defensively falls back to 120000UL if stored backlight_timeout_ms exceeds 3600000UL
    gState.backlight_timeout_ms = 0xFFFFFFFEUL;
    TEST_ASSERT_TRUE(storage.save());
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL_UINT32(120000UL, gState.backlight_timeout_ms);
}

static void test_storage_begin_idempotent_oversized_blobs_write_rollback_and_range_clamp(void) {
    // 1. Storage::begin() is idempotent (must not fail on repeat call when already _ready)
    TEST_ASSERT_TRUE(storage._ready);
    storage.begin();
    TEST_ASSERT_TRUE(storage._ready);

    // 2. Preferences::beginFail sets _ready = false cleanly
    Storage failedStorage;
    Preferences::beginFail = true;
    Serial.reset();
    failedStorage.begin();
    TEST_ASSERT_FALSE(failedStorage._ready);
    Preferences::beginFail = false;

    // Re-open shared prefs handle after failedStorage.begin() called prefs.end()
    storage._ready = false;
    storage.begin();
    TEST_ASSERT_TRUE(storage._ready);

    // 3. Oversized NVS blobs (> sizeof(struct)) report size mismatch, NOT empty
    uint8_t oversized[64];
    memset(oversized, 0x5A, sizeof(oversized));

    prefs.putBytes(KEY_CFG, oversized, sizeof(oversized));
    Serial.reset();
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_NVS_EMPTY) == std::string::npos);
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_NVS_SIZE_MISMATCH) != std::string::npos);
#endif

    prefs.putBytes(KEY_RECV, oversized, sizeof(oversized));
    RecoveryState rs = {};
    Serial.reset();
    TEST_ASSERT_FALSE(storage.loadRecoveryState(rs));
#if LOG_LEVEL >= LVL_WARN
    char expectedRecv[128];
    snprintf(expectedRecv, sizeof(expectedRecv), TXT_LOG_NVS_RECV_CORRUPT, TXT_NVS_RSN_SIZE);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(expectedRecv) != std::string::npos);
#endif

    prefs.putBytes(KEY_SCHED_TR, oversized, sizeof(oversized));
    uint32_t tr[MAX_SLOTS_PER_MODE] = {};
    Serial.reset();
    TEST_ASSERT_FALSE(storage.loadLastTriggers(tr, MAX_SLOTS_PER_MODE));
#if LOG_LEVEL >= LVL_WARN
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_NVS_TRIG_CORRUPT) != std::string::npos);
#endif

    // 4. NVS write failure during importConfigHex rolls back RAM state atomically
    storage.clear();
    gState.mode = AppMode::INTENSO;
    char hexIntenso[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(hexIntenso, sizeof(hexIntenso));

    initAppState();
    gState.mode = AppMode::FRACO;
    Preferences::writeFail = true;
    TEST_ASSERT_FALSE(storage.importConfigHex(hexIntenso));
    TEST_ASSERT_EQUAL(AppMode::FRACO, gState.mode);
    Preferences::writeFail = false;

    // 5. NVS load() defensively clamps out-of-range suspended_until and custom_ref_day
    gState.mode = AppMode::MEDIO;
    gState.suspended = true;
    gState.suspended_until = 0xFFFFFFFEUL;
    gState.custom_ref_day = 99999UL;
    TEST_ASSERT_TRUE(storage.save());

    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_TRUE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(4102444799UL, gState.suspended_until);
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFUL, gState.custom_ref_day);

    // 6. Storage::update() retries failed config saves on a 5 s throttle,
    //    saveRecoveryState() reports write failure, and failed importConfigHex() preserves _savePending
    TEST_ASSERT_FALSE(storage.hasPendingSave());
    gState.mode = AppMode::INTENSO;
    Preferences::writeFail = true;
    TEST_ASSERT_FALSE(storage.save());
    TEST_ASSERT_TRUE(storage.hasPendingSave());

    RecoveryState failRs = {};
    failRs.active = true;
    TEST_ASSERT_FALSE(storage.saveRecoveryState(failRs));

    Preferences::writeFail = false;
    advanceMockMillis(2000UL);
    storage.update();
    TEST_ASSERT_TRUE(storage.hasPendingSave()); // still inside 5 s throttle
    advanceMockMillis(3500UL);
    storage.update();
    TEST_ASSERT_FALSE(storage.hasPendingSave()); // retried & persisted
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::INTENSO, gState.mode);

    // Failed importConfigHex() must not arm _savePending when previous state was clean
    Preferences::writeFail = true;
    TEST_ASSERT_FALSE(storage.importConfigHex(hexIntenso));
    TEST_ASSERT_FALSE(storage.hasPendingSave());
    Preferences::writeFail = false;
}

static void test_storage_dedup_checks_slot_crc_and_max_seq_on_backup_fallback(void) {
    // 1. Corrupting slot_crc16 on the active slot prevents save() from falsely deduplicating
    storage.clear();
    gState.mode = AppMode::MEDIO;
    TEST_ASSERT_TRUE(storage.save());
    TEST_ASSERT_TRUE(storage._backupSeeded);

    const char* activeKey = (storage._activeSlot == 0) ? KEY_CFG : KEY_CFG_B;
    AppConfigSlot corrupted = {};
    TEST_ASSERT_EQUAL_UINT32(sizeof(corrupted), prefs.getBytes(activeKey, &corrupted, sizeof(corrupted)));
    uint32_t seqBefore = storage._configSeq;
    corrupted.slot_crc16 ^= 0x00FFU; // flip outer CRC while keeping magic/version/blob identical
    prefs.putBytes(activeKey, &corrupted, sizeof(corrupted));

    TEST_ASSERT_TRUE(storage.save());
    TEST_ASSERT_EQUAL_UINT32(seqBefore + 1UL, storage._configSeq); // rewrote instead of dedup skipping

    // 2. When a higher-seq slot fails _blobToState() (custom overlap) and load() falls back to backup,
    //    _configSeq adopts the max valid-envelope seq so the next save() strictly supersedes it
    storage.clear();
    gState.mode = AppMode::FRACO;
    AppConfigSlot backupSlot = {};
    backupSlot.magic = CFG_SLOT_MAGIC;
    backupSlot.version = NVS_VERSION;
    backupSlot.seq = 3;
    storage._stateToBlob(backupSlot.blob);
    backupSlot.slot_crc16 = Storage::_crc16(reinterpret_cast<const uint8_t*>(&backupSlot),
                                            offsetof(AppConfigSlot, slot_crc16));

    // Newer slot (seq=10) has valid CRCs but overlapping active PERSONALIZADO slots
    gState.mode = AppMode::PERSONALIZADO;
    gState.zones[0] = { "Z1", true, 10 };
    ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    cs.slot_count = 2;
    cs.slots[0] = { 8, 0 };
    cs.slots[1] = { 8, 2 }; // overlaps 10 min duration
    AppConfigSlot newerBadSlot = {};
    newerBadSlot.magic = CFG_SLOT_MAGIC;
    newerBadSlot.version = NVS_VERSION;
    newerBadSlot.seq = 10;
    storage._stateToBlob(newerBadSlot.blob);
    newerBadSlot.slot_crc16 = Storage::_crc16(reinterpret_cast<const uint8_t*>(&newerBadSlot),
                                              offsetof(AppConfigSlot, slot_crc16));

    prefs.putBytes(KEY_CFG, &newerBadSlot, sizeof(newerBadSlot));
    prefs.putBytes(KEY_CFG_B, &backupSlot, sizeof(backupSlot));

    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::FRACO, gState.mode);
    TEST_ASSERT_EQUAL_UINT32(10UL, storage._configSeq);

    gState.mode = AppMode::MEDIO;
    TEST_ASSERT_TRUE(storage.save());
    TEST_ASSERT_EQUAL_UINT32(11UL, storage._configSeq);
}

static void test_storage_rejects_and_sanitizes_pre_2020_suspended_until(void) {
    char hexBuf[sizeof(AppConfigBlob) * 2 + 1];

    // 1. importConfigHex rejects non-zero suspended_until < UNIX_MIN_VALID (pre-2020)
    gState.suspended = true;
    gState.suspended_until = 1UL;
    storage.exportConfigHex(hexBuf, sizeof(hexBuf));
    initAppState();
    TEST_ASSERT_FALSE(storage.importConfigHex(hexBuf));

    gState.suspended = true;
    gState.suspended_until = UNIX_MIN_VALID - 1UL;
    storage.exportConfigHex(hexBuf, sizeof(hexBuf));
    initAppState();
    TEST_ASSERT_FALSE(storage.importConfigHex(hexBuf));

    // Accepts valid lower bound UNIX_MIN_VALID (with an active watering mode)
    gState.mode = AppMode::MEDIO;
    gState.suspended = true;
    gState.suspended_until = UNIX_MIN_VALID;
    storage.exportConfigHex(hexBuf, sizeof(hexBuf));
    initAppState();
    TEST_ASSERT_TRUE(storage.importConfigHex(hexBuf));
    TEST_ASSERT_EQUAL(AppMode::MEDIO, gState.mode);
    TEST_ASSERT_TRUE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(UNIX_MIN_VALID, gState.suspended_until);

    // 2. NVS load() defensively sanitizes pre-2020 suspended_until to 0 (not suspended)
    gState.mode = AppMode::MEDIO;
    gState.suspended = true;
    gState.suspended_until = 12345UL;
    TEST_ASSERT_TRUE(storage.save());
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0UL, gState.suspended_until);
}

static void test_storage_disabled_mode_clears_suspension_on_load_and_import(void) {
    char hexBuf[sizeof(AppConfigBlob) * 2 + 1];
    const uint32_t futureUntil = DateTime(2026, 7, 1, 12, 0, 0).unixtime();

    // 1. importConfigHex clears suspension invariant when mode == DESATIVADO
    gState.mode = AppMode::DESATIVADO;
    gState.suspended = true;
    gState.suspended_until = futureUntil;
    storage.exportConfigHex(hexBuf, sizeof(hexBuf));

    initAppState();
    TEST_ASSERT_TRUE(storage.importConfigHex(hexBuf));
    TEST_ASSERT_EQUAL(AppMode::DESATIVADO, gState.mode);
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0UL, gState.suspended_until);

    // 2. load() also sanitizes a persisted DESATIVADO + future suspended_until blob
    gState.mode = AppMode::DESATIVADO;
    gState.suspended = true;
    gState.suspended_until = futureUntil;
    TEST_ASSERT_TRUE(storage.save());

    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::DESATIVADO, gState.mode);
    TEST_ASSERT_FALSE(gState.suspended);
    TEST_ASSERT_EQUAL_UINT32(0UL, gState.suspended_until);
}

static void test_storage_retry_exponential_backoff_and_recovery_log(void) {
    gState.mode = AppMode::MEDIO;
    gState.setup_done = true;

    Preferences::writeFail = true;
    Serial.reset();
    TEST_ASSERT_FALSE(storage.save());
    TEST_ASSERT_TRUE(storage.hasPendingSave());
    TEST_ASSERT_FALSE(storage.hasPersistentSaveError()); // not yet failed a background retry
    TEST_ASSERT_EQUAL_UINT8(0, storage._saveRetryAttempts);

    // Attempt 0 -> 5 s backoff; fails and escalates to attempt 1 (30 s) without spamming LOG_E
    advanceMockMillis(4999UL);
    storage.update();
    TEST_ASSERT_EQUAL_UINT8(0, storage._saveRetryAttempts);
    advanceMockMillis(1UL);
    storage.update();
    TEST_ASSERT_EQUAL_UINT8(1, storage._saveRetryAttempts);
    TEST_ASSERT_TRUE(storage.hasPersistentSaveError());

    // Attempt 1 -> 30 s backoff; must not retry at 20 s
    advanceMockMillis(20000UL);
    storage.update();
    TEST_ASSERT_EQUAL_UINT8(1, storage._saveRetryAttempts);
    advanceMockMillis(10000UL);
    storage.update();
    TEST_ASSERT_EQUAL_UINT8(2, storage._saveRetryAttempts);

#if LOG_LEVEL >= LVL_ERROR
    // Error was logged only once across initial failure + retries
    char errMsg[96];
    snprintf(errMsg, sizeof(errMsg), TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_CFG);
    size_t firstPos = Serial.outputBuffer.find(errMsg);
    TEST_ASSERT_TRUE(firstPos != std::string::npos);
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(errMsg, firstPos + 1) == std::string::npos);
#endif

    // Attempt 2 -> 300 s backoff; recover on success and emit TXT_LOG_NVS_RECOVERED
    Preferences::writeFail = false;
    Serial.reset();
    advanceMockMillis(299000UL);
    storage.update();
    TEST_ASSERT_TRUE(storage.hasPendingSave());
    advanceMockMillis(1000UL);
    storage.update();
    TEST_ASSERT_FALSE(storage.hasPendingSave());
    TEST_ASSERT_FALSE(storage.hasPersistentSaveError());
    TEST_ASSERT_EQUAL_UINT8(0, storage._saveRetryAttempts);
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_NVS_RECOVERED) != std::string::npos);
#endif
}

static void test_storage_triggers_retry_exponential_backoff_and_flush(void) {
    uint32_t tr[MAX_SLOTS_PER_MODE] = { 1781500000UL, 1781520000UL, 0, 0 };
    Preferences::writeFail = true;
    Serial.reset();
    storage.saveLastTriggers(tr, MAX_SLOTS_PER_MODE);
    TEST_ASSERT_TRUE(storage.hasPendingTriggersSave());
    TEST_ASSERT_FALSE(storage.hasPersistentSaveError()); // first background retry hasn't failed yet

    // Attempt 0 -> 5 s backoff
    advanceMockMillis(4999UL);
    storage.update();
    TEST_ASSERT_EQUAL_UINT8(0, storage._triggersRetryAttempts);
    advanceMockMillis(1UL);
    storage.update();
    TEST_ASSERT_EQUAL_UINT8(1, storage._triggersRetryAttempts);
    TEST_ASSERT_TRUE(storage.hasPersistentSaveError());

    // Attempt 1 -> 30 s backoff; recover on success
    Preferences::writeFail = false;
    Serial.reset();
    advanceMockMillis(29000UL);
    storage.update();
    TEST_ASSERT_TRUE(storage.hasPendingTriggersSave());
    advanceMockMillis(1000UL);
    storage.update();
    TEST_ASSERT_FALSE(storage.hasPendingTriggersSave());
    TEST_ASSERT_FALSE(storage.hasPersistentSaveError());
#if LOG_LEVEL >= LVL_INFO
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_NVS_RECOVERED) != std::string::npos);
#endif

    uint32_t loaded[MAX_SLOTS_PER_MODE] = {};
    TEST_ASSERT_TRUE(storage.loadLastTriggers(loaded, MAX_SLOTS_PER_MODE));
    TEST_ASSERT_EQUAL_UINT32(1781500000UL, loaded[0]);
    TEST_ASSERT_EQUAL_UINT32(1781520000UL, loaded[1]);

    // flushPendingTriggers() immediately persists without waiting for backoff
    tr[2] = 1781540000UL;
    Preferences::writeFail = true;
    storage.saveLastTriggers(tr, MAX_SLOTS_PER_MODE);
    TEST_ASSERT_TRUE(storage.hasPendingTriggersSave());
    Preferences::writeFail = false;
    storage.flushPendingTriggers();
    TEST_ASSERT_FALSE(storage.hasPendingTriggersSave());
    TEST_ASSERT_TRUE(storage.loadLastTriggers(loaded, MAX_SLOTS_PER_MODE));
    TEST_ASSERT_EQUAL_UINT32(1781540000UL, loaded[2]);
}

static void test_storage_unopened_nvs_surfaces_persistent_save_error(void) {
    // Finding #8: when prefs.begin() fails at boot (_ready == false), Storage::update()
    // returns early without incrementing retry counters, so hasPersistentSaveError() must
    // still report true whenever a config or triggers save is pending on !_ready.
    Storage unready;
    TEST_ASSERT_FALSE(unready._ready);
    TEST_ASSERT_FALSE(unready.hasPersistentSaveError());

    TEST_ASSERT_FALSE(unready.save());
    TEST_ASSERT_TRUE(unready.hasPendingSave());
    TEST_ASSERT_TRUE(unready.hasPersistentSaveError());

    // Same for triggers save pending on !_ready
    Storage unreadyTrig;
    uint32_t tr[MAX_SLOTS_PER_MODE] = { 1781500000UL, 0, 0, 0 };
    unreadyTrig.saveLastTriggers(tr, MAX_SLOTS_PER_MODE);
    TEST_ASSERT_TRUE(unreadyTrig.hasPendingTriggersSave());
    TEST_ASSERT_TRUE(unreadyTrig.hasPersistentSaveError());

    // [M-8] Storage::update() retries opening NVS on backoff and flushes pending save once NVS recovers
    advanceMockMillis(5000UL);
    unready.update();
    TEST_ASSERT_TRUE(unready._ready);
    TEST_ASSERT_FALSE(unready.hasPendingSave());
    TEST_ASSERT_FALSE(unready.hasPersistentSaveError());
}

static void test_storage_deferred_reopen_no_underflow_seq_seed_and_fail_closed_history(void) {
    // 1. [F2] Deferred reopen where putBytes() fails after >=1 ms elapsed must NOT underflow uint32_t
    //    (nowMs - _lastSaveRetryMs) or double-increment _saveRetryAttempts in the same tick.
    Preferences::resetStorage();
    Storage st;
    Preferences::beginFail = true;
    TEST_ASSERT_FALSE(st.begin());
    TEST_ASSERT_FALSE(st.save());
    TEST_ASSERT_TRUE(st.hasPendingSave());
    TEST_ASSERT_EQUAL_UINT8(0, st._saveRetryAttempts);

    // Reopen succeeds but putBytes fails; simulate wall clock advancing during reopen/write
    Preferences::beginFail = false;
    Preferences::writeFail = true;
    Preferences::opDelayMs = 2;
    advanceMockMillis(5000UL);
    st._lastSaveRetryMs = millis() - 5000UL;
    st.update();
    Preferences::opDelayMs = 0;
    TEST_ASSERT_TRUE(st._ready);
    TEST_ASSERT_TRUE(st.hasPendingSave());
    TEST_ASSERT_EQUAL_UINT8(1, st._saveRetryAttempts);
    Preferences::writeFail = false;

    // 2. [F11] Deferred NVS reopen seeds _configSeq from existing flash slots so a partial mirror
    //    failure cannot regress sequence below an existing slot.
    Preferences::resetStorage();
    storage = Storage();
    storage.begin();
    gState.mode = AppMode::INTENSO;
    TEST_ASSERT_TRUE(storage.save());
    gState.mode = AppMode::MEDIO;
    TEST_ASSERT_TRUE(storage.save()); // seq >= 2 in NVS
    const uint32_t seqBeforeOutage = storage._configSeq;
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(2UL, seqBeforeOutage);

    Storage deferred;
    Preferences::beginFail = true;
    TEST_ASSERT_FALSE(deferred.begin());
    gState.mode = AppMode::FRACO;
    TEST_ASSERT_FALSE(deferred.save());

    // Reopen succeeds; allow primary write (1 putBytes) to succeed and fail the mirror write
    Preferences::beginFail = false;
    Preferences::writeFailAfter = 1;
    advanceMockMillis(5000UL);
    deferred.update();
    Preferences::writeFailAfter = -1;
    TEST_ASSERT_TRUE(deferred._ready);
    TEST_ASSERT_FALSE(deferred._savePending);
    TEST_ASSERT_TRUE(deferred._healPending);
    TEST_ASSERT_FALSE(deferred._backupSeeded);
    TEST_ASSERT_GREATER_THAN_UINT32(seqBeforeOutage, deferred._configSeq);

    // Reboot: load() must pick the newer FRACO slot rather than reverting to MEDIO
    Storage afterReboot;
    afterReboot.begin();
    initAppState();
    TEST_ASSERT_TRUE(afterReboot.load());
    TEST_ASSERT_EQUAL(AppMode::FRACO, gState.mode);

    // Mirror heals automatically after the escalated 30 s retry backoff (1st retry had mirror failure)
    TEST_ASSERT_EQUAL_UINT8(1, deferred._saveRetryAttempts);
    advanceMockMillis(30000UL);
    deferred.update();
    TEST_ASSERT_FALSE(deferred.hasPendingSave());
    TEST_ASSERT_TRUE(deferred._backupSeeded);

    // 3. [F5] hasHistoryData() fails closed when !_ready, version mismatches, or CRC is corrupt
    Preferences::resetStorage();
    storage = Storage();
    // Unready NVS -> fail closed (true)
    TEST_ASSERT_TRUE(storage.hasHistoryData());

    storage.begin();
    // Empty NVS -> false (safe to format fresh flash)
    TEST_ASSERT_FALSE(storage.hasHistoryData());

    // Save valid empty cache (0 lines, 0 bytes) -> false
    HistoryEntry empty[HISTORY_DISPLAY] = {};
    storage.saveHistoryCache(empty, sizeof(empty), 0, 0);
    TEST_ASSERT_FALSE(storage.hasHistoryData());

    // Corrupt hblob CRC -> fail closed (true) so History::begin() preserves LittleFS
    uint8_t raw[128] = {};
    Preferences p;
    p.begin("rega", false);
    size_t sz = p.getBytes("hblob", raw, sizeof(raw));
    TEST_ASSERT_GREATER_THAN_UINT32(4, sz);
    raw[sz - 1] ^= 0xFF;
    p.putBytes("hblob", raw, sz);
    TEST_ASSERT_TRUE(storage.hasHistoryData());

    // Version mismatch in hblob (simulating firmware upgrade) -> fail closed (true)
    raw[sz - 1] ^= 0xFF; // restore CRC
    raw[0] = (uint8_t)(NVS_VERSION + 1);
    p.putBytes("hblob", raw, sz);
    p.end();
    TEST_ASSERT_TRUE(storage.hasHistoryData());
}

static void test_storage_defers_triggers_behind_pending_cfg_and_try_reopen(void) {
    // 1. [M-8] When a config save fails (_savePending == true), saveLastTriggers() must defer
    //    persisting KEY_SCHED_TR until cfg commits to flash, preventing split-brain NVS state.
    Preferences::resetStorage();
    storage = Storage();
    TEST_ASSERT_TRUE(storage.begin());
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO;
    TEST_ASSERT_TRUE(storage.save());
    uint32_t oldTr[MAX_SLOTS_PER_MODE] = { 1781500000UL, 0, 0, 0 };
    storage.saveLastTriggers(oldTr, MAX_SLOTS_PER_MODE);
    TEST_ASSERT_FALSE(storage.hasPendingTriggersSave());

    // Fail config save for mode switch to FRACO
    gState.mode = AppMode::FRACO;
    Preferences::writeFail = true;
    TEST_ASSERT_FALSE(storage.save());
    TEST_ASSERT_TRUE(storage.hasPendingSave());
    Preferences::writeFail = false; // NVS healthy again, but cfg has NOT been persisted yet

    // Attempt to persist updated sched_tr while _savePending is true -> must defer!
    uint32_t newTr[MAX_SLOTS_PER_MODE] = { 1781599999UL, 0, 0, 0 };
    storage.saveLastTriggers(newTr, MAX_SLOTS_PER_MODE);
    TEST_ASSERT_TRUE(storage.hasPendingTriggersSave());
    storage.flushPendingTriggers(); // Must also refuse while _savePending is true
    TEST_ASSERT_TRUE(storage.hasPendingTriggersSave());

    // Flash must still hold consistent old cfg (MEDIO) + old sched_tr
    {
        Storage rebootSt;
        TEST_ASSERT_TRUE(rebootSt.begin());
        initAppState();
        TEST_ASSERT_TRUE(rebootSt.load());
        TEST_ASSERT_EQUAL(AppMode::MEDIO, gState.mode);
        uint32_t loaded[MAX_SLOTS_PER_MODE] = {};
        TEST_ASSERT_TRUE(rebootSt.loadLastTriggers(loaded, MAX_SLOTS_PER_MODE));
        TEST_ASSERT_EQUAL_UINT32(1781500000UL, loaded[0]);
    }

    // Restore live gState.mode = FRACO and let Storage::update() commit cfg FIRST, then sched_tr immediately
    gState.mode = AppMode::FRACO;
    advanceMockMillis(5000UL);
    storage.update();
    TEST_ASSERT_FALSE(storage.hasPendingSave());
    TEST_ASSERT_FALSE(storage.hasPendingTriggersSave());
    {
        Storage rebootSt;
        TEST_ASSERT_TRUE(rebootSt.begin());
        initAppState();
        TEST_ASSERT_TRUE(rebootSt.load());
        TEST_ASSERT_EQUAL(AppMode::FRACO, gState.mode);
        uint32_t loaded[MAX_SLOTS_PER_MODE] = {};
        TEST_ASSERT_TRUE(rebootSt.loadLastTriggers(loaded, MAX_SLOTS_PER_MODE));
        TEST_ASSERT_EQUAL_UINT32(1781599999UL, loaded[0]);
    }

    // 2. [M-3] tryReopen() recovers an unopened Storage instance and allows flushPendingTriggers()
    Storage unready;
    Preferences::beginFail = true;
    TEST_ASSERT_FALSE(unready.begin());
    TEST_ASSERT_FALSE(unready.isReady());
    uint32_t trig2[MAX_SLOTS_PER_MODE] = { 1781611111UL, 0, 0, 0 };
    unready.saveLastTriggers(trig2, MAX_SLOTS_PER_MODE);
    TEST_ASSERT_TRUE(unready.hasPendingTriggersSave());
    Preferences::beginFail = false;
    unready.flushPendingTriggers();
    TEST_ASSERT_TRUE(unready.isReady());
    TEST_ASSERT_FALSE(unready.hasPendingTriggersSave());
    uint32_t loaded2[MAX_SLOTS_PER_MODE] = {};
    TEST_ASSERT_TRUE(unready.loadLastTriggers(loaded2, MAX_SLOTS_PER_MODE));
    TEST_ASSERT_EQUAL_UINT32(1781611111UL, loaded2[0]);
}

static void test_storage_p2_has_history_fail_closed_is_key_and_suppressed_triggers_roundtrip(void) {
    // 1. [M-4] hasHistoryData() fails closed (true) when getBytesLength() returns 0 while isKey() is true
    Preferences::resetStorage();
    storage = Storage();
    TEST_ASSERT_TRUE(storage.begin());
    TEST_ASSERT_FALSE(storage.hasHistoryData());

    HistoryEntry cache[HISTORY_DISPLAY] = {};
    cache[0] = { 2026, 6, 15, 8, 0, { 5, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    storage.saveHistoryCache(cache, sizeof(cache), 1, 30);
    TEST_ASSERT_TRUE(storage.hasHistoryData());

    Preferences::mockZeroBytesLength = true; // Simulate ESP32 type-mismatch/lookup error returning 0
    TEST_ASSERT_TRUE(storage.hasHistoryData());
    Preferences::mockZeroBytesLength = false;

    // 2. [H-4] saveLastTriggers() persists and clears companion KEY_SCHED_SUP with zero extra writes when unused
    uint32_t tr[MAX_SLOTS_PER_MODE] = { 1781500000UL, 0, 0, 0 };
    uint32_t sup[MAX_SLOTS_PER_MODE] = { 1792888200UL, 0, 0, 0 };
    storage.saveLastTriggers(tr, MAX_SLOTS_PER_MODE, sup);
    uint32_t outTr[MAX_SLOTS_PER_MODE] = {};
    uint32_t outSup[MAX_SLOTS_PER_MODE] = {};
    TEST_ASSERT_TRUE(storage.loadLastTriggers(outTr, MAX_SLOTS_PER_MODE, outSup));
    TEST_ASSERT_EQUAL_UINT32(1781500000UL, outTr[0]);
    TEST_ASSERT_EQUAL_UINT32(1792888200UL, outSup[0]);

    // Clearing suppressed timestamps persists zeros back to KEY_SCHED_SUP
    uint32_t zeroSup[MAX_SLOTS_PER_MODE] = {};
    storage.saveLastTriggers(tr, MAX_SLOTS_PER_MODE, zeroSup);
    TEST_ASSERT_TRUE(storage.loadLastTriggers(outTr, MAX_SLOTS_PER_MODE, outSup));
    TEST_ASSERT_EQUAL_UINT32(0UL, outSup[0]);

    // 3. [M-5] _readConfigSlot() preserves direct VERSION_MISMATCH after falling through N-1 migration check
    AppConfigBlob oldVer = {};
    oldVer.version = (uint8_t)(NVS_VERSION - 1U);
    prefs.putBytes("cfg", &oldVer, sizeof(oldVer));
    AppConfigBlob parsed = {};
    uint32_t seq = 0;
    bool env = false, mig = false;
    ConfigLoadResult err = ConfigLoadResult::EMPTY;
    TEST_ASSERT_FALSE(storage._readConfigSlot("cfg", parsed, seq, env, err, &mig));
    TEST_ASSERT_EQUAL(ConfigLoadResult::VERSION_MISMATCH, err);
    TEST_ASSERT_FALSE(mig);
}

static void test_storage_factory_reset_pending_states_and_guards(void) {
    // Seed config, history cache, triggers, and recovery state in NVS
    gState.setup_done = true;
    gState.mode = AppMode::INTENSO;
    TEST_ASSERT_TRUE(storage.save());

    HistoryEntry cache[HISTORY_DISPLAY] = {};
    cache[0] = { 2026, 6, 10, 8, 0, { 10, 0, 0, 0 }, WaterTrigger::AUTO, 0 };
    storage.saveHistoryCache(cache, sizeof(cache), 1, 28);
    TEST_ASSERT_TRUE(storage.hasHistoryData());

    uint32_t trIn[MAX_SLOTS_PER_MODE] = { 1780000000UL, 0, 0, 0 };
    uint32_t supIn[MAX_SLOTS_PER_MODE] = { 1780000060UL, 0, 0, 0 };
    storage.saveLastTriggers(trIn, MAX_SLOTS_PER_MODE, supIn);

    RecoveryState recIn = {};
    recIn.active = true;
    recIn.start_unix_time = 1780000000UL;
    recIn.queueLen = 1;
    recIn.queuePos = 0;
    recIn.queue[0] = { 0, 600000UL };
    recIn.trigger = WaterTrigger::AUTO;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(recIn));

    // 1. Write failure on beginFactoryReset() leaves existing NVS untouched
    Preferences::writeFail = true;
    TEST_ASSERT_FALSE(storage.beginFactoryReset());
    Preferences::writeFail = false;
    TEST_ASSERT_FALSE(storage.isFactoryResetPending());
    TEST_ASSERT_FALSE(storage.isHistoryWipePending());
    TEST_ASSERT_TRUE(storage.hasHistoryData());

    // 2. Commit RST_PENDING_ALL: all data readers fail-closed and saveHistoryCache is blocked
    TEST_ASSERT_TRUE(storage.beginFactoryReset());
    TEST_ASSERT_TRUE(storage.isFactoryResetPending());
    TEST_ASSERT_TRUE(storage.isHistoryWipePending());
    TEST_ASSERT_FALSE(storage.hasHistoryData());

    initAppState();
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_EQUAL(ConfigLoadResult::EMPTY, storage.lastLoadResult());
    TEST_ASSERT_FALSE(storage.configLoadFailed());

    uint16_t hcLines = 99;
    TEST_ASSERT_FALSE(storage.loadHistoryCache(cache, sizeof(cache), hcLines));
    uint32_t trOut[MAX_SLOTS_PER_MODE] = {}, supOut[MAX_SLOTS_PER_MODE] = {};
    TEST_ASSERT_FALSE(storage.loadLastTriggers(trOut, MAX_SLOTS_PER_MODE, supOut));
    RecoveryState recOut = {};
    TEST_ASSERT_FALSE(storage.loadRecoveryState(recOut));

    // 3. While RST_PENDING_ALL is set and NVS is write-failed, save() refuses to write new config
    gState.setup_done = true;
    gState.mode = AppMode::FRACO;
    Preferences::writeFail = true;
    TEST_ASSERT_FALSE(storage.save());
    TEST_ASSERT_TRUE(storage.isFactoryResetPending());
    Preferences::writeFail = false;

    // 4. clearDataKeysKeepHistoryWipe() erases all 6 data keys and downgrades to RST_PENDING_HIST
    TEST_ASSERT_TRUE(storage.clearDataKeysKeepHistoryWipe());
    TEST_ASSERT_FALSE(storage.isFactoryResetPending());
    TEST_ASSERT_TRUE(storage.isHistoryWipePending());
    TEST_ASSERT_FALSE(storage.hasHistoryData());

    // New settings can be saved & reloaded cleanly while RST_PENDING_HIST stays active
    gState.setup_done = true;
    gState.mode = AppMode::FRACO;
    TEST_ASSERT_TRUE(storage.save());
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_EQUAL(AppMode::FRACO, gState.mode);
    TEST_ASSERT_TRUE(storage.isHistoryWipePending());
    // saveHistoryCache stays blocked while history wipe is pending
    storage.saveHistoryCache(cache, sizeof(cache), 1, 28);
    TEST_ASSERT_FALSE(storage.hasHistoryData());

    // 5. clearHistoryWipePending() removes rst_p without touching newly saved config
    TEST_ASSERT_TRUE(storage.clearHistoryWipePending());
    TEST_ASSERT_FALSE(storage.isHistoryWipePending());
    TEST_ASSERT_TRUE(storage.clearHistoryWipePending()); // idempotent when absent
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::FRACO, gState.mode);

    // 6. Auto-downgrade on save() when RST_PENDING_ALL recovers without boot clear
    TEST_ASSERT_TRUE(storage.beginFactoryReset());
    TEST_ASSERT_TRUE(storage.isFactoryResetPending());
    gState.mode = AppMode::MEDIO;
    TEST_ASSERT_TRUE(storage.save());
    TEST_ASSERT_FALSE(storage.isFactoryResetPending());
    TEST_ASSERT_TRUE(storage.isHistoryWipePending());
    TEST_ASSERT_TRUE(storage.clearHistoryWipePending());

    // 7. When !_ready, reset-pending queries fail safe (false) while hasHistoryData fails closed (true)
    storage = Storage();
    TEST_ASSERT_FALSE(storage.isFactoryResetPending());
    TEST_ASSERT_FALSE(storage.isHistoryWipePending());
    TEST_ASSERT_TRUE(storage.hasHistoryData());

    // 8. Storage::begin() clears stale _pendingSuppressed along with _pendingTriggers
    storage._pendingTriggers[0] = 1700000000UL;
    storage._pendingSuppressed[0] = 1700000100UL;
    TEST_ASSERT_TRUE(storage.begin());
    TEST_ASSERT_EQUAL_UINT32(0UL, storage._pendingTriggers[0]);
    TEST_ASSERT_EQUAL_UINT32(0UL, storage._pendingSuppressed[0]);
}

static void test_storage_import_reopens_nvs_and_load_heals_single_slot(void) {
    // 1. Export a valid config, then simulate boot with transient NVS failure (_ready == false).
    //    importConfigHex() must attempt tryReopen() before save() so recovery works even in setup.
    initAppState();
    gState.mode = AppMode::INTENSO;
    gState.setup_done = true;
    char hex[sizeof(AppConfigBlob) * 2 + 1];
    storage.exportConfigHex(hex, sizeof(hex));

    Preferences::resetStorage();
    Storage unready;
    Preferences::beginFail = true;
    TEST_ASSERT_FALSE(unready.begin());
    TEST_ASSERT_FALSE(unready.load());
    TEST_ASSERT_EQUAL(ConfigLoadResult::NOT_READY, unready.lastLoadResult());

    // NVS recovers: importConfigHex() must reopen and persist without requiring Storage::update()
    Preferences::beginFail = false;
    initAppState();
    TEST_ASSERT_TRUE(unready.importConfigHex(hex));
    TEST_ASSERT_TRUE(unready.isReady());
    TEST_ASSERT_EQUAL(AppMode::INTENSO, gState.mode);
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_FALSE(unready.configLoadFailed());

    // 2. Single-slot valid config (missing KEY_CFG_B after power loss before mirror write)
    //    must arm _savePending and self-heal to dual-slot redundancy via Storage::update().
    prefs.remove(KEY_CFG_B);
    Storage singleSlot;
    TEST_ASSERT_TRUE(singleSlot.begin());
    initAppState();
    Serial.reset();
    TEST_ASSERT_TRUE(singleSlot.load());
    TEST_ASSERT_EQUAL(AppMode::INTENSO, gState.mode);
    TEST_ASSERT_FALSE(singleSlot._backupSeeded);
    TEST_ASSERT_TRUE(singleSlot.hasPendingSave());
    // Missing mirror slot is not a corrupt-slot failover -> no BACKUP_USED warning
    TEST_ASSERT_TRUE(Serial.outputBuffer.find(TXT_LOG_NVS_BACKUP_USED) == std::string::npos);

    advanceMockMillis(5000UL);
    singleSlot.update();
    TEST_ASSERT_FALSE(singleSlot.hasPendingSave());
    TEST_ASSERT_TRUE(singleSlot._backupSeeded);
    TEST_ASSERT_EQUAL_UINT32(sizeof(AppConfigSlot), prefs.getBytesLength(KEY_CFG));
    TEST_ASSERT_EQUAL_UINT32(sizeof(AppConfigSlot), prefs.getBytesLength(KEY_CFG_B));
}

static void test_storage_boot_mirror_heal_does_not_block_sched_tr_persistence(void) {
    // Seed valid dual-slot config, then remove KEY_CFG_B so boot load() arms delayed mirror heal
    Preferences::resetStorage();
    storage = Storage();
    TEST_ASSERT_TRUE(storage.begin());
    gState.setup_done = true;
    gState.mode = AppMode::MEDIO;
    TEST_ASSERT_TRUE(storage.save());
    prefs.remove(KEY_CFG_B);

    Storage bootSt;
    TEST_ASSERT_TRUE(bootSt.begin());
    initAppState();
    TEST_ASSERT_TRUE(bootSt.load());
    TEST_ASSERT_EQUAL(AppMode::MEDIO, gState.mode);
    TEST_ASSERT_TRUE(bootSt.hasPendingSave());   // mirror heal is scheduled for +5 s
    TEST_ASSERT_FALSE(bootSt._savePending);      // RAM config is NOT dirty vs flash
    TEST_ASSERT_TRUE(bootSt._healPending);

    // Boot catch-up watering saves KEY_SCHED_TR BEFORE the 5 s mirror heal runs:
    // must persist immediately to flash instead of deferring behind mirror heal.
    uint32_t trig[MAX_SLOTS_PER_MODE] = { 1781510400UL, 0, 0, 0 };
    bootSt.saveLastTriggers(trig, MAX_SLOTS_PER_MODE);
    TEST_ASSERT_FALSE(bootSt.hasPendingTriggersSave());

    // Verify KEY_SCHED_TR actually landed in NVS flash before the 5 s mirror heal
    uint32_t loaded[MAX_SLOTS_PER_MODE] = {};
    Storage verifySt;
    TEST_ASSERT_TRUE(verifySt.begin());
    TEST_ASSERT_TRUE(verifySt.loadLastTriggers(loaded, MAX_SLOTS_PER_MODE));
    TEST_ASSERT_EQUAL_UINT32(1781510400UL, loaded[0]);

    // After 5 s, mirror heal still completes and clears hasPendingSave()
    advanceMockMillis(5000UL);
    bootSt.update();
    TEST_ASSERT_FALSE(bootSt.hasPendingSave());
    TEST_ASSERT_TRUE(bootSt._backupSeeded);
}

static void test_storage_mirror_write_failure_arms_heal_with_backoff_and_does_not_block_triggers(void) {
    Preferences::resetStorage();
    storage = Storage();
    TEST_ASSERT_TRUE(storage.begin());
    gState.setup_done = true;
    gState.mode = AppMode::INTENSO;

    // Primary write succeeds, mirror write fails
    Preferences::writeFailAfter = 1;
    TEST_ASSERT_TRUE(storage.save());
    Preferences::writeFailAfter = -1;

    TEST_ASSERT_FALSE(storage._savePending);
    TEST_ASSERT_TRUE(storage._healPending);
    TEST_ASSERT_FALSE(storage._backupSeeded);
    TEST_ASSERT_TRUE(storage.hasPendingSave());
    TEST_ASSERT_FALSE(storage.hasPersistentSaveError());

    // Mirror heal pending must NOT block sched_tr persistence
    uint32_t trig[MAX_SLOTS_PER_MODE] = { 1781510400UL, 0, 0, 0 };
    storage.saveLastTriggers(trig, MAX_SLOTS_PER_MODE);
    TEST_ASSERT_FALSE(storage.hasPendingTriggersSave());

    // First retry at +5 s fails write to the missing mirror slot -> escalates backoff to 30 s and flags persist error
    Preferences::putBytesFail = true;
    advanceMockMillis(5000UL);
    storage.update();
    Preferences::putBytesFail = false;
    TEST_ASSERT_FALSE(storage._savePending);
    TEST_ASSERT_TRUE(storage._healPending);
    TEST_ASSERT_EQUAL_UINT8(1, storage._saveRetryAttempts);
    TEST_ASSERT_TRUE(storage.hasPersistentSaveError());

    // Only 5 s later: still inside 30 s backoff window, so must not retry yet
    Preferences::putBytesFail = true;
    advanceMockMillis(5000UL);
    storage.update();
    Preferences::putBytesFail = false;
    TEST_ASSERT_EQUAL_UINT8(1, storage._saveRetryAttempts);

    // After remaining 25 s (total 30 s), single-write mirror heal succeeds (even when a
    // second immediate write would fail, because KEY_CFG already holds the identical v6 blob)
    Preferences::writeFailAfter = 1;
    advanceMockMillis(25000UL);
    storage.update();
    Preferences::writeFailAfter = -1;
    TEST_ASSERT_FALSE(storage.hasPendingSave());
    TEST_ASSERT_FALSE(storage._healPending);
    TEST_ASSERT_TRUE(storage._backupSeeded);
    TEST_ASSERT_FALSE(storage.hasPersistentSaveError());
    TEST_ASSERT_EQUAL_UINT32(sizeof(AppConfigSlot), prefs.getBytesLength(KEY_CFG));
    TEST_ASSERT_EQUAL_UINT32(sizeof(AppConfigSlot), prefs.getBytesLength(KEY_CFG_B));
}

static void test_storage_clear_recovery_falls_back_to_remove_on_putbytes_fail(void) {
    RecoveryState activeRs = {};
    activeRs.active = true;
    activeRs.trigger = WaterTrigger::AUTO;
    activeRs.queueLen = 1;
    activeRs.queue[0] = { 0, 5UL * 60000UL };
    TEST_ASSERT_TRUE(storage.saveRecoveryState(activeRs));
    TEST_ASSERT_TRUE(prefs.isKey(KEY_RECV));

    // Simulate full/fragmented NVS where putBytes fails while remove() still succeeds
    RecoveryState clearRs = {};
    clearRs.active = false;
    Preferences::putBytesFail = true;
    TEST_ASSERT_TRUE(storage.saveRecoveryState(clearRs));
    TEST_ASSERT_FALSE(prefs.isKey(KEY_RECV));

    // When KEY_RECV is already absent and putBytes still fails, return false cleanly
    TEST_ASSERT_FALSE(storage.saveRecoveryState(clearRs));
    Preferences::putBytesFail = false;

    RecoveryState loaded = {};
    TEST_ASSERT_FALSE(storage.loadRecoveryState(loaded));
}

static void test_storage_sched_sup_removed_on_clear_and_unused_slots_zeroed(void) {
    // 1. Clearing suppressed trigger guards removes KEY_SCHED_SUP (works even when putBytes fails)
    uint32_t tr[MAX_SLOTS_PER_MODE] = { 1781500000UL, 0, 0, 0 };
    uint32_t sup[MAX_SLOTS_PER_MODE] = { 1792888200UL, 0, 0, 0 };
    storage.saveLastTriggers(tr, MAX_SLOTS_PER_MODE, sup);
    TEST_ASSERT_TRUE(prefs.isKey(KEY_SCHED_SUP));

    uint32_t zeroSup[MAX_SLOTS_PER_MODE] = {};
    Preferences::putBytesFail = true; // KEY_SCHED_TR unchanged (no putBytes), KEY_SCHED_SUP cleared via remove()
    storage.saveLastTriggers(tr, MAX_SLOTS_PER_MODE, zeroSup);
    Preferences::putBytesFail = false;
    TEST_ASSERT_FALSE(prefs.isKey(KEY_SCHED_SUP));
    TEST_ASSERT_FALSE(storage.hasPendingTriggersSave());

    uint32_t outTr[MAX_SLOTS_PER_MODE] = {};
    uint32_t outSup[MAX_SLOTS_PER_MODE] = { 1, 2, 3, 4 };
    TEST_ASSERT_TRUE(storage.loadLastTriggers(outTr, MAX_SLOTS_PER_MODE, outSup));
    TEST_ASSERT_EQUAL_UINT32(1781500000UL, outTr[0]);
    TEST_ASSERT_EQUAL_UINT32(0UL, outSup[0]);

    // 2. Importing/loading config zeroes unused custom_slots[slot_count..MAX_SLOTS_PER_MODE-1]
    AppConfigBlob blob = {};
    storage._stateToBlob(blob);
    blob.mode = (uint8_t)AppMode::PERSONALIZADO;
    blob.backlight_timeout_ms = BACKLIGHT_TIMEOUT_DEFAULT_MS;
    blob.custom_ref_day = CUSTOM_REF_DAY_UNSET;
    blob.setup_done = true;
    blob.zones[0] = { true, 5 };
    blob.custom_interval_days = 1;
    blob.custom_slot_count = 1;
    blob.custom_slots[0] = { 7, 30 };
    blob.custom_slots[1] = { 14, 45 }; // unused trailing slot
    blob.custom_slots[2] = { 21, 15 }; // unused trailing slot
    blob.crc16 = Storage::_crc16(reinterpret_cast<const uint8_t*>(&blob), offsetof(AppConfigBlob, crc16));

    char hex[sizeof(AppConfigBlob) * 2 + 1];
    static const char kHex[] = "0123456789ABCDEF";
    const uint8_t* raw = reinterpret_cast<const uint8_t*>(&blob);
    for (size_t i = 0; i < sizeof(AppConfigBlob); i++) {
        hex[i * 2] = kHex[raw[i] >> 4];
        hex[i * 2 + 1] = kHex[raw[i] & 0x0F];
    }
    hex[sizeof(AppConfigBlob) * 2] = '\0';

    TEST_ASSERT_TRUE(storage.importConfigHex(hex));
    const ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    TEST_ASSERT_EQUAL_UINT8(1, cs.slot_count);
    TEST_ASSERT_EQUAL_UINT8(7, cs.slots[0].hour);
    TEST_ASSERT_EQUAL_UINT8(30, cs.slots[0].minute);
    for (uint8_t i = 1; i < MAX_SLOTS_PER_MODE; i++) {
        TEST_ASSERT_EQUAL_UINT8(0, cs.slots[i].hour);
        TEST_ASSERT_EQUAL_UINT8(0, cs.slots[i].minute);
    }
}

static void test_storage_disabled_zone_nonzero_duration_rejected_and_normalized(void) {
    // 1. exportConfigHex() normalizes disabled zone duration_min to 0
    gState.mode = AppMode::MEDIO;
    gState.zones[0] = { "Z1", true, 10 };
    gState.zones[1] = { "Z2", false, 15 };
    char hex[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(hex, sizeof(hex));
    initAppState();
    TEST_ASSERT_TRUE(storage.importConfigHex(hex));
    TEST_ASSERT_FALSE(gState.zones[1].enabled);
    TEST_ASSERT_EQUAL_UINT8(0, gState.zones[1].duration_min);

    // 2. Hand-crafted import blob with enabled=false && duration_min>0 must be strictly rejected
    AppConfigBlob raw = {};
    storage._stateToBlob(raw);
    raw.zones[1].enabled = false;
    raw.zones[1].duration_min = 12;
    raw.crc16 = Storage::_crc16(reinterpret_cast<const uint8_t*>(&raw),
                                offsetof(AppConfigBlob, crc16));
    static const char kHex[] = "0123456789ABCDEF";
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&raw);
    for (size_t i = 0; i < sizeof(raw); i++) {
        hex[i * 2]     = kHex[p[i] >> 4];
        hex[i * 2 + 1] = kHex[p[i] & 0x0F];
    }
    hex[sizeof(raw) * 2] = '\0';
    TEST_ASSERT_FALSE(storage.importConfigHex(hex));

    // 3. Direct NVS load of legacy/hand-written enabled=false && duration_min>0 normalizes duration to 0
    storage.clear();
    TEST_ASSERT_EQUAL_UINT32(sizeof(raw), prefs.putBytes(KEY_CFG, &raw, sizeof(raw)));
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_FALSE(gState.zones[1].enabled);
    TEST_ASSERT_EQUAL_UINT8(0, gState.zones[1].duration_min);
}

static void test_storage_zone_names_roundtrip_import_validation_and_slot_fallback(void) {
    auto blobToHex = [](const AppConfigBlob& b, char* out) {
        static const char kHex[] = "0123456789ABCDEF";
        const uint8_t* p = reinterpret_cast<const uint8_t*>(&b);
        for (size_t i = 0; i < sizeof(AppConfigBlob); i++) {
            out[i * 2]     = kHex[p[i] >> 4];
            out[i * 2 + 1] = kHex[p[i] & 0x0F];
        }
        out[sizeof(AppConfigBlob) * 2] = '\0';
    };

    // 1. saveZoneName() + NVS load() + export/import round-trip (136 hex)
    gState.mode = AppMode::MEDIO;
    gState.setup_done = true;
    TEST_ASSERT_TRUE(storage.saveZoneName(0, "Horta"));
    TEST_ASSERT_TRUE(storage.saveZoneName(1, "Z Sul"));
    TEST_ASSERT_TRUE(storage.saveZoneName(2, "Patio-3"));
    TEST_ASSERT_TRUE(storage.saveZoneName(3, "Piscina"));

    char hex[sizeof(AppConfigBlob) * 2 + 1] = {};
    storage.exportConfigHex(hex, sizeof(hex));
    TEST_ASSERT_EQUAL_UINT32(136, strlen(hex));

    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL_STRING("Horta", gState.zones[0].name);
    TEST_ASSERT_EQUAL_STRING("Z Sul", gState.zones[1].name);
    TEST_ASSERT_EQUAL_STRING("Patio-3", gState.zones[2].name);
    TEST_ASSERT_EQUAL_STRING("Piscina", gState.zones[3].name);

    storage.clear();
    initAppState();
    TEST_ASSERT_TRUE(storage.importConfigHex(hex));
    TEST_ASSERT_EQUAL_STRING("Horta", gState.zones[0].name);
    TEST_ASSERT_EQUAL_STRING("Z Sul", gState.zones[1].name);
    TEST_ASSERT_EQUAL_STRING("Patio-3", gState.zones[2].name);
    TEST_ASSERT_EQUAL_STRING("Piscina", gState.zones[3].name);

    // 2. importConfigHex() strictly rejects invalid, non-zero-padded, non-NUL, or duplicate zone names
    AppConfigBlob base = {};
    storage._stateToBlob(base);

    auto expectImportRejected = [&](const AppConfigBlob& mutated) {
        AppConfigBlob copy = mutated;
        copy.crc16 = Storage::_crc16(reinterpret_cast<const uint8_t*>(&copy),
                                     offsetof(AppConfigBlob, crc16));
        blobToHex(copy, hex);
        TEST_ASSERT_FALSE(storage.importConfigHex(hex));
        // Existing state untouched
        TEST_ASSERT_EQUAL_STRING("Horta", gState.zones[0].name);
    };

    // Empty name
    {
        AppConfigBlob b = base;
        memset(b.zone_names[0], 0, ZONE_NAME_BUF_SIZE);
        expectImportRejected(b);
    }
    // Missing NUL terminator (8 non-zero chars)
    {
        AppConfigBlob b = base;
        memset(b.zone_names[0], 'X', ZONE_NAME_BUF_SIZE);
        expectImportRejected(b);
    }
    // Non-zero trailing garbage after NUL
    {
        AppConfigBlob b = base;
        b.zone_names[0][ZONE_NAME_BUF_SIZE - 2] = 'Z';
        expectImportRejected(b);
    }
    // Forbidden HD44780 chars ('\', '~', non-ASCII, edge space)
    {
        AppConfigBlob b = base;
        memset(b.zone_names[0], 0, ZONE_NAME_BUF_SIZE);
        strcpy(b.zone_names[0], "A\\B");
        expectImportRejected(b);
    }
    {
        AppConfigBlob b = base;
        memset(b.zone_names[0], 0, ZONE_NAME_BUF_SIZE);
        strcpy(b.zone_names[0], "A~B");
        expectImportRejected(b);
    }
    {
        AppConfigBlob b = base;
        memset(b.zone_names[0], 0, ZONE_NAME_BUF_SIZE);
        b.zone_names[0][0] = (char)0xC3;
        b.zone_names[0][1] = (char)0xA3;
        expectImportRejected(b);
    }
    {
        AppConfigBlob b = base;
        memset(b.zone_names[0], 0, ZONE_NAME_BUF_SIZE);
        strcpy(b.zone_names[0], " Horta");
        expectImportRejected(b);
    }
    // Case-insensitive duplicate across zones
    {
        AppConfigBlob b = base;
        memset(b.zone_names[1], 0, ZONE_NAME_BUF_SIZE);
        strcpy(b.zone_names[1], "horta");
        expectImportRejected(b);
    }

    // 3. Corrupted duplicate zone name in newer NVS slot falls back to valid backup slot
    storage.clear();
    initAppState();
    gState.mode = AppMode::FRACO;
    AppConfigSlot goodBackup = {};
    goodBackup.magic = CFG_SLOT_MAGIC;
    goodBackup.version = NVS_VERSION;
    goodBackup.seq = 5;
    storage._stateToBlob(goodBackup.blob);
    goodBackup.slot_crc16 = Storage::_crc16(reinterpret_cast<const uint8_t*>(&goodBackup),
                                            offsetof(AppConfigSlot, slot_crc16));

    AppConfigSlot badNewer = goodBackup;
    badNewer.seq = 6;
    memset(badNewer.blob.zone_names[1], 0, ZONE_NAME_BUF_SIZE);
    strcpy(badNewer.blob.zone_names[1], "entrada"); // duplicate of zone 0
    badNewer.blob.crc16 = Storage::_crc16(reinterpret_cast<const uint8_t*>(&badNewer.blob),
                                          offsetof(AppConfigBlob, crc16));
    badNewer.slot_crc16 = Storage::_crc16(reinterpret_cast<const uint8_t*>(&badNewer),
                                          offsetof(AppConfigSlot, slot_crc16));

    prefs.putBytes(KEY_CFG, &badNewer, sizeof(badNewer));
    prefs.putBytes(KEY_CFG_B, &goodBackup, sizeof(goodBackup));

    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::FRACO, gState.mode);
    TEST_ASSERT_EQUAL_STRING(ZONE2_NAME, gState.zones[1].name);

    // 4. saveZoneName() rejects bad args and rolls back RAM + retry flags on NVS failure
    storage.clear();
    initAppState();
    TEST_ASSERT_TRUE(storage.save());
    TEST_ASSERT_FALSE(storage.saveZoneName(NUM_ZONES, "Horta"));
    TEST_ASSERT_FALSE(storage.saveZoneName(0, nullptr));
    TEST_ASSERT_FALSE(storage.saveZoneName(0, "12345678"));
    TEST_ASSERT_FALSE(storage.saveZoneName(0, "portao")); // duplicate of zone 1

    Preferences::putBytesFail = true;
    TEST_ASSERT_FALSE(storage.saveZoneName(0, "Horta"));
    TEST_ASSERT_EQUAL_STRING(ZONE1_NAME, gState.zones[0].name);
    TEST_ASSERT_FALSE(storage.hasPendingSave());
    TEST_ASSERT_FALSE(storage.hasPersistentSaveError());
    Preferences::putBytesFail = false;

    // 5. Corrupt/zeroed 44-byte v5 slot (seq=0, bad CRC) is rejected cleanly
    storage.clear();
    uint8_t oldV5[44] = {};
    oldV5[0] = CFG_SLOT_MAGIC;
    oldV5[1] = 5;
    prefs.putBytes(KEY_CFG, oldV5, sizeof(oldV5));
    initAppState();
    TEST_ASSERT_FALSE(storage.load());
    TEST_ASSERT_TRUE(storage.configLoadFailed());
}

static void test_storage_v5_to_v6_migration_clear_preserve_and_not_ready_zone_name_guard(void) {
    // 1. Valid 44-byte enveloped NVS v5 slot seamlessly migrates to v6 preserving user config
    //    and populating firmware default zone names, then heals to dual-slot v6 on update().
    storage.clear();
    struct __attribute__((packed)) AppConfigSlotV5 {
        uint8_t         magic;
        uint8_t         version;
        uint32_t        seq;
        AppConfigBlobV5 blob;
        uint16_t        slot_crc16;
    } v5Slot = {};
    static_assert(sizeof(AppConfigSlotV5) == 44, "v5 slot must be 44 bytes");

    v5Slot.magic = CFG_SLOT_MAGIC;
    v5Slot.version = 5;
    v5Slot.seq = 12;
    v5Slot.blob.version = 5;
    v5Slot.blob.mode = (uint8_t)AppMode::PERSONALIZADO;
    v5Slot.blob.backlight_timeout_ms = 60000UL;
    v5Slot.blob.suspended_until = 0;
    v5Slot.blob.custom_ref_day = 20600UL;
    v5Slot.blob.auto_dst = true;
    v5Slot.blob.setup_done = true;
    v5Slot.blob.zones[0] = { true, 11 };
    v5Slot.blob.zones[1] = { false, 0 };
    v5Slot.blob.zones[2] = { true, 7 };
    v5Slot.blob.zones[3] = { true, 4 };
    v5Slot.blob.custom_interval_days = 3;
    v5Slot.blob.custom_slot_count = 2;
    v5Slot.blob.custom_slots[0] = { 6, 30 };
    v5Slot.blob.custom_slots[1] = { 19, 15 };
    v5Slot.blob.crc16 = Storage::_crc16(reinterpret_cast<const uint8_t*>(&v5Slot.blob),
                                        offsetof(AppConfigBlobV5, crc16));
    v5Slot.slot_crc16 = Storage::_crc16(reinterpret_cast<const uint8_t*>(&v5Slot),
                                        offsetof(AppConfigSlotV5, slot_crc16));

    TEST_ASSERT_EQUAL_UINT32(sizeof(v5Slot), prefs.putBytes(KEY_CFG, &v5Slot, sizeof(v5Slot)));
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_FALSE(storage.configLoadFailed());
    TEST_ASSERT_EQUAL(AppMode::PERSONALIZADO, gState.mode);
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_EQUAL_UINT8(11, gState.zones[0].duration_min);
    TEST_ASSERT_EQUAL_STRING(ZONE1_NAME, gState.zones[0].name);
    TEST_ASSERT_EQUAL_STRING(ZONE4_NAME, gState.zones[3].name);
    TEST_ASSERT_TRUE(storage._healPending);

    advanceMockMillis(5000UL);
    storage.update();
    TEST_ASSERT_FALSE(storage._healPending);
    TEST_ASSERT_TRUE(storage._backupSeeded);
    TEST_ASSERT_EQUAL_UINT32(sizeof(AppConfigSlot), prefs.getBytesLength(KEY_CFG));
    TEST_ASSERT_EQUAL_UINT32(sizeof(AppConfigSlot), prefs.getBytesLength(KEY_CFG_B));

    // 2. Also migrate raw 36-byte legacy v5 blob (no slot envelope)
    storage.clear();
    TEST_ASSERT_EQUAL_UINT32(sizeof(v5Slot.blob), prefs.putBytes(KEY_CFG, &v5Slot.blob, sizeof(v5Slot.blob)));
    initAppState();
    TEST_ASSERT_TRUE(storage.load());
    TEST_ASSERT_EQUAL(AppMode::PERSONALIZADO, gState.mode);
    TEST_ASSERT_EQUAL_UINT8(7, gState.zones[2].duration_min);

    // 3. Storage::clear(false) preserves pending RAM save/trigger flags
    storage._savePending = true;
    storage._triggersSavePending = true;
    TEST_ASSERT_TRUE(storage.clear(false));
    TEST_ASSERT_TRUE(storage._savePending);
    TEST_ASSERT_TRUE(storage._triggersSavePending);
    storage._resetRamMetadata();

    // 4. saveZoneName() refuses to overwrite intact persisted config after NOT_READY boot
    gState.mode = AppMode::INTENSO;
    gState.setup_done = true;
    TEST_ASSERT_TRUE(storage.save());

    Storage failedBoot;
    Preferences::beginFail = true;
    TEST_ASSERT_FALSE(failedBoot.begin());
    Preferences::beginFail = false;
    initAppState();
    TEST_ASSERT_FALSE(failedBoot.load());
    TEST_ASSERT_EQUAL(ConfigLoadResult::NOT_READY, failedBoot.lastLoadResult());
    TEST_ASSERT_FALSE(failedBoot.saveZoneName(0, "Horta"));

    // Real persisted config in flash must remain completely intact
    Storage verifySt;
    TEST_ASSERT_TRUE(verifySt.begin());
    initAppState();
    TEST_ASSERT_TRUE(verifySt.load());
    TEST_ASSERT_EQUAL(AppMode::INTENSO, gState.mode);
    TEST_ASSERT_TRUE(gState.setup_done);
    TEST_ASSERT_EQUAL_STRING(ZONE1_NAME, gState.zones[0].name);
}

};

void setUp(void) {
    resetAllTestMocks();
    storage = Storage();
    storage.begin();
}

void tearDown(void) {}

int main(void) {
    UNITY_BEGIN();
    RUN_UT(test_storage_export_hex_length_and_format);
    RUN_UT(test_storage_export_and_import_roundtrip);
    RUN_UT(test_storage_import_rejects_invalid_inputs);
    RUN_UT(test_storage_recovery_state_roundtrip);
    RUN_UT(test_storage_recovery_state_rejects_legacy_size_ver_bool_and_crc_bitflip);
    RUN_UT(test_storage_save_and_load_persistence);
    RUN_UT(test_storage_rejects_corrupted_boolean_bytes);
    RUN_UT(test_storage_duration_clamping_on_import);
    RUN_UT(test_storage_import_rejects_version_mismatch);
    RUN_UT(test_storage_clear_wipes_all);
    RUN_UT(test_storage_history_cache_persistence);
    RUN_UT(test_storage_dormant_custom_overlap_auto_respaced_vs_active_rejected);
    RUN_UT(test_storage_zero_duration_normalizes_enabled_false);
    RUN_UT(test_storage_nvs_load_crc_rejection_and_clamping);
    RUN_UT(test_storage_dual_slot_ping_pong_backup_and_legacy_compat);
    RUN_UT(test_storage_history_blob_atomic_and_filesize);
    RUN_UT(test_storage_last_triggers_roundtrip);
    RUN_UT(test_storage_clear_guard_invalid_hist_cache_and_respace_logs);
    RUN_UT(test_storage_backlight_upper_bound_import_and_load);
    RUN_UT(test_storage_begin_idempotent_oversized_blobs_write_rollback_and_range_clamp);
    RUN_UT(test_storage_dedup_checks_slot_crc_and_max_seq_on_backup_fallback);
    RUN_UT(test_storage_rejects_and_sanitizes_pre_2020_suspended_until);
    RUN_UT(test_storage_disabled_mode_clears_suspension_on_load_and_import);
    RUN_UT(test_storage_retry_exponential_backoff_and_recovery_log);
    RUN_UT(test_storage_triggers_retry_exponential_backoff_and_flush);
    RUN_UT(test_storage_unopened_nvs_surfaces_persistent_save_error);
    RUN_UT(test_storage_deferred_reopen_no_underflow_seq_seed_and_fail_closed_history);
    RUN_UT(test_storage_defers_triggers_behind_pending_cfg_and_try_reopen);
    RUN_UT(test_storage_p2_has_history_fail_closed_is_key_and_suppressed_triggers_roundtrip);
    RUN_UT(test_storage_factory_reset_pending_states_and_guards);
    RUN_UT(test_storage_import_reopens_nvs_and_load_heals_single_slot);
    RUN_UT(test_storage_boot_mirror_heal_does_not_block_sched_tr_persistence);
    RUN_UT(test_storage_mirror_write_failure_arms_heal_with_backoff_and_does_not_block_triggers);
    RUN_UT(test_storage_clear_recovery_falls_back_to_remove_on_putbytes_fail);
    RUN_UT(test_storage_sched_sup_removed_on_clear_and_unused_slots_zeroed);
    RUN_UT(test_storage_disabled_zone_nonzero_duration_rejected_and_normalized);
    RUN_UT(test_storage_zone_names_roundtrip_import_validation_and_slot_fallback);
    RUN_UT(test_storage_v5_to_v6_migration_clear_preserve_and_not_ready_zone_name_guard);
    return UNITY_END();
}
