#include <array>
#include <iterator>
#include <memory>
#include <memory_resource>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <eerie_memory.hpp>
#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include "configuration/cbor/cbor_ui_config/cbor_ui_config_cbor_decode.h"
#include "configuration/cbor/cbor_ui_config/cbor_ui_config_cbor_encode.h"
#include "configuration/cbor/cbor_ui_config/cbor_ui_config_size.h"
#include "configuration/services/cbor_configuration_service.h"
#include "utilities/cbor/cbor_helpers.hpp"

#include "domain/ui_domain/configuration/parsers/ui_configuration_cbor_parser.h"
#include "domain/ui_domain/models/animation.h"
#include "domain/ui_domain/models/icon_type.h"
#include "domain/ui_domain/models/ui_configuration.h"
#include "domain/ui_domain/models/widget_composition.h"
#include "domain/ui_domain/models/widget_direction.h"
#include "domain/ui_domain/models/widget_fill_mode.h"
#include "domain/ui_domain/models/widget_property.h"
#include "domain/ui_domain/models/widget_type.h"

#include "views/widgets/indicators/horizontal_chart_indicator/horizontal_chart_indicator.h"

using namespace eerie_memory;
using namespace eerie_leap::configuration::services;
using namespace eerie_leap::domain::ui_domain::models;
using namespace eerie_leap::domain::ui_domain::configuration;
using namespace eerie_leap::domain::ui_domain::configuration::parsers;
using namespace eerie_leap::views::widgets::indicators;

ZTEST_SUITE(ui_configuration_parser, NULL, NULL, NULL, NULL, NULL);

PmrUniquePtr<UiConfiguration> CreateParserTestUiConfiguration() {
    auto ui_configuration = make_unique_pmr<UiConfiguration>(Mrm::GetDefaultPmr());
    ui_configuration->active_screen_group_id = 3;

    auto screen_configuration = make_shared_pmr<ScreenConfiguration>(Mrm::GetDefaultPmr());
    screen_configuration->id = 8;
    screen_configuration->screen_group_id = 3;
    screen_configuration->type = ScreenType::Gauge;
    screen_configuration->z_index = -2;
    screen_configuration->is_visible = true;
    screen_configuration->is_overlay = true;

    screen_configuration->grid.snap_enabled = true;
    screen_configuration->grid.width = 3;
    screen_configuration->grid.height = 3;
    screen_configuration->grid.spacing_px = 0;

    // First widget
    auto widget1 = make_shared_pmr<WidgetConfiguration>(Mrm::GetDefaultPmr());
    widget1->type = WidgetType::IndicatorArcFill;
    widget1->id = 0;
    widget1->position_grid.x = 0;
    widget1->position_grid.y = 0;
    widget1->size_grid.width = 3;
    widget1->size_grid.height = 3;
    widget1->z_index = -1;
    widget1->properties[WidgetPropertyType::MIN_VALUE] = 0;
    widget1->properties[WidgetPropertyType::MAX_VALUE] = 100;
    widget1->properties[WidgetPropertyType::LABEL] = "sensor_1";

    // Two targets fed by one source, which is the fan-out the binding list exists for.
    PropertyBinding value_binding;
    value_binding.target = WidgetPropertyType::VALUE;
    value_binding.event.channel = EventChannelId::Sensors;
    value_binding.event.event_type = 0;
    value_binding.event.payload_key = 1;
    value_binding.event.selector_key = 0;
    value_binding.event.selector_value = std::pmr::string("sensor_1");
    widget1->bindings.push_back(std::move(value_binding));

    PropertyBinding visibility_binding;
    visibility_binding.target = WidgetPropertyType::IS_VISIBLE;
    visibility_binding.event.channel = EventChannelId::Sensors;
    visibility_binding.event.event_type = 0;
    visibility_binding.event.payload_key = 1;
    visibility_binding.event.selector_key = 0;
    visibility_binding.event.selector_value = std::pmr::string("sensor_1");
    widget1->bindings.push_back(std::move(visibility_binding));

    screen_configuration->AddWidget(std::move(widget1));

    // Second widget
    auto widget2 = make_shared_pmr<WidgetConfiguration>(Mrm::GetDefaultPmr());
    widget2->type = WidgetType::IndicatorDigital;
    widget2->id = 1;
    widget2->position_grid.x = 1;
    widget2->position_grid.y = 1;
    widget2->size_grid.width = 1;
    widget2->size_grid.height = 1;
    widget2->properties[WidgetPropertyType::IS_VISIBLE] = false;
    widget2->properties[WidgetPropertyType::MIN_VALUE] = 0;
    widget2->properties[WidgetPropertyType::MAX_VALUE] = 100;
    widget2->properties[WidgetPropertyType::LABEL] = "sensor_1";

    // Two-way and unconditional: the selector stays unset and the outbound event carries the write.
    PropertyBinding setting_binding;
    setting_binding.target = WidgetPropertyType::VALUE;
    setting_binding.event.channel = EventChannelId::Settings;
    setting_binding.event.event_type = 0;
    setting_binding.event.payload_key = 1;
    setting_binding.direction = PropertyBindingDirection::InOut;
    setting_binding.outbound_event_type = 2;
    widget2->bindings.push_back(std::move(setting_binding));

    screen_configuration->AddWidget(std::move(widget2));

    // Third widget
    auto widget3 = make_shared_pmr<WidgetConfiguration>(Mrm::GetDefaultPmr());
    widget3->type = WidgetType::IndicatorHorizontalChart;
    widget3->id = 2;
    widget3->position_grid.x = 0;
    widget3->position_grid.y = 0;
    widget3->size_grid.width = 3;
    widget3->size_grid.height = 1;
    widget3->z_index = 2;
    widget3->properties[WidgetPropertyType::MIN_VALUE] = 0;
    widget3->properties[WidgetPropertyType::MAX_VALUE] = 100;
    widget3->properties[WidgetPropertyType::LABEL] = "sensor_1";
    widget3->properties[WidgetPropertyType::CHART_POINT_COUNT] = 35;
    widget3->properties[WidgetPropertyType::CHART_TYPE] = static_cast<std::uint16_t>(
        HorizontalChartIndicatorType::Line
    );
    screen_configuration->AddWidget(std::move(widget3));

    ui_configuration->screen_configurations.push_back(std::move(screen_configuration));

    return ui_configuration;
}

