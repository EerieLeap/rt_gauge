#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include <lvgl_private.h>
#include <zephyr/ztest.h>

#include <eerie_memory.hpp>

#include "domain/ui_domain/lvgl_lock.h"
#include "domain/ui_domain/models/widget_configuration.h"
#include "utilities/memory/memory_resource_manager.h"
#include "views/utilitites/frame.h"
#include "views/widgets/indicators/horizontal_chart_indicator/horizontal_chart_indicator.h"
#include "views/widgets/indicators/indicator_base.h"
#include "views/widgets/widget_context.h"

#include "views_test_support.h"

using namespace eerie_memory;

using eerie_leap::domain::ui_domain::ScopedLvglLock;
using eerie_leap::domain::ui_domain::models::WidgetConfiguration;
using eerie_leap::domain::ui_domain::models::WidgetPropertyType;
using eerie_leap::domain::ui_domain::models::WidgetType;
using eerie_leap::utilities::memory::Mrm;
using eerie_leap::views::utilitites::Frame;
using eerie_leap::views::widgets::WidgetContext;
using eerie_leap::views::widgets::indicators::ChartScrollController;
using eerie_leap::views::widgets::indicators::HorizontalChartIndicator;
using eerie_leap::views::widgets::indicators::HorizontalChartIndicatorType;
using eerie_leap::views::widgets::indicators::IndicatorBase;

namespace {

constexpr int32_t SCALE = IndicatorBase::LVGL_VALUE_SCALE;
constexpr int32_t POINTS = 5;

std::shared_ptr<Frame> MakeRoot() {
    return std::make_shared<Frame>(Frame::CreateWrapped().SetWidth(100, false).SetHeight(100, false).Build());
}

// An unbound chart: the record's value is its first point, and Update() is the live source.
struct Chart {
    std::shared_ptr<Frame> root = MakeRoot();
    HorizontalChartIndicator indicator;

    Chart(HorizontalChartIndicatorType type, bool is_smoothed, double max = 100.0, int32_t points = POINTS) :
        indicator(1, root, WidgetContext{}) {
        auto configuration = make_shared_pmr<WidgetConfiguration>(Mrm::GetExtPmr());
        configuration->type = WidgetType::IndicatorHorizontalChart;
        configuration->id = 1;
        configuration->properties[WidgetPropertyType::CHART_TYPE] = static_cast<int>(type);
        configuration->properties[WidgetPropertyType::CHART_POINT_COUNT] = points;
        configuration->properties[WidgetPropertyType::MAX_VALUE] = max;
        configuration->properties[WidgetPropertyType::IS_SMOOTHED] = is_smoothed;
        indicator.Configure(configuration);
        zassert_equal(indicator.Render(), 0);
        indicator.OnActivated();
        lv_obj_update_layout(root->GetObject());
    }

    lv_obj_t* Viewport() const {
        return lv_obj_get_child(views_test::WidgetContent(indicator), 0);
    }
    lv_obj_t* Plot() const {
        return lv_obj_get_child(Viewport(), 0);
    }
    lv_chart_series_t* Series() const {
        return lv_chart_get_series_next(Plot(), nullptr);
    }
    int32_t Translate() const {
        return lv_obj_get_style_translate_x(Plot(), LV_PART_MAIN);
    }
    bool IsScrolling() {
        return lv_anim_get(&indicator, nullptr) != nullptr;
    }
    // The newest point, which the chart wrote last.
    int32_t Newest() const {
        const auto count = lv_chart_get_point_count(Plot());
        const auto next = lv_chart_get_x_start_point(Plot(), Series());

        return lv_chart_get_series_y_array(Plot(), Series())[(next + count - 1) % count];
    }
    // What the scroll moves by, from the geometry the box asks for.
    int32_t Step() const {
        const bool is_line = lv_chart_get_type(Plot()) == LV_CHART_TYPE_LINE;
        const auto slots = static_cast<int32_t>(lv_chart_get_point_count(Plot())) - (is_line ? 1 : 0);
        if(!is_line)
            return (lv_obj_get_width(Plot()) + lv_obj_get_style_pad_column(Plot(), LV_PART_MAIN)) / slots;

        return static_cast<int32_t>(
            std::lround(static_cast<float>(lv_obj_get_width(Plot())) / static_cast<float>(slots))
        );
    }
};

void Tick(uint32_t ms) {
    lv_tick_inc(ms);
    lv_anim_refr_now();
}

void* Setup() {
    views_test::EnsureTestDisplay();

    return nullptr;
}

} // namespace

