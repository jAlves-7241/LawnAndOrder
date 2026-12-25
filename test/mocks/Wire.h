#pragma once

#include <stdint.h>
#include <stddef.h>
#include <map>
#include <utility>
#include <vector>

class TwoWire {
public:
    using TxHandler = uint8_t (*)(uint8_t addr, const uint8_t* txBuf, size_t txLen);
    using RxHandler = size_t (*)(uint8_t addr, uint8_t* rxBuf, size_t qty);

    std::vector<uint8_t> detectedAddresses;
    uint32_t beginCalls = 0;
    bool beginFail = false;
    bool endFail = false;
    bool initialized = false;
    bool buffersFreed = false;
    bool enforceInitialized = false;
    bool simulateCore3MutexLeak = false;
    bool mutexLeaked = false;
    bool deadlockDetected = false;
    uint32_t endCalls = 0;
    uint16_t lastTimeoutMs = 0;

    bool begin() {
        beginCalls++;
        if (simulateCore3MutexLeak && mutexLeaked) {
            deadlockDetected = true;
            return false;
        }
        if (initialized) {
            // Mirrors Core 3.x TwoWire::begin(): if i2cIsInit(num) is still true after a
            // failed TwoWire::end(), allocateWireBuffer() is skipped and buffers stay NULL.
            return true;
        }
        initialized = !beginFail;
        if (initialized) buffersFreed = false;
        return initialized;
    }
    bool begin(int sda, int scl) {
        (void)sda; (void)scl;
        return begin();
    }
    bool end() {
        endCalls++;
        if (simulateCore3MutexLeak && mutexLeaked) {
            deadlockDetected = true;
            return false;
        }
        if (endFail) {
            // Mirrors Core 3.x TwoWire::end(): freeWireBuffer() runs unconditionally even
            // when i2cDeinit() fails and leaves i2cIsInit(num) == true.
            buffersFreed = true;
            return false;
        }
        initialized = false;
        buffersFreed = true;
        return true;
    }
    void setTimeOut(uint16_t ms) { lastTimeoutMs = ms; }

    void setSlaveHandlers(uint8_t addr, TxHandler tx, RxHandler rx) {
        if (!tx && !rx) {
            _slaves.erase(addr);
        } else {
            _slaves[addr] = std::make_pair(tx, rx);
        }
    }

    void beginTransmission(uint8_t addr) {
        _lastAddr = addr;
        _txBuf.clear();
    }

    size_t write(uint8_t data) {
        _txBuf.push_back(data);
        return 1;
    }

    size_t write(const uint8_t* data, size_t len) {
        if (!data || len == 0) return 0;
        _txBuf.insert(_txBuf.end(), data, data + len);
        return len;
    }

    uint8_t endTransmission(bool sendStop = true) {
        (void)sendStop;
        if ((enforceInitialized || simulateCore3MutexLeak) && (!initialized || buffersFreed)) {
            // Mirrors Arduino-ESP32 Core 3.x TwoWire::endTransmission() returning 4 on
            // txBuffer == NULL without releasing TwoWire::lock acquired in beginTransmission().
            if (simulateCore3MutexLeak) mutexLeaked = true;
            return 4;
        }
        auto it = _slaves.find(_lastAddr);
        if (it != _slaves.end() && it->second.first) {
            return it->second.first(_lastAddr, _txBuf.empty() ? nullptr : _txBuf.data(), _txBuf.size());
        }
        for (uint8_t a : detectedAddresses) {
            if (a == _lastAddr) return 0;
        }
        return 2; // Not found
    }

    size_t requestFrom(uint8_t addr, size_t qty) {
        _rxBuf.clear();
        _rxPos = 0;
        if ((enforceInitialized || simulateCore3MutexLeak) && (!initialized || buffersFreed)) {
            return 0;
        }
        auto it = _slaves.find(addr);
        if (it != _slaves.end() && it->second.second && qty > 0) {
            _rxBuf.resize(qty);
            size_t got = it->second.second(addr, _rxBuf.data(), qty);
            _rxBuf.resize(got);
            return got;
        }
        return 0;
    }

    int read() {
        if (_rxPos < _rxBuf.size()) {
            return _rxBuf[_rxPos++];
        }
        return -1;
    }

    void reset() {
        detectedAddresses.clear();
        _slaves.clear();
        beginCalls = 0;
        beginFail = false;
        endFail = false;
        initialized = false;
        buffersFreed = false;
        enforceInitialized = false;
        simulateCore3MutexLeak = false;
        mutexLeaked = false;
        deadlockDetected = false;
        endCalls = 0;
        lastTimeoutMs = 0;
        _txBuf.clear();
        _rxBuf.clear();
        _rxPos = 0;
        _lastAddr = 0;
    }

private:
    uint8_t _lastAddr = 0;
    std::map<uint8_t, std::pair<TxHandler, RxHandler>> _slaves;
    std::vector<uint8_t> _txBuf;
    std::vector<uint8_t> _rxBuf;
    size_t _rxPos = 0;
};

extern TwoWire Wire;
inline TwoWire Wire;