void CompareParserUiConfigurations(UiConfiguration& ui_configuration, UiConfiguration& deserialized_ui_configuration) {
    zassert_equal(deserialized_ui_configuration.active_screen_group_id, ui_configuration.active_screen_group_id);

    for(std::size_t i = 0; i < ui_configuration.screen_configurations.size(); i++) {
        zassert_equal(
            deserialized_ui_configuration.screen_configurations[i]->id, ui_configuration.screen_configurations[i]->id
        );
        zassert_equal(
            deserialized_ui_configuration.screen_configurations[i]->screen_group_id,
            ui_configuration.screen_configurations[i]->screen_group_id
        );
        zassert_equal(
            deserialized_ui_configuration.screen_configurations[i]->type,
            ui_configuration.screen_configurations[i]->type
        );
        zassert_equal(
            deserialized_ui_configuration.screen_configurations[i]->z_index,
            ui_configuration.screen_configurations[i]->z_index
        );
        zassert_equal(
            deserialized_ui_configuration.screen_configurations[i]->is_visible,
            ui_configuration.screen_configurations[i]->is_visible
        );
        zassert_equal(
            deserialized_ui_configuration.screen_configurations[i]->is_overlay,
            ui_configuration.screen_configurations[i]->is_overlay
        );
        zassert_equal(
            deserialized_ui_configuration.screen_configurations[i]->grid.snap_enabled,
            ui_configuration.screen_configurations[i]->grid.snap_enabled
        );
        zassert_equal(
            deserialized_ui_configuration.screen_configurations[i]->grid.width,
            ui_configuration.screen_configurations[i]->grid.width
        );
        zassert_equal(
            deserialized_ui_configuration.screen_configurations[i]->grid.height,
            ui_configuration.screen_configurations[i]->grid.height
        );
        zassert_equal(
            deserialized_ui_configuration.screen_configurations[i]->grid.spacing_px,
            ui_configuration.screen_configurations[i]->grid.spacing_px
        );

        for(std::size_t j = 0; j < ui_configuration.screen_configurations[i]->widget_configurations.size(); j++) {
            zassert_equal(
                deserialized_ui_configuration.screen_configurations[i]->widget_configurations[j]->type,
                ui_configuration.screen_configurations[i]->widget_configurations[j]->type
            );
            zassert_equal(
                deserialized_ui_configuration.screen_configurations[i]->widget_configurations[j]->id,
                ui_configuration.screen_configurations[i]->widget_configurations[j]->id
            );
            zassert_equal(
                deserialized_ui_configuration.screen_configurations[i]->widget_configurations[j]->position_grid.x,
                ui_configuration.screen_configurations[i]->widget_configurations[j]->position_grid.x
            );
            zassert_equal(
                deserialized_ui_configuration.screen_configurations[i]->widget_configurations[j]->position_grid.y,
                ui_configuration.screen_configurations[i]->widget_configurations[j]->position_grid.y
            );
            zassert_equal(
                deserialized_ui_configuration.screen_configurations[i]->widget_configurations[j]->size_grid.width,
                ui_configuration.screen_configurations[i]->widget_configurations[j]->size_grid.width
            );
            zassert_equal(
                deserialized_ui_configuration.screen_configurations[i]->widget_configurations[j]->size_grid.height,
                ui_configuration.screen_configurations[i]->widget_configurations[j]->size_grid.height
            );
            zassert_equal(
                deserialized_ui_configuration.screen_configurations[i]->widget_configurations[j]->z_index,
                ui_configuration.screen_configurations[i]->widget_configurations[j]->z_index
            );
            zassert_equal(
                deserialized_ui_configuration.screen_configurations[i]->widget_configurations[j]->properties.size(),
                ui_configuration.screen_configurations[i]->widget_configurations[j]->properties.size()
            );
            for(auto& property : ui_configuration.screen_configurations[i]->widget_configurations[j]->properties) {
                zassert_true(
                    deserialized_ui_configuration.screen_configurations[i]
                        ->widget_configurations[j]
                        ->properties[property.first]
                    == ui_configuration.screen_configurations[i]->widget_configurations[j]->properties[property.first]
                );
            }

            const auto& bindings = ui_configuration.screen_configurations[i]->widget_configurations[j]->bindings;
            const auto& deserialized_bindings =
                deserialized_ui_configuration.screen_configurations[i]->widget_configurations[j]->bindings;

            zassert_equal(deserialized_bindings.size(), bindings.size());

            for(std::size_t k = 0; k < bindings.size(); k++) {
                zassert_equal(deserialized_bindings[k].target, bindings[k].target);
                zassert_equal(deserialized_bindings[k].event.channel, bindings[k].event.channel);
                zassert_equal(deserialized_bindings[k].event.event_type, bindings[k].event.event_type);
                zassert_equal(deserialized_bindings[k].event.payload_key, bindings[k].event.payload_key);
                zassert_equal(deserialized_bindings[k].direction, bindings[k].direction);
                zassert_equal(deserialized_bindings[k].outbound_event_type, bindings[k].outbound_event_type);
                zassert_equal(deserialized_bindings[k].event.selector_key, bindings[k].event.selector_key);
                zassert_equal(deserialized_bindings[k].event.HasSelector(), bindings[k].event.HasSelector());
                zassert_true(deserialized_bindings[k].event.selector_value == bindings[k].event.selector_value);
            }
        }
    }
}

ZTEST(ui_configuration_parser, test_CborSerializeDeserialize) {
    UiConfigurationCborParser ui_configuration_cbor_parser;
    zassert_equal(UiConfigurationCborParser::CONFIGURATION_VERSION, 1);

    auto ui_configuration = CreateParserTestUiConfiguration();

    auto serialized_ui_configuration = ui_configuration_cbor_parser.Serialize(*ui_configuration);
    zassert_equal(serialized_ui_configuration->version, 1);
    auto deserialized_ui_configuration = ui_configuration_cbor_parser.Deserialize(
        Mrm::GetDefaultPmr(), *serialized_ui_configuration.get()
    );

    CompareParserUiConfigurations(*ui_configuration, *deserialized_ui_configuration);
}

