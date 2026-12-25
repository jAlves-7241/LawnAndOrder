#include "i18n_serial.h"
#include "Terminal.h"
#include "AppState.h"
#include "History.h"
#include "RTClock.h"
#include "Scheduler.h"
#include "Storage.h"
#include "UI.h"
#include "WateringController.h"
#include <esp_task_wdt.h>
#include "log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <Wire.h>

Terminal terminal;
extern UI ui;

// ─────────────────────────────────────────────────────────
// Command Table
// ─────────────────────────────────────────────────────────
// Each entry binds a command name to its handler and its
// help-text string.  _processCommand() loops through this
// table instead of an if/else chain; _cmdHelp() iterates
// the same table to print the help menu, guaranteeing they
// can never get out of sync.
// ─────────────────────────────────────────────────────────

const Terminal::CmdEntry Terminal::CMD_TABLE[] = {
    { "help",           &Terminal::_cmdHelp,          TXT_TERM_HELP_1,  nullptr,            false },
    { "?",              &Terminal::_cmdHelp,          nullptr,          nullptr,            false },
    { "status",         &Terminal::_cmdStatus,        TXT_TERM_HELP_2,  nullptr,            false },
    { "set_time",       &Terminal::_cmdSetTime,       TXT_TERM_HELP_3,  TXT_TERM_HELP_3_EX,  true },
    { "set_zone_name",  &Terminal::_cmdSetZoneName,   TXT_TERM_HELP_11, TXT_TERM_HELP_11_EX, true },
    { "export_config",  &Terminal::_cmdExportConfig,  TXT_TERM_HELP_4,  nullptr,            false },
    { "import_config",  &Terminal::_cmdImportConfig,  TXT_TERM_HELP_5,  nullptr,             true },
    { "export_history", &Terminal::_cmdExportHistory, TXT_TERM_HELP_6,  nullptr,            false },
    { "clear_history",  &Terminal::_cmdClearHistory,  TXT_TERM_HELP_7,  nullptr,             true },
    { "reboot",         &Terminal::_cmdReboot,        TXT_TERM_HELP_8,  nullptr,            false },
    { "i2c_scan",       &Terminal::_cmdI2cScan,       TXT_TERM_HELP_9,  nullptr,            false },
    { "stop",           &Terminal::_cmdStop,          TXT_TERM_HELP_10, nullptr,            false },
};

const uint8_t Terminal::CMD_COUNT = sizeof(Terminal::CMD_TABLE) / sizeof(Terminal::CMD_TABLE[0]);

// ─────────────────────────────────────────────────────────
// Terminal-aware logging
// ─────────────────────────────────────────────────────────
// Prints a log message on its own line, preserving any
// partial user input and the pending confirmation prompt.
// Uses ANSI escapes to clear and redraw cleanly.
// ─────────────────────────────────────────────────────────

void terminalAwareLog(const char* msg) {
    if (terminal._bufLen > 0 || terminal._pendingClearHistory) {
        // Apagar a linha parcial do utilizador (CR + clear-to-EOL)
        Serial.print("\r\033[K");
        // Imprimir o log na sua própria linha com espaço a seguir
        Serial.println(msg);
        Serial.println();

        // Redesenhar o prompt se aplicável
        if (terminal._pendingClearHistory) {
            Serial.print(TXT_TERM_WIPE_CONFIRM);
            Serial.print(" ");
        }

        // Re-ecoar o input parcial para o utilizador continuar a escrever
        if (terminal._bufLen > 0) {
            Serial.write((const uint8_t*)terminal._buffer, terminal._bufLen);
        }
        // Restaurar a posição visual do cursor
        int back = terminal._bufLen - terminal._cursorPos;
        if (back > 0) {
            Serial.printf("\033[%dD", back);
        }
        terminal._tailDirty = false;
    } else {
        Serial.println(msg);
        Serial.println();
    }
}

// ─────────────────────────────────────────────────────────
// Utilities
// ─────────────────────────────────────────────────────────

static char *trimWhitespace(char *str) {
    if (!str)
        return nullptr;
    // Trim esquerdo
    while (*str == ' ' || *str == '\t')
        str++;

    size_t len = strlen(str);
    if (len == 0)
        return str;

    // Trim direito
    char *end = str + len - 1;
    while (end > str && (*end == ' ' || *end == '\t')) {
        *end = '\0';
        end--;
    }
    return str;
}

static bool parseExactSetTime(const char* s, int& yr, int& mo, int& dy,
                              int& hh, int& mm, int& ss) {
    if (!s || strlen(s) != 19) return false;
    for (int i = 0; i < 19; i++) {
        if (i == 4 || i == 7) {
            if (s[i] != '-') return false;
        } else if (i == 10) {
            if (s[i] != ' ') return false;
        } else if (i == 13 || i == 16) {
            if (s[i] != ':') return false;
        } else if (s[i] < '0' || s[i] > '9') {
            return false;
        }
    }
    yr = (s[0] - '0') * 1000 + (s[1] - '0') * 100 + (s[2] - '0') * 10 + (s[3] - '0');
    mo = (s[5] - '0') * 10 + (s[6] - '0');
    dy = (s[8] - '0') * 10 + (s[9] - '0');
    hh = (s[11] - '0') * 10 + (s[12] - '0');
    mm = (s[14] - '0') * 10 + (s[15] - '0');
    ss = (s[17] - '0') * 10 + (s[18] - '0');
    return true;
}

// ═════════════════════════════════════════════════════════
// Construction / Init
// ═════════════════════════════════════════════════════════

Terminal::Terminal()
    : _bufLen(0), _cursorPos(0), _pendingClearHistory(false), _pendingClearForce(false),
      _pendingClearAtMs(0),
      _ansi_buf{}, _in_ansi(false), _ansi_overflow(false), _ansi_bytes(0), _ansiStartMs(0), _ignore_rest(false),
      _hadUnsupportedChar(false), _cmdHadUnsupportedChar(false),
      _tailDirty(false), _last_c(0)
{
    memset(_buffer, 0, sizeof(_buffer));
}

