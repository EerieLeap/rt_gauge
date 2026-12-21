#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <exception>
#include <optional>
#include <utility>

#include <zephyr/logging/log.h>

#include "domain/ui_domain/lvgl_lock.h"

#include "ui_input_service.h"

namespace eerie_leap::domain::ui_domain::services {

LOG_MODULE_REGISTER(ui_input_service_logger);

UiInputService::UiInputService(std::shared_ptr<NavigationService> navigation_service, SwipeHandler swipe_handler) :
    navigation_service_(std::move(navigation_service)),
    swipe_handler_(std::move(swipe_handler)) {

    SetGestureMapping(LV_DIR_LEFT, NavigationIntent::NextGroup);
    SetGestureMapping(LV_DIR_RIGHT, NavigationIntent::PreviousGroup);
}

UiInputService::~UiInputService() {
    const ScopedLvglLock lvgl_guard;
    DetachPointer();
    for(lv_obj_t* root : roots_)
        lv_obj_remove_event_cb_with_user_data(root, GestureCb, this);
}

std::optional<size_t> UiInputService::ToIndex(lv_dir_t direction) {
    switch(direction) {
        case LV_DIR_LEFT:
            return 0;
        case LV_DIR_RIGHT:
            return 1;
        case LV_DIR_TOP:
            return 2;
        case LV_DIR_BOTTOM:
            return 3;
        default:
            return std::nullopt;
    }
}

int UiInputService::Initialize(lv_obj_t* root) {
    const int res = AddRoot(root);
    if(res != 0)
        return res;

    LOG_INF("UI input service initialized.");

    return 0;
}

int UiInputService::AddRoot(lv_obj_t* root) {
    if(root == nullptr || navigation_service_ == nullptr)
        return -EINVAL;

    lv_obj_set_gesture_bubble(root, false);
    lv_obj_set_event_bubble(root, false);
    if(swipe_handler_) {
        for(const auto code :
            { LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST, LV_EVENT_INDEV_RESET })
            lv_obj_add_event_cb(root, GestureCb, code, this);
    } else {
        lv_obj_add_event_cb(root, GestureCb, LV_EVENT_GESTURE, this);
    }
    roots_.push_back(root);

    return 0;
}

void UiInputService::SetGestureMapping(lv_dir_t direction, NavigationIntent intent, uint32_t argument) {
    if(auto index = ToIndex(direction)) {
        gesture_argument_[*index].store(argument, std::memory_order_relaxed);
        gesture_map_[*index].store(intent, std::memory_order_relaxed);
    }
}

// Invoked by LVGL on the renderer thread, which already holds the LVGL lock.
// An exception escaping back into LVGL's C code would skip that unlock.
void UiInputService::GestureCb(lv_event_t* e) {
    auto* service = static_cast<UiInputService*>(lv_event_get_user_data(e));
    if(service == nullptr)
        return;

    try {
        if(service->swipe_handler_)
            service->HandlePointer(e);
        else
            service->HandleGesture();
    } catch(const std::exception& ex) {
        LOG_ERR("Failed to handle gesture. %s", ex.what());
    } catch(...) {
        LOG_ERR("Failed to handle gesture.");
    }
}

void UiInputService::SetNavigationEnabled(bool is_enabled) {
    const ScopedLvglLock lvgl_guard;
    is_navigation_enabled_.store(is_enabled, std::memory_order_relaxed);
    if(!is_enabled)
        CancelSwipe();
}

bool UiInputService::IsNavigationEnabled() const {
    return is_navigation_enabled_.load(std::memory_order_relaxed);
}

void UiInputService::HandlePointer(lv_event_t* event) {
    const auto code = lv_event_get_code(event);
    if(code == LV_EVENT_DELETE) {
        Release(true);
        return;
    }

    auto* device = static_cast<lv_indev_t*>(lv_event_get_param(event));
    if(device == nullptr || !IsNavigationEnabled() || lv_indev_get_type(device) != LV_INDEV_TYPE_POINTER)
        return;

    if(code == LV_EVENT_PRESSED && pointer_ == nullptr) {
        if(lv_indev_add_event_cb(device, GestureCb, LV_EVENT_DELETE, this) == nullptr) {
            LOG_ERR("Failed to track the touch device.");
            return;
        }
        pointer_ = device;
        lv_indev_get_point(device, &origin_);
        direction_ = LV_DIR_NONE;
        swipe_ = {};
        flick_origin_ = 0;
        flick_tick_ = last_tick_ = lv_tick_get();
        return;
    }
    if(device != pointer_)
        return;

    if(code == LV_EVENT_PRESS_LOST || code == LV_EVENT_INDEV_RESET) {
        Release(true);
        return;
    }

    lv_point_t point;
    lv_indev_get_point(device, &point);
    Move(point);
    if(code == LV_EVENT_RELEASED)
        Release(false);
}

void UiInputService::Move(lv_point_t point) {
    constexpr int32_t TOUCH_SLOP_PX = 8;
    constexpr uint32_t FLICK_WINDOW_MS = 100;
    const int32_t dx = point.x - origin_.x;
    const int32_t dy = point.y - origin_.y;
    const bool begin = direction_ == LV_DIR_NONE;
    if(begin) {
        if(std::abs(dx) < TOUCH_SLOP_PX && std::abs(dy) < TOUCH_SLOP_PX)
            return;

        // Lock the axis and destination, but use absolute displacement so backtracking undoes the slide.
        if(std::abs(dx) > std::abs(dy))
            direction_ = dx < 0 ? LV_DIR_LEFT : LV_DIR_RIGHT;
        else
            direction_ = dy < 0 ? LV_DIR_TOP : LV_DIR_BOTTOM;
        const auto index = ToIndex(direction_);
        if(!index)
            return;
        swipe_.intent = gesture_map_[*index].load(std::memory_order_relaxed);
        swipe_.argument = gesture_argument_[*index].load(std::memory_order_relaxed);
    }
    if(swipe_.intent == NavigationIntent::None)
        return;

    const auto delta = direction_ == LV_DIR_LEFT || direction_ == LV_DIR_RIGHT ? dx : dy;
    const bool negative = direction_ == LV_DIR_LEFT || direction_ == LV_DIR_TOP;
    const int32_t distance = std::max(0, negative ? -delta : delta);
    const uint32_t now = lv_tick_get();
    if(distance < swipe_.distance_px || now - flick_tick_ > FLICK_WINDOW_MS) {
        flick_origin_ = swipe_.distance_px;
        flick_tick_ = last_tick_;
    }
    last_tick_ = now;
    if(distance == swipe_.distance_px)
        return;

    swipe_.distance_px = distance;
    swipe_.phase = begin ? Swipe::Phase::Begin : Swipe::Phase::Move;
    if(!swipe_handler_(swipe_) && begin)
        DetachPointer();
}

void UiInputService::Release(bool cancelled) {
    constexpr int32_t MIN_FLICK_PX = 32;
    constexpr int32_t FLICK_PX_PER_SECOND = 600;
    auto* device = pointer_;
    DetachPointer();
    if(device == nullptr || swipe_.intent == NavigationIntent::None)
        return;

    bool commit = false;
    if(!cancelled) {
        const auto* display = lv_indev_get_display(device);
        const auto extent = direction_ == LV_DIR_LEFT || direction_ == LV_DIR_RIGHT
            ? lv_display_get_horizontal_resolution(display)
            : lv_display_get_vertical_resolution(display);
        const auto forward = swipe_.distance_px - flick_origin_;
        const bool flick = forward >= MIN_FLICK_PX
            && int64_t{ forward } * 1000 >= int64_t{ FLICK_PX_PER_SECOND } * lv_tick_elaps(flick_tick_);
        commit = swipe_.distance_px * 4 >= extent || flick;
        // LVGL would otherwise send CLICKED to the original button immediately after RELEASED.
        lv_indev_reset(device, nullptr);
    }
    swipe_.phase = commit ? Swipe::Phase::Commit : Swipe::Phase::Cancel;
    swipe_handler_(swipe_);
}

void UiInputService::DetachPointer() {
    if(pointer_ != nullptr)
        lv_indev_remove_event_cb_with_user_data(std::exchange(pointer_, nullptr), GestureCb, this);
}

void UiInputService::CancelSwipe() {
    if(pointer_ != nullptr && swipe_.intent != NavigationIntent::None)
        lv_indev_wait_release(pointer_);
    DetachPointer();
}

void UiInputService::HandleGesture() {
    lv_indev_t* indev = lv_indev_active();
    if(indev == nullptr)
        return;

    if(!is_navigation_enabled_.load(std::memory_order_relaxed))
        return;

    auto index = ToIndex(lv_indev_get_gesture_dir(indev));
    if(!index.has_value())
        return;

    const auto intent = gesture_map_[*index].load(std::memory_order_relaxed);
    if(intent == NavigationIntent::None)
        return;

    // One swipe must produce one action, not one per event tick.
    lv_indev_wait_release(indev);

    if(last_gesture_tick_ != 0 && lv_tick_elaps(last_gesture_tick_) < GESTURE_COOLDOWN_MS)
        return;

    last_gesture_tick_ = lv_tick_get();

    navigation_service_->Handle(intent, gesture_argument_[*index].load(std::memory_order_relaxed));
}

} // namespace eerie_leap::domain::ui_domain::services