ZTEST(ui_configuration_parser, test_child_ids_and_anchor_keys_reuse_version_one_property_codec) {
    for(bool empty : { false, true }) {
        auto configuration = CreateParserTestUiConfiguration();
        auto& screen = *configuration->screen_configurations[0];
        auto& widget = *screen.widget_configurations[0];
        // The owner gives up ID 0 so that zero is also exercised as a real child reference.
        widget.id = 5;
        for(uint32_t id : { 12U, 0U, static_cast<uint32_t>(INT32_MAX) }) {
            auto child = make_shared_pmr<WidgetConfiguration>(Mrm::GetDefaultPmr());
            child->type = WidgetType::IndicatorDigital;
            child->id = id;
            child->position_grid = { 0, 0 };
            child->size_grid = { 1, 1 };
            screen.AddWidget(std::move(child));
        }
        std::pmr::vector<int> children({ 12, 0, INT32_MAX }, Mrm::GetDefaultPmr());
        if(empty)
            children.clear();
        widget.properties.clear();
        widget.properties[WidgetPropertyType::CHILD_WIDGET_IDS] = children;
        widget.properties[WidgetPropertyType::ANCHOR_POINT_X] = 7;
        widget.properties[WidgetPropertyType::ANCHOR_POINT_Y] = 7;
        widget.bindings[0].target = WidgetPropertyType::ANCHOR_POINT_X;
        widget.bindings[1].target = WidgetPropertyType::ANCHOR_POINT_Y;

        UiConfigurationCborParser parser;
        auto serialized = parser.Serialize(*configuration);
        zassert_equal(UiConfigurationCborParser::CONFIGURATION_VERSION, 1);
        std::vector<uint8_t> payload(cbor_get_size_CborUiConfig(*serialized));
        size_t encoded_size = 0;
        zassert_equal(cbor_encode_CborUiConfig(payload.data(), payload.size(), serialized.get(), &encoded_size), 0);
        zassert_equal(encoded_size, payload.size());
        auto decoded = make_unique_pmr<CborUiConfig>(Mrm::GetDefaultPmr());
        size_t decoded_size = 0;
        zassert_equal(cbor_decode_CborUiConfig(payload.data(), payload.size(), decoded.get(), &decoded_size), 0);
        zassert_equal(decoded_size, payload.size());
        zassert_equal(decoded->version, 1);
        const auto& wire_widget = decoded->CborScreenConfig_m[0].CborWidgetConfig_m[0];
        zassert_equal(wire_widget.properties.CborPropertyValueType_m.size(), 3);
        for(const auto& property : wire_widget.properties.CborPropertyValueType_m) {
            const auto key = property.CborPropertyValueType_m_key;
            zassert_true(key == 19 || key == 20 || key == 44);
        }
        zassert_equal(wire_widget.CborPropertyBinding_m[0].target, 19);
        zassert_equal(wire_widget.CborPropertyBinding_m[1].target, 20);
        auto restored = parser.Deserialize(Mrm::GetDefaultPmr(), *decoded);
        CompareParserUiConfigurations(*configuration, *restored);
    }
}

ZTEST(ui_configuration_parser, test_widget_child_rules_guard_save_and_load) {
    auto configuration = CreateParserTestUiConfiguration();
    auto serialized = UiConfigurationCborParser().Serialize(*configuration);
    bool reject = false;
    int checks = 0;
    UiConfigurationCborParser parser([&](const auto& widget, auto) {
        ++checks;
        if(reject && widget.id == 1)
            throw std::invalid_argument("Widget rule rejected.");
    });
    zassert_not_null(parser.Serialize(*configuration).get());
    zassert_not_null(parser.Deserialize(Mrm::GetDefaultPmr(), *serialized).get());
    zassert_equal(checks, 6, "Each of three widgets is checked on save and on load");

    reject = true;
    auto rejected = [](auto&& action) {
        try {
            action();
        } catch(const std::invalid_argument& error) {
            return std::string(error.what()).contains("Widget rule rejected.");
        }
        return false;
    };
    zassert_true(rejected([&] {
        parser.Serialize(*configuration);
    }));
    zassert_true(rejected([&] {
        parser.Deserialize(Mrm::GetDefaultPmr(), *serialized);
    }));
}

ZTEST(ui_configuration_parser, test_shape_properties_and_bindings_round_trip) {
    auto configuration = CreateParserTestUiConfiguration();
    auto& widget = *configuration->screen_configurations[0]->widget_configurations[0];
    widget.type = WidgetType::BasicIcon;
    widget.properties.clear();
    widget.properties[WidgetPropertyType::ICON_TYPE] = static_cast<int>(IconType::TriangleRight);
    widget.properties[WidgetPropertyType::WIDTH_PX] = 80;
    widget.properties[WidgetPropertyType::HEIGHT_PX] = 40;
    widget.properties[WidgetPropertyType::STROKE_PX] = 3;
    widget.properties[WidgetPropertyType::CORNER_RAD_PX] = 8;
    widget.properties[WidgetPropertyType::FILL_MODE] = static_cast<int>(WidgetFillMode::Outline);
    widget.properties[WidgetPropertyType::DIRECTION] = static_cast<int>(WidgetDirection::TopToBottom);
    widget.bindings[0].target = WidgetPropertyType::WIDTH_PX;
    widget.bindings[1].target = WidgetPropertyType::FILL_MODE;

    UiConfigurationCborParser parser;
    auto serialized = parser.Serialize(*configuration);
    auto deserialized = parser.Deserialize(Mrm::GetDefaultPmr(), *serialized);
    CompareParserUiConfigurations(*configuration, *deserialized);
}

ZTEST(ui_configuration_parser, test_animation_properties_and_numeric_binding_targets_round_trip) {
    const struct {
        Animation::Type type;
        bool active;
        int duration_ms;
    } cases[] = { { Animation::DEFAULT_TYPE, Animation::DEFAULT_ACTIVE, Animation::DEFAULT_DURATION_MS },
        { Animation::Type::Blinking, true, 3 }, { Animation::Type::Rotation, false, INT32_MAX },
        { Animation::Type::Rotation, true, 2 } };
    for(const auto& settings : cases) {
        auto configuration = CreateParserTestUiConfiguration();
        auto& widget = *configuration->screen_configurations[0]->widget_configurations[0];
        widget.properties.clear();
        widget.properties[WidgetPropertyType::ANIMATION_TYPE] = static_cast<int>(settings.type);
        widget.properties[WidgetPropertyType::IS_ANIMATION_ACTIVE] = settings.active;
        widget.properties[WidgetPropertyType::ANIMATION_DURATION_MS] = settings.duration_ms;
        auto binding = widget.bindings.front();
        widget.bindings.clear();
        for(auto type : { WidgetPropertyType::ANIMATION_TYPE, WidgetPropertyType::IS_ANIMATION_ACTIVE,
                WidgetPropertyType::ANIMATION_DURATION_MS }) {
            binding.target = type;
            widget.bindings.push_back(binding);
        }

        UiConfigurationCborParser parser;
        auto serialized = parser.Serialize(*configuration);
        zassert_equal(serialized->version, 1);
        std::vector<uint8_t> payload(cbor_get_size_CborUiConfig(*serialized));
        size_t encoded_size = 0;
        zassert_equal(cbor_encode_CborUiConfig(payload.data(), payload.size(), serialized.get(), &encoded_size), 0);
        zassert_equal(encoded_size, payload.size());
        auto decoded = make_unique_pmr<CborUiConfig>(Mrm::GetDefaultPmr());
        size_t decoded_size = 0;
        zassert_equal(cbor_decode_CborUiConfig(payload.data(), payload.size(), decoded.get(), &decoded_size), 0);
        zassert_equal(decoded_size, payload.size());
        const auto& wire_widget = decoded->CborScreenConfig_m[0].CborWidgetConfig_m[0];
        zassert_equal(wire_widget.properties.CborPropertyValueType_m.size(), 3U);
        for(const auto& property : wire_widget.properties.CborPropertyValueType_m)
            zassert_true(property.CborPropertyValueType_m_key >= 41 && property.CborPropertyValueType_m_key <= 43);
        zassert_equal(wire_widget.CborPropertyBinding_m.size(), 3U);
        for(size_t index = 0; index < 3; ++index)
            zassert_equal(wire_widget.CborPropertyBinding_m[index].target, 41U + index);

        auto deserialized = parser.Deserialize(Mrm::GetDefaultPmr(), *decoded);
        CompareParserUiConfigurations(*configuration, *deserialized);
    }
}

