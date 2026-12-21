#include <cerrno>
#include <functional>
#include <memory>
#include <vector>

#include <lvgl.h>
#include <zephyr/ztest.h>

#include "views/main_view.h"
#include "views/utilitites/frame.h"

#include "views_test_support.h"

using eerie_leap::domain::ui_domain::models::NavigationDirection;
using eerie_leap::views::MainView;
using eerie_leap::views::utilitites::Frame;
using views_test::AdvanceTransition;
using views_test::CleanTestDisplay;
using views_test::EnsureTestDisplay;
using views_test::FakeScreen;

namespace {

// The dispatcher stands in for the UI render work queue: the work is collected
// here so a test can decide exactly when - and in which order - it runs.
class DeferredRenderQueue {
private:
    std::vector<std::function<void()>> work_;

public:
    MainView::RenderDispatcher GetDispatcher() {
        return [this](std::function<void()> work) {
            work_.push_back(std::move(work));
        };
    }

    size_t Pending() const {
        return work_.size();
    }

    void RunAll() {
        auto work = std::move(work_);
        work_.clear();

        for(auto& item : work)
            item();
    }
};

std::shared_ptr<FakeScreen> AddScreen(MainView& view, uint32_t id, uint32_t screen_group_id) {
    auto screen = std::make_shared<FakeScreen>(id, screen_group_id, 0, true, view.GetGroupContainer(screen_group_id));
    view.AddScreen(screen);

    return screen;
}

bool IsGroupHidden(MainView& view, uint32_t screen_group_id) {
    return lv_obj_is_hidden(view.GetGroupContainer(screen_group_id)->GetObject());
}

void* SetUp() {
    EnsureTestDisplay();

    return nullptr;
}

} // namespace

ZTEST_SUITE(main_view, NULL, SetUp, NULL, CleanTestDisplay, NULL);

ZTEST(main_view, test_an_unknown_group_is_rejected) {
    MainView view;

    zassert_equal(view.SetActiveGroup(3), -ENOENT);
    zassert_false(view.GetActiveGroupId().has_value());
}

// Configure() runs before Start(), so the selection has to survive until the
// view itself is rendered.
ZTEST(main_view, test_a_selection_made_before_rendering_is_only_recorded) {
    MainView view;

    auto screen = AddScreen(view, 0, 0);

    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(view.GetActiveGroupId().value(), 0);
    zassert_equal(screen->render_count, 0);

    zassert_equal(view.Render(), 0);

    zassert_equal(screen->render_count, 1);
    zassert_equal(screen->activated_count, 1);
}

ZTEST(main_view, test_only_the_active_group_is_rendered) {
    MainView view;

    auto first = AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);

    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(view.Render(), 0);

    zassert_equal(first->render_count, 1);
    zassert_equal(second->render_count, 0);
}

ZTEST(main_view, test_without_a_dispatcher_the_switch_renders_inline) {
    MainView view;

    auto first = AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);

    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(view.Render(), 0);

    zassert_equal(view.SetActiveGroup(1), 0);

    zassert_equal(second->render_count, 1);
    zassert_equal(second->activated_count, 1);
    zassert_equal(first->deactivated_count, 1);
    zassert_equal(view.GetActiveGroupId().value(), 1);
}

ZTEST(main_view, test_reselecting_the_active_group_is_a_no_op) {
    MainView view;

    auto screen = AddScreen(view, 0, 0);

    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(view.Render(), 0);
    zassert_equal(view.SetActiveGroup(0), 0);

    zassert_equal(screen->render_count, 1);
    zassert_equal(screen->activated_count, 1);
    zassert_equal(screen->deactivated_count, 0);
}

// The first render of a group builds its whole LVGL tree; doing that on the
// event bus thread would block the renderer through the LVGL lock.
ZTEST(main_view, test_with_a_dispatcher_the_first_render_is_deferred) {
    MainView view;
    DeferredRenderQueue queue;

    auto first = AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);

    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(view.Render(), 0);

    view.SetRenderDispatcher(queue.GetDispatcher());

    zassert_equal(view.SetActiveGroup(1), 0);

    // The switch is already committed even though nothing has been built yet.
    zassert_equal(view.GetActiveGroupId().value(), 1);
    zassert_equal(first->deactivated_count, 1);
    zassert_equal(second->render_count, 0);
    zassert_equal(queue.Pending(), 1);

    queue.RunAll();

    zassert_equal(second->render_count, 1);
    zassert_equal(second->activated_count, 1);
}

