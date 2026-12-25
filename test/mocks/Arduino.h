#pragma once

#ifdef unix
#undef unix
#endif
#ifdef linux
#undef linux
#endif

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <stdarg.h>
#include <string>
#include <vector>
#include <algorithm>

#ifdef unix
#undef unix
#endif
#ifdef linux
#undef linux
#endif

typedef bool boolean;
typedef uint8_t byte;

#ifndef IRAM_ATTR
#define IRAM_ATTR
#endif
#ifndef DRAM_ATTR
#define DRAM_ATTR
#endif
#ifndef pgm_read_byte_near
#define pgm_read_byte_near(addr) (*(const uint8_t*)(addr))
#endif

#define HIGH 1
#define LOW 0
#define INPUT             0x01
#define OUTPUT            0x03
#define PULLUP            0x04
#define INPUT_PULLUP      0x05
#define PULLDOWN          0x08
#define INPUT_PULLDOWN    0x09
#define OPEN_DRAIN        0x10
#define OUTPUT_OPEN_DRAIN 0x13

#define DEC 10
#define HEX 16
#define OCT 8
#define BIN 2

// Mock Timing
extern uint32_t _mock_millis;
extern uint32_t _mock_micros;
extern uint32_t _mock_us_carry;
extern int64_t  _mock_esp_timer_us;

inline uint32_t millis() { return _mock_millis; }
inline uint32_t micros() { return _mock_micros; }
inline void _advanceMockSubMsUs(uint32_t us) {
    _mock_micros += us;
    _mock_esp_timer_us += (int64_t)us;
    _mock_us_carry += us;
    if (_mock_us_carry >= 1000UL) {
        _mock_millis += _mock_us_carry / 1000UL;
        _mock_us_carry %= 1000UL;
    }
}
inline void delay(uint32_t ms) {
    _mock_millis += ms;
    _mock_micros += ms * 1000UL;
    _mock_esp_timer_us += (int64_t)ms * 1000LL;
}
inline void delayMicroseconds(unsigned int us) {
    _advanceMockSubMsUs((uint32_t)us);
}
inline void setMockMillis(uint32_t ms) {
    _mock_millis = ms;
    _mock_us_carry = 0;
    _mock_esp_timer_us = (int64_t)ms * 1000LL;
}
inline void setMockMillisKeepUptime(uint32_t ms) {
    // Sets 32-bit millis() near/across wraparound without rewinding 64-bit esp_timer_get_time()
    const uint32_t delta = ms - _mock_millis;
    _mock_millis = ms;
    _mock_micros += delta * 1000UL;
    _mock_us_carry = 0;
    _mock_esp_timer_us += (int64_t)delta * 1000LL;
}
inline void advanceMockMillis(uint32_t ms) {
    _mock_millis += ms;
    _mock_micros += ms * 1000UL;
    _mock_esp_timer_us += (int64_t)ms * 1000LL;
}
inline void setMockMicros(uint32_t us) {
    _mock_micros = us;
}
inline void advanceMockMicros(uint32_t us) {
    _advanceMockSubMsUs(us);
}

// Interrupt tracking stubs
#define FALLING 2
#define RISING 3
#define CHANGE 4
extern bool _mock_isr_attached[64];
extern int  _mock_isr_mode[64];
extern void (*_mock_isr_fn[64])();
inline int digitalPinToInterrupt(int pin) { return pin; }
inline void attachInterrupt(int pin, void (*isr)(), int mode) {
    if (pin >= 0 && pin < 64) {
        _mock_isr_attached[pin] = true;
        _mock_isr_mode[pin] = mode;
        _mock_isr_fn[pin] = isr;
    }
}
inline void detachInterrupt(int pin) {
    if (pin >= 0 && pin < 64) {
        _mock_isr_attached[pin] = false;
        _mock_isr_mode[pin] = 0;
        _mock_isr_fn[pin] = nullptr;
    }
}

// ESP-IDF Critical Section Mocks
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL_ISR(mux) do { (void)(mux); } while(0)
#define portEXIT_CRITICAL_ISR(mux)  do { (void)(mux); } while(0)
#define portENTER_CRITICAL(mux)     do { (void)(mux); } while(0)
#define portEXIT_CRITICAL(mux)      do { (void)(mux); } while(0)

