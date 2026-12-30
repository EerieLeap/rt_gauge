#pragma once

#include <optional>

#include <lvgl.h>

#include "views/rendering/stroke_mask.h"
#include "views/widgets/indicators/indicator_base.h"

#include "chart_scroll_controller.h"

namespace eerie_leap::views::widgets::indicators {

enum class HorizontalChartIndicatorType : uint8_t {
    None = 0,
    Bar,
    Line,
};

// A chart of the last CHART_POINT_COUNT values. With IS_SMOOTHED its viewport
// reveals the moving history according to elapsed time, not sample arrivals.
class HorizontalChartIndicator : public IndicatorBase {
private:
    static constexpr int32_t MAX_POINT_COUNT = 1000;

    int32_t point_count_{};
    HorizontalChartIndicatorType chart_type_{};
    lv_obj_t* viewport_{};
    lv_obj_t* lv_chart_{};

    rendering::StrokeMask line_mask_;
    bool line_dirty_ = true;

    ChartScrollController scroll_;
    float step_px_ = 0;
    int32_t extra_px_ = 0;
    int32_t translate_px_ = 0;
    // When the value was received, so a replay on resume or the first render is stamped with the event's time, not
    // its own: the next scroll then spans the real gap between events, not the gap to the replay.
    std::optional<uint32_t> received_ms_;

    int32_t PointCount() const;
    void UpdateIndicator(float value) override;
    lv_obj_t* Create(lv_obj_t* parent, HorizontalChartIndicatorType type);
    void UpdateGeometry();
    bool BuildLineMask(lv_chart_series_t* series);
    void SetTranslate(int32_t pixels);
    void CompleteScroll();
    void EnsureScrollClock();

    static void ScrollCallback(void* obj, int32_t tick);
    static void ViewportCallback(lv_event_t* event);
    static void DrawLine(lv_event_t* event);

    int DoRender() override;
    int ApplyTheme(const ITheme& theme) override;

public:
    explicit HorizontalChartIndicator(uint32_t id, std::shared_ptr<Frame> parent, WidgetContext context);
    ~HorizontalChartIndicator() override;
    HorizontalChartIndicator(const HorizontalChartIndicator&) = delete;
    HorizontalChartIndicator& operator=(const HorizontalChartIndicator&) = delete;
    HorizontalChartIndicator(HorizontalChartIndicator&&) = delete;
    HorizontalChartIndicator& operator=(HorizontalChartIndicator&&) = delete;

    WidgetType GetType() const override {
        return WidgetType::IndicatorHorizontalChart;
    }

    // A chart appends one sample per call. IndicatorBase::Update()'s eased interpolation is meant for needles and
    // readouts: it would insert many interpolated samples per real one and distort the timebase.
    void Update(float value) override;

protected:
    void RegisterProperties(WidgetPropertyStore& store) const override;
    void OnPropertyChanged(WidgetPropertyType type, const ConfigValue& value) override;
    void OnProcessingSuspended() override;
    void OnPropertyReceived(WidgetPropertyType type) override;
};

} // namespace eerie_leap::views::widgets::indicators