void Terminal::_resetAnsi() {
    _in_ansi = false;
    _ansi_overflow = false;
    _ansi_bytes = 0;
}

void Terminal::_resetPendingClear() {
    _pendingClearHistory = false;
    _pendingClearForce = false;
    _pendingClearAtMs = 0;
}

void Terminal::begin() {
    _bufLen = 0;
    _cursorPos = 0;
    _resetPendingClear();
    _resetAnsi();
    _ansiStartMs = 0;
    _ignore_rest = false;
    _hadUnsupportedChar = false;
    _cmdHadUnsupportedChar = false;
    _tailDirty = false;
    _last_c = 0;
    LOG_I(TXT_LOG_TAG_TERM, TXT_LOG_TERM_READY);
}

// ═════════════════════════════════════════════════════════
// Line-Editor Primitives
//
// Small, focused helpers used by the input state machine
// and by terminalAwareLog().  They operate directly on
// _buffer/_bufLen/_cursorPos and emit the matching ANSI
// sequences to keep the visual terminal in sync.
// ═════════════════════════════════════════════════════════

// Move the visual cursor to the start of the input
void Terminal::_moveCursorToStart() {
    if (_cursorPos > 0) {
        Serial.printf("\033[%dD", _cursorPos);
        _cursorPos = 0;
    }
}

// Move the visual cursor to the end of the input
void Terminal::_moveCursorToEnd() {
    if (_cursorPos < _bufLen) {
        Serial.printf("\033[%dC", _bufLen - _cursorPos);
        _cursorPos = _bufLen;
    }
}

// Redraw characters from _cursorPos to _bufLen, then
// move the visual cursor back to _cursorPos.
// Precondition: visual cursor is already at _cursorPos.
void Terminal::_redrawTail() {
    Serial.print("\033[K");
    if (_bufLen > _cursorPos) {
        Serial.write((const uint8_t*)(_buffer + _cursorPos), _bufLen - _cursorPos);
        int back = _bufLen - _cursorPos;
        if (back > 0) {
            Serial.printf("\033[%dD", back);
        }
    }
}

// Flush deferred mid-line tail redraw if contiguous edits dirtied the tail
void Terminal::_flushTail() {
    if (_tailDirty) {
        _redrawTail();
        _tailDirty = false;
    }
}

// Delete the character at the current cursor position (Del key)
void Terminal::_deleteCharAtCursor() {
    if (_cursorPos < _bufLen) {
        _bufLen--;
        memmove(&_buffer[_cursorPos], &_buffer[_cursorPos + 1], _bufLen - _cursorPos);
        if (_bufLen == 0) _hadUnsupportedChar = false;
        _tailDirty = true;
    }
}

// Delete the character before the cursor (Backspace)
void Terminal::_backspaceAtCursor() {
    if (_cursorPos > 0) {
        _cursorPos--;
        _bufLen--;
        memmove(&_buffer[_cursorPos], &_buffer[_cursorPos + 1], _bufLen - _cursorPos);
        if (_bufLen == 0) _hadUnsupportedChar = false;
        Serial.print("\b");
        _tailDirty = true;
    }
}

// Clear the entire input line visually and logically
void Terminal::_clearLine() {
    if (_bufLen > 0 || _pendingClearHistory) {
        Serial.print("\r\033[K");
        _bufLen = 0;
        _cursorPos = 0;
    }
    _hadUnsupportedChar = false;
    _tailDirty = false;
}

// ═════════════════════════════════════════════════════════
// Input State Machine
//
// The update() loop reads bytes from Serial and dispatches
// each one through a chain of focused handlers.  Each
// handler returns true if it consumed the character.
// ═════════════════════════════════════════════════════════

// Discard all pending serial input (used during history export)
void Terminal::_drainInput() {
    uint8_t budget = 64;
    while (Serial.available() > 0 && budget-- > 0) {
        Serial.read();
    }
    _bufLen = 0;
    _cursorPos = 0;
    _resetPendingClear();
    _resetAnsi();
    _ansiStartMs = 0;
    _ignore_rest = false;
    _hadUnsupportedChar = false;
    _cmdHadUnsupportedChar = false;
    _tailDirty = false;
    _last_c = 0;
}

// Feed a character into the ANSI sequence accumulator.
// Returns true if the character was consumed (either as
// part of an ongoing sequence, or as the ESC that starts
// one).  When a complete sequence is detected, calls
// _handleAnsiSequence() before returning.
bool Terminal::_feedAnsi(char c) {
    // Start of a new escape sequence
    if (c == 27) {
        _in_ansi = true;
        _ansi_overflow = false;
        _ansi_bytes = 0;
        _ansiStartMs = millis();
        _last_c = c;
        return true;
    }

    if (!_in_ansi) return false;

    // Expire a lone ESC (50 ms) or truncated CSI/SS3 sequence (200 ms)
    const uint32_t ansiTimeoutMs = (_ansi_bytes == 0 && !_ansi_overflow) ? 50UL : 200UL;
    if ((uint32_t)(millis() - _ansiStartMs) >= ansiTimeoutMs) {
        _resetAnsi();
        return false;
    }

    // Abort incomplete/malformed ANSI sequences on C0 control chars or DEL
    // so Enter, Backspace, Ctrl+C, and Ctrl+U are never swallowed.
    if ((unsigned char)c < 32 || (unsigned char)c == 127) {
        _resetAnsi();
        return false;
    }

    // Swallow remaining bytes of an overlong CSI/SS3 sequence until its ECMA-48 final byte
    if (_ansi_overflow) {
        if ((unsigned char)c >= 0x40 && (unsigned char)c <= 0x7E) {
            _resetAnsi();
        }
        _last_c = c;
        return true;
    }

    // After ESC, only '[' (CSI) and 'O' (SS3) start sequences we handle;
    // any other byte aborts ANSI mode and passes through untouched (Esc + 'h' keeps 'h').
    if (_ansi_bytes == 0 && c != '[' && c != 'O') {
        _in_ansi = false;
        return false;
    }

    // Accumulate bytes
    if (_ansi_bytes < sizeof(_ansi_buf)) {
        _ansi_buf[_ansi_bytes] = c;
    }

    // Keep swallowing overlong sequences until ECMA-48 final byte (or timeout/control char)
    if (_ansi_bytes >= sizeof(_ansi_buf) - 1) {
        if ((unsigned char)c >= 0x40 && (unsigned char)c <= 0x7E) {
            _resetAnsi();
        } else {
            _ansi_overflow = true;
        }
        _last_c = c;
        return true;
    }

    _ansi_bytes++;

    // CSI / SS3 sequences terminate on ECMA-48 final bytes (0x40..0x7E)
    bool is_terminator = (_ansi_bytes >= 2 &&
                          (unsigned char)c >= 0x40 && (unsigned char)c <= 0x7E);

    if (is_terminator) {
        _in_ansi = false;
        _handleAnsiSequence();
    }

    _last_c = c;
    return true;
}

