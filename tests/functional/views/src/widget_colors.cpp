#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <zephyr/ztest.h>

#include "domain/sensor_domain/event_bus/sensor_events_channel.h"
#include "domain/ui_domain/models/animation.h"
#include "event_bus/event_channels.h"
#include "subsys/assets/asset_kind.h"
#include "subsys/event_bus/event_channel_id.h"
#include "views/themes/dark_bw_theme.h"
#include "views/themes/dark_theme.h"
#include "views/themes/default_theme.h"
#include "views/utilities/image_cache.h"
#include "views/widgets/basic/icon_widget/icon_widget.h"
#include "views/widgets/basic/icons/icon_factory.h"
#include "views/widgets/indicators/horizontal_chart_indicator/horizontal_chart_indicator.h"
#include "views/widgets/widget_base.h"
#include "views/widgets/widget_factory.h"

#include "views_test_support.h"

using namespace eerie_leap::domain::ui_domain::models;
using namespace eerie_leap::domain::sensor_domain::event_bus;
using namespace eerie_leap::views::widgets;
using namespace eerie_leap::views::themes;
using eerie_leap::subsys::assets::AssetKind;
using eerie_leap::subsys::event_bus::EventChannelId;
using eerie_leap::subsys::event_bus::EventData;
using eerie_leap::views::utilitites::Frame;

namespace {

constexpr auto PRIMARY = WidgetPropertyType::COLOR_PRIMARY_ACTIVE;
constexpr auto PRIMARY_INACTIVE = WidgetPropertyType::COLOR_PRIMARY_INACTIVE;
constexpr auto SECONDARY = WidgetPropertyType::COLOR_SECONDARY_ACTIVE;
constexpr auto SECONDARY_INACTIVE = WidgetPropertyType::COLOR_SECONDARY_INACTIVE;
constexpr auto TERTIARY = WidgetPropertyType::COLOR_TERTIARY_ACTIVE;
constexpr auto TERTIARY_INACTIVE = WidgetPropertyType::COLOR_TERTIARY_INACTIVE;

class TranslucentTheme : public DefaultTheme {
public:
    LvglColor GetPrimaryColor() const override {
        return LvglColor(0x123456, 128);
    }
    LvglColor GetSecondaryColor() const override {
        return LvglColor(0x345678, 96);
    }
    LvglColor GetSurfaceColor() const override {
        return LvglColor(0x56789A, 64);
    }
    LvglColor GetAccentColor() const override {
        return LvglColor(0x789ABC, 32);
    }
};

std::shared_ptr<WidgetConfiguration> Configuration(WidgetType type, IconType icon = IconType::Oval) {
    auto configuration = std::make_shared<WidgetConfiguration>(std::allocator_arg, std::pmr::get_default_resource());
    configuration->id = 1;
    configuration->type = type;
    if(type == WidgetType::BasicIcon || type == WidgetType::BasicArcIcon)
        configuration->properties[WidgetPropertyType::ICON_TYPE] = static_cast<int>(icon);
    for(auto target : { PRIMARY, PRIMARY_INACTIVE, SECONDARY, SECONDARY_INACTIVE, TERTIARY, TERTIARY_INACTIVE,
            WidgetPropertyType::IS_VISIBLE, WidgetPropertyType::IS_ACTIVE, WidgetPropertyType::OPACITY,
            WidgetPropertyType::VALUE }) {
        configuration->bindings.push_back(
            PropertyBinding{ .target = target,
                .event = { .channel = EventChannelId::Sensors,
                    .event_type = std::to_underlying(SensorEventType::DataUpdated),
                    .payload_key = std::to_underlying(SensorPayloadType::Value),
                    .selector_key = std::to_underlying(SensorPayloadType::SensorId),
                    .selector_value = static_cast<int>(target) } }
        );
    }
    return configuration;
}

std::unique_ptr<IWidget> Render(std::shared_ptr<WidgetConfiguration> configuration) {
    auto root = std::make_shared<Frame>(Frame::CreateWrapped().SetWidth(100, false).SetHeight(100, false).Build());
    auto widget = WidgetFactory::GetInstance().CreateWidget(std::move(configuration), root, WidgetContext{});
    zassert_equal(widget->Render(), 0);
    widget->OnActivated();
    return widget;
}

lv_obj_t* Inner(const IWidget& widget) {
    return lv_obj_get_child(views_test::WidgetContent(widget), 0);
}

void Publish(WidgetPropertyType type, const EventData& value) {
    SensorEventsChannel::GetInstance().Publish(
        { .source_id = 0,
            .type = SensorEventType::DataUpdated,
            .payload = {
                { SensorPayloadType::SensorId, static_cast<int>(type) }, { SensorPayloadType::Value, value } } }
    );
}

void Color(WidgetPropertyType type, const char* value) {
    Publish(type, std::string(value));
}

void CheckColor(lv_color_t actual, LvglColor expected) {
    zassert_equal(lv_color_to_u32(actual), lv_color_to_u32(expected.ToLvColor()));
}

void CheckBackground(lv_obj_t* object, lv_part_t part, LvglColor expected) {
    CheckColor(lv_obj_get_style_bg_color(object, part), expected);
    zassert_equal(lv_obj_get_style_bg_opa(object, part), expected.ToLvOpa());
}

void CheckShape(lv_obj_t* object, LvglColor expected) {
    CheckColor(lv_obj_get_style_image_recolor(object, LV_PART_MAIN), expected);
    zassert_equal(lv_obj_get_style_opa(object, LV_PART_MAIN), expected.ToLvOpa());
}

void CheckText(lv_obj_t* object, LvglColor expected) {
    CheckColor(lv_obj_get_style_text_color(object, LV_PART_MAIN), expected);
    zassert_equal(lv_obj_get_style_text_opa(object, LV_PART_MAIN), expected.ToLvOpa());
}

void CheckArc(lv_obj_t* object, lv_part_t part, LvglColor expected) {
    CheckColor(lv_obj_get_style_arc_color(object, part), expected);
    zassert_equal(lv_obj_get_style_arc_opa(object, part), expected.ToLvOpa());
}

void GallerySnapshot(lv_obj_t* root, const char* name, bool visible = true) {
    lv_obj_update_layout(root);
    std::unique_ptr<lv_draw_buf_t, decltype(&lv_draw_buf_destroy)> snapshot(
        lv_snapshot_take(root, LV_COLOR_FORMAT_ARGB8888), lv_draw_buf_destroy
    );
    zassert_not_null(snapshot);
    zassert_equal(snapshot->header.w, 96);
    zassert_equal(snapshot->header.h, 72);
    const auto* background = views_test::PixelRow(*snapshot, 0);
    size_t changed = 0;
    for(uint32_t row = 0; row < snapshot->header.h; ++row) {
        const auto* pixels = views_test::PixelRow(*snapshot, row);
        for(uint32_t column = 0; column < snapshot->header.w; ++column) {
            if(pixels[column].red != background->red
                || pixels[column].green != background->green
                || pixels[column].blue != background->blue)
                ++changed;
        }
    }
    zassert_equal(changed > 0, visible, "%s visibility", name);
#ifdef CONFIG_ARCH_POSIX
    // NOLINTNEXTLINE(concurrency-mt-unsafe): the tests run on one thread and nothing sets the environment.
    const char* directory = std::getenv("WIDGET_COLOR_PREVIEW_DIR");
    if(directory == nullptr)
        return;
    char path[512];
    const int length = std::snprintf(path, sizeof(path), "%s/%s.ppm", directory, name);
    zassert_true(length > 0 && static_cast<size_t>(length) < sizeof(path));
    auto* file = std::fopen(path, "wb");
    zassert_not_null(file, "%s", path);
    // NOLINTNEXTLINE(modernize-use-std-print): the host toolchain's libstdc++ has no <print>.
    std::fprintf(file, "P6\n%u %u\n255\n", snapshot->header.w, snapshot->header.h);
    for(uint32_t row = 0; row < snapshot->header.h; ++row) {
        const auto* pixels = views_test::PixelRow(*snapshot, row);
        for(uint32_t column = 0; column < snapshot->header.w; ++column) {
            const uint8_t rgb[]{ pixels[column].red, pixels[column].green, pixels[column].blue };
            zassert_equal(std::fwrite(rgb, 1, sizeof(rgb), file), sizeof(rgb));
        }
    }
    zassert_equal(std::fclose(file), 0);
#endif
}

void* Setup() {
    views_test::EnsureTestDisplay();
    eerie_leap::event_bus::InitializeEventChannels();
    return nullptr;
}

void Before(void*) {
    ThemeManager::GetInstance().SetTheme(std::make_shared<TranslucentTheme>());
}

void Clean(void* fixture) {
    ThemeManager::GetInstance().SetTheme(std::make_shared<DefaultTheme>());
    views_test::CleanTestDisplay(fixture);
}

} // namespace