ZTEST(ui_configuration_parser, test_CborRoundTripKeepsBindingDetail) {
    UiConfigurationCborParser parser;

    auto ui_configuration = CreateParserTestUiConfiguration();
    auto serialized = parser.Serialize(*ui_configuration);
    auto deserialized = parser.Deserialize(Mrm::GetDefaultPmr(), *serialized.get());

    const auto& widgets = deserialized->screen_configurations[0]->widget_configurations;

    const auto& fanned_out = widgets[0]->bindings;
    zassert_equal(fanned_out.size(), 2U);

    // Same source, two targets.
    zassert_equal(fanned_out[0].event.channel, EventChannelId::Sensors);
    zassert_equal(fanned_out[1].event.channel, EventChannelId::Sensors);
    zassert_equal(fanned_out[0].event.payload_key, fanned_out[1].event.payload_key);
    zassert_not_equal(fanned_out[0].target, fanned_out[1].target);

    zassert_true(fanned_out[0].event.HasSelector());
    zassert_true(std::get<std::pmr::string>(fanned_out[0].event.selector_value) == "sensor_1");

    const auto& two_way = widgets[1]->bindings;
    zassert_equal(two_way.size(), 1U);
    zassert_equal(two_way[0].direction, PropertyBindingDirection::InOut);
    zassert_equal(two_way[0].outbound_event_type, 2U);

    // An unset selector must not come back as a decoded value.
    zassert_false(two_way[0].event.HasSelector());
}

ZTEST(ui_configuration_parser, test_CborRoundTripKeepsAWidgetWithoutBindings) {
    UiConfigurationCborParser parser;

    auto ui_configuration = CreateParserTestUiConfiguration();
    auto serialized = parser.Serialize(*ui_configuration);
    auto deserialized = parser.Deserialize(Mrm::GetDefaultPmr(), *serialized.get());

    zassert_true(deserialized->screen_configurations[0]->widget_configurations[2]->bindings.empty());
}

// is_visible and is_overlay are adjacent bools on the wire, so only distinct
// values catch a field shift between them.
ZTEST(ui_configuration_parser, test_CborRoundTripKeepsOverlayApartFromVisibility) {
    UiConfigurationCborParser parser;

    auto ui_configuration = CreateParserTestUiConfiguration();
    auto& screen = *ui_configuration->screen_configurations[0];
    screen.is_visible = false;
    screen.is_overlay = true;

    auto serialized = parser.Serialize(*ui_configuration);

    zassert_false(serialized->CborScreenConfig_m[0].is_visible);
    zassert_true(serialized->CborScreenConfig_m[0].is_overlay);

    auto deserialized = parser.Deserialize(Mrm::GetDefaultPmr(), *serialized.get());

    zassert_false(deserialized->screen_configurations[0]->is_visible);
    zassert_true(deserialized->screen_configurations[0]->is_overlay);
}

ZTEST(ui_configuration_parser, test_AScreenIsNotAnOverlayByDefault) {
    auto screen_configuration = make_shared_pmr<ScreenConfiguration>(Mrm::GetDefaultPmr());

    zassert_false(screen_configuration->is_overlay);
}

ZTEST(ui_configuration_parser, test_CborSerializeStampsTheCurrentVersion) {
    UiConfigurationCborParser parser;

    auto ui_configuration = CreateParserTestUiConfiguration();
    auto serialized = parser.Serialize(*ui_configuration);

    zassert_equal(serialized->version, UiConfigurationCborParser::CONFIGURATION_VERSION);
}

ZTEST(ui_configuration_parser, test_CborDeserializeRejectsAnotherVersion) {
    UiConfigurationCborParser parser;

    auto ui_configuration = CreateParserTestUiConfiguration();
    auto serialized = parser.Serialize(*ui_configuration);

    serialized->version = UiConfigurationCborParser::CONFIGURATION_VERSION - 1;

    bool threw = false;

    try {
        parser.Deserialize(Mrm::GetDefaultPmr(), *serialized.get());
    } catch(const std::invalid_argument&) {
        threw = true;
    }

    zassert_true(threw);
}

ZTEST(ui_configuration_parser, test_CborDeserializeOrdersWidgetsByZIndex) {
    UiConfigurationCborParser ui_configuration_cbor_parser;

    auto ui_configuration = CreateParserTestUiConfiguration();
    auto& widget_configurations = ui_configuration->screen_configurations[0]->widget_configurations;
    widget_configurations[0]->z_index = 5;
    widget_configurations[1]->z_index = 1;
    widget_configurations[2]->z_index = 1;

    auto serialized_ui_configuration = ui_configuration_cbor_parser.Serialize(*ui_configuration);
    auto deserialized_ui_configuration = ui_configuration_cbor_parser.Deserialize(
        Mrm::GetDefaultPmr(), *serialized_ui_configuration.get()
    );

    auto& deserialized_widget_configurations =
        deserialized_ui_configuration->screen_configurations[0]->widget_configurations;
    zassert_equal(deserialized_widget_configurations.size(), widget_configurations.size());

    // Equal z-index keeps configuration order.
    zassert_equal(deserialized_widget_configurations[0]->id, widget_configurations[1]->id);
    zassert_equal(deserialized_widget_configurations[1]->id, widget_configurations[2]->id);
    zassert_equal(deserialized_widget_configurations[2]->id, widget_configurations[0]->id);
}

namespace {

bool Deserializes(const CborUiConfig& config) {
    try {
        UiConfigurationCborParser parser;
        parser.Deserialize(Mrm::GetDefaultPmr(), config);
    } catch(const std::invalid_argument&) {
        return false;
    }

    return true;
}

// A version 1 config with one Gauge screen and one BasicIcon widget. Hand-encoded
// to check the wire format independently of our encoder and parser.
std::vector<uint8_t> WidgetPropertyPayload(std::initializer_list<uint8_t> properties) {
    std::vector<uint8_t> payload = { 0x83, 0x01, 0x03, 0x81, 0x88, 0x08, 0x03, 0x02, 0x00, 0xf5, 0xf4, 0x84, 0xf5, 0x03,
        0x03, 0x00, 0x81, 0x87, 0x1a, 0x00, 0x01, 0x00, 0x01, 0x00, 0x82, 0x00, 0x00, 0x82, 0x01, 0x01, 0x00 };
    payload.insert(payload.end(), properties.begin(), properties.end());
    payload.push_back(0x80); // No bindings.
    return payload;
}

} // namespace