// Decode a completed ANSI escape sequence from _ansi_buf
// and execute the corresponding line-editor action.
void Terminal::_handleAnsiSequence() {
    char terminator = _ansi_buf[_ansi_bytes - 1];

    // ── CSI sequences (ESC [ ...) ──
    if (_ansi_bytes >= 2 && _ansi_buf[0] == '[') {

        // Three-byte Del (ESC [ 3 ~) can coalesce across batches without cursor move
        if (_ansi_bytes == 3 && terminator == '~' && _ansi_buf[1] == '3') {
            _deleteCharAtCursor();
            return;
        }

        // Two-byte CSI: ESC [ <letter>
        if (_ansi_bytes == 2) {
            _flushTail();
            switch (terminator) {
            case 'D': // Left arrow
                if (_cursorPos > 0) {
                    _cursorPos--;
                    Serial.print("\033[D");
                }
                return;
            case 'C': // Right arrow
                if (_cursorPos < _bufLen) {
                    _cursorPos++;
                    Serial.print("\033[C");
                }
                return;
            case 'H': // Home
                _moveCursorToStart();
                return;
            case 'F': // End
                _moveCursorToEnd();
                return;
            default:
                break;
            }
        }

        // Three-byte CSI: ESC [ <digit> ~
        if (_ansi_bytes == 3 && terminator == '~') {
            _flushTail();
            switch (_ansi_buf[1]) {
            case '1': // Home (alternate)
            case '7': // Home (rxvt)
                _moveCursorToStart();
                return;
            case '4': // End (alternate)
            case '8': // End (rxvt)
                _moveCursorToEnd();
                return;
            default:
                break;
            }
        }
    }

    // ── SS3 sequences (ESC O ...) ──
    if (_ansi_bytes == 2 && _ansi_buf[0] == 'O') {
        _flushTail();
        switch (terminator) {
        case 'H': // Home
            _moveCursorToStart();
            return;
        case 'F': // End
            _moveCursorToEnd();
            return;
        default:
            break;
        }
    }

    // Unknown sequence — silently ignore
}

// Handle end-of-line characters (CR, LF, CRLF).
// Returns true if the character was consumed.
bool Terminal::_handleLineEnd(char c, bool* outDispatched) {
    if (outDispatched) *outDispatched = false;
    // Ignorar \n se vier imediatamente após \r (CRLF)
    if (c == '\n' && _last_c == '\r') {
        _last_c = c;
        return true;
    }

    if (c == '\n' || c == '\r') {
        _flushTail();
        _ignore_rest = false;
        const bool lineHadUnsupported = _hadUnsupportedChar;
        _hadUnsupportedChar = false;
        if (_bufLen > 0 || _pendingClearHistory) {
            _buffer[_bufLen] = '\0';
            _bufLen = 0;
            _cursorPos = 0;
            _cmdHadUnsupportedChar = lineHadUnsupported;
            _processCommand(_buffer);
            _cmdHadUnsupportedChar = false;
            if (outDispatched) *outDispatched = true;
        }
        _last_c = c;
        return true;
    }

    return false;
}

// Handle control characters: Backspace, Del (127),
// Ctrl+C (0x03), Ctrl+U (0x15).
// Returns true if the character was consumed.
bool Terminal::_handleControlChar(char c) {
    // Cancelar/limpar linha atual (Ctrl+C ou Ctrl+U)
    if (c == 3 || c == 21) {
        _clearLine();
        _ignore_rest = false;
        if (_pendingClearHistory) {
            _resetPendingClear();
            Serial.println(TXT_TERM_CANCELLED);
            Serial.println();
        }
        _last_c = c;
        return true;
    }

    // Backspace / Delete
    if (c == '\b' || c == 127) {
        _backspaceAtCursor();
        _last_c = c;
        return true;
    }

    return false;
}

// Insert a printable ASCII character at the cursor position.
// Handles buffer overflow gracefully.
void Terminal::_insertChar(char c) {
    // Skip if we are in overflow-ignore mode
    if (_ignore_rest) {
        _last_c = c;
        return;
    }

    // Normalize TAB to space so documented tab-separated arguments work over Serial
    if (c == '\t') c = ' ';

    // Only printable ASCII; flag unsupported bytes (e.g. UTF-8 accents) so commands
    // like set_zone_name can reject them explicitly instead of silently stripping them.
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc < 32U || uc > 126U) {
        _hadUnsupportedChar = true;
        _last_c = c;
        return;
    }

    if (_bufLen < sizeof(_buffer) - 1) {
        // Shift right to make room
        memmove(&_buffer[_cursorPos + 1], &_buffer[_cursorPos], _bufLen - _cursorPos);
        _buffer[_cursorPos++] = c;
        _bufLen++;
        // Echo the inserted character
        Serial.write(c);
        // Defer tail redraw until cursor move, line end, or batch end
        if (_cursorPos < _bufLen) {
            _tailDirty = true;
        }
    } else {
        // Buffer overflow
        Serial.print("\r\033[K");
        Serial.println(TXT_TERM_ERR_OVERFLOW);
        Serial.println();
        _bufLen = 0;
        _cursorPos = 0;
        _resetPendingClear();
        _hadUnsupportedChar = false;
        _tailDirty = false;
        _ignore_rest = true;
    }

    _last_c = c;
}