ZTEST_SUITE(widget_colors, NULL, Setup, Before, Clean, NULL);

ZTEST(widget_colors, test_animation_simulator_gallery) {
    eerie_leap::domain::ui_domain::ScopedLvglLock lock;
    ThemeManager::GetInstance().SetTheme(std::make_shared<DefaultTheme>());
    const auto baseline = lv_anim_count_running();
    const std::array types{ WidgetType::BasicIcon, WidgetType::BasicIcon, WidgetType::IndicatorDial,
        WidgetType::ControlButton };
    const char* names[][3]{ { "animation_oval_full", "animation_oval_half", "animation_oval_zero" },
        { "animation_label_0", "animation_label_45", "animation_label_90" },
        { "animation_dial_0", "animation_dial_45", "animation_dial_90" },
        { "animation_button_0", "animation_button_45", "animation_button_90" } };
    for(size_t index = 0; index < types.size(); ++index) {
        auto root = std::make_shared<Frame>(Frame::CreateWrapped().SetWidth(96, true).SetHeight(72, true).Build());
        lv_obj_set_style_bg_color(root->GetObject(), lv_color_hex(0x202428), 0);
        lv_obj_set_style_bg_opa(root->GetObject(), LV_OPA_COVER, 0);
        auto configuration = Configuration(types[index], index == 0 ? IconType::Oval : IconType::Label);
        if(index == 0) {
            configuration->properties[WidgetPropertyType::WIDTH_PX] = 16;
            configuration->properties[WidgetPropertyType::HEIGHT_PX] = 16;
        }
        configuration->bindings.clear();
        configuration->properties[WidgetPropertyType::LABEL] = std::pmr::string(index == 3 ? "LOG" : "RPM");
        configuration->properties[WidgetPropertyType::IS_SMOOTHED] = false;
        configuration->properties[WidgetPropertyType::ANIMATION_TYPE] = static_cast<int>(
            index == 0 ? Animation::Type::Blinking : Animation::Type::Rotation
        );
        configuration->properties[WidgetPropertyType::IS_ANIMATION_ACTIVE] = true;
        configuration->properties[WidgetPropertyType::ANIMATION_DURATION_MS] = 1000;
        WidgetContext context;
        std::shared_ptr<WidgetConfiguration> needle;
        if(index == 2) {
            auto store = views_test::MakeAssetStore("animation-gallery");
            zassert_true(
                store->Save("needle.lvimg", views_test::ImageFileBytes(views_test::ALPHA_IMAGE_FORMAT, 8, 28))
            );
            context.assets_manager = views_test::MakeAssetsManager(AssetKind::IMAGES, std::move(store));
            context.image_cache = std::make_shared<ImageCache>(context.assets_manager);
            needle = views_test::NeedleConfiguration(2, IconType::Image);
            needle->properties[WidgetPropertyType::FILE_PATH] = std::pmr::string("needle.lvimg");
            configuration->properties[WidgetPropertyType::START_ANGLE] = 180;
            configuration->properties[WidgetPropertyType::END_ANGLE] = 450;
            configuration->properties[WidgetPropertyType::VALUE] = 25;
        }
        std::unique_ptr<IWidget> widget;
        if(needle != nullptr) {
            widget = WidgetFactory::GetInstance().CreateWidget(configuration->type, configuration->id, root, context);
            views_test::InjectChildren(*widget, *configuration, { needle }, context);
            widget->Configure(configuration);
        } else {
            widget = WidgetFactory::GetInstance().CreateWidget(configuration, root, context);
        }
        widget->SetSizePx({ static_cast<uint32_t>(index == 2 ? 48 : 64), static_cast<uint32_t>(index == 2 ? 48 : 24) });
        widget->SetPositionPx({ index == 2 ? 24 : 16, index == 2 ? 12 : 24 });
        zassert_equal(widget->Render(), 0);
        widget->OnActivated();
        zassert_equal(lv_anim_count_running(), baseline + 1);
        auto* content = views_test::WidgetContent(*widget);
        for(int phase = 0; phase < 3; ++phase) {
            if(phase != 0) {
                lv_tick_inc(index == 0 ? 250 : 125);
                lv_anim_refr_now();
            }
            if(index == 0)
                zassert_within(
                    lv_obj_get_style_opa_layered(content, LV_PART_MAIN),
                    phase == 0       ? 255
                        : phase == 1 ? 128
                                     : 0,
                    2
                );
            else
                zassert_equal(lv_obj_get_style_transform_rotation(content, LV_PART_MAIN), phase * 450);
            GallerySnapshot(root->GetObject(), names[index][phase], index != 0 || phase != 2);
            zassert_true(dynamic_cast<WidgetBase*>(widget.get())->IsProcessingEligible());
        }
        widget.reset();
        zassert_equal(lv_anim_count_running(), baseline);
    }
}

