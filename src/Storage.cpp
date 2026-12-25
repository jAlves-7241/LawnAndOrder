#include "i18n_serial.h"
#include "Storage.h"
#include <Preferences.h>
#include <stddef.h>
#include "log.h"


// ── NVS namespace (max 15 chars) ──────────────────────────
static const char* NVS_NS       = "rega";
static const char* KEY_CFG      = "cfg";
static const char* KEY_CFG_B    = "cfg_b";
static const char* KEY_HBLOB    = "hblob";
static const char* KEY_SCHED_TR = "sched_tr";
static const char* KEY_SCHED_SUP = "sched_sup";
static const char* KEY_RECV     = "recv";
static const char* KEY_RST_PEND = "rst_p";
static const uint8_t RST_PENDING_NONE = 0;
static const uint8_t RST_PENDING_ALL  = 1;
static const uint8_t RST_PENDING_HIST = 2;
static const uint8_t CFG_SLOT_MAGIC = 0xA5;
static const size_t HIST_CACHE_MAX_BYTES = 64;
static_assert(sizeof(HistoryEntry) * HISTORY_DISPLAY <= HIST_CACHE_MAX_BYTES,
              "History NVS cache exceeds HIST_CACHE_MAX_BYTES");

struct __attribute__((packed)) HistoryNvsHeader {
    uint8_t  version;
    uint16_t lineCount;
    uint32_t fileSize;
    uint16_t dataSize;
};

struct __attribute__((packed)) SchedTriggersBlob {
    uint8_t  version;
    uint8_t  count;
    uint32_t ts[MAX_SLOTS_PER_MODE];
    uint16_t crc16;
};

static Preferences prefs;
Storage storage;

// ─────────────────────────────────────────────────────────
bool Storage::begin() {
    if (_ready) return true;
    _savePending = false;
    _healPending = false;
    _saveErrorLogged = false;
    _saveRetryAttempts = 0;
    _lastSaveRetryMs = 0;
    _triggersSavePending = false;
    _triggersSaveErrorLogged = false;
    _triggersRetryAttempts = 0;
    _lastTriggersRetryMs = 0;
    memset(_pendingTriggers, 0, sizeof(_pendingTriggers));
    memset(_pendingSuppressed, 0, sizeof(_pendingSuppressed));
    _lastLoadResult = ConfigLoadResult::EMPTY;
    _configSeq = 0;
    _activeSlot = 0;
    _backupSeeded = false;
    prefs.end(); // Ensure a clean NVS handle if re-initializing after a reset
    // Open in read-write mode; creates namespace if it doesn't exist.
    _ready = prefs.begin(NVS_NS, false);
    if (!_ready) {
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_NS_FAIL);
    } else {
        LOG_D(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_READY);
    }
    return _ready;
}

uint16_t Storage::_crc16(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (uint8_t bit = 0; bit < 8; bit++) {
            if (crc & 0x8000) {
                crc = (uint16_t)((crc << 1) ^ 0x1021);
            } else {
                crc <<= 1;
            }
        }
    }
    return crc;
}

// AppConfigBlob is a packed wire/storage format. Validate bool bytes before
// reading them as bools so malformed NVS/import data cannot create invalid
// C++ bool representations.
static bool _blobHasValidBooleans(const AppConfigBlob& blob) {
    static_assert(sizeof(bool) == 1, "AppConfigBlob expects 1-byte bools");
    static_assert(sizeof(AppConfigBlob) == 68, "AppConfigBlob must be 68 bytes");
    static_assert(offsetof(AppConfigBlob, crc16) == 66,
                  "AppConfigBlob must have no padding before crc16");
    const uint8_t* raw = reinterpret_cast<const uint8_t*>(&blob);

    if (raw[offsetof(AppConfigBlob, auto_dst)] > 1 ||
        raw[offsetof(AppConfigBlob, setup_done)] > 1) {
        return false;
    }

    const size_t zonesOffset = offsetof(AppConfigBlob, zones);
    for (size_t i = 0; i < NUM_ZONES; ++i) {
        const size_t zoneOffset = zonesOffset + i * sizeof(blob.zones[0]);
        if (raw[zoneOffset] > 1) return false;
    }
    return true;
}

static bool _validateBlobZoneNames(const AppConfigBlob& blob, bool requireZeroPadding) {
    for (int i = 0; i < NUM_ZONES; i++) {
        const char* zname = blob.zone_names[i];
        if (zname[ZONE_NAME_BUF_SIZE - 1] != '\0') {
            return false;
        }
        const size_t len = strlen(zname);
        if (requireZeroPadding) {
            for (size_t k = len + 1; k < ZONE_NAME_BUF_SIZE; k++) {
                if (zname[k] != '\0') return false;
            }
        }
        if (validateZoneName(zname) != ZoneNameError::OK) {
            return false;
        }
        for (int j = 0; j < i; j++) {
            if (strcasecmp(zname, blob.zone_names[j]) == 0) {
                return false;
            }
        }
    }
    return true;
}

static bool _validateImportBlob(const AppConfigBlob& blob) {
    if (blob.mode >= (uint8_t)AppMode::_COUNT) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_INV_MODE, (unsigned)blob.mode);
        return false;
    }
    if (blob.backlight_timeout_ms != BACKLIGHT_TIMEOUT_NEVER &&
        (blob.backlight_timeout_ms < BACKLIGHT_TIMEOUT_MIN_MS ||
         blob.backlight_timeout_ms > BACKLIGHT_TIMEOUT_MAX_MS)) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_INV_FIELD, TXT_IMP_FLD_BACKLIGHT);
        return false;
    }
    if (blob.suspended_until != 0 &&
        (blob.suspended_until < UNIX_MIN_VALID || blob.suspended_until > UNIX_MAX_VALID)) { // 2020..2099 UTC
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_INV_FIELD, TXT_IMP_FLD_SUSP_END);
        return false;
    }
    if (blob.custom_ref_day != CUSTOM_REF_DAY_UNSET && blob.custom_ref_day > CUSTOM_REF_DAY_MAX) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_INV_FIELD, TXT_IMP_FLD_REF_DAY);
        return false;
    }
    for (int i = 0; i < NUM_ZONES; i++) {
        if (blob.zones[i].duration_min > ZONE_MAX_DUR_MIN ||
            (blob.zones[i].enabled != (blob.zones[i].duration_min > 0))) {
            LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_INV_FIELD, TXT_IMP_FLD_ZONE_DUR);
            return false;
        }
    }
    if (blob.custom_interval_days == 0 || blob.custom_interval_days > CUSTOM_INTERVAL_MAX_DAYS) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_INV_FIELD, TXT_IMP_FLD_INTERVAL);
        return false;
    }
    if (blob.custom_slot_count == 0 || blob.custom_slot_count > MAX_SLOTS_PER_MODE) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_INV_FIELD, TXT_IMP_FLD_SLOTS);
        return false;
    }
    for (int i = 0; i < MAX_SLOTS_PER_MODE; i++) {
        if (blob.custom_slots[i].hour > 23 || blob.custom_slots[i].minute > 59) {
            LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_INV_FIELD, TXT_IMP_FLD_TIME);
            return false;
        }
    }
    if (!_validateBlobZoneNames(blob, true)) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_INV_FIELD, TXT_IMP_FLD_ZONE_NAME);
        return false;
    }
    return true;
}

static int _hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}


