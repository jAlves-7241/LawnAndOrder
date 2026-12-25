# Native Unit Test Suite

Technical documentation for the Lawn & Order native unit test suite, implemented via PlatformIO's `native` environment and the Unity test framework.

---

## 1. Technical Architecture

### Execution Model
* **Platform**: PlatformIO `native` environment running on host OS (Windows, Linux, macOS) compiled with GCC/Clang in C++17 (`-std=gnu++17`).
* **Test Framework**: Unity (`test_framework = unity`).
* **Compilation Model**: Header shadowing and selective translation unit inclusion. Hardware/framework headers are shadowed by `-I test/mocks` placed ahead of `-I src` in `platformio.ini`.
* **Minimal Testability Hook (`UNIT_TEST_FRIEND`)**: Production logic in `src/*.cpp` has no `#ifdef UNIT_TEST` behavior changes. Class headers include a single `UNIT_TEST_FRIEND` macro (`friend struct UnitTestAccess;` when `-DUNIT_TEST` is defined, expanding to nothing on `esp32dev`), letting test suites inspect private state safely without undefined-behavior `#define private public` hacks. Test runners directly `#include` required implementation files (`.cpp`) to link isolated subsystems without pulling in `main.cpp`, FreeRTOS tasks, or physical hardware drivers.

```
test/
├── coverage.py             # Aggregates gcov JSON coverage across native unit suites
├── mocks/                  # Hardware abstraction and shim layer
│   ├── Arduino.h           # Core types, GPIO registers, time stubs, MockSerial stream
│   ├── RTClib.h            # Pure algorithmic DateTime/TimeSpan implementation
│   ├── Preferences.h       # In-memory NVS flash emulation (std::map backed)
│   ├── FS.h / LittleFS.h   # In-memory virtual filesystem and stream File mock
│   ├── Wire.h              # TwoWire I2C bus mock
│   ├── Print.h             # Minimal Arduino Print base class mock (short-circuit write)
│   ├── LiquidCrystal_I2C.h # LCD controller stub
│   ├── esp_littlefs.h      # ESP-IDF LittleFS explicit-label format shim
│   ├── esp_task_wdt.h      # ESP-IDF task watchdog stub
│   ├── esp_timer.h         # High-resolution microsecond timer stub
│   ├── driver/gpio.h       # ESP-IDF GPIO level get/set shim
│   ├── hal/gpio_ll.h       # ESP-IDF IRAM-safe low-level GPIO shim
│   ├── soc/gpio_struct.h   # ESP-IDF GPIO register struct stub
│   ├── TestCommon.h        # Common test harness definitions
│   └── TestCommon.cpp      # Global mock instances and resetAllTestMocks()
├── test_appstate/          # Memory layout, alignment, and static schedules
├── test_encoder/           # Rotary encoder ISR debounce, click detection, delta clamping
├── test_history/           # CSV serialization, rotation, cache FIFO, deferred queuing, export
├── test_lcd/               # Vendored LiquidCrystal_I2C 4-bit HD44780 protocol, fast-abort & errors
├── test_rtclock/           # European DST transitions, leap years, and UTC-to-local conversion
├── test_scheduler/         # Slot computation, patterns (DAILY, DOW_MASK, EVERY_X_DAYS), DST guards
├── test_soak/              # 32-bit millis() wraparound, 520-day soak, double-watering matrix, fault injection
├── test_storage/           # Hex config codec, validation, NVS persistence, cache round-trip
├── test_system/            # Boot relay glitch safety, I2C bus clear/recovery throttle, boot suspension
├── test_terminal/          # Serial CLI tokenizer, ANSI filter, buffer protection, commands
├── test_ui/                # Display shadow buffer, MenuBuilder, Setup Wizard, UI screens & actions
└── test_watering/          # Valve sequencing, relay dead-time, stop, recovery, multi-zone runs
```

---

## 2. Mock Layer Implementation (`test/mocks/`)

| Mock File | Implemented Functionality | State Reset Mechanism |
|---|---|---|
| `Arduino.h` | <ul><li>Time tracking: `millis()`, `micros()`, `delay()`, `delayMicroseconds()` (carries accumulated sub-ms µs into `millis()` via `_mock_us_carry`), `setMockMillis()`, `advanceMockMillis()`, `setMockMicros()`, `advanceMockMicros()`</li><li>GPIO: Pin array `_mock_gpio[64]`, `pinMode()` (`OUTPUT`, `INPUT`, `INPUT_PULLUP`, `OUTPUT_OPEN_DRAIN`, `PULLUP`), `digitalWrite()`, `digitalRead()`, external stuck-LOW bus simulation (`_mock_gpio_ext_low`), plus ESP32 Core 3.x `periman` guard & active-LOW/HIGH glitch tracking (`_mock_enforce_periman`, `_mock_gpio_configured`, `_mock_gpio_glitch_low`, `_mock_gpio_glitch_high`)</li><li>Stream I/O: `MockSerial Serial` with input/output string buffers, `setRxBufferSize()`, compile-time format-checked `printf()`, chunked `read()`, buffer bounds checking</li><li>Interrupts: `digitalPinToInterrupt()`, `attachInterrupt()`, `detachInterrupt()` with pin/mode/ISR tracking (`_mock_isr_attached`, `_mock_isr_mode`, `_mock_isr_fn`), `FALLING`, `RISING`, `CHANGE`</li><li>Utilities: `strlcpy()`, `pgm_read_byte_near()`, `min()`, `max()`, `constrain()`, `abs()`, `String` adapter with indexing and slicing</li><li>Hardware stubs: `IRAM_ATTR`, `EspClass ESP` with `restart()` tracking and `reset()`</li><li>Critical sections: `portMUX_TYPE`, `portENTER_CRITICAL()`, `portEXIT_CRITICAL()`</li></ul> | `_mock_millis = 1000`<br>`_mock_micros = 1000000`<br>`_mock_us_carry = 0`<br>`memset(_mock_gpio, HIGH, 64)`<br>`Serial.reset()`<br>`ESP.reset()` |
| `RTClib.h` | <ul><li>Pure algorithmic `DateTime` and `TimeSpan` matching Adafruit RTClib interface</li><li>Leap year determination, days-in-month calculations, day-of-week calculation</li><li>Arithmetic operators (`+`, `-`, `<`, `==`)</li><li>Configurable `RTC_DS3231` (`mockRtc` global in `TestCommon`, with `mockPresent`, `mockLostPower`, `mockI2cReadFail`, `mockAdjustFail`, `mockControlReg`, `mockRawOverride`/`mockRawOverrideOnce`/`mockRawStatus`/`mockRawTime`, `begin()` probing `0x68` via `Wire`, `adjust()`, `advanceHardwareClock()` preserving OSF, `now()`, `reregisterActive()`, `resetMock()`) wired to DS3231 I2C register emulation on `Wire`</li></ul> | `mockRtc.resetMock()` (via `resetAllTestMocks()`) |
| `Preferences.h` | <ul><li>In-memory NVS key-value store: `std::map<std::string, std::map<std::string, std::vector<uint8_t>>>`</li><li>Binary blob access matching ESP32 Arduino semantics: `isKey()`, `getBytesLength()`, `getBytes()` (returns `0` when stored length `> maxLen`), `putBytes()` (rejects `len == 0`)</li><li>Type-specific access: `getUChar()`, `putUChar()`, `getUShort()`, `putUShort()`, `getUInt()`, `putUInt()`, `getBool()`, `putBool()`</li><li>Namespace management & fault injection: `begin()` (rejects duplicate open; `readOnly = true` fails on uncreated namespace like `ESP_ERR_NVS_NOT_FOUND`), `end()`, `clear()`, `remove()` (returns `false` when key missing like `ESP_ERR_NVS_NOT_FOUND`), `beginFail`, `writeFail`, `writeFailAfter` (across `putBytes`/`remove`/`clear`), `mockZeroBytesLength`</li></ul> | `Preferences::resetStorage()` |
| `FS.h` / `LittleFS.h` | <ul><li>In-memory file table: `std::map<std::string, std::string>` with `generation` tracking across format/reset and refcounted open-handle tracking (`openFileCount`, `maxOpenFiles = 5`, asserted `== 0` in `tearDown()`)</li><li>Stream operations: `seek()` (`SeekSet`, `SeekCur`, `SeekEnd`, honoring `seekFailAfter`), `read()` (single-byte & Core 3.x `size_t` buffer returning `0` on I/O error, honoring `readFail` and `readFailAfter`), `println()`, `flush()`, `available()`, `size()`</li><li>Filesystem operations: `open()`, `remove()`, `rename()`, `exists()`, `begin(formatOnFail)`, `format()`, `end()`, plus `mountFail`, `writeFail`, `partialWriteFail`, `readFail`, `readFailAfter`, `seekFailAfter`, `formatFail`, `postFormatMountFail`, `removeFail`, `removeFailPath`, `openFailPath`, `renameFail`, `maxTotalBytes`, and `bufferedSize = true` default (pre-flush `VFSFileImpl::size()` emulation)</li></ul> | `LittleFS.reset()` |
| `Wire.h` | <ul><li>I2C address detection simulation via `detectedAddresses` vector plus multi-slave register-transaction map (`setSlaveHandlers`, 0-byte presence probe dispatch, `write()`, `requestFrom()`, `read()`) powering real DS3231 raw BCD and vendored `LiquidCrystal_I2C` PCF8574 tests without `#ifdef UNIT_TEST` in `src/`</li><li>`begin()`, `begin(int, int)` (tracked via `beginCalls` / `initialized` / `enforceInitialized`), `end()` (`endCalls`), `setTimeOut()` (recorded in `lastTimeoutMs`), `beginTransmission()`, `endTransmission()` return codes, plus Arduino-ESP32 Core 3.x `TwoWire::endTransmission()` uninitialized mutex-leak / deadlock emulation (`simulateCore3MutexLeak`, `mutexLeaked`, `deadlockDetected`)</li><li>Bus & slave reset: `reset()` (clears `_slaves`; `resetAllTestMocks()` re-registers active `RTC_DS3231` and resets `setI2cBusReady(true)`)</li></ul> | `Wire.reset()` (via `resetAllTestMocks()`) |
| `Print.h` | <ul><li>Minimal Arduino `Print` base class mock (`write(uint8_t)`, `write(const uint8_t*, size_t)` with Arduino-ESP32 short-circuit break on `0`, `print()`) enabling native compilation of `lib/LiquidCrystal_I2C`</li></ul> | Stateless |
| `LiquidCrystal_I2C.h` | <ul><li>20×4 character grid buffer (`screen[4][21]`, `getRow()`) with `_cols - 1` cursor clamping, `Wire.enforceInitialized` bus checks, and `#ifndef LiquidCrystal_I2C_h` guard allowing coexistence with real vendored `lib/LiquidCrystal_I2C` in `test_lcd`</li><li>Fault injection (`mockI2cError`, `lastError()`, `clearError()` across prints, `clear()`, `backlight()`, `noBacklight()`, `display()`, `noDisplay()`) and wire-init tracking (`init(bool)`, `initWireCalls`)</li><li>Call counters (`printCalls`, `clearCalls`) and state flags (`backlightState`, `displayState`)</li></ul> | `Display()` / `clear()` |
| `esp_littlefs.h` | <ul><li>ESP-IDF LittleFS format shim: `esp_littlefs_format(label)` formatting by explicit partition label even after `LittleFS.end()`</li></ul> | Tied to `LittleFS.reset()` |
| `esp_task_wdt.h` | <ul><li>Stateful WDT stubs: `esp_task_wdt_reset()`, `esp_task_wdt_reconfigure()` (`_mock_wdt_timeout_ms`), `esp_task_wdt_add()`, `esp_task_wdt_delete()` tracking `_mock_wdt_delete_calls`, `_mock_wdt_add_calls`, `_mock_wdt_reset_calls`, `_mock_wdt_reset_while_paused`, and `_mock_wdt_paused`</li></ul> | Reset in `resetAllTestMocks()` |
| `esp_timer.h` | <ul><li>64-bit monotonic microsecond timer stub: `esp_timer_get_time()` backed by `_mock_esp_timer_us` (advanced in lockstep by `delay()`, `delayMicroseconds()`, `advanceMockMillis()`, and `advanceMockMicros()`, surviving 32-bit `millis()` wraparound)</li></ul> | `_mock_esp_timer_us = 1000000LL` (via `resetAllTestMocks()`) |
| `driver/gpio.h`, `hal/gpio_ll.h`, `soc/gpio_struct.h` | <ul><li>ESP-IDF GPIO shims: `gpio_get_level()`, `gpio_set_level()` (pre-loads output latch directly before `pinMode()`), and IRAM-safe `gpio_ll_get_level(&GPIO, pin)` backed by `_mock_gpio`</li></ul> | Tied to `_mock_gpio` |

---

## 3. Test Suites Technical Reference