// ═════════════════════════════════════════════════════════
// Main Update Loop
// ═════════════════════════════════════════════════════════

void Terminal::update() {
    // Salvaguarda crítica: se a exportação de histórico estiver ativa,
    // silenciar o terminal
    if (history.isExporting()) {
        _drainInput();
        return;
    }

    // Expirar ESC isolado (50 ms) ou sequencia CSI/SS3 truncada (200 ms)
    if (_in_ansi) {
        const uint32_t ansiTimeoutMs = (_ansi_bytes == 0 && !_ansi_overflow) ? 50UL : 200UL;
        if ((uint32_t)(millis() - _ansiStartMs) >= ansiTimeoutMs) {
            _resetAnsi();
        }
    }

    // Expirar confirmação pendente de limpeza após 30 s de inatividade
    if (_pendingClearHistory && (uint32_t)(millis() - _pendingClearAtMs) >= IDLE_TIMEOUT_MS) {
        _clearLine();
        _resetPendingClear();
        Serial.println(TXT_TERM_WIPE_EXPIRED);
        Serial.println();
    }

    // Leitura não bloqueante de caracteres com limite
    uint8_t budget = 64;
    while (Serial.available() > 0 && budget-- > 0) {
        char c = Serial.read();

        if (_feedAnsi(c))          continue;
        bool dispatched = false;
        if (_handleLineEnd(c, &dispatched)) {
            if (history.isExporting()) {
                _drainInput();
                break;
            }
            if (dispatched) {
                // Dispatch at most one command per loop() tick so multi-command serial bursts
                // cannot starve cooperative services (encoder, relays, scheduler, WDT).
                break;
            }
            continue;
        }
        if (_handleControlChar(c)) continue;
        _insertChar(c);
    }
    if (!history.isExporting()) {
        _flushTail();
    }
}

// ═════════════════════════════════════════════════════════
// Command Processing & Dispatch
// ═════════════════════════════════════════════════════════

void Terminal::_processCommand(char *cmd) {
    // Nova linha no terminal após submissão de comando
    Serial.println();

    char *trimmed = trimWhitespace(cmd);

    // Handle pending clear_history confirmation
    if (_pendingClearHistory) {
        bool expired = (uint32_t)(millis() - _pendingClearAtMs) >= IDLE_TIMEOUT_MS;
        bool force = _pendingClearForce;
        _resetPendingClear();
        if (expired) {
            Serial.println(TXT_TERM_WIPE_EXPIRED);
            Serial.println();
            return;
        }
        if (!_cmdHadUnsupportedChar && trimmed &&
            (strcasecmp(trimmed, "y") == 0 || strcasecmp(trimmed, "yes") == 0 ||
             strcasecmp(trimmed, "s") == 0 || strcasecmp(trimmed, "sim") == 0)) {
            if (gState.watering.active || wateringCtrl.isActive()) {
                LOG_W(TXT_LOG_TAG_HIST, TXT_LOG_HIST_CLEAR_ACTIVE);
                Serial.println(TXT_TERM_ERR_CLEAR_ACTIVE);
                Serial.println();
                return;
            }
            Serial.println(TXT_TERM_WIPING);
            if (history.clear(force)) {
                // Reposicionar ecrã físico para Idle para refletir o histórico limpo
                // imediatamente (sem sair do wizard de configuração inicial)
                if (!ui.inSetup()) {
                    ui.goIdle();
                }
                Serial.println(TXT_TERM_WIPE_OK);
            } else {
                Serial.println(TXT_TERM_WIPE_FAIL);
            }
        } else {
            Serial.println(TXT_TERM_CANCELLED);
        }
        Serial.println();
        return;
    }

    if (!trimmed || *trimmed == '\0') {
        return;
    }

    // Separar o comando dos argumentos (suporta espaço ou tabulação)
    char *args = strpbrk(trimmed, " \t");
    if (args) {
        *args = '\0';
        args++;
        args = trimWhitespace(args);
    }

    // Lookup in command table
    for (uint8_t i = 0; i < CMD_COUNT; i++) {
        if (strcasecmp(trimmed, CMD_TABLE[i].name) == 0) {
            if (_cmdHadUnsupportedChar && strcasecmp(trimmed, "set_zone_name") != 0) {
                Serial.printf(TXT_TERM_UNKNOWN_CMD, trimmed);
                Serial.println();
                return;
            }
            if (!CMD_TABLE[i].acceptsArgs && args && *args != '\0') {
                Serial.println(TXT_TERM_ERR_NO_ARGS);
                Serial.println();
                return;
            }
            auto handler = CMD_TABLE[i].handler;
            (this->*handler)(args);
            if (!_pendingClearHistory && !history.isExporting()) {
                Serial.println();
            }
            return;
        }
    }

    Serial.printf(TXT_TERM_UNKNOWN_CMD, trimmed);
    Serial.println();
}

// ═════════════════════════════════════════════════════════
// Command Handlers
// ═════════════════════════════════════════════════════════

void Terminal::_cmdHelp(char* /*args*/) {
    Serial.println(
        "======================================================================");
    Serial.println(TXT_TERM_WELCOME_HDR);
    Serial.println(
        "======================================================================");
    Serial.println(TXT_TERM_HELP_TITLE);

    for (uint8_t i = 0; i < CMD_COUNT; i++) {
        if (CMD_TABLE[i].help) {
            Serial.println(CMD_TABLE[i].help);
            if (CMD_TABLE[i].helpExtra) {
                Serial.println(CMD_TABLE[i].helpExtra);
            }
        }
    }

    Serial.println(
        "======================================================================");
}