struct __attribute__((packed)) AppConfigBlobV5 {
    uint8_t  version;
    uint8_t  mode;
    uint32_t backlight_timeout_ms;
    uint32_t suspended_until;
    uint32_t custom_ref_day;
    bool     auto_dst;
    bool     setup_done;
    struct __attribute__((packed)) {
        bool    enabled;
        uint8_t duration_min;
    } zones[NUM_ZONES];
    uint8_t  custom_interval_days;
    uint8_t  custom_slot_count;
    struct __attribute__((packed)) {
        uint8_t hour;
        uint8_t minute;
    } custom_slots[MAX_SLOTS_PER_MODE];
    uint16_t crc16;
};
static_assert(sizeof(AppConfigBlobV5) == 36, "AppConfigBlobV5 must be 36 bytes");
static_assert(offsetof(AppConfigBlobV5, crc16) == 34,
              "AppConfigBlobV5 must have no padding before crc16");

// One-step N-1 schema migration hook (v5 -> v6).
// Decodes a valid 36-byte v5 packed blob into v6 AppConfigBlob populated with
// firmware default zone names so firmware upgrades preserve user settings.
bool Storage::_migratePrevVersionBlob(const uint8_t* raw, size_t len, AppConfigBlob& outBlob) {
    if (!raw || len != sizeof(AppConfigBlobV5)) return false;

    if (raw[offsetof(AppConfigBlobV5, auto_dst)] > 1 ||
        raw[offsetof(AppConfigBlobV5, setup_done)] > 1) {
        return false;
    }
    const size_t zonesOffset = offsetof(AppConfigBlobV5, zones);
    for (size_t i = 0; i < NUM_ZONES; ++i) {
        if (raw[zonesOffset + i * sizeof(AppConfigBlobV5::zones[0])] > 1) {
            return false;
        }
    }

    AppConfigBlobV5 v5 = {};
    memcpy(&v5, raw, sizeof(v5));
    if (v5.version != (uint8_t)(NVS_VERSION - 1U)) return false;
    if (v5.crc16 != _crc16(raw, offsetof(AppConfigBlobV5, crc16))) return false;

    outBlob = {};
    outBlob.version              = NVS_VERSION;
    outBlob.mode                 = v5.mode;
    outBlob.backlight_timeout_ms = v5.backlight_timeout_ms;
    outBlob.suspended_until      = v5.suspended_until;
    outBlob.custom_ref_day       = v5.custom_ref_day;
    outBlob.auto_dst             = v5.auto_dst;
    outBlob.setup_done           = v5.setup_done;
    for (uint8_t i = 0; i < NUM_ZONES; i++) {
        outBlob.zones[i].enabled      = v5.zones[i].enabled;
        outBlob.zones[i].duration_min = v5.zones[i].duration_min;
        memset(outBlob.zone_names[i], 0, ZONE_NAME_BUF_SIZE);
        strncpy(outBlob.zone_names[i], defaultZoneName(i), ZONE_NAME_MAX_LEN);
        outBlob.zone_names[i][ZONE_NAME_MAX_LEN] = '\0';
    }
    outBlob.custom_interval_days = v5.custom_interval_days;
    outBlob.custom_slot_count    = v5.custom_slot_count;
    for (uint8_t i = 0; i < MAX_SLOTS_PER_MODE; i++) {
        outBlob.custom_slots[i].hour   = v5.custom_slots[i].hour;
        outBlob.custom_slots[i].minute = v5.custom_slots[i].minute;
    }
    outBlob.crc16 = _crc16(reinterpret_cast<const uint8_t*>(&outBlob),
                           offsetof(AppConfigBlob, crc16));
    return true;
}

bool Storage::_validateConfigBlob(const AppConfigBlob& b, ConfigLoadResult& err) {
    if (b.version != NVS_VERSION) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_VER_MISMATCH,
              (unsigned)b.version, (unsigned)NVS_VERSION);
        err = ConfigLoadResult::VERSION_MISMATCH;
        return false;
    }
    if (!_blobHasValidBooleans(b)) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_BOOL_INV);
        err = ConfigLoadResult::CORRUPT;
        return false;
    }
    uint16_t expectedCrc = _crc16(reinterpret_cast<const uint8_t*>(&b),
                                  offsetof(AppConfigBlob, crc16));
    if (b.crc16 != expectedCrc) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_CRC_FAIL, TXT_LOG_NVS_PART_CFG);
        err = ConfigLoadResult::CORRUPT;
        return false;
    }
    return true;
}

bool Storage::_readEnvelopedConfigSlot(const char* key, AppConfigBlob& outBlob,
                                       uint32_t& outSeq, bool& outEnveloped,
                                       ConfigLoadResult& outErr, bool* outMigrated) {
    AppConfigSlot slot = {};
    if (prefs.getBytes(key, &slot, sizeof(slot)) != sizeof(slot)) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_SIZE_MISMATCH);
        outErr = ConfigLoadResult::CORRUPT;
        return false;
    }
    if (slot.magic != CFG_SLOT_MAGIC) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_CRC_FAIL, TXT_LOG_NVS_PART_CFG);
        outErr = ConfigLoadResult::CORRUPT;
        return false;
    }
    uint16_t expectedSlotCrc = _crc16(reinterpret_cast<const uint8_t*>(&slot),
                                      offsetof(AppConfigSlot, slot_crc16));
    if (slot.slot_crc16 != expectedSlotCrc) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_CRC_FAIL, TXT_LOG_NVS_PART_CFG);
        outErr = ConfigLoadResult::CORRUPT;
        return false;
    }
    if (slot.seq == 0) {
        outErr = ConfigLoadResult::CORRUPT;
        return false;
    }
    if (slot.version != NVS_VERSION) {
        if (slot.version == (uint8_t)(NVS_VERSION - 1U) &&
            _migratePrevVersionBlob(reinterpret_cast<const uint8_t*>(&slot.blob),
                                    sizeof(slot.blob), outBlob) &&
            _validateConfigBlob(outBlob, outErr)) {
            outSeq = slot.seq;
            outEnveloped = true;
            outErr = ConfigLoadResult::OK;
            if (outMigrated) *outMigrated = true;
            return true;
        }
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_VER_MISMATCH,
              (unsigned)slot.version, (unsigned)NVS_VERSION);
        outErr = ConfigLoadResult::VERSION_MISMATCH;
        return false;
    }
    if (!_validateConfigBlob(slot.blob, outErr)) {
        return false;
    }
    outBlob = slot.blob;
    outSeq = slot.seq;
    outEnveloped = true;
    outErr = ConfigLoadResult::OK;
    return true;
}

bool Storage::_tryMigrateRawConfigSlot(const char* key, size_t storedLen,
                                       AppConfigBlob& outBlob, uint32_t& outSeq,
                                       bool& outEnveloped, ConfigLoadResult& outErr,
                                       bool* outMigrated) {
    if (storedLen > 128U) return false;
    uint8_t rawBuf[128];
    if (prefs.getBytes(key, rawBuf, storedLen) != storedLen) return false;

    const size_t kEnvelopeHeader = offsetof(AppConfigSlot, blob);
    const size_t kEnvelopeOverhead = kEnvelopeHeader + sizeof(uint16_t);
    if (storedLen > kEnvelopeOverhead &&
        rawBuf[0] == CFG_SLOT_MAGIC &&
        rawBuf[1] == (uint8_t)(NVS_VERSION - 1U)) {
        uint16_t storedSlotCrc = 0;
        memcpy(&storedSlotCrc, rawBuf + storedLen - sizeof(uint16_t), sizeof(storedSlotCrc));
        uint32_t seq = 0;
        memcpy(&seq, rawBuf + offsetof(AppConfigSlot, seq), sizeof(seq));
        if (seq != 0 &&
            storedSlotCrc == _crc16(rawBuf, storedLen - sizeof(uint16_t)) &&
            _migratePrevVersionBlob(rawBuf + kEnvelopeHeader,
                                    storedLen - kEnvelopeOverhead, outBlob) &&
            _validateConfigBlob(outBlob, outErr)) {
            outSeq = seq;
            outEnveloped = true;
            outErr = ConfigLoadResult::OK;
            if (outMigrated) *outMigrated = true;
            return true;
        }
    } else if (_migratePrevVersionBlob(rawBuf, storedLen, outBlob) &&
               _validateConfigBlob(outBlob, outErr)) {
        outSeq = 0;
        outEnveloped = false;
        outErr = ConfigLoadResult::OK;
        if (outMigrated) *outMigrated = true;
        return true;
    }
    return false;
}

