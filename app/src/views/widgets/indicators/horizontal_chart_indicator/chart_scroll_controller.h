#pragma once

#include <cstdint>
#include <optional>

namespace eerie_leap::views::widgets::indicators {

// The history, not a queue of incoming values, absorbs jitter. Receipt times
// determine the cadence; the frame clock determines the distance travelled.
class ChartScrollController {
public:
    // One slot for the incoming sample, one for any unfinished motion.
    static constexpr int32_t HIDDEN_POINTS = 2;

    void OnSample(uint32_t received_ms, uint32_t now_ms, bool smooth);
    void Advance(uint32_t now_ms);
    void Reset();
    [[nodiscard]] int32_t Translation(float step_px) const;
    [[nodiscard]] bool Moving() const {
        return remaining_ms_ > 0.F;
    }

private:
    std::optional<uint32_t> last_received_ms_;
    uint32_t last_tick_ms_ = 0;
    float interval_ms_ = 0.F;
    float period_ms_ = 0.F;
    float remaining_ms_ = 0.F;

    [[nodiscard]] float RemainingSteps() const;
};

} // namespace eerie_leap::views::widgets::indicators