ZTEST(ui_configuration_parser, test_widget_properties_round_trip_with_empty_ui_properties) {
    auto configuration = CreateParserTestUiConfiguration();
    auto& widget = *configuration->screen_configurations[0]->widget_configurations[0];
    auto& properties = widget.properties;
    properties[WidgetPropertyType::MAX_VALUE] = 100.5;
    properties[WidgetPropertyType::IS_SMOOTHED] = true;
    properties[WidgetPropertyType::WIDTH_PX] = 80;
    properties[WidgetPropertyType::FILL_MODE] = static_cast<int>(WidgetFillMode::Outline);
    const std::pair<WidgetPropertyType, const char*> colors[] = { { WidgetPropertyType::COLOR_PRIMARY_ACTIVE,
                                                                      "#3366fF80" },
        { WidgetPropertyType::COLOR_PRIMARY_INACTIVE, "#00000000" },
        { WidgetPropertyType::COLOR_SECONDARY_ACTIVE, "#FFFFFFFF" },
        { WidgetPropertyType::COLOR_SECONDARY_INACTIVE, "" },
        { WidgetPropertyType::COLOR_TERTIARY_ACTIVE, "#12345678" },
        { WidgetPropertyType::COLOR_TERTIARY_INACTIVE, "#abcdef01" } };
    for(const auto& [type, text] : colors) {
        properties[type] = std::pmr::string(text, Mrm::GetExtPmr());
        auto binding = widget.bindings.front();
        binding.target = type;
        widget.bindings.push_back(std::move(binding));
    }
    properties[WidgetPropertyType::OPACITY] = 128;
    auto opacity_binding = widget.bindings.front();
    opacity_binding.target = WidgetPropertyType::OPACITY;
    widget.bindings.push_back(std::move(opacity_binding));
    // Also exercise omission of the optional widget property map.
    configuration->screen_configurations[0]->widget_configurations[2]->properties.clear();

    UiConfigurationCborParser parser;
    auto serialized = parser.Serialize(*configuration);
    zassert_equal(serialized->version, 1);
    zassert_false(serialized->properties_present);
    std::vector<uint8_t> payload(cbor_get_size_CborUiConfig(*serialized));
    size_t encoded_size = 0;
    zassert_equal(cbor_encode_CborUiConfig(payload.data(), payload.size(), serialized.get(), &encoded_size), 0);
    zassert_equal(encoded_size, payload.size());

    auto decoded = make_unique_pmr<CborUiConfig>(Mrm::GetDefaultPmr());
    size_t decoded_size = 0;
    zassert_equal(cbor_decode_CborUiConfig(payload.data(), encoded_size, decoded.get(), &decoded_size), 0);
    zassert_equal(decoded_size, encoded_size);

    const auto& cbor_properties =
        decoded->CborScreenConfig_m[0].CborWidgetConfig_m[0].properties.CborPropertyValueType_m;
    zassert_equal(cbor_properties.size(), properties.size());
    for(const auto& property : cbor_properties)
        zassert_true(properties.contains(static_cast<WidgetPropertyType>(property.CborPropertyValueType_m_key)));

    auto deserialized = parser.Deserialize(Mrm::GetDefaultPmr(), *decoded);
    CompareParserUiConfigurations(*configuration, *deserialized);
    zassert_true(deserialized->properties.empty());
    zassert_true(deserialized->screen_configurations[0]->widget_configurations[2]->properties.empty());
}

ZTEST(ui_configuration_parser, test_deserialize_rejects_malformed_persisted_colors) {
    using eerie_leap::utilities::cbor::CborHelpers;

    auto configuration = CreateParserTestUiConfiguration();
    auto& properties = configuration->screen_configurations[0]->widget_configurations[0]->properties;
    properties.clear();
    properties[WidgetPropertyType::COLOR_PRIMARY_ACTIVE] = std::pmr::string("#3366FF80");
    UiConfigurationCborParser parser;
    auto serialized = parser.Serialize(*configuration);
    auto& property = serialized->CborScreenConfig_m[0].CborWidgetConfig_m[0].properties.CborPropertyValueType_m[0];
    auto& value = property.CborPropertyValueType_m;
    const std::pmr::string invalid_colors[] = { "#3366FF", "3366FF80", "#3366FF8G", "#3366FF800",
        std::pmr::string("#3366FF80\0", 10) };
    for(auto type : { WidgetPropertyType::COLOR_PRIMARY_ACTIVE, WidgetPropertyType::COLOR_PRIMARY_INACTIVE,
            WidgetPropertyType::COLOR_SECONDARY_ACTIVE, WidgetPropertyType::COLOR_SECONDARY_INACTIVE,
            WidgetPropertyType::COLOR_TERTIARY_ACTIVE, WidgetPropertyType::COLOR_TERTIARY_INACTIVE }) {
        property.CborPropertyValueType_m_key = static_cast<uint32_t>(type);
        value.CborPropertyValueType_choice = CborPropertyValueType_r::CborPropertyValueType_tstr_c;
        for(const auto& text : invalid_colors) {
            value.value = CborHelpers::ToZcborString(text);
            zassert_false(Deserializes(*serialized));
        }
        value.CborPropertyValueType_choice = CborPropertyValueType_r::CborPropertyValueType_int_c;
        value.value = int32_t{ 128 };
        zassert_false(Deserializes(*serialized));
        value.CborPropertyValueType_choice = CborPropertyValueType_r::CborPropertyValueType_float_c;
        value.value = 128.0;
        zassert_false(Deserializes(*serialized));
        value.CborPropertyValueType_choice = CborPropertyValueType_r::CborPropertyValueType_bool_c;
        value.value = false;
        zassert_false(Deserializes(*serialized));
    }
}

ZTEST(ui_configuration_parser, test_deserialize_rejects_invalid_persisted_opacity) {
    auto configuration = CreateParserTestUiConfiguration();
    auto& properties = configuration->screen_configurations[0]->widget_configurations[0]->properties;
    properties.clear();
    properties[WidgetPropertyType::OPACITY] = 128;
    UiConfigurationCborParser parser;
    auto serialized = parser.Serialize(*configuration);
    auto& value = serialized->CborScreenConfig_m[0]
                      .CborWidgetConfig_m[0]
                      .properties.CborPropertyValueType_m[0]
                      .CborPropertyValueType_m;
    for(int32_t opacity : { 0, 128, 255 }) {
        value.value = opacity;
        zassert_true(Deserializes(*serialized));
    }
    const int32_t invalid_opacities[] = { -1, 256, INT32_MIN, INT32_MAX };
    for(int32_t opacity : invalid_opacities) {
        value.value = opacity;
        zassert_false(Deserializes(*serialized));
    }
    value.CborPropertyValueType_choice = CborPropertyValueType_r::CborPropertyValueType_float_c;
    for(double opacity : { 0.0, 128.5, 255.0 }) {
        value.value = opacity;
        zassert_false(Deserializes(*serialized));
    }
    value.CborPropertyValueType_choice = CborPropertyValueType_r::CborPropertyValueType_bool_c;
    value.value = false;
    zassert_false(Deserializes(*serialized));
    value.CborPropertyValueType_choice = CborPropertyValueType_r::CborPropertyValueType_tstr_c;
    const std::pmr::string opacity_text = "128";
    value.value = eerie_leap::utilities::cbor::CborHelpers::ToZcborString(opacity_text);
    zassert_false(Deserializes(*serialized));
}

