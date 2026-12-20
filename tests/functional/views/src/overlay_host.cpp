#include <cerrno>
#include <cstdint>
#include <memory>
#include <stdexcept>

#include <eerie_memory.hpp>
#include <lvgl.h>
#include <zephyr/ztest.h>

#ifdef CONFIG_COMMON_LIBC_MALLOC
    #include <sys_malloc.h>
#endif

#include "domain/ui_domain/services/navigation_service.h"
#include "utilities/memory/memory_resource_manager.h"

#include "views/overlay_host.h"
#include "views/screens/screen_factory.h"
#include "views/screens/screen_group.h"
#include "views/utilitites/frame.h"

#include "views_test_support.h"

using eerie_leap::domain::ui_domain::models::NavigationDirection;
using eerie_leap::domain::ui_domain::models::ScreenConfiguration;
using eerie_leap::domain::ui_domain::models::ScreenType;
using eerie_leap::domain::ui_domain::models::WidgetConfiguration;
using eerie_leap::domain::ui_domain::models::WidgetType;
using eerie_leap::domain::ui_domain::services::NavigationService;
using eerie_leap::utilities::memory::Mrm;
using eerie_leap::views::OverlayHost;
using eerie_leap::views::OverlayOptions;
using eerie_leap::views::screens::ScreenFactory;
using eerie_leap::views::screens::ScreenGroup;
using eerie_leap::views::utilitites::Frame;
using views_test::AdvanceTransition;
using views_test::CleanTestDisplay;
using views_test::EnsureTestDisplay;
using views_test::FakeScreen;

namespace {

constexpr uint32_t OVERLAY_SCREEN_ID = 7;

// Pop() destroys the group and every screen in it, so a test that asserts on a
// dismissed overlay has to outlive the screen with its own counter.
class CountingScreen : public FakeScreen {
private:
    std::shared_ptr<int> deactivations_;

public:
    CountingScreen(uint32_t id, std::shared_ptr<Frame> parent, std::shared_ptr<int> deactivations) :
        FakeScreen(id, id, 0, true, std::move(parent)),
        deactivations_(std::move(deactivations)) {}

    void OnDeactivated() override {
        FakeScreen::OnDeactivated();

        (*deactivations_)++;
    }
};

// Activation reaches widget code, which can throw - a failed push still has to
// leave the host and the top layer as it found them.
class ThrowingScreen : public FakeScreen {
public:
    using FakeScreen::FakeScreen;

    void OnActivated() override {
        FakeScreen::OnActivated();

        throw std::runtime_error("activation failed");
    }
};

// The scrim and the auto-close timer both close through NavigationService, whose
// overlay state is what a test can observe without a running event bus.
std::shared_ptr<NavigationService> MakeNavigationWithOverlay() {
    auto navigation_service = std::make_shared<NavigationService>();
    navigation_service->ShowOverlay(OVERLAY_SCREEN_ID);

    return navigation_service;
}

std::shared_ptr<OverlayHost> MakeHost(std::shared_ptr<NavigationService> navigation_service = nullptr) {
    return std::make_shared<OverlayHost>(std::move(navigation_service));
}

struct Overlay {
    std::unique_ptr<ScreenGroup> screen_group;
    std::shared_ptr<FakeScreen> screen;
    std::shared_ptr<int> deactivations;
};

// A screen is never rendered on its own, so every overlay is a group of one here.
Overlay MakeOverlay(const std::shared_ptr<OverlayHost>& host, uint32_t id) {
    auto deactivations = std::make_shared<int>(0);
    auto screen_group = host->CreateGroup(id);
    auto screen = std::make_shared<CountingScreen>(id, screen_group->GetContainer(), deactivations);

    screen_group->AddScreen(screen);

    return Overlay{ std::move(screen_group), std::move(screen), std::move(deactivations) };
}

int PushOverlay(const std::shared_ptr<OverlayHost>& host, uint32_t id, const OverlayOptions& options = {}) {

    auto overlay = MakeOverlay(host, id);

    return host->Push(std::move(overlay.screen_group), options);
}

bool IsHidden(const std::shared_ptr<OverlayHost>& host) {
    return lv_obj_is_hidden(host->GetContainer()->GetObject());
}

uint32_t ChildCount(const std::shared_ptr<OverlayHost>& host) {
    return lv_obj_get_child_count(host->GetContainer()->GetObject());
}

// LVGL only runs timers from lv_timer_handler(), and only once their period has
// elapsed. The suites do not run Zephyr's LVGL init, so the tick may still be
// LVGL's own counter rather than k_uptime_get_32(); advance both.
void RunTimersFor(uint32_t duration_ms) {
    k_msleep(static_cast<int32_t>(duration_ms));
    lv_tick_inc(duration_ms);
    lv_timer_handler();
}

void* SetUp() {
    EnsureTestDisplay();

    return nullptr;
}

} // namespace