### `test_appstate`
* `test_struct_sizes_and_alignment`: Validates compile-time size and packed layout invariants (`sizeof(HistoryEntry) == 12`, `sizeof(RecoveryState) == 36` with `offsetof(RecoveryState, crc16) == 34`, `sizeof(AppConfigBlob) == 68` with `offsetof(AppConfigBlob, crc16) == 66`).
* `test_init_app_state_defaults`: Verifies `initAppState()` establishes default zone mappings, durations, disabled modes, and initial sentinel values.
* `test_mode_schedules_table`: Validates static `MODE_SCHEDULES` matrix against compile-time configuration defines (`INTENSO`, `MEDIO`, `FRACO`, `DESATIVADO`, `PERSONALIZADO`) and human-readable serial name helpers (`i2cDeviceName`, `serialTriggerName`, `serialModeName`).
* `test_calendar_and_custom_schedule_helpers`: Verifies shared `daysInMonth()`, `computeMinCustomSpacing()` (including 1-minute dead-time overhead for a single enabled zone), `sortCustomSlots()`, `hasCustomSlotOverlap()` (including midnight wrap), and `respaceCustomSlots()` (including trailing slot zeroing).

### `test_encoder`
* `test_encoder_click_debounce_and_single_trigger`: Verifies 50ms pushbutton debounce, single click emission per physical press, immunity to held buttons, and release transition handling.
* `test_encoder_rotation_delta_and_clamping`: Tests 4-state Gray-code quadrature detent tracking via ISR, delta consumption on read, and clamp-and-preserve arithmetic at ±127 bounds.
* `test_encoder_quadrature_bounce_and_emi_immunity`: Verifies 4-state Gray-code quadrature cancels rising-edge contact bounce, mid-detent bounce, narrow EMI spikes, and illegal 2-bit jumps without reversing or injecting steps.
* `test_encoder_begin_resets_isr_and_accepts_early_boot_pulse`: Verifies `begin()` binds `_inst`, clears stale deltas and quadrature accumulator, delays 50µs for `INPUT_PULLUP` settling, accepts immediate boot-time detents, logs a warning if the pushbutton is held LOW at startup, and verifies `~Encoder()` clears `_inst` cleanly on destruction.

### `test_lcd`
* `test_lcd_init_fast_abort_on_nack_and_wire_begin_control`: Compiles the real vendored `lib/LiquidCrystal_I2C/LiquidCrystal_I2C.cpp` against `Wire` slave handlers and verifies NACK fast-abort completes with zero `delay()`/`delayMicroseconds()` stalls, `init()`/`init(false)`/`oled_init()` never re-initialize `Wire`, and `init(true)` invokes `Wire.begin()` once.
* `test_lcd_init_4bit_sequence_commands_and_backlight_flag`: Reconstructs every 4-bit HD44780 nibble latched on `En` transitions to verify the exact HD44780 Figure 24 reset/init sequence (`0x30`, `0x30`, `0x30`, `0x20`, FunctionSet `0x28`, DisplayOff `0x08`, Clear `0x01`, EntryMode `0x06`, DisplayOn `0x0C`), DDRAM cursor addressing, text writes (`Rs=1`, `Rw=0`), and `LCD_BACKLIGHT` bit preservation across `backlight()`/`noBacklight()`.
* `test_lcd_mid_print_i2c_error_short_circuits_and_clear_error`: Injects an I2C failure mid-`print()` and verifies Arduino `Print` short-circuits immediately with zero extra I2C transactions for remaining characters, latches `lastError()`, and resumes cleanly after `clearError()`.
* `test_lcd_set_cursor_bounds_uninitialized_guard_and_create_char`: Verifies pre-`init()` (`_numlines == 0`) `setCursor()` safety, out-of-range row clamping to row 3 (`0x54`), RAM + `PROGMEM` `createChar()` CGRAM writes, and `init(false, false)` dark initialization (`LCD_DISPLAYOFF` without transient pixel flash).
* `test_lcd_state_rollback_on_i2c_error_preserves_backlight_and_display`: Verifies failed `noBacklight()`, `backlight()`, and `noDisplay()` I2C transfers roll back `_backlightval`/`_displaycontrol` so subsequent prints/commands after bus recovery preserve the real hardware state.
* `test_display_real_lcd_wire_integration_delta_fault_and_recover`: Compiles real `src/Display.cpp` against real vendored `lib/LiquidCrystal_I2C/LiquidCrystal_I2C.cpp` over `Wire` (`Wire.enforceInitialized = true`), verifying byte-level HD44780 DDRAM framing, zero-TX identical-frame dedup, character-span partial row deltas, 3-error recovery callback threshold, full 4-bit `recover()` shadow flush, and `backlightOff()`/`displayOff()` bit encoding.

### `test_rtclock`
* `test_eu_dst_winter_and_summer_months`: Tests DST state classification across non-boundary months.
* `test_eu_dst_march_transition_boundary`: Tests boundary conditions on the last Sunday of March (00:59:59 UTC = standard time; 01:00:00 UTC = daylight saving time).
* `test_eu_dst_october_transition_boundary`: Tests boundary conditions on the last Sunday of October (00:59:59 UTC = daylight saving time; 01:00:00 UTC = standard time).
* `test_utc_to_local_conversion`: Verifies offset computation (`TIMEZONE_OFFSET` and optional DST hour) and behavior when `auto_dst` is disabled.
* `test_rtclock_leap_year_dst_calculation`: Verifies algorithmic DST calculation and Sunday transition boundaries across leap years (e.g. 2028).
* `test_rtclock_year_end_rollover`: Tests calendar year-end boundary transitions (Dec 31 23:59:59 -> Jan 1 00:00:00) during UTC-to-local conversion.
* `test_rtclock_throttle_after_internal_set`: Verifies internal clock setting/recovery maintains the 30-second read throttle interval and prevents RTC bus saturation.
* `test_rtclock_local_to_utc_roundtrip_and_ambiguous_hour`: Verifies `localToUtc()` winter/summer round-trips and October fall-back repeated-hour disambiguation via `afterUtc`.
* `test_rtclock_midrun_begin_preserves_ram_and_restores_lost_power`: Verifies mid-run `begin()` (during I2C recovery) preserves valid RAM time and restores RTC hardware after power loss.
* `test_rtclock_refresh_local_time_on_dst_toggle`: Verifies immediate local hour recalculation when `auto_dst` is toggled.
* `test_rtclock_initial_lost_power_preserves_osf_and_rejects_invalid_set`: Verifies initial boot preserves DS3231 OSF when RAM is invalid and `set()` validates calendar bounds & hardware presence.
* `test_rtclock_hotplug_validates_reading_and_tracks_revision`: Verifies hotplug keeps `rtc_valid` false on invalid hardware dates and `set()` increments `revision()`.
* `test_rtclock_battery_warning_dedup_export_deferral_and_hotplug_logs`: Verifies `_batRecoveryWarned` deduplication across repeated 30s polls with persistent `lostPower()`, hardware poll deferral while CSV export is active (`_log_suspended`), zero-drift hotplug `revision()` preservation and `HOT_RESTORED`/`BAT_LOW` logs, and deduplicated `set()` logs.
* `test_rtclock_manual_revision_only_tracks_valid_sets`: Verifies `manualRevision()` increments only on valid `set()` calls (hardware and RAM fallback) and stays invariant on invalid dates, `begin()`, hotplug sync/OSF restore, and >300s clock drift.
* `test_rtclock_i2c_read_fail_blocks_spurious_adjust_and_hotplug_corrupt_guard`: Verifies failed I2C status/time reads do not trigger spurious `adjust()` writes or corrupt hotplug overwrites.
* `test_rtclock_battery_low_latch_periodic_recheck_and_clear`: Verifies `isBatteryLow()` latches on OSF, re-checks periodically, and clears cleanly once time is saved to hardware.
* `test_rtclock_adjust_verify_bcd_12h_0xff_and_no_sw_fallback`: Exercises real DS3231 raw Wire/BCD decoding (12-hour AM/PM conversion, `0xFF` floating-bus fault rejection vs genuine OSF), `_adjustAndVerify()` write-value verification (`<= 2 s`), `allowSwFallback = false` non-mutation on hardware failure, immediate post-`set()` poll suppression, and `suspended_until` `4102444799UL` clamping.
* `test_rtclock_osf_recovery_advances_sw_clock_before_restore`: Verifies mid-run DS3231 OSF recovery in `begin()`, hotplug `update()`, and periodic `update()` advances the software clock first so elapsed time is not lost when restoring hardware time, and verifies cold-boot `!rtc_valid -> valid` transitions increment `revision()`.
* `test_rtclock_failed_set_aligns_hotplug_retry_interval`: Verifies a failed hardware `set()` aligns `_lastReadMs` with `_lastRtcRetryMs` so hotplug recovery fires cleanly after 30 s without slipping to ~60 s.
* `test_rtclock_hotplug_osf_restore_reanchors_sw_clock`: Verifies hotplug OSF restoration re-anchors the software clock to the verified hardware UTC timestamp.
* `test_rtclock_begin_osf_restore_accepts_valid_utc_across_year_2100_local`: Verifies mid-run OSF restoration succeeds when valid UTC time maps to local year 2100 under positive `TIMEZONE_OFFSET`.
* `test_rtclock_set_clears_consec_errors_and_update_osf_bounds`: Verifies successful `set()` clears `_consecErrors` and periodic OSF recovery validates clock bounds.
* `test_rtclock_software_clock_clamps_at_2099_max_valid`: Verifies `_incrementSoftwareClock()` advances normally up to `UNIX_MAX_VALID` (2099-12-31 23:59:59 UTC) and clamps cleanly without overflowing past 2099.
* `test_rtclock_fallback_placeholder_respects_timezone_offset`: Verifies all cold-boot `!wasValid` fallback paths (missing RTC, OSF out-of-range, `!readOk`, invalid non-OSF date) immediately align `gState.now` to `TIMEZONE_OFFSET`, while repeated `begin()` during I2C recovery preserves elapsed software-clock uptime.
* `test_rtclock_osf_out_of_range_bcd_begin_fallthrough_and_local_to_utc_clamp`: Verifies valid-BCD out-of-range fields under OSF report chip-present + `batteryLow`, invalid `prevTime` under OSF does not fall through to `commitUtc()`, and `localToUtc()` / `refreshLocalTime()` clamp epoch-zero and `UNIX_MAX_VALID` bounds.
* `test_rtclock_p2_recovery_throttle_eosc_clear_and_dst_pass2_disambiguation`: Verifies `RTClock::onRecoveryThrottled()` preserves `_found` and retries bus recovery after the 10 s throttle, `_adjustAndVerify()` clears DS3231 `/EOSC` (`0x0E` bit 7) via checked `Wire` transactions, and `RTClock::set()` disambiguates EU DST fall-back Pass 2 against `oldUnixUTC`.
* `test_rtclock_hotplug_throttled_recovery_retries_on_next_poll`: Verifies `_pollHotplug()` preserves `_hotplugMisses = 9` when shared I2C recovery is throttled so the next 30 s poll retries immediately instead of waiting another 5 minutes.
* `test_rtclock_single_read_emi_jump_rejected_and_confirmed_jump_accepted`: Verifies single-read EMI BCD corruption jumping >60 s on an already-valid clock is rejected via confirmation re-read (`_confirmTimeJump()`), while a persistent/confirmed >60 s shift is accepted.