ZTEST(main_view, test_an_already_rendered_group_does_not_queue_work) {
    MainView view;
    DeferredRenderQueue queue;

    auto first = AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);

    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(view.Render(), 0);

    view.SetRenderDispatcher(queue.GetDispatcher());

    zassert_equal(view.SetActiveGroup(1), 0);
    queue.RunAll();

    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(queue.Pending(), 0);
    zassert_equal(first->activated_count, 2);
    zassert_equal(first->render_count, 1);
}

ZTEST(main_view, test_slide_waits_for_render_then_fades_in_from_three_quarters_width_over_the_current_group) {
    MainView view;
    DeferredRenderQueue queue;
    auto first = AddScreen(view, 0, 0);
    AddScreen(view, 1, 1);
    zassert_ok(view.SetActiveGroup(0));
    zassert_ok(view.Render());
    view.SetRenderDispatcher(queue.GetDispatcher());

    auto* outgoing = view.GetGroupContainer(0)->GetObject();
    auto* incoming = view.GetGroupContainer(1)->GetObject();
    const auto travel = lv_display_get_horizontal_resolution(nullptr) * 3 / 4;
    zassert_ok(view.SetActiveGroup(1, false, { NavigationDirection::Left, 200, lv_anim_path_linear }));
    AdvanceTransition(outgoing, 250);
    zassert_equal(first->deactivated_count, 1);
    zassert_false(lv_obj_is_hidden(outgoing));
    zassert_true(lv_obj_is_hidden(incoming));

    queue.RunAll();
    lv_obj_update_layout(incoming);
    zassert_equal(lv_obj_get_x(incoming), travel);
    // Not drawn yet, but not hidden from its widgets either: they keep processing from the first frame.
    zassert_true(lv_obj_get_style_opa_layered(incoming, LV_PART_MAIN) <= LV_OPA_MIN);
    zassert_true(Frame::IsVisibleInHierarchy(incoming));
    AdvanceTransition(incoming, 100);
    zassert_false(lv_obj_is_hidden(outgoing));
    zassert_false(lv_obj_is_hidden(incoming));
    zassert_equal(lv_obj_get_x(incoming), travel / 2);
    zassert_within(lv_obj_get_style_opa_layered(incoming, LV_PART_MAIN), 128, 2);
    zassert_equal(lv_obj_get_x(outgoing), 0);
    zassert_equal(lv_obj_get_style_opa_layered(outgoing, LV_PART_MAIN), LV_OPA_COVER);

    AdvanceTransition(incoming, 100);
    zassert_true(lv_obj_is_hidden(outgoing));
    zassert_equal(lv_obj_get_x(incoming), 0);
    zassert_equal(lv_obj_get_style_opa_layered(incoming, LV_PART_MAIN), LV_OPA_COVER);
    zassert_equal(first->deactivated_count, 1);

    zassert_ok(view.SetActiveGroup(0, false, { NavigationDirection::Right, 200 }));
    lv_obj_update_layout(outgoing);
    zassert_equal(lv_obj_get_x(outgoing), -travel);
    zassert_true(lv_obj_get_index(outgoing) > lv_obj_get_index(incoming));
}

