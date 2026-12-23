#pragma once
#include <Arduino.h>
#include "config.h"
#include "AppState.h"   // WaterTrigger, HistoryEntry
#include "History.h"

// ─────────────────────────────────────────────────────────
// WateringController
// ─────────────────────────────────────────────────────────

class WateringController {
public:
    enum class Phase : uint8_t {
        IDLE = 0,
        RELAY_DEADTIME,
        WATERING,
        INTER_ZONE_WAIT
    };

    WateringController();

    void begin();

    bool startGeneral(WaterTrigger trigger = WaterTrigger::MANUAL);
    bool startCustom(const bool zones[NUM_ZONES], uint8_t dur_min);
    bool startTest(int8_t zone_idx);
    void stop();
    void deenergizeRelays();
    void checkpointBeforeReboot();
    void flushPendingRecoveryClear();
    void update();

    Phase        phase()                           const { return _phase; }
    bool         isActive()                        const { return _phase != Phase::IDLE; }
    uint8_t      currentZone()                     const { return _zoneIdx; }
    WaterTrigger activeTrigger()                   const { return _runTrigger; }
    bool         hasPendingRecoveryClear()         const { return _recoveryClearPending; }
    bool         hasPersistentRecoveryClearError() const { return _recoveryClearPending && _recoveryClearRetries > 0; }
    bool         willResumeAfterReboot();

private:
    UNIT_TEST_FRIEND
    struct QueueEntry {
        uint8_t  zone_idx;
        uint32_t duration_ms;
    };

    QueueEntry _queue[NUM_ZONES];
    uint8_t    _queueLen;
    uint8_t    _queuePos;

    Phase    _phase;
    bool     _cycleStartValid;
    bool     _recoveryClearPending;
    bool     _recoverySaveDirty;
    uint8_t  _recoveryClearRetries;
    uint8_t  _recoveryRetryCount;
    uint8_t  _zoneIdx;
    uint32_t _zoneStartMs;
    uint32_t _zoneDurationMs;
    uint32_t _waitStartMs;
    uint32_t _relayWaitStartMs;
    uint32_t _lastPinRefreshMs;
    uint32_t _lastRecoveryClearRetryMs;
    uint32_t _lastRecoverySaveFailMs;

    // ── History tracking ──────────────────────────────────
    WaterTrigger _runTrigger;              // trigger type of current cycle
    SystemTime   _cycleStart;             // gState.now snapshot at cycle start
    uint8_t      _zoneDurMin[NUM_ZONES];  // actual minutes per zone (0 = not run)
    uint8_t      _checkpointedMin;        // minutes persisted mid-zone on current segment

    static uint32_t _clearRetryBackoffMs(uint8_t attempts);
    bool _activeOwnsRecovery() const {
        return isActive() && _runTrigger != WaterTrigger::TEST && _cycleStartValid;
    }
    void _activateQueue(const QueueEntry* candidate, uint8_t candidateLen,
                        WaterTrigger trigger);
    bool _buildQueue(const bool zones[NUM_ZONES], uint32_t dur_ms,
                     WaterTrigger trigger);
    void _tryRecoverInterruptedCycle();
    void _stepInterZoneWait(uint32_t nowMs);
    void _stepRelayDeadTime(uint32_t nowMs);
    void _stepActiveZone(uint32_t nowMs);
    void _completeActiveZone(uint32_t effectiveDurationMs, bool capExceeded);
    uint32_t _maxZoneMs() const;
    uint32_t _effectiveZoneDurationMs() const;
    void _startNextZone();
    void _finishCycle();     // record to history and notify scheduler
    void _activateRelay();
    void _deactivateAll();
    void _syncState();
    bool _saveRecoveryState(bool active, bool quietError = false);
    bool _clearRecoveryState(bool isRetry = false);

    static const uint8_t _relayPins[NUM_ZONES];
};

extern WateringController wateringCtrl;
