#pragma once

#include <cstddef>

namespace eerie_leap::views::rendering {

struct PathPoint {
    float x;
    float y;
};

// Shape-preserving cubic interpolation in pixel coordinates. Trace streams straight
// chords to the caller; it neither stores the path nor depends on a drawing backend.
class MonotoneSpline {
private:
    struct Tangents {
        float incoming;
        float outgoing;
    };

    struct Segment {
        float dx;
        float a;
        float b;
        int steps;
    };

    static Tangents AtJoin(PathPoint left, PathPoint point, PathPoint right);
    static Segment Subdivide(PathPoint from, PathPoint to, float start_slope, float end_slope);

public:
    // Accept an indexed sequence (including a lazy view). Points must have strictly
    // increasing x. A path with fewer than two points has no stroke.
    template<typename Points, typename Emit>
    static void Trace(const Points& points, Emit emit) {
        const std::size_t count = points.size();
        if(count < 2)
            return;

        PathPoint from = points[0];
        PathPoint to = points[1];
        float start_slope = to.y - from.y;
        for(std::size_t i = 1; i < count; ++i) {
            const PathPoint next = i + 1 < count ? points[i + 1] : to;
            const auto slopes = i + 1 < count ? AtJoin(from, to, next) : Tangents{ to.y - from.y, 0.F };
            const auto segment = Subdivide(from, to, start_slope, slopes.incoming);
            auto prev = from;
            for(int j = 1; j < segment.steps; ++j) {
                const float t = static_cast<float>(j) / static_cast<float>(segment.steps);
                const PathPoint point{ from.x + segment.dx * t,
                    from.y + ((segment.a * t + segment.b) * t + start_slope) * t };
                emit(prev, point);
                prev = point;
            }
            emit(prev, to);
            from = to;
            to = next;
            start_slope = slopes.outgoing;
        }
    }
};

} // namespace eerie_leap::views::rendering