bool Storage::_readConfigSlot(const char* key, AppConfigBlob& outBlob,
                              uint32_t& outSeq, bool& outEnveloped,
                              ConfigLoadResult& outErr, bool* outMigrated) {
    static_assert(sizeof(AppConfigSlot) == 76, "AppConfigSlot must be 76 bytes");
    static_assert(offsetof(AppConfigSlot, slot_crc16) == 74,
                  "AppConfigSlot must have no padding before slot_crc16");
    outSeq = 0;
    outEnveloped = false;
    outErr = ConfigLoadResult::EMPTY;
    if (outMigrated) *outMigrated = false;

    const size_t storedLen = prefs.getBytesLength(key);
    if (storedLen == 0) {
        return false;
    }

    ConfigLoadResult directErr = ConfigLoadResult::EMPTY;
    if (storedLen == sizeof(AppConfigSlot)) {
        if (_readEnvelopedConfigSlot(key, outBlob, outSeq, outEnveloped, directErr, outMigrated)) {
            outErr = ConfigLoadResult::OK;
            return true;
        }
        // Fall through to N-1 migration below in case a future -8-byte blob shrink
        // makes a prior-version raw AppConfigBlob match current AppConfigSlot size.
    } else if (storedLen == sizeof(AppConfigBlob)) {
        AppConfigBlob blob = {};
        if (prefs.getBytes(key, &blob, sizeof(blob)) != sizeof(blob)) {
            LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_SIZE_MISMATCH);
            outErr = ConfigLoadResult::CORRUPT;
            return false;
        }
        if (blob.version == (uint8_t)(NVS_VERSION - 1U) &&
            _migratePrevVersionBlob(reinterpret_cast<const uint8_t*>(&blob),
                                    sizeof(blob), outBlob) &&
            _validateConfigBlob(outBlob, outErr)) {
            outSeq = 0;
            outEnveloped = false;
            outErr = ConfigLoadResult::OK;
            if (outMigrated) *outMigrated = true;
            return true;
        }
        if (_validateConfigBlob(blob, directErr)) {
            outBlob = blob;
            outSeq = 0;
            outEnveloped = false;
            outErr = ConfigLoadResult::OK;
            return true;
        }
        // Fall through to enveloped N-1 migration below in case a +8-byte blob expansion
        // makes a prior-version AppConfigSlot have the same byte size as current AppConfigBlob.
    }

    // Attempt N-1 migration for future schema size changes before failing size check
    if (_tryMigrateRawConfigSlot(key, storedLen, outBlob, outSeq, outEnveloped, outErr, outMigrated)) {
        return true;
    }

    if (directErr != ConfigLoadResult::EMPTY) {
        outErr = directErr;
        return false;
    }
    LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_SIZE_MISMATCH);
    outErr = ConfigLoadResult::CORRUPT;
    return false;
}

static uint8_t _pickPreferredSlot(bool okA, bool okB, bool envA, bool envB,
                                  uint32_t seqA, uint32_t seqB) {
    if (okA && okB) {
        if (envA != envB) return envB ? 1 : 0;
        return ((int32_t)(seqB - seqA) > 0) ? 1 : 0;
    }
    return okA ? 0 : 1;
}

static uint32_t _maxValidSlotSeq(uint8_t primaryIdx, const bool slotOk[2],
                                 const uint32_t slotSeq[2]) {
    uint32_t maxSeq = slotSeq[primaryIdx];
    const uint8_t other = (uint8_t)(1U - primaryIdx);
    if (slotOk[other] && slotSeq[other] != 0 &&
        (maxSeq == 0 || (int32_t)(slotSeq[other] - maxSeq) > 0)) {
        maxSeq = slotSeq[other];
    }
    return maxSeq;
}

// ─────────────────────────────────────────────────────────
bool Storage::load() {
    if (!_ready) {
        _lastLoadResult = ConfigLoadResult::NOT_READY;
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_LOAD_FAILED);
        return false;
    }
    if (isFactoryResetPending()) {
        _configSeq = 0;
        _activeSlot = 0;
        _backupSeeded = false;
        _lastLoadResult = ConfigLoadResult::EMPTY;
        LOG_I(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_EMPTY);
        return false;
    }

    AppConfigBlob blobA = {}, blobB = {};
    uint32_t seqA = 0, seqB = 0;
    bool envA = false, envB = false;
    bool migA = false, migB = false;
    ConfigLoadResult errA = ConfigLoadResult::EMPTY, errB = ConfigLoadResult::EMPTY;

    const bool okA = _readConfigSlot(KEY_CFG,   blobA, seqA, envA, errA, &migA);
    const bool okB = _readConfigSlot(KEY_CFG_B, blobB, seqB, envB, errB, &migB);

    if (!okA && !okB) {
        _configSeq = 0;
        _activeSlot = 0;
        _backupSeeded = false;
        if (errA == ConfigLoadResult::EMPTY && errB == ConfigLoadResult::EMPTY) {
            _lastLoadResult = ConfigLoadResult::EMPTY;
            LOG_I(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_EMPTY);
            return false;
        }
        _lastLoadResult = (errA == ConfigLoadResult::VERSION_MISMATCH ||
                           errB == ConfigLoadResult::VERSION_MISMATCH) &&
                          (errA != ConfigLoadResult::CORRUPT && errB != ConfigLoadResult::CORRUPT)
                          ? ConfigLoadResult::VERSION_MISMATCH
                          : ConfigLoadResult::CORRUPT;
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_LOAD_FAILED);
        return false;
    }

    // Choose order: newer sequence first (wrap-safe signed delta); enveloped preferred over legacy
    const uint8_t firstIdx = _pickPreferredSlot(okA, okB, envA, envB, seqA, seqB);

    const bool slotOk[2] = { okA, okB };
    const uint32_t slotSeq[2] = { seqA, seqB };
    const AppConfigBlob* slotBlob[2] = { &blobA, &blobB };
    const ConfigLoadResult slotErr[2] = { errA, errB };

    uint8_t chosen = 0xFF;
    bool usedBackup = false;
    for (uint8_t attempt = 0; attempt < 2; attempt++) {
        uint8_t idx = (attempt == 0) ? firstIdx : (uint8_t)(1U - firstIdx);
        if (!slotOk[idx]) continue;
        if (_blobToState(*slotBlob[idx])) {
            chosen = idx;
            const uint8_t other = (uint8_t)(1U - idx);
            if (attempt == 1 || (slotErr[other] != ConfigLoadResult::OK &&
                                 slotErr[other] != ConfigLoadResult::EMPTY)) {
                usedBackup = true;
            }
            break;
        }
    }

    if (chosen == 0xFF) {
        _configSeq = 0;
        _activeSlot = 0;
        _backupSeeded = false;
        _lastLoadResult = ConfigLoadResult::CORRUPT;
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_LOAD_FAILED);
        return false;
    }

    _activeSlot = chosen;
    _configSeq = _maxValidSlotSeq(chosen, slotOk, slotSeq);
    const bool slotMigrated = migA || migB;
    _backupSeeded = (okA && okB && envA && envB && !usedBackup && !slotMigrated);
    _lastLoadResult = ConfigLoadResult::OK;

    const bool needsHeal = (usedBackup || slotMigrated || !_backupSeeded);
    _savePending = false;
    _healPending = needsHeal;
    _saveErrorLogged = false;
    _saveRetryAttempts = 0;
    if (needsHeal) {
        // Schedule delayed self-healing of damaged/missing backup slot or N-1 schema upgrade via Storage::update()
        _lastSaveRetryMs = millis();
        if (usedBackup) {
            LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_BACKUP_USED);
        }
    }

    LOG_I(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_LOADED,
          serialModeName(gState.mode),
          gState.suspended ? TXT_SER_YES : TXT_SER_NO);
    return true;
}

