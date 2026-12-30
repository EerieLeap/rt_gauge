#include <array>
#include <limits>

#include <zephyr/ztest.h>

#include "domain/ui_domain/lvgl_lock.h"
#include "views/rendering/monotone_spline.h"
#include "views/rendering/stroke_mask.h"
#include "views/utilitites/frame.h"

#include "views_test_support.h"

using eerie_leap::domain::ui_domain::ScopedLvglLock;
using eerie_leap::views::rendering::MonotoneSpline;
using eerie_leap::views::rendering::PathPoint;
using eerie_leap::views::rendering::StrokeMask;
using eerie_leap::views::utilitites::Frame;

ZTEST_SUITE(stroke_rendering, nullptr, nullptr, nullptr, nullptr, nullptr);

ZTEST(stroke_rendering, test_unevenly_spaced_points_on_a_line_do_not_bend_it) {
    constexpr std::array POINTS{ PathPoint{ 0, 2 }, PathPoint{ 16, 10 }, PathPoint{ 96, 50 } };
    auto last = POINTS.front();
    MonotoneSpline::Trace(POINTS, [&](PathPoint from, PathPoint to) {
        zassert_equal(from.x, last.x);
        zassert_equal(from.y, last.y);
        zassert_true(to.x > from.x);
        zassert_within(to.y, 2.F + to.x * 0.5F, 0.001F);
        last = to;
    });
    zassert_equal(last.x, POINTS.back().x);
}

ZTEST(stroke_rendering, test_spline_interpolates_uneven_extrema_and_plateaus_without_overshoot) {
    constexpr std::array POINTS{ PathPoint{ 0, 0 }, PathPoint{ 12, 1 }, PathPoint{ 16, 45 }, PathPoint{ 41, 45 },
        PathPoint{ 75, 6 } };
    size_t interval = 0;
    MonotoneSpline::Trace(POINTS, [&](PathPoint from, PathPoint to) {
        zassert_true(interval + 1 < POINTS.size());
        const auto end = POINTS[interval + 1];
        zassert_true(from.x < to.x && to.x <= end.x);
        if(end.y >= from.y)
            zassert_true(from.y <= to.y && to.y <= end.y);
        else
            zassert_true(from.y >= to.y && to.y >= end.y);
        if(to.x == end.x) {
            zassert_equal(to.y, end.y);
            ++interval;
        }
    });
    zassert_equal(interval, POINTS.size() - 1);
}

ZTEST(stroke_rendering, test_polyline_supports_reverse_vertical_and_repeated_points_and_recolors) {
    views_test::EnsureTestDisplay();
    ScopedLvglLock lock;
    constexpr int SIZE = 20;
    std::array<lv_color32_t, SIZE * SIZE> pixels{};
    auto frame = Frame::Create(lv_canvas_create(lv_screen_active())).Build();
    auto* canvas = frame.GetObject();
    lv_canvas_set_buffer(canvas, pixels.data(), SIZE, SIZE, LV_COLOR_FORMAT_ARGB8888);
    lv_obj_update_layout(canvas);

    StrokeMask mask;
    const auto draw = [&](lv_color_t color) {
        lv_layer_t layer;
        lv_canvas_init_layer(canvas, &layer);
        const bool drawn = mask.Draw(&layer, canvas, LV_PART_MAIN, color);
        lv_canvas_finish_layer(canvas, &layer);
        return drawn;
    };

    constexpr std::array POINTS{ PathPoint{ 16.5F, 6.5F }, PathPoint{ 5.5F, 6.5F }, PathPoint{ 5.5F, 6.5F },
        PathPoint{ 5.5F, 15.5F } };
    zassert_true(mask.Rasterize(SIZE, SIZE, 3, POINTS, StrokeMask::Path::Polyline));
    zassert_true(draw(lv_color_hex(0xFF0000)));
    for(int y = 0; y < SIZE; ++y)
        zassert_equal(pixels[y * SIZE + 11].alpha, y >= 5 && y <= 7 ? 255 : 0);
    zassert_equal(pixels[12 * SIZE + 5].red, 255);
    zassert_equal(pixels[6 * SIZE + 17].alpha, 255);
    zassert_true(draw(lv_color_hex(0x0000FF)));
    zassert_equal(pixels[12 * SIZE + 5].blue, 255);

    // Invalid geometry must not leave the previous mask drawable.
    zassert_false(mask.Rasterize(SIZE, SIZE, 3, POINTS, StrokeMask::Path::MonotoneSpline));
    zassert_false(draw(lv_color_white()));
    constexpr std::array INVALID{ PathPoint{ 1, 1 }, PathPoint{ 10, std::numeric_limits<float>::quiet_NaN() } };
    zassert_false(mask.Rasterize(SIZE, SIZE, 3, INVALID, StrokeMask::Path::Polyline));
}