ZTEST(widget_colors, test_simulator_gallery) {
    auto root = std::make_shared<Frame>(Frame::CreateWrapped().SetWidth(96, true).SetHeight(72, true).Build());
    auto parent = std::make_shared<Frame>(
        Frame::CreateWrapped(root->GetObject()).SetWidth(72, true).SetHeight(32, true).Build()
    );
    lv_obj_center(parent->GetObject());
    lv_obj_set_style_bg_color(root->GetObject(), lv_color_hex(0x202428), 0);
    lv_obj_set_style_bg_opa(root->GetObject(), LV_OPA_COVER, 0);
    auto render = [&](const std::shared_ptr<WidgetConfiguration>& configuration) {
        configuration->properties[WidgetPropertyType::IS_SMOOTHED] = false;
        auto widget = WidgetFactory::GetInstance().CreateWidget(configuration, parent, WidgetContext{});
        zassert_equal(widget->Render(), 0);
        widget->OnActivated();
        lv_obj_update_layout(root->GetObject());
        return widget;
    };

    const std::array<std::shared_ptr<ITheme>, 4> themes{ std::make_shared<DefaultTheme>(),
        std::make_shared<DarkTheme>(), std::make_shared<DarkBWTheme>(), std::make_shared<TranslucentTheme>() };
    const char* theme_names[]{ "01_default", "02_dark", "03_monochrome", "04_theme_alpha" };
    auto configuration = Configuration(WidgetType::IndicatorBar);
    configuration->bindings.clear();
    configuration->properties[WidgetPropertyType::VALUE] = 70;
    {
        auto widget = render(configuration);
        for(size_t index = 0; index < themes.size(); ++index) {
            ThemeManager::GetInstance().SetTheme(themes[index]);
            CheckBackground(Inner(*widget), LV_PART_INDICATOR, themes[index]->GetSecondaryColor());
            GallerySnapshot(root->GetObject(), theme_names[index]);
        }
        configuration->properties[PRIMARY] = std::pmr::string("#33CC9980");
        configuration->properties[SECONDARY] = std::pmr::string("#6688AA40");
        widget->Configure(configuration);
        CheckBackground(Inner(*widget), LV_PART_INDICATOR, LvglColor(0x33CC99, 128));
        GallerySnapshot(root->GetObject(), "05_explicit_rgba");
        configuration->properties[WidgetPropertyType::OPACITY] = 128;
        widget->Configure(configuration);
        zassert_equal(lv_obj_get_style_opa_layered(widget->GetContainer()->GetObject(), LV_PART_MAIN), 128);
        GallerySnapshot(root->GetObject(), "06_widget_fade");
    }

    ThemeManager::GetInstance().SetTheme(std::make_shared<DefaultTheme>());
    for(auto type : { WidgetType::ControlButton, WidgetType::ControlSlider, WidgetType::ControlToggle }) {
        configuration = Configuration(type);
        configuration->bindings.clear();
        configuration->properties[WidgetPropertyType::LABEL] = std::pmr::string("LOG");
        configuration->properties[PRIMARY] = std::pmr::string("#33CC99FF");
        configuration->properties[PRIMARY_INACTIVE] = std::pmr::string("#6688AA80");
        configuration->properties[SECONDARY] = std::pmr::string("#FFFFFFFF");
        configuration->properties[SECONDARY_INACTIVE] = std::pmr::string("#DDEEFFC0");
        if(type == WidgetType::ControlSlider) {
            configuration->properties[SECONDARY] = std::pmr::string("#6688AA80");
            configuration->properties[SECONDARY_INACTIVE] = std::pmr::string("#6688AA40");
            configuration->properties[TERTIARY] = std::pmr::string("#FFFFFFFF");
            configuration->properties[TERTIARY_INACTIVE] = std::pmr::string("#DDEEFFC0");
            configuration->properties[WidgetPropertyType::MIN_VALUE] = 0;
            configuration->properties[WidgetPropertyType::MAX_VALUE] = 100;
            configuration->properties[WidgetPropertyType::STEP] = 1;
            configuration->properties[WidgetPropertyType::VALUE] = 65;
        }
        auto widget = render(configuration);
        auto* object = Inner(*widget);
        const bool toggle = type == WidgetType::ControlToggle;
        const bool button = type == WidgetType::ControlButton;
        if(type == WidgetType::ControlSlider)
            zassert_equal(lv_slider_get_value(object), 65);
        const char* idle_name = "09_slider_idle";
        if(button)
            idle_name = "07_button_idle";
        else if(toggle)
            idle_name = "11_toggle_off";
        GallerySnapshot(root->GetObject(), idle_name);
        if(toggle) {
            configuration->properties[WidgetPropertyType::VALUE] = true;
            widget->Configure(configuration);
            zassert_true(lv_obj_has_state(object, LV_STATE_CHECKED));
        } else {
            lv_obj_add_state(object, LV_STATE_PRESSED);
            lv_obj_send_event(object, LV_EVENT_PRESSED, nullptr);
            zassert_true(lv_obj_has_state(object, LV_STATE_PRESSED));
        }
        lv_tick_inc(500);
        lv_anim_refr_now();
        if(type == WidgetType::ControlSlider)
            zassert_equal(lv_slider_get_value(object), 65);
        const char* pressed_name = "10_slider_pressed";
        if(button)
            pressed_name = "08_button_pressed";
        else if(toggle)
            pressed_name = "12_toggle_on";
        GallerySnapshot(root->GetObject(), pressed_name);
    }

    configuration = Configuration(WidgetType::IndicatorBar);
    std::erase_if(configuration->bindings, [](const auto& binding) {
        return binding.target != WidgetPropertyType::VALUE
            && binding.target != WidgetPropertyType::IS_VISIBLE
            && binding.target != WidgetPropertyType::IS_ACTIVE
            && binding.target != WidgetPropertyType::OPACITY;
    });
    configuration->properties[PRIMARY] = std::pmr::string("#33CC99FF");
    configuration->properties[SECONDARY] = std::pmr::string("#6688AA40");
    auto widget = render(configuration);
    auto* bar = Inner(*widget);
    Publish(WidgetPropertyType::VALUE, 25);
    zassert_equal(lv_bar_get_value(bar), views_test::OnLvglScale(25));
    GallerySnapshot(root->GetObject(), "13_initial_25");
    Publish(WidgetPropertyType::IS_VISIBLE, false);
    Publish(WidgetPropertyType::VALUE, 50);
    Publish(WidgetPropertyType::VALUE, 80);
    zassert_equal(lv_bar_get_value(bar), views_test::OnLvglScale(25));
    GallerySnapshot(root->GetObject(), "14_hidden_80", false);
    Publish(WidgetPropertyType::IS_VISIBLE, true);
    zassert_equal(lv_bar_get_value(bar), views_test::OnLvglScale(80));
    GallerySnapshot(root->GetObject(), "15_revealed_80");
    Publish(WidgetPropertyType::OPACITY, 0);
    Publish(WidgetPropertyType::VALUE, 60);
    zassert_equal(lv_bar_get_value(bar), views_test::OnLvglScale(80));
    GallerySnapshot(root->GetObject(), "16_transparent_60", false);
    Publish(WidgetPropertyType::OPACITY, 255);
    zassert_equal(lv_bar_get_value(bar), views_test::OnLvglScale(60));
    GallerySnapshot(root->GetObject(), "17_restored_60");
    Publish(WidgetPropertyType::IS_ACTIVE, false);
    Publish(WidgetPropertyType::VALUE, 95);
    Publish(WidgetPropertyType::IS_ACTIVE, true);
    zassert_equal(lv_bar_get_value(bar), views_test::OnLvglScale(60));
    GallerySnapshot(root->GetObject(), "18_rejected_95");
}