uint32_t Storage::_retryBackoffMs(uint8_t attempts) {
    return nvsRetryBackoffMs(attempts);
}

// ─────────────────────────────────────────────────────────
bool Storage::save() {
    _saveRetryAttempts = 0;
    _saveErrorLogged = false;
    return _saveInternal(false);
}

bool Storage::_saveInternal(bool isRetry) {
    auto markSaveFailed = [&]() {
        if (!isRetry || _savePending || !_healPending) {
            _savePending = true;
        } else {
            _healPending = true;
        }
        _lastSaveRetryMs = millis();
        if (!_saveErrorLogged) {
            LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_CFG);
            _saveErrorLogged = true;
        }
    };
    if (!_ready) {
        markSaveFailed();
        return false;
    }
    if (isFactoryResetPending() && !clearDataKeysKeepHistoryWipe(false)) {
        markSaveFailed();
        return false;
    }

    AppConfigBlob blob = {};
    _stateToBlob(blob);

    const char* slotKeys[2] = { KEY_CFG, KEY_CFG_B };

    // Avoid unnecessary flash writes if active slot already holds identical, valid enveloped config
    // and the backup slot is already seeded.
    if (_backupSeeded) {
        AppConfigSlot current = {};
        if (prefs.getBytes(slotKeys[_activeSlot], &current, sizeof(current)) == sizeof(current) &&
            current.magic == CFG_SLOT_MAGIC &&
            current.version == NVS_VERSION &&
            current.seq != 0 &&
            current.slot_crc16 == _crc16(reinterpret_cast<const uint8_t*>(&current),
                                         offsetof(AppConfigSlot, slot_crc16)) &&
            memcmp(&blob, &current.blob, sizeof(blob)) == 0) {
            if (isRetry && _saveErrorLogged) {
                LOG_I(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_RECOVERED);
            }
            _savePending = false;
            _healPending = false;
            _saveErrorLogged = false;
            _saveRetryAttempts = 0;
            _lastLoadResult = ConfigLoadResult::OK;
            return true;
        }
    }

    uint32_t nextSeq = _configSeq + 1UL;
    if (nextSeq == 0) nextSeq = 1UL;

    AppConfigSlot slot = {};
    slot.magic   = CFG_SLOT_MAGIC;
    slot.version = NVS_VERSION;
    slot.seq     = nextSeq;
    slot.blob    = blob;
    slot.slot_crc16 = _crc16(reinterpret_cast<const uint8_t*>(&slot),
                             offsetof(AppConfigSlot, slot_crc16));

    // Alternate slots so the previous valid copy stays intact while writing the new one.
    uint8_t target = 0;
    if (_backupSeeded) {
        target = (uint8_t)(1U - _activeSlot);
    } else if (_activeSlot == 0 && prefs.getBytesLength(KEY_CFG) > 0) {
        target = 1; // Keep existing KEY_CFG intact while seeding KEY_CFG_B first
    } else {
        target = 0;
    }

    if (prefs.putBytes(slotKeys[target], &slot, sizeof(slot)) != sizeof(slot)) {
        markSaveFailed();
        return false;
    }

    const bool wasErrorLogged = _saveErrorLogged;
    const uint8_t prevRetryAttempts = _saveRetryAttempts;
    _configSeq = nextSeq;
    _activeSlot = target;
    _savePending = false;
    _healPending = false;
    _saveErrorLogged = false;
    _saveRetryAttempts = 0;
    _lastLoadResult = ConfigLoadResult::OK;

    // Seed the alternate slot on first save (or after recovering from a damaged slot)
    // so two valid copies exist immediately without waiting for a second user edit.
    // Skip rewriting the mirror slot if it already holds an intact, identical v6 copy
    // (halves flash wear on single-slot heals and prevents infinite 30-min wear loops
    // on degraded/nearly-full NVS partitions).
    if (!_backupSeeded) {
        uint8_t mirror = (uint8_t)(1U - target);
        AppConfigSlot existingMirror = {};
        const bool mirrorMatches =
            (prefs.getBytes(slotKeys[mirror], &existingMirror, sizeof(existingMirror)) == sizeof(existingMirror) &&
             existingMirror.magic == CFG_SLOT_MAGIC &&
             existingMirror.version == NVS_VERSION &&
             existingMirror.seq != 0 &&
             existingMirror.slot_crc16 == _crc16(reinterpret_cast<const uint8_t*>(&existingMirror),
                                                 offsetof(AppConfigSlot, slot_crc16)) &&
             memcmp(&blob, &existingMirror.blob, sizeof(blob)) == 0);
        if (mirrorMatches ||
            prefs.putBytes(slotKeys[mirror], &slot, sizeof(slot)) == sizeof(slot)) {
            _backupSeeded = true;
        } else {
            // Primary write succeeded, so keep _savePending=false (do not block sched_tr),
            // but re-arm _healPending so Storage::update() retries seeding the mirror slot
            // with exponential backoff instead of leaving a single copy indefinitely.
            _healPending = true;
            _lastSaveRetryMs = millis();
            if (isRetry) {
                _saveRetryAttempts = (prevRetryAttempts < 255)
                    ? (uint8_t)(prevRetryAttempts + 1U) : 255;
            }
        }
    }

    if (isRetry && wasErrorLogged) {
        LOG_I(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_RECOVERED);
    } else {
        LOG_D(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_UPDATED, serialModeName(gState.mode));
    }
    return true;
}

void Storage::_seedSlotMetadata() {
    if (!_ready || isFactoryResetPending()) return;
    AppConfigBlob blobA = {}, blobB = {};
    uint32_t seqA = 0, seqB = 0;
    bool envA = false, envB = false;
    ConfigLoadResult errA = ConfigLoadResult::EMPTY, errB = ConfigLoadResult::EMPTY;
    const bool okA = _readConfigSlot(KEY_CFG,   blobA, seqA, envA, errA);
    const bool okB = _readConfigSlot(KEY_CFG_B, blobB, seqB, envB, errB);
    if (!okA && !okB) return;

    const uint8_t bestIdx = _pickPreferredSlot(okA, okB, envA, envB, seqA, seqB);
    const bool slotOk[2] = { okA, okB };
    const uint32_t slotSeq[2] = { seqA, seqB };
    _activeSlot = bestIdx;
    _configSeq = _maxValidSlotSeq(bestIdx, slotOk, slotSeq);
    _backupSeeded = false;
}

bool Storage::tryReopen() {
    if (_ready) return true;
    prefs.end();
    _ready = prefs.begin(NVS_NS, false);
    if (_ready) {
        LOG_D(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_READY);
        _seedSlotMetadata();
    }
    return _ready;
}

