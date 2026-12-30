#pragma once

#include <cstdint>
#include <memory_resource>
#include <ranges>
#include <vector>

#include <lvgl.h>

#include "monotone_spline.h"

namespace eerie_leap::views::rendering {

// A reusable, color-independent A8 stroke. Rasterize when geometry changes, then
// draw at the object's current position as often as needed. Call under the LVGL lock.
class StrokeMask {
public:
    enum class Path {
        Polyline,
        MonotoneSpline
    };

    StrokeMask();
    ~StrokeMask();
    StrokeMask(const StrokeMask&) = delete;
    StrokeMask& operator=(const StrokeMask&) = delete;
    StrokeMask(StrokeMask&&) = delete;
    StrokeMask& operator=(StrokeMask&&) = delete;

    void Reset();

    // Points are local to the box. Only splines require increasing x. The input
    // can be a span or a lazy view; no intermediate point or chord buffer is needed.
    template<typename Points>
    [[nodiscard]] bool Rasterize(int32_t width, int32_t height, int32_t stroke_width, const Points& points, Path path) {
        DropImage();
        if(points.size() < 2)
            return false;

        Bounds bounds;
        for(const PathPoint point : points) {
            if(!bounds.Include(point, path))
                return false;
        }
        if(!Prepare(width, height, stroke_width, bounds))
            return false;

        const auto local = points | std::views::transform([this](PathPoint point) {
            point.y -= static_cast<float>(top_);
            return point;
        });
        if(path == Path::MonotoneSpline) {
            MonotoneSpline::Trace(local, [this](PathPoint from, PathPoint to) {
                Line(from, to);
            });
        } else {
            auto from = local[0];
            for(std::size_t i = 1; i < local.size(); ++i) {
                const auto to = local[i];
                Line(from, to);
                from = to;
            }
        }
        return true;
    }

    // False if there is no cached stroke, so the caller can use its native drawing path.
    [[nodiscard]] bool Draw(lv_layer_t* layer, lv_obj_t* object, lv_part_t part, lv_color_t color) const;

private:
    struct Bounds {
        float min_y = INT16_MAX;
        float max_y = -INT16_MAX;
        float last_x = INT16_MIN;

        bool Include(PathPoint point, Path path);
    };

    std::pmr::vector<uint8_t> pixels_;
    lv_image_dsc_t image_{};
    int32_t top_ = 0;
    float radius_ = 0;

    void DropImage();
    bool Prepare(int32_t width, int32_t height, int32_t stroke_width, Bounds bounds);
    void Line(PathPoint from, PathPoint to);
};

} // namespace eerie_leap::views::rendering
