#pragma once
#include <Arduino.h>
#include "config.h"

class Terminal {
public:
    Terminal();
    void begin();
    void update(); // Processamento não bloqueante a cada iteração do loop

    friend void terminalAwareLog(const char* msg);
private:
    UNIT_TEST_FRIEND
    char _buffer[256] = {};
    uint16_t _bufLen = 0;
    uint16_t _cursorPos = 0;
    bool _pendingClearHistory = false;
    bool _pendingClearForce = false;
    uint32_t _pendingClearAtMs = 0;
    char _ansi_buf[8] = {};

    bool _in_ansi = false;
    bool _ansi_overflow = false;
    uint8_t _ansi_bytes = 0;
    uint32_t _ansiStartMs = 0;
    bool _ignore_rest = false;
    bool _hadUnsupportedChar = false;
    bool _cmdHadUnsupportedChar = false;
    bool _tailDirty = false;
    char _last_c = 0;

    // Command table (dispatch + help generation)
    struct CmdEntry {
        const char* name;                        // command string (case-insensitive match)
        void (Terminal::*handler)(char* args);    // unified handler
        const char* help;                        // help line (nullptr = alias, skip in help)
        const char* helpExtra;                   // optional second help line (e.g. example)
        bool        acceptsArgs;                 // false => reject non-empty args in _processCommand
    };
    static const CmdEntry CMD_TABLE[];
    static const uint8_t  CMD_COUNT;

    // Command processing and dispatch
    void _processCommand(char* cmd);

    // Command handlers (unified signature for table dispatch)
    void _cmdHelp(char* args);
    void _cmdStatus(char* args);
    void _cmdSetTime(char* args);
    void _cmdSetZoneName(char* args);
    void _cmdExportConfig(char* args);
    void _cmdImportConfig(char* args);
    void _cmdExportHistory(char* args);
    void _cmdClearHistory(char* args);
    void _cmdReboot(char* args);
    void _cmdI2cScan(char* args);
    void _cmdStop(char* args);

    // Status section printers
    void _printStatusClock() const;
    void _printStatusSchedule() const;
    void _printStatusHealth() const;
    void _printStatusZones() const;
    void _printStatusWatering() const;

    // Input state machine helpers
    void _resetAnsi();
    void _resetPendingClear();
    void _drainInput();
    bool _feedAnsi(char c);
    void _handleAnsiSequence();
    bool _handleLineEnd(char c, bool* outDispatched = nullptr);
    bool _handleControlChar(char c);
    void _insertChar(char c);

    // Line-editor primitives
    void _moveCursorToStart();
    void _moveCursorToEnd();
    void _redrawTail();
    void _flushTail();
    void _deleteCharAtCursor();
    void _backspaceAtCursor();
    void _clearLine();
};

extern Terminal terminal;