ZTEST(main_view, test_moving_group_blends_its_children_once_and_clips_to_the_panel_shape) {
    // Keep the ARGB snapshot and the compositing layers within the test display's heap.
    std::unique_ptr<lv_display_t, decltype(&lv_display_delete)> display(lv_display_create(64, 64), lv_display_delete);
    zassert_not_null(display);
    lv_display_set_default(display.get());
    MainView view;
    auto first = AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);
    zassert_ok(view.SetActiveGroup(0));
    zassert_ok(view.Render());
    lv_obj_set_style_bg_color(first->GetContainer()->GetObject(), lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(first->GetContainer()->GetObject(), LV_OPA_COVER, LV_PART_MAIN);
    zassert_ok(view.SetActiveGroup(1, false, { NavigationDirection::Left, 200, lv_anim_path_linear }));
    lv_obj_set_style_bg_color(second->GetContainer()->GetObject(), lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(second->GetContainer()->GetObject(), LV_OPA_COVER, LV_PART_MAIN);

    auto* root = view.GetContainer()->GetObject();
    AdvanceTransition(root, 100);
    std::unique_ptr<lv_draw_buf_t, decltype(&lv_draw_buf_destroy)> pixels(
        lv_snapshot_take(root, LV_COLOR_FORMAT_ARGB8888), lv_draw_buf_destroy
    );
    zassert_not_null(pixels);
    // (30, 4) is inside the stationary circle, but outside the one entering from x = 24.
    zassert_within(views_test::PixelRow(*pixels, 32)[30].red, 128, 8);
    if(IS_ENABLED(CONFIG_GAUGE_ROUND_PANEL))
        zassert_equal(views_test::PixelRow(*pixels, 4)[30].red, 0);
    else
        zassert_within(views_test::PixelRow(*pixels, 4)[30].red, 128, 8);
}

#ifdef CONFIG_GAUGE_TRANSITION_CACHE
ZTEST(main_view, test_drag_reuses_the_cache_and_settles_only_the_remaining_distance) {
    views_test::TransitionPanel panel;
    MainView view;
    AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);
    zassert_ok(view.SetActiveGroup(0));
    zassert_ok(view.Render());
    zassert_ok(view.BeginSwipe(1, { NavigationDirection::Left, 200 }));
    auto* incoming = view.GetGroupContainer(1)->GetObject();
    view.SeekSwipe(24);
    lv_timer_handler();
    panel.Advance(400);
    zassert_equal(lv_obj_get_x(incoming), 24);
    zassert_equal(lv_obj_get_child_count(lv_screen_active()), 2);
    view.SeekSwipe(60);
    panel.Advance(50);
    zassert_equal(lv_obj_get_x(incoming), 0);
    zassert_true(view.GetActiveGroupId() == 0);
    view.SeekSwipe(12);
    view.EndSwipe(false);
    panel.Advance(25);
    zassert_true(lv_obj_get_x(incoming) > 36 && lv_obj_get_x(incoming) < 48);
    panel.Advance(25);
    zassert_true(lv_obj_is_hidden(incoming));
    zassert_equal(lv_obj_get_child_count(lv_screen_active()), 1);
    zassert_equal(second->deactivated_count, 1);

    zassert_ok(view.BeginSwipe(1, { NavigationDirection::Left, 200 }));
    view.SeekSwipe(36);
    view.EndSwipe(true);
    panel.Advance(25);
    zassert_true(lv_obj_get_x(incoming) > 0 && lv_obj_get_x(incoming) < 12);
    panel.Advance(25);
    zassert_equal(lv_obj_get_x(incoming), 0);
    zassert_true(view.GetActiveGroupId() == 1);
    zassert_true(IsGroupHidden(view, 0));
}