void Storage::update() {
    // Retry pending config saves and deferred trigger writes with exponential backoff.
    // Never persist sched_tr while a config save is still pending (_savePending).
    auto tryPendingSave = [&](uint32_t nowMs) -> bool {
        if ((!_savePending && !_healPending) ||
            (nowMs - _lastSaveRetryMs) < _retryBackoffMs(_saveRetryAttempts)) {
            return false;
        }
        _lastSaveRetryMs = nowMs;
        if (!_ready && !tryReopen()) {
            if (_saveRetryAttempts < 255) _saveRetryAttempts++;
            return false;
        }
        if (_saveInternal(true)) {
            return true;
        }
        if (_saveRetryAttempts < 255) _saveRetryAttempts++;
        return false;
    };

    auto tryPendingTriggers = [&](uint32_t nowMs, bool forceImmediate) {
        if (_savePending || !_triggersSavePending) return;
        if (!forceImmediate &&
            (nowMs - _lastTriggersRetryMs) < _retryBackoffMs(_triggersRetryAttempts)) {
            return;
        }
        _lastTriggersRetryMs = forceImmediate ? millis() : nowMs;
        if (!_ready && !tryReopen()) {
            if (_triggersRetryAttempts < 255) _triggersRetryAttempts++;
            return;
        }
        if (!_saveLastTriggersInternal(true) && _triggersRetryAttempts < 255) {
            _triggersRetryAttempts++;
        }
    };

    if (!_savePending && !_healPending && !_triggersSavePending) return;

    const uint32_t nowMs = millis();
    const bool saveJustSucceeded = tryPendingSave(nowMs);
    const uint32_t trigNowMs = saveJustSucceeded ? nowMs : millis();
    tryPendingTriggers(trigNowMs, saveJustSucceeded);
}

void Storage::flushPendingTriggers() {
    if (!_triggersSavePending || _savePending) return;
    if (!_ready && !tryReopen()) return;
    _saveLastTriggersInternal(true);
}

void Storage::_resetRamMetadata() {
    _savePending = false;
    _healPending = false;
    _saveErrorLogged = false;
    _saveRetryAttempts = 0;
    _triggersSavePending = false;
    _triggersSaveErrorLogged = false;
    _triggersRetryAttempts = 0;
    memset(_pendingTriggers, 0, sizeof(_pendingTriggers));
    memset(_pendingSuppressed, 0, sizeof(_pendingSuppressed));
    _configSeq = 0;
    _activeSlot = 0;
    _backupSeeded = false;
    _lastLoadResult = ConfigLoadResult::EMPTY;
}

// ─────────────────────────────────────────────────────────
bool Storage::clear(bool resetPendingRam) {
    if (!_ready && !tryReopen()) {
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_NS_FAIL);
        return false;
    }
    if (!prefs.clear()) {   // erases all keys in the namespace
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_CFG);
        return false;
    }
    if (resetPendingRam) {
        _resetRamMetadata();
    } else {
        _configSeq = 0;
        _activeSlot = 0;
        _backupSeeded = false;
        _lastLoadResult = ConfigLoadResult::EMPTY;
    }
    LOG_I(TXT_LOG_TAG_STORAGE, TXT_LOG_MEM_CLEARED);
    return true;
}

bool Storage::beginFactoryReset() {
    if (!_ready && !tryReopen()) {
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_NS_FAIL);
        return false;
    }
    if (prefs.putUChar(KEY_RST_PEND, RST_PENDING_ALL) != 1) {
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_CFG);
        return false;
    }
    return true;
}

bool Storage::isFactoryResetPending() {
    if (!_ready || !prefs.isKey(KEY_RST_PEND)) return false;
    return prefs.getUChar(KEY_RST_PEND, RST_PENDING_NONE) == RST_PENDING_ALL;
}

bool Storage::isHistoryWipePending() {
    if (!_ready || !prefs.isKey(KEY_RST_PEND)) return false;
    const uint8_t state = prefs.getUChar(KEY_RST_PEND, RST_PENDING_NONE);
    return (state == RST_PENDING_ALL || state == RST_PENDING_HIST);
}

bool Storage::clearDataKeysKeepHistoryWipe(bool resetPendingRam) {
    if (!_ready && !tryReopen()) {
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_NS_FAIL);
        return false;
    }
    static const char* const DATA_KEYS[] = {
        KEY_CFG, KEY_CFG_B, KEY_HBLOB, KEY_SCHED_TR, KEY_SCHED_SUP, KEY_RECV
    };
    bool ok = true;
    for (size_t i = 0; i < sizeof(DATA_KEYS) / sizeof(DATA_KEYS[0]); i++) {
        if (prefs.isKey(DATA_KEYS[i]) && !prefs.remove(DATA_KEYS[i])) {
            ok = false;
        }
    }
    if (!ok) {
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_CFG);
        return false;
    }
    if (prefs.putUChar(KEY_RST_PEND, RST_PENDING_HIST) != 1) {
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_CFG);
        return false;
    }
    if (resetPendingRam) {
        _resetRamMetadata();
    } else {
        _configSeq = 0;
        _activeSlot = 0;
        _backupSeeded = false;
        _lastLoadResult = ConfigLoadResult::EMPTY;
    }
    LOG_I(TXT_LOG_TAG_STORAGE, TXT_LOG_MEM_CLEARED);
    return true;
}

bool Storage::clearHistoryWipePending() {
    if (!_ready && !tryReopen()) {
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_NS_FAIL);
        return false;
    }
    if (!prefs.isKey(KEY_RST_PEND)) return true;
    if (!prefs.remove(KEY_RST_PEND)) {
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_HIST);
        return false;
    }
    return true;
}

// ─────────────────────────────────────────────────────────
bool Storage::loadHistoryCache(void* dest, size_t size, uint16_t& lineCount, uint32_t* outFileSize) {
    lineCount = 0;
    if (outFileSize) *outFileSize = 0;
    if (!_ready || isHistoryWipePending() || !dest || size == 0 || size > HIST_CACHE_MAX_BYTES) return false;

    const size_t expectedLen = sizeof(HistoryNvsHeader) + size + sizeof(uint16_t);
    const size_t storedLen = prefs.getBytesLength(KEY_HBLOB);
    if (storedLen == 0) return false;
    if (storedLen != expectedLen) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_HIST_INV);
        return false;
    }
    uint8_t buf[sizeof(HistoryNvsHeader) + HIST_CACHE_MAX_BYTES + sizeof(uint16_t)];
    size_t readBytes = prefs.getBytes(KEY_HBLOB, buf, expectedLen);
    if (readBytes != expectedLen) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_HIST_INV);
        return false;
    }

    HistoryNvsHeader hdr = {};
    memcpy(&hdr, buf, sizeof(hdr));
    if (hdr.version != NVS_VERSION || hdr.dataSize != size) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_HIST_INV);
        return false;
    }

    uint16_t storedCrc = 0;
    memcpy(&storedCrc, buf + sizeof(hdr) + size, sizeof(storedCrc));
    uint16_t calcCrc = _crc16(buf, sizeof(hdr) + size);
    if (storedCrc != calcCrc) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_CRC_FAIL, TXT_LOG_NVS_PART_HIST);
        return false;
    }

    memcpy(dest, buf + sizeof(hdr), size);
    lineCount = hdr.lineCount;
    if (outFileSize) *outFileSize = hdr.fileSize;
    return true;
}

void Storage::saveHistoryCache(const void* src, size_t size, uint16_t lineCount, uint32_t fileSize) {
    if (!_ready || isHistoryWipePending() || !src || size == 0 || size > HIST_CACHE_MAX_BYTES) return;

    const size_t totalLen = sizeof(HistoryNvsHeader) + size + sizeof(uint16_t);
    uint8_t buf[sizeof(HistoryNvsHeader) + HIST_CACHE_MAX_BYTES + sizeof(uint16_t)];
    HistoryNvsHeader hdr = {};
    hdr.version   = NVS_VERSION;
    hdr.lineCount = lineCount;
    hdr.fileSize  = fileSize;
    hdr.dataSize  = (uint16_t)size;

    memcpy(buf, &hdr, sizeof(hdr));
    memcpy(buf + sizeof(hdr), src, size);
    uint16_t crc = _crc16(buf, sizeof(hdr) + size);
    memcpy(buf + sizeof(hdr) + size, &crc, sizeof(crc));

    uint8_t existing[sizeof(HistoryNvsHeader) + HIST_CACHE_MAX_BYTES + sizeof(uint16_t)];
    if (prefs.getBytes(KEY_HBLOB, existing, sizeof(existing)) == totalLen &&
        memcmp(buf, existing, totalLen) == 0) {
        return;
    }

    if (prefs.putBytes(KEY_HBLOB, buf, totalLen) != totalLen) {
        LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_HIST);
    }
}