ZTEST(widget_colors, test_whole_widget_opacity_survives_render_theme_and_configuration_replay) {
    for(auto type : { WidgetType::BasicIcon, WidgetType::BasicArcIcon, WidgetType::IndicatorDigital,
            WidgetType::IndicatorSetting, WidgetType::IndicatorHorizontalChart, WidgetType::IndicatorArcFill,
            WidgetType::IndicatorBar, WidgetType::IndicatorSegmentArc, WidgetType::ControlButton,
            WidgetType::ControlSlider, WidgetType::ControlToggle }) {
        auto configuration = Configuration(type);
        configuration->bindings.clear();
        configuration->properties[WidgetPropertyType::OPACITY] = 128;
        auto widget = Render(configuration);
        auto* outer = widget->GetContainer()->GetObject();
        auto* top = lv_obj_get_child(views_test::WidgetContent(*widget), 0);
        // A chart's own styles are on the chart in its viewport.
        auto* inner = type == WidgetType::IndicatorHorizontalChart ? lv_obj_get_child(top, 0) : top;
        zassert_equal(lv_obj_get_style_opa_layered(outer, LV_PART_MAIN), 128);
        zassert_equal(
            lv_obj_get_style_opa_layered(inner, LV_PART_MAIN),
            type == WidgetType::IndicatorHorizontalChart
                ? ThemeManager::GetInstance().GetCurrentTheme().GetPrimaryColor().ToLvOpa()
                : LV_OPA_COVER
        );
        ThemeManager::GetInstance().SetTheme(std::make_shared<DefaultTheme>());
        widget->OnDeactivated();
        widget->OnActivated();
        zassert_equal(lv_obj_get_style_opa_layered(outer, LV_PART_MAIN), 128);
        zassert_equal(lv_obj_get_child(views_test::WidgetContent(*widget), 0), top);
        configuration->properties[WidgetPropertyType::OPACITY] = 0;
        widget->Configure(configuration);
        zassert_equal(lv_obj_get_style_opa_layered(outer, LV_PART_MAIN), 0);
        configuration->properties.erase(WidgetPropertyType::OPACITY);
        widget->Configure(configuration);
        zassert_equal(lv_obj_get_style_opa_layered(outer, LV_PART_MAIN), LV_OPA_COVER);
    }
}