### `test_scheduler`
* `test_scheduler_medio_next_slot`: Slot selection for 2-slot daily schedule across morning, midday, and night rollovers.
* `test_scheduler_intenso_next_slot`: Slot selection for 3-slot daily schedule.
* `test_scheduler_desativado_returns_false`: Asserts `computeNext` returns `false` and zeroes output when automatic watering is disabled.
* `test_scheduler_custom_every_x_days`: Multi-day interval calculations (`EVERY_X_DAYS`) against arbitrary reference day epochs.
* `test_scheduler_cycle_expired_check`: Hard maximum duration validation (`RECOVERY_MAX_AGE_S` 2h limit), backwards clock detection, and next-cycle overlap safety gaps.
* `test_scheduler_suspension_auto_wake`: Verifies automatic clearance of `gState.suspended` when `now.unix >= suspended_until`.
* `test_scheduler_month_end_and_leap_year_rollover`: Calendar arithmetic across Jan 31 → Feb 1, Feb 28 → Mar 1 (non-leap year), and Feb 28 → Feb 29 (leap year 2028).
* `test_scheduler_on_mode_changed_immediate_update`: Verifies instant recomputation of `next_hour`/`next_min` when the operating mode changes.
* `test_scheduler_fraco_next_slot`: Verifies single-slot daily schedule (08:00) slot selection before and after the trigger point.
* `test_scheduler_dow_mask`: Verifies custom day-of-week mask scheduling (e.g. Mon/Wed/Fri) with rollover to subsequent scheduled days.
* `test_scheduler_dst_fallback_duplicate_block`: Verifies 2-hour duplicate suppression guard prevents duplicate auto-cycles during autumn DST fallback.
* `test_scheduler_on_watering_done_advances_slot`: Verifies that cycle completion notification immediately recomputes and advances `next_hour`/`next_min` to the subsequent slot.
* `test_scheduler_exact_minute_boundary`: Asserts that `computeNext` evaluates boundary minutes (e.g. 08:00:00) as already triggered and selects the subsequent slot.
* `test_scheduler_on_watering_done_does_not_skip_adjacent_minute_slot`: Verifies completing a cycle at `07:59:15` does not skip an upcoming `08:00` slot.
* `test_scheduler_cycle_expired_bounds_and_overflow_safety`: Verifies `isCycleExpired()` rejects zero or out-of-range `remaining_duration_sec` without `uint32_t` wraparound.
* `test_scheduler_last_triggers_persist_across_reboot`: Verifies `sched_tr` NVS persistence blocks duplicate DST fallback triggers across reboots.
* `test_scheduler_clock_set_clears_last_triggers`: Verifies `rtclock.manualRevision()` changes clear cached/persisted trigger locks when time is set manually.
* `test_scheduler_recovery_max_age_2h`: Verifies absolute `RECOVERY_MAX_AGE_S` (7200s / 2h) expiration ceiling (`+1s` boundary), minute-based `TXT_LOG_SCHED_REC_DUR` logging, and quiet `onModeChanged(false)` refresh.
* `test_scheduler_catchup_*` (16 isolated tests): Verifies 30-min missed-slot catch-up (`boot_within_grace_window`, `blocked_by_persisted_trigger_on_reboot`, `skipped_past_grace_window`, `suppressed_by_manual_clock_set`, `midnight_wrap`, `dst_spring_forward_skipped_slot`), exact `1800s`/`1801s` boundary, continuous 1-min wall jump (`120s`), clock-set / `onModeChanged()` suppression, invalid-RTC / active-recovery / `MAX_RECOVERY_RETRIES` guards, post-suspension suppression, DST fall-back boundary & 2nd-pass block, DST spring-forward bounds & pre-transition guard, `DOW_MASK` & `EVERY_X_DAYS` midnight wraps, and dense custom slot newest selection + overlap guard.
* `test_scheduler_non_manual_rtc_revisions_preserve_triggers`: Verifies forward `>300 s` RTC drift, transient I2C glitch + hotplug OSF restore during October DST fall-back, and cold-boot delayed RTC hotplug all preserve `sched_tr` without double-watering.
* `test_scheduler_spring_forward_next_unix_no_zones_and_same_min_jump`: Verifies `getNextCycleUnix()` matches `_tryCatchUp()` spring-forward transition instant (`01:00 UTC`), disabled-zones exact-minute slots do not persist `sched_tr`, and exact 60-min mid-minute jumps evaluate immediately.
* `test_scheduler_setup_guard_dst_fallback_next_and_start_bounds`: Verifies `!gState.setup_done` inhibits automatic scheduling and catch-up during the Setup Wizard, `computeNext()` skips a slot already fired within 2h during October DST fall-back, and `isCycleExpired()` rejects out-of-range `start_unix` (`< 2020` / `> 2099`) safely.
* `test_scheduler_cycle_expired_respects_suspension_and_zero_zones`: Verifies `isCycleExpired()` ignores overlap/safety-gap checks against automatic slots that are suppressed by active suspension or disabled zones (`!hasEnabledZones()`), while still enforcing gaps against the first active post-suspension slot.
* `test_scheduler_collision_defers_after_test_and_custom_runs`: Verifies slots missed during `TEST` or `CUSTOM` runs defer across minute rollovers and catch up immediately once watering ends (or latch the skipped-slot indicator if >30 min elapsed).
* `test_scheduler_collision_manual_sets_skipped_indicator_no_double_water`: Verifies full `MANUAL` runs overlapping an `AUTO` slot mark `_lastTriggerUnix` (preventing double watering), latch the skipped-slot indicator, and clear it on the next `AUTO` run.
* `test_scheduler_dst_catchup_collision_and_superseded_defer_logging`: Verifies spring-forward DST catch-up collisions defer after `TEST`/`CUSTOM` or latch the skipped indicator on `MANUAL`, and consecutive `CUSTOM` collisions log superseded deferred slots.
* `test_scheduler_compute_next_october_dst_fallback_second_pass`: Verifies `computeNext()` orders Pass-1, Pass-2, and post-transition slots accurately during October EU DST fall-back.
* `test_scheduler_begin_preserves_custom_collision_catchup_after_blackout`: Verifies `Scheduler::begin()` preserves deferred catch-up when resuming an interrupted `CUSTOM` cycle across an un-triggered `AUTO` slot.
* `test_scheduler_setup_incomplete_does_not_persist_custom_ref_day`: Verifies `begin()` and `refreshNext()` never mutate `custom_ref_day` or write NVS while `!gState.setup_done`.
* `test_scheduler_backward_rtc_resync_does_not_retrigger_or_false_skip`: Verifies symmetric `_isSlotDup()` prevents re-triggering or false skipping when an RTC resync pulls the clock slightly backward.
* `test_scheduler_dst_fallback_catchup_no_self_collision_and_no_phantom_shadow`: Verifies tentative `_lastTriggerUnix` marking during Pass-1 catch-up prevents self-collision with Pass 2.
* `test_scheduler_refresh_next_before_dst_spring_forward_preserves_catchup`: Verifies `refreshNext()` seeds `_prevLocalWallUnix` so DST spring-forward catch-up still fires across an imminent transition.
* `test_scheduler_suspension_expiry_stamps_suppressed_slots_across_reboot`: Verifies suspension expiry stamps suppressed slots in NVS so a subsequent reboot cannot retroactively catch them up.
* `test_scheduler_explicit_stop_cancels_deferred_collision_catchup`: Verifies manual `stop()` cancels any deferred collision catch-up, sets the skipped-slot indicator, and stamps the slot against reboot catch-up.
* `test_scheduler_mode_change_stamps_recent_slots_and_preserves_custom_dst_guard`: Verifies `onModeChanged()` stamps recently elapsed slots and carries over per-slot `(hour, min)` DST guards across unrelated custom edits and mode switches.
* `test_scheduler_cross_midnight_dup_and_dst_mid_hour_suspension_expiry`: Verifies cross-midnight `_isSlotDup()` checks on `dayOffset == 1`, DST fall-back mid-hour suspension expiry suppressing Pass-1 boot catch-up while still allowing Pass 2 to fire, and no NVS `sched_tr` writes on clock set while `!setup_done`.
* `test_scheduler_dst_fallback_pass2_catchup_after_outage_and_custom_ref_midnight`: Verifies Pass-2 boot catch-up after an outage spanning DST fall-back suspension expiry and `custom_ref_day` midnight anchoring across `EVERY_X_DAYS` schedules.
* `test_scheduler_compute_next_custom_1day_dup_skip_cycle_expired_and_collisions`: Verifies `computeNext()` skips duplicate 1-day custom slots across midnight, `isCycleExpired()` guards, and consecutive collision handling.
* `test_scheduler_p2_dst_suppressed_persists_reboot_and_is_cycle_expired`: Verifies persisted DST Pass-1 suppressions (`sched_sup`) survive reboot without firing Pass 1 or blocking Pass 2, and `computeNext()` / `isCycleExpired()` respect persisted Pass-1 suppressions.
* `test_scheduler_p2_direct_fire_stamps_catchup_post_susp_hotplug_midnight_and_collision`: Verifies direct `AUTO` fires stamp earlier catch-up window slots, post-suspension RTC hotplug recovers missed post-expiry slots, `{0xFF, 0xFF}` `_lastTriggerSlot` sentinel avoids midnight `{0, 0}` collisions, and abandoned deferred collisions are stamped cleanly.
* `test_scheduler_dst_fallback_long_custom_collision_preserves_pass2_and_catchup_stamps_older_slots`: Verifies long `CUSTOM` collisions spanning EU DST fall-back preserve Pass 2 without premature double-stamping and catch-up fires stamp older missed slots in the window.
* `test_scheduler_dst_fallback_manual_collision_blocks_pass2`: Verifies a `MANUAL` watering collision during EU DST fall-back Pass 1 marks the slot so Pass 2 does not double-water an hour later.

### `test_storage`
* `test_storage_export_hex_length_and_format`: Verifies exported string length equals `sizeof(AppConfigBlob) * 2` (136 hex chars for NVS v6 + CRC16) with valid uppercase hexadecimal representation.
* `test_storage_export_and_import_roundtrip`: End-to-end serialization and deserialization integrity across state, schedules, and zone durations.
* `test_storage_import_rejects_invalid_inputs`: Defensive rejection of null pointers, incorrect lengths, non-hex characters, and out-of-bounds mode enumerations.
* `test_storage_recovery_state_roundtrip`: Verifies persistence and recovery of packed `RecoveryState` binary struct.
* `test_storage_recovery_state_rejects_legacy_size_ver_bool_and_crc_bitflip`: Verifies `loadRecoveryState()` rejects legacy 34-byte pre-CRC blobs without mutating caller state, wrong schema versions, invalid `active` boolean bytes, and 1-bit CRC-16 flips.
* `test_storage_save_and_load_persistence`: Verifies NVS flash persistence cycle via the simulated Preferences backend.
* `test_storage_rejects_corrupted_boolean_bytes`: Validates `_blobHasValidBooleans` rejection when boolean bytes exceed value 1.
* `test_storage_duration_clamping_on_import`: Verifies `importConfigHex()` rejects bad CRC16, strictly rejects durations > 20 minutes even with valid CRC, and rejects imports while watering is active.
* `test_storage_import_rejects_version_mismatch`: Verifies defensive rejection of hex imports containing unrecognised binary schema versions.
* `test_storage_clear_wipes_all`: Verifies that `storage.clear()` purges the NVS namespace and causes subsequent loads to fail cleanly.
* `test_storage_history_cache_persistence`: Validates direct NVS persistence and retrieval of `HistoryEntry` RAM cache buffers and line counts.
* `test_storage_dormant_custom_overlap_auto_respaced_vs_active_rejected`: Verifies dormant `PERSONALIZADO` slot overlaps are auto-respaced on load when another mode is active, while active `PERSONALIZADO` overlaps are rejected.
* `test_storage_zero_duration_normalizes_enabled_false`: Verifies `save()` keeps in-memory `gState` untouched while persisting `enabled=false` for zero-duration zones on load.
* `test_storage_nvs_load_crc_rejection_and_clamping`: Verifies `load()` rejects CRC mismatches while still defensively clamping valid-CRC out-of-range stored durations.
* `test_storage_history_blob_atomic_and_filesize`: Verifies atomic CRC16 `hblob` persistence (`lineCount`, `fileSize`), `hasHistoryData()`, and corruption rejection.
* `test_storage_last_triggers_roundtrip`: Verifies `sched_tr` timestamp array persistence and erasure on `clear()`.
* `test_storage_clear_guard_invalid_hist_cache_and_respace_logs`: Verifies `storage.clear()` failure guard when NVS is uninitialized, `loadHistoryCache()` invalid-header warning (`TXT_LOG_NVS_HIST_INV`), and dormant custom slot auto-respace warning (`TXT_LOG_NVS_CUSTOM_RESPACED`).
* `test_storage_backlight_upper_bound_import_and_load`: Verifies `importConfigHex()` rejects `backlight_timeout_ms > 3600000UL` (unless `BACKLIGHT_TIMEOUT_NEVER`) and `load()` defensively falls back to `120000UL`.
* `test_storage_begin_idempotent_oversized_blobs_write_rollback_and_range_clamp`: Verifies idempotent `Storage::begin()`, `Preferences::beginFail` handling, oversized NVS blob (`> sizeof(struct)`) mismatch detection via `getBytesLength()`, atomic RAM rollback on `writeFail` during `importConfigHex()`, and defensive `load()` clamping for `suspended_until`/`custom_ref_day`.
* `test_storage_dual_slot_ping_pong_backup_and_legacy_compat`: Verifies dual-slot `cfg`/`cfg_b` ping-pong sequencing, automatic fallback when the newer slot is corrupted, legacy raw `cfg` backwards compatibility and NVS v5→v6 migration, `ConfigLoadResult` classification (`EMPTY`, `CORRUPT`, `VERSION_MISMATCH`, `OK`), and `configLoadFailed()` signaling.
* `test_storage_dedup_checks_slot_crc_and_max_seq_on_backup_fallback`: Verifies `save()` checks `slot_crc16` before skipping unchanged writes, and `load()` adopts the maximum valid-envelope sequence across both slots when falling back to backup.
* `test_storage_retry_exponential_backoff_and_recovery_log`: Verifies failed NVS config saves escalate through exponential backoff (`5 s -> 30 s -> 5 min`), signal `hasPersistentSaveError()`, avoid repeated `LOG_E` spam, and log `TXT_LOG_NVS_RECOVERED` upon succeeding.
* `test_storage_rejects_and_sanitizes_pre_2020_suspended_until`: Verifies `importConfigHex()` rejects and `load()` sanitizes out-of-range pre-2020 `suspended_until` timestamps.
* `test_storage_disabled_mode_clears_suspension_on_load_and_import`: Verifies `DESATIVADO` mode clears stale `suspended`/`suspended_until` state on NVS load and hex import.
* `test_storage_triggers_retry_exponential_backoff_and_flush`: Verifies failed `sched_tr` writes retry with exponential backoff in `Storage::update()` and flush immediately via `flushPendingTriggers()`.
* `test_storage_unopened_nvs_surfaces_persistent_save_error`: Verifies unopened NVS (`!_ready`) immediately surfaces `hasPersistentSaveError()` and retries reopening the namespace on backoff.
* `test_storage_deferred_reopen_no_underflow_seq_seed_and_fail_closed_history`: Verifies deferred NVS reopen avoids `uint32_t` backoff underflow when flash ops advance `millis()`, seeds `_configSeq` from existing flash slots, and fails closed on history cache queries when NVS is unopened.
* `test_storage_defers_triggers_behind_pending_cfg_and_try_reopen`: Verifies `saveLastTriggers()` defers flash writes while `_savePending` is true (preserving `cfg`-before-`sched_tr` ordering) and `tryReopen()` recovers NVS handles from `!_ready`.
* `test_storage_p2_has_history_fail_closed_is_key_and_suppressed_triggers_roundtrip`: Verifies `hasHistoryData()` fails closed via `isKey(KEY_HBLOB)` when `getBytesLength()` returns `0`, and `sched_sup` persists/round-trips alongside `sched_tr`.
* `test_storage_factory_reset_pending_states_and_guards`: Verifies two-phase factory-reset NVS intent (`rst_p` states `RST_PENDING_ALL` / `RST_PENDING_HIST`), fail-closed config/trigger/recovery/history readers under pending reset, `clearDataKeysKeepHistoryWipe()` downgrade preserving Setup Wizard writes, `clearHistoryWipePending()` idempotency, auto-downgrade on `save()`, and fail-safe `!_ready` queries.
* `test_storage_import_reopens_nvs_and_load_heals_single_slot`: Verifies `importConfigHex()` reopens NVS when `!_ready` and single-slot boot configs schedule mirror self-healing.
* `test_storage_boot_mirror_heal_does_not_block_sched_tr_persistence`: Verifies boot mirror/migration self-heal (`_healPending`) does not block `saveLastTriggers()` / `flushPendingTriggers()` from persisting `sched_tr`, while true dirty saves (`_savePending`) continue to defer triggers.

