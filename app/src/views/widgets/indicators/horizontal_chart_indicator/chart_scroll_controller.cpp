#include <algorithm>
#include <cmath>

#include "chart_scroll_controller.h"

namespace eerie_leap::views::widgets::indicators {

namespace {

constexpr uint32_t STALL_MS = 10000;
// Leave a little room for jitter on a live feed, only after observing a change in cadence.
constexpr float MAX_LEAD_MS = 16.F;

} // namespace

void ChartScrollController::Reset() {
    *this = {};
}

void ChartScrollController::Advance(uint32_t now_ms) {
    const uint32_t elapsed = now_ms - last_tick_ms_;
    last_tick_ms_ = now_ms;
    // Subtract whole milliseconds, not a rounded fraction of a step on every frame.
    remaining_ms_ = std::max(0.F, remaining_ms_ - static_cast<float>(elapsed));
}

void ChartScrollController::OnSample(uint32_t received_ms, uint32_t now_ms, bool smooth) {
    const auto previous = last_received_ms_;
    last_received_ms_ = received_ms;
    const uint32_t elapsed = received_ms - previous.value_or(received_ms);
    if(!smooth || !previous || elapsed > STALL_MS) {
        interval_ms_ = 0.F;
        remaining_ms_ = 0.F;
        return;
    }

    Advance(now_ms);
    const float unfinished = RemainingSteps();
    // SHIFT moved the series one slot left. Undo just that shift without
    // discarding the fractional part of the previous scroll.
    const float distance = std::min(unfinished + 1.F, static_cast<float>(HIDDEN_POINTS));
    const float measured = static_cast<float>(std::max(1U, elapsed));
    if(interval_ms_ == 0.F || unfinished >= 1.F || measured < interval_ms_ * 0.5F) {
        // A burst or a much faster stream: clear the outstanding distance
        // over the new interval rather than playing out stale history.
        interval_ms_ = measured;
        period_ms_ = measured / distance;
        remaining_ms_ = measured;
    } else {
        const float error = measured - interval_ms_;
        interval_ms_ += error * 0.125F;
        // Correct phase over several samples, not in one visible position jump.
        const float lead = std::min({ std::abs(error), MAX_LEAD_MS, interval_ms_ * 0.15F });
        const float correction = (lead - unfinished * interval_ms_) * 0.25F;
        period_ms_ = std::max(1.F, interval_ms_ + correction);
        remaining_ms_ = distance * period_ms_;
    }
}

float ChartScrollController::RemainingSteps() const {
    return Moving() ? remaining_ms_ / period_ms_ : 0.F;
}

int32_t ChartScrollController::Translation(float step_px) const {
    return static_cast<int32_t>(std::lround(RemainingSteps() * step_px));
}

} // namespace eerie_leap::views::widgets::indicators