ZTEST(widget_colors, test_opacity_binding_restores_retained_colors_after_all_gates_open) {
    auto configuration = Configuration(WidgetType::BasicIcon);
    configuration->properties[PRIMARY] = std::pmr::string("#12345660");
    auto widget = Render(configuration);
    auto* outer = widget->GetContainer()->GetObject();
    auto* inner = Inner(*widget);
    Publish(WidgetPropertyType::OPACITY, 0);
    Color(PRIMARY, "#ABCDEF80");
    Color(PRIMARY, "#FEDCBA40");
    CheckShape(inner, LvglColor(0x123456, 96));
    zassert_equal(lv_obj_get_style_opa_layered(outer, LV_PART_MAIN), 0);
    Publish(WidgetPropertyType::IS_VISIBLE, false);
    Publish(WidgetPropertyType::IS_ACTIVE, false);
    widget->OnDeactivated();
    Publish(WidgetPropertyType::OPACITY, 128);
    zassert_equal(lv_obj_get_style_opa_layered(outer, LV_PART_MAIN), 128);
    Publish(WidgetPropertyType::IS_VISIBLE, true);
    Publish(WidgetPropertyType::IS_ACTIVE, true);
    CheckShape(inner, LvglColor(0x123456, 96));
    widget->OnActivated();
    CheckShape(inner, LvglColor(0xFEDCBA, 64));
    zassert_equal(lv_obj_get_style_opa_layered(outer, LV_PART_MAIN), 128);
    for(const EventData& invalid : { EventData{ -1 }, EventData{ 256 }, EventData{ 128.5F }, EventData{ true } }) {
        Publish(WidgetPropertyType::OPACITY, invalid);
        zassert_equal(lv_obj_get_style_opa_layered(outer, LV_PART_MAIN), 128);
    }
    Publish(WidgetPropertyType::OPACITY, uint32_t{ 255 });
    zassert_equal(lv_obj_get_style_opa_layered(outer, LV_PART_MAIN), LV_OPA_COVER);
}

ZTEST(widget_colors, test_value_animation_and_theme_changes_preserve_whole_widget_opacity) {
    auto configuration = Configuration(WidgetType::IndicatorBar);
    configuration->properties[WidgetPropertyType::OPACITY] = 128;
    configuration->properties[WidgetPropertyType::IS_SMOOTHED] = true;
    auto widget = Render(configuration);
    auto* outer = widget->GetContainer()->GetObject();
    auto* indicator = dynamic_cast<WidgetBase*>(widget.get());
    Publish(WidgetPropertyType::VALUE, 0.0F);
    Publish(WidgetPropertyType::VALUE, 100.0F);
    zassert_not_null(lv_anim_get(indicator, nullptr));
    lv_tick_inc(100);
    lv_anim_refr_now();
    ThemeManager::GetInstance().SetTheme(std::make_shared<DefaultTheme>());
    zassert_equal(lv_obj_get_style_opa_layered(outer, LV_PART_MAIN), 128);
    Publish(WidgetPropertyType::OPACITY, 0);
    zassert_is_null(lv_anim_get(indicator, nullptr));
    Publish(WidgetPropertyType::VALUE, 75.0F);
    ThemeManager::GetInstance().SetTheme(std::make_shared<TranslucentTheme>());
    lv_tick_inc(100);
    lv_anim_refr_now();
    zassert_equal(lv_obj_get_style_opa_layered(outer, LV_PART_MAIN), 0);
    Publish(WidgetPropertyType::OPACITY, 128);

    // The easing the pause cut short is not resumed: the value that arrived meanwhile is shown at once.
    zassert_is_null(lv_anim_get(indicator, nullptr));
    zassert_equal(lv_bar_get_value(Inner(*widget)), views_test::OnLvglScale(75));
    lv_tick_inc(5000);
    lv_anim_refr_now();
    zassert_equal(lv_bar_get_value(Inner(*widget)), views_test::OnLvglScale(75));
    zassert_equal(lv_obj_get_style_opa_layered(outer, LV_PART_MAIN), 128);
}