bool Storage::hasHistoryData() {
    // Fail closed whenever NVS is unavailable or an existing hblob fails validation
    // (corrupt CRC/size or NVS_VERSION upgrade), so History::begin() never destructively
    // formats LittleFS on a transient mount error when history may exist on flash.
    if (!_ready) return true;
    if (isHistoryWipePending()) return false;
    uint8_t buf[sizeof(HistoryNvsHeader) + HIST_CACHE_MAX_BYTES + sizeof(uint16_t)];
    const size_t storedLen = prefs.getBytesLength(KEY_HBLOB);
    if (storedLen == 0) return prefs.isKey(KEY_HBLOB);
    if (storedLen < sizeof(HistoryNvsHeader) + sizeof(uint16_t) || storedLen > sizeof(buf)) {
        return true;
    }
    size_t readBytes = prefs.getBytes(KEY_HBLOB, buf, sizeof(buf));
    if (readBytes != storedLen) return true;

    HistoryNvsHeader hdr = {};
    memcpy(&hdr, buf, sizeof(hdr));
    if (hdr.version != NVS_VERSION || hdr.dataSize > HIST_CACHE_MAX_BYTES) return true;
    size_t expectedLen = sizeof(HistoryNvsHeader) + hdr.dataSize + sizeof(uint16_t);
    if (readBytes != expectedLen) return true;

    uint16_t storedCrc = 0;
    memcpy(&storedCrc, buf + sizeof(hdr) + hdr.dataSize, sizeof(storedCrc));
    if (storedCrc != _crc16(buf, sizeof(hdr) + hdr.dataSize)) return true;

    return (hdr.lineCount > 0 || hdr.fileSize > 0);
}

// ─────────────────────────────────────────────────────────
bool Storage::loadLastTriggers(uint32_t* out, size_t count, uint32_t* suppressedOut) {
    if (!out || count != MAX_SLOTS_PER_MODE) return false;
    for (size_t i = 0; i < count; i++) out[i] = 0;
    if (suppressedOut) {
        for (size_t i = 0; i < count; i++) suppressedOut[i] = 0;
    }
    if (!_ready || isFactoryResetPending()) return false;

    auto readSlotBlob = [&](const char* key, uint32_t* dest) -> bool {
        SchedTriggersBlob blob = {};
        const size_t storedLen = prefs.getBytesLength(key);
        if (storedLen == 0) return false;
        if (storedLen != sizeof(blob)) {
            LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_TRIG_CORRUPT);
            return false;
        }
        size_t readBytes = prefs.getBytes(key, &blob, sizeof(blob));
        if (readBytes != sizeof(blob) || blob.version != NVS_VERSION ||
            blob.count != MAX_SLOTS_PER_MODE) {
            LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_TRIG_CORRUPT);
            return false;
        }

        uint16_t expectedCrc = _crc16(reinterpret_cast<const uint8_t*>(&blob),
                                      offsetof(SchedTriggersBlob, crc16));
        if (blob.crc16 != expectedCrc) {
            LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_CRC_FAIL, TXT_LOG_NVS_PART_TRIG);
            return false;
        }

        for (size_t i = 0; i < count; i++) {
            dest[i] = blob.ts[i];
        }
        return true;
    };

    const bool trOk = readSlotBlob(KEY_SCHED_TR, out);
    if (suppressedOut) {
        readSlotBlob(KEY_SCHED_SUP, suppressedOut);
    }
    return trOk;
}

void Storage::saveLastTriggers(const uint32_t* in, size_t count, const uint32_t* suppressedIn) {
    if (!in || count != MAX_SLOTS_PER_MODE) return;
    for (size_t i = 0; i < count; i++) {
        _pendingTriggers[i] = in[i];
        _pendingSuppressed[i] = suppressedIn ? suppressedIn[i] : 0UL;
    }
    _triggersRetryAttempts = 0;
    _triggersSaveErrorLogged = false;
    _saveLastTriggersInternal(false);
}

bool Storage::_saveLastTriggersInternal(bool isRetry) {
    if (_savePending) {
        // Defer persisting sched_tr until pending config commits to flash so
        // flash never pairs new trigger guards with stale mode/setup_done.
        _triggersSavePending = true;
        _lastTriggersRetryMs = millis();
        return false;
    }
    if (!_ready) {
        _triggersSavePending = true;
        _lastTriggersRetryMs = millis();
        if (!_triggersSaveErrorLogged) {
            LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_TRIG);
            _triggersSaveErrorLogged = true;
        }
        return false;
    }
    if (isFactoryResetPending() && !clearDataKeysKeepHistoryWipe(false)) {
        _triggersSavePending = true;
        _lastTriggersRetryMs = millis();
        if (!_triggersSaveErrorLogged) {
            LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_TRIG);
            _triggersSaveErrorLogged = true;
        }
        return false;
    }

    auto writeSlotBlob = [&](const char* key, const uint32_t* src) -> bool {
        SchedTriggersBlob blob = {};
        blob.version = NVS_VERSION;
        blob.count   = MAX_SLOTS_PER_MODE;
        for (size_t i = 0; i < MAX_SLOTS_PER_MODE; i++) {
            blob.ts[i] = src[i];
        }
        blob.crc16 = _crc16(reinterpret_cast<const uint8_t*>(&blob),
                            offsetof(SchedTriggersBlob, crc16));

        SchedTriggersBlob current = {};
        if (prefs.getBytes(key, &current, sizeof(current)) == sizeof(current) &&
            memcmp(&blob, &current, sizeof(blob)) == 0) {
            return true;
        }
        return prefs.putBytes(key, &blob, sizeof(blob)) == sizeof(blob);
    };

    bool ok = writeSlotBlob(KEY_SCHED_TR, _pendingTriggers);
    if (ok) {
        bool anySup = false;
        for (size_t i = 0; i < MAX_SLOTS_PER_MODE; i++) {
            if (_pendingSuppressed[i] != 0) { anySup = true; break; }
        }
        // Persist KEY_SCHED_SUP only when non-zero; remove it when cleared to reclaim NVS space
        // and allow clearing even on a full/fragmented NVS partition.
        if (anySup) {
            ok = writeSlotBlob(KEY_SCHED_SUP, _pendingSuppressed);
        } else if (prefs.isKey(KEY_SCHED_SUP)) {
            ok = prefs.remove(KEY_SCHED_SUP);
        }
    }

    if (!ok) {
        _triggersSavePending = true;
        _lastTriggersRetryMs = millis();
        if (!_triggersSaveErrorLogged) {
            LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_TRIG);
            _triggersSaveErrorLogged = true;
        }
        return false;
    }

    if (isRetry && _triggersSaveErrorLogged) {
        LOG_I(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_RECOVERED);
    }
    _triggersSavePending = false;
    _triggersSaveErrorLogged = false;
    _triggersRetryAttempts = 0;
    return true;
}