ZTEST_SUITE(horizontal_chart, NULL, Setup, NULL, views_test::CleanTestDisplay, NULL);

ZTEST(horizontal_chart, test_the_chart_keeps_two_slots_of_history_left_of_the_box) {
    ScopedLvglLock lock;
    for(const auto type : { HorizontalChartIndicatorType::Line, HorizontalChartIndicatorType::Bar }) {
        Chart chart(type, false);
        const int32_t width = lv_obj_get_content_width(chart.Viewport());
        zassert_true(width > 0);
        const int32_t extra = 2 * chart.Step();

        zassert_equal(lv_obj_get_child_count(chart.Viewport()), 1U);
        zassert_equal(lv_chart_get_point_count(chart.Plot()), static_cast<uint32_t>(POINTS + 2));
        zassert_within(lv_obj_get_width(chart.Plot()), width + extra, 1);
        zassert_equal(lv_obj_get_x(chart.Plot()) + lv_obj_get_width(chart.Plot()), width);
        zassert_equal(lv_obj_get_height(chart.Plot()), lv_obj_get_content_height(chart.Viewport()));
        zassert_false(lv_obj_is_scrollable(chart.Viewport()));
        zassert_false(lv_obj_is_clickable(chart.Viewport()));
        zassert_equal(chart.Translate(), 0);
    }
}

ZTEST(horizontal_chart, test_the_geometry_follows_the_box) {
    ScopedLvglLock lock;
    for(const auto type : { HorizontalChartIndicatorType::Line, HorizontalChartIndicatorType::Bar }) {
        Chart chart(type, true);
        const int32_t before = lv_obj_get_width(chart.Plot());

        chart.indicator.SetSizePx({ 200, 100 });
        lv_obj_update_layout(chart.root->GetObject());

        const int32_t width = lv_obj_get_content_width(chart.Viewport());
        const int32_t extra = 2 * chart.Step();
        zassert_true(lv_obj_get_width(chart.Plot()) != before, "the chart did not follow the viewport");
        zassert_equal(lv_obj_get_width(chart.Plot()), width + extra);
        zassert_equal(lv_obj_get_x(chart.Plot()), -extra);
    }
}

ZTEST(horizontal_chart, test_line_rounds_extrema_and_rescales_without_new_samples) {
    ScopedLvglLock lock;
    Chart chart(HorizontalChartIndicatorType::Line, false);
    lv_chart_set_series_color(chart.Plot(), chart.Series(), lv_color_white());
    for(float value : { 100.F, 0.F, 100.F, 0.F, 100.F, 0.F })
        chart.indicator.Update(value);

    for(const auto& [width, height] : { std::pair{ 120U, 144U }, std::pair{ 80U, 48U } }) {
        chart.indicator.SetSizePx({ width, height });
        lv_obj_update_layout(chart.root->GetObject());
        const std::unique_ptr<lv_draw_buf_t, decltype(&lv_draw_buf_destroy)> snapshot(
            lv_snapshot_take(chart.Viewport(), LV_COLOR_FORMAT_ARGB8888), lv_draw_buf_destroy
        );
        zassert_not_null(snapshot);
        zassert_equal(snapshot->header.w, width);
        zassert_equal(snapshot->header.h, height);
        const auto step = width / (POINTS - 1);
        for(uint32_t x = 0; x < step; ++x) {
            // With a reversal at both ends, the first interval eases out of the trough and into the peak.
            const double t = (x + 0.5) / step;
            const auto y = static_cast<uint32_t>(3 + (height - 6) * (1 - t * t * (3 - 2 * t)));
            zassert_true(views_test::PixelRow(*snapshot, y)[x].alpha >= 250, "missing curve at %u,%u", x, y);
        }
        for(uint32_t y = 0; y < height; ++y) {
            const auto* row = views_test::PixelRow(*snapshot, y);
            zassert_equal(row[y < height / 2 ? 0 : step].alpha, 0, "stray pixel at row %u", y);
        }
    }
}