ZTEST(widget_colors, test_text_colors_follow_theme_only_when_unset) {
    for(auto type : { WidgetType::IndicatorDigital, WidgetType::IndicatorSetting }) {
        auto configuration = Configuration(type);
        auto widget = Render(configuration);
        auto* label = Inner(*widget);
        const std::array<std::shared_ptr<ITheme>, 4> themes{ std::make_shared<DefaultTheme>(),
            std::make_shared<DarkTheme>(), std::make_shared<DarkBWTheme>(), std::make_shared<TranslucentTheme>() };
        for(const auto& theme : themes) {
            ThemeManager::GetInstance().SetTheme(theme);
            CheckText(label, theme->GetPrimaryColor());
            Color(PRIMARY, "#fedcba80");
            CheckText(label, LvglColor(0xFEDCBA, 128));
            ThemeManager::GetInstance().SetTheme(std::make_shared<DefaultTheme>());
            CheckText(label, LvglColor(0xFEDCBA, 128));
            Color(PRIMARY, "");
            ThemeManager::GetInstance().SetTheme(theme);
            CheckText(label, theme->GetPrimaryColor());
        }
        zassert_equal(Inner(*widget), label);
        zassert_false(configuration->properties.contains(PRIMARY));
    }
}

ZTEST(widget_colors, test_fill_and_track_resolve_independently_and_reset) {
    for(auto type : { WidgetType::IndicatorBar, WidgetType::IndicatorArcFill }) {
        auto widget = Render(Configuration(type));
        auto* object = Inner(*widget);
        auto check = type == WidgetType::IndicatorBar ? CheckBackground : CheckArc;
        const auto& theme = ThemeManager::GetInstance().GetCurrentTheme();
        check(object, LV_PART_INDICATOR, theme.GetSecondaryColor());
        check(object, LV_PART_MAIN, LvglColor(0, 0));
        Color(PRIMARY, "#ff220080");
        Color(SECONDARY, "#0033ff40");
        check(object, LV_PART_INDICATOR, LvglColor(0xFF2200, 128));
        check(object, LV_PART_MAIN, LvglColor(0x0033FF, 64));
        Color(SECONDARY, "");
        check(object, LV_PART_MAIN, LvglColor(0, 0));
        check(object, LV_PART_INDICATOR, LvglColor(0xFF2200, 128));
        Color(PRIMARY, "");
        check(object, LV_PART_INDICATOR, theme.GetSecondaryColor());
        zassert_equal(Inner(*widget), object);
    }
}

ZTEST(widget_colors, test_slider_palettes_do_not_inherit_other_states_or_roles) {
    auto widget = Render(Configuration(WidgetType::ControlSlider));
    auto* slider = Inner(*widget);
    const auto& theme = ThemeManager::GetInstance().GetCurrentTheme();
    Color(PRIMARY_INACTIVE, "#ff000080");
    Color(SECONDARY, "#00ff0040");
    Color(TERTIARY_INACTIVE, "#0000ff20");
    CheckBackground(slider, LV_PART_INDICATOR, LvglColor(0xFF0000, 128));
    CheckBackground(slider, LV_PART_MAIN, theme.GetSurfaceColor());
    CheckBackground(slider, LV_PART_KNOB, LvglColor(0x0000FF, 32));
    lv_obj_add_state(slider, LV_STATE_PRESSED);
    zassert_equal(lv_obj_get_style_recolor_opa(slider, LV_PART_INDICATOR), LV_OPA_TRANSP);
    CheckBackground(slider, LV_PART_INDICATOR, theme.GetPrimaryColor());
    CheckBackground(slider, LV_PART_MAIN, LvglColor(0x00FF00, 64));
    CheckBackground(slider, LV_PART_KNOB, theme.GetAccentColor());
    Color(PRIMARY, "#11223300");
    Color(TERTIARY, "#aabbccff");
    CheckBackground(slider, LV_PART_INDICATOR, LvglColor(0x112233, 0));
    CheckBackground(slider, LV_PART_KNOB, LvglColor(0xAABBCC, 255));
    Color(SECONDARY, "");
    CheckBackground(slider, LV_PART_MAIN, theme.GetSurfaceColor());
    lv_obj_remove_state(slider, LV_STATE_PRESSED);
    CheckBackground(slider, LV_PART_INDICATOR, LvglColor(0xFF0000, 128));
    zassert_equal(lv_slider_get_value(slider), 0);
}

ZTEST(widget_colors, test_toggle_track_and_knob_select_checked_colors) {
    auto widget = Render(Configuration(WidgetType::ControlToggle));
    auto* toggle = Inner(*widget);
    const auto& theme = ThemeManager::GetInstance().GetCurrentTheme();
    Color(PRIMARY_INACTIVE, "#ff000040");
    Color(PRIMARY, "#00ff0080");
    Color(SECONDARY_INACTIVE, "#0000ff20");
    CheckBackground(toggle, LV_PART_MAIN, LvglColor(0xFF0000, 64));
    CheckBackground(toggle, LV_PART_KNOB, LvglColor(0x0000FF, 32));
    Publish(WidgetPropertyType::VALUE, true);
    zassert_true(lv_obj_has_state(toggle, LV_STATE_CHECKED));
    CheckBackground(toggle, LV_PART_MAIN, LvglColor(0xFF0000, 64));
    CheckBackground(toggle, LV_PART_INDICATOR, LvglColor(0x00FF00, 128));
    CheckBackground(toggle, LV_PART_KNOB, theme.GetAccentColor());
    Color(SECONDARY, "#112233ff");
    CheckBackground(toggle, LV_PART_KNOB, LvglColor(0x112233, 255));
    Color(PRIMARY, "");
    CheckBackground(toggle, LV_PART_INDICATOR, theme.GetPrimaryColor());
    Publish(WidgetPropertyType::VALUE, false);
    CheckBackground(toggle, LV_PART_KNOB, LvglColor(0x0000FF, 32));
    zassert_equal(lv_obj_get_style_bg_opa(toggle, LV_PART_INDICATOR), LV_OPA_TRANSP);
}

