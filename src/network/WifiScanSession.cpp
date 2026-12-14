#include "network/WifiScanSession.h"
#include "network/SerialLogger.h"
#include <cstring>

// Exported by the pinned Arduino 2.0.17 WiFiGeneric.cpp. Called only on the
// existing native event task, NEVER on the sensor/application loop.
extern esp_err_t postArduinoEvent(arduino_event_t* event);
ESP_EVENT_DEFINE_BASE(FERMENTATION_SCAN_FENCE);
namespace {
constexpr uint32_t ScanTimeoutMs = 6000;
constexpr uint32_t FenceTimeoutMs = 2000;
constexpr uint32_t MaxResultAgeMs = 10000;
std::atomic<uint32_t> nextFence{1};
struct FenceRequest { uint32_t token; };
}

WifiScanSession::~WifiScanSession() {
    if (_arduinoHandler) WiFi.removeEvent(_arduinoHandler);
    if (_nativeHandler) esp_event_handler_instance_unregister(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, _nativeHandler);
    if (_fenceHandler) esp_event_handler_instance_unregister(FERMENTATION_SCAN_FENCE, 0, _fenceHandler);
}

bool WifiScanSession::begin() {
    if (_registered) return true;
    // Register after WiFi.mode(): Arduino's native bridge precedes this observer
    // in the default ESP event loop's registration order.
    if (esp_event_handler_instance_register(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, nativeEvent, this, &_nativeHandler) != ESP_OK) return false;
    if (esp_event_handler_instance_register(FERMENTATION_SCAN_FENCE, 0, nativeEvent, this, &_fenceHandler) != ESP_OK) {
        esp_event_handler_instance_unregister(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, _nativeHandler);
        _nativeHandler = nullptr;
        return false;
    }
    _arduinoHandler = WiFi.onEvent([this](WiFiEvent_t event, WiFiEventInfo_t info) {
        if (event == ARDUINO_EVENT_WIFI_SCAN_DONE) _arduinoSequence.fetch_add(1, std::memory_order_release);
        else if (event == ARDUINO_EVENT_MAX) _fenceReceived.store(info.wifi_scan_done.status, std::memory_order_release);
    });
    _registered = _arduinoHandler != 0;
    if (!_registered) {
        esp_event_handler_instance_unregister(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, _nativeHandler);
        esp_event_handler_instance_unregister(FERMENTATION_SCAN_FENCE, 0, _fenceHandler);
        _nativeHandler = nullptr;
        _fenceHandler = nullptr;
    }
    return _registered;
}

void WifiScanSession::nativeEvent(void* context, esp_event_base_t base, int32_t, void* data) {
    auto& self = *static_cast<WifiScanSession*>(context);
    if (base == WIFI_EVENT) {
        const auto& event = *static_cast<wifi_event_sta_scan_done_t*>(data);
        self._nativeStatus.store(event.status, std::memory_order_relaxed);
        self._nativeTime.store(static_cast<uint32_t>(millis()), std::memory_order_relaxed);
        self._nativeSequence.fetch_add(1, std::memory_order_release);
    } else {
        const auto token = static_cast<FenceRequest*>(data)->token;
        arduino_event_t marker{};
        // MAX is an otherwise unused event: no WiFiGeneric state transition.
        // Wildcard user handlers see it; ours only publishes its fixed token.
        marker.event_id = ARDUINO_EVENT_MAX;
        marker.event_info.wifi_scan_done.status = token;
        if (postArduinoEvent(&marker) != ESP_OK) self._fencePostFailed.store(token, std::memory_order_release);
    }
}

bool WifiScanSession::requestFence(uint32_t) {
    if (_fenceQueued && _fencePostFailed.load(std::memory_order_acquire) != _fenceToken) return true;
    _fenceQueued = false;
    _fencePostFailed.store(0, std::memory_order_relaxed);
    FenceRequest request{_fenceToken};
    const esp_err_t error = esp_event_post(FERMENTATION_SCAN_FENCE, 0, &request, sizeof(request), 0);
    if (error == ESP_OK) _fenceQueued = true;
    return _fenceQueued;
}