ZTEST_SUITE(overlay_host, NULL, SetUp, NULL, CleanTestDisplay, NULL);

ZTEST(overlay_host, test_a_new_host_is_empty_and_hidden) {
    auto host = MakeHost();

    zassert_true(host->IsEmpty());
    zassert_equal(host->GetDepth(), 0);
    zassert_true(host->GetTopGroup() == nullptr);
    zassert_true(IsHidden(host));
}

// The host sits on the top layer so it paints above every screen group.
ZTEST(overlay_host, test_the_container_lives_on_the_top_layer) {
    auto host = MakeHost();

    zassert_equal(lv_obj_get_parent(host->GetContainer()->GetObject()), lv_layer_top());
}

// A full-screen clickable container would swallow the swipes navigation runs on,
// so blocking input has to be the scrim's job alone.
ZTEST(overlay_host, test_the_container_does_not_take_input) {
    auto host = MakeHost();

    zassert_false(lv_obj_is_clickable(host->GetContainer()->GetObject()));
}

ZTEST(overlay_host, test_push_renders_activates_and_shows) {
    auto host = MakeHost();
    auto overlay = MakeOverlay(host, 1);

    zassert_ok(host->Push(std::move(overlay.screen_group)));

    zassert_equal(overlay.screen->render_count, 1);
    zassert_equal(overlay.screen->activated_count, 1);
    zassert_equal(host->GetDepth(), 1);
    zassert_equal(host->GetTopGroup()->GetGroupId(), 1);
    zassert_false(IsHidden(host));
}

ZTEST(overlay_host, test_constructing_a_settings_overlay_leaves_room_in_the_libc_arena) {
    auto host = MakeHost();
    auto configuration = eerie_memory::make_shared_pmr<ScreenConfiguration>(Mrm::GetExtPmr());
    configuration->type = ScreenType::Settings;
    configuration->id = OVERLAY_SCREEN_ID;
    configuration->is_overlay = true;
    configuration->grid = { .width = 1, .height = 8 };
    for(uint32_t id = 0; id < configuration->grid.height; ++id) {
        auto widget = eerie_memory::make_shared_pmr<WidgetConfiguration>(Mrm::GetExtPmr());
        widget->id = id;
        widget->type = WidgetType::ControlSlider;
        widget->position_grid = { 0, static_cast<int>(id) };
        widget->size_grid = { 1, 1 };
        configuration->AddWidget(std::move(widget));
    }

    auto group = host->CreateGroup(0);
    auto& factory = ScreenFactory::GetInstance();
#ifdef CONFIG_COMMON_LIBC_MALLOC
    sys_memory_stats before{};
    zassert_ok(malloc_runtime_stats_get(&before));
#endif
    group->AddScreen(factory.CreateScreen(configuration, group->GetContainer(), {}));
#ifdef CONFIG_COMMON_LIBC_MALLOC
    // On the S3 all of libc, not just the overlay, has about 100 KiB. QEMU uses the same allocator.
    sys_memory_stats after{};
    zassert_ok(malloc_runtime_stats_get(&after));
    const auto used = after.allocated_bytes - before.allocated_bytes;
    TC_PRINT("Eight-slider overlay: %zu bytes retained in the libc arena\n", used);
    zassert_true(used <= 12 * 1024, "Eight sliders kept %zu bytes in the libc arena", used);
#endif
    zassert_ok(host->Push(std::move(group)));
    zassert_equal(host->GetTopGroup()->GetScreen(OVERLAY_SCREEN_ID)->GetWidgets()->size(), 8);
    zassert_ok(host->Pop());
    zassert_equal(ChildCount(host), 0);
}