ZTEST(widget_colors, test_button_label_tracks_press_release_and_cancel) {
    auto configuration = Configuration(WidgetType::ControlButton);
    configuration->properties[WidgetPropertyType::LABEL] = std::pmr::string("Color");
    auto widget = Render(configuration);
    auto* button = Inner(*widget);
    auto* label = lv_obj_get_child(button, 0);
    const auto& theme = ThemeManager::GetInstance().GetCurrentTheme();
    Color(PRIMARY_INACTIVE, "#ff000040");
    Color(SECONDARY_INACTIVE, "#00ff0080");
    CheckBackground(button, LV_PART_MAIN, LvglColor(0xFF0000, 64));
    CheckText(label, LvglColor(0x00FF00, 128));
    for(auto release : { LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST }) {
        lv_obj_add_state(button, LV_STATE_PRESSED);
        lv_obj_send_event(button, LV_EVENT_PRESSED, nullptr);
        zassert_true(lv_obj_has_state(label, LV_STATE_PRESSED));
        zassert_equal(lv_obj_get_style_recolor_opa(button, LV_PART_MAIN), LV_OPA_TRANSP);
        CheckBackground(button, LV_PART_MAIN, theme.GetAccentColor());
        CheckText(label, theme.GetPrimaryColor());
        Color(PRIMARY, "#aabbccff");
        Color(SECONDARY, "#11223300");
        CheckBackground(button, LV_PART_MAIN, LvglColor(0xAABBCC, 255));
        CheckText(label, LvglColor(0x112233, 0));
        Color(PRIMARY, "");
        Color(SECONDARY, "");
        CheckText(label, theme.GetPrimaryColor());
        lv_obj_remove_state(button, LV_STATE_PRESSED);
        lv_obj_send_event(button, release, nullptr);
        zassert_false(lv_obj_has_state(label, LV_STATE_PRESSED));
        CheckText(label, LvglColor(0x00FF00, 128));
    }
    lv_obj_add_state(button, LV_STATE_PRESSED);
    lv_obj_send_event(button, LV_EVENT_PRESSED, nullptr);
    Publish(WidgetPropertyType::IS_ACTIVE, false);
    zassert_false(lv_obj_has_state(label, LV_STATE_PRESSED));
}

ZTEST(widget_colors, test_label_and_shapes_apply_colors_without_rebuilding) {
    for(auto type : { IconType::Label, IconType::Rectangle, IconType::TriangleIsosceles, IconType::TriangleRight,
            IconType::Oval, IconType::Line }) {
        auto configuration = Configuration(WidgetType::BasicIcon, type);
        configuration->properties[WidgetPropertyType::LABEL] = std::pmr::string("Log");
        auto widget = Render(configuration);
        auto* object = Inner(*widget);
        const bool shape = type != IconType::Label;
        const auto* source = shape ? lv_image_get_src(object) : nullptr;
        Color(PRIMARY, "#11223380");
        if(shape) {
            CheckColor(lv_obj_get_style_image_recolor(object, LV_PART_MAIN), LvglColor(0x112233));
            zassert_equal(lv_obj_get_style_opa(object, LV_PART_MAIN), 128);
            zassert_equal(lv_image_get_src(object), source);
        } else {
            CheckText(lv_obj_get_child(object, 0), LvglColor(0x112233, 128));
            zassert_equal(lv_obj_get_style_opa(object, LV_PART_MAIN), LV_OPA_COVER);
        }
        Publish(WidgetPropertyType::IS_ACTIVE, false);
        Color(PRIMARY, "#ffffffff");
        if(!shape)
            CheckText(lv_obj_get_child(object, 0), LvglColor(0x112233, 128));
        zassert_equal(Inner(*widget), object);
    }
}

ZTEST(widget_colors, test_label_icon_is_its_text_alone) {
    auto configuration = Configuration(WidgetType::BasicIcon, IconType::Label);
    configuration->properties[WidgetPropertyType::LABEL] = std::pmr::string("Log");
    // A stored secondary colour is accepted by the validator and ignored by the label.
    configuration->properties[SECONDARY] = std::pmr::string("#aabbcc40");
    auto widget = Render(configuration);
    auto* object = Inner(*widget);
    auto* label = lv_obj_get_child(object, 0);
    const auto& theme = ThemeManager::GetInstance().GetCurrentTheme();

    // No pill: transparent, square and unpadded, the size of its text.
    zassert_equal(lv_obj_get_style_bg_opa(object, LV_PART_MAIN), LV_OPA_TRANSP);
    zassert_equal(lv_obj_get_style_radius(object, LV_PART_MAIN), 0);
    zassert_equal(lv_obj_get_style_pad_left(object, LV_PART_MAIN), 0);
    zassert_equal(lv_obj_get_style_pad_top(object, LV_PART_MAIN), 0);
    lv_obj_update_layout(object);
    zassert_equal(lv_obj_get_width(object), lv_obj_get_width(label));
    zassert_equal(lv_obj_get_height(object), lv_obj_get_height(label));

    // The text takes the primary colour, the theme's primary by default.
    CheckText(label, theme.GetPrimaryColor());
    Color(PRIMARY, "#11223380");
    CheckText(label, LvglColor(0x112233, 128));
    Color(SECONDARY, "#aabbcc40");
    CheckText(label, LvglColor(0x112233, 128));
    zassert_equal(lv_obj_get_style_bg_opa(object, LV_PART_MAIN), LV_OPA_TRANSP);
    Color(PRIMARY, "");
    CheckText(label, theme.GetPrimaryColor());
}

