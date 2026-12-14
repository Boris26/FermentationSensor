#include "sensors/BubbleActivityAggregator.h"

#include <limits.h>

namespace {
void addSaturating(uint32_t& counter, unsigned long count)
{
    counter += count > UINT32_MAX - counter ? UINT32_MAX - counter : count;
}
}

BubbleActivityAggregator::BubbleActivityAggregator(unsigned long windowDurationMs)
    : _windowDurationMs(windowDurationMs)
{
}

void BubbleActivityAggregator::reconfigure(unsigned long windowDurationMs)
{
    _windowDurationMs = windowDurationMs;
    reset();
}

void BubbleActivityAggregator::start(unsigned long nowMs)
{
    _currentWindow = BubbleActivityWindow();
    _currentWindow.startedAtMs = nowMs;
    _currentWindow.durationMs = _windowDurationMs;
    _segmentPending = true;
    _activeElapsedMs = 0;
    _lastUpdateMs = nowMs;
    _pressureDeltaSum = 0.0f;
    _pressureSampleCount = 0;
    _active = true;
    _paused = false;
}

void BubbleActivityAggregator::update(unsigned long nowMs)
{
    if (!_active || _paused || _windowDurationMs == 0) return;

    unsigned long elapsed = nowMs - _lastUpdateMs;
    _lastUpdateMs = nowMs;

    if (elapsed >= _windowDurationMs - _activeElapsedMs) {
        const unsigned long remaining = _windowDurationMs - _activeElapsedMs;
        elapsed -= remaining;
        completeWindow(nowMs - elapsed);
        // No samples/events were recorded in the subsequent skipped intervals.
        // Advance them arithmetically, without filling the FIFO or looping once
        // per boundary after a long gap (window duration can be as short as 1 ms).
        addSaturating(_unobservedWindowCount, elapsed / _windowDurationMs);
        elapsed %= _windowDurationMs;
        _currentWindow.startedAtMs = nowMs - elapsed;
    }
    _activeElapsedMs += elapsed;
}

void BubbleActivityAggregator::pause(unsigned long nowMs)
{
    if (!_active || _paused) return;
    update(nowMs);
    _paused = true;
}

void BubbleActivityAggregator::resume(unsigned long nowMs)
{
    if (!_active || !_paused) return;
    _lastUpdateMs = nowMs;
    _paused = false;
    _segmentPending = true;
}

void BubbleActivityAggregator::reset()
{
    _currentWindow = BubbleActivityWindow();
    _completedHead = 0;
    _completedCount = 0;
    _activeElapsedMs = 0;
    _lastUpdateMs = 0;
    _pressureDeltaSum = 0.0f;
    _pressureSampleCount = 0;
    _active = false;
    _paused = true;
    _completedWindowRevision = 0;
    _segmentPending = false;
    _droppedWindowCount = 0;
    _unobservedWindowCount = 0;
}

void BubbleActivityAggregator::recordBubble()
{
    if (!_active || _paused) return;
    if (_currentWindow.bubbleCount < UINT16_MAX) ++_currentWindow.bubbleCount;
}

void BubbleActivityAggregator::recordPressureDelta(float pressureDeltaPa)
{
    if (!_active || _paused) return;
    _pressureDeltaSum += pressureDeltaPa;
    ++_pressureSampleCount;
}

bool BubbleActivityAggregator::isActive() const { return _active; }
bool BubbleActivityAggregator::isPaused() const { return _paused; }
bool BubbleActivityAggregator::hasCompletedWindow() const { return _completedCount > 0; }

const BubbleActivityWindow& BubbleActivityAggregator::completedWindow() const
{
    return _completedWindows[_completedHead];
}

void BubbleActivityAggregator::acknowledgeCompletedWindow()
{
    if (_completedCount == 0) return;
    _completedHead = (_completedHead + 1) % COMPLETED_WINDOW_CAPACITY;
    --_completedCount;
    ++_completedWindowRevision;
}

uint32_t BubbleActivityAggregator::completedWindowRevision() const
{
    return _completedWindowRevision;
}

uint32_t BubbleActivityAggregator::droppedWindowCount() const { return _droppedWindowCount; }
uint32_t BubbleActivityAggregator::unobservedWindowCount() const { return _unobservedWindowCount; }

void BubbleActivityAggregator::completeWindow(unsigned long nextWindowStartedAtMs)
{
    if (_pressureSampleCount == 0) {
        addSaturating(_unobservedWindowCount, 1);
    } else if (_completedCount == COMPLETED_WINDOW_CAPACITY) {
        // Keep the oldest unacknowledged measurements intact under backpressure.
        addSaturating(_droppedWindowCount, 1);
    } else {
        const uint8_t tail = (_completedHead + _completedCount) % COMPLETED_WINDOW_CAPACITY;
        BubbleActivityWindow& completed = _completedWindows[tail];
        completed = _currentWindow;
        completed.startsNewSegment = _segmentPending;
        _segmentPending = false;
        completed.pressureSampleCount = _pressureSampleCount;
        completed.averagePressureDeltaPa =
            _pressureDeltaSum / static_cast<float>(_pressureSampleCount);
        completed.completedAtMs = nextWindowStartedAtMs;
        if (_completedCount == 0) ++_completedWindowRevision;
        ++_completedCount;
    }
    _currentWindow = BubbleActivityWindow();
    _currentWindow.startedAtMs = nextWindowStartedAtMs;
    _currentWindow.durationMs = _windowDurationMs;
    _pressureDeltaSum = 0.0f;
    _pressureSampleCount = 0;
    _activeElapsedMs = 0;
}