ZTEST(overlay_host, test_push_rejects_a_missing_group) {
    auto host = MakeHost();

    zassert_equal(host->Push(nullptr), -EINVAL);
    zassert_true(host->IsEmpty());
}

// A group with nothing in it would show as a bare scrim.
ZTEST(overlay_host, test_push_rejects_an_empty_group) {
    auto host = MakeHost();

    zassert_equal(host->Push(host->CreateGroup(1)), -EINVAL);
    zassert_true(host->IsEmpty());
}

ZTEST(overlay_host, test_push_refuses_to_stack_without_bound) {
    auto host = MakeHost();

    int pushed = 0;
    for(uint32_t id = 0; id < 16; id++) {
        if(PushOverlay(host, id) != 0)
            break;

        pushed++;
    }

    zassert_true(pushed > 0);
    zassert_equal(host->GetDepth(), static_cast<size_t>(pushed));
    zassert_equal(PushOverlay(host, 99), -ENOSPC);
}

// A modal overlay needs the scrim under it, not over it.
ZTEST(overlay_host, test_a_modal_push_puts_the_group_above_its_scrim) {
    auto host = MakeHost();

    zassert_ok(PushOverlay(host, 1, OverlayOptions{ .is_modal = true }));

    zassert_equal(ChildCount(host), 2);

    auto* group_object = host->GetTopGroup()->GetContainer()->GetObject();
    zassert_equal(lv_obj_get_index(group_object), 1);

    auto* scrim = lv_obj_get_child(host->GetContainer()->GetObject(), 0);
    zassert_not_equal(scrim, group_object);
    zassert_true(lv_obj_is_clickable(scrim));
}

ZTEST(overlay_host, test_a_non_modal_push_has_no_scrim) {
    auto host = MakeHost();

    zassert_ok(PushOverlay(host, 1, OverlayOptions{ .is_modal = false }));

    zassert_equal(ChildCount(host), 1);
}

ZTEST(overlay_host, test_a_failing_screen_leaves_the_host_empty) {
    auto host = MakeHost();
    auto overlay = MakeOverlay(host, 1);
    overlay.screen->FailNextRenders();

    zassert_not_equal(host->Push(std::move(overlay.screen_group)), 0);

    zassert_true(host->IsEmpty());
    zassert_true(IsHidden(host));
    zassert_equal(overlay.screen->activated_count, 0);
    zassert_equal(overlay.screen->deactivated_count, 0);

    // A screen holds the frame it was built on, which is the group's container.
    overlay.screen.reset();

    // The push was modal by default, so this also says the scrim was taken back.
    zassert_equal(ChildCount(host), 0);
}

ZTEST(overlay_host, test_a_screen_that_throws_while_activating_leaves_the_host_empty) {
    auto host = MakeHost();
    auto screen_group = host->CreateGroup(1);
    screen_group->AddScreen(std::make_shared<ThrowingScreen>(1, 1, 0, true, screen_group->GetContainer()));

    zassert_not_equal(host->Push(std::move(screen_group)), 0);

    zassert_true(host->IsEmpty());
    zassert_true(IsHidden(host));
    zassert_equal(ChildCount(host), 0);
}

ZTEST(overlay_host, test_pop_deactivates_and_hides) {
    auto host = MakeHost();
    auto overlay = MakeOverlay(host, 1);

    zassert_ok(host->Push(std::move(overlay.screen_group)));

    // The host owns the screen now; keeping it would outlive the objects Pop() frees.
    overlay.screen.reset();

    zassert_ok(host->Pop());

    zassert_equal(*overlay.deactivations, 1);
    zassert_true(host->IsEmpty());
    zassert_true(IsHidden(host));
    zassert_equal(ChildCount(host), 0);
}