// ─────────────────────────────────────────────────────────
bool Storage::loadRecoveryState(RecoveryState& rs) {
    static_assert(sizeof(RecoveryState) == 36, "RecoveryState must be 36 bytes");
    static_assert(offsetof(RecoveryState, crc16) == 34,
                  "RecoveryState must have no padding before crc16");
    if (!_ready || isFactoryResetPending()) return false;
    RecoveryState tmp = {};
    const size_t storedLen = prefs.getBytesLength(KEY_RECV);
    if (storedLen == 0) return false;
    if (storedLen != sizeof(tmp)) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_RECV_CORRUPT, TXT_NVS_RSN_SIZE);
        return false;
    }
    size_t readBytes = prefs.getBytes(KEY_RECV, &tmp, sizeof(tmp));
    if (readBytes != sizeof(tmp)) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_RECV_CORRUPT, TXT_NVS_RSN_SIZE);
        return false;
    }
    if (tmp.version != NVS_VERSION) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_RECV_CORRUPT, TXT_NVS_RSN_VER);
        return false;
    }
    const uint8_t* raw = reinterpret_cast<const uint8_t*>(&tmp);
    if (raw[offsetof(RecoveryState, active)] > 1) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_RECV_CORRUPT, TXT_NVS_RSN_BOOL);
        return false;
    }
    uint16_t expectedCrc = _crc16(raw, offsetof(RecoveryState, crc16));
    if (tmp.crc16 != expectedCrc) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_CRC_FAIL, TXT_LOG_NVS_PART_RECV);
        return false;
    }
    rs = tmp;
    return true;
}

bool Storage::saveRecoveryState(const RecoveryState& rs, bool quietError) {
    if (!_ready) return false;
    if (isFactoryResetPending() && !clearDataKeysKeepHistoryWipe(false)) {
        if (!quietError) {
            LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_RECV);
        }
        return false;
    }
    RecoveryState copy;
    memset(&copy, 0, sizeof(RecoveryState));
    copy = rs;
    copy.version = NVS_VERSION;
    copy.crc16 = _crc16(reinterpret_cast<const uint8_t*>(&copy),
                        offsetof(RecoveryState, crc16));
    
    RecoveryState current = {};
    if (prefs.getBytes(KEY_RECV, &current, sizeof(current)) != sizeof(current) ||
        memcmp(&copy, &current, sizeof(copy)) != 0) {
        if (prefs.putBytes(KEY_RECV, &copy, sizeof(copy)) != sizeof(copy)) {
            // On full/fragmented NVS, overwriting KEY_RECV can fail while in-place key
            // erasure still succeeds and prevents stale active recovery across reboot.
            if (!copy.active && prefs.isKey(KEY_RECV) && prefs.remove(KEY_RECV)) {
                return true;
            }
            if (!quietError) {
                LOG_E(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_WRITE_FAIL, TXT_LOG_NVS_PART_RECV);
            }
            return false;
        }
    }
    return true;
}

// ─────────────────────────────────────────────────────────
void Storage::exportConfigHex(char* hexOut, size_t maxLen) {
    if (!hexOut || maxLen == 0) return;
    if (maxLen < sizeof(AppConfigBlob) * 2 + 1) {
        hexOut[0] = '\0';
        return;
    }

    AppConfigBlob blob = {};
    _stateToBlob(blob);

    // Convert to hex string
    const uint8_t* ptr = reinterpret_cast<const uint8_t*>(&blob);
    static const char hexChars[] = "0123456789ABCDEF";
    for (size_t i = 0; i < sizeof(AppConfigBlob); i++) {
        hexOut[i * 2]     = hexChars[ptr[i] >> 4];
        hexOut[i * 2 + 1] = hexChars[ptr[i] & 0x0F];
    }
    hexOut[sizeof(AppConfigBlob) * 2] = '\0';
}

// ─────────────────────────────────────────────────────────
bool Storage::importConfigHex(const char* hexIn, uint32_t (*resolveLocalDayFn)()) {
    if (!hexIn) return false;
    if (gState.watering.active) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_ACTIVE);
        return false;
    }

    size_t len = strlen(hexIn);
    if (len != sizeof(AppConfigBlob) * 2) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_INV_LEN,
              (unsigned)len, (unsigned)(sizeof(AppConfigBlob) * 2));
        return false;
    }

    AppConfigBlob blob = {};
    uint8_t* ptr = reinterpret_cast<uint8_t*>(&blob);
    for (size_t i = 0; i < sizeof(AppConfigBlob); i++) {
        const int hi = _hexNibble(hexIn[i * 2]);
        const int lo = _hexNibble(hexIn[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_BAD_HEX,
                  (unsigned)((hi < 0) ? (i * 2) : (i * 2 + 1)));
            return false;
        }
        ptr[i] = (uint8_t)((hi << 4) | lo);
    }

    if (blob.version != NVS_VERSION) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_INV_VER,
              (unsigned)blob.version, (unsigned)NVS_VERSION);
        return false;
    }

    if (!_blobHasValidBooleans(blob)) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_BAD_BOOL);
        return false;
    }

    uint16_t expectedCrc = _crc16(reinterpret_cast<const uint8_t*>(&blob),
                                  offsetof(AppConfigBlob, crc16));
    if (blob.crc16 != expectedCrc) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_CRC_FAIL, TXT_LOG_NVS_PART_IMP);
        return false;
    }

    if (!_validateImportBlob(blob)) {
        return false;
    }

    const AppState previousState = gState;
    const uint8_t customMode = (uint8_t)AppMode::PERSONALIZADO;
    const ModeSchedule previousCustomSchedule = MODE_SCHEDULES[customMode];

    if (!_blobToState(blob)) {
        return false;
    }

    if (gState.rtc_valid && gState.suspended && gState.suspended_until > 0 &&
        gState.now.unix >= gState.suspended_until) {
        gState.suspended = false;
        gState.suspended_until = 0;
        LOG_I(TXT_LOG_TAG_SCHEDULE, TXT_LOG_SUSP_EXP_CLR);
    }

    // Pre-anchor custom_ref_day before persisting cfg so PERSONALIZADO imports with
    // unset custom_ref_day commit in a single NVS config save ahead of sched_tr.
    if (resolveLocalDayFn && gState.setup_done &&
        gState.mode == AppMode::PERSONALIZADO &&
        gState.custom_ref_day == CUSTOM_REF_DAY_UNSET && gState.rtc_valid) {
        const ModeSchedule& cs = MODE_SCHEDULES[customMode];
        if (cs.day_pattern == DayPattern::EVERY_X_DAYS && cs.slot_count > 0) {
            const uint32_t anchorDay = resolveLocalDayFn();
            if (anchorDay <= CUSTOM_REF_DAY_MAX) {
                gState.custom_ref_day = anchorDay;
            }
        }
    }

    const bool prevSavePending = _savePending;
    const bool prevHealPending = _healPending;
    const bool prevSaveErrLogged = _saveErrorLogged;
    const uint8_t prevSaveRetries = _saveRetryAttempts;
    const uint32_t prevLastSaveRetryMs = _lastSaveRetryMs;
    if (!_ready) {
        tryReopen();
    }
    if (!save()) {
        gState = previousState;
        MODE_SCHEDULES[customMode] = previousCustomSchedule;
        _savePending = prevSavePending;
        _healPending = prevHealPending;
        _saveErrorLogged = prevSaveErrLogged;
        _saveRetryAttempts = prevSaveRetries;
        _lastSaveRetryMs = prevLastSaveRetryMs;
        return false;
    }

    LOG_I(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_OK, serialModeName(gState.mode));
    return true;
}

