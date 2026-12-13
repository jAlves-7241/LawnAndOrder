#pragma once
#include <Arduino.h>
#include <FS.h>
#include "AppState.h"   // WaterTrigger, HistoryEntry, NUM_ZONES
#include "config.h"

const size_t LINE_BUF = 128;
const size_t HIST_CANON_BUF = 40; // max canonical CSV line: "YYYY-MM-DDTHH:MM,M,255,255,255,255\0" (35 B)

// ─────────────────────────────────────────────────────────
// History
//
// Appends one CSV line per completed watering cycle to LittleFS.
// TEST cycles are never recorded (filtered by WaterTrigger::TEST).
//
// CSV format:
//   YYYY-MM-DDTHH:MM,<trigger>,dur_z0,dur_z1,dur_z2,dur_z3
//
//   trigger : A (auto) | M (manual/general) | C (custom)
//
// Example:
//   2026-04-26T18:02,M,15,15,10,0
// ─────────────────────────────────────────────────────────

class History {
public:
    bool    begin(bool formatOnFail = true);
    void    record(const HistoryEntry& entry, bool requireLiveRtc = true);
    uint8_t readLast(uint8_t count, HistoryEntry out[]) const;
    bool     clear(bool forceFormat = false, bool persistNvs = true, bool* outWiped = nullptr);
    bool     isReady() const;
    bool     hasFileData() const;
    uint16_t entryCount() const;
    uint32_t revision() const { return _revision; }

    void    update();
    void    flushDeferredBeforeReboot();

    // Serial export
    bool     startExport(bool announce = false);
    bool     isExporting() const;
    bool     isRotating() const;
    uint16_t exportSent() const;

private:
    UNIT_TEST_FRIEND
    bool     _ready = false;
    uint16_t _lineCount = 0;   // cached line count - avoids re-reading file on every record()
    uint32_t _lastMountRetryMs = 0;
    uint8_t  _mountRetryAttempts = 0;
    uint32_t _lastRotFailMs = 0;
    uint8_t  _rotFailAttempts = 0;
    uint32_t _revision = 0;

    enum class RotState { IDLE, COPYING, FINISHING };
    RotState _rotState = RotState::IDLE;

    File _rotSrc;
    File _rotDst;
    uint16_t _rotDiscard = 0;
    uint16_t _rotSkipped = 0;
    uint16_t _rotCopied = 0;
    uint16_t _rotCorruptLines = 0;
    uint32_t _rotExpectedBytes = 0;

    char _rotLineBuf[LINE_BUF] = {};
    size_t _rotLinePos = 0;
    bool _rotWriteErr = false;
    bool _rotLineOverflow = false;
    bool _rotPendingInFile = false;
    bool _rotHadPriorPending = false;
    char _rotPendingLine[LINE_BUF] = {};

    // Cache for UI display
    HistoryEntry _cache[HISTORY_DISPLAY] = {};
    uint8_t      _cacheCount = 0;

    HistoryEntry _deferredQueue[4] = {};
    bool         _deferredRequireRtc[4] = { true, true, true, true };
    uint8_t      _defHead = 0;
    uint8_t      _defTail = 0;

    // ── Export via Serial (async) ──
    enum class ExportState : uint8_t { IDLE, SENDING, FOOTER };
    ExportState _exportState = ExportState::IDLE;
    File        _exportFile;
    uint16_t    _exportSent = 0;
    uint32_t    _exportLastProgressMs = 0;
    char        _exportLineBuf[LINE_BUF] = {};
    size_t      _exportLinePos = 0;
    char        _exportChunk[64] = {};
    uint8_t     _exportChunkLen = 0;
    uint8_t     _exportChunkPos = 0;
    bool        _exportReadErr = false;
    bool        _exportLineOverflow = false;

    static uint32_t _remountBackoffMs(uint8_t attempts);
    static void _entryToLine(const HistoryEntry& e, char* buf, size_t len);
    static bool _lineToEntry(const char* line, HistoryEntry& out);
    static char* _trimLineBuffer(char* buf, size_t& pos);
    static bool _writeCsvLine(File& f, const char* line);
    bool        _appendLineToFile(const char* path, const char* line, uint32_t* outNewSize = nullptr) const;
    bool        _appendCsvLine(const char* line, uint32_t* outNewSize = nullptr) const;
    bool        _appendPendingLine(const char* line) const;
    static void _scanPendingFile(File& pf, char pendLines[][HIST_CANON_BUF], uint8_t& pendCount,
                                 char prevValidPend[HIST_CANON_BUF], char lastValidPend[HIST_CANON_BUF],
                                 uint16_t& totalValidPend, bool& outReadErr);
    uint16_t    _resolvePendingSkip(File& pf, char pendLines[][HIST_CANON_BUF], uint8_t pendCount,
                                    const char prevValidPend[HIST_CANON_BUF],
                                    const char lastValidPend[HIST_CANON_BUF],
                                    uint16_t totalValidPend, uint8_t keepLastCount,
                                    uint16_t maxSkipCap, bool& outAllPresent,
                                    bool& outReadErr) const;
    bool        _replayPendingToHistory(File& pf, int* outReplayed = nullptr,
                                        bool* outAlreadyPresent = nullptr,
                                        uint8_t keepLastCount = 0) const;
    void        _mergePendingIntoRotation(uint16_t& pendingWritten);
    void        _closeRotationFiles();
    void        _resetExportState(bool resumeLogs);
    void        _clearRamCache(bool bumpRevision);
    bool        _formatAndRemount(bool persistNvs, bool* outWiped, bool resetCacheOnFail);
    bool        _handlePendingWipeOnBoot();
    bool        _mountLittleFs(bool formatOnFail);
    void        _loadOrRebuildIndex();
    void        _stepRotationCopy();
    void        _stepRotationFinish();
    void        _stepExportSend();
    void        _stepExportFooter();
    bool        _processRotLine();
    bool        _emitExportLine();
    uint8_t     _readTailLines(char out[][HIST_CANON_BUF], uint8_t maxLines) const;
    bool        _rebuildIndexFromDisk(bool persistNvs);
    uint32_t    _fileSize(const char* path) const;
    uint32_t    _currentFileSize() const;
    void        _pushCache(const HistoryEntry& entry);
    void        _recordNow(const HistoryEntry& entry);
    void        _drainOneDeferred();
    void        _rotateAndAppend(const char* newLine);
    void        _populateCache(bool* outReadErr = nullptr);
};

extern History history;