### `test_history`
* `test_history_entry_to_line_format`: Validates ISO 8601 formatting (`YYYY-MM-DDTHH:MM,<trigger>,d0,d1,d2,d3`) across `AUTO` ('A'), `MANUAL` ('M'), and `CUSTOM` ('C') triggers.
* `test_history_line_to_entry_valid`: Validates parsing of standard CSV lines into `HistoryEntry` records.
* `test_history_line_to_entry_rejects_corrupted`: Validates rejection of invalid dates, out-of-bounds months (>12), hours (>23), minutes (>59), and non-standard delimiters.
* `test_history_record_and_read_last`: Verifies RAM cache FIFO ordering, line count tracking, and exclusion of `TEST` ('T') triggers.
* `test_history_rotation_triggered_at_capacity`: Verifies that exceeding `HISTORY_MAX_ENTRIES` (1500) initiates asynchronous rotation, discarding `HISTORY_MAX_ENTRIES / 10` oldest records while retaining latest.
* `test_history_rejects_missing_columns`: Validates strict rejection of CSV lines with fewer than `NUM_ZONES` duration columns or missing required timestamps/triggers.
* `test_history_cache_fifo_eviction`: Verifies that recording beyond `HISTORY_DISPLAY` (3) entries evicts the oldest entry in the RAM cache while maintaining correct temporal ordering.
* `test_history_deferred_queue_when_busy`: Verifies multi-entry (3-item) deferred records queued while disk rotation or export is active drain completely in FIFO order via `history.update()` without stranding entries #2/#3.
* `test_history_export_stream`: Verifies streaming export state machine, serial line emission, and return to idle.
* `test_history_guarded_format_on_mount_failure`: Verifies that LittleFS mount failure refuses destructive reformatting (`formatOnFail`) when cached historical entries exist in NVS storage.
* `test_history_line_to_entry_negative_and_overflow_bounds`: Verifies negative hour/minute rejection, `[0, 255]` clamping on zone durations, and null buffer safety on `readLast()`.
* `test_history_rotation_write_failure_preserves_original_file`: Verifies LittleFS write failures during rotation abort `rename()` and preserve the existing `/history.csv`.
* `test_history_corrupted_nvs_cache_rebuilds_from_fs`: Verifies corrupted NVS cache entries fall back to rebuilding the cache from LittleFS.
* `test_history_begin_detects_truncated_file_via_filesize`: Verifies `hblob` `fileSize` mismatch forces LittleFS cache rebuild.
* `test_history_pending_record_persisted_and_replayed_across_rotation`: Verifies deferred records persist to `/hist_pend.txt` during rotation, dynamic over-capacity trimming, and startup replay.
* `test_history_rejects_test_trigger_and_long_corrupt_line`: Verifies `'T'` trigger exclusion in `_lineToEntry()` and overlong line discarding in `_populateCache()`.
* `test_history_rotation_double_fail_export_suppression_and_guards`: Verifies `TXT_LOG_HIST_SKIP_NO_RTC` when `!rtc_valid`, `clear()`/`startExport()` boolean guards when `!_ready`, rotation fallback double-failure logging `TXT_LOG_HIST_FILE_ERR` without false `ROT_OPEN_FAIL`, and deferred `record()` during CSV export emitting info-only suppression summary (`TXT_LOG_EXPORT_SUPPRESSED_INFO`).
* `test_history_rotation_read_failure_preserves_original_file`: Verifies mid-rotation LittleFS read failures abort `rename()` and preserve the original `/history.csv`.
* `test_history_periodic_remount_and_force_repair`: Verifies 24h non-destructive LittleFS remount retry in `History::update()` while preserving NVS history data and explicit repair via `clear(true)`.
* `test_history_remount_watering_guard_and_clear_edge_cases`: Verifies 24h remount deferral while `gState.watering.active`, unconditional cleanup of orphaned `/hist_tmp.csv` on `clear()`, `clear(true)` `LittleFS.end()+format()` fallback when `remove()` fails while mounted, and `TXT_LOG_HIST_FORMAT_FAIL` logging on permanent format failure.
* `test_history_buffered_filesize_partial_writes_rotation_tail_and_strict_csv`: Verifies post-close `fileSize` accuracy under ESP32 buffered-stdio emulation (`LittleFS.bufferedSize`), partial-write rejection (`partialWriteFail`), rotation tail preservation when file exceeds `_lineCount`, and strict calendar/delimiter CSV parsing.
* `test_history_partial_write_isolation_pending_dedup_corrupt_settle_export_overflow_and_tail_fallback`: Verifies newline isolation after unterminated partial writes, post-rename `/hist_pend.txt` deduplication on reboot, corrupt-only file NVS rebuild-loop settlement (`_lineCount == 0`), overlong (`>= LINE_BUF`) line discard during serial CSV export, `_populateCache()` full-file fallback past >512 bytes of tail corruption, and rename-only failure recovery (`LittleFS.renameFail`).
* `test_history_clear_failure_preserves_pending_and_calendar_validation`: Verifies failed non-forced `clear(false)` preserves `/hist_pend.txt` when `/history.csv` removal fails (and restores RAM cache when aborting mid-rotation), validates strict calendar dates in `record()` (rejecting Feb 30), and allows `requireLiveRtc = false` pre-validated blackout partial records when `!gState.rtc_valid`.
* `test_history_rotation_finishing_pending_read_failure_preserves_entries`: Verifies `/hist_pend.txt` read failures during rotation `FINISHING` fall back to RAM `_rotPendingLine` for single entries, preserve `/history.csv` + `/hist_pend.txt` when prior pending entries exist, and never delete `/hist_pend.txt` on boot replay read errors.
* `test_history_export_stall_timeout_recovers_logs_and_deferred_queue`: Verifies a Serial TX buffer stall lasting `EXPORT_STALL_TIMEOUT_MS` (15 s) cleanly aborts CSV export, clears `_log_suspended`, logs `TXT_LOG_HIST_EXPORT_TIMEOUT`, and drains deferred history records.
* `test_history_corrupt_rotation_preserves_valid_and_multi_pending_dedup`: Verifies rotation scrubs corrupt lines without consuming the valid-record discard budget and deduplicates multi-entry pending journals.
* `test_history_export_backpressure_fallback_revision_and_reboot_pending_flush`: Verifies chunked Serial export backpressure yields without dropping bytes, fallback cache rebuilds bump `revision()`, and reboot flushes deferred entries.
* `test_history_finishing_partial_pend_read_err_reboot_close_and_count_clamp`: Verifies partial pending read errors during rotation `FINISHING`, stream cleanup on reboot flush, and line-count clamping.
* `test_history_clear_force_guard_during_watering_wdt_balance_and_chunk_yield`: Verifies `clear(true)` blocks while watering is active, balances TWDT pause/resume around LittleFS format, and yields per rotation chunk.
* `test_history_rotation_dedups_prior_pending_and_footer_backpressure`: Verifies `_mergePendingIntoRotation()` deduplicates prior committed pending entries and `ExportState::FOOTER` enforces Serial TX backpressure and stall timeout.
* `test_history_clear_partial_unlink_resyncs_cache_and_persist_nvs_opt`: Verifies non-forced `clear(false)` resyncs RAM/NVS cache on partial unlink failures and `clear(true, false)` skips redundant NVS writes.
* `test_history_pending_buffered_enospc_and_populate_cache_zeroing`: Verifies `_appendPendingLine()` detects buffered flush/close ENOSPC via file-size check and `_populateCache()` unconditionally zeroes `_cache[]` on empty/failed reads.
* `test_history_rotation_preserves_duplicate_newline_in_merge_and_fallback`: Verifies tail-overlap dedup never consumes a newly appended `newLine` matching the tail of `/history.csv` during rotation merge or rename-failure fallback.
* `test_history_reboot_flush_reclaims_tmp_before_journaling_and_skips_doomed_rotation`: Verifies `flushDeferredBeforeReboot()` unlinks `/hist_tmp.csv` before journaling pending entries on tight flash and avoids starting doomed rotations at capacity.
* `test_history_over_8_pending_dedup_corrupt_cache_resync_canonical_export_and_rot_backoff`: Verifies `>8` pending entry dedup via `prevValidPend`, RAM cache resync after corrupt-line scrubbing, canonical CSV export formatting, rotation failure backoff, and zeroing RAM state when forced-clear `format()` fails.
* `test_history_force_clear_unready_still_wipes_mountable_fs_and_fail_closed_nvs`: Verifies `clear(true)` on an unready FS still wipes/reformats mountable LittleFS and handles fail-closed unopened NVS safely.
* `test_history_mounted_format_nvs_clear_early_rot_backoff_and_valid_line_count`: Verifies mounted `clear(true, true)` clears NVS `hblob` when `format()` succeeds but post-format `begin(false)` fails (while preserving `hblob` if `format()` fails), early `_rotateAndAppend()` open failures arm rotation backoff, and `_countLines()` counts only `_lineToEntry()`-valid records.
* `test_history_rebuild_read_error_does_not_poison_nvs_hblob`: Verifies `_lineToEntry()` strictly rejects torn/truncated CSV rows and negative/out-of-range durations, and single-pass `_rebuildIndexFromDisk()` refuses to poison NVS `hblob` on transient read errors.
* `test_history_p2_pending_truncate_fallback_and_large_partial_replay_dedup`: Verifies failed `/hist_pend.txt` unlink truncates the journal (`"w"`) to prevent stale replay and `>8` pending entry partial-replay deduplication scans from the latest matched tail line.
* `test_history_clear_out_wiped_backoff_and_pending_reset_enforcement`: Verifies `clear(..., &wiped)` distinguishes post-format remount failures from format failures, updates `_lastMountRetryMs` on format failures, detects `/hist_pend.txt`/`/hist_tmp.csv`/deferred queue in `hasFileData()`, and enforces pending factory-reset history wipes in `begin()`/`clear()` (preserving backoff, respecting watering guard, and failing closed when clearing `rst_p` fails).
* `test_history_flush_deferred_before_reboot_resets_export_suppression_counters`: Verifies `flushDeferredBeforeReboot()` reuses `_resetExportState()` so log-suppression counters and export error flags reset cleanly alongside closing `_exportFile`.
* `test_history_populate_cache_reports_seek_failure`: Verifies `_populateCache()` checks `f.seek()` and propagates seek errors cleanly.
* `test_history_rotation_backoff_preserves_pending_fifo_order`: Verifies rotation-backoff fallback replays existing `/hist_pend.txt` entries first (or queues new records behind them when replay fails) so history remains strictly FIFO.
* `test_history_read_tail_lines_fails_closed_on_seek_and_read_error`: Verifies `_readTailLines()` fails closed on `seek()` and `read()` errors and propagates `tailReadErr` to `_resolvePendingSkip()` without duplicating pending records.