ZTEST(widget_colors, test_direct_icon_configuration_applies_parsed_colors) {
    auto root = std::make_shared<Frame>(Frame::CreateWrapped().SetWidth(100, false).SetHeight(100, false).Build());
    auto properties = std::make_shared<WidgetPropertyStore>();
    auto& factory = eerie_leap::views::widgets::basic::icons::IconFactory::GetInstance();
    factory.RegisterProperties(IconType::Oval, *properties);
    zassert_true(properties->Set(PRIMARY, std::pmr::string("#11223380")));
    auto icon = factory.Create(IconType::Oval, properties, root);
    zassert_equal(icon->Render(), 0);
    CheckShape(icon->GetContainer()->GetObject(), LvglColor(0x112233, 128));
    zassert_true(properties->Set(PRIMARY, std::pmr::string("")));
    icon->Configure(properties);
    icon->ApplyTheme(ThemeManager::GetInstance().GetCurrentTheme());
    CheckShape(icon->GetContainer()->GetObject(), ThemeManager::GetInstance().GetCurrentTheme().GetAccentColor());
}

ZTEST(widget_colors, test_chart_color_changes_preserve_series_and_samples) {
    using eerie_leap::views::widgets::indicators::HorizontalChartIndicatorType;
    for(auto chart_type : { HorizontalChartIndicatorType::Bar, HorizontalChartIndicatorType::Line }) {
        auto configuration = Configuration(WidgetType::IndicatorHorizontalChart);
        configuration->properties[WidgetPropertyType::CHART_TYPE] = static_cast<int>(chart_type);
        auto widget = Render(configuration);
        auto* chart = lv_obj_get_child(Inner(*widget), 0);
        Publish(WidgetPropertyType::VALUE, 40);
        auto* series = lv_chart_get_series_next(chart, nullptr);
        auto* samples = lv_chart_get_y_array(chart, series);
        const auto count = lv_chart_get_point_count(chart);
        const std::vector<int32_t> before(samples, samples + count);
        Color(PRIMARY, "#11223380");
        zassert_equal(lv_obj_get_style_opa_layered(chart, LV_PART_MAIN), 128);
        zassert_equal(lv_obj_get_style_line_opa(chart, LV_PART_ITEMS), LV_OPA_COVER);
        zassert_equal(lv_obj_get_style_bg_opa(chart, LV_PART_ITEMS), LV_OPA_COVER);
        zassert_equal(lv_chart_get_series_next(chart, nullptr), series);
        zassert_true(std::equal(before.begin(), before.end(), samples));
        Color(PRIMARY, "");
        zassert_equal(
            lv_obj_get_style_opa_layered(chart, LV_PART_MAIN),
            ThemeManager::GetInstance().GetCurrentTheme().GetPrimaryColor().ToLvOpa()
        );
        zassert_true(std::equal(before.begin(), before.end(), samples));
    }
}

ZTEST(widget_colors, test_segment_palettes_preserve_displayed_states) {
    auto widget = Render(Configuration(WidgetType::IndicatorSegmentArc));
    auto* container = views_test::WidgetContent(*widget);
    auto* first = lv_obj_get_child(container, 0);
    auto* last = lv_obj_get_child(container, -1);
    Publish(WidgetPropertyType::VALUE, 20);
    Color(PRIMARY, "#11223380");
    Color(PRIMARY_INACTIVE, "#aabbcc40");
    CheckArc(first, LV_PART_INDICATOR, LvglColor(0x112233, 128));
    CheckArc(last, LV_PART_INDICATOR, LvglColor(0xAABBCC, 64));
    ThemeManager::GetInstance().SetTheme(std::make_shared<DarkTheme>());
    CheckArc(first, LV_PART_INDICATOR, LvglColor(0x112233, 128));
    CheckArc(last, LV_PART_INDICATOR, LvglColor(0xAABBCC, 64));
    Publish(WidgetPropertyType::VALUE, 100);
    CheckArc(last, LV_PART_INDICATOR, LvglColor(0x112233, 128));
    Publish(WidgetPropertyType::VALUE, 20);
    Color(PRIMARY_INACTIVE, "");
    CheckArc(last, LV_PART_INDICATOR, LvglColor(0, 0));
    Color(PRIMARY, "");
    CheckArc(first, LV_PART_INDICATOR, ThemeManager::GetInstance().GetCurrentTheme().GetSecondaryColor());
    CheckArc(last, LV_PART_INDICATOR, LvglColor(0, 0));
}

ZTEST(widget_colors, test_hidden_colors_replay_latest_and_inactive_colors_are_rejected) {
    auto configuration = Configuration(WidgetType::BasicIcon);
    configuration->properties[PRIMARY] = std::pmr::string("#112233ff");
    auto widget = Render(configuration);
    auto* oval = Inner(*widget);
    for(auto gate : { WidgetPropertyType::IS_VISIBLE, WidgetPropertyType::OPACITY }) {
        Publish(gate, 0);
        Color(PRIMARY, "#ff000080");
        Color(PRIMARY, "#00ff0040");
        CheckShape(oval, LvglColor(0x112233, 255));
        ThemeManager::GetInstance().SetTheme(std::make_shared<DarkTheme>());
        CheckShape(oval, LvglColor(0x112233, 255));
        Publish(gate, 1);
        CheckShape(oval, LvglColor(0x00FF00, 64));
        Color(PRIMARY, "#112233ff");
    }
    Publish(WidgetPropertyType::IS_ACTIVE, false);
    Color(PRIMARY, "#ffffffff");
    Publish(WidgetPropertyType::IS_ACTIVE, true);
    CheckShape(oval, LvglColor(0x112233, 255));
    widget->Configure(Configuration(WidgetType::BasicIcon));
    CheckShape(oval, ThemeManager::GetInstance().GetCurrentTheme().GetAccentColor());
}
