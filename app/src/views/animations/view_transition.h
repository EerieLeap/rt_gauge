#pragma once

#include <cstdint>
#include <memory>

#include <lvgl.h>

#include "domain/ui_domain/models/navigation_intent.h"

namespace eerie_leap::views::animations {

using eerie_leap::domain::ui_domain::models::NavigationDirection;

// Fade a new group over the current one, or slide an overlay over a fading scrim.
class ViewTransition {
public:
    struct Settings {
        NavigationDirection direction = NavigationDirection::None;
        uint32_t duration_ms = 0;
        lv_anim_path_cb_t easing = lv_anim_path_ease_in_out;
    };

    struct Targets {
        lv_obj_t* incoming = nullptr;
        lv_obj_t* outgoing = nullptr;
        lv_obj_t* scrim = nullptr;

        bool IsGroupSwitch() const {
            return incoming != nullptr && outgoing != nullptr;
        }

        lv_obj_t* MovingGroup() const {
            return incoming != nullptr ? incoming : outgoing;
        }
    };

    using Completion = void (*)(void*) noexcept;

    ViewTransition() = default;
    ~ViewTransition();
    ViewTransition(const ViewTransition&) = delete;
    ViewTransition& operator=(const ViewTransition&) = delete;

    // The caller holds the LVGL lock and keeps the targets alive until completion, which can be inline.
    void Start(Settings settings, Targets targets, Completion completed = nullptr, void* context = nullptr);
    bool IsRunning() const {
        return travel_ != 0;
    }
    // Settle at the destination now, including the completion callback.
    void Finish();

private:
    Targets targets_;
    Completion completed_ = nullptr;
    void* context_ = nullptr;
    int32_t travel_ = 0;
    bool vertical_ = false;

    void ClipToPanel() const;
    void SetOffset(int32_t pixels) const;
    static void Execute(void* context, int32_t pixels);

#ifdef CONFIG_GAUGE_TRANSITION_CACHE
    using Snapshot = std::unique_ptr<lv_draw_buf_t, decltype(&lv_draw_buf_destroy)>;
    Snapshot background_{ nullptr, lv_draw_buf_destroy };
    Snapshot foreground_{ nullptr, lv_draw_buf_destroy };
    lv_obj_t* cover_ = nullptr;

    bool Capture();
    static void DrawCached(lv_event_t* event);
    void ReleaseCache();
#endif
};

} // namespace eerie_leap::views::animations