### `test_terminal`
* `test_terminal_help_command`: Help menu formatting and command presence.
* `test_terminal_status_command`: Real-time system report formatting via Serial stream.
* `test_terminal_stop_command`: Verifies `stop` command immediately aborts active watering cycles via `WateringController` and reports idle status when inactive.
* `test_terminal_set_time_command`: Time parsing, clock update, and RTC validity flag assignment.
* `test_terminal_clear_history_confirmation_flow`: Interactive confirmation state machine (`y` proceeds to wipe).
* `test_terminal_clear_history_cancellation`: Interactive confirmation abort (`n` leaves history intact).
* `test_terminal_ansi_arrow_keys_filtered`: Verifies terminal line editor processes ANSI cursor sequences without leaking raw escape bytes into command buffer.
* `test_terminal_buffer_overflow_protection`: Verifies lines exceeding 256 bytes trigger buffer overflow protection and reset safely across chunked 64-byte update cycles.
* `test_terminal_reboot_command`: Verifies `reboot` command triggers `ESP.restart()`.
* `test_terminal_i2c_scan_command`: Verifies address reporting across simulated I2C devices.
* `test_terminal_export_and_import_config_commands`: Verifies CLI configuration export to hex, chunked input parsing of `import_config`, UI synchronization, and validation error messages.
* `test_terminal_export_history_command`: Verifies CLI history export command behavior on empty and populated logs.
* `test_terminal_unknown_and_case_insensitive_commands`: Verifies unknown command dispatch, case insensitivity (`HeLp`), and whitespace tolerance.
* `test_terminal_set_time_rejects_trailing_garbage_and_plus_sign`: Verifies `set_time` rejects trailing characters, `+` prefixes, and >4-digit years.
* `test_terminal_status_truthful_when_rtc_invalid`: Verifies `status` reports suspended/awaiting-RTC states truthfully when `!gState.rtc_valid`.
* `test_terminal_reboot_deenergizes_active_relays_preserving_recovery`: Verifies `reboot` forces active relay pins to `RELAY_OFF` while preserving NVS `RecoveryState`.
* `test_terminal_pending_clear_expires_and_ctrl_c_clears_overflow`: Verifies 30s expiration of pending `clear_history` prompts and Ctrl+C recovery from overflow ignore mode.
* `test_terminal_import_active_guard_setup_sync_and_set_time_strict`: Verifies active-watering `import_config` rejection, `syncSetupState()` dispatch, strict `set_time` syntax parsing, and `refreshClockEditors()`.
* `test_terminal_midline_batch_coalesces_tail_redraw`: Verifies contiguous mid-line inserts coalesce into a single `\033[K` tail redraw.
* `test_logging_standardized_format_and_seconds_precision`: Verifies standardized `[timestamp] [LEVEL] [Component] message` formatting across uptime/RTC clocks, second-precision timestamps, `LOG_LEVEL` filtering, and exact 255-char `...` truncation cap.
* `test_logging_export_suppression_summary_and_human_modes`: Verifies CSV export log suppression counters, warning/error tracking, human-readable mode names, and the post-export suppression summary log.
* `test_terminal_sw_clock_status_pipelined_export_and_wipe_failure`: Verifies software-clock `status` (`TXT_TERM_STAT_RTC_SW`, no raw Unix timestamp), blocked `export_history` not printing `TXT_LOG_START_EXPORT`, pipelined `export_history\nstatus\n` input draining without corrupting CSV output, info-only export suppression summary, and `clear_history` failure / `clear_history force` LittleFS repair.
* `test_terminal_status_reports_and_clears_rtc_battery_warning`: Verifies `status` displays `TXT_TERM_STAT_RTC_BAT` when RTC battery failure is latched and clears it once hardware time is saved.
* `test_terminal_clear_history_force_args_timeout_and_empty_repair`: Verifies invalid `clear_history` argument rejection (`TXT_TERM_ERR_CLEAR_HIST_ARGS`), `--force` alias, `n` cancellation & 30s expiration resetting `_pendingClearForce`, and `clear_history --force` repair on an already-empty mounted FS.
* `test_terminal_export_history_unmounted_fs_reports_unavailable`: Verifies `export_history` on unmounted FS reports unavailability rather than empty history.
* `test_terminal_i2c_scan_rejected_while_watering_active`: Verifies `i2c_scan` is rejected with warning while watering is active.
* `test_terminal_reboot_during_setup_does_not_go_idle`: Verifies `reboot` during Setup Wizard preserves NVS atomicity without calling `goIdle()`.
* `test_terminal_status_shows_full_next_date_and_setup_standby`: Verifies `status` prints full `YYYY-MM-DD HH:MM` next watering date and setup standby when `!setup_done`.
* `test_terminal_expired_clear_history_appends_blank_line`: Verifies expired `clear_history` prompt appends blank-line spacing.
* `test_terminal_set_time_reports_effective_dst_gap_and_utc_range_rejection`: Verifies `set_time` reports the normalized effective local time across spring-forward DST gaps and prints `TXT_TERM_ERR_YEAR` without claiming software-clock fallback when UTC conversion falls outside `[2020..2099]` under non-zero `TIMEZONE_OFFSET`.
* `test_terminal_import_config_clears_expired_suspension_immediately`: Verifies `import_config` clears already-expired `suspended_until` timestamps immediately in RAM and NVS while preserving future suspensions.
* `test_terminal_ansi_control_abort_and_zero_zones_status`: Verifies ANSI escape parser aborts cleanly on C0 control chars (`Ctrl+C`, `\r`, `\n`), absorbs ECMA-48 CSI final bytes (`0x40..0x7E`, e.g. `F1`–`F4`/backtab), and `status` reports `TXT_TERM_STAT_NO_ZONES` when all zones are disabled.
* `test_terminal_lone_esc_preserves_next_char`: Verifies a lone `ESC` followed by a normal character (e.g. `ESC` + `h`) or delayed `[`/`O` (>50 ms) does not swallow the subsequent character, while real `ESC O H` still executes cursor Home.
* `test_terminal_status_reports_config_lost_and_skipped_slot`: Verifies `status` reports both `TXT_TERM_STAT_CFG_LOST` after total NVS config load failure and `TXT_TERM_STAT_SKIPPED` after a `MANUAL` collision skips a scheduled slot.
* `test_terminal_enhanced_status_diagnostics_and_wrap_safe_uptime`: Verifies `status` reports firmware version, 64-bit wrap-safe uptime past 49.7 days (`60d+`), active schedule slots, persistent NVS save fault, LCD bus fault, I2C recovery count, RAM-cached history count/timestamp, and detailed active watering step/countdown.
* `test_terminal_truncated_csi_timeout_and_reboot_flushes_pending_save`: Verifies truncated CSI escape sequences expire after 200 ms and `reboot` flushes pending NVS config saves when not in Setup.
* `test_terminal_overlong_ansi_swallowed_and_reboot_flushes_deferred_history`: Verifies overlong ANSI sequences are swallowed until their ECMA-48 final byte and `reboot` flushes deferred history records.
* `test_terminal_clear_history_rejected_while_watering_active`: Verifies `clear_history` is rejected while watering is active.
* `test_terminal_reboot_flushes_pending_triggers`: Verifies `reboot` flushes pending `sched_tr` trigger guard writes before restarting.
* `test_terminal_reboot_flushes_pending_recovery_clear_and_status`: Verifies `reboot` flushes pending NVS recovery-clear writes and `status` surfaces persistent recovery-clear errors and `DESATIVADO` priority over stale suspension.
* `test_terminal_no_arg_commands_reject_trailing_arguments`: Verifies all zero-argument CLI commands reject unexpected trailing arguments with `TXT_TERM_ERR_NO_ARGS`.
* `test_terminal_export_drain_resets_last_cr_and_set_time_setup_guard`: Verifies post-export input drain resets `_lastWasCr` cleanly and `set_time` respects `!setup_done` scheduler guards.
* `test_terminal_reboot_active_notice_and_log_clears_tail_dirty`: Verifies `reboot` emits `TXT_TERM_REBOOT_ACTIVE` only when an active cycle has persisted recovery state (omitted for `TEST`), and `terminalAwareLog()` clears `_tailDirty` after redrawing a mid-line buffer.
* `test_terminal_import_config_setup_done_guard_and_preanchors_custom_ref_day`: Verifies `import_config` pre-anchors `custom_ref_day` before saving `cfg` and skips `scheduler.onModeChanged()` when `setup_done == false`.
* `test_terminal_p2_single_cmd_per_tick_and_tab_separator`: Verifies `'\t'` maps to `' '` in `_insertChar()` and `Terminal::update()` dispatches at most 1 command per tick while swallowing CRLF cleanly.
* `test_terminal_clear_history_retries_leftover_pending_and_clears_reset_marker`: Verifies plain `clear_history` retries and removes leftover `/hist_pend.txt` after a partial unlink failure instead of reporting empty history, and `clear_history force` clears a lingering `RST_PENDING_HIST` reset marker.
* `test_terminal_reboot_omits_active_notice_when_safety_gap_blocks_resume`: Verifies `reboot` delegates eligibility to `WateringController::willResumeAfterReboot()` so `TXT_TERM_REBOOT_ACTIVE` is omitted (without premature `LOG_W` noise) when `SAFETY_GAP_SEC` will abort resume on boot.

### `test_ui`
* `test_display_delta_rows_and_nullptr_preservation_across_refresh`: Verifies shadow-buffer delta writes, `nullptr` row preservation across `recover()` and 60s full refreshes, and absence of `0xFF` corruption bytes.
* `test_display_formatting_helpers_and_null_safety`: Verifies 20-column formatting (`fx`, `cx`, `hdr`, `pbar`), percentage clamping, and `nullptr` input safety.
* `test_menubuilder_dynamic_stop_watering_and_live_menu_refresh`: Verifies dynamic `ActionKind::STOP_NOW` injection in `MenuID::MAIN` and live removal when watering finishes while viewing the menu.
* `test_menubuilder_history_localization_and_dynamic_test_duration`: Verifies localized `TXT_HIST_TRIG_MANUAL` label, dynamic `ZONE_TEST_DURATION_S` formatting, and verbatim `|` preservation in zone names via typed `MenuAction` confirmation dispatch.
* `test_ui_setup_wizard_skip_mode_advances_to_zones_not_complete`: Verifies full first-boot Setup Wizard flow and ensures skipping mode selection advances to `SETUP_ZONES` rather than skipping zone configuration.
* `test_ui_setup_missing_rtc_skip_clock_back_and_ok_flow`: Verifies missing-RTC `"skip_clock"` confirmation returns to `ScreenDateEdit` on `>Back` and advances to `SETUP_MODE` on `>OK`.
* `test_ui_info_and_done_post_enter_rotation_bounce_guard`: Verifies 350ms post-enter rotation bounce guard on `ScreenInfo`/`ScreenDone`.
* `test_ui_actions_dst_refresh_custom_respace_zero_dur_and_reset_safety`: Verifies immediate DST refresh, custom slot auto-respacing on `MenuAction::selectMode(4)`, 0-min zone guard on `"general"`, and relay shutdown on `"reset"`.
* `test_ui_idle_screen_waiting_between_zones_and_backlight_never`: Verifies `TXT_IDLE_WAITING` rendering during inter-zone pauses and display wake-up under `BACKLIGHT_TIMEOUT_NEVER`.
* `test_display_i2c_fault_abort_cooldown_and_recovery_callback`: Verifies `Display` frame abort on I2C error, 3-error recovery threshold, frozen `_consecErrors` during the 10s recovery cooldown, `_commErrWarned` log deduplication, and wake/sleep `_i2cErr` clearance.
* `test_ui_four_cycle_horarios_and_zero_dur_overlap_guard`: Verifies 4-cycle schedule display formatting (with interval) within 20 LCD columns and `min_spacing = 1` overlap protection.
* `test_ui_clock_editor_refresh_and_freq_days_without_rtc`: Verifies `refreshClockEditors()` updates active date/time editors and `FREQ_DAYS` keeps `0xFFFFFFFFUL` when `!rtc_valid`.
* `test_ui_settings_logs_unknown_confirm_and_missing_rtc_warning`: Verifies `ActionKind::SET_BACKLIGHT` timeout and editor save logs (`CFG_ZONE`, `FREQ_DAYS`, `NUM_CYCLES`, `CUSTOM_CYCLE`), `"general"` no-zones warning, unknown confirm tag error screen guard, and `ScreenTimeEdit` missing-RTC warning.
* `test_display_recover_flushes_shadow_and_sync_catches_always_on_lcd_fault`: Verifies `Display::recover()` flushes valid `_shadow` rows and 1s `Display::sync()` catches LCD-only I2C faults under `BACKLIGHT_TIMEOUT_NEVER`.
* `test_ui_idle_displays_battery_low_warning_immediately_and_clears_on_set`: Verifies `ScreenIdle` renders `TXT_IDLE_RTC_BAT` immediately when battery-low latches and clears it after saving valid RTC time.
* **40 isolated UI & Display regression tests** (split from former multi-scenario bundles for single-failure diagnosis):
  * Immediate non-setup save & throttled 5 s save retry (`test_ui_immediate_save_on_edit`, `test_ui_setup_completion_retries_failed_save_on_throttle`), Setup Wizard NVS atomicity (`test_ui_setup_wizard_defers_nvs_writes_until_completion`, `test_ui_go_idle_during_setup_does_not_flush_config`, `test_ui_setup_mode_includes_disabled_option`).
  * Display wake/sleep/recovery & I2C backoff (`test_ui_quiet_wake_recovery_without_log_spam`, `test_ui_wake_from_display_off_skips_stale_shadow_flush`, `test_ui_periodic_6h_lcd_recovery`, `test_ui_periodic_6h_recovery_guards`, `test_display_exponential_backoff_on_persistent_i2c_fault`, `test_display_throttled_recovery_defers_without_escalating_backoff`, `test_display_mid_frame_i2c_error_keeps_coherent_shadow`, `test_ui_setup_welcome_wakes_with_backlight_never`, `test_display_sleep_i2c_error_keeps_logical_on_and_recovers`, `test_display_recover_while_sleeping_keeps_display_off`, `test_display_failed_wake_arms_sync_retry`).
  * `ScreenIdle` status & alerts (`test_ui_idle_last_watering_history_err_and_rtc_missing`, `test_ui_idle_cold_rtc_missing_and_battery_priority`, `test_ui_idle_rerenders_on_same_minute_hour_change`, `test_ui_idle_long_interval_shows_date_short_shows_weekday`, `test_ui_idle_zero_enabled_zones_shows_warning`).
  * Editors, menus, confirmations & actions (`test_ui_time_edit_hw_write_fail_leaves_rtc_invalid`, `test_ui_num_cycles_preserves_slots_and_zeroes_trailing`, `test_ui_custom_cycle_logs_post_sort_index`, `test_ui_suspend_clamps_to_max_valid_unix`, `test_ui_cancel_suspend_recomputes_next_slot`, `test_ui_cancel_suspend_preserves_persisted_triggers`, `test_ui_menu_live_refresh_clamps_offset_and_updates_prog`, `test_ui_main_menu_live_rebuild_preserves_selected_action`, `test_ui_inplace_menu_toggles_preserve_cursor_and_scroll`, `test_ui_strict_action_parsing_rejects_invalid_inputs`, `test_ui_factory_reset_repairs_unmounted_history_fs`, `test_ui_freq_days_unchanged_preserves_ref_day_and_triggers`, `test_ui_time_edit_displays_normalized_spring_forward_dst_gap`, `test_ui_time_edit_distinguishes_utc_range_error_from_missing_rtc`, `test_ui_confirm_post_enter_rotation_bounce_guard`, `test_ui_confirm_setup_handles_none_action`, `test_ui_horarios_screen_uses_distinct_frequency_prefix`, `test_ui_suspend_zero_days_cancels_cleanly`, `test_ui_settings_date_edit_fails_fast_when_rtc_missing`).