bool WifiScanSession::beginBarrier(uint32_t now) {
    if (!_registered || (_state != State::Idle && _state != State::Degraded)) return false;
    _barrierReturnState = _state;
    _barrierComplete = false;
    _barrierFailed = false;
    _phaseMs = now;
    _fenceToken = nextFence.fetch_add(1, std::memory_order_relaxed);
    _fenceQueued = false;
    _state = State::Barrier;
    requestFence(now);
    return true;
}

esp_err_t WifiScanSession::start(uint32_t now, uint32_t generation) {
    if (!_registered) return ESP_ERR_INVALID_STATE;
    if (_state != State::Idle) return ESP_ERR_WIFI_STATE;
    if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) return ESP_ERR_WIFI_STATE;
    _generation = generation;
    _phaseMs = now;
    _count = 0;
    _cancelled = false;
    _recovering = false;
    _stopConfirmed = false;
    _result = ESP_OK;
    _fenceToken = nextFence.fetch_add(1, std::memory_order_relaxed);
    _fenceQueued = false;
    _state = State::Preparing;
    requestFence(now);
    return ESP_OK;
}

void WifiScanSession::fail(esp_err_t error) {
    _result = error;
    _count = 0;
    _state = State::Ready;
}

void WifiScanSession::stop(uint32_t now) {
    _cancelled = true;
    const esp_err_t error = esp_wifi_scan_stop();
    _stopConfirmed = error == ESP_OK;
    Serial.print("WIFI_AP_SCAN_STOP generation="); Serial.print(_generation);
    Serial.print(" error="); Serial.println(error);
    _result = error == ESP_OK ? ESP_ERR_TIMEOUT : error;
    _phaseMs = now;
    _state = State::Stopping;
}

void WifiScanSession::cancel(uint32_t now) {
    if (_state == State::Running) stop(now);
    else if (_state == State::Preparing || _state == State::Fencing || _state == State::Degraded) _cancelled = true;
    else if (_state == State::Ready) release();
}

