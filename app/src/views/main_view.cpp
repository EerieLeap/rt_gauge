#include <algorithm>
#include <cerrno>
#include <string>
#include <utility>

#include <lvgl.h>
#include <zephyr/logging/log.h>

#include "domain/ui_domain/lvgl_lock.h"

#include "views/themes/theme_manager.h"

#include "main_view.h"

namespace eerie_leap::views {

using namespace eerie_leap::views::themes;

using eerie_leap::domain::ui_domain::ScopedLvglLock;

LOG_MODULE_REGISTER(main_view_logger);

MainView::MainView() {
    container_ = std::make_shared<Frame>(Frame::CreateWrapped().SetWidth(100, false).SetHeight(100, false).Build());
}

std::shared_ptr<Frame> MainView::GetContainer() const {
    return container_;
}

void MainView::SetRenderDispatcher(RenderDispatcher dispatcher) {
    render_dispatcher_ = std::move(dispatcher);
}

std::shared_ptr<ScreenGroup> MainView::GetOrCreateGroup(uint32_t screen_group_id) {
    const auto it = screen_groups_.find(screen_group_id);
    if(it != screen_groups_.end())
        return it->second;

    auto screen_group = std::make_shared<ScreenGroup>(screen_group_id, container_);
    screen_groups_.emplace(screen_group_id, screen_group);

    return screen_group;
}

void MainView::AddScreen(std::shared_ptr<IScreen> screen) {
    if(screen == nullptr)
        return;

    GetOrCreateGroup(screen->GetGroupId())->AddScreen(std::move(screen));
}

std::shared_ptr<Frame> MainView::GetGroupContainer(uint32_t screen_group_id) {
    return GetOrCreateGroup(screen_group_id)->GetContainer();
}

bool MainView::PutScreen(std::shared_ptr<IScreen> screen) {
    if(screen == nullptr)
        return false;

    ScopedLvglLock lvgl_guard;

    const auto it = screen_groups_.find(screen->GetGroupId());
    if(it == screen_groups_.end())
        return false;

    // A screen that changed group is a removal from one and an addition to the other.
    for(const auto& [screen_group_id, screen_group] : screen_groups_) {
        if(screen_group_id != screen->GetGroupId() && screen_group->GetScreen(screen->GetId()) != nullptr)
            return false;
    }

    it->second->PutScreen(std::move(screen));

    return true;
}

bool MainView::RemoveScreen(uint32_t screen_id) {
    ScopedLvglLock lvgl_guard;

    for(const auto& [screen_group_id, screen_group] : screen_groups_) {
        if(screen_group->GetScreen(screen_id) == nullptr)
            continue;

        if(screen_group->GetScreens().size() <= 1)
            return false;

        return screen_group->RemoveScreen(screen_id);
    }

    return false;
}

void MainView::OrderScreens(uint32_t screen_group_id, std::span<const uint32_t> screen_ids) {
    const auto it = screen_groups_.find(screen_group_id);
    if(it != screen_groups_.end())
        it->second->OrderScreens(screen_ids);
}

void MainView::PruneEmptyGroups() {
    // GetGroupContainer() creates a group up front, so a screen that failed to
    // configure can leave behind a blank but navigable group.
    for(auto it = screen_groups_.begin(); it != screen_groups_.end();) {
        if(it->second->IsEmpty()) {
            LOG_WRN("Dropping screen group %u, it has no screens.", it->first);
            it = screen_groups_.erase(it);
        } else {
            ++it;
        }
    }
}

void MainView::Clear() {
    ScopedLvglLock lvgl_guard;

    transition_.Finish();
    // A group tells its widgets they stop, then its objects go with it.
    for(const auto& [screen_group_id, screen_group] : screen_groups_)
        screen_group->Deactivate();

    displayed_group_.reset();
    swipe_group_.reset();
    screen_groups_.clear();
    active_screen_group_id_.reset();
}

int MainView::SetActiveGroup(uint32_t screen_group_id, bool render_inline, ViewTransition::Settings transition) {
    ScopedLvglLock lvgl_guard;

    const auto it = screen_groups_.find(screen_group_id);
    if(it == screen_groups_.end()) {
        LOG_WRN("Screen group %u is not configured.", screen_group_id);
        return -ENOENT;
    }

    // Before the view itself is rendered only record the selection; DoRender activates it.
    if(!IsReady()) {
        active_screen_group_id_ = screen_group_id;
        return 0;
    }

    EndSwipe(false);
    if(active_screen_group_id_ == screen_group_id)
        return 0;

    transition_.Finish();
    if(displayed_group_ != nullptr)
        displayed_group_->Deactivate(true);

    active_screen_group_id_ = screen_group_id;
    pending_transition_ = transition;
    const auto& screen_group = it->second;

    if(!screen_group->IsRendered() && render_dispatcher_ != nullptr && !render_inline) {
        // Capturing `this` is safe because the dispatcher's work queue is drained
        // and stopped before this view is destroyed.
        //
        // The group is held weakly: the work queue keeps a finished task, and so its captures, until it
        // prunes it on a later Run() without the LVGL lock, and a group that outlived Clear() that way would be
        // destroyed there, taking the LVGL lock under the queue's own.
        render_dispatcher_([this, deferred_screen_group = std::weak_ptr<ScreenGroup>(screen_group)] {
            ScopedLvglLock render_guard;

            // Taken under the lock, and released before it: a group dropped by Clear() while this waited is
            // gone, and rendering it would draw a group that is no longer part of the view.
            const auto group = deferred_screen_group.lock();
            if(group == nullptr)
                return;

            const auto current = screen_groups_.find(group->GetGroupId());
            if(current == screen_groups_.end() || current->second != group)
                return;

            RenderGroupOrRollBack(group);
        });

        return 0;
    }

    return RenderGroupOrRollBack(screen_group);
}

int MainView::RenderGroupOrRollBack(const std::shared_ptr<ScreenGroup>& screen_group) {
    const int res = screen_group->EnsureRendered();
    if(res != 0)
        LOG_ERR("Failed to render screen group %u. Error: %d.", screen_group->GetGroupId(), res);

    // A superseded render may warm the cache, but must never start a transition.
    if(active_screen_group_id_ != screen_group->GetGroupId())
        return res;

    if(res != 0) {
        active_screen_group_id_.reset();
        if(displayed_group_ != nullptr) {
            active_screen_group_id_ = displayed_group_->GetGroupId();
            displayed_group_->Activate();
        }
        return res;
    }

    screen_group->Activate();
    if(displayed_group_ != nullptr && displayed_group_ != screen_group) {
        transition_.Start(
            pending_transition_,
            { .incoming = screen_group->GetContainer()->GetObject(),
                .outgoing = displayed_group_->GetContainer()->GetObject() }
        );
    }
    displayed_group_ = screen_group;
    return 0;
}

std::optional<uint32_t> MainView::GetActiveGroupId() const {
    return active_screen_group_id_;
}

int MainView::BeginSwipe(uint32_t screen_group_id, ViewTransition::Settings transition) {
    if(displayed_group_ == nullptr
        || active_screen_group_id_ != displayed_group_->GetGroupId()
        || swipe_group_ != nullptr
        || active_screen_group_id_ == screen_group_id)
        return -EBUSY;

    const auto it = screen_groups_.find(screen_group_id);
    if(it == screen_groups_.end())
        return -ENOENT;

    transition_.Finish();
    const int result = it->second->EnsureRendered();
    if(result != 0)
        return result;

    it->second->Activate();
    swipe_group_ = it->second;
    transition.interactive = true;
    transition_.Start(
        transition,
        { .incoming = swipe_group_->GetContainer()->GetObject(),
            .outgoing = displayed_group_->GetContainer()->GetObject() }
    );
    return 0;
}

void MainView::SeekSwipe(int32_t distance_px) {
    transition_.Seek(distance_px);
}

void MainView::EndSwipe(bool commit) {
    if(swipe_group_ == nullptr)
        return;

    if(commit) {
        displayed_group_->Deactivate(true);
        displayed_group_ = std::move(swipe_group_);
        active_screen_group_id_ = displayed_group_->GetGroupId();
    } else {
        swipe_group_->Deactivate(true);
        swipe_group_.reset();
    }
    transition_.Settle(commit);
}

std::vector<uint32_t> MainView::GetGroupIds() const {
    std::vector<uint32_t> screen_group_ids;
    screen_group_ids.reserve(screen_groups_.size());

    for(const auto& [screen_group_id, screen_group] : screen_groups_)
        screen_group_ids.push_back(screen_group_id);

    std::ranges::sort(screen_group_ids);

    return screen_group_ids;
}

std::shared_ptr<IScreen> MainView::GetScreen(uint32_t screen_id) const {
    for(const auto& [screen_group_id, screen_group] : screen_groups_) {
        auto screen = screen_group->GetScreen(screen_id);
        if(screen != nullptr)
            return screen;
    }

    return nullptr;
}

std::vector<std::shared_ptr<IScreen>> MainView::GetGroupScreens(uint32_t screen_group_id) const {
    const auto it = screen_groups_.find(screen_group_id);

    return it != screen_groups_.end() ? it->second->GetScreens() : std::vector<std::shared_ptr<IScreen>>{};
}

[[maybe_unused]] static void RenderCenterCrossHelperGuides(lv_obj_t* screen) {
    lv_obj_t* panel1 = lv_obj_create(screen);
    lv_obj_set_width(panel1, 2);
    lv_obj_set_height(panel1, 466);
    lv_obj_set_align(panel1, LV_ALIGN_CENTER);
    lv_obj_set_scrollable(panel1, false);
    lv_obj_set_style_border_color(
        panel1, ThemeManager::GetInstance().GetCurrentTheme().GetPrimaryColor().ToLvColor(), LV_PART_MAIN
    );
    lv_obj_set_style_border_opa(panel1, 255, LV_PART_MAIN);

    lv_obj_t* panel2 = lv_obj_create(screen);
    lv_obj_set_width(panel2, 466);
    lv_obj_set_height(panel2, 2);
    lv_obj_set_align(panel2, LV_ALIGN_CENTER);
    lv_obj_set_scrollable(panel2, false);
    lv_obj_set_style_border_color(
        panel2, ThemeManager::GetInstance().GetCurrentTheme().GetPrimaryColor().ToLvColor(), LV_PART_MAIN
    );
    lv_obj_set_style_border_opa(panel2, 255, LV_PART_MAIN);
}

int MainView::DoRender() {
    if(!active_screen_group_id_.has_value()) {
        LOG_ERR("No active screen screen_group, nothing to render.");
        return -ENOENT;
    }

    const auto it = screen_groups_.find(*active_screen_group_id_);
    if(it == screen_groups_.end()) {
        LOG_ERR("Active screen group %u is gone.", *active_screen_group_id_);
        return -ENOENT;
    }

    const int res = it->second->EnsureRendered();
    if(res != 0)
        return res;

    it->second->Activate();
    displayed_group_ = it->second;

    // RenderCenterCrossHelperGuides(container_->GetObject());

    return 0;
}

int MainView::ApplyTheme(const ITheme& theme) {
    lv_obj_set_style_bg_color(container_->GetObject(), theme.GetBackgroundColor().ToLvColor(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(container_->GetObject(), theme.GetBackgroundColor().ToLvOpa(), LV_PART_MAIN);

    return 0;
}

} // namespace eerie_leap::views
