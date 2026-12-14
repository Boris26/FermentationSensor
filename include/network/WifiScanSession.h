#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <esp_event.h>
#include <esp_wifi.h>
#include <atomic>

// One application owner of the global Arduino scan slot. Other code must not
// start scans concurrently. Driver results remain owned by Arduino's _scanDone.
class WifiScanSession {
public:
    ~WifiScanSession();
    bool begin();
    esp_err_t start(uint32_t now, uint32_t generation);
    void update(uint32_t now);
    void cancel(uint32_t now);
    bool beginBarrier(uint32_t now);
    bool barrierReady() const { return _barrierComplete; }
    bool barrierFailed() const { return _barrierFailed; }
    bool ready() const { return _state == State::Ready; }
    bool busy() const { return _state != State::Idle && _state != State::Ready && _state != State::Degraded; }
    bool degraded() const { return _state == State::Degraded; }
    bool canConnect() const { return !busy() && (_state != State::Degraded || _stopConfirmed); }
    esp_err_t resultStatus() const { return _result; }
    uint16_t resultCount() const { return _count; }
    bool copyResult(uint16_t index, wifi_ap_record_t& record) const;
    bool resultsValid(uint32_t now) const;
    void release();
    uint32_t completionMs() const { return _completionMs; }
    uint32_t generation() const { return _generation; }
private:
    enum class State : uint8_t { Idle, Barrier, Preparing, Running, Stopping, Fencing, Ready, Degraded };
    static void nativeEvent(void*, esp_event_base_t, int32_t, void*);
    bool requestFence(uint32_t now);
    void fail(esp_err_t error);
    void stop(uint32_t now);
    State _state = State::Idle;
    State _barrierReturnState = State::Idle;
    State _degradedOrigin = State::Idle;
    bool _recovering = false;
    bool _barrierComplete = false, _barrierFailed = false;
    bool _registered = false;
    bool _cancelled = false;
    bool _stopConfirmed = false;
    bool _fenceQueued = false;
    uint32_t _generation = 0, _startedMs = 0, _phaseMs = 0, _completionMs = 0;
    uint32_t _nativeBaseline = 0, _arduinoBaseline = 0, _resultSequence = 0;
    uint32_t _fenceToken = 0;
    uint16_t _count = 0;
    esp_err_t _result = ESP_OK;
    size_t _arduinoHandler = 0;
    esp_event_handler_instance_t _nativeHandler = nullptr, _fenceHandler = nullptr;
    std::atomic<uint32_t> _nativeSequence{0}, _nativeTime{0}, _nativeStatus{0};
    std::atomic<uint32_t> _arduinoSequence{0}, _fenceReceived{0}, _fencePostFailed{0};
};