void Terminal::_printStatusClock() const {
    if (gState.rtc_valid && rtclock.isPresent()) {
        Serial.printf(TXT_TERM_STAT_LOCAL,
                      gState.now.year, gState.now.month, gState.now.day,
                      gState.now.hour, gState.now.min, gState.now.sec);
        Serial.println(TXT_TERM_STAT_RTC_OK);
    } else if (gState.rtc_valid) {
        Serial.printf(TXT_TERM_STAT_LOCAL_SW,
                      gState.now.year, gState.now.month, gState.now.day,
                      gState.now.hour, gState.now.min, gState.now.sec);
        Serial.println(TXT_TERM_STAT_RTC_SW);
        uint32_t swMin = rtclock.swFallbackMinutes();
        if (swMin > 0) {
            Serial.printf(TXT_TERM_STAT_RTC_SW_AGE,
                          (unsigned long)(swMin / 60UL), (unsigned long)(swMin % 60UL));
        }
    } else {
        Serial.printf(TXT_TERM_STAT_LOCAL_SW,
                      gState.now.year, gState.now.month, gState.now.day,
                      gState.now.hour, gState.now.min, gState.now.sec);
        Serial.println(TXT_TERM_STAT_RTC_ERR);
    }
    Serial.printf(TXT_TERM_STAT_DST, gState.auto_dst ? TXT_SER_ON : TXT_SER_OFF);
    if (rtclock.isBatteryLow()) {
        Serial.println(TXT_TERM_STAT_RTC_BAT);
    }
    Serial.println();
}

void Terminal::_printStatusSchedule() const {
    Serial.printf(TXT_TERM_STAT_MODE, serialModeName(gState.mode));
    if ((uint8_t)gState.mode < (uint8_t)AppMode::_COUNT) {
        const ModeSchedule& ms = MODE_SCHEDULES[(uint8_t)gState.mode];
        if (ms.slot_count > 0) {
            char slotsBuf[32] = "";
            size_t spos = 0;
            uint8_t cnt = (ms.slot_count <= MAX_SLOTS_PER_MODE) ? ms.slot_count : MAX_SLOTS_PER_MODE;
            for (uint8_t i = 0; i < cnt; i++) {
                int n = snprintf(slotsBuf + spos, sizeof(slotsBuf) - spos, "%s%02u:%02u",
                                 (i > 0) ? ", " : "",
                                 (unsigned)(ms.slots[i].hour % 24U),
                                 (unsigned)(ms.slots[i].minute % 60U));
                if (n > 0 && spos + (size_t)n < sizeof(slotsBuf)) spos += (size_t)n;
            }
            if (ms.day_pattern == DayPattern::EVERY_X_DAYS && ms.interval_days > 1) {
                Serial.printf(TXT_TERM_STAT_SCHED_EVERY, slotsBuf, (unsigned)ms.interval_days);
            } else {
                Serial.printf(TXT_TERM_STAT_SCHED_DAILY, slotsBuf);
            }
        }
    }

    if (gState.mode == AppMode::DESATIVADO) {
        Serial.println(TXT_TERM_STAT_INACTIVE);
    } else if (!gState.setup_done && gState.rtc_valid) {
        Serial.println(TXT_TERM_STAT_SETUP);
    } else if (gState.suspended) {
        if (gState.rtc_valid) {
            uint32_t remaining = (gState.suspended_until > gState.now.unix)
                                     ? (gState.suspended_until - gState.now.unix)
                                     : 0;
            uint32_t hours = remaining / 3600;
            uint32_t mins  = (remaining % 3600) / 60;
            Serial.printf(TXT_TERM_STAT_SUSP,
                          (unsigned long)hours, (unsigned long)mins);
        } else {
            Serial.println(TXT_TERM_STAT_SUSP_NO_RTC);
        }
    } else if (!gState.rtc_valid) {
        Serial.println(TXT_TERM_STAT_AWAIT_RTC);
    } else if (!Scheduler::hasEnabledZones()) {
        Serial.println(TXT_TERM_STAT_NO_ZONES);
    } else {
        uint8_t nextH = gState.next_hour;
        uint8_t nextM = gState.next_min;
        uint32_t nextDay1970 = 0;
        if (scheduler.computeNext(gState.mode, gState.now, nextH, nextM, &nextDay1970, false)) {
            DateTime nextDt(nextDay1970 * 86400UL);
            Serial.printf(TXT_TERM_STAT_ACTIVE,
                          (int)nextDt.year(), (int)nextDt.month(), (int)nextDt.day(),
                          (int)nextH, (int)nextM);
        } else {
            Serial.println(TXT_TERM_STAT_INACTIVE);
        }
    }
}

void Terminal::_printStatusHealth() const {
    if (storage.configLoadFailed()) {
        Serial.println(TXT_TERM_STAT_CFG_LOST);
    }
    if (storage.hasPersistentSaveError() || wateringCtrl.hasPersistentRecoveryClearError()) {
        Serial.println(TXT_TERM_STAT_NVS_PEND);
    }
    if (ui.hasDisplayBusFault()) {
        Serial.println(TXT_TERM_STAT_LCD_ERR);
    }
    if (!isWdtHealthy()) {
        Serial.println(TXT_TERM_STAT_WDT_ERR);
    }
    uint32_t i2cRec = getI2cRecoveryCount();
    if (i2cRec > 0) {
        Serial.printf(TXT_TERM_STAT_I2C_REC, (unsigned long)i2cRec);
    }
    if (scheduler.hasSkippedSlot()) {
        Serial.printf(TXT_TERM_STAT_SKIPPED,
                      (int)scheduler.skippedHour(), (int)scheduler.skippedMin());
    }
    if (history.isReady()) {
        Serial.printf(TXT_TERM_STAT_HIST_OK,
                      (unsigned)history.entryCount(), (unsigned)HISTORY_MAX_ENTRIES);
        HistoryEntry last = {};
        if (history.readLast(1, &last) == 1) {
            Serial.printf(TXT_TERM_STAT_HIST_LAST,
                          (unsigned)last.year, (unsigned)last.month, (unsigned)last.day,
                          (unsigned)last.hour, (unsigned)last.min);
        } else {
            Serial.println();
        }
    } else {
        Serial.println(TXT_TERM_STAT_HIST_ERR);
    }
    Serial.println();
}