// Mock GPIO
extern uint8_t _mock_gpio[64];
extern uint8_t _mock_gpio_mode[64];
extern bool    _mock_gpio_configured[64];
extern bool    _mock_gpio_ext_low[64];
extern bool    _mock_gpio_glitch_low[64];
extern bool    _mock_gpio_glitch_high[64];
extern bool    _mock_enforce_periman;
extern void (*_mock_gpio_write_hook)(uint8_t pin, uint8_t prevVal, uint8_t newVal);
inline void pinMode(uint8_t pin, uint8_t mode) {
    if (pin < 64) {
        _mock_gpio_mode[pin] = mode;
        _mock_gpio_configured[pin] = true;
        if (mode == OUTPUT || (mode & OUTPUT_OPEN_DRAIN) == OUTPUT_OPEN_DRAIN) {
            if (_mock_gpio[pin] == LOW) {
                _mock_gpio_glitch_low[pin] = true;
            } else {
                _mock_gpio_glitch_high[pin] = true;
            }
        }
    }
}
inline void digitalWrite(uint8_t pin, uint8_t val) {
    if (pin < 64) {
        if (_mock_enforce_periman && !_mock_gpio_configured[pin]) {
            return; // Matches ESP32 Arduino Core 3.x perimanGetPinBus() guard
        }
        uint8_t prev = _mock_gpio[pin];
        _mock_gpio[pin] = val;
        if (_mock_gpio_write_hook) {
            _mock_gpio_write_hook(pin, prev, val);
        }
    }
}
inline int digitalRead(uint8_t pin) {
    if (pin >= 64) return 0;
    if (_mock_gpio_ext_low[pin]) return LOW;
    return _mock_gpio[pin];
}

// Math macros / functions
#ifndef min
#define min(a,b) ((a)<(b)?(a):(b))
#endif
#ifndef max
#define max(a,b) ((a)>(b)?(a):(b))
#endif
#ifndef abs
#define abs(x) ((x)>0?(x):-(x))
#endif
#ifndef constrain
#define constrain(amt,low,high) ((amt)<(low)?(low):((amt)>(high)?(high):(amt)))
#endif

// BSD / Arduino string utilities
#if defined(__linux__) && defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 38))
// glibc 2.38+ provides strlcpy in <string.h>
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__)
// BSD/macOS provides strlcpy in <string.h>
#else
inline size_t strlcpy(char* dst, const char* src, size_t size) {
    if (!dst || !src || size == 0) return 0;
    size_t srclen = strlen(src);
    size_t toCopy = srclen < size - 1 ? srclen : size - 1;
    memcpy(dst, src, toCopy);
    dst[toCopy] = '\0';
    return srclen;
}
#endif

// Arduino String class mock (minimal adapter)
class String : public std::string {
public:
    String() : std::string() {}
    String(const char* s) : std::string(s ? s : "") {}
    String(const std::string& s) : std::string(s) {}
    String(char c) : std::string(1, c) {}
    String(int val) : std::string(std::to_string(val)) {}
    String(unsigned int val) : std::string(std::to_string(val)) {}
    String(long val) : std::string(std::to_string(val)) {}
    String(unsigned long val) : std::string(std::to_string(val)) {}
    String(float val, int precision = 2) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%.*f", precision, (double)val);
        assign(buf);
    }
    String(double val, int precision = 2) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%.*f", precision, val);
        assign(buf);
    }
    
    int toInt() const { return atoi(c_str()); }
    char charAt(size_t index) const {
        return (index < size()) ? (*this)[index] : 0;
    }
    int indexOf(char c, size_t fromIndex = 0) const {
        size_t pos = find(c, fromIndex);
        return (pos == std::string::npos) ? -1 : (int)pos;
    }
    int indexOf(const String& str, size_t fromIndex = 0) const {
        size_t pos = find(str, fromIndex);
        return (pos == std::string::npos) ? -1 : (int)pos;
    }
    String substring(size_t from, size_t to = std::string::npos) const {
        if (from >= size()) return String("");
        if (to == std::string::npos || to > size()) return String(substr(from));
        return String(substr(from, to - from));
    }
    void toLowerCase() {
        for (auto& c : *this) c = tolower((unsigned char)c);
    }
    void toUpperCase() {
        for (auto& c : *this) c = toupper((unsigned char)c);
    }
    void trim() {
        size_t start = find_first_not_of(" \t\r\n");
        if (start == std::string::npos) { clear(); return; }
        size_t end = find_last_not_of(" \t\r\n");
        *this = substr(start, end - start + 1);
    }
};