ZTEST(horizontal_chart, test_line_does_not_leave_a_faint_scanline_across_the_plot) {
    ScopedLvglLock lock;
    Chart chart(HorizontalChartIndicatorType::Line, false, 10000.0, 30);
    chart.indicator.SetSizePx({ 466, 162 });
    // One frame of the S3-size sine sweep that lit all 466 pixels of row 47, including both edges.
    for(int value : { 7190, 6215, 5187, 4151, 3152, 2233, 1432, 826, 477, 68, 43, 226, 412, 931, 2012, 3048, 3597, 4308,
            5694, 7100, 7826, 8254, 8988, 9719, 9975, 10000, 9934, 9517, 8708, 8110, 7667 })
        chart.indicator.Update(static_cast<float>(value));
    lv_obj_update_layout(chart.root->GetObject());
    const std::unique_ptr<lv_draw_buf_t, decltype(&lv_draw_buf_destroy)> snapshot(
        lv_snapshot_take(chart.Viewport(), LV_COLOR_FORMAT_A8), lv_draw_buf_destroy
    );
    zassert_not_null(snapshot);
    zassert_equal(snapshot->header.w, 466);
    zassert_equal(snapshot->header.h, 162);
    const auto* row = snapshot->data + 47 * snapshot->header.stride;
    const auto lit = std::count_if(row, row + 466, [](uint8_t alpha) {
        return alpha != 0;
    });
    zassert_true(lit >= 6 && lit <= 16, "expected only the steep crossing, got %d pixels", static_cast<int>(lit));
}

ZTEST(horizontal_chart, test_values_sit_on_the_fixed_scale) {
    ScopedLvglLock lock;
    Chart chart(HorizontalChartIndicatorType::Line, false);

    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): LVGL has no getter for the axis range.
    const auto* lv_chart = reinterpret_cast<const lv_chart_t*>(chart.Plot());
    zassert_equal(lv_chart->ymin[LV_CHART_AXIS_PRIMARY_Y], 0);
    zassert_equal(lv_chart->ymax[LV_CHART_AXIS_PRIMARY_Y], SCALE);

    for(const auto& expected : { std::pair{ 0.0F, 0 }, std::pair{ 100.0F, SCALE }, std::pair{ 33.33F, 3333 },
            std::pair{ 250.0F, SCALE }, std::pair{ -5.0F, 0 } }) {
        chart.indicator.Update(expected.first);
        zassert_equal(chart.Newest(), expected.second, "value %g", static_cast<double>(expected.first));
    }
}

ZTEST(horizontal_chart, test_a_fractional_range_is_not_truncated) {
    ScopedLvglLock lock;
    Chart chart(HorizontalChartIndicatorType::Bar, false, 1.5);

    chart.indicator.Update(0.75F);
    zassert_equal(chart.Newest(), 5000);
    chart.indicator.Update(1.5F);
    zassert_equal(chart.Newest(), SCALE);
}

ZTEST(horizontal_chart, test_without_smoothing_the_chart_jumps) {
    ScopedLvglLock lock;
    for(const auto type : { HorizontalChartIndicatorType::Line, HorizontalChartIndicatorType::Bar }) {
        Chart chart(type, false);

        Tick(1000);
        chart.indicator.Update(40.0F);
        zassert_false(chart.IsScrolling());
        zassert_equal(chart.Translate(), 0);
        zassert_equal(chart.Newest(), 4000);
    }
}

ZTEST(horizontal_chart, test_a_smoothed_chart_scrolls_a_step_over_the_interval_between_values) {
    ScopedLvglLock lock;
    for(const auto type : { HorizontalChartIndicatorType::Line, HorizontalChartIndicatorType::Bar }) {
        Chart chart(type, true);

        // The record's value was the first point and is no scroll. The second value scrolls.
        zassert_false(chart.IsScrolling());
        Tick(1000);
        chart.indicator.Update(40.0F);
        zassert_true(chart.IsScrolling());
        const int32_t step = chart.Step();
        zassert_true(step > 0);
        zassert_equal(chart.Translate(), step);

        Tick(500);
        zassert_within(chart.Translate(), step / 2, 1);
        Tick(499);
        zassert_true(chart.Translate() <= 1 && chart.Translate() >= 0);
        Tick(1);
        zassert_equal(chart.Translate(), 0);
        zassert_false(chart.IsScrolling());
    }
}