* `test_ui_blocks_manual_and_test_while_watering_active`: Verifies early menu gates (`MenuAction::goMenu(MenuID::MANUAL)` / `MenuID::TESTES`) and late confirmation gates (`general`, `custom`, `test_all`, `test_0`) refuse to preempt an active cycle and show `TXT_WATERING_ACTIVE` / `TXT_STOP_FIRST`.
* `test_ui_idle_displays_skipped_slot_notice`: Verifies `ScreenIdle` Row 1 displays `TXT_IDLE_SKIPPED_FMT` after a `MANUAL` collision skips an `AUTO` slot.
* `test_ui_shows_config_lost_alert_only_on_load_failure`: Verifies `UI::begin()` shows a persistent `TXT_ERR_CFG_LOST_TITLE` screen before `ScreenSetupWelcome` only on genuine NVS config corruption/version-mismatch (never on fresh empty NVS).
* `test_ui_post_watering_emi_recover_and_disable_clears_suspend`: Verifies switching mode to `DESATIVADO` clears stale suspension state and finishing a watering cycle triggers a quiet post-watering LCD re-init after `POST_WATERING_LCD_RECOVER_MS` (2 s) while awake on Idle.
* `test_display_late_hotplug_runs_lcd_init_before_writing_rows`: Verifies late-hotplugged LCD runs 4-bit initialization before writing shadow rows.
* `test_ui_confirm_done_back_menu_config_lost_no_flash_and_custom_setup_single_save`: Verifies `ScreenConfirm`/`ScreenDone` back-menu routing, no-flash config-lost boot path, and single NVS save on custom Setup Wizard completion.
* `test_ui_sync_setup_resets_activity_and_history_menu_live_refreshes`: Verifies `syncSetupState()` resets idle activity timers and `MenuID::HISTORICO` live-rebuilds when `history.revision()` changes.
* `test_ui_freq_days_rejects_midnight_wrap_overlap`: Verifies changing `PERSONALIZADO` interval to 1 day rejects midnight-wrapping slot overlaps.
* `test_ui_setup_completion_saves_immediately_despite_pending_backup_and_idle_nvs_err`: Verifies Setup completion saves immediately even if backup self-healing was pending and `ScreenIdle` surfaces persistent NVS errors.
* `test_ui_custom_backlight_label_and_date_edit_zero_month_guard`: Verifies `MenuBuilder` formats non-preset imported backlight timeouts (`min`/`sec`) and `ScreenDateEdit` guards zero-month inputs safely.
* `test_ui_confirm_same_tick_rotate_click_and_reset_nvs_fail`: Verifies rotation takes precedence over click on the same `UI::update()` tick and factory reset surfaces an error screen instead of wiping history or rebooting when `storage.clear()` fails.
* `test_ui_date_edit_ymd_single_pass_leap_day_and_day_31`: Verifies Y→M→D editing order allows selecting Feb 29 (leap year) and day 31 in a single pass without premature day clamping.
* `test_ui_idle_nvs_err_priority_and_disabled_mode_suspend_guards`: Verifies `ScreenIdle` prioritizes persistent NVS errors over skipped-slot notices and `DESATIVADO` over suspension, while hiding/blocking `Suspend` in `MenuID::PROG`, `dispatchAction()`, and `ScreenDurPick`.
* `test_display_transient_fault_resyncs_4bit_init`: Verifies transient LCD I2C faults arm `_initNeeded` for full 4-bit HD44780 re-init and throttle cooldown retries to 1 Hz.
* `test_ui_cancel_susp_stamps_suppressed_slot_and_noop_edits_preserve_triggers`: Verifies `ActionKind::CANCEL_SUSP` stamps suppressed slots via `markSlotsSuppressedUntil()` and no-op mode/time edits preserve triggers without writing NVS.
* `test_ui_display_off_fault_recovery_and_noop_edits_preserve_backoff`: Verifies display-off I2C fault recovery and that no-op edits preserve NVS retry backoff.
* `test_ui_dst_cancel_susp_pass2_menu_wrap_and_nav_guards`: Verifies DST Pass-2 `ActionKind::CANCEL_SUSP`, single-write `PERSONALIZADO` anchoring and config-before-trigger persistence order on mode switch, active-watering menu guards, `MENU_WRAP_AROUND` boundaries, and `ScreenDateEdit` year clamping.
* `test_ui_setup_completion_persists_cfg_before_triggers`: Verifies Setup Wizard completion pre-anchors `custom_ref_day` and persists `setup_done` + mode config to NVS before `scheduler.onModeChanged()` writes `sched_tr`.
* `test_ui_setup_finish_commits_before_complete_screen_and_defers_triggers_on_cfg_fail`: Verifies selecting `"Finish >"` in `SETUP_ZONES` commits `setup_done`, `storage.save()`, and `scheduler.onModeChanged()` immediately before showing the informational completion screen (and defers `sched_tr` if `cfg` save fails).
* `test_ui_p2_noop_clock_edit_preserves_dst_guards_and_active_watering_evicts_menus`: Verifies unchanged `ScreenDateEdit`/`ScreenTimeEdit` clicks exit without rewriting RTC or wiping DST guards, and background auto-watering immediately evicts manual/custom/test menus.
* `test_ui_factory_reset_history_fail_post_format_remount_and_nvs_clear_fail`: Verifies factory reset retains `RST_PENDING_HIST` and de-energizes relays when LittleFS wipe fails, clears NVS completely when `format()` succeeds despite post-format remount failure, and retains `RST_PENDING_ALL` when the final `storage.clear()` fails.
* `test_ui_battery_low_allows_noop_clock_save_and_dur_pick_evicts_on_watering`: Verifies confirming an unchanged clock while battery-low is latched still writes RTC to clear the warning, and active watering evicts `DurContext::CUSTOM_RUN` duration pickers.
* `test_ui_show_history_key_resolution_and_cursor_anchoring`: Verifies `ActionKind::SHOW_HISTORY` detail rendering, distinct `MenuBuilder::historyEntryKey()` hashing for same-minute records, `MenuID::HISTORICO` live-rebuild cursor anchoring, same-tick cache-shift key resolution, and safe fallback on evicted entries.
* `test_ui_confirm_evicts_on_watering_midnight_rollover_and_singular_labels`: Verifies `ScreenConfirm::update()` evicts watering-start confirmations when watering starts (leaving factory reset untouched), midnight rollover between `ScreenDateEdit` and `ScreenTimeEdit` re-syncs unchanged dates without rewinding 24 h, and singular LCD labels render cleanly for value `1`.
* `test_ui_time_edit_midnight_rollover_and_idle_snapshot_clock_rev`: Verifies `ScreenTimeEdit` preserves its midnight rollover guard and `IdleSnapshot` synchronizes on clock revision updates.