ZTEST(ui_configuration_parser, test_decodes_integer_widget_property_keys) {
    auto payload = WidgetPropertyPayload({ 0xa1, 0x18, 0x1d, 0x18, 0x50 }); // {29: 80}
    auto decoded = make_unique_pmr<CborUiConfig>(Mrm::GetDefaultPmr());
    size_t decoded_size = 0;
    zassert_equal(cbor_decode_CborUiConfig(payload.data(), payload.size(), decoded.get(), &decoded_size), 0);
    zassert_equal(decoded_size, payload.size());

    UiConfigurationCborParser parser;
    auto configuration = parser.Deserialize(Mrm::GetDefaultPmr(), *decoded);
    const auto& properties = configuration->screen_configurations[0]->widget_configurations[0]->properties;
    zassert_equal(properties.size(), 1U);
    zassert_equal(std::get<int>(properties.at(WidgetPropertyType::WIDTH_PX)), 80);

    // A pre-animation version-1 payload stays unchanged; defaults are not injected into persistence.
    for(auto type : { WidgetPropertyType::ANIMATION_TYPE, WidgetPropertyType::IS_ANIMATION_ACTIVE,
            WidgetPropertyType::ANIMATION_DURATION_MS })
        zassert_false(properties.contains(type));

    auto serialized = parser.Serialize(*configuration);
    zassert_equal(serialized->version, 1);
    auto round_tripped = parser.Deserialize(Mrm::GetDefaultPmr(), *serialized);
    CompareParserUiConfigurations(*configuration, *round_tripped);
}

ZTEST(ui_configuration_parser, test_retired_image_dimensions_and_bindings_are_ignored) {
    UiConfigurationCborParser parser;
    auto configuration = CreateParserTestUiConfiguration();
    auto serialized = parser.Serialize(*configuration);
    auto& stored = serialized->CborScreenConfig_m[0].CborWidgetConfig_m[0];
    for(const uint32_t id : { 17U, 18U }) {
        stored.properties.CborPropertyValueType_m.front().CborPropertyValueType_m_key = id;
        stored.CborPropertyBinding_m.front().target = id;

        auto decoded = parser.Deserialize(Mrm::GetDefaultPmr(), *serialized);
        const auto& widget = *decoded->screen_configurations[0]->widget_configurations[0];
        zassert_equal(widget.properties.size(), stored.properties.CborPropertyValueType_m.size() - 1);
        zassert_false(widget.properties.contains(static_cast<WidgetPropertyType>(id)));
        zassert_equal(widget.bindings.size(), 1U);
        zassert_equal(widget.bindings.front().target, WidgetPropertyType::IS_VISIBLE);
    }
}

ZTEST(ui_configuration_parser, test_rejects_legacy_text_widget_property_keys) {
    auto payload = WidgetPropertyPayload({ 0xa1, 0x68, 'W', 'I', 'D', 'T', 'H', '_', 'P', 'X', 0x18, 0x50 });
    auto decoded = make_unique_pmr<CborUiConfig>(Mrm::GetDefaultPmr());
    size_t decoded_size = 0;
    zassert_not_equal(cbor_decode_CborUiConfig(payload.data(), payload.size(), decoded.get(), &decoded_size), 0);
}

ZTEST(ui_configuration_parser, test_rejects_unknown_widget_property_ids_before_narrowing) {
    const std::array<uint32_t, 5> invalid_ids = { 0, static_cast<uint32_t>(WidgetPropertyType::COUNT), 9999,
        0x10000U + static_cast<uint32_t>(WidgetPropertyType::MIN_VALUE), UINT32_MAX };
    UiConfigurationCborParser parser;
    auto configuration = CreateParserTestUiConfiguration();
    auto serialized = parser.Serialize(*configuration);
    auto& widget = serialized->CborScreenConfig_m[0].CborWidgetConfig_m[0];
    auto& property_id = widget.properties.CborPropertyValueType_m[0].CborPropertyValueType_m_key;
    auto original_id = property_id;
    for(auto id : invalid_ids) {
        property_id = id;
        zassert_false(Deserializes(*serialized), "Accepted invalid property ID %u.", id);
    }
    property_id = original_id;

    for(auto id : invalid_ids) {
        widget.CborPropertyBinding_m[0].target = id;
        zassert_false(Deserializes(*serialized), "Accepted invalid binding target %u.", id);
    }
}

ZTEST(ui_configuration_parser, test_rejects_duplicate_widget_property_ids) {
    UiConfigurationCborParser parser;
    auto configuration = CreateParserTestUiConfiguration();
    auto serialized = parser.Serialize(*configuration);
    auto& properties = serialized->CborScreenConfig_m[0].CborWidgetConfig_m[0].properties.CborPropertyValueType_m;
    properties[1].CborPropertyValueType_m_key = properties[0].CborPropertyValueType_m_key;

    zassert_false(Deserializes(*serialized));
}

ZTEST(ui_configuration_parser, test_decodes_empty_ui_property_map) {
    // Version 1, active group 0, an explicitly present empty property map, no screens.
    const uint8_t payload[] = { 0x84, 0x01, 0x00, 0xa0, 0x80 };
    auto decoded = make_unique_pmr<CborUiConfig>(Mrm::GetDefaultPmr());
    size_t decoded_size = 0;
    zassert_equal(cbor_decode_CborUiConfig(payload, sizeof(payload), decoded.get(), &decoded_size), 0);
    zassert_equal(decoded_size, sizeof(payload));
    zassert_true(decoded->properties_present);

    UiConfigurationCborParser parser;
    auto configuration = parser.Deserialize(Mrm::GetDefaultPmr(), *decoded);
    zassert_true(configuration->properties.empty());
}