ZTEST(overlay_host, test_overlay_slides_over_a_stationary_fading_scrim_until_exit_finishes) {
    auto host = MakeHost();
    auto overlay = MakeOverlay(host, 1);
    zassert_ok(host->Push(std::move(overlay.screen_group), { .transition = { NavigationDirection::Up, 180 } }));
    overlay.screen.reset();
    auto* group = host->GetTopGroup()->GetContainer()->GetObject();
    auto* scrim = lv_obj_get_child(host->GetContainer()->GetObject(), 0);
    const auto height = lv_display_get_vertical_resolution(nullptr);

    lv_obj_update_layout(group);
    zassert_equal(lv_obj_get_y(group), height);
    AdvanceTransition(group, 90);
    zassert_true(lv_obj_get_y(group) > 0 && lv_obj_get_y(group) < height);
    zassert_equal(lv_obj_get_y(scrim), 0);
    const auto opacity = lv_obj_get_style_opa(scrim, LV_PART_MAIN);
    zassert_true(opacity > LV_OPA_TRANSP && opacity < LV_OPA_COVER);
    AdvanceTransition(group, 90);
    zassert_equal(lv_obj_get_y(group), 0);
    zassert_equal(lv_obj_get_style_opa(scrim, LV_PART_MAIN), LV_OPA_COVER);

    zassert_ok(host->Pop({ NavigationDirection::Down, 160 }));
    zassert_true(host->IsEmpty());
    zassert_equal(*overlay.deactivations, 1);
    zassert_false(IsHidden(host));
    zassert_equal(ChildCount(host), 2);
    AdvanceTransition(group, 80);
    zassert_true(lv_obj_get_y(group) > 0 && lv_obj_get_y(group) < height);
    zassert_true(lv_obj_get_style_opa(scrim, LV_PART_MAIN) < LV_OPA_COVER);
    AdvanceTransition(lv_layer_top(), 80);
    zassert_true(IsHidden(host));
    zassert_equal(ChildCount(host), 0);
    zassert_equal(*overlay.deactivations, 1);
}