### `test_watering`
* `test_watering_general_builds_queue_and_skips_disabled`: Queue compilation validating that disabled zones and zones with `duration_min == 0` are excluded.
* `test_watering_custom_selection`: Selective zone execution with runtime duration overrides.
* `test_watering_dead_time_and_relay_activation`: Verifies relay dead-time enforcement (20ms where all pins remain `RELAY_OFF`) before activating zone relay (`RELAY_ON`).
* `test_watering_emergency_stop`: Immediate hardware deactivation (all pins forced `RELAY_OFF`), queue purging, and state synchronization.
* `test_watering_test_run_does_not_log_to_history`: Verifies zone test runs are excluded from persistent history logging.
* `test_watering_blackout_recovery_resumes_interrupted_cycle`: Verifies reboot recovery loads persisted `RecoveryState`, validates expiration window, and resumes from interrupted queue position.
* `test_watering_multi_zone_sequence_and_history_logging`: Verifies full end-to-end multi-zone execution: dead-time, valve activation, inter-zone delay (`ZONE_WAIT_DELAY_MS` = 5000ms), subsequent zone execution, cycle completion, history record logging, and recovery state clearance.
* `test_watering_emergency_stop_partial_duration_recorded`: Verifies that aborting a cycle after >= 30 seconds records rounded duration to history, while aborting under 30 seconds records 0 duration.
* `test_watering_empty_selection_does_not_activate`: Verifies controller refuses activation when all zones are disabled or zero-duration.
* `test_watering_recovery_rejects_corrupted_and_suspended_states`: Verifies `begin()` rejects out-of-range durations, duplicate zone indices, and `AUTO` recovery while `gState.suspended` is active.
* `test_watering_inter_zone_wait_updates_upcoming_zone_index`: Verifies `gState.watering.zone_idx` and `progress_pct` update to the upcoming zone immediately upon entering inter-zone wait.
* `test_watering_deenergize_relays_preserves_recovery_state`: Verifies `deenergizeRelays()` turns all relays OFF while leaving NVS `RecoveryState` intact.
* `test_watering_recovery_retry_cap_and_stable_reset`: Verifies `MAX_RECOVERY_RETRIES` (3) boot-loop cap aborts recovery, 2-min mid-zone NVS checkpoints persist remaining duration & accumulated history, and completing the zone resets `retry_count` to `0`.
* `test_watering_invalid_custom_duration_preserves_active_cycle`: Verifies invalid `startCustom()` arguments (`dur == 0`, `dur > 20`, `nullptr`) do not abort an active watering cycle.
* `test_watering_logs_seconds_for_test_and_clean_stop_during_deadtime`: Verifies second-precision completion/early-stop logs for sub-minute runs and ensures `stop()` during initial pre-Zone-1 relay dead-time does not log a spurious inter-zone transition.
* `test_watering_oob_deadtime_guard_cycle_done_order_and_arg_warnings`: Verifies `startCustom`/`startTest` invalid-argument warnings, out-of-bounds relay dead-time abort avoiding bogus duration/transition logs, and `TXT_LOG_CYCLE_DONE` logging before `_finishCycle()`.
* `test_watering_max_zone_cap_and_periodic_pin_refresh`: Verifies 1s periodic GPIO relay re-assertion during idle and active watering, plus hard zone runtime caps (`20 min` / `ZONE_TEST_DURATION_S`) against corrupted `_zoneDurationMs`.
* `test_watering_inter_zone_wait_pin_refresh_and_clamped_start_log`: Verifies 1s periodic `RELAY_OFF` re-assertion during the 5s `Phase::INTER_ZONE_WAIT` pause and clamped zone-duration logging at dead-time completion.
* `test_watering_mid_cycle_rtc_set_and_aborted_recovery_history`: Verifies cycles started without valid RTC never persist recovery checkpoints or log bogus `2026-01-01` entries after a mid-cycle clock set or reboot, aborted valid blackout recoveries preserve already-watered partial minutes in history while corrupt blobs do not, single-zone recovery logs `TXT_LOG_REC_STABLE`, and early stop on a resumed zone logs cumulative minutes.
* `test_watering_begin_core3_periman_glitch_free_relay_off`: Simulates ESP32 Arduino Core 3.x `periman` behavior (unconfigured GPIO writes dropped by `digitalWrite()`, reset-default LOW output latches) and verifies `WateringController::begin()` pre-loads `RELAY_OFF` via `gpio_set_level()` before `pinMode(..., OUTPUT)` with zero spurious active-LOW relay energization glitches.
* `test_watering_manual_recovery_under_suspension_and_dead_rtc_partial_history`: Verifies `MANUAL` blackout recovery resumes near suspended automatic slots without false safety-gap abort, and valid pre-blackout partial minutes are preserved in history even when reboot has `!gState.rtc_valid`.
* `test_watering_refuses_preemption_while_active`: Verifies `startGeneral()`, `startCustom()`, and `startTest()` all return `false` and leave the active cycle and relays untouched when watering is already active.
* `test_watering_retries_failed_recovery_clear_even_after_test_run`: Verifies failed NVS `RecoveryState` clear writes (at `_finishCycle()` or `begin()` abort) arm exponential-backoff retries in `WateringController::update()` that survive intervening `TEST` runs.
* `test_watering_live_countdown_queue_step_and_clear_backoff`: Verifies live `remaining_sec`, `queue_step`, and `queue_total` telemetry across dead-time, active watering, inter-zone wait, and stop, plus exponential backoff (`5 s -> 30 s`) without repeated `LOG_E` spam on failed recovery-clear writes.
* `test_watering_recovery_blocked_on_config_failure_incomplete_setup_and_disabled_auto`: Verifies recovery is blocked when NVS config failed to load, `!setup_done`, or mode is `DESATIVADO` for `AUTO` cycles.
* `test_watering_partial_recovery_history_deduplicates_across_failed_clear_reboots`: Verifies partial-recovery history deduplicates both identical retries and stale pre-completion checkpoints subsumed by a completed cycle row across failed NVS clear reboots.
* `test_watering_max_retry_abort_stamps_auto_slot_and_wait_overhead_safety_gap`: Verifies `MAX_RECOVERY_RETRIES` abort stamps the elapsed `AUTO` slot against boot catch-up and includes inter-zone wait + relay deadtime in `SAFETY_GAP_SEC` checks.
* `test_watering_completed_cycle_with_failed_nvs_clear_does_not_rewater_on_reboot`: Verifies `_finishCycle()` clears `KEY_RECV` before slow LittleFS writes and `begin()` refuses to re-water or duplicate history if an already-recorded cycle had a failed NVS clear before reboot.
* `test_watering_stop_respects_effective_zone_cap`: Verifies `stop()` bounds partial zone runtime against `_effectiveZoneDurationMs()` even if `_zoneDurationMs` exceeds the 20-min hard cap.
* `test_watering_p1_reboot_clear_during_test_retry_fail_suppresses_catchup_and_nvs_reopen`: Verifies `flushPendingRecoveryClear()` clears stale `KEY_RECV` during `TEST`/no-RTC runs, failed `retry_count++` NVS persistence suppresses `AUTO` catch-up, and `Storage::update()` reopens NVS when recovery clear is pending.
* `test_watering_auto_recovery_skips_user_disabled_zones`: Verifies interrupted `AUTO` recovery filters out zones disabled or set to 0 min in current config (in both `_tryRecoverInterruptedCycle()` and `willResumeAfterReboot()`), aborting cleanly with partial history if none remain while leaving `CUSTOM`/`MANUAL` recoveries untouched.

### `test_system`
* `test_init_relay_pins_safe_core3_periman`: Exercises real `SystemBoot::initRelayPinsSafe()` under simulated ESP32 Core 3.x `periman` reset state with zero active-polarity boot glitches.
* `test_clear_i2c_bus_preloads_scl_and_generates_stop`: Verifies `clearI2CBus()` pre-loads `PIN_SCL` HIGH before `OUTPUT_OPEN_DRAIN | PULLUP` (no SCL glitch), generates STOP, and completes the 2 ms settling delay.
* `test_recover_i2c_with_throttle_and_wraparound`: Verifies `recoverI2CWith()` re-initializes `Wire`/RTC/LCD, enforces the 10 s shared throttle (`Display::onRecoveryThrottled()`), and handles 32-bit `millis()` wraparound and `Wire.begin()` failure.
* `test_evaluate_boot_suspension_all_paths`: Verifies `evaluateBootSuspension()` across inactive, missing-RTC preservation, active future suspension, and expired suspension NVS cleanup.
* `test_boot_system_full_order_and_recovery_invariants`: Exercises shared `bootSystem()` and `tickSystem()` end-to-end, verifying boot ordering (`loadTriggers()` before `evaluateBootSuspension()` and `wateringCtrl.begin()`, `scheduler.begin()` after recovery with `_catchUpPending == false` when a cycle resumes) and `configLoadFailed()` alert routing.
* `test_clear_i2c_bus_stuck_sda_runs_nine_clocks`: Uses external stuck-LOW bus override (`_mock_gpio_ext_low`) to verify `clearI2CBus()` bounds recovery clocks to 9 when SDA/SCL stay permanently LOW, returns `false`, and logs `TXT_LOG_I2C_SDA_STUCK` / `TXT_LOG_I2C_SCL_STUCK`.
* `test_clear_i2c_bus_recovers_mid_read_ds3231_slave`: Simulates a mid-read DS3231 slave (including worst-case alternating `0xAA`) shifting out `0` bits on STOP's falling SCL edge and verifies `clearI2CBus()` clocks until SDA releases and completes STOP.
* `test_boot_power_outage_across_suspension_expiry_suppresses_slot_and_allows_manual_resume`: Verifies full `bootSystem()` outage recovery across suspension expiry suppresses the elapsed slot while allowing an interrupted `MANUAL` cycle to resume.
* `test_terminal_real_ui_integration_set_time_import_and_clear_history`: Exercises real `Terminal` <-> real `UI` integration (`import_config` exiting Setup Wizard to `ScreenIdle`, `set_time` live-refreshing open `ScreenDateEdit`/`ScreenTimeEdit`, `clear_history` returning `UI` to `ScreenIdle`, `stop` halting watering), plus `Preferences::begin(ns, true)` and `LittleFS.maxOpenFiles` mock fidelity checks.
* `test_factory_reset_power_loss_and_flash_failure_never_resurrect_history`: Full `bootSystem()` reboot simulation across power loss before `history.clear()`, power loss before final `storage.clear()`, and factory reset during LittleFS `removeFail + formatFail`, verifying zero resurrected settings/recovery/history and clean post-recovery wipe preserving new Setup Wizard settings.
* `test_wire_begin_failure_avoids_core3_mutex_deadlock_and_recovers`: Simulates Arduino-ESP32 Core 3.x `TwoWire::endTransmission()` uninitialized mutex leak when `Wire.begin()` fails at boot and verifies `isI2cBusReady()` guards `RTClock`, `Display`, `Terminal::i2c_scan`, and `recoverI2CWith()` (`Wire.end()` skipped) so the bus recovers cleanly without deadlock.
* `test_single_zone_custom_min_spacing_prevents_daily_slot_collision`: Exercises full `bootSystem()` / `tickSystem()` end-to-end with a single enabled zone and two `PERSONALIZADO` slots separated by `computeMinCustomSpacing()`, verifying both slots trigger on schedule without colliding under `RELAY_DEADTIME_MS`.

### `test_soak`
* `test_wraparound_49_day_millis_all_subsystems`: Sets `millis()`/`micros()` near `0xFFFFFFFF` (`49.7` days) and verifies overflow-safe subtraction across `Encoder` 4-state Gray-code quadrature, 100 ms `millis()` idle detent resync, and button debounce, `RTClock` software clock & 30s hardware poll throttle, `Display` 1s `sync()` / 10s–300s backoff / 6h `needsPeriodicRecover()`, `UI` idle timeout / backlight / display-off / wake across a full 32-bit sleep wrap, `Terminal` 30s `clear_history` expiry, and `WateringController` relay dead-time, idle/wait/active EMI pin refresh, inter-zone wait, zone duration, and history logging.
* `test_soak_520_days_regular_usage_all_modes_dst_leap_and_rotations`: Simulates 520 continuous days (~10x 32-bit `millis()` wraparounds) transitioning through `INTENSO`, `MEDIO`, 4-day suspension, `FRACO`, and 4-slot `PERSONALIZADO` (`DayPattern::EVERY_X_DAYS`, anchored dynamically to the TZ-adjusted EU Oct 2028 fall-back repeated hour), verifying leap day `2028-02-29`, March/October DST transitions without duplicates or skipped cycles, zero suspended auto-cycles, relay exclusivity/20-min hard safety cap at every tick, and LittleFS rotation (`>1500` entries) surviving reboot reload.
* **10 isolated double-watering & blackout regression tests** (using shared `bootSystem()` / `tickSystem()`):
  * `test_soak_dst_fallback_reboot_no_double_water`
  * `test_soak_dst_fallback_outage_catches_up_once`
  * `test_soak_brownout_retry_limit_blocks_catchup`
  * `test_soak_multizone_blackout_checkpoint_and_interzone_resume`
  * `test_soak_manual_blackout_across_auto_slot_catches_up_once`
  * `test_soak_suspend_expiration_boundaries`
  * `test_soak_every_x_days_midnight_wrap_preserves_cadence`
  * `test_soak_cold_rtc_battery_inhibits_auto_and_defers_history_during_export`
  * `test_soak_transient_rtc_disconnect_preserves_triggers`
  * `test_soak_dst_fallback_mid_cycle_blackout_resumes_without_double_water`
* `test_soak_120_days_chaotic_blackouts_and_faults`: 120-day deterministic PRNG fault-injection soak injecting random short blackouts across idle/active states, transient DS3231 disconnects with hotplug reconnect, I2C read corruption bursts, genuine mid-run DS3231 OSF (`advanceHardwareClock()` preserving `mockLostPower`), transient NVS (`Preferences::writeFail`) and LittleFS (`LittleFS.writeFail`) write-failure bursts, transient LCD I2C errors under `BACKLIGHT_TIMEOUT_NEVER`, and concurrent terminal + real quadrature ISR (`Encoder::_isr()`) activity while asserting zero double `AUTO` triggers within `<2h`, valid RTC/history state, WDT/handle invariants, and relay safety invariants at every step.

---

## 4. Usage & Execution Commands

```bash
# Execute fast unit suites (384 test cases across 11 suites; skips test_soak)
pio test -e native

# Execute soak & wraparound suite last, only if the 11 unit suites pass (-O2, 13 test cases)
pio test -e native && pio test -e native_soak

# Measure real gcov line/branch/function coverage across native unit suites
rm -rf .pio/build/native
PLATFORMIO_BUILD_FLAGS="--coverage -O0 -lgcov" pio test -e native
python3 test/coverage.py --min-line-pct 85 --min-branch-pct 72 --allow-uncompiled src/main.cpp

# Execute specific test suite
pio test -e native -f test_encoder
pio test -e native -f test_lcd
pio test -e native -f test_scheduler
pio test -e native -f test_watering
pio test -e native -f test_terminal
pio test -e native -f test_storage
pio test -e native -f test_system
pio test -e native -f test_history
pio test -e native -f test_rtclock
pio test -e native -f test_appstate
pio test -e native -f test_ui
pio test -e native_soak

# Verbose output (detailed assertion logs)
pio test -e native -vv
```

---

## 5. Adding New Tests

### Pattern for Adding a Test Case to Existing Suite
Suites that inspect private class state define their test functions as `static` methods inside `struct UnitTestAccess` (befriended via `UNIT_TEST_FRIEND`) and invoke them with `RUN_UT(...)` from `TestCommon.h`:
```cpp
struct UnitTestAccess {
static void test_specific_condition(void) {
    // 1. Arrange: configure global or local state
    gState.mode = AppMode::MEDIO;
    gState.now = { 2026, 6, 15, 8, 0, 0, 1, 1781500000UL };

    // 2. Act: invoke module method
    uint8_t nextH = 0, nextM = 0;
    bool ok = scheduler.computeNext(gState.mode, gState.now, nextH, nextM);

    // 3. Assert: verify results via Unity macros
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_UINT8(20, nextH);
}
};

// In main():
RUN_UT(test_specific_condition);
```

