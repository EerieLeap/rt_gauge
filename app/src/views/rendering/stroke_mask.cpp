#include <algorithm>
#include <cmath>
#include <new>

#include <misc/cache/instance/lv_image_cache.h>

#include "domain/ui_domain/lvgl_lock.h"
#include "utilities/memory/memory_resource_manager.h"

#include "stroke_mask.h"

namespace eerie_leap::views::rendering {

using eerie_leap::domain::ui_domain::ScopedLvglLock;
using eerie_leap::utilities::memory::Mrm;

namespace {

constexpr size_t MAX_MASK_BYTES = 4 * 1024 * 1024;

} // namespace

StrokeMask::StrokeMask() :
    pixels_(Mrm::GetExtPmr()) {}

StrokeMask::~StrokeMask() {
    const ScopedLvglLock lock;
    DropImage();
}

void StrokeMask::DropImage() {
    // LVGL keys a variable image by the address of its descriptor.
    if(image_.data != nullptr)
        lv_image_cache_drop(&image_);
    image_ = {};
}

void StrokeMask::Reset() {
    DropImage();
    pixels_.clear();
    pixels_.shrink_to_fit();
}

bool StrokeMask::Bounds::Include(PathPoint point, Path path) {
    if(!(std::abs(point.x) <= INT16_MAX && std::abs(point.y) <= INT16_MAX))
        return false;
    if(path == Path::MonotoneSpline && point.x <= last_x)
        return false;

    last_x = point.x;
    min_y = std::min(min_y, point.y);
    max_y = std::max(max_y, point.y);
    return true;
}

bool StrokeMask::Prepare(int32_t width, int32_t height, int32_t stroke_width, Bounds bounds) {
    if(width <= 0
        || height <= 0
        || stroke_width <= 0
        || width > INT16_MAX
        || height > INT16_MAX
        || stroke_width > INT16_MAX)
        return false;

    // Neither straight segments nor monotone cubics leave the vertical range of their endpoints.
    radius_ = static_cast<float>(stroke_width) * 0.5F;
    top_ = std::max(0, static_cast<int32_t>(std::floor(bounds.min_y - radius_)));
    const int32_t bottom = std::min(height, static_cast<int32_t>(std::ceil(bounds.max_y + radius_)));
    if(bottom <= top_)
        return false;

    const int32_t rows = bottom - top_;
    const uint32_t stride = lv_draw_buf_width_to_stride(width, LV_COLOR_FORMAT_A8);
    const size_t bytes = static_cast<size_t>(stride) * rows;
    if(bytes > MAX_MASK_BYTES || stride > UINT16_MAX)
        return false;
    try {
        pixels_.assign(bytes, 0);
    } catch(const std::bad_alloc&) {
        return false;
    }

    image_.header.magic = LV_IMAGE_HEADER_MAGIC;
    image_.header.cf = LV_COLOR_FORMAT_A8;
    image_.header.w = width;
    image_.header.h = rows;
    image_.header.stride = stride;
    image_.data_size = bytes;
    image_.data = pixels_.data();
    return true;
}

// Union of round-ended chords. Measure perpendicular coverage at pixel centers; taking
// the maximum rather than blending repeatedly keeps joins and translucent strokes even.
void StrokeMask::Line(PathPoint from, PathPoint to) {
    const float outer = radius_ + 0.5F;
    const float inner = radius_ - 0.5F;
    const int32_t x1 = std::max(0, static_cast<int32_t>(std::min(from.x, to.x) - radius_));
    const int32_t x2 = std::min<int32_t>(image_.header.w - 1, static_cast<int32_t>(std::max(from.x, to.x) + radius_));
    const int32_t y1 = std::max(0, static_cast<int32_t>(std::min(from.y, to.y) - radius_));
    const int32_t y2 = std::min<int32_t>(image_.header.h - 1, static_cast<int32_t>(std::max(from.y, to.y) + radius_));
    const float dx = to.x - from.x;
    const float dy = to.y - from.y;
    const float length_squared = dx * dx + dy * dy;
    const float inverse_length_squared = length_squared > 0.F ? 1.F / length_squared : 0.F;
    for(int32_t y = y1; y <= y2; ++y) {
        auto* row = pixels_.data() + y * image_.header.stride;
        const float py = static_cast<float>(y) + 0.5F - from.y;
        for(int32_t x = x1; x <= x2; ++x) {
            const float px = static_cast<float>(x) + 0.5F - from.x;
            const float t = std::clamp((px * dx + py * dy) * inverse_length_squared, 0.F, 1.F);
            const float rx = px - t * dx;
            const float ry = py - t * dy;
            const float distance_squared = rx * rx + ry * ry;
            if(distance_squared <= inner * inner) {
                row[x] = 255;
            } else if(distance_squared < outer * outer) {
                const auto alpha = static_cast<uint8_t>((outer - std::sqrt(distance_squared)) * 255.F);
                row[x] = std::max(row[x], alpha);
            }
        }
    }
}

bool StrokeMask::Draw(lv_layer_t* layer, lv_obj_t* object, lv_part_t part, lv_color_t color) const {
    if(image_.data == nullptr)
        return false;

    lv_area_t area;
    lv_obj_get_coords(object, &area);
    area.x2 = area.x1 + image_.header.w - 1;
    area.y1 += top_;
    area.y2 = area.y1 + image_.header.h - 1;
    lv_draw_image_dsc_t image;
    lv_draw_image_dsc_init(&image);
    image.base.layer = layer;
    lv_obj_init_draw_image_dsc(object, part, &image);
    image.src = &image_;
    image.recolor = color;
    image.recolor_opa = LV_OPA_COVER;
    lv_draw_image(layer, &image, &area);
    return true;
}

} // namespace eerie_leap::views::rendering