ZTEST(horizontal_chart, test_an_early_sample_neither_snaps_the_plot_nor_restarts_the_clock) {
    ScopedLvglLock lock;
    for(const auto type : { HorizontalChartIndicatorType::Line, HorizontalChartIndicatorType::Bar }) {
        Chart chart(type, true);
        Tick(100);
        chart.indicator.Update(40.F);
        const auto* clock = lv_anim_get(&chart.indicator, nullptr);
        zassert_not_null(clock);
        Tick(80);
        const int32_t before = chart.Translate();
        const auto start = lv_chart_get_x_start_point(chart.Plot(), chart.Series());
        chart.indicator.Update(60.F);

        zassert_equal(chart.Newest(), 6000);
        zassert_within(chart.Translate(), before + chart.Step(), 1);
        zassert_equal(lv_chart_get_x_start_point(chart.Plot(), chart.Series()), start + 1);
        zassert_equal(lv_anim_get(&chart.indicator, nullptr), clock);

        // A 40 ms frame crosses the boundary by 20 ms. The new slot must already be moving.
        Tick(40);
        zassert_equal(chart.Newest(), 6000);
        const int32_t travel = chart.Step() + before - chart.Translate();
        const float expected = static_cast<float>(chart.Step()) * 0.4F;
        zassert_within(travel, expected, expected * 0.1F + 1.F, "step=%d travel=%d", chart.Step(), travel);
        Tick(100);
        zassert_false(chart.IsScrolling());
        zassert_equal(chart.Translate(), 0);
    }
}

ZTEST(horizontal_chart, test_fractional_motion_tracks_time_across_tick_wrap_and_uneven_frames) {
    ChartScrollController scroll;
    constexpr uint32_t START = UINT32_MAX - 110;
    scroll.OnSample(START, START, false);
    scroll.OnSample(START + 100, START + 100, true);
    for(uint32_t elapsed = 1; elapsed <= 100; ++elapsed) {
        scroll.Advance(START + 100 + elapsed);
        zassert_equal(scroll.Translation(16.25F), std::lround(16.25F * (100 - elapsed) / 100.F));
    }
    zassert_false(scroll.Moving());
    scroll.OnSample(START + 200, START + 200, true);
    scroll.Advance(START + 231);
    zassert_equal(scroll.Translation(16.25F), 11);
    scroll.Advance(START + 284);
    zassert_equal(scroll.Translation(16.25F), 3);
}

ZTEST(horizontal_chart, test_jittered_ten_hz_input_keeps_moving_at_the_sensor_rate) {
    ChartScrollController scroll;
    scroll.OnSample(0, 0, false);
    scroll.OnSample(100, 100, true);
    // A 100 ms source seen on a 30 ms publisher tick. At 16 px/sample each
    // 30 ms frame should move about 4.8 px, even across the longer interval.
    int32_t distance = 0;
    int32_t previous = scroll.Translation(16.F);
    for(uint32_t now = 130; now <= 3100; now += 30) {
        const uint32_t phase = (now - 100) % 300;
        if(phase == 90 || phase == 210 || phase == 0) {
            scroll.OnSample(now, now, true);
            previous += 16;
        } else {
            scroll.Advance(now);
        }
        const int32_t travel = previous - scroll.Translation(16.F);
        zassert_true(travel >= 3 && travel <= 7, "moved %d pixels at %u ms", travel, now);
        distance += travel;
        previous = scroll.Translation(16.F);
    }
    zassert_within(distance, 480, 4);
}

ZTEST(horizontal_chart, test_burst_appends_every_reading_immediately_and_suspension_does_not_replay_them) {
    ScopedLvglLock lock;
    Chart chart(HorizontalChartIndicatorType::Line, true);
    Tick(100);
    chart.indicator.Update(10.F);
    const auto start = lv_chart_get_x_start_point(chart.Plot(), chart.Series());
    Tick(10);
    chart.indicator.Update(20.F);
    zassert_equal(chart.Newest(), 2000);
    chart.indicator.Update(30.F);
    auto* samples = lv_chart_get_series_y_array(chart.Plot(), chart.Series());
    zassert_equal(samples[start], 2000);
    zassert_equal(chart.Newest(), 3000);
    zassert_true(chart.Translate() <= 2 * chart.Step());

    Tick(100);
    chart.indicator.Update(40.F);
    chart.indicator.Update(50.F);
    chart.indicator.OnDeactivated();
    zassert_false(chart.IsScrolling());
    zassert_equal(chart.Newest(), 5000);
    const auto paused = lv_chart_get_x_start_point(chart.Plot(), chart.Series());
    chart.indicator.OnActivated();
    Tick(100);
    zassert_equal(lv_chart_get_x_start_point(chart.Plot(), chart.Series()), paused);
}