### Pattern for Creating a New Test Suite
1. Create directory `test/test_<subsystem>/`.
2. Create test runner `test/test_<subsystem>/test_<subsystem>.cpp`.
3. Include test infrastructure:
   ```cpp
   #include <unity.h>
   #include "TestCommon.h"
   #include "../../test/mocks/TestCommon.cpp"
   #include "../../src/<RequiredSubsystem>.cpp"

   void setUp(void) {
       resetAllTestMocks();
   }

   void tearDown(void) {}

   // Test cases...

   int main(void) {
       UNITY_BEGIN();
       RUN_TEST(test_case_name);
       return UNITY_END();
   }
   ```
4. Run `pio test -e native -f test_<subsystem>`.

---

## 6. IDE & CI/CD Automation

### VS Code Integration
* **Status Bar Architecture**: The PlatformIO VS Code extension's bottom toolbar actions (Build, Upload, Test) target the active environment selected in the Environment Switcher (`$(chip)` in the status bar). `default_envs = esp32dev` keeps Build/Upload pointing to the microcontroller by default.
* **Embedded Test Safety**: `test_ignore = *` is configured on `[env:esp32dev]`. If tests are triggered while `esp32dev` is active, PlatformIO skips test discovery without attempting to flash or connect via serial.
* **Execution Options in VS Code**:
  1. **VS Code Test Task**: Run `Tasks: Run Test Task` (or custom keybinding). Configured in `.vscode/tasks.json` as the default test task targeting `pio test -e native`.
  2. **Activity Bar Testing Panel**: Open the beaker icon on the left Activity Bar to view and run individual or all test suites under `native`.
  3. **PlatformIO Project Tasks Panel**: Open the PlatformIO alien icon -> `native` -> `Advanced` / `General` -> `Test`.
  4. **Status Bar Switcher**: Click the environment name in the bottom status bar, select `env:native` to run tests via the status bar beaker icon, then switch back to `Default` or `esp32dev` for firmware compilation and flashing.

### CI/CD Pipeline (GitHub Actions)
Continuous integration is defined in `.github/workflows/ci.yml` and executes on every push to active branches (`main`, `master`, `test-suite`, `refactor`, `refactor/*`, `migration/*`, `hardening/*`) and pull requests:
* **Job 1 (`test-native`)**: Sets up Python, installs pinned PlatformIO (`6.2.0`), restores package cache, executes all 11 fast unit suites (`-Werror -Wundef -Wformat-security`) in the default configuration (`LANG_UI_PT` + `LANG_SERIAL_EN`), again under AddressSanitizer + UndefinedBehaviorSanitizer (`-fsanitize=address,undefined -fno-omit-frame-pointer -g`), again with alternate flags (`LANG_UI_EN` + `LANG_SERIAL_PT` + `LOG_LEVEL=LVL_DEBUG` + `MENU_WRAP_AROUND=0`), again with active-HIGH relays + `LOG_LEVEL=LVL_NONE` (`-DRELAY_ON=HIGH -DRELAY_OFF=LOW`), verifies `LOG_LEVEL=LVL_ERROR` + `AUTO_DST_DEFAULT=false` (including `test_appstate` and `test_storage`), verifies timezone-sensitive suites across `TIMEZONE_OFFSET=+1`, `-1`, `-12`, and `+14`, enforces the gcov line/branch/uncompiled-file coverage gate (`python3 test/coverage.py --min-line-pct 85 --min-branch-pct 72 --allow-uncompiled src/main.cpp`), and runs `pio test -e native_soak` across default TZ, ASan+UBSan, `TIMEZONE_OFFSET=+1`, `TIMEZONE_OFFSET=-1`, and `AUTO_DST_DEFAULT=false` on an `ubuntu-latest` runner.
* **Job 2 (`build-esp32`)**: Restores toolchain/platform cache and verifies full embedded firmware compilation (`-Werror -Wformat-security` on `src/` and `-Werror` on vendored `lib/LiquidCrystal_I2C`) across alternate debug flags (`EN` + `PT` + `LVL_DEBUG` + `MENU_WRAP_AROUND=0`), `LOG_LEVEL=LVL_WARN` + `AUTO_DST_DEFAULT=false` + active-HIGH relays, `LOG_LEVEL=LVL_ERROR` + `TIMEZONE_OFFSET=+1` + `LCD_ADDR=0x26`, `LOG_LEVEL=LVL_NONE`, and the default release configuration via `pio run -e esp32dev`.

---

## 7. Code Coverage (`gcov`)

Measured across the 11 fast unit suites (`env:native`, 351 tests) with GCC (`--coverage -O0 -lgcov`, default flags `LANG_UI_PT` / `LANG_SERIAL_EN` / `LOG_LEVEL=LVL_INFO`) using `test/coverage.py` (which aggregates the union of executed lines, non-throw branches, and functions across all compiled `src/` and `lib/` translation units and headers via `gcov -b --json-format --stdout` and fails on unexpected uncompiled production sources):

```bash
# Linux / macOS:
rm -rf .pio/build/native
PLATFORMIO_BUILD_FLAGS="--coverage -O0 -lgcov" pio test -e native
python3 test/coverage.py --min-line-pct 85 --min-branch-pct 72 --allow-uncompiled src/main.cpp

# Windows PowerShell:
Remove-Item -Recurse -Force .pio\build\native -ErrorAction SilentlyContinue
$env:PLATFORMIO_BUILD_FLAGS="--coverage -O0 -lgcov"; pio test -e native
python test/coverage.py --min-line-pct 85 --min-branch-pct 72 --allow-uncompiled src/main.cpp
```

| File | Lines | Line % | Branches | Branch % | Functions | Func % |
|---|---:|---:|---:|---:|---:|---:|
| `lib/LiquidCrystal_I2C/LiquidCrystal_I2C.cpp` | 165 / 251 | 65.7% | 70 / 127 | 55.1% | 21 / 47 | 44.7% |
| `lib/LiquidCrystal_I2C/LiquidCrystal_I2C.h` | 2 / 2 | 100.0% | 0 / 0 | 100.0% | 2 / 2 | 100.0% |
| `src/AppState.cpp` | 119 / 122 | 97.5% | 81 / 89 | 91.0% | 18 / 18 | 100.0% |
| `src/AppState.h` | 4 / 5 | 80.0% | 5 / 6 | 83.3% | 1 / 1 | 100.0% |
| `src/Display.cpp` | 380 / 409 | 92.9% | 229 / 311 | 73.6% | 27 / 27 | 100.0% |
| `src/Display.h` | 9 / 9 | 100.0% | 2 / 2 | 100.0% | 9 / 9 | 100.0% |
| `src/Encoder.cpp` | 93 / 93 | 100.0% | 42 / 48 | 87.5% | 6 / 6 | 100.0% |
| `src/History.cpp` | 1071 / 1144 | 93.6% | 994 / 1234 | 80.6% | 86 / 86 | 100.0% |
| `src/History.h` | 1 / 1 | 100.0% | 0 / 0 | 100.0% | 1 / 1 | 100.0% |
| `src/RTClock.cpp` | 530 / 564 | 94.0% | 458 / 574 | 79.8% | 34 / 34 | 100.0% |
| `src/RTClock.h` | 6 / 6 | 100.0% | 2 / 2 | 100.0% | 6 / 6 | 100.0% |
| `src/Scheduler.cpp` | 678 / 712 | 95.2% | 620 / 757 | 81.9% | 39 / 39 | 100.0% |
| `src/Scheduler.h` | 3 / 3 | 100.0% | 0 / 0 | 100.0% | 3 / 3 | 100.0% |
| `src/Storage.cpp` | 741 / 839 | 88.3% | 648 / 855 | 75.8% | 44 / 44 | 100.0% |
| `src/Storage.h` | 11 / 11 | 100.0% | 25 / 26 | 96.2% | 6 / 6 | 100.0% |
| `src/SystemBoot.cpp` | 132 / 132 | 100.0% | 50 / 52 | 96.2% | 7 / 7 | 100.0% |
| `src/Terminal.cpp` | 560 / 661 | 84.7% | 407 / 528 | 77.1% | 35 / 38 | 92.1% |
| `src/UI.cpp` | 435 / 521 | 83.5% | 314 / 415 | 75.7% | 25 / 26 | 96.2% |
| `src/UI.h` | 19 / 20 | 95.0% | 0 / 0 | 100.0% | 17 / 18 | 94.4% |
| `src/WateringController.cpp` | 537 / 548 | 98.0% | 440 / 544 | 80.9% | 34 / 34 | 100.0% |
| `src/WateringController.h` | 8 / 8 | 100.0% | 9 / 10 | 90.0% | 7 / 7 | 100.0% |
| `src/log.h` | 31 / 35 | 88.6% | 25 / 35 | 71.4% | 1 / 1 | 100.0% |
| `src/main.cpp` | 0 / 0 | 0.0% (not compiled) | 0 / 0 | 0.0% | 0 / 0 | 0.0% |
| `src/ui/MenuBuilder.cpp` | 196 / 237 | 82.7% | 100 / 144 | 69.4% | 13 / 16 | 81.2% |
| `src/ui/ScreenCommon.cpp` | 83 / 90 | 92.2% | 57 / 65 | 87.7% | 14 / 16 | 87.5% |
| `src/ui/ScreenEditors.cpp` | 334 / 372 | 89.8% | 258 / 344 | 75.0% | 26 / 26 | 100.0% |
| `src/ui/ScreenIdle.cpp` | 133 / 137 | 97.1% | 106 / 127 | 83.5% | 7 / 8 | 87.5% |
| `src/ui/ScreenIdle.h` | 1 / 1 | 100.0% | 0 / 0 | 100.0% | 1 / 1 | 100.0% |
| `src/ui/ScreenMenu.cpp` | 101 / 111 | 91.0% | 97 / 119 | 81.5% | 8 / 8 | 100.0% |
| `src/ui/ScreenSetup.cpp` | 25 / 27 | 92.6% | 10 / 11 | 90.9% | 4 / 5 | 80.0% |
| `src/ui/UIScreen.h` | 3 / 6 | 50.0% | 0 / 0 | 100.0% | 3 / 6 | 50.0% |
| `src/ui/UITypes.h` | 36 / 36 | 100.0% | 9 / 12 | 75.0% | 33 / 33 | 100.0% |
| **Total `src/` (compiled)** | **6280 / 6860** | **91.5%** | **4988 / 6310** | **79.0%** | **515 / 530** | **97.2%** |
| **Total `src/` + `lib/` (compiled)** | **6447 / 7113** | **90.6%** | **5058 / 6437** | **78.6%** | **538 / 579** | **92.9%** |

**Coverage gaps to keep in mind**:
* `src/main.cpp` is intentionally not compiled in host-native tests (ESP32 WDT setup, `Serial.setRxBufferSize`, and `debugI2cScan`). Boot ordering and the cooperative tick loop live in `src/SystemBoot.cpp` (`bootSystem()` / `tickSystem()`, 100.0% line / 96.2% branch / 100.0% function coverage) and are shared directly with `test_system` and `test_soak`.
* `lib/LiquidCrystal_I2C/LiquidCrystal_I2C.cpp` (65.7% lines, 55.1% branches, 44.7% functions) retains unused upstream HD44780 API methods (cursor blink, display scroll, autoscroll).
* `src/ui/MenuBuilder.cpp` (82.7% lines, 69.4% branches) and `src/UI.cpp` (83.3% lines, 75.3% branches) contain interactive menu branches and editor rotation paths that are only partially traversed by automated tests.

---

## 8. Execution Notes & Harness Design

1. **Isolated `-O2` Soak Environment & Conditional Chaining (`platformio.ini`, `ci.yml`)**:
   - `[env:native]` skips `test_soak` via `test_ignore = test_soak` so the 11 unit suites compile quickly at default `-O0`.
   - `[env:native_soak]` extends `env:native` with `test_filter = test_soak` and `-O2`, keeping multi-hundred-day soak runs fast and allowing CI (`ci.yml`) and CLI workflows (`&&`) to gate soak execution behind unit-test success.
2. **Adaptive DST-Window & 30 s Idle Stepping (`test_soak`)**:
   - Uses `30000 ms` idle steps (hitting `:00` / `:30` of every minute and matching the 30 s RTC poll cadence) and restricts `1000 ms` midnight/DST boundary scans to March and October months, avoiding millions of redundant idle ticks without skipping schedule, DST, or fault boundaries.
3. **Bulk Buffer Mock File Population (`test_history`)**:
   - In `test_history_rotation_triggered_at_capacity`, 1500 repeated `File::println()` calls are replaced by a single reserved `std::string` buffer moved directly into `LittleFS.files[HISTORY_FILE]`.
4. **Compiler Inter-Process Pipelining (`platformio.ini`)**:
   - `-pipe` avoids writing intermediate temporary assembly files to disk between compiler stages.
5. **Comprehensive Mock Reset (`resetAllTestMocks`)**:
   - Centralizes `Wire.reset()`, `ESP.reset()`, `_log_suspended = false`, and `_log_suppressed_* = 0` inside `resetAllTestMocks()` for cross-test isolation.
6. **Buffer-Safe Serial Printf (`MockSerial::printf`)**:
   - Clamps formatted length to buffer bounds when formatting strings approaching 512 bytes.