// Mock Serial implementation
class MockSerial {
public:
    std::string outputBuffer;
    std::string inputBuffer;
    size_t inputPos = 0;
    int mockAvailableForWrite = 512;

    void reset() {
        outputBuffer.clear();
        inputBuffer.clear();
        inputPos = 0;
        mockAvailableForWrite = 512;
    }

    void feedInput(const std::string& s) {
        inputBuffer += s;
    }

    int available() const {
        return (int)(inputBuffer.size() - inputPos);
    }

    int read() {
        if (inputPos < inputBuffer.size()) {
            return (unsigned char)inputBuffer[inputPos++];
        }
        return -1;
    }

    size_t write(uint8_t c) {
        outputBuffer += (char)c;
        return 1;
    }

    size_t write(const uint8_t* buffer, size_t size) {
        if (buffer && size) {
            outputBuffer.append((const char*)buffer, size);
            return size;
        }
        return 0;
    }

    size_t print(const char* s) {
        if (!s) return 0;
        outputBuffer += s;
        return strlen(s);
    }

    size_t print(char c) { return write((uint8_t)c); }
    size_t print(int n, int base = DEC) {
        char buf[32];
        if (base == HEX) snprintf(buf, sizeof(buf), "%X", (unsigned int)n);
        else snprintf(buf, sizeof(buf), "%d", n);
        return print(buf);
    }
    size_t print(unsigned int n, int base = DEC) {
        char buf[32];
        if (base == HEX) snprintf(buf, sizeof(buf), "%X", n);
        else snprintf(buf, sizeof(buf), "%u", n);
        return print(buf);
    }
    size_t print(unsigned long n, int base = DEC) {
        char buf[32];
        if (base == HEX) snprintf(buf, sizeof(buf), "%lX", n);
        else snprintf(buf, sizeof(buf), "%lu", n);
        return print(buf);
    }
    size_t print(const String& s) { return print(s.c_str()); }

    size_t println(const char* s) {
        size_t n = print(s);
        outputBuffer += "\r\n";
        return n + 2;
    }
    size_t println(const String& s) { return println(s.c_str()); }
    size_t println(int n, int base = DEC) {
        size_t r = print(n, base);
        outputBuffer += "\r\n";
        return r + 2;
    }
    size_t println(unsigned int n, int base = DEC) {
        size_t r = print(n, base);
        outputBuffer += "\r\n";
        return r + 2;
    }
    size_t println(unsigned long n, int base = DEC) {
        size_t r = print(n, base);
        outputBuffer += "\r\n";
        return r + 2;
    }
    size_t println() {
        outputBuffer += "\r\n";
        return 2;
    }

#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    size_t printf(const char* format, ...) {
        char buf[512];
        va_list args;
        va_start(args, format);
        int len = vsnprintf(buf, sizeof(buf), format, args);
        va_end(args);
        if (len > 0) {
            size_t toAppend = ((size_t)len < sizeof(buf)) ? (size_t)len : sizeof(buf) - 1;
            outputBuffer.append(buf, toAppend);
            return toAppend;
        }
        return 0;
    }

    int availableForWrite() const { return mockAvailableForWrite; }

    size_t setRxBufferSize(size_t sz) { return sz; }

    void flush() {}
};

extern MockSerial Serial;

class EspClass {
public:
    bool rebooted = false;
    void restart() { rebooted = true; }
    void reset() { rebooted = false; }
};


inline EspClass ESP;