void Terminal::_printStatusZones() const {
    Serial.println(TXT_TERM_STAT_ZONES);
    for (int i = 0; i < NUM_ZONES; i++) {
        Serial.printf(TXT_TERM_STAT_Z_FMT, i + 1,
                      gState.zones[i].enabled ? TXT_SER_ON : TXT_SER_OFF,
                      gState.zones[i].duration_min, gState.zones[i].name);
    }
    Serial.println();
}

void Terminal::_printStatusWatering() const {
    Serial.print(TXT_TERM_STAT_ACT);
    if (gState.watering.active) {
        uint8_t zi = gState.watering.zone_idx;
        const char* zname = (zi < NUM_ZONES) ? gState.zones[zi].name : "-";
        if (gState.watering.is_waiting) {
            if (gState.watering.queue_total > 0) {
                Serial.printf(TXT_TERM_STAT_WAIT_DET,
                              (int)zi + 1, zname,
                              (unsigned)gState.watering.queue_step,
                              (unsigned)gState.watering.queue_total,
                              (unsigned)gState.watering.remaining_sec);
            } else {
                Serial.printf(TXT_TERM_STAT_WAIT_ZONE, (int)zi + 1);
            }
        } else if (gState.watering.queue_total > 0) {
            uint16_t rm = gState.watering.remaining_sec / 60U;
            uint16_t rs = gState.watering.remaining_sec % 60U;
            Serial.printf(TXT_TERM_STAT_WATER_DET,
                          (int)zi + 1, zname,
                          serialTriggerName(wateringCtrl.activeTrigger()),
                          (unsigned)gState.watering.queue_step,
                          (unsigned)gState.watering.queue_total,
                          (unsigned)gState.watering.progress_pct,
                          (unsigned)rm, (unsigned)rs);
        } else {
            Serial.printf(TXT_TERM_STAT_WATER_PROG,
                          (int)zi + 1,
                          (int)gState.watering.progress_pct);
        }
    } else {
        Serial.println(TXT_TERM_STAT_ACT_NO);
    }
}