ZTEST(main_view, test_cached_slide_composites_in_panel_byte_order_and_restores_the_live_screen) {
    views_test::TransitionPanel panel;
    MainView view;
    auto first = AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);
    zassert_ok(view.SetActiveGroup(0));
    zassert_ok(view.Render());
    lv_obj_set_style_bg_color(first->GetContainer()->GetObject(), lv_color_hex(0xff0000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(first->GetContainer()->GetObject(), LV_OPA_COVER, LV_PART_MAIN);
    zassert_ok(view.SetActiveGroup(1, false, { NavigationDirection::Left, 200, lv_anim_path_linear }));
    auto* entering = second->GetContainer()->GetObject();
    lv_obj_set_style_bg_color(entering, lv_color_hex(0x0000ff), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(entering, LV_OPA_COVER, LV_PART_MAIN);

    panel.Advance(100);
    zassert_equal(panel.Pixel(30, 4), 0xf800, "Outside the moving circle");
    zassert_equal(panel.Pixel(32, 32), 0x780f, "Half red, half blue");
    lv_obj_set_style_bg_color(entering, lv_color_hex(0x00ff00), LV_PART_MAIN);
    panel.Advance(50);
    zassert_equal(panel.Pixel(32, 32), 0x3817, "Still sliding the blue snapshot");
    panel.Advance(50);
    zassert_equal(panel.Pixel(32, 32), 0x07e0, "The live screen should show the update");
    zassert_equal(lv_obj_get_child_count(lv_screen_active()), 1);
}
#endif

ZTEST(main_view, test_interrupting_a_slide_settles_it_and_clear_cancels_the_next_one) {
    MainView view;
    AddScreen(view, 0, 0);
    AddScreen(view, 1, 1);
    AddScreen(view, 2, 2);
    zassert_ok(view.SetActiveGroup(0));
    zassert_ok(view.Render());
    const auto count = lv_anim_count_running();

    zassert_ok(view.SetActiveGroup(1, false, { NavigationDirection::Right, 200 }));
    auto* middle = view.GetGroupContainer(1)->GetObject();
    AdvanceTransition(middle, 60);
    zassert_true(lv_obj_get_x(middle) < 0);

    zassert_ok(view.SetActiveGroup(2, false, { NavigationDirection::Left, 200 }));
    zassert_true(IsGroupHidden(view, 0));
    zassert_equal(lv_obj_get_style_translate_x(middle, LV_PART_MAIN), 0);
    zassert_equal(lv_obj_get_style_opa_layered(middle, LV_PART_MAIN), LV_OPA_COVER);
    zassert_false(lv_obj_get_style_clip_corner(middle, LV_PART_MAIN));
    zassert_equal(lv_anim_count_running(), count + 1);
    view.Clear();
    zassert_equal(lv_anim_count_running(), count);
    AdvanceTransition(lv_screen_active(), 250);
    zassert_false(view.GetActiveGroupId().has_value());
}

// Two swipes before either render completes: the stale one must not resurface.
ZTEST(main_view, test_back_to_back_switches_leave_only_the_last_group_visible) {
    MainView view;
    DeferredRenderQueue queue;

    auto first = AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);
    auto third = AddScreen(view, 2, 2);

    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(view.Render(), 0);

    view.SetRenderDispatcher(queue.GetDispatcher());

    zassert_equal(view.SetActiveGroup(1), 0);
    zassert_equal(view.SetActiveGroup(2), 0);
    zassert_equal(queue.Pending(), 2);

    queue.RunAll();

    zassert_equal(view.GetActiveGroupId().value(), 2);
    zassert_equal(second->render_count, 1);
    zassert_equal(second->activated_count, 0);
    zassert_equal(third->activated_count, 1);
    zassert_true(IsGroupHidden(view, 1));
    zassert_false(IsGroupHidden(view, 2));
}

ZTEST(main_view, test_empty_groups_are_pruned) {
    MainView view;

    AddScreen(view, 0, 0);

    // A screen that fails to configure still leaves its group behind.
    view.GetGroupContainer(9);

    zassert_equal(view.GetGroupIds().size(), 2);

    view.PruneEmptyGroups();

    auto screen_group_ids = view.GetGroupIds();
    zassert_equal(screen_group_ids.size(), 1);
    zassert_equal(screen_group_ids[0], 0);
}

ZTEST(main_view, test_group_ids_are_sorted) {
    MainView view;

    AddScreen(view, 0, 7);
    AddScreen(view, 1, 2);
    AddScreen(view, 2, 5);

    auto screen_group_ids = view.GetGroupIds();

    zassert_equal(screen_group_ids.size(), 3);
    zassert_equal(screen_group_ids[0], 2);
    zassert_equal(screen_group_ids[1], 5);
    zassert_equal(screen_group_ids[2], 7);
}

ZTEST(main_view, test_screens_are_found_across_groups) {
    MainView view;

    auto first = AddScreen(view, 4, 0);
    auto second = AddScreen(view, 5, 1);

    zassert_equal(view.GetScreen(4).get(), first.get());
    zassert_equal(view.GetScreen(5).get(), second.get());
    zassert_is_null(view.GetScreen(6).get());
}

ZTEST(main_view, test_a_failed_inline_render_rolls_back_to_the_previous_group) {
    MainView view;

    auto first = AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);
    second->FailNextRenders();

    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(view.Render(), 0);

    zassert_not_equal(view.SetActiveGroup(1), 0);

    zassert_equal(view.GetActiveGroupId().value(), 0);
    zassert_equal(first->activated_count, 2);
    zassert_false(IsGroupHidden(view, 0));
    zassert_true(IsGroupHidden(view, 1));
}

// The deferred switch is already committed when the render runs, so the failure
// has to be undone afterwards or the screen stays blank.
ZTEST(main_view, test_a_failed_deferred_render_rolls_back_to_the_previous_group) {
    MainView view;
    DeferredRenderQueue queue;

    auto first = AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);
    second->FailNextRenders();

    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(view.Render(), 0);

    view.SetRenderDispatcher(queue.GetDispatcher());

    zassert_equal(view.SetActiveGroup(1), 0);
    zassert_equal(view.GetActiveGroupId().value(), 1);

    queue.RunAll();

    zassert_equal(view.GetActiveGroupId().value(), 0);
    zassert_equal(first->activated_count, 2);
    zassert_false(IsGroupHidden(view, 0));
    zassert_true(IsGroupHidden(view, 1));
}

