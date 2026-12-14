#pragma once

#include <stdint.h>

struct BubbleActivityWindow
{
    unsigned long startedAtMs = 0;
    unsigned long durationMs = 0;
    unsigned long completedAtMs = 0;
    uint16_t bubbleCount = 0;
    float averagePressureDeltaPa = 0.0f;
    uint32_t pressureSampleCount = 0;
    bool startsNewSegment = false;
};

// Aggregates technical bubble events using active RUNNING time only. Observed
// windows await acknowledgement in a bounded FIFO; overflow drops the newest
// window and is counted explicitly. Unobserved intervals are never measured zeroes.
class BubbleActivityAggregator
{
public:
    static constexpr uint8_t COMPLETED_WINDOW_CAPACITY = 8;
    explicit BubbleActivityAggregator(unsigned long windowDurationMs);
    void reconfigure(unsigned long windowDurationMs);

    void start(unsigned long nowMs);
    void update(unsigned long nowMs);
    void pause(unsigned long nowMs);
    void resume(unsigned long nowMs);
    void reset();
    void recordBubble();
    void recordPressureDelta(float pressureDeltaPa);

    bool isActive() const;
    bool isPaused() const;
    bool hasCompletedWindow() const;
    uint8_t completedWindowCount() const { return _completedCount; }
    const BubbleActivityWindow& completedWindow() const;
    void acknowledgeCompletedWindow();
    uint32_t completedWindowRevision() const;
    uint32_t droppedWindowCount() const;
    uint32_t unobservedWindowCount() const;

private:
    void completeWindow(unsigned long nextWindowStartedAtMs);

    unsigned long _windowDurationMs;
    BubbleActivityWindow _currentWindow;
    BubbleActivityWindow _completedWindows[COMPLETED_WINDOW_CAPACITY];
    uint8_t _completedHead = 0;
    uint8_t _completedCount = 0;
    unsigned long _activeElapsedMs = 0;
    unsigned long _lastUpdateMs = 0;
    float _pressureDeltaSum = 0.0f;
    uint32_t _pressureSampleCount = 0;
    bool _active = false;
    bool _paused = true;
    bool _segmentPending = false;
    uint32_t _completedWindowRevision = 0;
    uint32_t _droppedWindowCount = 0;
    uint32_t _unobservedWindowCount = 0;
};
