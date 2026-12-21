#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <zephyr/kernel.h>

#include "domain/ui_domain/models/navigation_intent.h"

namespace eerie_leap::domain::ui_domain::services {

using eerie_leap::domain::ui_domain::models::NavigationDirection;
using eerie_leap::domain::ui_domain::models::NavigationIntent;

class NavigationService {
private:
    static constexpr size_t HISTORY_DEPTH = 8;

    std::vector<uint32_t> screen_group_ids_;
    std::optional<uint32_t> active_screen_group_id_;

    std::array<uint32_t, HISTORY_DEPTH> history_{};
    size_t history_count_ = 0;

    std::optional<uint32_t> active_overlay_screen_id_;

    mutable k_mutex lock_{};

    void PushHistory(uint32_t screen_group_id);
    std::optional<uint32_t> PeekHistory() const;
    void PopHistory();
    int RequestGroup(uint32_t screen_group_id, bool record_history, std::optional<uint32_t>& screen_group_to_publish);
    static void PublishGroup(const std::optional<uint32_t>& screen_group_to_publish, NavigationDirection direction);
    std::optional<uint32_t> AdjacentGroup(NavigationDirection direction) const;
    int Step(NavigationDirection direction);

public:
    NavigationService();
    ~NavigationService() = default;

    // Copying would duplicate lock_, whose wait queue is tied to its address.
    NavigationService(const NavigationService&) = delete;
    NavigationService& operator=(const NavigationService&) = delete;

    // Forgets the groups, the history, the active group and an open overlay, for a UI that is about to be
    // rebuilt from another configuration. SetGroupIds() and SetActiveGroupId() follow.
    void Reset();

    void SetGroupIds(std::vector<uint32_t> screen_group_ids);
    void SetActiveGroupId(uint32_t screen_group_id);

    int GoToGroup(uint32_t screen_group_id, NavigationDirection direction = NavigationDirection::Left);
    // Resolve a drag destination without publishing, changing the selection or recording history.
    std::optional<uint32_t> PeekAdjacentGroup(NavigationDirection direction) const;
    int Next();
    int Previous();
    int Back();
    int ShowOverlay(uint32_t screen_id, NavigationDirection direction = NavigationDirection::Up);
    int CloseOverlay(NavigationDirection direction = NavigationDirection::Down);

    int Handle(NavigationIntent intent, uint32_t argument = 0);

    std::optional<uint32_t> GetActiveGroupId() const;
    bool IsOverlayActive() const;
    // The overlay a request was taken for and not closed since; what the view layer checks an event against.
    std::optional<uint32_t> GetActiveOverlayId() const;
};

} // namespace eerie_leap::domain::ui_domain::services