ZTEST(ui_configuration_parser, test_rejects_widget_property_ids_in_ui_properties) {
    // WIDTH_PX (29) belongs to WidgetPropertyType, not UiPropertyType.
    const uint8_t payload[] = { 0x84, 0x01, 0x00, 0xa1, 0x18, 0x1d, 0x18, 0x50, 0x80 };
    auto decoded = make_unique_pmr<CborUiConfig>(Mrm::GetDefaultPmr());
    size_t decoded_size = 0;
    zassert_equal(cbor_decode_CborUiConfig(payload, sizeof(payload), decoded.get(), &decoded_size), 0);
    zassert_equal(decoded_size, sizeof(payload));
    zassert_false(Deserializes(*decoded));
}

ZTEST(ui_configuration_parser, test_rejects_legacy_text_ui_property_keys) {
    const uint8_t payload[] = { 0x84, 0x01, 0x00, 0xa1, 0x68, 'W', 'I', 'D', 'T', 'H', '_', 'P', 'X', 0x18, 0x50,
        0x80 };
    auto decoded = make_unique_pmr<CborUiConfig>(Mrm::GetDefaultPmr());
    size_t decoded_size = 0;
    zassert_not_equal(cbor_decode_CborUiConfig(payload, sizeof(payload), decoded.get(), &decoded_size), 0);
}

ZTEST(ui_configuration_parser, test_rejects_undefined_ui_property_ids) {
    const std::array<uint32_t, 5> invalid_ids = { static_cast<uint32_t>(UiPropertyType::NONE),
        static_cast<uint32_t>(UiPropertyType::COUNT), 9999, 0x10000U, UINT32_MAX };
    UiConfigurationCborParser parser;
    auto configuration = CreateParserTestUiConfiguration();
    auto serialized = parser.Serialize(*configuration);
    serialized->properties_present = true;
    auto& property = serialized->properties.CborPropertyValueType_m.emplace_back();
    property.CborPropertyValueType_m.CborPropertyValueType_choice =
        CborPropertyValueType_r::CborPropertyValueType_int_c;
    property.CborPropertyValueType_m.value = 0;
    for(auto id : invalid_ids) {
        property.CborPropertyValueType_m_key = id;
        zassert_false(Deserializes(*serialized), "Accepted undefined UI property ID %u.", id);
    }
}

ZTEST(ui_configuration_parser, test_serialize_rejects_undefined_ui_properties) {
    UiConfigurationCborParser parser;
    auto configuration = CreateParserTestUiConfiguration();
    configuration->properties[static_cast<UiPropertyType>(29)] = 80;

    bool threw = false;
    try {
        parser.Serialize(*configuration);
    } catch(const std::invalid_argument&) {
        threw = true;
    }

    zassert_true(threw);
}

namespace {

// A version 1 config with dial 9 and its BasicIcon needle 12 at the fill-slot placeholder.
// Hand-encoded, like WidgetPropertyPayload, to pin the unchanged screen and widget records.
std::vector<uint8_t> CompositionPayload(std::initializer_list<uint8_t> dial_properties) {
    std::vector<uint8_t> payload = { 0x83, 0x01, 0x03, 0x81, 0x88, 0x08, 0x03, 0x02, 0x00, 0xf5, 0xf4, 0x84, 0xf5, 0x03,
        0x03, 0x00, 0x82, 0x87, 0x1a, 0x00, 0x02, 0x00, 0x69, 0x09, 0x82, 0x00, 0x00, 0x82, 0x01, 0x01, 0x00 };
    payload.insert(payload.end(), dial_properties.begin(), dial_properties.end());
    const uint8_t needle[] = { 0x80, // The dial has no bindings.
        0x87, 0x1a, 0x00, 0x01, 0x00, 0x01, 0x0c, 0x82, 0x00, 0x00, 0x82, 0x01, 0x01, 0x00, 0xa2, 0x13, 0x07, 0x14,
        0x07, // {ANCHOR_POINT_X: 7, ANCHOR_POINT_Y: 7}
        0x80 };
    payload.insert(payload.end(), std::begin(needle), std::end(needle));
    return payload;
}

PmrUniquePtr<CborUiConfig> Decode(const std::vector<uint8_t>& payload) {
    auto decoded = make_unique_pmr<CborUiConfig>(Mrm::GetDefaultPmr());
    size_t decoded_size = 0;
    if(cbor_decode_CborUiConfig(payload.data(), payload.size(), decoded.get(), &decoded_size) != 0
        || decoded_size != payload.size())
        return nullptr;
    return decoded;
}

// Through the actual wire bytes, not only the intermediate CBOR structs.
PmrUniquePtr<UiConfiguration> RoundTrip(UiConfigurationCborParser& parser, const UiConfiguration& configuration) {
    auto serialized = parser.Serialize(configuration);
    std::vector<uint8_t> payload(cbor_get_size_CborUiConfig(*serialized));
    size_t encoded_size = 0;
    zassert_equal(cbor_encode_CborUiConfig(payload.data(), payload.size(), serialized.get(), &encoded_size), 0);
    payload.resize(encoded_size);
    auto decoded = Decode(payload);
    zassert_not_null(decoded.get());
    zassert_equal(decoded->version, 1);
    return parser.Deserialize(Mrm::GetDefaultPmr(), *decoded);
}

std::shared_ptr<WidgetConfiguration> Leaf(uint32_t id, int32_t z_index = 0) {
    auto widget = make_shared_pmr<WidgetConfiguration>(Mrm::GetDefaultPmr());
    widget->type = WidgetType::IndicatorDigital;
    widget->id = id;
    widget->position_grid = { 0, 0 };
    widget->size_grid = { 1, 1 };
    widget->z_index = z_index;
    return widget;
}

std::string DeserializeError(const CborUiConfig& config) {
    try {
        UiConfigurationCborParser().Deserialize(Mrm::GetDefaultPmr(), config);
    } catch(const std::invalid_argument& error) {
        return error.what();
    }
    return {};
}

} // namespace