#ifdef CONFIG_GAUGE_TRANSITION_CACHE
ZTEST(overlay_host, test_cached_backdrop_dims_but_only_edge_content_needs_a_masked_snapshot) {
    views_test::TransitionPanel panel;
    auto background = Frame::CreateWrapped().SetWidth(100, false).SetHeight(100, false).Build();
    lv_obj_set_style_bg_color(background.GetObject(), lv_color_hex(0xff0000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(background.GetObject(), LV_OPA_COVER, LV_PART_MAIN);
    auto host = MakeHost();

    for(bool full : { false, true }) {
        zassert_ok(PushOverlay(host, 1, { .transition = { NavigationDirection::Up, 180, lv_anim_path_linear } }));
        auto* scrim = lv_obj_get_child(host->GetContainer()->GetObject(), 0);
        lv_obj_set_style_bg_color(scrim, lv_color_black(), LV_PART_MAIN);
        auto* marker = lv_obj_create(host->GetTopGroup()->GetScreen(1)->GetContainer()->GetObject());
        lv_obj_remove_style_all(marker);
        lv_obj_set_pos(marker, full ? 0 : 26, full ? 0 : 12);
        lv_obj_set_size(marker, full ? 64 : 12, full ? 64 : 12);
        lv_obj_set_style_bg_opa(marker, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(marker, lv_color_hex(0x0000ff), LV_PART_MAIN);

        panel.Advance(90);
        zassert_equal(panel.Pixel(10, 34), 0x8000, "Half-dim red behind the moving circle: %04x", panel.Pixel(10, 34));
        zassert_equal(panel.Pixel(32, 48), 0x001f, "The overlay itself stays bright");
        lv_obj_set_style_bg_color(marker, lv_color_hex(0x00ff00), LV_PART_MAIN);
        panel.Advance(45);
        zassert_equal(panel.Pixel(32, 32), full ? 0x001f : 0x07e0, "A control inside the circle stays live");

        host->DismissAll();
        panel.Advance(1);
        zassert_equal(panel.Pixel(32, 32), 0xf800);
        zassert_equal(lv_obj_get_child_count(lv_screen_active()), 1);
    }
}
#endif

ZTEST(overlay_host, test_reversing_an_open_then_replacing_the_exit_cannot_close_the_new_overlay) {
    auto navigation = MakeNavigationWithOverlay();
    auto host = MakeHost(navigation);
    const auto count = lv_anim_count_running();
    zassert_ok(PushOverlay(host, 1, { .auto_close_ms = 100, .transition = { NavigationDirection::Up, 180 } }));
    const std::weak_ptr previous = host->GetTopGroup()->GetScreen(1);
    auto* group = host->GetTopGroup()->GetContainer()->GetObject();
    AdvanceTransition(group, 60);
    const auto y = lv_obj_get_y(group);

    zassert_ok(host->Pop({ NavigationDirection::Down, 160 }));
    lv_obj_update_layout(group);
    zassert_equal(lv_obj_get_y(group), y);
    auto replacement = MakeOverlay(host, 2);
    zassert_true(previous.expired(), "The old widget tree must be freed before building its replacement.");
    replacement.screen.reset();
    zassert_ok(host->Push(std::move(replacement.screen_group), { .transition = { NavigationDirection::Up, 180 } }));
    RunTimersFor(200);
    zassert_true(navigation->IsOverlayActive());
    zassert_equal(host->GetDepth(), 1);
    zassert_equal(host->GetTopGroup()->GetGroupId(), 2);
    zassert_equal(ChildCount(host), 2);

    zassert_ok(host->Pop({ NavigationDirection::Down, 160 }));
    host->DismissAll();
    zassert_true(IsHidden(host));
    zassert_equal(ChildCount(host), 0);
    zassert_equal(lv_anim_count_running(), count);
}

ZTEST(overlay_host, test_exit_animation_allocation_failure_releases_the_overlay_immediately) {
    auto host = MakeHost();
    zassert_ok(PushOverlay(host, 1));

    views_test::FailNextAnimationStart();
    zassert_ok(host->Pop({ NavigationDirection::Down, 160 }));
    zassert_true(IsHidden(host));
    zassert_equal(ChildCount(host), 0);
}

ZTEST(overlay_host, test_pop_on_an_empty_host_is_reported) {
    auto host = MakeHost();

    zassert_equal(host->Pop(), -ENOENT);
}

ZTEST(overlay_host, test_pop_removes_only_the_top_overlay) {
    auto host = MakeHost();
    auto bottom = MakeOverlay(host, 1);
    auto top = MakeOverlay(host, 2);

    zassert_ok(host->Push(std::move(bottom.screen_group)));
    zassert_ok(host->Push(std::move(top.screen_group)));
    zassert_equal(host->GetTopGroup()->GetGroupId(), 2);

    bottom.screen.reset();
    top.screen.reset();

    zassert_ok(host->Pop());

    zassert_equal(host->GetDepth(), 1);
    zassert_equal(host->GetTopGroup()->GetGroupId(), 1);
    zassert_equal(*top.deactivations, 1);
    zassert_equal(*bottom.deactivations, 0);
    zassert_false(IsHidden(host));
}

ZTEST(overlay_host, test_dismiss_all_clears_the_stack) {
    auto host = MakeHost();
    auto first = MakeOverlay(host, 1);
    auto second = MakeOverlay(host, 2);

    zassert_ok(host->Push(std::move(first.screen_group)));
    zassert_ok(host->Push(std::move(second.screen_group)));

    first.screen.reset();
    second.screen.reset();

    host->DismissAll();

    zassert_true(host->IsEmpty());
    zassert_true(IsHidden(host));
    zassert_equal(*first.deactivations, 1);
    zassert_equal(*second.deactivations, 1);
    zassert_equal(ChildCount(host), 0);
}

// Nothing but the host holds the screen_group, so popping takes its objects with it.
ZTEST(overlay_host, test_pop_releases_the_overlays_objects) {
    auto host = MakeHost();

    zassert_ok(PushOverlay(host, 1));
    zassert_equal(ChildCount(host), 2);

    zassert_ok(host->Pop());

    zassert_equal(ChildCount(host), 0);
}

// Nothing else deletes the container, and the top layer outlives the host.
ZTEST(overlay_host, test_destruction_leaves_nothing_on_the_top_layer) {
    uint32_t before = lv_obj_get_child_count(lv_layer_top());

    {
        auto host = MakeHost();
        zassert_ok(PushOverlay(host, 1));
        zassert_equal(lv_obj_get_child_count(lv_layer_top()), before + 1);
    }

    zassert_equal(lv_obj_get_child_count(lv_layer_top()), before);
}

ZTEST(overlay_host, test_a_scrim_tap_closes_through_navigation) {
    auto navigation_service = MakeNavigationWithOverlay();
    auto host = MakeHost(navigation_service);

    zassert_ok(PushOverlay(host, 1));
    zassert_true(navigation_service->IsOverlayActive());

    lv_obj_send_event(lv_obj_get_child(host->GetContainer()->GetObject(), 0), LV_EVENT_CLICKED, nullptr);

    zassert_false(navigation_service->IsOverlayActive());

    // Closing is the navigation service's decision to route back as a Pop().
    zassert_equal(host->GetDepth(), 1);
}

ZTEST(overlay_host, test_the_exposed_scrim_cannot_dismiss_an_opening_overlay) {
    auto navigation = MakeNavigationWithOverlay();
    auto host = MakeHost(navigation);
    zassert_ok(PushOverlay(host, 1, { .transition = { NavigationDirection::Up, 180, lv_anim_path_ease_out } }));

    AdvanceTransition(lv_layer_top(), 20);
    lv_point_t point{ lv_display_get_horizontal_resolution(nullptr) / 2, 60 };
    auto* scrim = lv_obj_get_child(host->GetContainer()->GetObject(), 0);
    zassert_equal(lv_indev_search_obj(lv_layer_top(), &point), scrim);
    views_test::Pointer finger;
    finger.Click(point.x, point.y);
    zassert_true(navigation->IsOverlayActive());

    finger.Send(point.x, point.y, LV_INDEV_STATE_PRESSED);
    AdvanceTransition(lv_layer_top(), 160);
    finger.Send(point.x, point.y, LV_INDEV_STATE_RELEASED);
    zassert_true(navigation->IsOverlayActive());

    lv_obj_send_event(scrim, LV_EVENT_CLICKED, nullptr);
    zassert_false(navigation->IsOverlayActive());
}

ZTEST(overlay_host, test_a_scrim_tap_is_ignored_when_it_cannot_dismiss) {
    auto navigation_service = MakeNavigationWithOverlay();
    auto host = MakeHost(navigation_service);

    zassert_ok(PushOverlay(host, 1, OverlayOptions{ .close_on_scrim_tap = false }));

    lv_obj_send_event(lv_obj_get_child(host->GetContainer()->GetObject(), 0), LV_EVENT_CLICKED, nullptr);

    zassert_true(navigation_service->IsOverlayActive());
}

ZTEST(overlay_host, test_an_overlay_closes_itself_when_its_time_is_up) {
    auto navigation_service = MakeNavigationWithOverlay();
    auto host = MakeHost(navigation_service);

    zassert_ok(PushOverlay(host, 1, OverlayOptions{ .auto_close_ms = 10 }));
    zassert_true(navigation_service->IsOverlayActive());

    RunTimersFor(40);

    zassert_false(navigation_service->IsOverlayActive());
}

// A single-shot timer outliving the overlay it belongs to would close whatever
// took its place - or run against a destroyed host.
ZTEST(overlay_host, test_popping_cancels_a_pending_auto_close) {
    auto navigation_service = MakeNavigationWithOverlay();
    auto host = MakeHost(navigation_service);

    zassert_ok(PushOverlay(host, 1, OverlayOptions{ .auto_close_ms = 10 }));
    zassert_ok(host->Pop());

    RunTimersFor(40);

    zassert_true(navigation_service->IsOverlayActive());
}

ZTEST(overlay_host, test_an_overlay_stacked_on_top_takes_over_closing) {
    auto navigation_service = MakeNavigationWithOverlay();
    auto host = MakeHost(navigation_service);

    zassert_ok(PushOverlay(host, 1, OverlayOptions{ .auto_close_ms = 10 }));
    zassert_ok(PushOverlay(host, 2));

    RunTimersFor(40);

    // The elapsed timer belonged to the overlay underneath, which is not what a
    // close would remove.
    zassert_true(navigation_service->IsOverlayActive());
    zassert_equal(host->GetDepth(), 2);
}