void WifiScanSession::update(uint32_t now) {
    if (_state == State::Degraded) {
        // Recovery needs real completion/fence evidence, never elapsed time.
        if (_degradedOrigin == State::Stopping &&
            _nativeSequence.load(std::memory_order_acquire) != _nativeBaseline) {
            _recovering = true;
            _state = State::Stopping;
        } else if (_degradedOrigin == State::Preparing || _degradedOrigin == State::Fencing) {
            requestFence(now);
            if (_fenceReceived.load(std::memory_order_acquire) != _fenceToken) return;
            _recovering = true;
            _cancelled = true;
            _state = _degradedOrigin;
        } else return;
    }
    if (_state == State::Idle || _state == State::Ready) return;
    if (_state == State::Preparing || _state == State::Fencing || _state == State::Barrier) {
        requestFence(now);
        if (_fenceReceived.load(std::memory_order_acquire) == _fenceToken) {
            if (_state == State::Barrier) {
                _barrierComplete = true;
                _state = _barrierReturnState;
                return;
            }
            if (_state == State::Preparing) {
                // The fence proves previously posted Arduino _scanDone calls
                // finished, including a completed foreign scan before begin().
                WiFi.scanDelete();
                if (_cancelled) { fail(ESP_ERR_INVALID_STATE); if (_recovering) release(); return; }
                _nativeBaseline = _nativeSequence.load(std::memory_order_acquire);
                _arduinoBaseline = _arduinoSequence.load(std::memory_order_acquire);
                wifi_scan_config_t config{};
                config.channel = 0;
                config.show_hidden = true;
                config.scan_type = WIFI_SCAN_TYPE_ACTIVE;
                config.scan_time.active.min = 100;
                config.scan_time.active.max = 300;
                config.scan_time.passive = 360;
                config.home_chan_dwell_time = 30;
                _startedMs = now;
                const esp_err_t error = esp_wifi_scan_start(&config, false);
                Serial.print("WIFI_AP_SCAN_STARTED generation="); Serial.print(_generation);
                Serial.print(" nativeError="); Serial.println(error);
                if (error != ESP_OK) { fail(error); return; }
                _state = State::Running;
            } else {
                const uint32_t native = _nativeSequence.load(std::memory_order_acquire);
                const uint32_t arduino = _arduinoSequence.load(std::memory_order_acquire);
                if (static_cast<uint32_t>(native - _nativeBaseline) != 1 ||
                    static_cast<uint32_t>(arduino - _arduinoBaseline) > 1) {
                    WiFi.scanDelete(); fail(ESP_ERR_INVALID_STATE); if (_recovering) release(); return;
                }
                // If Arduino malloc dropped its event, native completion plus
                // this FIFO fence proves no old _scanDone remains queued.
                if (static_cast<uint32_t>(arduino - _arduinoBaseline) == 0) WiFiScanClass::_scanDone();
                const int16_t count = WiFi.scanComplete();
                const bool valid = !_cancelled && _nativeStatus.load(std::memory_order_relaxed) == 0 &&
                    static_cast<uint32_t>(_completionMs - _startedMs) <= ScanTimeoutMs &&
                    static_cast<uint32_t>(now - _completionMs) <= MaxResultAgeMs && count >= 0;
                _resultSequence = native;
                if (valid) { _count = static_cast<uint16_t>(count); _result = ESP_OK; _state = State::Ready; }
                else { WiFi.scanDelete(); fail(_result == ESP_OK ? ESP_FAIL : _result); }
                Serial.print("WIFI_AP_SCAN_RESULT generation="); Serial.print(_generation);
                Serial.print(" nativeStatus="); Serial.print(_nativeStatus.load(std::memory_order_relaxed));
                Serial.print(" completedMs="); Serial.print(_completionMs);
                Serial.print(" processedMs="); Serial.print(now);
                Serial.print(" count="); Serial.print(_count);
                Serial.print(" error="); Serial.println(_result);
                if (_recovering) release();
            }
        } else if (static_cast<uint32_t>(now - _phaseMs) >= FenceTimeoutMs) {
            if (_state == State::Barrier) {
                _barrierFailed = true;
                _state = _barrierReturnState;
                return;
            }
            _result = ESP_ERR_TIMEOUT;
            _stopConfirmed = _state == State::Preparing || _state == State::Fencing;
            _degradedOrigin = _state;
            _state = State::Degraded;
            Serial.println("WIFI_AP_SCAN_DEGRADED reason=event_fence_missing");
        }
        return;
    }
    const uint32_t sequence = _nativeSequence.load(std::memory_order_acquire);
    if (sequence != _nativeBaseline) {
        _completionMs = _nativeTime.load(std::memory_order_relaxed);
        _phaseMs = now;
        _fenceToken = nextFence.fetch_add(1, std::memory_order_relaxed);
        _fenceQueued = false;
        _state = State::Fencing;
        requestFence(now);
    } else if (_state == State::Running && static_cast<uint32_t>(now - _startedMs) >= ScanTimeoutMs) stop(now);
    else if (_state == State::Stopping && static_cast<uint32_t>(now - _phaseMs) >= FenceTimeoutMs) {
        _degradedOrigin = _state;
        _state = State::Degraded;
        Serial.println("WIFI_AP_SCAN_DEGRADED reason=native_completion_missing");
    }
}

bool WifiScanSession::resultsValid(uint32_t now) const {
    return ready() && _result == ESP_OK &&
        static_cast<uint32_t>(now - _completionMs) <= MaxResultAgeMs &&
        _nativeSequence.load(std::memory_order_acquire) == _resultSequence;
}

bool WifiScanSession::copyResult(uint16_t index, wifi_ap_record_t& record) const {
    if (!resultsValid(static_cast<uint32_t>(millis())) || index >= _count) return false;
    const void* entry = WiFiScanClass::getScanInfoByIndex(static_cast<int>(index));
    if (!entry) return false;
    std::memcpy(&record, entry, sizeof(record));
    return true;
}

void WifiScanSession::release() {
    if (_state != State::Ready) return;
    WiFi.scanDelete();
    _count = 0;
    _state = State::Idle;
    _recovering = false;
}
