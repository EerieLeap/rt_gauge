#include <algorithm>
#include <cstdlib>
#include <limits>
#include <utility>

#include <zephyr/logging/log.h>

#ifdef CONFIG_GAUGE_TRANSITION_CACHE
    #include <lvgl_hooks/gauge_draw_sw.h>
    #include <lvgl_mem.h>
    #include <misc/cache/instance/lv_image_cache.h>
    #include <misc/lv_area_private.h>
#endif

#include "domain/ui_domain/lvgl_lock.h"

#include "view_transition.h"

namespace eerie_leap::views::animations {

using eerie_leap::domain::ui_domain::ScopedLvglLock;

LOG_MODULE_REGISTER(view_transition_logger);

ViewTransition::~ViewTransition() {
    ScopedLvglLock lvgl_guard;
    Finish();
}

void ViewTransition::Start(Settings settings, Targets targets, Completion completed, void* context) {
    const auto direction = settings.direction;
    const bool vertical = direction == NavigationDirection::Up || direction == NavigationDirection::Down;

    // Closing a partially open overlay starts where it is, not at the fully open position.
    int32_t from = 0;
    if(targets.outgoing != nullptr && targets.outgoing == targets_.incoming && vertical == vertical_)
        from = vertical ? lv_obj_get_style_translate_y(targets.outgoing, LV_PART_MAIN)
                        : lv_obj_get_style_translate_x(targets.outgoing, LV_PART_MAIN);

    Finish();
    settings_ = settings;
    targets_ = targets;
    completed_ = completed;
    context_ = context;
    vertical_ = vertical;

    if(direction == NavigationDirection::None || settings.duration_ms == 0) {
        Finish();
        return;
    }

    auto* moving = targets.MovingGroup();
    if(moving == nullptr || settings.easing == nullptr || settings.duration_ms > std::numeric_limits<int32_t>::max()) {
        LOG_ERR("Invalid view transition, switching immediately.");
        Finish();
        return;
    }

    const auto* display = lv_obj_get_display(moving);
    const int32_t extent = vertical ? lv_display_get_vertical_resolution(display)
                                    : lv_display_get_horizontal_resolution(display);
    const int32_t distance = targets.IsGroupSwitch() ? extent * 3 / 4 : extent;
    travel_ = direction == NavigationDirection::Left || direction == NavigationDirection::Up ? -distance : distance;
    if(travel_ == 0 || (!settings.interactive && from == travel_)) {
        Finish();
        return;
    }

    if(targets.IsGroupSwitch()) {
        // Groups normally share the view's background. Cover the old widgets even where the new group is empty.
        lv_obj_move_foreground(moving);
        lv_obj_set_style_bg_color(
            moving, lv_obj_get_style_bg_color(lv_obj_get_parent(moving), LV_PART_MAIN), LV_PART_MAIN
        );
        lv_obj_set_style_bg_opa(moving, LV_OPA_COVER, LV_PART_MAIN);
    }
    position_ = from;
#ifndef CONFIG_GAUGE_TRANSITION_CACHE
    ClipToPanel();
#endif
    if(!settings.interactive) {
        Animate(travel_, false);
        return;
    }

    Execute(this, from);
#ifdef CONFIG_GAUGE_TRANSITION_CACHE
    // Like the animation start callback, this runs once on the renderer's stack, not on the render queue.
    capture_timer_ = lv_timer_create(
        [](lv_timer_t* timer) {
            auto* self = static_cast<ViewTransition*>(lv_timer_get_user_data(timer));
            self->capture_timer_ = nullptr;
            self->PrepareCache();
        },
        0, this
    );
    if(capture_timer_ != nullptr) {
        lv_timer_set_repeat_count(capture_timer_, 1);
    } else {
        LOG_WRN("Failed to schedule transition capture, drawing the live views.");
        ClipToPanel();
    }
#endif
}

void ViewTransition::Seek(int32_t distance_px) {
    if(!IsInteractive())
        return;

    const int32_t distance = std::clamp(distance_px, 0, std::abs(travel_));
    const int32_t position = travel_ < 0 ? -distance : distance;
    if(position != position_)
        Execute(this, position);
}

void ViewTransition::Settle(bool commit, Completion completed, void* context) {
    if(!IsInteractive())
        return;

    settings_.interactive = false;
    returning_ = !commit;
    if(completed != nullptr) {
        completed_ = completed;
        context_ = context;
    }
    Animate(commit ? travel_ : 0, true);
}

void ViewTransition::Animate(int32_t end, bool settling) {
    if(position_ == end) {
        Finish();
        return;
    }

    uint32_t duration = settings_.duration_ms;
    if(settling) {
        const uint64_t remaining = std::abs(end - position_);
        duration = std::max(1U, static_cast<uint32_t>(duration * remaining / std::abs(travel_)));
    }

    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_var(&animation, this);
    lv_anim_set_user_data(&animation, this);
    lv_anim_set_values(&animation, position_, end);
    lv_anim_set_duration(&animation, duration);
    lv_anim_set_path_cb(&animation, settling ? lv_anim_path_ease_out : settings_.easing);
    lv_anim_set_exec_cb(&animation, Execute);
#ifdef CONFIG_GAUGE_TRANSITION_CACHE
    if(!settling)
        lv_anim_set_start_cb(&animation, [](lv_anim_t* anim) {
            static_cast<ViewTransition*>(lv_anim_get_user_data(anim))->PrepareCache();
        });
#endif
    lv_anim_set_completed_cb(&animation, [](lv_anim_t* anim) {
        static_cast<ViewTransition*>(lv_anim_get_user_data(anim))->Finish();
    });
    if(lv_anim_start(&animation) == nullptr) {
        LOG_ERR("Failed to allocate a view transition, switching immediately.");
        Finish();
    }
}

void ViewTransition::ClipToPanel() const {
    if(IS_ENABLED(CONFIG_GAUGE_ROUND_PANEL)) {
        auto* moving = targets_.MovingGroup();
        lv_obj_set_style_radius(moving, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_clip_corner(moving, true, LV_PART_MAIN);
    }
}

void ViewTransition::SetOffset(int32_t pixels) const {
    auto* object = targets_.MovingGroup();
    if(vertical_)
        lv_obj_set_style_translate_y(object, pixels, LV_PART_MAIN);
    else
        lv_obj_set_style_translate_x(object, pixels, LV_PART_MAIN);
}

void ViewTransition::Execute(void* context, int32_t pixels) {
    auto* self = static_cast<ViewTransition*>(context);
    self->position_ = pixels;
    const auto& targets = self->targets_;
    self->SetOffset(targets.incoming != nullptr ? pixels - self->travel_ : pixels);

    const int32_t progress = std::clamp(pixels * LV_OPA_COVER / self->travel_, 0, int32_t{ LV_OPA_COVER });
    if(targets.IsGroupSwitch()) {
        // At least 1: LVGL draws nothing up to LV_OPA_MIN anyway, but Frame::IsVisibleInHierarchy() takes 0 for
        // hidden and would suspend the incoming widgets for the first frame.
        const int32_t fade = std::max(progress, int32_t{ LV_OPA_TRANSP + 1 });
        lv_obj_set_style_opa_layered(targets.incoming, static_cast<lv_opa_t>(fade), LV_PART_MAIN);
    }
    if(targets.scrim != nullptr) {
        const auto opacity = targets.incoming != nullptr ? progress : LV_OPA_COVER - progress;
        lv_obj_set_style_opa(targets.scrim, static_cast<lv_opa_t>(opacity), LV_PART_MAIN);
    }
#ifdef CONFIG_GAUGE_TRANSITION_CACHE
    if(self->cover_ != nullptr && !targets.IsGroupSwitch())
        lv_obj_invalidate(self->cover_);
#endif
}

#ifdef CONFIG_GAUGE_TRANSITION_CACHE
namespace {

// A transparent overlay whose clipped widget boxes all fit the circle needs no full-size alpha layer.
bool OverlayFitsCircle(const lv_obj_t* group) {
    lv_obj_update_layout(group);
    lv_area_t panel;
    lv_obj_get_coords(group, &panel);
    for(uint32_t i = 0; i < lv_obj_get_child_count(group); ++i) {
        const auto* screen = lv_obj_get_child(group, static_cast<int32_t>(i));
        if(lv_obj_get_style_bg_opa(screen, LV_PART_MAIN) != LV_OPA_TRANSP)
            return false;
        for(uint32_t j = 0; j < lv_obj_get_child_count(screen); ++j) {
            const auto* widget = lv_obj_get_child(screen, static_cast<int32_t>(j));
            lv_area_t bounds;
            lv_obj_get_coords(widget, &bounds);
            if(lv_obj_is_overflow_visible(widget) || !lv_area_is_in(&bounds, &panel, LV_RADIUS_CIRCLE))
                return false;
        }
    }
    return true;
}

} // namespace

void ViewTransition::PrepareCache() {
    if(!Capture())
        ClipToPanel();
}

bool ViewTransition::Capture() {
    auto* moving = targets_.MovingGroup();
    auto* display = lv_obj_get_display(moving);
    auto* screen = lv_display_get_screen_active(display);
    const int32_t width = lv_display_get_horizontal_resolution(display);
    const bool slide = targets_.IsGroupSwitch();
    // Leave stacked/non-modal overlays and concurrent transitions to LVGL.
    if(lv_display_get_buf_active(display) == nullptr
        || lv_display_get_color_format(display) != LV_COLOR_FORMAT_RGB565_SWAPPED
        || lv_display_get_rotation(display) != LV_DISPLAY_ROTATION_0
        || width != lv_display_get_vertical_resolution(display)
        || width > 32766
        || width % 2 != 0
        || lv_obj_get_child_count(screen) != 1
        || (!slide && (targets_.scrim == nullptr || lv_obj_get_child_count(lv_obj_get_parent(moving)) != 2)))
        return false;

    const bool cache_moving = slide || !OverlayFitsCircle(moving);
    const auto cf = slide ? LV_COLOR_FORMAT_RGB565 : LV_COLOR_FORMAT_ARGB8888;
    const uint64_t bytes = ((cache_moving ? lv_draw_buf_width_to_stride(width, cf) : 0)
                               + lv_draw_buf_width_to_stride(width, LV_COLOR_FORMAT_RGB565))
        * static_cast<uint64_t>(width);
    sys_memory_stats stats{};
    if(lvgl_heap_stats(&stats) != 0 || stats.free_bytes < bytes + uint64_t{ 2 } * LV_DRAW_LAYER_SIMPLE_BUF_SIZE) {
        LOG_DBG("Not enough LVGL heap for transition snapshots.");
        return false;
    }

    if(cache_moving)
        SetOffset(0);
    auto* backdrop = slide ? targets_.outgoing : screen;
    if(slide) {
        lv_obj_set_style_opa_layered(moving, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(backdrop, lv_obj_get_style_bg_color(moving, LV_PART_MAIN), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(backdrop, LV_OPA_COVER, LV_PART_MAIN);
    }
    Snapshot foreground(cache_moving ? lv_snapshot_take(moving, cf) : nullptr, lv_draw_buf_destroy);
    Snapshot background(lv_snapshot_take(backdrop, LV_COLOR_FORMAT_RGB565), lv_draw_buf_destroy);
    if(slide) {
        lv_obj_remove_local_style_prop(backdrop, LV_STYLE_BG_COLOR, LV_PART_MAIN);
        lv_obj_remove_local_style_prop(backdrop, LV_STYLE_BG_OPA, LV_PART_MAIN);
    }
    Execute(this, position_);
    const auto fits = [width](const Snapshot& image) {
        return image && std::cmp_equal(image->header.w, width) && std::cmp_equal(image->header.h, width);
    };
    if(!fits(background) || (cache_moving && !fits(foreground))) {
        LOG_WRN("Could not snapshot the transition, drawing the live views.");
        return false;
    }

    // An opaque full-screen image wins LVGL's cover search. Its first draw can fill the display buffer
    // directly, and the top and system layers are still drawn above it as usual.
    cover_ = lv_image_create(screen);
    if(cover_ == nullptr) {
        LOG_WRN("Could not create the transition image, drawing the live views.");
        return false;
    }
    lv_obj_remove_style_all(cover_);
    lv_obj_set_clickable(cover_, false);
    lv_obj_set_scrollable(cover_, false);
    lv_image_set_src(cover_, background.get());
    lv_obj_set_size(cover_, width, width);
    const auto draw = static_cast<lv_event_code_t>(LV_EVENT_DRAW_MAIN | LV_EVENT_PREPROCESS);
    if(lv_image_get_src(cover_) != background.get() || lv_obj_add_event_cb(cover_, DrawCached, draw, this) == nullptr) {
        lv_obj_delete(std::exchange(cover_, nullptr));
        lv_image_cache_drop(background.get());
        LOG_WRN("Could not attach the transition image, drawing the live views.");
        return false;
    }
    foreground_ = std::move(foreground);
    background_ = std::move(background);
    if(!slide) {
        if(foreground_)
            lv_obj_set_style_opa_layered(moving, LV_OPA_TRANSP + 1, LV_PART_MAIN);
        lv_obj_set_style_opa_layered(targets_.scrim, LV_OPA_TRANSP, LV_PART_MAIN);
    }
    return true;
}

void ViewTransition::DrawCached(lv_event_t* event) {
    const auto* self = static_cast<const ViewTransition*>(lv_event_get_user_data(event));
    const auto& targets = self->targets_;
    const auto* moving = targets.MovingGroup();
    const auto* scrim = targets.scrim;
    const auto opacity = targets.IsGroupSwitch()
        ? lv_obj_get_style_opa_layered(moving, LV_PART_MAIN)
        : LV_OPA_MIX2(lv_obj_get_style_opa(scrim, LV_PART_MAIN), lv_obj_get_style_bg_opa(scrim, LV_PART_MAIN));
    const uint16_t shade = scrim != nullptr ? lv_color_to_u16(lv_obj_get_style_bg_color(scrim, LV_PART_MAIN)) : 0;
    if(gauge_draw_transition(
           lv_event_get_layer(event), self->background_.get(), self->foreground_.get(),
           lv_obj_get_style_translate_x(moving, LV_PART_MAIN), lv_obj_get_style_translate_y(moving, LV_PART_MAIN),
           opacity, shade
       ) == LV_RESULT_OK)
        lv_event_stop_processing(event);
}

void ViewTransition::ReleaseCache() {
    if(cover_ == nullptr)
        return;
    lv_obj_delete(std::exchange(cover_, nullptr));
    lv_image_cache_drop(background_.get());
    if(!targets_.IsGroupSwitch()) {
        if(foreground_)
            lv_obj_remove_local_style_prop(targets_.MovingGroup(), LV_STYLE_OPA_LAYERED, LV_PART_MAIN);
        lv_obj_remove_local_style_prop(targets_.scrim, LV_STYLE_OPA_LAYERED, LV_PART_MAIN);
    }
    foreground_.reset();
    background_.reset();
}
#endif

void ViewTransition::Finish() {
    auto* hidden = returning_ ? targets_.incoming : targets_.outgoing;
    if(hidden != nullptr)
        lv_obj_set_hidden(hidden, true);

    if(travel_ != 0) {
        lv_anim_delete(this, Execute);
#ifdef CONFIG_GAUGE_TRANSITION_CACHE
        if(capture_timer_ != nullptr)
            lv_timer_delete(std::exchange(capture_timer_, nullptr));
        ReleaseCache();
#endif
        SetOffset(0);
        auto* moving = targets_.MovingGroup();
        if(targets_.IsGroupSwitch()) {
            lv_obj_remove_local_style_prop(moving, LV_STYLE_OPA_LAYERED, LV_PART_MAIN);
            lv_obj_remove_local_style_prop(moving, LV_STYLE_BG_OPA, LV_PART_MAIN);
            lv_obj_remove_local_style_prop(moving, LV_STYLE_BG_COLOR, LV_PART_MAIN);
        }
        // At rest the physical panel clips the corners without any intermediate layers.
        if(IS_ENABLED(CONFIG_GAUGE_ROUND_PANEL)) {
            lv_obj_remove_local_style_prop(moving, LV_STYLE_CLIP_CORNER, LV_PART_MAIN);
            lv_obj_remove_local_style_prop(moving, LV_STYLE_RADIUS, LV_PART_MAIN);
        }
        if(targets_.scrim != nullptr)
            lv_obj_set_style_opa(targets_.scrim, LV_OPA_COVER, LV_PART_MAIN);
        travel_ = 0;
    }

    returning_ = false;
    targets_ = {};
    if(auto completed = std::exchange(completed_, nullptr))
        completed(std::exchange(context_, nullptr));
}

} // namespace eerie_leap::views::animations
