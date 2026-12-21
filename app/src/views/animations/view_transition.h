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
        bool interactive = false;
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
    // An interactive transition has no animation clock until the finger is lifted.
    void Seek(int32_t distance_px);
    void Settle(bool commit, Completion completed = nullptr, void* context = nullptr);
    bool IsRunning() const {
        return travel_ != 0;
    }
    bool IsInteractive() const {
        return IsRunning() && settings_.interactive;
    }
    bool IsEntering() const {
        return targets_.incoming != nullptr;
    }
    // Settle at the destination now, including the completion callback.
    void Finish();

private:
    Settings settings_;
    Targets targets_;
    Completion completed_ = nullptr;
    void* context_ = nullptr;
    int32_t travel_ = 0;
    int32_t position_ = 0;
    bool vertical_ = false;
    bool returning_ = false;

    void Animate(int32_t end, bool settling);
    void ClipToPanel() const;
    void SetOffset(int32_t pixels) const;
    static void Execute(void* context, int32_t pixels);

#ifdef CONFIG_GAUGE_TRANSITION_CACHE
    using Snapshot = std::unique_ptr<lv_draw_buf_t, decltype(&lv_draw_buf_destroy)>;
    Snapshot background_{ nullptr, lv_draw_buf_destroy };
    Snapshot foreground_{ nullptr, lv_draw_buf_destroy };
    lv_obj_t* cover_ = nullptr;
    lv_timer_t* capture_timer_ = nullptr;

    void PrepareCache();
    bool Capture();
    static void DrawCached(lv_event_t* event);
    void ReleaseCache();
#endif
};

} // namespace eerie_leap::views::animations