ZTEST(main_view, test_failed_slide_rolls_back_to_the_displayed_group_not_a_skipped_target) {
    MainView view;
    DeferredRenderQueue queue;
    auto first = AddScreen(view, 0, 0);
    auto skipped = AddScreen(view, 1, 1);
    AddScreen(view, 2, 2)->FailNextRenders();
    zassert_ok(view.SetActiveGroup(0));
    zassert_ok(view.Render());
    view.SetRenderDispatcher(queue.GetDispatcher());

    zassert_ok(view.SetActiveGroup(1, false, { NavigationDirection::Left, 200 }));
    zassert_ok(view.SetActiveGroup(2, false, { NavigationDirection::Left, 200 }));
    queue.RunAll();

    zassert_equal(view.GetActiveGroupId().value(), 0);
    zassert_false(IsGroupHidden(view, 0));
    zassert_equal(first->activated_count, 2);
    zassert_equal(skipped->activated_count, 0);
    zassert_true(IsGroupHidden(view, 1));
    zassert_true(IsGroupHidden(view, 2));
}

// A second switch queued behind the failing one already owns the active state.
ZTEST(main_view, test_a_failed_deferred_render_does_not_undo_a_later_switch) {
    MainView view;
    DeferredRenderQueue queue;

    auto first = AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);
    auto third = AddScreen(view, 2, 2);
    second->FailNextRenders();

    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(view.Render(), 0);

    view.SetRenderDispatcher(queue.GetDispatcher());

    zassert_equal(view.SetActiveGroup(1), 0);
    zassert_equal(view.SetActiveGroup(2), 0);

    queue.RunAll();

    zassert_equal(view.GetActiveGroupId().value(), 2);
    zassert_equal(third->render_count, 1);
    zassert_false(IsGroupHidden(view, 2));
    zassert_true(IsGroupHidden(view, 0));
    zassert_true(IsGroupHidden(view, 1));
}

// The work queue keeps a finished task, and what it captured, until a later Run() prunes it without the LVGL
// lock; a group it kept alive past Clear() would be destroyed there, under the queue's lock.
ZTEST(main_view, test_a_pending_render_keeps_no_group_alive_past_clear) {
    MainView view;
    DeferredRenderQueue queue;

    auto first = AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);
    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(view.Render(), 0);
    view.SetRenderDispatcher(queue.GetDispatcher());

    zassert_equal(view.SetActiveGroup(1), 0);
    zassert_equal(queue.Pending(), 1);

    std::weak_ptr<FakeScreen> first_alive = first;
    std::weak_ptr<FakeScreen> second_alive = second;
    first.reset();
    second.reset();
    zassert_false(first_alive.expired(), "The view still holds its groups.");

    view.Clear();

    zassert_true(first_alive.expired(), "The previous group went with Clear().");
    zassert_true(second_alive.expired(), "The group waiting to be rendered went with Clear().");
    zassert_false(view.GetActiveGroupId().has_value());

    // The work that was queued finds nothing to render.
    queue.RunAll();
    zassert_false(view.GetActiveGroupId().has_value());
}

// A group dropped and a new one built under the same id: the old work must not render the new group as its own.
ZTEST(main_view, test_a_pending_render_of_a_dropped_group_does_not_touch_the_new_one) {
    MainView view;
    DeferredRenderQueue queue;

    auto first = AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);
    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(view.Render(), 0);
    view.SetRenderDispatcher(queue.GetDispatcher());
    zassert_equal(view.SetActiveGroup(1), 0);
    zassert_equal(queue.Pending(), 1);

    view.Clear();
    first.reset();
    second.reset();

    auto replacement = AddScreen(view, 1, 1);
    zassert_equal(view.SetActiveGroup(1, true), 0);
    zassert_equal(replacement->render_count, 1, "Rendered inline once.");

    queue.RunAll();

    zassert_equal(replacement->render_count, 1, "The old work did not render it again.");
    zassert_equal(view.GetActiveGroupId().value(), 1);
}

ZTEST(main_view, test_an_inline_switch_renders_at_once_despite_a_dispatcher) {
    MainView view;
    DeferredRenderQueue queue;

    auto first = AddScreen(view, 0, 0);
    auto second = AddScreen(view, 1, 1);
    zassert_equal(view.SetActiveGroup(0), 0);
    zassert_equal(view.Render(), 0);
    view.SetRenderDispatcher(queue.GetDispatcher());

    zassert_equal(view.SetActiveGroup(1, true), 0);

    zassert_equal(queue.Pending(), 0);
    zassert_equal(second->render_count, 1);
    zassert_equal(second->activated_count, 1);
}
