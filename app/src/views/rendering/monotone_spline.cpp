#include <algorithm>
#include <cmath>
#include <limits>

#include "monotone_spline.h"

namespace eerie_leap::views::rendering {

MonotoneSpline::Tangents MonotoneSpline::AtJoin(PathPoint left, PathPoint point, PathPoint right) {
    const float before = point.y - left.y;
    const float after = right.y - point.y;
    if(before * after <= 0.F)
        return {};

    const float h0 = point.x - left.x;
    const float h1 = right.x - point.x;
    // Uniform spacing can differ by a few ulps after conversion to pixel coordinates.
    const float tolerance = 2.F * std::numeric_limits<float>::epsilon() * std::max(std::abs(left.x), std::abs(right.x));
    if(std::abs(h0 - h1) <= tolerance) {
        const float slope = 2.F * before * after / (before + after);
        return { slope, slope };
    }

    // Weighted harmonic mean of the secants (PCHIP). Each cubic is parameterized
    // over [0,1], so the same dy/dx needs a different multiplier on each side.
    const float w0 = 2.F * h1 + h0;
    const float w1 = h1 + 2.F * h0;
    const float slope = (w0 + w1) / (w0 * h0 / before + w1 * h1 / after);
    return { slope * h0, slope * h1 };
}

MonotoneSpline::Segment MonotoneSpline::Subdivide(PathPoint from, PathPoint to, float start_slope, float end_slope) {
    const float dx = to.x - from.x;
    const float dy = to.y - from.y;
    const float a = start_slope + end_slope - 2.F * dy;
    const float b = 3.F * dy - 2.F * start_slope - end_slope;
    // The maximum second derivative bounds chord error by max |y''| / (8 * steps^2).
    // Aim for 1/8 px, and split long diagonals to avoid visiting large empty rectangles.
    const float curvature = 2.F * std::max(std::abs(b), std::abs(3.F * a + b));
    const float diagonal = std::min(dx, std::abs(dy)) / 8.F;
    const auto steps = static_cast<int>(std::ceil(std::min(dx, std::max(diagonal, std::sqrt(curvature)))));
    return { dx, a, b, steps };
}

} // namespace eerie_leap::views::rendering