// ─────────────────────────────────────────────────────────
bool Storage::saveZoneName(uint8_t zoneIdx, const char* newName) {
    if (zoneIdx >= NUM_ZONES || !newName) return false;
    if (_lastLoadResult == ConfigLoadResult::NOT_READY) return false;
    if (validateZoneName(newName) != ZoneNameError::OK) return false;
    if (findDuplicateZoneName(newName, (int8_t)zoneIdx) >= 0) return false;

    char previousName[ZONE_NAME_BUF_SIZE];
    memcpy(previousName, gState.zones[zoneIdx].name, sizeof(previousName));

    memset(gState.zones[zoneIdx].name, 0, sizeof(gState.zones[zoneIdx].name));
    strncpy(gState.zones[zoneIdx].name, newName, ZONE_NAME_MAX_LEN);
    gState.zones[zoneIdx].name[ZONE_NAME_MAX_LEN] = '\0';

    const bool prevSavePending = _savePending;
    const bool prevHealPending = _healPending;
    const bool prevSaveErrLogged = _saveErrorLogged;
    const uint8_t prevSaveRetries = _saveRetryAttempts;
    const uint32_t prevLastSaveRetryMs = _lastSaveRetryMs;
    if (!_ready) {
        tryReopen();
    }
    if (!save()) {
        memcpy(gState.zones[zoneIdx].name, previousName, sizeof(previousName));
        _savePending = prevSavePending;
        _healPending = prevHealPending;
        _saveErrorLogged = prevSaveErrLogged;
        _saveRetryAttempts = prevSaveRetries;
        _lastSaveRetryMs = prevLastSaveRetryMs;
        return false;
    }
    return true;
}


// ─────────────────────────────────────────────────────────
void Storage::_stateToBlob(AppConfigBlob& blob) {
    memset(&blob, 0, sizeof(blob));
    blob.version              = NVS_VERSION;
    blob.mode                 = (uint8_t)gState.mode;
    blob.backlight_timeout_ms = gState.backlight_timeout_ms;
    blob.suspended_until      = gState.suspended_until;
    blob.custom_ref_day       = gState.custom_ref_day;
    blob.auto_dst             = gState.auto_dst;
    blob.setup_done           = gState.setup_done;

    for (int i = 0; i < NUM_ZONES; i++) {
        const bool en = gState.zones[i].enabled && (gState.zones[i].duration_min > 0);
        blob.zones[i].enabled      = en;
        blob.zones[i].duration_min = en ? gState.zones[i].duration_min : 0;
        strncpy(blob.zone_names[i], gState.zones[i].name, ZONE_NAME_MAX_LEN);
        blob.zone_names[i][ZONE_NAME_MAX_LEN] = '\0';
    }

    const ModeSchedule& cs = MODE_SCHEDULES[(uint8_t)AppMode::PERSONALIZADO];
    blob.custom_interval_days = cs.interval_days;
    blob.custom_slot_count    = cs.slot_count;
    for (int i = 0; i < MAX_SLOTS_PER_MODE; i++) {
        blob.custom_slots[i].hour   = cs.slots[i].hour;
        blob.custom_slots[i].minute = cs.slots[i].minute;
    }

    blob.crc16 = _crc16(reinterpret_cast<const uint8_t*>(&blob),
                        offsetof(AppConfigBlob, crc16));
}

bool Storage::_blobToState(const AppConfigBlob& blob) {
    if (blob.mode >= (uint8_t)AppMode::_COUNT) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_INV_MODE, (unsigned)blob.mode);
        return false;
    }
    if (!_validateBlobZoneNames(blob, false)) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_ZONE_NAME_INV);
        return false;
    }

    const uint8_t customMode = (uint8_t)AppMode::PERSONALIZADO;

    // Validate custom schedule overlap in stack-light temporaries before mutating gState
    // (avoids keeping a second full AppState copy on ESP32's 8 KB loopTask stack).
    uint8_t zoneDur[NUM_ZONES];
    bool zoneEn[NUM_ZONES];
    for (int i = 0; i < NUM_ZONES; i++) {
        zoneEn[i] = !!blob.zones[i].enabled;
        if (blob.zones[i].duration_min <= ZONE_MAX_DUR_MIN) {
            zoneDur[i] = blob.zones[i].duration_min;
        } else {
            LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_ZONE_DUR_INV,
                  i + 1, (unsigned)blob.zones[i].duration_min, (unsigned)ZONE_MAX_DUR_MIN);
            zoneDur[i] = 0;
            zoneEn[i] = false;
        }
        if (zoneDur[i] == 0) zoneEn[i] = false;
        if (!zoneEn[i]) zoneDur[i] = 0;
    }
    const uint16_t minSpacing = computeMinCustomSpacing(zoneDur, zoneEn);

    ModeSchedule candCs = MODE_SCHEDULES[customMode];
    candCs.interval_days = blob.custom_interval_days;
    if (candCs.interval_days == 0 || candCs.interval_days > CUSTOM_INTERVAL_MAX_DAYS) candCs.interval_days = 1;
    candCs.slot_count = blob.custom_slot_count;
    if (candCs.slot_count == 0 || candCs.slot_count > MAX_SLOTS_PER_MODE) candCs.slot_count = 1;
    for (int i = 0; i < MAX_SLOTS_PER_MODE; i++) {
        if (i < candCs.slot_count) {
            candCs.slots[i].hour = (blob.custom_slots[i].hour > 23) ? 0 : blob.custom_slots[i].hour;
            candCs.slots[i].minute = (blob.custom_slots[i].minute > 59) ? 0 : blob.custom_slots[i].minute;
        } else {
            candCs.slots[i].hour = 0;
            candCs.slots[i].minute = 0;
        }
    }
    sortCustomSlots(candCs);

    if (hasCustomSlotOverlap(candCs, minSpacing)) {
        if ((AppMode)blob.mode == AppMode::PERSONALIZADO) {
            LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_OVERLAP);
            return false;
        }
        respaceCustomSlots(candCs);
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_CUSTOM_RESPACED);
    }

    gState.mode = (AppMode)blob.mode;
    if (blob.backlight_timeout_ms != BACKLIGHT_TIMEOUT_NEVER &&
        (blob.backlight_timeout_ms < BACKLIGHT_TIMEOUT_MIN_MS ||
         blob.backlight_timeout_ms > BACKLIGHT_TIMEOUT_MAX_MS)) {
        gState.backlight_timeout_ms = BACKLIGHT_TIMEOUT_DEFAULT_MS; // Fallback para 2 minutos
    } else {
        gState.backlight_timeout_ms = blob.backlight_timeout_ms;
    }
    if (blob.suspended_until > UNIX_MAX_VALID) {
        gState.suspended_until = UNIX_MAX_VALID;
    } else if (blob.suspended_until < UNIX_MIN_VALID) {
        gState.suspended_until = 0;
    } else {
        gState.suspended_until = blob.suspended_until;
    }
    gState.custom_ref_day = (blob.custom_ref_day != CUSTOM_REF_DAY_UNSET && blob.custom_ref_day > CUSTOM_REF_DAY_MAX)
                            ? CUSTOM_REF_DAY_UNSET : blob.custom_ref_day;
    gState.auto_dst = !!blob.auto_dst;
    gState.setup_done = !!blob.setup_done;
    if (gState.mode == AppMode::DESATIVADO) {
        gState.suspended = false;
        gState.suspended_until = 0;
    } else {
        gState.suspended = (gState.suspended_until > 0);
    }
    for (int i = 0; i < NUM_ZONES; i++) {
        gState.zones[i].enabled = zoneEn[i];
        gState.zones[i].duration_min = zoneDur[i];
        memset(gState.zones[i].name, 0, sizeof(gState.zones[i].name));
        strncpy(gState.zones[i].name, blob.zone_names[i], ZONE_NAME_MAX_LEN);
        gState.zones[i].name[ZONE_NAME_MAX_LEN] = '\0';
    }
    MODE_SCHEDULES[customMode] = candCs;

    return true;
}