ZTEST(horizontal_chart, test_a_rate_increase_does_not_queue_a_whole_slow_interval) {
    ChartScrollController scroll;
    scroll.OnSample(0, 0, false);
    scroll.OnSample(1000, 1000, true);
    scroll.OnSample(1100, 1100, true);
    zassert_equal(scroll.Translation(100.F), 190);
    scroll.Advance(1150);
    zassert_equal(scroll.Translation(100.F), 95);
    scroll.Advance(1200);
    zassert_equal(scroll.Translation(100.F), 0);
}

ZTEST(horizontal_chart, test_clock_allocation_failure_shows_latest_reading_at_rest) {
    ScopedLvglLock lock;
    Chart chart(HorizontalChartIndicatorType::Bar, true);
    Tick(100);
    views_test::FailNextAnimationStart();
    chart.indicator.Update(40.F);
    zassert_equal(chart.Newest(), 4000);
    zassert_false(chart.IsScrolling());
    zassert_equal(chart.Translate(), 0);
}

ZTEST(horizontal_chart, test_a_pause_completes_the_scroll_and_the_next_point_appends_without_one) {
    ScopedLvglLock lock;
    Chart chart(HorizontalChartIndicatorType::Line, true);

    Tick(1000);
    chart.indicator.Update(40.0F);
    Tick(200);
    zassert_true(chart.Translate() > 0);

    const auto start = lv_chart_get_x_start_point(chart.Plot(), chart.Series());
    chart.indicator.OnDeactivated();
    zassert_false(chart.IsScrolling());
    zassert_equal(chart.Translate(), 0);

    // No sample arrived during the pause, so resuming adds no point. Checked on the start point: through a binding,
    // a point added again would repeat the last reading, and Newest() would not change.
    chart.indicator.OnActivated();
    zassert_false(chart.IsScrolling());
    zassert_equal(chart.Translate(), 0);
    zassert_equal(lv_chart_get_x_start_point(chart.Plot(), chart.Series()), start);
    zassert_equal(chart.Newest(), 4000);

    Tick(1000);
    chart.indicator.Update(70.0F);
    zassert_false(chart.IsScrolling());
    zassert_equal(chart.Newest(), 7000);

    Tick(1000);
    chart.indicator.Update(80.0F);
    zassert_true(chart.IsScrolling());
}

ZTEST(horizontal_chart, test_a_long_gap_does_not_scroll) {
    ScopedLvglLock lock;
    Chart chart(HorizontalChartIndicatorType::Line, true);

    Tick(10001);
    chart.indicator.Update(40.0F);
    zassert_false(chart.IsScrolling());
    zassert_equal(chart.Translate(), 0);
    zassert_equal(chart.Newest(), 4000);

    // The gap left no rate behind: the next interval is taken as is, up to the limit.
    Tick(10000);
    chart.indicator.Update(50.0F);
    zassert_true(chart.IsScrolling());
    Tick(5000);
    zassert_within(chart.Translate(), chart.Step() / 2, 1);
    Tick(5000);
    zassert_false(chart.IsScrolling());
    zassert_equal(chart.Translate(), 0);
}

ZTEST(horizontal_chart, test_the_translation_changes_only_when_the_pixel_does) {
    ScopedLvglLock lock;
    Chart chart(HorizontalChartIndicatorType::Line, true);

    Tick(1000);
    chart.indicator.Update(40.0F);
    int32_t changes = 0;
    int32_t last = chart.Translate();
    for(int i = 0; i < 100; i++) {
        Tick(10);
        if(chart.Translate() != last) {
            changes++;
            last = chart.Translate();
        }
    }

    zassert_true(changes <= chart.Step(), "%d changes for a step of %d px", changes, chart.Step());
}

ZTEST(horizontal_chart, test_destroying_a_scrolling_chart_leaves_no_animation_behind) {
    ScopedLvglLock lock;
    const auto count = lv_anim_count_running();
    {
        Chart chart(HorizontalChartIndicatorType::Bar, true);
        Tick(1000);
        chart.indicator.Update(40.0F);
        zassert_true(chart.IsScrolling());
    }

    zassert_equal(lv_anim_count_running(), count);
    Tick(2000);
    lv_refr_now(nullptr);
}
