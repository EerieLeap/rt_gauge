#include <algorithm>

#include <lvgl.h>
#include <zephyr/logging/log.h>

#include "domain/ui_domain/lvgl_lock.h"

#include "screen_group.h"

namespace eerie_leap::views::screens {

using eerie_leap::domain::ui_domain::ScopedLvglLock;

LOG_MODULE_REGISTER(screen_group_logger);

ScreenGroup::ScreenGroup(uint32_t screen_group_id, const std::shared_ptr<Frame>& parent) :
    screen_group_id_(screen_group_id) {

    container_ = std::make_shared<Frame>(Frame::CreateWrapped(parent->GetObject())
            .SetProcessingParent(parent)
            .SetWidth(100, false)
            .SetHeight(100, false)
            .Build());

    lv_obj_set_hidden(container_->GetObject(), true);
}

uint32_t ScreenGroup::GetGroupId() const {
    return screen_group_id_;
}

void ScreenGroup::AddScreen(std::shared_ptr<IScreen> screen) {
    if(screen == nullptr)
        return;

    const auto insert_position = std::ranges::upper_bound(
        screens_, screen->GetZIndex(), std::ranges::less{}, [](const std::shared_ptr<IScreen>& current) {
            return current->GetZIndex();
        }
    );

    screens_.insert(insert_position, std::move(screen));
}

void ScreenGroup::PutScreen(std::shared_ptr<IScreen> screen) {
    if(screen == nullptr)
        return;

    ScopedLvglLock lvgl_guard;

    // The old one stays until the new one stands, so a screen that fails to render leaves the group as it was.
    std::shared_ptr<IScreen> replaced;
    const auto it = std::ranges::find_if(screens_, [&screen](const auto& current) {
        return current->GetId() == screen->GetId();
    });
    if(it != screens_.end()) {
        replaced = *it;
        screens_.erase(it);
    }

    AddScreen(screen);

    if(is_rendered_) {
        if(screen->Render() != 0)
            LOG_ERR("Failed to render screen %u in group %u.", screen->GetId(), screen_group_id_);

        if(is_activated_)
            screen->OnActivated();

        ApplyScreenOrder();
        container_->Invalidate();
    }

    if(replaced != nullptr && is_activated_)
        replaced->OnDeactivated();
}

void ScreenGroup::OrderScreens(std::span<const uint32_t> screen_ids) {
    ScopedLvglLock lvgl_guard;

    const auto rank = [&screen_ids](const std::shared_ptr<IScreen>& screen) {
        const auto it = std::ranges::find(screen_ids, screen->GetId());

        return static_cast<size_t>(it - screen_ids.begin());
    };
    std::ranges::stable_sort(screens_, {}, rank);

    if(is_rendered_) {
        ApplyScreenOrder();
        container_->Invalidate();
    }
}

bool ScreenGroup::RemoveScreen(uint32_t screen_id) {
    ScopedLvglLock lvgl_guard;

    const auto it = std::ranges::find_if(screens_, [screen_id](const auto& current) {
        return current->GetId() == screen_id;
    });
    if(it == screens_.end())
        return false;

    const auto removed = std::move(*it);
    screens_.erase(it);

    if(is_activated_)
        removed->OnDeactivated();

    container_->Invalidate();

    return true;
}

std::shared_ptr<IScreen> ScreenGroup::GetScreen(uint32_t screen_id) const {
    for(const auto& screen : screens_)
        if(screen->GetId() == screen_id)
            return screen;

    return nullptr;
}

std::vector<std::shared_ptr<IScreen>> ScreenGroup::GetScreens() const {
    return screens_;
}

bool ScreenGroup::IsEmpty() const {
    return screens_.empty();
}

int ScreenGroup::EnsureRendered() {
    if(is_rendered_)
        return 0;

    const int res = Render();
    if(res != 0) {
        LOG_ERR("Failed to render screen group %u.", screen_group_id_);
        return res;
    }

    is_rendered_ = true;
    ApplyActivation();

    return 0;
}

bool ScreenGroup::IsRendered() const {
    return is_rendered_;
}

// Recorded here and applied by EnsureRendered() when the group is rendered
// later, so a caller can select a group without waiting for it to be built.
void ScreenGroup::Activate() {
    ScopedLvglLock lvgl_guard;
    is_activation_requested_ = true;

    ApplyActivation();
}

void ScreenGroup::ApplyActivation() {
    ScopedLvglLock lvgl_guard;
    if(is_activated_ || !is_activation_requested_ || !is_rendered_)
        return;

    lv_obj_set_hidden(container_->GetObject(), false);

    for(const auto& screen : screens_)
        screen->OnActivated();

    container_->Invalidate();
    is_activated_ = true;
}

void ScreenGroup::Deactivate(bool keep_visible) {
    ScopedLvglLock lvgl_guard;
    is_activation_requested_ = false;

    if(is_activated_) {
        for(const auto& screen : screens_)
            screen->OnDeactivated();
        is_activated_ = false;
    }

    if(!keep_visible)
        lv_obj_set_hidden(container_->GetObject(), true);
}

bool ScreenGroup::IsActivated() const {
    return is_activated_;
}

// screens_ is ordered by ascending z-index and LVGL draws the last child on top,
// so the vector order has to be pushed into the container's child order.
void ScreenGroup::ApplyScreenOrder() {
    int32_t index = 0;

    for(const auto& screen : screens_) {
        const auto screen_container = screen->GetContainer();
        if(screen_container == nullptr || screen_container->GetObject() == nullptr)
            continue;

        lv_obj_move_to_index(screen_container->GetObject(), index++);
    }
}

int ScreenGroup::DoRender() {
    for(const auto& screen : screens_) {
        const int res = screen->Render();
        if(res != 0) {
            LOG_ERR("Failed to render screen %u in group %u.", screen->GetId(), screen_group_id_);
            return res;
        }
    }

    ApplyScreenOrder();

    return 0;
}

int ScreenGroup::ApplyTheme(const ITheme& /*theme*/) {
    return 0;
}

} // namespace eerie_leap::views::screens