ZTEST(ui_configuration_parser, test_version_one_composition_payload_keeps_record_layout_and_values) {
    auto decoded = Decode(CompositionPayload({ 0xa1, 0x18, 0x2c, 0x81, 0x0c })); // {CHILD_WIDGET_IDS: [12]}
    zassert_not_null(decoded.get());
    zassert_equal(decoded->version, 1);

    std::vector<std::pair<uint32_t, size_t>> checked;
    UiConfigurationCborParser parser([&](const auto& owner, auto children) {
        checked.emplace_back(owner.id, children.size());
    });
    auto configuration = parser.Deserialize(Mrm::GetDefaultPmr(), *decoded);
    const auto& screen = *configuration->screen_configurations[0];
    zassert_equal(screen.widget_configurations.size(), 2);
    const auto& dial = *screen.widget_configurations[0];
    const auto& needle = *screen.widget_configurations[1];
    zassert_equal(dial.type, WidgetType::IndicatorDial);
    zassert_true(
        std::get<std::pmr::vector<int>>(dial.properties.at(WidgetPropertyType::CHILD_WIDGET_IDS))
        == std::pmr::vector<int>({ 12 })
    );
    zassert_equal(dial.properties.size(), 1, "Loading injects no anchors, defaults, or image properties");
    zassert_equal(needle.properties.size(), 2);
    zassert_equal(std::get<int>(needle.properties.at(WidgetPropertyType::ANCHOR_POINT_X)), 7);
    zassert_equal(std::get<int>(needle.properties.at(WidgetPropertyType::ANCHOR_POINT_Y)), 7);
    const std::vector<std::pair<uint32_t, size_t>> expected_checks{ { 9, 1 }, { 12, 0 } };
    zassert_true(checked == expected_checks);
    const auto composition = WidgetComposition::Build(screen);
    zassert_equal(composition.roots.size(), 1);
    zassert_equal(composition.roots[0], 0);
    zassert_equal(composition.GetChildren(0)[0], 1);

    auto serialized = parser.Serialize(*configuration);
    const auto& wire = serialized->CborScreenConfig_m[0].CborWidgetConfig_m;
    zassert_equal(serialized->version, 1);
    zassert_equal(wire.size(), 2);
    zassert_equal(wire[0].properties.CborPropertyValueType_m.size(), 1);
    zassert_equal(wire[0].properties.CborPropertyValueType_m[0].CborPropertyValueType_m_key, 44);
    auto round_tripped = RoundTrip(parser, *configuration);
    CompareParserUiConfigurations(*configuration, *round_tripped);
}

ZTEST(ui_configuration_parser, test_child_id_order_and_empty_lists_survive_z_ordering_on_load) {
    auto configuration = CreateParserTestUiConfiguration();
    auto& screen = *configuration->screen_configurations[0];
    screen.widget_configurations.clear();
    auto owner = Leaf(1);
    owner->properties[WidgetPropertyType::CHILD_WIDGET_IDS] = std::pmr::vector<int>({ 7, 3, 5 }, Mrm::GetDefaultPmr());
    auto empty = Leaf(5);
    empty->properties[WidgetPropertyType::CHILD_WIDGET_IDS] = std::pmr::vector<int>(Mrm::GetDefaultPmr());
    for(const auto& widget : { Leaf(7, 5), owner, Leaf(3, -5), empty })
        screen.AddWidget(widget);

    UiConfigurationCborParser parser;
    auto restored = RoundTrip(parser, *configuration);
    const auto& definitions = restored->screen_configurations[0]->widget_configurations;
    std::vector<uint32_t> definition_ids;
    for(const auto& definition : definitions)
        definition_ids.push_back(definition->id);
    zassert_true((definition_ids == std::vector<uint32_t>{ 3, 1, 5, 7 }), "Definitions reload in z-order");
    const auto& restored_owner = *definitions[1];
    zassert_true(
        std::get<std::pmr::vector<int>>(restored_owner.properties.at(WidgetPropertyType::CHILD_WIDGET_IDS))
            == std::pmr::vector<int>({ 7, 3, 5 }),
        "Reference order is neither sorted nor deduplicated"
    );
    zassert_true(
        std::get<std::pmr::vector<int>>(definitions[2]->properties.at(WidgetPropertyType::CHILD_WIDGET_IDS)).empty(),
        "An empty list stays present"
    );
    const auto composition = WidgetComposition::Build(*restored->screen_configurations[0]);
    std::vector<uint32_t> child_ids;
    for(auto child : composition.GetChildren(1))
        child_ids.push_back(definitions[child]->id);
    zassert_true((child_ids == std::vector<uint32_t>{ 7, 3, 5 }));
}

ZTEST(ui_configuration_parser, test_decoded_child_ids_use_the_requested_memory_resource) {
    auto decoded = Decode(CompositionPayload({ 0xa1, 0x18, 0x2c, 0x81, 0x0c }));
    zassert_not_null(decoded.get());
    std::pmr::monotonic_buffer_resource resource;
    {
        auto configuration = UiConfigurationCborParser().Deserialize(&resource, *decoded);
        const auto& screen = *configuration->screen_configurations[0];
        const auto& dial = *screen.widget_configurations[0];
        const auto& ids = std::get<std::pmr::vector<int>>(dial.properties.at(WidgetPropertyType::CHILD_WIDGET_IDS));
        zassert_equal(screen.widget_configurations.get_allocator().resource(), &resource);
        zassert_equal(dial.properties.get_allocator().resource(), &resource);
        zassert_equal(ids.get_allocator().resource(), &resource);
    }
}

ZTEST(ui_configuration_parser, test_child_ids_outside_the_signed_range_are_rejected_without_narrowing) {
    // 2^31 does not fit the persisted int32 list, so decoding fails instead of wrapping to a negative ID.
    zassert_is_null(Decode(CompositionPayload({ 0xa1, 0x18, 0x2c, 0x81, 0x1a, 0x80, 0x00, 0x00, 0x00 })).get());

    auto negative = Decode(CompositionPayload({ 0xa1, 0x18, 0x2c, 0x81, 0x20 })); // [-1]
    zassert_not_null(negative.get());
    const auto error = DeserializeError(*negative);
    for(const auto* fragment : { "Screen ID: 8, Widget ID: 9", "Child index 0, ID -1", "between 0 and INT32_MAX" })
        zassert_true(error.contains(fragment), "Missing '%s' in '%s'", fragment, error.c_str());

    auto largest = Decode(CompositionPayload({ 0xa1, 0x18, 0x2c, 0x81, 0x1a, 0x7f, 0xff, 0xff, 0xff }));
    zassert_not_null(largest.get());
    zassert_true(
        DeserializeError(*largest).contains("ID 2147483647: target does not exist"),
        "INT32_MAX decodes as a real reference, not a narrowed one"
    );
}

ZTEST(ui_configuration_parser, test_anchor_coordinates_persist_exactly_without_conversion) {
    const std::array<std::pair<int, int>, 5> anchors{ { { -1, -1 }, { 0, 0 }, { 7, 7 }, { 7, 213 },
        { -1, 536870911 } } };
    UiConfigurationCborParser parser;
    for(const auto& [x, y] : anchors) {
        auto configuration = CreateParserTestUiConfiguration();
        auto& properties = configuration->screen_configurations[0]->widget_configurations[0]->properties;
        properties.clear();
        properties[WidgetPropertyType::ANCHOR_POINT_X] = x;
        properties[WidgetPropertyType::ANCHOR_POINT_Y] = y;
        auto restored = RoundTrip(parser, *configuration);
        const auto& restored_properties = restored->screen_configurations[0]->widget_configurations[0]->properties;
        zassert_equal(restored_properties.size(), 2);
        zassert_equal(std::get<int>(restored_properties.at(WidgetPropertyType::ANCHOR_POINT_X)), x);
        zassert_equal(std::get<int>(restored_properties.at(WidgetPropertyType::ANCHOR_POINT_Y)), y);
    }
}