void Terminal::_cmdStatus(char* /*args*/) {
    Serial.println(TXT_SYS_STATUS_HDR);

    // 0. Firmware, Uptime, Reset Reason & Memory Telemetry
    Serial.printf(TXT_TERM_STAT_FW, FW_VERSION, FW_BUILD_DATE);
    uint64_t upSec = getUptimeSeconds();
    unsigned long upDays = (unsigned long)(upSec / 86400ULL);
    unsigned long upHrs  = (unsigned long)((upSec % 86400ULL) / 3600ULL);
    unsigned long upMins = (unsigned long)((upSec % 3600ULL) / 60ULL);
    unsigned long upSecs = (unsigned long)(upSec % 60ULL);
    Serial.printf(TXT_TERM_STAT_UPTIME, upDays, upHrs, upMins, upSecs);
    Serial.printf(TXT_TERM_STAT_RESET, systemResetReasonStr());
#if !defined(UNIT_TEST)
    Serial.printf(TXT_TERM_STAT_MEM,
                  (unsigned long)ESP.getFreeHeap(),
                  (unsigned long)ESP.getMinFreeHeap(),
                  (unsigned long)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
#endif

    _printStatusClock();
    _printStatusSchedule();
    _printStatusHealth();
    _printStatusZones();
    _printStatusWatering();

    Serial.println(TXT_TERM_STAT_SEP);
}

void Terminal::_cmdSetTime(char *args) {
    if (!args || *args == '\0') {
        Serial.println(TXT_TERM_ERR_SET_TIME_ARGS);
        return;
    }

    if (gState.watering.active || wateringCtrl.isActive()) {
        LOG_W(TXT_LOG_TAG_CLOCK, TXT_LOG_RTC_SET_ACTIVE);
        Serial.println(TXT_TERM_ERR_TIME_ACTIVE);
        return;
    }

    int yr, mo, dy, hh, mm, ss;
    if (!parseExactSetTime(args, yr, mo, dy, hh, mm, ss)) {
        Serial.println(TXT_TERM_ERR_FORMAT);
        return;
    }

    // Validações básicas de limites cronológicos
    if (yr < DATE_YEAR_MIN || yr > DATE_YEAR_MAX) {
        Serial.printf(TXT_TERM_ERR_YEAR, DATE_YEAR_MIN, DATE_YEAR_MAX);
        return;
    }
    if (mo < 1 || mo > 12) {
        Serial.println(TXT_TERM_ERR_MONTH);
        return;
    }
    // Validação avançada de dias por mês (incluindo ano bissexto)
    int maxDays = (int)daysInMonth((uint16_t)yr, (uint8_t)mo);

    if (dy < 1 || dy > maxDays) {
        Serial.printf(TXT_TERM_ERR_DAY, dy, mo, yr, maxDays);
        return;
    }
    if (hh < 0 || hh > 23) {
        Serial.println(TXT_TERM_ERR_HOUR);
        return;
    }
    if (mm < 0 || mm > 59) {
        Serial.println(TXT_TERM_ERR_MIN);
        return;
    }
    if (ss < 0 || ss > 59) {
        Serial.println(TXT_TERM_ERR_SEC);
        return;
    }

    // Acertar a hora local (campos ja validados acima)
    const uint32_t revBefore = rtclock.manualRevision();
    const bool hwSaved = rtclock.set((uint16_t)yr, (uint8_t)mo, (uint8_t)dy,
                                     (uint8_t)hh, (uint8_t)mm, (uint8_t)ss);
    if (rtclock.manualRevision() == revBefore) {
        Serial.printf(TXT_TERM_ERR_YEAR, DATE_YEAR_MIN, DATE_YEAR_MAX);
        return;
    }

    // Atualizar o scheduler e editores de relogio imediatamente (hardware ou fallback software).
    // Evitar gravacao prematura de sched_tr na NVS enquanto o assistente inicial nao concluiu.
    if (gState.setup_done && !ui.inSetup()) {
        scheduler.onModeChanged(false);
    } else {
        scheduler.refreshNext();
    }
    ui.refreshClockEditors();

    if (hwSaved) {
        Serial.printf(TXT_TERM_TIME_SET,
                      (int)gState.now.year, (int)gState.now.month, (int)gState.now.day,
                      (int)gState.now.hour, (int)gState.now.min,   (int)gState.now.sec);
    } else {
        Serial.printf(TXT_TERM_TIME_SET_SW,
                      (int)gState.now.year, (int)gState.now.month, (int)gState.now.day,
                      (int)gState.now.hour, (int)gState.now.min,   (int)gState.now.sec);
    }
}

void Terminal::_cmdSetZoneName(char* args) {
    if (gState.watering.active || wateringCtrl.isActive()) {
        LOG_W(TXT_LOG_TAG_TERM, TXT_LOG_ZONE_NAME_ACTIVE);
        Serial.println(TXT_TERM_ERR_ZNAME_ACTIVE);
        return;
    }

    if (_cmdHadUnsupportedChar) {
        LOG_W(TXT_LOG_TAG_TERM, TXT_LOG_ZONE_NAME_BAD_CHAR);
        Serial.println(TXT_TERM_ERR_ZNAME_CHARS);
        return;
    }

    if (!args || *args == '\0') {
        Serial.println(TXT_TERM_ERR_ZNAME_ARGS);
        return;
    }

    char* sep = strpbrk(args, " \t");
    if (!sep) {
        Serial.println(TXT_TERM_ERR_ZNAME_ARGS);
        return;
    }
    *sep = '\0';
    const char* zoneTok = args;
    if (strlen(zoneTok) != 1 || zoneTok[0] < '1' || zoneTok[0] > (char)('0' + NUM_ZONES)) {
        Serial.printf(TXT_TERM_ERR_ZNAME_IDX, (int)NUM_ZONES);
        return;
    }
    const uint8_t zoneIdx = (uint8_t)(zoneTok[0] - '1');

    char* newName = trimWhitespace(sep + 1);
    if (!newName || *newName == '\0') {
        Serial.println(TXT_TERM_ERR_ZNAME_ARGS);
        return;
    }

    const ZoneNameError err = validateZoneName(newName);
    if (err == ZoneNameError::TOO_LONG) {
        LOG_W(TXT_LOG_TAG_TERM, TXT_LOG_ZONE_NAME_TOO_LONG,
              (unsigned)strlen(newName), (unsigned)ZONE_NAME_MAX_LEN);
        Serial.printf(TXT_TERM_ERR_ZNAME_LEN,
                      (unsigned)ZONE_NAME_MAX_LEN, (unsigned)strlen(newName));
        return;
    }
    if (err != ZoneNameError::OK) {
        LOG_W(TXT_LOG_TAG_TERM, TXT_LOG_ZONE_NAME_BAD_CHAR);
        Serial.println(TXT_TERM_ERR_ZNAME_CHARS);
        return;
    }

    const int8_t dupIdx = findDuplicateZoneName(newName, (int8_t)zoneIdx);
    if (dupIdx >= 0) {
        LOG_E(TXT_LOG_TAG_TERM, TXT_LOG_ZONE_NAME_DUP,
              newName, (int)dupIdx + 1, gState.zones[dupIdx].name);
        Serial.printf(TXT_TERM_ERR_ZNAME_DUP,
                      newName, (int)dupIdx + 1, gState.zones[dupIdx].name);
        return;
    }

    if (strcmp(gState.zones[zoneIdx].name, newName) == 0) {
        Serial.printf(TXT_TERM_ZNAME_UNCHANGED, (int)zoneIdx + 1, newName);
        return;
    }

    char oldName[ZONE_NAME_BUF_SIZE];
    memcpy(oldName, gState.zones[zoneIdx].name, sizeof(oldName));

    if (!storage.saveZoneName(zoneIdx, newName)) {
        Serial.println(TXT_TERM_ERR_ZNAME_SAVE);
        return;
    }

    ui.refreshZoneNames();
    LOG_I(TXT_LOG_TAG_TERM, TXT_LOG_ZONE_NAME_SET,
          (int)zoneIdx + 1, oldName, gState.zones[zoneIdx].name);
    Serial.printf(TXT_TERM_ZNAME_OK, (int)zoneIdx + 1, gState.zones[zoneIdx].name);
}

void Terminal::_cmdExportConfig(char* /*args*/) {
    char hexStr[sizeof(AppConfigBlob) * 2 + 1];
    storage.exportConfigHex(hexStr, sizeof(hexStr));

    Serial.println(TXT_TERM_EXPORT_HDR);
    Serial.println(TXT_TERM_EXPORT_COPY);
    Serial.println(hexStr);
    Serial.println(TXT_TERM_EXPORT_SEP);
}

void Terminal::_cmdImportConfig(char *args) {
    if (!args || *args == '\0') {
        Serial.println(TXT_TERM_ERR_IMP_FMT);
        return;
    }

    if (gState.watering.active || wateringCtrl.isActive()) {
        LOG_W(TXT_LOG_TAG_STORAGE, TXT_LOG_NVS_IMP_ACTIVE);
        Serial.println(TXT_TERM_ERR_IMP_ACTIVE);
        return;
    }

    auto resolveAnchorDay = []() -> uint32_t {
        if (!gState.rtc_valid ||
            gState.now.unix < UNIX_MIN_VALID || gState.now.unix > UNIX_MAX_VALID) {
            return CUSTOM_REF_DAY_UNSET;
        }
        return RTClock::localDay1970(RTClock::utcToLocal(DateTime(gState.now.unix)));
    };

    if (storage.importConfigHex(args, resolveAnchorDay)) {
        // Sucesso na importação - atualizar hora local (caso auto_dst tenha mudado) e agendamento
        if (gState.rtc_valid) {
            rtclock.refreshLocalTime();
        }
        if (gState.setup_done) {
            scheduler.onModeChanged();
        } else {
            scheduler.refreshNext();
        }
        // Sincronizar UI com setup_done importado (sair do wizard ou iniciar se setup_done=false)
        ui.syncSetupState();
        Serial.println(TXT_TERM_IMP_OK);
    } else {
        Serial.println(TXT_TERM_ERR_IMP_BLOB);
    }
}

void Terminal::_cmdExportHistory(char* /*args*/) {
    if (!history.isReady()) {
        LOG_E(TXT_LOG_TAG_HIST, TXT_LOG_HIST_NOT_READY);
        Serial.println(TXT_TERM_HIST_UNAVAIL);
        return;
    }
    if (history.entryCount() == 0 && !history.hasFileData()) {
        Serial.println(TXT_TERM_HIST_EMPTY);
        return;
    }
    if (!history.startExport(true)) {
        if (history.isRotating()) {
            Serial.println(TXT_LOG_NO_EXPORT_ROT);
        } else if (history.entryCount() == 0) {
            Serial.println(TXT_TERM_HIST_EMPTY);
        } else {
            Serial.println(TXT_LOG_HIST_EXPORT_FAIL);
        }
    }
}

void Terminal::_cmdClearHistory(char* args) {
    if (gState.watering.active || wateringCtrl.isActive()) {
        LOG_W(TXT_LOG_TAG_HIST, TXT_LOG_HIST_CLEAR_ACTIVE);
        Serial.println(TXT_TERM_ERR_CLEAR_ACTIVE);
        return;
    }
    bool force = false;
    if (args && *args != '\0') {
        if (strcasecmp(args, "force") == 0 || strcasecmp(args, "--force") == 0) {
            force = true;
        } else {
            Serial.println(TXT_TERM_ERR_CLEAR_HIST_ARGS);
            return;
        }
    }
    if (!force && !history.isReady()) {
        LOG_E(TXT_LOG_TAG_HIST, TXT_LOG_HIST_NOT_READY);
        Serial.println(TXT_TERM_HIST_UNAVAIL);
        return;
    }
    if (!force && history.isReady() && history.entryCount() == 0 && !history.hasFileData()) {
        Serial.println(TXT_TERM_HIST_EMPTY);
        return;
    }
    Serial.println(TXT_TERM_WIPE_WARN);
    Serial.print(TXT_TERM_WIPE_CONFIRM);
    Serial.print(" ");
    _pendingClearHistory = true;
    _pendingClearForce = force;
    _pendingClearAtMs = millis();
}

void Terminal::_cmdReboot(char* /*args*/) {
    LOG_I(TXT_LOG_TAG_TERM, TXT_LOG_TERM_REBOOT);
    wateringCtrl.deenergizeRelays();
    if (!storage.isReady()) {
        storage.tryReopen();
    }
    if (!ui.inSetup() && storage.hasPendingSave()) {
        storage.save();
    }
    wateringCtrl.checkpointBeforeReboot();
    const bool willResume = wateringCtrl.willResumeAfterReboot();
    wateringCtrl.flushPendingRecoveryClear();
    history.flushDeferredBeforeReboot();
    storage.flushPendingTriggers();
    if (willResume) {
        Serial.println(TXT_TERM_REBOOT_ACTIVE);
    }
    Serial.println(TXT_TERM_REBOOT);
    Serial.println();
    Serial.flush();
    delay(100);
    ESP.restart();
}

void Terminal::_cmdI2cScan(char* /*args*/) {
    if (gState.watering.active || wateringCtrl.isActive()) {
        LOG_W(TXT_LOG_TAG_I2C, TXT_LOG_I2C_SCAN_ACTIVE);
        Serial.println(TXT_TERM_ERR_I2C_ACTIVE);
        return;
    }
    if (!isI2cBusReady()) {
        Serial.println(TXT_TERM_I2C_NONE);
        return;
    }
    byte i2cCount = 0;
    uint8_t consecTimeouts = 0;
    for (byte i = 8; i < 120; i++) {
        esp_task_wdt_reset();
        Wire.beginTransmission(i);
        uint8_t err = Wire.endTransmission();
        if (err == 0) {
            consecTimeouts = 0;
            Serial.printf(TXT_TERM_I2C_FOUND, i, i2cDeviceName(i));
            i2cCount++;
            delay(1);
        } else if (err == 5) {
            // I2C_ERROR_TIMEOUT (50 ms/probe): abort early on stuck SCL instead of stalling ~5.6 s
            if (++consecTimeouts >= 2) {
                LOG_W(TXT_LOG_TAG_I2C, TXT_LOG_I2C_SCL_STUCK);
                break;
            }
        } else {
            consecTimeouts = 0;
        }
    }
    if (i2cCount == 0) {
        Serial.println(TXT_TERM_I2C_NONE);
    } else {
        Serial.printf(TXT_TERM_I2C_DONE, (int)i2cCount);
    }
}

void Terminal::_cmdStop(char* /*args*/) {
    if (gState.watering.active || wateringCtrl.isActive()) {
        wateringCtrl.stop();
        Serial.println(TXT_TERM_STOP_OK);
    } else {
        Serial.println(TXT_TERM_STOP_IDLE);
    }
}
