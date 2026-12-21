#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <eerie_memory.hpp>
#include <image/lv_image_decoder_private.h>
#include <lvgl.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/crc.h>
#include <zephyr/ztest.h>

#include "configuration/cbor/cbor_serializer.h"
#include "configuration/cbor/cbor_ui_config/cbor_ui_config.h"
#include "configuration/services/cbor_configuration_service.h"
#include "utilities/memory/memory_resource_manager.h"

#include "subsys/assets/asset_kind.h"
#include "subsys/assets/asset_provider.h"
#include "subsys/assets/asset_store.h"
#include "subsys/assets/assets_manager.h"
#include "subsys/device_tree/dt_display.h"
#include "subsys/device_tree/dt_fs.h"
#include "subsys/event_bus/event_bus.h"
#include "subsys/fs/services/fs_service.h"
#include "subsys/threading/work_queue_thread.h"

#include "domain/settings_domain/event_bus/settings_event_type.h"
#include "domain/settings_domain/event_bus/settings_events_channel.h"
#include "domain/settings_domain/event_bus/settings_payload_type.h"
#include "domain/ui_domain/configuration/parsers/ui_configuration_cbor_parser.h"
#include "domain/ui_domain/configuration/ui_configuration_manager.h"
#include "domain/ui_domain/event_bus/navigation_event_channel.h"
#include "domain/ui_domain/images/image_file.h"
#include "domain/ui_domain/lvgl_lock.h"
#include "domain/ui_domain/models/navigation_intent.h"
#include "domain/ui_domain/models/screen_configuration.h"
#include "domain/ui_domain/models/ui_configuration.h"
#include "domain/ui_domain/models/widget_configuration.h"
#include "domain/ui_domain/services/navigation_service.h"

#include "controllers/ui_controller.h"
#include "domain/sensor_domain/event_bus/sensor_event_type.h"
#include "domain/sensor_domain/event_bus/sensor_payload_type.h"
#include "event_bus/event_channels.h"
#include "ui_patch_records.h"

using eerie_leap::configuration::cbor::CborSerializer;
using eerie_leap::configuration::services::CborConfigurationService;
using eerie_leap::controllers::UiController;
using eerie_leap::domain::configuration_domain::services::ConfigurationService;
using eerie_leap::domain::sensor_domain::event_bus::SensorEventType;
using eerie_leap::domain::sensor_domain::event_bus::SensorPayloadType;
using eerie_leap::domain::settings_domain::event_bus::SettingsEventsChannel;
using eerie_leap::domain::settings_domain::event_bus::SettingsEventType;
using eerie_leap::domain::settings_domain::event_bus::SettingsPayloadType;
using eerie_leap::domain::ui_domain::ScopedLvglLock;
using eerie_leap::domain::ui_domain::configuration::UiConfigurationManager;
using eerie_leap::domain::ui_domain::configuration::parsers::UiConfigurationCborParser;
using eerie_leap::domain::ui_domain::event_bus::NavigationEventChannel;
using eerie_leap::domain::ui_domain::event_bus::NavigationEventType;
using eerie_leap::domain::ui_domain::event_bus::NavigationPayloadType;
using eerie_leap::domain::ui_domain::images::IMAGE_FILE_HEAD_SIZE;
using eerie_leap::domain::ui_domain::models::NavigationAction;
using eerie_leap::domain::ui_domain::models::PropertyBinding;
using eerie_leap::domain::ui_domain::models::ScreenConfiguration;
using eerie_leap::domain::ui_domain::models::ScreenType;
using eerie_leap::domain::ui_domain::models::UiConfiguration;
using eerie_leap::domain::ui_domain::models::WidgetConfiguration;
using eerie_leap::domain::ui_domain::models::WidgetPropertyType;
using eerie_leap::domain::ui_domain::models::WidgetType;
using eerie_leap::domain::ui_domain::preview::PatchEffect;
using eerie_leap::domain::ui_domain::preview::PatchOpKind;
using eerie_leap::domain::ui_domain::preview::PatchPlan;
using eerie_leap::domain::ui_domain::preview::UiPreviewError;
using eerie_leap::domain::ui_domain::services::NavigationService;
using eerie_leap::domain::ui_preview_domain::UiPreviewService;
using eerie_leap::domain::ui_preview_domain::UiPreviewShown;
using eerie_leap::domain::ui_preview_domain::UiPreviewTarget;
using eerie_leap::event_bus::InitializeEventChannels;
using eerie_leap::subsys::assets::AssetAccess;
using eerie_leap::subsys::assets::AssetKind;
using eerie_leap::subsys::assets::AssetProvider;
using eerie_leap::subsys::assets::AssetsManager;
using eerie_leap::subsys::assets::AssetStore;
using eerie_leap::subsys::device_tree::DtDisplay;
using eerie_leap::subsys::device_tree::DtFs;
using eerie_leap::subsys::event_bus::AnySubscription;
using eerie_leap::subsys::event_bus::CreateScopedSubscription;
using eerie_leap::subsys::event_bus::EventBus;
using eerie_leap::subsys::event_bus::EventChannelId;
using eerie_leap::subsys::fs::services::FsService;
using eerie_leap::subsys::fs::services::IFsService;
using eerie_leap::subsys::threading::WorkQueueThread;
using eerie_leap::utilities::memory::Mrm;

namespace {

constexpr int BUS_STACK_SIZE = 4096;
constexpr int CONFIG_WORK_QUEUE_STACK_SIZE = 8192;
constexpr int CONFIG_WORK_QUEUE_PRIORITY = 10;

// What the suite's controller shows: a group of one bar on each of GROUP_IDS, and an overlay.
constexpr std::array<uint32_t, 3> GROUP_IDS{ 0, 1, 2 };
constexpr uint32_t CONFIGURED_OVERLAY_ID = 3;
constexpr uint32_t UNKNOWN_SCREEN_ID = 99;
constexpr uint32_t FIRST_GROUP_ID = 0;
constexpr uint32_t SECOND_GROUP_ID = 1;
// The setting the overlay's bar tracks.
constexpr const char* OVERLAY_SETTING_ID = "display.brightness";

// A navigation change is applied on the bus worker; give it room to run and, for
// the reconcile paths, to publish the follow-up close and apply that too.
constexpr int SETTLE_MS = 300;
constexpr int DISPATCH_TIMEOUT_MS = 1000;

// UiController subscribes to NavigationEventChannel, which stays inert until a
// bus drains it.
class ControllerBus : public EventBus {
public:
    ControllerBus() :
        EventBus("ctrl_test_bus", BUS_STACK_SIZE) {
        RegisterChannel(NavigationEventChannel::GetInstance());
        RegisterChannel(SettingsEventsChannel::GetInstance());
    }
};

void EnsureBus() {
    static ControllerBus bus;
}

// A freshly formatted volume.
std::shared_ptr<FsService> FormatFs() {
    DtDisplay::Initialize();

    DtFs::InitInternalFs();
    auto fs_service = std::make_shared<FsService>(DtFs::GetInternalFsMp());
    fs_service->Format();

    return fs_service;
}

std::shared_ptr<WorkQueueThread> StartConfigWorkQueue() {
    auto config_work_queue = std::make_shared<WorkQueueThread>(
        "cfg_work_q", CONFIG_WORK_QUEUE_STACK_SIZE, CONFIG_WORK_QUEUE_PRIORITY
    );
    zassert_true(config_work_queue->Initialize(), "Expected the config work queue to start.");

    return config_work_queue;
}

// A configuration of one bar on each of the given groups, the first of them the one it starts on, and, when
// asked for, an overlay of one bar, which tracks a setting when @p tracks_setting says so (a binding is checked against
// the channels the unit carries, so only the suites that registered none can have it unchecked).
std::shared_ptr<UiConfiguration> MakeConfiguration(
    std::initializer_list<uint32_t> group_ids,
    std::optional<uint32_t> overlay_screen_id = std::nullopt,
    bool tracks_setting = false
) {
    auto configuration = eerie_memory::make_shared_pmr<UiConfiguration>(Mrm::GetExtPmr());
    configuration->active_screen_group_id = *group_ids.begin();

    uint32_t screen_id = 0;
    for(const auto group_id : group_ids) {
        auto screen = eerie_memory::make_shared_pmr<ScreenConfiguration>(Mrm::GetExtPmr());
        screen->id = screen_id++;
        screen->screen_group_id = group_id;
        screen->is_visible = true;
        screen->type = ScreenType::Gauge;
        screen->grid = { .snap_enabled = true, .width = 466, .height = 466, .spacing_px = 0 };

        auto widget = eerie_memory::make_shared_pmr<WidgetConfiguration>(Mrm::GetExtPmr());
        widget->type = WidgetType::IndicatorBar;
        // Each group's widget has its own ID, the first group's being 0.
        widget->id = screen->id;
        widget->position_grid = { 0, 0 };
        widget->size_grid = { 100, 20 };
        screen->AddWidget(std::move(widget));

        configuration->screen_configurations.push_back(std::move(screen));
    }

    if(overlay_screen_id.has_value()) {
        auto overlay = eerie_memory::make_shared_pmr<ScreenConfiguration>(Mrm::GetExtPmr());
        overlay->id = *overlay_screen_id;
        overlay->screen_group_id = 0;
        overlay->is_visible = true;
        overlay->is_overlay = true;
        overlay->type = ScreenType::Settings;
        overlay->grid = { .snap_enabled = true, .width = 466, .height = 466, .spacing_px = 0 };

        auto widget = eerie_memory::make_shared_pmr<WidgetConfiguration>(Mrm::GetExtPmr());
        widget->type = WidgetType::IndicatorBar;
        widget->id = 0;
        widget->position_grid = { 0, 0 };
        widget->size_grid = { 100, 20 };
        // What the overlay shows tracks a setting, which settings owners publish only on change: building the overlay
        // has to ask them again.
        if(tracks_setting) {
            widget->bindings.push_back(
                PropertyBinding{ .target = WidgetPropertyType::VALUE,
                    .event = { .channel = EventChannelId::Settings,
                        .event_type = std::to_underlying(SettingsEventType::Changed),
                        .payload_key = std::to_underlying(SettingsPayloadType::Value),
                        .selector_key = std::to_underlying(SettingsPayloadType::SettingId),
                        .selector_value = std::pmr::string(OVERLAY_SETTING_ID, Mrm::GetExtPmr()) } }
            );
        }
        overlay->AddWidget(std::move(widget));

        configuration->screen_configurations.push_back(std::move(overlay));
    }

    return configuration;
}

// The stored bytes of the UI configuration, as a client would read them.
std::vector<uint8_t> StoredBytes(IFsService& fs_service) {
    constexpr const char* PATH = "config/ui_config.cbor";

    const auto size = fs_service.GetFileSize(PATH);
    if(!size.has_value())
        return {};

    std::vector<uint8_t> bytes(*size);
    size_t read = 0;
    zassert_true(fs_service.ReadFile(PATH, bytes.data(), bytes.size(), read));
    bytes.resize(read);

    return bytes;
}

// What a client may do with the gauge's UI assets: read, overwrite and delete them.
constexpr uint8_t UI_ASSETS_ACCESS = ToMask(AssetAccess::READ) | ToMask(AssetAccess::WRITE)
    | ToMask(AssetAccess::DELETE);

void CheckProvider(
    const AssetsManager& assets,
    AssetKind kind,
    std::string_view name,
    std::string_view directory,
    std::initializer_list<std::string_view> extensions,
    uint32_t max_size
) {

    const auto provider = assets.Find(kind);
    zassert_not_null(provider.get(), "Expected the %s kind to be registered.", std::string(name).c_str());

    zassert_equal(provider->kind, kind);
    zassert_true(provider->name == name, "Expected the kind to be listed as %s.", std::string(name).c_str());
    zassert_true(
        std::ranges::equal(provider->extensions, extensions), "Unexpected %s extensions.", std::string(name).c_str()
    );
    zassert_equal(provider->access, UI_ASSETS_ACCESS);
    zassert_equal(provider->max_size, max_size);
    zassert_false(static_cast<bool>(provider->is_in_use), "Expected nothing to be in use: widgets keep copies.");
    zassert_not_null(provider->store.get());
    zassert_true(provider->store->IsAvailable());
    zassert_true(
        provider->store->GetDirectory() == directory, "Expected the %s kind in %s, not in %s.",
        std::string(name).c_str(), std::string(directory).c_str(), provider->store->GetDirectory().c_str()
    );
}

// One controller for the whole suite: Initialize() builds every screen of the stored configuration, and its LVGL
// objects are process-wide.
struct Fixture {
    std::shared_ptr<FsService> fs_service;
    std::shared_ptr<WorkQueueThread> config_work_queue;
    std::shared_ptr<AssetsManager> assets_manager;
    std::shared_ptr<UiController> controller;
    std::shared_ptr<NavigationService> navigation_service;
};

Fixture fixture;

void* Setup() {
    EnsureBus();

    fixture.fs_service = FormatFs();
    fixture.config_work_queue = StartConfigWorkQueue();

    // What a client stored: the controller shows it.
    {
        auto cbor_service = std::make_unique<CborConfigurationService<CborUiConfig>>(
            "ui_config", fixture.fs_service, fixture.config_work_queue
        );
        UiConfigurationManager manager(std::move(cbor_service));
        zassert_true(
            manager.Update(MakeConfiguration({ GROUP_IDS[0], GROUP_IDS[1], GROUP_IDS[2] }, CONFIGURED_OVERLAY_ID, true))
        );
    }

    fixture.assets_manager = std::make_shared<AssetsManager>();
    fixture.controller = std::make_shared<UiController>(
        fixture.fs_service, fixture.config_work_queue, nullptr, fixture.assets_manager
    );

    zassert_equal(fixture.controller->Initialize(), 0, "Expected the UI controller to initialize.");
    zassert_equal(fixture.controller->Start(), 0, "Expected the UI controller to start.");

    fixture.navigation_service = fixture.controller->GetNavigationService();
    zassert_not_null(fixture.navigation_service.get(), "Expected a navigation service.");

    return nullptr;
}

// Overlay and group state are process-wide, so each test starts from the same place
// rather than from wherever the previous one left off.
void Reset(void*) {
    if(fixture.navigation_service->IsOverlayActive())
        fixture.navigation_service->CloseOverlay();

    k_msleep(SETTLE_MS);

    fixture.navigation_service->GoToGroup(FIRST_GROUP_ID);
    k_msleep(SETTLE_MS);
}

// Without this the renderer thread keeps the simulation alive after the report.
void Teardown(void*) {
    fixture.controller.reset();
    fixture.navigation_service.reset();
    fixture.assets_manager.reset();
    fixture.config_work_queue.reset();
    fixture.fs_service.reset();
}

NavigationService& Navigation() {
    return *fixture.navigation_service;
}

AssetsManager& Assets() {
    return *fixture.assets_manager;
}

class Touch {
    lv_point_t point_{};
    lv_indev_state_t state_ = LV_INDEV_STATE_RELEASED;
    lv_indev_t* device_;

    static lv_indev_t* CreateDevice(Touch* owner) {
        ScopedLvglLock lvgl_guard;
        lv_refr_now(nullptr);
        auto* device = lv_indev_create();
        zassert_not_null(device);
        lv_indev_set_type(device, LV_INDEV_TYPE_POINTER);
        lv_indev_set_mode(device, LV_INDEV_MODE_EVENT);
        lv_indev_set_user_data(device, owner);
        lv_indev_set_read_cb(device, [](lv_indev_t* indev, lv_indev_data_t* data) {
            const auto* touch = static_cast<const Touch*>(lv_indev_get_user_data(indev));
            data->point = touch->point_;
            data->state = touch->state_;
        });
        return device;
    }

public:
    Touch() :
        device_(CreateDevice(this)) {}

    ~Touch() {
        ScopedLvglLock lvgl_guard;
        lv_indev_delete(device_);
    }
    Touch(const Touch&) = delete;
    Touch& operator=(const Touch&) = delete;

    void Move(int x, int y) {
        ScopedLvglLock lvgl_guard;
        point_ = { x, y };
        state_ = LV_INDEV_STATE_PRESSED;
        lv_indev_read(device_);
    }

    void Lift() {
        ScopedLvglLock lvgl_guard;
        state_ = LV_INDEV_STATE_RELEASED;
        lv_indev_read(device_);
    }
};

} // namespace

ZTEST_SUITE(ui_controller, NULL, Setup, Reset, Reset, Teardown);

// SVG icons draw their documents within limits. LVGL's decoder would parse any image that begins like an SVG
// document, an icon's pixels or a raw image included, on every redraw and without them.
ZTEST(ui_controller, test_lvgl_decodes_no_svg_images) {
    ScopedLvglLock lvgl_guard;
    for(auto* decoder = lv_image_decoder_get_next(nullptr); decoder != nullptr;
        decoder = lv_image_decoder_get_next(decoder))
        zassert_false(decoder->name != nullptr && std::string_view(decoder->name) == "SVG");
}

// What a client sees of the gauge's UI assets (the SMP assets group) is these kinds.
ZTEST(ui_controller, test_the_controller_registers_the_image_animation_and_font_kinds) {
    CheckProvider(
        Assets(), AssetKind::IMAGES, "images", "ui_assets/images", { ".bin", ".svg", ".lvimg" },
        CONFIG_EERIE_LEAP_UI_IMAGE_MAX_SIZE
    );
    CheckProvider(
        Assets(), AssetKind::ANIMATIONS, "animations", "ui_assets/animations", { ".json" },
        CONFIG_EERIE_LEAP_UI_ANIMATION_MAX_SIZE
    );
    CheckProvider(
        Assets(), AssetKind::FONTS, "fonts", "ui_assets/fonts", { ".ttf" }, CONFIG_EERIE_LEAP_UI_FONT_MAX_SIZE
    );

    // Only the images are raw pixels, in the firmware's colour format (AL88 or RGB565A8).
    zassert_equal(
        Assets().Find(AssetKind::IMAGES)->pixel_format, static_cast<uint32_t>(LV_COLOR_FORMAT_NATIVE_WITH_ALPHA)
    );
    zassert_equal(Assets().Find(AssetKind::ANIMATIONS)->pixel_format, 0U);
    zassert_equal(Assets().Find(AssetKind::FONTS)->pixel_format, 0U);

    zassert_equal(Assets().GetProviders().size(), 3U, "Expected no kind but those of the UI.");
    zassert_not_equal(
        Assets().Find(AssetKind::IMAGES)->store.get(), Assets().Find(AssetKind::ANIMATIONS)->store.get(),
        "Expected a store for each kind."
    );
    zassert_not_equal(
        Assets().Find(AssetKind::FONTS)->store.get(), Assets().Find(AssetKind::IMAGES)->store.get(),
        "Expected a store for each kind."
    );
}

// The images kind lists the files that describe themselves, and judges them as the loader will.

namespace {

// Files tools/LVGLImage.py wrote from an 8 x 6 picture.
const std::array<uint8_t, 108> OPAQUE_AL88 = { 0x19, 0x15, 0x00, 0x00, 0x08, 0x00, 0x06, 0x00, 0x10, 0x00, 0x00, 0x00,
    0x00, 0xFF, 0x0D, 0xFF, 0x21, 0xFF, 0x35, 0xFF, 0x49, 0xFF, 0x5D, 0xFF, 0x70, 0xFF, 0x84, 0xFF, 0x2B, 0xFF, 0x2F,
    0xFF, 0x39, 0xFF, 0x46, 0xFF, 0x56, 0xFF, 0x68, 0xFF, 0x79, 0xFF, 0x8C, 0xFF, 0x57, 0xFF, 0x5A, 0xFF, 0x5F, 0xFF,
    0x67, 0xFF, 0x72, 0xFF, 0x7F, 0xFF, 0x8E, 0xFF, 0x9E, 0xFF, 0x84, 0xFF, 0x85, 0xFF, 0x89, 0xFF, 0x8F, 0xFF, 0x96,
    0xFF, 0xA0, 0xFF, 0xAC, 0xFF, 0xB9, 0xFF, 0xB0, 0xFF, 0xB2, 0xFF, 0xB4, 0xFF, 0xB9, 0xFF, 0xBF, 0xFF, 0xC6, 0xFF,
    0xCF, 0xFF, 0xDA, 0xFF, 0xDD, 0xFF, 0xDE, 0xFF, 0xE0, 0xFF, 0xE4, 0xFF, 0xE8, 0xFF, 0xEE, 0xFF, 0xF6, 0xFF, 0xFE,
    0xFF };
#if LV_COLOR_DEPTH == 16
const std::array<uint8_t, 156> OPAQUE_RGB565A8 = { 0x19, 0x14, 0x00, 0x00, 0x08, 0x00, 0x06, 0x00, 0x10, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x02, 0x20, 0x05, 0x48, 0x07, 0x68, 0x0A, 0x90, 0x0D, 0xB0, 0x0F, 0xD8, 0x12, 0xF8, 0x82, 0x01,
    0x85, 0x21, 0x87, 0x49, 0x8A, 0x69, 0x8D, 0x91, 0x8F, 0xB1, 0x92, 0xD9, 0x95, 0xF9, 0x25, 0x03, 0x27, 0x23, 0x2A,
    0x4B, 0x2D, 0x6B, 0x2F, 0x93, 0x32, 0xB3, 0x35, 0xDB, 0x37, 0xFB, 0xC7, 0x04, 0xCA, 0x24, 0xCD, 0x4C, 0xCF, 0x6C,
    0xD2, 0x94, 0xD5, 0xB4, 0xD7, 0xDC, 0xDA, 0xFC, 0x6A, 0x06, 0x6D, 0x26, 0x6F, 0x4E, 0x72, 0x6E, 0x75, 0x96, 0x77,
    0xB6, 0x7A, 0xDE, 0x7D, 0xFE, 0xED, 0x07, 0xEF, 0x27, 0xF2, 0x4F, 0xF5, 0x6F, 0xF7, 0x97, 0xFA, 0xB7, 0xFD, 0xDF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
#else
const std::array<uint8_t, 108> OPAQUE_RGB565 = { 0x19, 0x12, 0x00, 0x00, 0x08, 0x00, 0x06, 0x00, 0x10, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x02, 0x20, 0x05, 0x40, 0x07, 0x68, 0x0A, 0x90, 0x0D, 0xB0, 0x0F, 0xD8, 0x12, 0xF8, 0x82, 0x01, 0x85,
    0x21, 0x87, 0x41, 0x8A, 0x69, 0x8D, 0x91, 0x8F, 0xB1, 0x92, 0xD9, 0x95, 0xF9, 0x25, 0x03, 0x27, 0x23, 0x2A, 0x43,
    0x2D, 0x6B, 0x2F, 0x93, 0x32, 0xB3, 0x35, 0xDB, 0x37, 0xFB, 0xC7, 0x04, 0xCA, 0x24, 0xCD, 0x44, 0xCF, 0x6C, 0xD2,
    0x94, 0xD5, 0xB4, 0xD7, 0xDC, 0xDA, 0xFC, 0x4A, 0x06, 0x4D, 0x26, 0x4F, 0x46, 0x52, 0x6E, 0x55, 0x96, 0x57, 0xB6,
    0x5A, 0xDE, 0x5D, 0xFE, 0xED, 0x07, 0xEF, 0x27, 0xF2, 0x47, 0xF5, 0x6F, 0xF7, 0x97, 0xFA, 0xB7, 0xFD, 0xDF, 0xFF,
    0xFF };
#endif

#if LV_COLOR_DEPTH == 16
// The same kind of picture compressed with --compress LZ4, in a format this build draws.
const std::array<uint8_t, 170> COMPRESSED_IMAGE = { 0x19, 0x14, 0x08, 0x00, 0x08, 0x00, 0x06, 0x00, 0x10, 0x00, 0x00,
    0x00, 0x02, 0x00, 0x00, 0x00, 0x92, 0x00, 0x00, 0x00, 0x90, 0x00, 0x00, 0x00, 0xF0, 0x81, 0x00, 0x00, 0x02, 0x20,
    0x05, 0x48, 0x07, 0x68, 0x0A, 0x90, 0x0D, 0xB0, 0x0F, 0xD8, 0x12, 0xF8, 0x82, 0x01, 0x85, 0x21, 0x87, 0x49, 0x8A,
    0x69, 0x8D, 0x91, 0x8F, 0xB1, 0x92, 0xD9, 0x95, 0xF9, 0x25, 0x03, 0x27, 0x23, 0x2A, 0x4B, 0x2D, 0x6B, 0x2F, 0x93,
    0x32, 0xB3, 0x35, 0xDB, 0x37, 0xFB, 0xC7, 0x04, 0xCA, 0x24, 0xCD, 0x4C, 0xCF, 0x6C, 0xD2, 0x94, 0xD5, 0xB4, 0xD7,
    0xDC, 0xDA, 0xFC, 0x6A, 0x06, 0x6D, 0x26, 0x6F, 0x4E, 0x72, 0x6E, 0x75, 0x96, 0x77, 0xB6, 0x7A, 0xDE, 0x7D, 0xFE,
    0xED, 0x07, 0xEF, 0x27, 0xF2, 0x4F, 0xF5, 0x6F, 0xF7, 0x97, 0xFA, 0xB7, 0xFD, 0xDF, 0xFF, 0xFF, 0x00, 0x05, 0x0A,
    0x10, 0x15, 0x1B, 0x20, 0x25, 0x2B, 0x30, 0x36, 0x3B, 0x41, 0x46, 0x4B, 0x51, 0x56, 0x5C, 0x61, 0x67, 0x6C, 0x71,
    0x77, 0x7C, 0x82, 0x87, 0x8D, 0x92, 0x97, 0x9D, 0xA2, 0xA8, 0xAD, 0xB3, 0xB8, 0xBD, 0xC3, 0xC8, 0xCE, 0xD3, 0xD9,
    0xDE, 0xE3, 0xE9, 0xEE, 0xF4, 0xF9, 0xFF };
#else
const std::array<uint8_t, 122> COMPRESSED_IMAGE = { 0x19, 0x15, 0x08, 0x00, 0x08, 0x00, 0x06, 0x00, 0x10, 0x00, 0x00,
    0x00, 0x02, 0x00, 0x00, 0x00, 0x62, 0x00, 0x00, 0x00, 0x60, 0x00, 0x00, 0x00, 0xF0, 0x51, 0x00, 0x00, 0x0D, 0x05,
    0x21, 0x0A, 0x35, 0x10, 0x49, 0x15, 0x5D, 0x1B, 0x70, 0x20, 0x84, 0x25, 0x2B, 0x2B, 0x2F, 0x30, 0x39, 0x36, 0x46,
    0x3B, 0x56, 0x41, 0x68, 0x46, 0x79, 0x4B, 0x8C, 0x51, 0x57, 0x56, 0x5A, 0x5C, 0x5F, 0x61, 0x67, 0x67, 0x72, 0x6C,
    0x7F, 0x71, 0x8E, 0x77, 0x9E, 0x7C, 0x84, 0x82, 0x85, 0x87, 0x89, 0x8D, 0x8F, 0x92, 0x96, 0x97, 0xA0, 0x9D, 0xAC,
    0xA2, 0xB9, 0xA8, 0xB0, 0xAD, 0xB2, 0xB3, 0xB4, 0xB8, 0xB9, 0xBD, 0xBF, 0xC3, 0xC6, 0xC8, 0xCF, 0xCE, 0xDA, 0xD3,
    0xDD, 0xD9, 0xDE, 0xDE, 0xE0, 0xE3, 0xE4, 0xE9, 0xE8, 0xEE, 0xEE, 0xF4, 0xF6, 0xF9, 0xFE, 0xFF };
#endif

#if LV_COLOR_DEPTH == 16
// This build draws RGB565 and RGB565A8.
const std::array<uint8_t, 156>& DrawnImage() {
    return OPAQUE_RGB565A8;
}

const std::array<uint8_t, 108>& UndrawnImage() {
    return OPAQUE_AL88;
}

constexpr std::string_view DRAWN_FORMATS_TEXT = "0x12 RGB565, 0x14 RGB565A8";
constexpr uint8_t DRAWN_FORMAT = LV_COLOR_FORMAT_RGB565A8;
constexpr uint8_t UNDRAWN_FORMAT = LV_COLOR_FORMAT_AL88;
#else
// This build draws L8 and AL88.
const std::array<uint8_t, 108>& DrawnImage() {
    return OPAQUE_AL88;
}

const std::array<uint8_t, 108>& UndrawnImage() {
    return OPAQUE_RGB565;
}

constexpr std::string_view DRAWN_FORMATS_TEXT = "0x06 L8, 0x15 AL88";
constexpr uint8_t DRAWN_FORMAT = LV_COLOR_FORMAT_AL88;
constexpr uint8_t UNDRAWN_FORMAT = LV_COLOR_FORMAT_RGB565;
#endif

std::shared_ptr<const AssetProvider> Images() {
    return Assets().Find(AssetKind::IMAGES);
}

void StoreImage(std::string_view name, std::span<const uint8_t> bytes) {
    zassert_true(Images()->store->Save(name, bytes), "Expected %s to be stored.", std::string(name).c_str());
}

std::span<const uint8_t> HeadOf(std::span<const uint8_t> file) {
    return file.first(std::min<size_t>(file.size(), IMAGE_FILE_HEAD_SIZE));
}

} // namespace

ZTEST(ui_controller, test_the_images_kind_lists_bin_svg_and_lvimg_files_and_the_formats_the_build_draws) {
    const auto images = Images();

    zassert_true(
        std::ranges::equal(images->extensions, std::initializer_list<std::string_view>{ ".bin", ".svg", ".lvimg" })
    );

    // The formats of this suite's colour depth, as LVGL numbers them.
#if LV_COLOR_DEPTH == 16
    zassert_true(std::ranges::equal(images->image.formats, std::initializer_list<uint32_t>{ 0x12, 0x14 }));
#else
    zassert_true(std::ranges::equal(images->image.formats, std::initializer_list<uint32_t>{ 0x06, 0x15 }));
#endif
#ifdef CONFIG_EERIE_LEAP_UI_IMAGE_LZ4
    // LVGL's number for LZ4.
    zassert_true(std::ranges::equal(images->image.compressions, std::initializer_list<uint32_t>{ 2 }));
#else
    zassert_true(images->image.compressions.empty());
#endif

    zassert_equal(images->content_head_size, 24U);
    zassert_equal(images->pixel_format, static_cast<uint32_t>(LV_COLOR_FORMAT_NATIVE_WITH_ALPHA));
    zassert_true(static_cast<bool>(images->image.get_info));
    zassert_true(static_cast<bool>(images->check_content));
}

ZTEST(ui_controller, test_other_kinds_list_no_image_files_and_check_nothing) {
    for(const auto kind : { AssetKind::ANIMATIONS, AssetKind::FONTS }) {
        const auto provider = Assets().Find(kind);
        zassert_true(provider->image.formats.empty());
        zassert_true(provider->image.compressions.empty());
        zassert_false(static_cast<bool>(provider->image.get_info));
        zassert_false(static_cast<bool>(provider->check_content));
        zassert_equal(provider->content_head_size, 0U);
    }
}

ZTEST(ui_controller, test_a_stored_image_file_gives_its_facts) {
    const auto& file = DrawnImage();
    StoreImage("gear_8x6.lvimg", file);

    const auto info = Images()->image.get_info("gear_8x6.lvimg");
    zassert_true(info.has_value());
    zassert_equal(info->width, 8U);
    zassert_equal(info->height, 6U);
    zassert_equal(info->format, DRAWN_FORMAT);
    zassert_equal(info->compression, 0U);

    // The extension's case makes no difference to the kind, as the volume's names don't either.
    StoreImage("GEAR_8X6.LVIMG", file);
    zassert_true(Images()->image.get_info("GEAR_8X6.LVIMG").has_value());
}

// A compressed file is listed with its method where the build decompresses it, and is no image where it does not.
ZTEST(ui_controller, test_a_compressed_image_file_is_judged_by_what_the_build_decompresses) {
    const std::span<const uint8_t> file(COMPRESSED_IMAGE);
    StoreImage("packed_8x6.lvimg", file);
    const auto& check = Images()->check_content;
    const auto info = Images()->image.get_info("packed_8x6.lvimg");
    const auto verdict = check("packed_8x6.lvimg", file.size(), HeadOf(file));

#ifdef CONFIG_EERIE_LEAP_UI_IMAGE_LZ4
    zassert_true(info.has_value());
    zassert_equal(info->width, 8U);
    zassert_equal(info->height, 6U);
    zassert_equal(info->format, DRAWN_FORMAT);
    zassert_equal(info->compression, static_cast<uint8_t>(LV_IMAGE_COMPRESS_LZ4));
    zassert_false(verdict.has_value(), "Refused: %s", verdict.has_value() ? verdict->c_str() : "");

    // The length is the headers and the compressed bytes; a byte more or less is another file.
    const auto longer = check("packed_8x6.lvimg", file.size() + 1, HeadOf(file));
    zassert_true(longer.has_value());
    char expected[128];
    snprintf(
        expected, sizeof(expected), "The compressed data is %zu bytes, so the file is %zu bytes long; this one is %zu.",
        file.size() - IMAGE_FILE_HEAD_SIZE, file.size(), file.size() + 1
    );
    zassert_true(*longer == expected, "Unexpected message: %s", longer->c_str());
#else
    zassert_false(info.has_value());
    zassert_true(verdict.has_value());
    zassert_true(*verdict == "The image is compressed, and this unit decompresses no images.");
#endif
}

ZTEST(ui_controller, test_a_broken_missing_or_raw_file_gives_no_facts) {
    const auto& file = DrawnImage();

    // One byte short.
    StoreImage("short.lvimg", std::span<const uint8_t>(file).first(file.size() - 1));
    zassert_false(Images()->image.get_info("short.lvimg").has_value());

    // A byte more.
    std::vector<uint8_t> longer(file.begin(), file.end());
    longer.push_back(0);
    StoreImage("longer.lvimg", longer);
    zassert_false(Images()->image.get_info("longer.lvimg").has_value());

    // A format the build doesn't draw.
    StoreImage("undrawn.lvimg", UndrawnImage());
    zassert_false(Images()->image.get_info("undrawn.lvimg").has_value());

    // Under 12 bytes, and empty.
    StoreImage("tiny.lvimg", std::span<const uint8_t>(file).first(5));
    zassert_false(Images()->image.get_info("tiny.lvimg").has_value());
    StoreImage("empty.lvimg", std::span<const uint8_t>());
    zassert_false(Images()->image.get_info("empty.lvimg").has_value());

    // Missing.
    zassert_false(Images()->image.get_info("nothing_here.lvimg").has_value());

    // A raw file and a document are not such images, whatever their first bytes are.
    StoreImage("raw.bin", file);
    zassert_false(Images()->image.get_info("raw.bin").has_value());
    StoreImage("icon.svg", file);
    zassert_false(Images()->image.get_info("icon.svg").has_value());
}

ZTEST(ui_controller, test_an_upload_of_an_image_file_is_judged_by_its_head) {
    const auto& file = DrawnImage();
    const auto& check = Images()->check_content;

    zassert_false(check("gear_8x6.lvimg", file.size(), HeadOf(file)).has_value());

    // The head alone is enough: the file's length is what the client announced.
    const auto longer = check("gear_8x6.lvimg", file.size() + 1, HeadOf(file));
    zassert_true(longer.has_value());
    char longer_expected[128];
    snprintf(
        longer_expected, sizeof(longer_expected),
        "A 8 by 6 image in colour format 0x%02X with stride 16 is %zu bytes long; this file is %zu.", DRAWN_FORMAT,
        file.size(), file.size() + 1
    );
    zassert_true(*longer == longer_expected, "Unexpected message: %s", longer->c_str());

    const auto undrawn = check("other.lvimg", UndrawnImage().size(), HeadOf(UndrawnImage()));
    zassert_true(undrawn.has_value());
    char expected[128];
    snprintf(
        expected, sizeof(expected), "Colour format 0x%02X is not one this unit draws (it draws %s).", UNDRAWN_FORMAT,
        std::string(DRAWN_FORMATS_TEXT).c_str()
    );
    zassert_true(*undrawn == expected, "Unexpected message: %s", undrawn->c_str());

    const std::array<uint8_t, 4> not_an_image{ 0x00, 0x01, 0x02, 0x03 };
    const auto too_short = check("x.lvimg", not_an_image.size(), not_an_image);
    zassert_true(too_short.has_value());
    zassert_true(*too_short == "An image file starts with a 12-byte header; this one is 4 bytes long.");

    // The extension decides, ignoring ASCII case.
    zassert_true(check("X.LVIMG", not_an_image.size(), not_an_image).has_value());
}

ZTEST(ui_controller, test_raw_and_svg_uploads_are_not_checked) {
    const std::array<uint8_t, 4> anything{ 0x00, 0x01, 0x02, 0x03 };
    const auto& check = Images()->check_content;

    zassert_false(check("raw.bin", anything.size(), anything).has_value());
    zassert_false(check("icon.svg", anything.size(), anything).has_value());
}

// Configure() reads the stored configuration and must have found usable groups.
ZTEST(ui_controller, test_the_controller_starts_on_a_configured_screen_group) {
    auto active_screen_group_id = Navigation().GetActiveGroupId();

    zassert_true(active_screen_group_id.has_value(), "Expected an active screen group.");
    zassert_equal(*active_screen_group_id, FIRST_GROUP_ID);
    zassert_false(Navigation().IsOverlayActive());
}

// An overlay shares a screen_group_id with a real screen; Configure() must skip it rather
// than render it into that group, and navigation must still be able to move.
ZTEST(ui_controller, test_group_navigation_works_alongside_a_configured_overlay) {
    zassert_equal(Navigation().Next(), 0, "Expected the next group to be reachable.");
    k_msleep(SETTLE_MS);

    auto active_screen_group_id = Navigation().GetActiveGroupId();
    zassert_true(active_screen_group_id.has_value());
    zassert_not_equal(*active_screen_group_id, FIRST_GROUP_ID, "Expected the group to have changed.");

    zassert_equal(Navigation().GoToGroup(FIRST_GROUP_ID), 0);
    k_msleep(SETTLE_MS);
}

// The whole ShowOverlay path: event -> ScreenFactory -> OverlayHost::Push. Any
// failure along it reconciles by closing, so an overlay still active after the
// bus has settled is proof the push succeeded.
ZTEST(ui_controller, test_showing_a_configured_overlay_keeps_it_active) {
    zassert_equal(Navigation().ShowOverlay(CONFIGURED_OVERLAY_ID), 0);
    k_msleep(SETTLE_MS);

    zassert_true(Navigation().IsOverlayActive(), "Expected the overlay to have been pushed.");
}

ZTEST(ui_controller, test_an_overlay_can_reopen_above_another_group) {
    // The group's initial render runs on the UI work queue; opening the overlay then allocates and redraws above it.
    zassert_equal(Navigation().GoToGroup(SECOND_GROUP_ID), 0);
    k_msleep(SETTLE_MS);

    for(int i = 0; i < 3; ++i) {
        zassert_equal(Navigation().ShowOverlay(CONFIGURED_OVERLAY_ID), 0);
        k_msleep(SETTLE_MS);
        zassert_true(Navigation().IsOverlayActive());
        zassert_equal(Navigation().CloseOverlay(), 0);
        k_msleep(SETTLE_MS);
        zassert_false(Navigation().IsOverlayActive());
        zassert_equal(*Navigation().GetActiveGroupId(), SECOND_GROUP_ID);
    }
}

// An overlay is built long after Configure() broadcast the settings state, so the
// bindings its widgets just resolved have to be seeded again or they keep their defaults.
ZTEST(ui_controller, test_showing_an_overlay_asks_settings_owners_to_republish) {
    k_sem requested{};
    k_sem_init(&requested, 0, K_SEM_MAX_LIMIT);

    AnySubscription subscription = CreateScopedSubscription(
        SettingsEventsChannel::GetInstance(), SettingsEventType::StateRequested,
        [&requested](const SettingsEventsChannel::EventMessage&) {
            k_sem_give(&requested);
        }
    );
    zassert_not_null(subscription.get(), "Expected to subscribe to settings events.");

    zassert_equal(Navigation().ShowOverlay(CONFIGURED_OVERLAY_ID), 0);

    zassert_equal(
        k_sem_take(&requested, K_MSEC(DISPATCH_TIMEOUT_MS)), 0, "Expected the overlay to request the settings state."
    );
}

ZTEST(ui_controller, test_an_active_overlay_blocks_group_navigation) {
    zassert_equal(Navigation().ShowOverlay(CONFIGURED_OVERLAY_ID), 0);
    k_msleep(SETTLE_MS);

    zassert_equal(Navigation().Next(), -EBUSY);
    zassert_equal(Navigation().Previous(), -EBUSY);
    zassert_equal(Navigation().GoToGroup(FIRST_GROUP_ID), -EBUSY);
    zassert_equal(Navigation().ShowOverlay(CONFIGURED_OVERLAY_ID), -EBUSY);
}

ZTEST(ui_controller, test_closing_an_overlay_restores_group_navigation) {
    zassert_equal(Navigation().ShowOverlay(CONFIGURED_OVERLAY_ID), 0);
    k_msleep(SETTLE_MS);

    zassert_equal(Navigation().CloseOverlay(), 0);
    k_msleep(SETTLE_MS);

    zassert_false(Navigation().IsOverlayActive());
    zassert_equal(Navigation().Next(), 0, "Expected group navigation to work again.");
    k_msleep(SETTLE_MS);
}

// A screen id that is not a configured overlay: the service has already taken the
// optimistic state, so the controller has to hand it back or navigation stays stuck.
ZTEST(ui_controller, test_an_unknown_overlay_id_reconciles_navigation) {
    zassert_equal(Navigation().ShowOverlay(UNKNOWN_SCREEN_ID), 0);
    zassert_true(Navigation().IsOverlayActive(), "Expected the request to be taken optimistically.");

    k_msleep(SETTLE_MS);

    zassert_false(Navigation().IsOverlayActive(), "Expected the failed show to close itself.");
    zassert_equal(Navigation().Next(), 0, "Expected group navigation to be unblocked.");
    k_msleep(SETTLE_MS);
}

// A non-overlay screen must not be showable as one, even though its id exists.
ZTEST(ui_controller, test_a_non_overlay_screen_id_reconciles_navigation) {
    zassert_equal(Navigation().ShowOverlay(FIRST_GROUP_ID), 0);
    k_msleep(SETTLE_MS);

    zassert_false(Navigation().IsOverlayActive(), "Expected a plain screen to be refused as an overlay.");
}

// Nothing to close is reported as such, and navigation stays where it is.
ZTEST(ui_controller, test_closing_with_no_overlay_open_is_refused) {
    zassert_equal(Navigation().CloseOverlay(), -ENOENT);
    k_msleep(SETTLE_MS);

    zassert_false(Navigation().IsOverlayActive());
    zassert_true(Navigation().GetActiveGroupId().has_value());
}

ZTEST(ui_controller, test_drag_tracks_the_finger_without_a_clock_and_can_be_undone) {
    Touch finger;
    finger.Move(320, 230);
    finger.Move(280, 232);
    k_msleep(SETTLE_MS);
    zassert_true(Navigation().GetActiveGroupId() == FIRST_GROUP_ID);
    {
        ScopedLvglLock lvgl_guard;
        auto* incoming = lv_obj_get_child(lv_obj_get_child(lv_screen_active(), 0), -1);
        const auto travel = lv_display_get_horizontal_resolution(nullptr) * 3 / 4;
        zassert_equal(lv_obj_get_x(incoming), travel - 40);
        zassert_within(lv_obj_get_style_opa_layered(incoming, LV_PART_MAIN), 40 * LV_OPA_COVER / travel, 1);
        finger.Move(140, 231);
        lv_obj_update_layout(incoming);
        zassert_equal(lv_obj_get_x(incoming), travel - 180);
        finger.Move(300, 230);
        lv_obj_update_layout(incoming);
        zassert_equal(lv_obj_get_x(incoming), travel - 20);
        finger.Lift();
    }
    k_msleep(SETTLE_MS);
    zassert_true(Navigation().GetActiveGroupId() == FIRST_GROUP_ID);
    ScopedLvglLock lvgl_guard;
    zassert_true(lv_obj_is_hidden(lv_obj_get_child(lv_obj_get_child(lv_screen_active(), 0), -1)));
}

ZTEST(ui_controller, test_swipe_preview_does_not_wait_for_an_idle_renderer) {
    struct Drag {
        Touch finger;
        int passes = 0;
        bool preview_visible = false;
    } drag;

    // On the S3 a 33 ms redraw leaves the 16 ms timer due again. native_sim needs
    // an explicit frame cost to advance time without putting the renderer to sleep.
    lv_timer_t* busy = nullptr;
    {
        ScopedLvglLock lvgl_guard;
        busy = lv_timer_create(
            [](lv_timer_t* timer) {
                auto& state = *static_cast<Drag*>(lv_timer_get_user_data(timer));
                if(++state.passes == 1) {
                    state.finger.Move(320, 230);
                    state.finger.Move(160, 230);
                }
                if(state.passes < 4) {
                    lv_obj_invalidate(lv_screen_active());
                    k_busy_wait(33'000);
                    return;
                }
                auto* incoming = lv_obj_get_child(lv_obj_get_child(lv_screen_active(), 0), -1);
                state.preview_visible = !lv_obj_is_hidden(incoming)
                    && lv_obj_get_style_translate_x(incoming, LV_PART_MAIN) > 0;
                state.finger.Lift();
                lv_timer_pause(timer);
            },
            16, &drag
        );
    }
    k_msleep(SETTLE_MS);
    {
        ScopedLvglLock lvgl_guard;
        lv_timer_delete(busy);
    }
    zassert_true(drag.preview_visible, "The incoming group must follow the finger before release");
    zassert_true(Navigation().GetActiveGroupId() == SECOND_GROUP_ID);
}

ZTEST(ui_controller, test_short_hold_cancels_but_a_short_flick_commits_once) {
    Touch finger;
    finger.Move(250, 220);
    finger.Move(196, 220);
    k_msleep(SETTLE_MS);
    finger.Lift();
    k_msleep(SETTLE_MS);
    zassert_true(Navigation().GetActiveGroupId() == FIRST_GROUP_ID);

    finger.Move(250, 220);
    finger.Move(196, 220);
    finger.Lift();
    k_msleep(SETTLE_MS);
    zassert_true(Navigation().GetActiveGroupId() == SECOND_GROUP_ID);
    zassert_ok(Navigation().Back());
    k_msleep(SETTLE_MS);
    zassert_true(Navigation().GetActiveGroupId() == FIRST_GROUP_ID);
}

ZTEST(ui_controller, test_swipe_up_shows_the_overlay_and_swipe_down_closes_it) {
    Touch finger;
    finger.Move(233, 340);
    finger.Move(233, 224);
    k_msleep(SETTLE_MS);
    zassert_false(Navigation().IsOverlayActive());
    {
        ScopedLvglLock lvgl_guard;
        auto* host = lv_obj_get_child(lv_layer_top(), 0);
        zassert_equal(lv_obj_get_y(lv_obj_get_child(host, -1)), 466 - 116);
        zassert_equal(lv_obj_get_style_opa(lv_obj_get_child(host, 0), LV_PART_MAIN), 116 * 255 / 466);
    }
    finger.Move(233, 223);
    finger.Lift();
    k_msleep(SETTLE_MS);
    zassert_true(Navigation().GetActiveOverlayId() == CONFIGURED_OVERLAY_ID);

    // Check the actual top layer, not just the navigation service's optimistic selection.
    {
        ScopedLvglLock lvgl_guard;
        auto* host = lv_obj_get_child(lv_layer_top(), 0);
        zassert_not_null(host);
        auto* group = lv_obj_get_child(host, -1);
        zassert_not_null(group);
        zassert_true(lv_obj_is_visible(group));
        zassert_equal(lv_obj_get_y(group), 0);
    }

    finger.Move(233, 120);
    finger.Move(233, 236);
    k_msleep(SETTLE_MS);
    {
        ScopedLvglLock lvgl_guard;
        auto* host = lv_obj_get_child(lv_layer_top(), 0);
        zassert_equal(lv_obj_get_y(lv_obj_get_child(host, -1)), 116);
    }
    finger.Lift();
    k_msleep(SETTLE_MS);
    zassert_true(Navigation().IsOverlayActive(), "116 pixels is just under a quarter of 466");
    finger.Move(233, 120);
    finger.Move(233, 237);
    finger.Lift();
    k_msleep(SETTLE_MS);

    zassert_false(Navigation().IsOverlayActive(), "Expected the swipe to close the overlay.");
    zassert_equal(*Navigation().GetActiveGroupId(), FIRST_GROUP_ID);
}

ZTEST(ui_controller, test_pinning_during_a_drag_discards_the_pending_selection) {
    Touch finger;
    finger.Move(100, 200);
    finger.Move(245, 200);
    k_msleep(SETTLE_MS);
    fixture.controller->SetNavigationPinned(true);
    finger.Lift();
    fixture.controller->SetNavigationPinned(false);
    k_msleep(SETTLE_MS);
    zassert_true(Navigation().GetActiveGroupId() == FIRST_GROUP_ID);
    zassert_ok(Navigation().Next());
    k_msleep(SETTLE_MS);
    zassert_true(Navigation().GetActiveGroupId() == SECOND_GROUP_ID);
}

// Only a drag that moves something stops being a press. With no overlay open, a downward drag has nothing to close.
ZTEST(ui_controller, test_a_drag_with_nothing_to_move_stays_a_press) {
    int clicks = 0;
    lv_obj_t* button = nullptr;
    {
        ScopedLvglLock lvgl_guard;
        button = lv_button_create(lv_obj_get_child(lv_screen_active(), 0));
        // As ButtonControl does, so that the press reaches the swipe root.
        lv_obj_set_event_bubble(button, true);
        lv_obj_set_size(button, 120, 120);
        lv_obj_center(button);
        lv_obj_add_event_cb(
            button,
            [](lv_event_t* event) {
                ++*static_cast<int*>(lv_event_get_user_data(event));
            },
            LV_EVENT_CLICKED, &clicks
        );
    }
    {
        Touch finger;
        finger.Move(233, 220);
        finger.Move(233, 250);
        finger.Lift();
        zassert_equal(clicks, 1, "A downward drag with no overlay open stays a tap");
        finger.Move(250, 233);
        finger.Move(230, 233);
        finger.Lift();
        k_msleep(SETTLE_MS);
        zassert_equal(clicks, 1, "A swipe the view took is not a tap");
    }
    zassert_false(Navigation().IsOverlayActive());
    zassert_true(Navigation().GetActiveGroupId() == FIRST_GROUP_ID);
    ScopedLvglLock lvgl_guard;
    lv_obj_delete(button);
}

void CountRefresh(lv_event_t* e) {
    static_cast<std::atomic<int>*>(lv_event_get_user_data(e))->fetch_add(1);
}

// The renderer used to sleep for what lv_timer_handler() returned, and for good when no timer was due, so a change
// made from another thread waited out the sleep or was never drawn.
ZTEST(ui_controller, test_a_change_from_another_thread_is_drawn_without_a_forced_refresh) {
    std::atomic<int> refreshes = 0;
    lv_display_t* display = nullptr;

    {
        ScopedLvglLock lvgl_guard;
        display = lv_display_get_default();
        zassert_not_null(display);
        lv_display_add_event_cb(display, CountRefresh, LV_EVENT_REFR_READY, &refreshes);
    }

    // Let a frame in flight finish, so that the next one is the one this test asks for.
    k_msleep(SETTLE_MS);
    const int before = refreshes.load();

    {
        ScopedLvglLock lvgl_guard;
        lv_obj_invalidate(lv_screen_active());
    }

    const int64_t deadline = k_uptime_get() + (int64_t{ 5 } * LV_DEF_REFR_PERIOD);
    while(refreshes.load() == before && k_uptime_get() < deadline)
        k_msleep(1);

    const int after = refreshes.load();

    {
        ScopedLvglLock lvgl_guard;
        lv_display_remove_event_cb_with_user_data(display, CountRefresh, &refreshes);
    }

    zassert_true(after > before, "Expected the renderer to draw an invalidation from another thread.");
}

// The kinds go with the controller, which the suite above keeps to its end, so this one builds its own.
ZTEST_SUITE(ui_controller_assets, NULL, NULL, NULL, NULL, NULL);

ZTEST(ui_controller_assets, test_destroying_the_controller_unregisters_its_asset_kinds) {
    auto fs_service = FormatFs();
    auto config_work_queue = StartConfigWorkQueue();

    auto assets_manager = std::make_shared<AssetsManager>();
    auto controller = std::make_shared<UiController>(fs_service, config_work_queue, nullptr, assets_manager);
    zassert_equal(controller->Initialize(), 0, "Expected the UI controller to initialize.");

    CheckProvider(
        *assets_manager, AssetKind::IMAGES, "images", "ui_assets/images", { ".bin", ".svg", ".lvimg" },
        CONFIG_EERIE_LEAP_UI_IMAGE_MAX_SIZE
    );
    CheckProvider(
        *assets_manager, AssetKind::ANIMATIONS, "animations", "ui_assets/animations", { ".json" },
        CONFIG_EERIE_LEAP_UI_ANIMATION_MAX_SIZE
    );
    CheckProvider(
        *assets_manager, AssetKind::FONTS, "fonts", "ui_assets/fonts", { ".ttf" }, CONFIG_EERIE_LEAP_UI_FONT_MAX_SIZE
    );

    controller.reset();

    zassert_is_null(assets_manager->Find(AssetKind::IMAGES).get(), "Expected the images to go with the controller.");
    zassert_is_null(
        assets_manager->Find(AssetKind::ANIMATIONS).get(), "Expected the animations to go with the controller."
    );
    zassert_is_null(assets_manager->Find(AssetKind::FONTS).get(), "Expected the fonts to go with the controller.");
    zassert_true(assets_manager->GetProviders().empty());
}

// A unit that stores a UI configuration keeps it: a unit that stores none shows nothing.
ZTEST_SUITE(ui_controller_stored, NULL, NULL, NULL, NULL, NULL);

ZTEST(ui_controller_stored, test_a_stored_configuration_survives_initialize) {
    EnsureBus();
    auto fs_service = FormatFs();
    auto config_work_queue = StartConfigWorkQueue();

    // What an earlier boot, or a client, stored.
    {
        auto cbor_service = std::make_unique<CborConfigurationService<CborUiConfig>>(
            "ui_config", fs_service, config_work_queue
        );
        UiConfigurationManager manager(std::move(cbor_service));
        zassert_true(manager.Update(MakeConfiguration({ 7, 8 })));
    }
    const auto stored = StoredBytes(*fs_service);
    zassert_true(!stored.empty(), "Expected the configuration to be stored.");

    auto assets_manager = std::make_shared<AssetsManager>();
    auto controller = std::make_shared<UiController>(fs_service, config_work_queue, nullptr, assets_manager);
    zassert_equal(controller->Initialize(), 0, "Expected the UI controller to initialize.");

    zassert_true(StoredBytes(*fs_service) == stored, "Expected the stored bytes to be as they were.");

    const auto configuration = controller->GetConfigurationManager()->Get();
    zassert_equal(configuration->screen_configurations.size(), 2U);
    zassert_equal(configuration->active_screen_group_id, 7U);

    // The screens shown are the stored ones.
    const auto navigation = controller->GetNavigationService();
    zassert_true(navigation->GetActiveGroupId().has_value());
    zassert_equal(*navigation->GetActiveGroupId(), 7U);
    zassert_equal(navigation->GoToGroup(FIRST_GROUP_ID), -ENOENT, "Expected a group that was not stored to be absent.");
}

// A unit that stores nothing shows nothing, until a client stores a UI.
ZTEST(ui_controller_stored, test_a_unit_with_nothing_stored_shows_nothing) {
    EnsureBus();
    auto fs_service = FormatFs();
    auto config_work_queue = StartConfigWorkQueue();

    auto assets_manager = std::make_shared<AssetsManager>();
    auto controller = std::make_shared<UiController>(fs_service, config_work_queue, nullptr, assets_manager);
    zassert_equal(controller->Initialize(), 0, "Expected the UI controller to initialize.");

    zassert_true(controller->GetConfigurationManager()->Get()->screen_configurations.empty());
    zassert_false(controller->GetNavigationService()->GetActiveGroupId().has_value());
    zassert_false(controller->IsShowingScreens());
}

// The fonts kind serves the three fonts in flash, by the names saved configurations use, and the other kinds none.
ZTEST_SUITE(ui_controller_fonts, NULL, NULL, NULL, NULL, NULL);

ZTEST(ui_controller_fonts, test_the_fonts_kind_serves_the_built_in_fonts_and_the_other_kinds_none) {
    EnsureBus();
    auto fs_service = FormatFs();
    auto config_work_queue = StartConfigWorkQueue();

    auto assets_manager = std::make_shared<AssetsManager>();
    auto controller = std::make_shared<UiController>(fs_service, config_work_queue, nullptr, assets_manager);
    zassert_equal(controller->Initialize(), 0, "Expected the UI controller to initialize.");

    const auto fonts = assets_manager->Find(AssetKind::FONTS);
    zassert_not_null(fonts.get());

#ifdef CONFIG_EERIE_LEAP_UI_BUILTIN_FONTS
    zassert_equal(fonts->built_ins.size(), 3U);
    zassert_true(fonts->built_ins[0].name == "Rubik-Medium.ttf");
    zassert_true(fonts->built_ins[1].name == "Montserrat-Medium.ttf");
    zassert_true(fonts->built_ins[2].name == "Inconsolata-Bold.ttf");

    for(const auto& built_in : fonts->built_ins) {
        zassert_true(!built_in.data.empty());
        zassert_equal(
            eerie_leap::subsys::assets::FindBuiltIn(*fonts, built_in.name), &built_in,
            "Expected a built-in to be found by its name."
        );
        zassert_false(
            fonts->store->GetSize(built_in.name).has_value(), "Expected no copy of a built-in on the volume."
        );
    }
#else
    zassert_true(fonts->built_ins.empty());
#endif

    zassert_true(assets_manager->Find(AssetKind::IMAGES)->built_ins.empty());
    zassert_true(assets_manager->Find(AssetKind::ANIMATIONS)->built_ins.empty());
}

namespace {

constexpr int REBUILD_TIMEOUT_MS = 5000;
constexpr int POLL_MS = 20;
constexpr uint32_t STORED_GROUP_ID = 5;
constexpr uint32_t SECOND_STORED_GROUP_ID = 6;

// A rebuild is done when the controller has replayed the state to the new screens: the last thing it does.
struct RebuildFixture {
    std::shared_ptr<FsService> fs_service;
    std::shared_ptr<WorkQueueThread> config_work_queue;
    std::shared_ptr<UiController> controller;
    std::shared_ptr<UiConfigurationManager> manager;
    std::shared_ptr<NavigationService> navigation_service;
    // What logging's stop hangs on: it is told of every stored configuration, and must not be told of a preview.
    std::shared_ptr<ConfigurationService> configuration_service;
    std::atomic<int> stored_count = 0;

    k_sem replayed{};
    std::atomic<int> replay_count = 0;
    k_sem settings_requested{};
    AnySubscription settings_subscription;
};

RebuildFixture rebuild;

void* RebuildSetup() {
    EnsureBus();

    rebuild.fs_service = FormatFs();
    rebuild.config_work_queue = StartConfigWorkQueue();

    rebuild.configuration_service = std::make_shared<ConfigurationService>();
    rebuild.configuration_service->RegisterConfigurationStoredHandler([](ConfigurationService::Type) {
        ++rebuild.stored_count;
    });
    rebuild.controller = std::make_shared<UiController>(
        rebuild.fs_service, rebuild.config_work_queue, rebuild.configuration_service, std::make_shared<AssetsManager>()
    );
    zassert_equal(rebuild.controller->Initialize(), 0, "Expected the UI controller to initialize.");
    // Nothing is stored yet, so there is nothing to show and Start() says so; the first stored configuration must
    // still be shown.
    zassert_not_equal(rebuild.controller->Start(), 0, "Expected nothing to show with nothing stored.");

    rebuild.manager = rebuild.controller->GetConfigurationManager();
    rebuild.navigation_service = rebuild.controller->GetNavigationService();

    k_sem_init(&rebuild.replayed, 0, K_SEM_MAX_LIMIT);
    k_sem_init(&rebuild.settings_requested, 0, K_SEM_MAX_LIMIT);

    rebuild.controller->SetStateReplay([] {
        ++rebuild.replay_count;
        k_sem_give(&rebuild.replayed);
    });

    rebuild.settings_subscription = CreateScopedSubscription(
        SettingsEventsChannel::GetInstance(), SettingsEventType::StateRequested,
        [](const SettingsEventsChannel::EventMessage&) {
            k_sem_give(&rebuild.settings_requested);
        }
    );
    zassert_not_null(rebuild.settings_subscription.get(), "Expected to subscribe to settings events.");

    return nullptr;
}

void RebuildBefore(void*) {
    if(rebuild.navigation_service->IsOverlayActive())
        rebuild.navigation_service->CloseOverlay();

    // Whatever a rebuild of the test before still sends has been sent once nothing arrives for a while.
    while(k_sem_take(&rebuild.replayed, K_MSEC(SETTLE_MS)) == 0) {
    }
    k_sem_reset(&rebuild.settings_requested);
    rebuild.replay_count = 0;
}

void RebuildTeardown(void*) {
    rebuild.configuration_service->RegisterConfigurationStoredHandler(nullptr);
    rebuild.settings_subscription.reset();
    rebuild.manager.reset();
    rebuild.navigation_service.reset();
    rebuild.controller.reset();
    rebuild.config_work_queue.reset();
    rebuild.fs_service.reset();
}

bool WaitForRebuild() {
    return k_sem_take(&rebuild.replayed, K_MSEC(REBUILD_TIMEOUT_MS)) == 0;
}

} // namespace

ZTEST_SUITE(ui_controller_rebuild, NULL, RebuildSetup, RebuildBefore, NULL, RebuildTeardown);

// The point of the handler: a stored configuration reaches the screen, and the owners are asked for what
// the new widgets' bindings missed.
ZTEST(ui_controller_rebuild, test_a_stored_configuration_rebuilds_the_screens_and_requests_the_state) {
    zassert_true(rebuild.manager->Update(MakeConfiguration({ STORED_GROUP_ID, SECOND_STORED_GROUP_ID })));

    zassert_true(WaitForRebuild(), "Expected the stored configuration to be built.");
    zassert_equal(
        k_sem_take(&rebuild.settings_requested, K_MSEC(DISPATCH_TIMEOUT_MS)), 0,
        "Expected the settings to be requested."
    );
    zassert_equal(rebuild.replay_count.load(), 1);

    zassert_true(rebuild.navigation_service->GetActiveGroupId().has_value());
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), STORED_GROUP_ID);
    zassert_equal(
        rebuild.navigation_service->GoToGroup(FIRST_GROUP_ID), -ENOENT,
        "Expected the groups that were not stored to be gone."
    );
    zassert_equal(
        rebuild.navigation_service->GoToGroup(SECOND_GROUP_ID), -ENOENT,
        "Expected the groups that were not stored to be gone."
    );

    // The new groups are navigable, from the new start group.
    zassert_equal(rebuild.navigation_service->Next(), 0);
    k_msleep(SETTLE_MS);
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), SECOND_STORED_GROUP_ID);
}

// An overlay of the old screens would otherwise sit over the new ones, and block navigation.
ZTEST(ui_controller_rebuild, test_a_rebuild_dismisses_an_open_overlay) {
    constexpr uint32_t CONFIGURED_OVERLAY_ID = 40;

    zassert_true(
        rebuild.manager->Update(MakeConfiguration({ STORED_GROUP_ID, SECOND_STORED_GROUP_ID }, CONFIGURED_OVERLAY_ID))
    );
    zassert_true(WaitForRebuild());

    zassert_equal(rebuild.navigation_service->ShowOverlay(CONFIGURED_OVERLAY_ID), 0);
    k_msleep(SETTLE_MS);
    zassert_true(rebuild.navigation_service->IsOverlayActive(), "Expected the overlay to be up.");
    zassert_equal(rebuild.navigation_service->Next(), -EBUSY);

    zassert_true(rebuild.manager->Update(MakeConfiguration({ SECOND_STORED_GROUP_ID, STORED_GROUP_ID })));
    zassert_true(WaitForRebuild());

    zassert_false(rebuild.navigation_service->IsOverlayActive());
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), SECOND_STORED_GROUP_ID);
    zassert_equal(rebuild.navigation_service->Next(), 0, "Expected navigation to work on the new screens.");
    k_msleep(SETTLE_MS);
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), STORED_GROUP_ID);
}

// A configuration a client uploads is stored as the bytes it sent, and shown the same way.
ZTEST(ui_controller_rebuild, test_a_client_apply_rebuilds_the_screens) {
    zassert_true(rebuild.manager->Update(MakeConfiguration({ STORED_GROUP_ID })));
    zassert_true(WaitForRebuild());
    const auto uploaded = rebuild.manager->GetCborConfiguration();
    zassert_true(!uploaded.empty());

    zassert_true(rebuild.manager->Update(MakeConfiguration({ SECOND_STORED_GROUP_ID })));
    zassert_true(WaitForRebuild());
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), SECOND_STORED_GROUP_ID);

    std::array<char, 128> reason{};
    zassert_true(rebuild.manager->ApplyCborConfiguration(uploaded, reason), "Refused: %s", reason.data());

    zassert_true(WaitForRebuild(), "Expected the applied configuration to be built.");
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), STORED_GROUP_ID);
    zassert_equal(rebuild.navigation_service->GoToGroup(SECOND_STORED_GROUP_ID), -ENOENT);
}

// A configuration the unit refuses is stored by no one, so it is shown by no one.
ZTEST(ui_controller_rebuild, test_a_refused_apply_leaves_the_screens_alone) {
    zassert_true(rebuild.manager->Update(MakeConfiguration({ STORED_GROUP_ID })));
    zassert_true(WaitForRebuild());

    std::array<char, 128> reason{};
    const std::array<uint8_t, 3> garbage{ 0x01, 0x02, 0x03 };
    zassert_false(rebuild.manager->ApplyCborConfiguration(garbage, reason));

    zassert_not_equal(k_sem_take(&rebuild.replayed, K_MSEC(SETTLE_MS)), 0, "Expected no rebuild.");
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), STORED_GROUP_ID);
}

// Stores that follow each other leave the last one on screen, however many rebuilds that takes.
ZTEST(ui_controller_rebuild, test_stores_in_a_row_leave_the_last_one_shown) {
    constexpr uint32_t LAST_GROUP_ID = 13;

    for(const uint32_t group_id : { 11U, 12U, LAST_GROUP_ID })
        zassert_true(rebuild.manager->Update(MakeConfiguration({ group_id })));

    // However many rebuilds the stores made, the last one is the group shown once they are done.
    const int64_t deadline = k_uptime_get() + REBUILD_TIMEOUT_MS;
    while(rebuild.navigation_service->GetActiveGroupId() != LAST_GROUP_ID && k_uptime_get() < deadline)
        k_msleep(POLL_MS);

    zassert_true(rebuild.navigation_service->GetActiveGroupId() == LAST_GROUP_ID, "Expected the last store shown.");
    zassert_true(WaitForRebuild());
    zassert_true(rebuild.replay_count.load() >= 1);
}

// A stored configuration with no screens shows nothing, and the next one still builds.
ZTEST(ui_controller_rebuild, test_a_configuration_without_screens_leaves_no_groups) {
    auto empty = eerie_memory::make_shared_pmr<UiConfiguration>(Mrm::GetExtPmr());

    zassert_true(rebuild.manager->Update(std::move(empty)));
    zassert_true(WaitForRebuild());

    zassert_false(rebuild.navigation_service->GetActiveGroupId().has_value());
    zassert_equal(rebuild.navigation_service->GoToGroup(FIRST_GROUP_ID), -ENOENT);

    // And a configuration after it builds as usual.
    zassert_true(rebuild.manager->Update(MakeConfiguration({ STORED_GROUP_ID })));
    zassert_true(WaitForRebuild());
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), STORED_GROUP_ID);
}

// The first thing stored on a unit that showed nothing (nothing was stored) must reach the screen too:
// the view was never rendered, so it renders now.
ZTEST(ui_controller_rebuild, test_the_first_stored_configuration_is_shown) {
    zassert_true(rebuild.manager->Update(MakeConfiguration({ STORED_GROUP_ID })));
    zassert_true(WaitForRebuild());

    zassert_true(rebuild.controller->IsShowingScreens());
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), STORED_GROUP_ID);
}

// An event is delivered some time after it was published. One for the screens of a configuration that has since
// been replaced would show an overlay that navigation no longer holds, or a group that was not asked for.
ZTEST(ui_controller_rebuild, test_a_stale_navigation_event_is_dropped) {
    constexpr uint32_t CONFIGURED_OVERLAY_ID = 40;

    zassert_true(
        rebuild.manager->Update(MakeConfiguration({ STORED_GROUP_ID, SECOND_STORED_GROUP_ID }, CONFIGURED_OVERLAY_ID))
    );
    zassert_true(WaitForRebuild());
    k_sem_reset(&rebuild.settings_requested);

    // The navigation holds no overlay, so an event to show one is from before the rebuild.
    NavigationEventChannel::GetInstance().Publish(
        { .source_id = 0,
            .type = NavigationEventType::Changed,
            .payload = { { NavigationPayloadType::Action, static_cast<uint32_t>(NavigationAction::ShowOverlay) },
                { NavigationPayloadType::TargetScreenId, CONFIGURED_OVERLAY_ID } } }
    );
    zassert_not_equal(
        k_sem_take(&rebuild.settings_requested, K_MSEC(SETTLE_MS)), 0, "Expected the stale overlay not to be built."
    );
    zassert_false(rebuild.navigation_service->IsOverlayActive());

    // And a group that is not the one asked for last.
    NavigationEventChannel::GetInstance().Publish(
        { .source_id = 0,
            .type = NavigationEventType::Changed,
            .payload = { { NavigationPayloadType::Action, static_cast<uint32_t>(NavigationAction::ShowGroup) },
                { NavigationPayloadType::TargetGroupId, SECOND_STORED_GROUP_ID } } }
    );
    k_msleep(SETTLE_MS);
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), STORED_GROUP_ID);

    // The ones navigation asked for are still shown.
    zassert_equal(rebuild.navigation_service->ShowOverlay(CONFIGURED_OVERLAY_ID), 0);
    zassert_equal(k_sem_take(&rebuild.settings_requested, K_MSEC(DISPATCH_TIMEOUT_MS)), 0);
    zassert_true(rebuild.navigation_service->IsOverlayActive());
}

// ======== The UI preview ========

namespace {

// How long the tests give a lease of CONFIG_EERIE_LEAP_UI_PREVIEW_LEASE_MS to run out.
constexpr int LEASE_MS = CONFIG_EERIE_LEAP_UI_PREVIEW_LEASE_MS;
constexpr int OVERLAY_SCREEN_ID = 40;
constexpr uint32_t PREVIEW_GROUP_ID = 11;
constexpr uint32_t SECOND_PREVIEW_GROUP_ID = 12;
constexpr size_t STAGE_CHUNK_SIZE = 400;

UiPreviewService& Preview() {
    const auto service = rebuild.controller->GetPreviewService();
    zassert_not_null(service.get(), "Expected the controller to serve a preview.");

    return *service;
}

std::vector<uint8_t> Encode(const std::shared_ptr<UiConfiguration>& configuration) {
    const auto cbor_configuration = UiConfigurationCborParser().Serialize(*configuration);
    const auto bytes = CborSerializer<CborUiConfig>().Serialize(*cbor_configuration);

    return { bytes.begin(), bytes.end() };
}

uint32_t Crc(std::span<const uint8_t> bytes) {
    return crc32_ieee(bytes.data(), bytes.size());
}

UiPreviewError StageBytes(
    uint32_t token,
    std::span<const uint8_t> bytes,
    UiPreviewService::StageInfo& info,
    std::optional<uint32_t> rev = std::nullopt,
    std::optional<uint32_t> crc = std::nullopt
) {

    for(size_t offset = 0; offset < bytes.size(); offset += STAGE_CHUNK_SIZE) {
        const size_t size = std::min(STAGE_CHUNK_SIZE, bytes.size() - offset);
        const bool is_first = offset == 0;

        const UiPreviewService::StageRequest request{ .token = token,
            .offset = static_cast<uint32_t>(offset),
            .data = bytes.subspan(offset, size),
            .length = is_first ? std::optional<uint32_t>(bytes.size()) : std::nullopt,
            .crc = is_first ? std::optional<uint32_t>(crc.value_or(Crc(bytes))) : std::nullopt,
            .rev = is_first ? rev : std::nullopt };

        if(const auto error = Preview().Stage(request, info); error != UiPreviewError::OK)
            return error;
    }

    return UiPreviewError::OK;
}

UiPreviewError Stage(uint32_t token, const std::shared_ptr<UiConfiguration>& configuration) {
    UiPreviewService::StageInfo info;

    return StageBytes(token, Encode(configuration), info);
}

uint32_t BeginPreview(bool is_pinned = true) {
    UiPreviewService::BeginInfo info;
    zassert_equal(Preview().Begin(std::nullopt, is_pinned, info), UiPreviewError::OK);
    zassert_not_equal(info.token, 0U);

    return info.token;
}

bool WaitUntilGroupIs(uint32_t group_id) {
    const int64_t deadline = k_uptime_get() + REBUILD_TIMEOUT_MS;
    while(rebuild.navigation_service->GetActiveGroupId() != group_id && k_uptime_get() < deadline)
        k_msleep(POLL_MS);

    return rebuild.navigation_service->GetActiveGroupId() == group_id;
}

bool WaitUntilPreviewEnds() {
    const int64_t deadline = k_uptime_get() + LEASE_MS + REBUILD_TIMEOUT_MS;
    while(Preview().IsActive() && k_uptime_get() < deadline)
        k_msleep(POLL_MS);

    return !Preview().IsActive();
}

// A test that fails with a session open must not leave it for the next.
void PreviewAfter(void*) {
    const auto service = rebuild.controller->GetPreviewService();
    if(service != nullptr && service->IsActive()) {
        service->OnLinkDropped();
        zassert_true(WaitUntilPreviewEnds());
    }
}

// The outline over the screens: the last object of the top layer, if shown.
lv_obj_t* ShownOutline() {
    ScopedLvglLock lvgl_guard;

    lv_obj_t* layer = lv_layer_top();
    const auto count = lv_obj_get_child_count(layer);
    if(count == 0)
        return nullptr;

    lv_obj_t* outline = lv_obj_get_child(layer, static_cast<int32_t>(count) - 1);

    return lv_obj_is_hidden(outline) ? nullptr : outline;
}

void StoreAndShow(std::initializer_list<uint32_t> group_ids, std::optional<uint32_t> overlay = std::nullopt) {
    zassert_true(rebuild.manager->Update(MakeConfiguration(group_ids, overlay)));
    zassert_true(WaitForRebuild());
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), *group_ids.begin());
}

} // namespace

ZTEST_SUITE(ui_controller_preview, NULL, RebuildSetup, RebuildBefore, PreviewAfter, RebuildTeardown);

// The point of the preview: the screens change, the unit stores nothing and tells nothing that stores, and
// the end puts the stored screens back.
ZTEST(ui_controller_preview, test_a_staged_configuration_is_shown_and_the_end_puts_the_stored_screens_back) {
    StoreAndShow({ STORED_GROUP_ID, SECOND_STORED_GROUP_ID });
    const auto stored_bytes = rebuild.manager->GetCborConfiguration();
    const auto stored_info = rebuild.manager->GetCborConfigurationInfo();
    const int stored_count = rebuild.stored_count.load();

    UiPreviewService::BeginInfo begin;
    zassert_equal(Preview().Begin(std::nullopt, true, begin), UiPreviewError::OK);
    zassert_not_equal(begin.token, 0U);
    zassert_equal(begin.lease_ms, static_cast<uint32_t>(LEASE_MS));
    zassert_equal(begin.rev, 0U);
    zassert_equal(begin.stored_crc, stored_info.crc, "BEGIN says what the unit stores");
    zassert_equal(begin.max_stage, static_cast<uint32_t>(CONFIG_EERIE_LEAP_UI_PREVIEW_MAX_STAGE_SIZE));
    zassert_equal(begin.max_patch, static_cast<uint32_t>(UiPreviewService::MAX_PATCH_SIZE));
    zassert_equal(begin.max_ops, static_cast<uint32_t>(UiPreviewService::MAX_PATCH_OPS));
    zassert_true(Preview().IsActive());

    const auto staged = MakeConfiguration({ PREVIEW_GROUP_ID, SECOND_PREVIEW_GROUP_ID });
    UiPreviewService::StageInfo stage;
    zassert_equal(StageBytes(begin.token, Encode(staged), stage), UiPreviewError::OK);
    zassert_true(stage.rev.has_value());
    zassert_equal(*stage.rev, 1U);

    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), PREVIEW_GROUP_ID);
    zassert_equal(rebuild.navigation_service->GoToGroup(STORED_GROUP_ID), -ENOENT, "The stored groups are not shown");
    zassert_true(rebuild.controller->IsShowingScreens());

    // Nothing was stored, and nothing that reacts to a store was told.
    zassert_true(rebuild.manager->GetCborConfiguration() == stored_bytes);
    zassert_equal(rebuild.manager->GetCborConfigurationInfo().crc, stored_info.crc);
    zassert_equal(rebuild.stored_count.load(), stored_count, "No stored handler is called by a preview");

    bool is_reverted = false;
    zassert_equal(Preview().End(begin.token, is_reverted), UiPreviewError::OK);
    zassert_true(is_reverted);
    zassert_false(Preview().IsActive());

    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), STORED_GROUP_ID);
    zassert_equal(rebuild.navigation_service->GoToGroup(PREVIEW_GROUP_ID), -ENOENT, "The preview's groups are gone");
    zassert_true(rebuild.manager->GetCborConfiguration() == stored_bytes);
    zassert_equal(rebuild.stored_count.load(), stored_count);
}

ZTEST(ui_controller_preview, test_ending_a_preview_that_showed_nothing_reverts_nothing) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    k_sem_reset(&rebuild.replayed);

    bool is_reverted = true;
    zassert_equal(Preview().End(token, is_reverted), UiPreviewError::OK);

    zassert_false(is_reverted);
    zassert_not_equal(k_sem_take(&rebuild.replayed, K_MSEC(SETTLE_MS)), 0, "The screens were not rebuilt");
}

// The client that goes away without ending must not leave the unit on a screen nobody stores.
ZTEST(ui_controller_preview, test_the_lease_running_out_puts_the_stored_screens_back) {
    StoreAndShow({ STORED_GROUP_ID });
    const int stored_count = rebuild.stored_count.load();
    const auto token = BeginPreview();
    zassert_equal(Stage(token, MakeConfiguration({ PREVIEW_GROUP_ID })), UiPreviewError::OK);
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), PREVIEW_GROUP_ID);

    zassert_true(WaitUntilPreviewEnds(), "Expected the lease to end the session.");

    zassert_true(WaitUntilGroupIs(STORED_GROUP_ID));
    zassert_equal(rebuild.stored_count.load(), stored_count);
    zassert_true(rebuild.controller->IsNavigationEnabled(), "and the pin is released");

    // The token is of no use any more.
    bool is_reverted = false;
    zassert_equal(Preview().End(token, is_reverted), UiPreviewError::NO_SESSION);
}

ZTEST(ui_controller_preview, test_a_request_that_carries_the_token_renews_the_lease) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();

    // Together longer than the lease.
    for(int i = 0; i < 6; ++i) {
        k_msleep(LEASE_MS / 3);
        zassert_equal(Preview().Highlight(token, std::nullopt, std::nullopt), UiPreviewError::OK);
        zassert_true(Preview().IsActive(), "Round %d", i);
    }

    const auto status = Preview().GetStatus();
    zassert_true(status.is_active);
    zassert_true(status.lease_left_ms > 0 && status.lease_left_ms <= static_cast<uint32_t>(LEASE_MS));
}

// What the client uploads is stored, and it is what shows; the preview has nothing left to put back.
ZTEST(ui_controller_preview, test_a_stored_configuration_ends_the_preview_and_shows_what_it_stored) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    zassert_equal(Stage(token, MakeConfiguration({ PREVIEW_GROUP_ID })), UiPreviewError::OK);

    constexpr uint32_t UPLOADED_GROUP_ID = 20;
    zassert_true(rebuild.manager->Update(MakeConfiguration({ UPLOADED_GROUP_ID })));

    zassert_true(WaitUntilPreviewEnds());
    zassert_true(WaitUntilGroupIs(UPLOADED_GROUP_ID));
    k_msleep(SETTLE_MS);
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), UPLOADED_GROUP_ID, "The store is what shows");
    zassert_equal(rebuild.navigation_service->GoToGroup(STORED_GROUP_ID), -ENOENT);
    zassert_true(rebuild.controller->IsNavigationEnabled());

    bool is_reverted = false;
    zassert_equal(Preview().End(token, is_reverted), UiPreviewError::NO_SESSION);
}

ZTEST(ui_controller_preview, test_the_local_link_dropping_ends_the_preview_and_puts_the_stored_screens_back) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    zassert_equal(Stage(token, MakeConfiguration({ PREVIEW_GROUP_ID })), UiPreviewError::OK);

    Preview().OnLinkDropped();

    zassert_true(WaitUntilPreviewEnds());
    zassert_true(WaitUntilGroupIs(STORED_GROUP_ID));
}

ZTEST(ui_controller_preview, test_the_pin_keeps_the_swipes_from_navigating_while_the_preview_lives) {
    StoreAndShow({ STORED_GROUP_ID });
    zassert_true(rebuild.controller->IsNavigationEnabled());

    auto token = BeginPreview(true);
    zassert_false(rebuild.controller->IsNavigationEnabled());

    bool is_reverted = false;
    zassert_equal(Preview().End(token, is_reverted), UiPreviewError::OK);
    zassert_true(rebuild.controller->IsNavigationEnabled());

    BeginPreview(false);
    zassert_true(rebuild.controller->IsNavigationEnabled(), "A preview that does not pin leaves the swipes alone");
}

ZTEST(ui_controller_preview, test_a_second_client_is_refused_and_a_repeated_begin_gets_the_same_token) {
    StoreAndShow({ STORED_GROUP_ID });
    UiPreviewService::BeginInfo first;
    zassert_equal(Preview().Begin(std::nullopt, true, first), UiPreviewError::OK);

    // The answer got lost, and the client asks again.
    UiPreviewService::BeginInfo repeated;
    zassert_equal(Preview().Begin(std::nullopt, true, repeated), UiPreviewError::OK);
    zassert_equal(repeated.token, first.token);

    // With the token it renews.
    UiPreviewService::BeginInfo renewed;
    zassert_equal(Preview().Begin(first.token, true, renewed), UiPreviewError::OK);
    zassert_equal(renewed.token, first.token);

    // Someone else, or the client after its token was used: busy.
    UiPreviewService::BeginInfo other;
    zassert_equal(Preview().Begin(std::nullopt, true, other), UiPreviewError::BUSY);
    zassert_equal(Preview().Begin(first.token + 1, true, other), UiPreviewError::BAD_TOKEN);
}

ZTEST(ui_controller_preview, test_requests_without_the_session_are_refused) {
    StoreAndShow({ STORED_GROUP_ID });
    const UiPreviewTarget group{ .is_overlay = false, .id = STORED_GROUP_ID };
    UiPreviewShown shown;
    bool is_reverted = false;
    UiPreviewService::StageInfo info;

    zassert_equal(Preview().Show(1, group, shown), UiPreviewError::NO_SESSION);
    zassert_equal(Preview().Highlight(1, std::nullopt, std::nullopt), UiPreviewError::NO_SESSION);
    zassert_equal(Preview().End(1, is_reverted), UiPreviewError::NO_SESSION);
    zassert_equal(StageBytes(1, Encode(MakeConfiguration({ PREVIEW_GROUP_ID })), info), UiPreviewError::NO_SESSION);

    const auto token = BeginPreview();
    zassert_equal(Preview().Show(token + 1, group, shown), UiPreviewError::BAD_TOKEN);
    zassert_equal(Preview().Highlight(token + 1, std::nullopt, std::nullopt), UiPreviewError::BAD_TOKEN);
    zassert_equal(Preview().End(token + 1, is_reverted), UiPreviewError::BAD_TOKEN);
    zassert_true(Preview().IsActive(), "A wrong token ends nothing");
}

ZTEST(ui_controller_preview, test_a_staged_configuration_is_checked_as_an_upload_is) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    const auto good = Encode(MakeConfiguration({ PREVIEW_GROUP_ID }));
    UiPreviewService::StageInfo info;

    // A CRC the bytes do not have.
    zassert_equal(StageBytes(token, good, info, std::nullopt, Crc(good) ^ 1U), UiPreviewError::CRC_MISMATCH);

    // Not CBOR of a configuration.
    const std::vector<uint8_t> garbage(40, 0xFF);
    zassert_equal(StageBytes(token, garbage, info), UiPreviewError::INVALID);
    zassert_true(Preview().GetReason() == "Malformed CBOR");

    // CBOR the validator refuses: two screens with one ID (the second screen's [id 1, group 12, Gauge, z 0, ...]).
    auto invalid = Encode(MakeConfiguration({ PREVIEW_GROUP_ID, SECOND_PREVIEW_GROUP_ID }));
    constexpr std::array<uint8_t, 7> SECOND_SCREEN = { 0x9f, 0x01, SECOND_PREVIEW_GROUP_ID, 0x02, 0x00, 0xf5, 0xf4 };
    const auto second_screen = std::ranges::search(invalid, SECOND_SCREEN);
    zassert_false(second_screen.empty(), "Expected the second screen's record in the bytes.");
    *(second_screen.begin() + 1) = 0x00;
    zassert_equal(StageBytes(token, invalid, info), UiPreviewError::INVALID);
    zassert_true(
        Preview().GetReason().contains("duplicate screen IDs"), "'%s'", std::string(Preview().GetReason()).c_str()
    );

    // Too large for the stage buffer.
    const UiPreviewService::StageRequest too_large{ .token = token,
        .offset = 0,
        .data = std::span(good).first(1),
        .length = static_cast<uint32_t>(CONFIG_EERIE_LEAP_UI_PREVIEW_MAX_STAGE_SIZE) + 1,
        .crc = 0 };
    zassert_equal(Preview().Stage(too_large, info), UiPreviewError::TOO_LARGE);

    // Out of order.
    const UiPreviewService::StageRequest skipping{ .token = token, .offset = 100, .data = std::span(good).first(1) };
    zassert_equal(Preview().Stage(skipping, info), UiPreviewError::BAD_OFFSET);
    zassert_equal(info.received, 0U);

    // None of it showed: the stored screens are still on, and the session lives to try again.
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), STORED_GROUP_ID);
    zassert_true(Preview().IsActive());
    zassert_equal(StageBytes(token, good, info), UiPreviewError::OK);
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), PREVIEW_GROUP_ID);
}

// A revision the client gives must go forward, else its older staging would replace a newer.
ZTEST(ui_controller_preview, test_the_revision_goes_forward) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    const auto bytes = Encode(MakeConfiguration({ PREVIEW_GROUP_ID }));
    UiPreviewService::StageInfo info;

    zassert_equal(StageBytes(token, bytes, info, 5), UiPreviewError::OK);
    zassert_equal(*info.rev, 5U);

    zassert_equal(StageBytes(token, bytes, info, 5), UiPreviewError::STALE);
    zassert_equal(info.current_rev, 5U);
    zassert_equal(StageBytes(token, bytes, info, 3), UiPreviewError::STALE);

    zassert_equal(StageBytes(token, bytes, info), UiPreviewError::OK);
    zassert_equal(*info.rev, 6U, "Without one the unit counts on");

    const auto status = Preview().GetStatus();
    zassert_true(status.is_active);
    zassert_equal(status.rev, 6U);
}

ZTEST(ui_controller_preview, test_show_asks_navigation_for_a_group_or_an_overlay) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    zassert_equal(
        Stage(token, MakeConfiguration({ PREVIEW_GROUP_ID, SECOND_PREVIEW_GROUP_ID }, OVERLAY_SCREEN_ID)),
        UiPreviewError::OK
    );

    UiPreviewShown shown;
    zassert_equal(
        Preview().Show(token, { .is_overlay = false, .id = SECOND_PREVIEW_GROUP_ID }, shown), UiPreviewError::OK
    );
    zassert_equal(shown.group, SECOND_PREVIEW_GROUP_ID);
    zassert_false(shown.overlay.has_value());
    zassert_true(WaitUntilGroupIs(SECOND_PREVIEW_GROUP_ID));

    // An overlay over the group shown.
    zassert_equal(Preview().Show(token, { .is_overlay = true, .id = OVERLAY_SCREEN_ID }, shown), UiPreviewError::OK);
    zassert_equal(shown.group, SECOND_PREVIEW_GROUP_ID);
    zassert_true(shown.overlay.has_value());
    zassert_equal(*shown.overlay, static_cast<uint32_t>(OVERLAY_SCREEN_ID));
    k_msleep(SETTLE_MS);
    zassert_true(rebuild.navigation_service->IsOverlayActive());
    zassert_true(rebuild.navigation_service->GetActiveOverlayId() == OVERLAY_SCREEN_ID);

    // A group closes the overlay first.
    zassert_equal(Preview().Show(token, { .is_overlay = false, .id = PREVIEW_GROUP_ID }, shown), UiPreviewError::OK);
    zassert_true(WaitUntilGroupIs(PREVIEW_GROUP_ID));
    k_msleep(SETTLE_MS);
    zassert_false(rebuild.navigation_service->IsOverlayActive());

    // What the configuration shown does not have.
    zassert_equal(Preview().Show(token, { .is_overlay = false, .id = 99 }, shown), UiPreviewError::NOT_FOUND);
    zassert_equal(Preview().Show(token, { .is_overlay = true, .id = 99 }, shown), UiPreviewError::NOT_FOUND);
    zassert_equal(
        Preview().Show(token, { .is_overlay = true, .id = 0 }, shown), UiPreviewError::NOT_FOUND,
        "A screen is no overlay"
    );
}

ZTEST(ui_controller_preview, test_highlight_outlines_a_widget_and_follows_it) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    zassert_equal(Stage(token, MakeConfiguration({ PREVIEW_GROUP_ID })), UiPreviewError::OK);
    zassert_is_null(ShownOutline(), "Nothing is outlined to begin with");

    // Screen 0 holds the bar, 100 by 20 at the bottom left.
    zassert_equal(Preview().Highlight(token, 0, 0), UiPreviewError::OK);
    lv_obj_t* outline = ShownOutline();
    zassert_not_null(outline, "Expected an outline.");
    {
        ScopedLvglLock lvgl_guard;
        lv_obj_update_layout(outline);
        zassert_equal(lv_obj_get_width(outline), 100 + 2 * 2);
        zassert_equal(lv_obj_get_height(outline), 20 + 2 * 2);
        zassert_equal(lv_obj_get_x(outline), -2);
        zassert_false(lv_obj_is_clickable(outline), "A touch goes through it");
    }

    // The widget alone is found among the screens shown.
    zassert_equal(Preview().Highlight(token, std::nullopt, 0), UiPreviewError::OK);
    zassert_not_null(ShownOutline());

    // It follows the screens through a rebuild, as the widget comes back under its IDs.
    zassert_equal(Stage(token, MakeConfiguration({ PREVIEW_GROUP_ID })), UiPreviewError::OK);
    k_msleep(SETTLE_MS);
    zassert_not_null(ShownOutline(), "Expected the outline to follow the new widget.");

    zassert_equal(Preview().Highlight(token, 0, 99), UiPreviewError::NOT_FOUND);
    zassert_equal(Preview().Highlight(token, 99, std::nullopt), UiPreviewError::NOT_FOUND);

    // Neither clears it, and so does the end.
    zassert_equal(Preview().Highlight(token, std::nullopt, std::nullopt), UiPreviewError::OK);
    zassert_is_null(ShownOutline());

    zassert_equal(Preview().Highlight(token, 0, 0), UiPreviewError::OK);
    zassert_not_null(ShownOutline());
    bool is_reverted = false;
    zassert_equal(Preview().End(token, is_reverted), UiPreviewError::OK);
    zassert_is_null(ShownOutline());
}

// Every command of a preview, and none of them stored a thing.
ZTEST(ui_controller_preview, test_no_command_of_a_preview_stores_or_reports_a_store) {
    StoreAndShow({ STORED_GROUP_ID });
    const int stored_count = rebuild.stored_count.load();
    const auto stored_info = rebuild.manager->GetCborConfigurationInfo();

    const auto token = BeginPreview();
    zassert_equal(Stage(token, MakeConfiguration({ PREVIEW_GROUP_ID }, OVERLAY_SCREEN_ID)), UiPreviewError::OK);
    UiPreviewShown shown;
    zassert_equal(Preview().Show(token, { .is_overlay = true, .id = OVERLAY_SCREEN_ID }, shown), UiPreviewError::OK);
    zassert_equal(Preview().Highlight(token, 0, 0), UiPreviewError::OK);
    bool is_reverted = false;
    zassert_equal(Preview().End(token, is_reverted), UiPreviewError::OK);

    zassert_equal(rebuild.stored_count.load(), stored_count);
    zassert_equal(rebuild.manager->GetCborConfigurationInfo().crc, stored_info.crc);
    zassert_equal(rebuild.manager->GetCborConfigurationInfo().size, stored_info.size);

    // The spy hears of a real store.
    zassert_true(rebuild.manager->Update(MakeConfiguration({ STORED_GROUP_ID })));
    zassert_equal(rebuild.stored_count.load(), stored_count + 1);
}

// What a client sees of where the gauge stands, and what it can do right after a SHOW.
ZTEST(ui_controller_preview, test_a_stage_keeps_the_group_and_the_overlay_shown_and_says_where_the_gauge_stands) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    const auto both_groups = Encode(
        MakeConfiguration({ PREVIEW_GROUP_ID, SECOND_PREVIEW_GROUP_ID }, OVERLAY_SCREEN_ID)
    );
    UiPreviewService::StageInfo info;

    // Nothing shown yet is the start group of what is staged, and no overlay.
    zassert_equal(StageBytes(token, both_groups, info), UiPreviewError::OK);
    zassert_true(info.applied.has_value());
    zassert_true(info.applied->group == PREVIEW_GROUP_ID);
    zassert_false(info.applied->overlay.has_value());

    UiPreviewShown shown;
    zassert_equal(
        Preview().Show(token, { .is_overlay = false, .id = SECOND_PREVIEW_GROUP_ID }, shown), UiPreviewError::OK
    );
    zassert_true(WaitUntilGroupIs(SECOND_PREVIEW_GROUP_ID));
    zassert_equal(Preview().Show(token, { .is_overlay = true, .id = OVERLAY_SCREEN_ID }, shown), UiPreviewError::OK);
    k_msleep(SETTLE_MS);
    zassert_true(rebuild.navigation_service->IsOverlayActive());

    // The editor changes a screen, not the one the user is looking at: the same group and the overlay stay up.
    info = {};
    zassert_equal(StageBytes(token, both_groups, info), UiPreviewError::OK);
    zassert_true(info.applied.has_value());
    zassert_true(info.applied->group == SECOND_PREVIEW_GROUP_ID);
    zassert_true(info.applied->overlay == OVERLAY_SCREEN_ID);
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), SECOND_PREVIEW_GROUP_ID);
    zassert_true(rebuild.navigation_service->GetActiveOverlayId() == OVERLAY_SCREEN_ID);
    k_msleep(SETTLE_MS);
    zassert_true(rebuild.navigation_service->IsOverlayActive(), "The overlay was built again");

    // A configuration without that overlay, or that group: the start group, no overlay.
    info = {};
    zassert_equal(Stage(token, MakeConfiguration({ PREVIEW_GROUP_ID, SECOND_PREVIEW_GROUP_ID })), UiPreviewError::OK);
    k_msleep(SETTLE_MS);
    zassert_false(rebuild.navigation_service->IsOverlayActive());
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), SECOND_PREVIEW_GROUP_ID);

    info = {};
    zassert_equal(StageBytes(token, Encode(MakeConfiguration({ PREVIEW_GROUP_ID })), info), UiPreviewError::OK);
    zassert_true(info.applied.has_value());
    zassert_true(info.applied->group == PREVIEW_GROUP_ID);
    zassert_false(info.applied->overlay.has_value());
}

// The ids are judged against the configuration shown, not the objects built from it: an overlay is built when
// navigation gets to it.
ZTEST(ui_controller_preview, test_an_overlay_just_shown_can_be_highlighted_and_the_outline_comes_once_it_is_built) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    zassert_equal(Stage(token, MakeConfiguration({ PREVIEW_GROUP_ID }, OVERLAY_SCREEN_ID)), UiPreviewError::OK);

    UiPreviewShown shown;
    zassert_equal(Preview().Show(token, { .is_overlay = true, .id = OVERLAY_SCREEN_ID }, shown), UiPreviewError::OK);

    zassert_equal(Preview().Highlight(token, OVERLAY_SCREEN_ID, 0), UiPreviewError::OK);

    const int64_t deadline = k_uptime_get() + REBUILD_TIMEOUT_MS;
    while(ShownOutline() == nullptr && k_uptime_get() < deadline)
        k_msleep(POLL_MS);
    zassert_not_null(ShownOutline(), "Expected the outline once the overlay is built.");
    zassert_true(rebuild.navigation_service->IsOverlayActive());

    // The widget alone is on the overlay that is up, too.
    zassert_equal(Preview().Highlight(token, std::nullopt, 0), UiPreviewError::OK);
    zassert_not_null(ShownOutline());
}

ZTEST(ui_controller_preview, test_a_widget_alone_is_looked_for_on_the_group_that_was_just_asked_for) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    // Widget 1 is on the second group's screen alone.
    zassert_equal(Stage(token, MakeConfiguration({ PREVIEW_GROUP_ID, SECOND_PREVIEW_GROUP_ID })), UiPreviewError::OK);
    zassert_equal(Preview().Highlight(token, std::nullopt, 1), UiPreviewError::NOT_FOUND, "Not on the group shown");

    UiPreviewShown shown;
    zassert_equal(
        Preview().Show(token, { .is_overlay = false, .id = SECOND_PREVIEW_GROUP_ID }, shown), UiPreviewError::OK
    );
    zassert_equal(Preview().Highlight(token, std::nullopt, 1), UiPreviewError::OK, "On the group asked for");

    zassert_true(WaitUntilGroupIs(SECOND_PREVIEW_GROUP_ID));
    const int64_t deadline = k_uptime_get() + REBUILD_TIMEOUT_MS;
    while(ShownOutline() == nullptr && k_uptime_get() < deadline)
        k_msleep(POLL_MS);
    zassert_not_null(ShownOutline(), "Expected the outline on the new group.");
}

// A SHOW moves navigation: a session that never staged anything leaves the gauge where it found it.
ZTEST(ui_controller_preview, test_a_show_alone_is_taken_back_when_the_session_ends) {
    StoreAndShow({ STORED_GROUP_ID, SECOND_STORED_GROUP_ID });
    const int stored_count = rebuild.stored_count.load();
    const auto token = BeginPreview();

    UiPreviewShown shown;
    zassert_equal(
        Preview().Show(token, { .is_overlay = false, .id = SECOND_STORED_GROUP_ID }, shown), UiPreviewError::OK
    );
    zassert_true(WaitUntilGroupIs(SECOND_STORED_GROUP_ID));

    bool is_reverted = true;
    zassert_equal(Preview().End(token, is_reverted), UiPreviewError::OK);
    zassert_false(is_reverted, "No staged screens were showing");
    zassert_true(WaitUntilGroupIs(STORED_GROUP_ID));
    zassert_false(rebuild.navigation_service->IsOverlayActive());
    zassert_equal(rebuild.stored_count.load(), stored_count);
}

ZTEST(ui_controller_preview, test_a_show_alone_is_taken_back_when_the_lease_runs_out) {
    StoreAndShow({ STORED_GROUP_ID, SECOND_STORED_GROUP_ID });
    const auto token = BeginPreview();

    UiPreviewShown shown;
    zassert_equal(
        Preview().Show(token, { .is_overlay = false, .id = SECOND_STORED_GROUP_ID }, shown), UiPreviewError::OK
    );
    zassert_true(WaitUntilGroupIs(SECOND_STORED_GROUP_ID));

    zassert_true(WaitUntilPreviewEnds());
    zassert_true(WaitUntilGroupIs(STORED_GROUP_ID));
}

// ======== The UI preview service on a host that can be made to fail ========

using eerie_leap::domain::ui_preview_domain::IUiPreviewHost;
using eerie_leap::domain::ui_preview_domain::UiPreviewApplied;

namespace {

constexpr int HOST_QUEUE_STACK_SIZE = 8192;
constexpr int HOST_QUEUE_PRIORITY = 10;
constexpr uint32_t HOST_BEGIN_GROUP = 7;
constexpr uint32_t HOST_STAGED_GROUP = 9;
constexpr size_t HOST_BYTES_SIZE = 1000;
constexpr uint8_t HOST_BYTE = 0x5A;
constexpr int HOST_APPLY_MS = 300;

// A host that shows what it is given, or fails to, and takes as long as it is told to.
class FakeHost final : public IUiPreviewHost {
public:
    enum class ShowMode : uint8_t {
        OK,
        FAIL,
        THROW,
    };

    std::atomic<ShowMode> show_mode = ShowMode::OK;
    std::atomic<int> apply_ms = 0;
    std::atomic<int> shown_count = 0;
    std::atomic<int> stored_shown_count = 0;
    std::atomic<int> target_count = 0;
    std::atomic<uint32_t> group = HOST_BEGIN_GROUP;
    k_sem show_started{};

    // PATCH: whether the host takes the patched configuration, how long applying takes and how it ends.
    std::atomic<bool> is_valid = true;
    std::atomic<int> patch_result = 0;
    std::atomic<int> patch_ms = 0;
    std::atomic<int> patch_count = 0;
    std::atomic<size_t> encoded_size = 100;
    std::atomic<int> encode_count = 0;
    k_sem patch_started{};

    FakeHost() {
        k_sem_init(&show_started, 0, K_SEM_MAX_LIMIT);
        k_sem_init(&patch_started, 0, K_SEM_MAX_LIMIT);
    }

    std::shared_ptr<UiConfiguration>
    ParseConfiguration(std::span<const uint8_t> /*cbor_data*/, std::span<char> /*reason*/) override {
        return MakeConfiguration({ HOST_STAGED_GROUP });
    }

    bool ValidateConfiguration(const UiConfiguration& /*configuration*/, std::span<char> reason) override {
        if(is_valid)
            return true;

        constexpr std::string_view TEXT = "Invalid UI configuration. Refused by the host.";
        const size_t length = std::min(TEXT.size(), reason.size() - 1);
        std::copy_n(TEXT.begin(), length, reason.begin());
        reason[length] = '\0';

        return false;
    }

    size_t GetEncodedSize(const UiConfiguration& /*configuration*/) override {
        ++encode_count;

        return encoded_size;
    }

    int ApplyPatch(std::shared_ptr<UiConfiguration> /*patched*/, PatchPlan& /*plan*/) override {
        ++patch_count;
        k_sem_give(&patch_started);

        if(patch_ms > 0)
            k_msleep(patch_ms);

        return patch_result;
    }

    int ShowConfiguration(std::shared_ptr<UiConfiguration> /*configuration*/, UiPreviewApplied& applied) override {
        ++shown_count;
        k_sem_give(&show_started);

        if(apply_ms > 0)
            k_msleep(apply_ms);

        switch(show_mode.load()) {
            case ShowMode::FAIL:
                // The screens are gone and the new ones are half built.
                group = 0;

                return -EIO;
            case ShowMode::THROW:
                group = 0;
                throw std::runtime_error("The screens could not be built.");
            case ShowMode::OK:
            default:
                break;
        }

        group = HOST_STAGED_GROUP;
        applied.group = HOST_STAGED_GROUP;

        return 0;
    }

    int ShowStoredConfiguration() override {
        ++stored_shown_count;
        group = HOST_BEGIN_GROUP;

        return 0;
    }

    void SetNavigationPinned(bool /*is_pinned*/) override {}

    UiPreviewError ShowTarget(const UiPreviewTarget& target, UiPreviewShown& shown) override {
        ++target_count;
        if(!target.is_overlay)
            group = target.id;

        shown.group = group;

        return UiPreviewError::OK;
    }

    UiPreviewError Highlight(std::optional<uint32_t> /*screen*/, std::optional<uint32_t> /*widget*/) override {
        return UiPreviewError::OK;
    }

    [[nodiscard]] uint32_t GetStoredCrc() const override {
        return 0;
    }

    [[nodiscard]] std::optional<uint32_t> GetActiveGroupId() const override {
        return group.load();
    }
};

struct HostedFixture {
    std::unique_ptr<WorkQueueThread> render_queue;
    std::unique_ptr<WorkQueueThread> config_queue;
    // Where a request runs that the test does not wait for on its own thread.
    std::unique_ptr<WorkQueueThread> caller_queue;
    std::unique_ptr<FakeHost> host;
    std::unique_ptr<UiPreviewService> service;
};

HostedFixture hosted;

std::unique_ptr<WorkQueueThread> StartHostedQueue(const char* name) {
    auto queue = std::make_unique<WorkQueueThread>(name, HOST_QUEUE_STACK_SIZE, HOST_QUEUE_PRIORITY);
    zassert_true(queue->Initialize(), "Expected the %s work queue to start.", name);

    return queue;
}

void* HostedSetup() {
    hosted.render_queue = StartHostedQueue("pv_render");
    hosted.config_queue = StartHostedQueue("pv_config");
    hosted.caller_queue = StartHostedQueue("pv_caller");

    return nullptr;
}

void HostedBefore(void*) {
    hosted.host = std::make_unique<FakeHost>();
    hosted.service = std::make_unique<UiPreviewService>(*hosted.host, *hosted.render_queue, *hosted.config_queue);
    zassert_true(hosted.service->Initialize());
}

bool WaitUntilHostedEnds() {
    const int64_t deadline = k_uptime_get() + LEASE_MS + REBUILD_TIMEOUT_MS;
    while(hosted.service->IsActive() && k_uptime_get() < deadline)
        k_msleep(POLL_MS);

    return !hosted.service->IsActive();
}

void HostedAfter(void*) {
    if(hosted.service != nullptr && hosted.service->IsActive()) {
        hosted.service->OnLinkDropped();
        zassert_true(WaitUntilHostedEnds());
    }

    hosted.service.reset();
    hosted.host.reset();
}

void HostedTeardown(void*) {
    hosted.caller_queue.reset();
    hosted.config_queue.reset();
    hosted.render_queue.reset();
}

std::vector<uint8_t> HostBytes() {
    return std::vector<uint8_t>(HOST_BYTES_SIZE, HOST_BYTE);
}

UiPreviewError HostedChunk(
    uint32_t token,
    std::span<const uint8_t> bytes,
    size_t offset,
    std::optional<uint32_t> rev,
    UiPreviewService::StageInfo& info
) {

    const size_t size = std::min(STAGE_CHUNK_SIZE, bytes.size() - offset);
    const bool is_first = offset == 0;

    const UiPreviewService::StageRequest request{ .token = token,
        .offset = static_cast<uint32_t>(offset),
        .data = bytes.subspan(offset, size),
        .length = is_first ? std::optional<uint32_t>(bytes.size()) : std::nullopt,
        .crc = is_first ? std::optional<uint32_t>(Crc(bytes)) : std::nullopt,
        .rev = is_first ? rev : std::nullopt };

    return hosted.service->Stage(request, info);
}

UiPreviewError HostedStage(
    uint32_t token,
    std::span<const uint8_t> bytes,
    std::optional<uint32_t> rev,
    UiPreviewService::StageInfo& info
) {

    for(size_t offset = 0; offset < bytes.size(); offset += STAGE_CHUNK_SIZE) {
        if(const auto error = HostedChunk(token, bytes, offset, rev, info); error != UiPreviewError::OK)
            return error;
    }

    return UiPreviewError::OK;
}

uint32_t HostedBegin() {
    UiPreviewService::BeginInfo info;
    zassert_equal(hosted.service->Begin(std::nullopt, true, info), UiPreviewError::OK);

    return info.token;
}

// A STAGE the test does not wait for: the apply it ends in is what the test works around.
struct BackgroundStage {
    std::vector<uint8_t> bytes = HostBytes();
    UiPreviewService::StageInfo info;
    UiPreviewError result = UiPreviewError::UNKNOWN;
    k_sem done{};
};

void StartBackgroundStage(BackgroundStage& stage, uint32_t token) {
    k_sem_init(&stage.done, 0, 1);
    hosted.caller_queue->Run([&stage, token] {
        stage.result = HostedStage(token, stage.bytes, std::nullopt, stage.info);
        k_sem_give(&stage.done);
    });
}

void WaitForBackgroundStage(BackgroundStage& stage) {
    zassert_equal(k_sem_take(&stage.done, K_MSEC(REBUILD_TIMEOUT_MS)), 0, "Expected the STAGE to finish.");
}

void WaitForApplyToStart() {
    zassert_equal(
        k_sem_take(&hosted.host->show_started, K_MSEC(REBUILD_TIMEOUT_MS)), 0, "Expected the apply to begin."
    );
}

} // namespace

ZTEST_SUITE(ui_preview_service, NULL, HostedSetup, HostedBefore, HostedAfter, HostedTeardown);

// The screens are gone before a show can fail, so the stored ones have to come back at once.
ZTEST(ui_preview_service, test_a_configuration_that_fails_to_render_puts_the_stored_screens_back) {
    const auto token = HostedBegin();
    hosted.host->show_mode = FakeHost::ShowMode::FAIL;
    UiPreviewService::StageInfo info;

    zassert_equal(HostedStage(token, HostBytes(), std::nullopt, info), UiPreviewError::UNKNOWN);

    zassert_equal(hosted.host->shown_count.load(), 1);
    zassert_equal(hosted.host->stored_shown_count.load(), 1, "Expected the stored screens back at once.");
    zassert_equal(hosted.host->group.load(), HOST_BEGIN_GROUP);
    zassert_false(info.rev.has_value());
    zassert_true(hosted.service->IsActive(), "The session lives to try again");

    // Nothing is left to put back: the end reverts nothing, and shows nothing again.
    bool is_reverted = true;
    zassert_equal(hosted.service->End(token, is_reverted), UiPreviewError::OK);
    zassert_false(is_reverted);
    zassert_equal(hosted.host->stored_shown_count.load(), 1);

    // And a later one that renders is shown, and reverted by the end.
    const auto second = HostedBegin();
    hosted.host->show_mode = FakeHost::ShowMode::OK;
    zassert_equal(HostedStage(second, HostBytes(), std::nullopt, info), UiPreviewError::OK);
    zassert_true(info.rev.has_value());
    zassert_equal(hosted.service->End(second, is_reverted), UiPreviewError::OK);
    zassert_true(is_reverted);
    zassert_equal(hosted.host->stored_shown_count.load(), 2);
}

ZTEST(ui_preview_service, test_a_show_that_throws_puts_the_stored_screens_back) {
    const auto token = HostedBegin();
    hosted.host->show_mode = FakeHost::ShowMode::THROW;
    UiPreviewService::StageInfo info;

    zassert_equal(HostedStage(token, HostBytes(), std::nullopt, info), UiPreviewError::UNKNOWN);

    zassert_equal(hosted.host->stored_shown_count.load(), 1);
    zassert_true(hosted.service->IsActive());

    bool is_reverted = true;
    zassert_equal(hosted.service->End(token, is_reverted), UiPreviewError::OK);
    zassert_false(is_reverted);
    zassert_equal(hosted.host->stored_shown_count.load(), 1);
}

// The screens replaced by a configuration that did show come back on every kind of end.
ZTEST(ui_preview_service, test_every_end_of_an_applied_session_puts_the_stored_screens_back) {
    UiPreviewService::StageInfo info;

    auto token = HostedBegin();
    zassert_equal(HostedStage(token, HostBytes(), std::nullopt, info), UiPreviewError::OK);
    zassert_true(info.applied.has_value() && info.applied->group == HOST_STAGED_GROUP);
    bool is_reverted = false;
    zassert_equal(hosted.service->End(token, is_reverted), UiPreviewError::OK);
    zassert_true(is_reverted);
    zassert_equal(hosted.host->stored_shown_count.load(), 1);
    zassert_equal(hosted.host->group.load(), HOST_BEGIN_GROUP);

    token = HostedBegin();
    zassert_equal(HostedStage(token, HostBytes(), std::nullopt, info), UiPreviewError::OK);
    hosted.service->OnLinkDropped();
    zassert_true(WaitUntilHostedEnds());
    zassert_equal(hosted.host->stored_shown_count.load(), 2);

    // A store shows what it stored itself.
    token = HostedBegin();
    zassert_equal(HostedStage(token, HostBytes(), std::nullopt, info), UiPreviewError::OK);
    hosted.service->OnConfigurationStored();
    zassert_true(WaitUntilHostedEnds());
    zassert_equal(hosted.host->stored_shown_count.load(), 2);
}

ZTEST(ui_preview_service, test_a_show_alone_returns_navigation_to_the_group_shown_at_the_start) {
    auto token = HostedBegin();
    UiPreviewShown shown;
    zassert_equal(hosted.service->Show(token, { .is_overlay = false, .id = 3 }, shown), UiPreviewError::OK);
    zassert_equal(hosted.host->group.load(), 3U);
    const int targets = hosted.host->target_count.load();

    bool is_reverted = true;
    zassert_equal(hosted.service->End(token, is_reverted), UiPreviewError::OK);

    zassert_false(is_reverted);
    zassert_equal(hosted.host->stored_shown_count.load(), 0, "The stored screens were never replaced");
    zassert_equal(hosted.host->target_count.load(), targets + 1);
    zassert_equal(hosted.host->group.load(), HOST_BEGIN_GROUP);

    // A session that moved nothing leaves navigation alone.
    token = HostedBegin();
    const int untouched = hosted.host->target_count.load();
    zassert_equal(hosted.service->End(token, is_reverted), UiPreviewError::OK);
    zassert_equal(hosted.host->target_count.load(), untouched);
}

ZTEST(ui_preview_service, test_a_begin_with_a_token_when_no_session_is_open_says_so) {
    UiPreviewService::BeginInfo info;

    zassert_equal(hosted.service->Begin(12345U, true, info), UiPreviewError::NO_SESSION);
    zassert_false(hosted.service->IsActive(), "No session was quietly opened");

    const auto token = HostedBegin();
    bool is_reverted = false;
    zassert_equal(hosted.service->End(token, is_reverted), UiPreviewError::OK);

    zassert_equal(hosted.service->Begin(token, true, info), UiPreviewError::NO_SESSION);
    zassert_false(hosted.service->IsActive());
    zassert_equal(
        hosted.service->Begin(std::nullopt, true, info), UiPreviewError::OK, "A new one is asked for without"
    );
}

// The lease runs from the last chunk's arrival, and an apply can take longer than the lease itself.
ZTEST(ui_preview_service, test_an_apply_longer_than_the_lease_does_not_end_the_session) {
    const auto token = HostedBegin();
    hosted.host->apply_ms = LEASE_MS + HOST_APPLY_MS;
    UiPreviewService::StageInfo info;

    zassert_equal(HostedStage(token, HostBytes(), std::nullopt, info), UiPreviewError::OK);

    zassert_true(hosted.service->IsActive(), "The lease ran out during the apply");
    zassert_equal(hosted.host->stored_shown_count.load(), 0);
    const auto status = hosted.service->GetStatus();
    zassert_true(status.lease_left_ms > static_cast<uint32_t>(LEASE_MS) / 2, "Left %u", status.lease_left_ms);
    zassert_equal(hosted.service->Highlight(token, std::nullopt, std::nullopt), UiPreviewError::OK);

    k_msleep(LEASE_MS / 3);
    zassert_true(hosted.service->IsActive());
}

ZTEST(ui_preview_service, test_a_stage_while_the_last_chunk_is_applied_is_busy) {
    const auto token = HostedBegin();
    hosted.host->apply_ms = HOST_APPLY_MS;
    BackgroundStage stage;
    StartBackgroundStage(stage, token);
    WaitForApplyToStart();

    UiPreviewService::StageInfo info;
    const auto bytes = HostBytes();
    zassert_equal(HostedChunk(token, bytes, 0, std::nullopt, info), UiPreviewError::BUSY);

    WaitForBackgroundStage(stage);
    zassert_equal(stage.result, UiPreviewError::OK);
    zassert_true(stage.info.rev.has_value());
}

// The end waits for the apply that reads the buffer, and then reverts what it showed.
ZTEST(ui_preview_service, test_the_link_dropping_during_an_apply_waits_for_it_and_then_reverts) {
    const auto token = HostedBegin();
    hosted.host->apply_ms = HOST_APPLY_MS;
    BackgroundStage stage;
    StartBackgroundStage(stage, token);
    WaitForApplyToStart();

    hosted.service->OnLinkDropped();

    WaitForBackgroundStage(stage);
    zassert_equal(stage.result, UiPreviewError::OK, "The apply was not torn down");
    zassert_true(stage.info.rev.has_value());

    zassert_true(WaitUntilHostedEnds());
    zassert_equal(hosted.host->stored_shown_count.load(), 1, "Expected what was shown to be reverted");
    zassert_equal(hosted.host->group.load(), HOST_BEGIN_GROUP);
}

// A client whose answer to the last chunk got lost.
ZTEST(ui_preview_service, test_a_lost_answer_to_the_last_chunk_is_recovered_from) {
    const auto token = HostedBegin();
    const auto bytes = HostBytes();
    UiPreviewService::StageInfo info;

    zassert_equal(HostedStage(token, bytes, std::nullopt, info), UiPreviewError::OK);
    zassert_equal(*info.rev, 1U);

    // It sends the last chunk again: the transfer is over, so the unit says to start from the top.
    const size_t last_offset = (bytes.size() - 1) / STAGE_CHUNK_SIZE * STAGE_CHUNK_SIZE;
    zassert_equal(HostedChunk(token, bytes, last_offset, std::nullopt, info), UiPreviewError::BAD_OFFSET);
    zassert_equal(info.received, 0U);
    zassert_equal(hosted.host->shown_count.load(), 1, "and showed nothing again");

    // From the top without a revision it is shown again, one revision on.
    zassert_equal(HostedStage(token, bytes, std::nullopt, info), UiPreviewError::OK);
    zassert_equal(*info.rev, 2U);
    zassert_equal(hosted.host->shown_count.load(), 2);

    // With the revision the client already has, the unit says it is there.
    zassert_equal(HostedStage(token, bytes, 2, info), UiPreviewError::STALE);
    zassert_equal(info.current_rev, 2U);
    zassert_equal(hosted.host->shown_count.load(), 2);
    zassert_true(hosted.service->IsActive());
}

// ======== PATCH ========

namespace {

using ui_patch_records::Bytes;

// The operations of a PATCH, with the records they point into.
class PatchBuilder {
    std::deque<Bytes> records_;
    std::vector<UiPreviewService::PatchOpRef> ops_;
    size_t size_ = 1;

public:
    PatchBuilder& Put(uint32_t screen_id, const WidgetConfiguration& widget) {
        records_.push_back(ui_patch_records::EncodeWidget(widget));
        ops_.push_back(
            { .kind = PatchOpKind::PutWidget, .screen_id = screen_id, .widget_id = widget.id, .bytes = records_.back() }
        );
        size_ += records_.back().size() + 5;

        return *this;
    }

    // A widget record that is whatever bytes were given.
    PatchBuilder& PutRaw(uint32_t screen_id, const Bytes& bytes) {
        records_.push_back(bytes);
        ops_.push_back(
            { .kind = PatchOpKind::PutWidget, .screen_id = screen_id, .widget_id = 0, .bytes = records_.back() }
        );
        size_ += bytes.size() + 5;

        return *this;
    }

    PatchBuilder& Remove(uint32_t screen_id, uint32_t widget_id) {
        ops_.push_back({ .kind = PatchOpKind::RemoveWidget, .screen_id = screen_id, .widget_id = widget_id });
        size_ += 12;

        return *this;
    }

    PatchBuilder& PutScreen(const ScreenConfiguration& screen) {
        records_.push_back(ui_patch_records::EncodeScreen(screen));
        ops_.push_back({ .kind = PatchOpKind::PutScreen, .screen_id = screen.id, .bytes = records_.back() });
        size_ += records_.back().size() + 5;

        return *this;
    }

    PatchBuilder& RemoveScreen(uint32_t screen_id) {
        ops_.push_back({ .kind = PatchOpKind::RemoveScreen, .screen_id = screen_id });
        size_ += 6;

        return *this;
    }

    [[nodiscard]] UiPreviewService::PatchRequest
    Request(UiPreviewService& service, uint32_t token, uint32_t rev) const {
        (void)service;

        return { .token = token, .rev = rev, .ops = ops_, .op_count = ops_.size(), .body_size = size_ };
    }
};

std::shared_ptr<WidgetConfiguration> CopyWidget(const WidgetConfiguration& source) {
    auto widget = eerie_memory::make_shared_pmr<WidgetConfiguration>(Mrm::GetExtPmr());
    widget->type = source.type;
    widget->id = source.id;
    widget->position_grid = source.position_grid;
    widget->size_grid = source.size_grid;
    widget->z_index = source.z_index;
    for(const auto& [type, value] : source.properties)
        widget->properties.emplace(type, value);

    return widget;
}

// Each group's screen gets two more bars, IDs 10 and 11, beside the one MakeConfiguration() puts on it.
std::shared_ptr<UiConfiguration>
MakePatchConfiguration(std::initializer_list<uint32_t> group_ids, std::optional<uint32_t> overlay = std::nullopt) {
    auto configuration = MakeConfiguration(group_ids, overlay);
    for(const auto& screen : configuration->screen_configurations) {
        if(screen->is_overlay)
            continue;

        for(uint32_t id : { 10U, 11U }) {
            auto bar = CopyWidget(*screen->widget_configurations.front());
            bar->id = id;
            bar->position_grid = { static_cast<int32_t>(id) * 20, 40 };
            bar->z_index = static_cast<int32_t>(id);
            screen->AddWidget(bar);
        }
    }

    return configuration;
}

std::shared_ptr<WidgetConfiguration>
WidgetOf(const UiConfiguration& configuration, uint32_t screen_index, uint32_t id) {
    for(const auto& widget : configuration.screen_configurations.at(screen_index)->widget_configurations) {
        if(widget->id == id)
            return CopyWidget(*widget);
    }

    zassert_unreachable("No such widget");

    return nullptr;
}

UiPreviewError Patch(uint32_t token, uint32_t rev, const PatchBuilder& patch, UiPreviewService::PatchInfo& info) {
    return Preview().Patch(patch.Request(Preview(), token, rev), info);
}

// The shown outline's box, as the unit draws it once the follow timer has caught up with a change.
lv_area_t OutlineAreaAfterSettling() {
    k_msleep(SETTLE_MS);
    ScopedLvglLock lvgl_guard;
    lv_obj_t* outline = ShownOutline();
    zassert_not_null(outline, "Expected an outline.");
    lv_obj_update_layout(outline);
    lv_area_t area;
    lv_obj_get_coords(outline, &area);

    return area;
}

} // namespace

ZTEST(ui_controller_preview, test_a_patch_is_shown_in_place_and_stores_nothing) {
    StoreAndShow({ STORED_GROUP_ID });
    const int stored_count = rebuild.stored_count.load();
    const auto stored_info = rebuild.manager->GetCborConfigurationInfo();

    const auto token = BeginPreview();
    const auto staged = MakePatchConfiguration({ PREVIEW_GROUP_ID });
    UiPreviewService::StageInfo stage;
    zassert_equal(StageBytes(token, Encode(staged), stage), UiPreviewError::OK);
    zassert_equal(Preview().Highlight(token, 0, 10), UiPreviewError::OK);

    // Where the outline is, and then where the widget is moved to: it is the same widget, so the outline follows.
    const auto before = OutlineAreaAfterSettling();
    auto moved = WidgetOf(*staged, 0, 10);
    moved->position_grid = { 100, 40 };
    moved->properties[WidgetPropertyType::COLOR_PRIMARY_ACTIVE] = std::pmr::string("#FF0000FF");

    UiPreviewService::PatchInfo info;
    zassert_equal(Patch(token, 2, PatchBuilder().Put(0, *moved), info), UiPreviewError::OK);
    zassert_equal(info.rev, 2U);
    zassert_equal(info.effect_count, 1U);
    zassert_true(info.effects[0] == PatchEffect::InPlace);

    // (The follow timer runs on the renderer, which this suite may not have; asking again follows at once.)
    zassert_equal(Preview().Highlight(token, 0, 10), UiPreviewError::OK);
    const auto after = OutlineAreaAfterSettling();
    zassert_equal(after.x1, before.x1 - (10 * 20 - 100), "The outline followed the widget");
    zassert_true(after.x1 < before.x1, "The outline followed the widget: x %d to %d", before.x1, after.x1);
    zassert_equal(after.x2 - after.x1, before.x2 - before.x1);

    // The gauge stayed on its group, and nothing was stored or reported, which would have stopped logging.
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), PREVIEW_GROUP_ID);
    zassert_equal(rebuild.stored_count.load(), stored_count);
    zassert_equal(rebuild.manager->GetCborConfigurationInfo().crc, stored_info.crc);
    zassert_equal(Preview().GetStatus().rev, 2U);

    bool is_reverted = false;
    zassert_equal(Preview().End(token, is_reverted), UiPreviewError::OK);
    zassert_true(is_reverted);
    zassert_true(WaitUntilGroupIs(STORED_GROUP_ID));
    zassert_equal(rebuild.stored_count.load(), stored_count);
}

ZTEST(ui_controller_preview, test_a_value_alone_is_shown_in_place_and_a_value_with_the_range_is_a_rebuild) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    const auto staged = MakePatchConfiguration({ PREVIEW_GROUP_ID });
    UiPreviewService::StageInfo stage;
    zassert_equal(StageBytes(token, Encode(staged), stage), UiPreviewError::OK);

    // A slider moving: the value alone, patch after patch.
    auto bar = WidgetOf(*staged, 0, 10);
    UiPreviewService::PatchInfo info;
    for(uint32_t rev = 2; rev < 5; ++rev) {
        bar = CopyWidget(*bar);
        bar->properties[WidgetPropertyType::VALUE] = 10.0 * rev;
        zassert_equal(Patch(token, rev, PatchBuilder().Put(0, *bar), info), UiPreviewError::OK);
        zassert_equal(info.effect_count, 1U);
        zassert_true(info.effects[0] == PatchEffect::InPlace, "Revision %u", rev);
    }

    bar = CopyWidget(*bar);
    bar->properties[WidgetPropertyType::VALUE] = 50.0;
    bar->properties[WidgetPropertyType::MAX_VALUE] = 200.0;
    zassert_equal(Patch(token, 5, PatchBuilder().Put(0, *bar), info), UiPreviewError::OK);
    zassert_true(info.effects[0] == PatchEffect::WidgetRebuilt);
}

ZTEST(ui_controller_preview, test_a_rebuilt_widget_is_outlined_again) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    const auto staged = MakePatchConfiguration({ PREVIEW_GROUP_ID });
    UiPreviewService::StageInfo stage;
    zassert_equal(StageBytes(token, Encode(staged), stage), UiPreviewError::OK);
    zassert_equal(Preview().Highlight(token, 0, 11), UiPreviewError::OK);
    const auto before = OutlineAreaAfterSettling();

    auto smoothed = WidgetOf(*staged, 0, 11);
    smoothed->properties[WidgetPropertyType::IS_SMOOTHED] = true;
    UiPreviewService::PatchInfo info;
    zassert_equal(Patch(token, 2, PatchBuilder().Put(0, *smoothed), info), UiPreviewError::OK);
    zassert_true(info.effects[0] == PatchEffect::WidgetRebuilt);

    const auto after = OutlineAreaAfterSettling();
    zassert_equal(after.x1, before.x1);
    zassert_equal(after.y1, before.y1);
    zassert_equal(after.x2, before.x2);
}

ZTEST(ui_controller_preview, test_the_group_and_the_overlay_shown_survive_a_patch) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    const auto staged = MakePatchConfiguration({ PREVIEW_GROUP_ID, SECOND_PREVIEW_GROUP_ID }, OVERLAY_SCREEN_ID);
    zassert_equal(Stage(token, staged), UiPreviewError::OK);

    UiPreviewShown shown;
    zassert_equal(
        Preview().Show(token, { .is_overlay = false, .id = SECOND_PREVIEW_GROUP_ID }, shown), UiPreviewError::OK
    );
    zassert_true(WaitUntilGroupIs(SECOND_PREVIEW_GROUP_ID));
    zassert_equal(Preview().Show(token, { .is_overlay = true, .id = OVERLAY_SCREEN_ID }, shown), UiPreviewError::OK);
    k_msleep(SETTLE_MS);
    zassert_true(rebuild.navigation_service->IsOverlayActive());

    // A widget of the group that is not shown, one of the group that is, and one of the overlay that is up.
    auto hidden = WidgetOf(*staged, 0, 10);
    hidden->properties[WidgetPropertyType::OPACITY] = 100;
    auto visible = WidgetOf(*staged, 1, 10);
    visible->properties[WidgetPropertyType::IS_SMOOTHED] = true;
    auto on_overlay = WidgetOf(*staged, 2, 0);
    on_overlay->properties[WidgetPropertyType::COLOR_PRIMARY_ACTIVE] = std::pmr::string("#FF0000FF");

    UiPreviewService::PatchInfo info;
    zassert_equal(
        Patch(token, 2, PatchBuilder().Put(0, *hidden).Put(1, *visible).Put(OVERLAY_SCREEN_ID, *on_overlay), info),
        UiPreviewError::OK
    );
    zassert_equal(info.effect_count, 3U);
    zassert_true(info.effects[0] == PatchEffect::InPlace);
    zassert_true(info.effects[1] == PatchEffect::WidgetRebuilt);
    zassert_true(info.effects[2] == PatchEffect::GroupRebuilt, "The overlay is up, so it is built again");

    k_msleep(SETTLE_MS);
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), SECOND_PREVIEW_GROUP_ID);
    zassert_true(rebuild.navigation_service->IsOverlayActive());
    zassert_true(rebuild.navigation_service->GetActiveOverlayId() == OVERLAY_SCREEN_ID);

    // Once it is closed, a change on it is not shown.
    zassert_equal(Preview().Highlight(token, std::nullopt, std::nullopt), UiPreviewError::OK, "Renews the lease");
    zassert_equal(rebuild.navigation_service->CloseOverlay(), 0);
    k_msleep(SETTLE_MS);
    on_overlay = CopyWidget(*on_overlay);
    on_overlay->properties[WidgetPropertyType::COLOR_PRIMARY_ACTIVE] = std::pmr::string("#00FF00FF");
    zassert_equal(Patch(token, 3, PatchBuilder().Put(OVERLAY_SCREEN_ID, *on_overlay), info), UiPreviewError::OK);
    zassert_true(info.effects[0] == PatchEffect::NotShown);
    k_msleep(SETTLE_MS);
    zassert_false(rebuild.navigation_service->IsOverlayActive());
}

ZTEST(
    ui_controller_preview,
    test_a_screen_that_changes_group_or_a_group_that_appears_is_a_rebuild_that_keeps_the_place
) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    const auto staged = MakePatchConfiguration({ PREVIEW_GROUP_ID, SECOND_PREVIEW_GROUP_ID });
    zassert_equal(Stage(token, staged), UiPreviewError::OK);
    UiPreviewShown shown;
    zassert_equal(
        Preview().Show(token, { .is_overlay = false, .id = SECOND_PREVIEW_GROUP_ID }, shown), UiPreviewError::OK
    );
    zassert_true(WaitUntilGroupIs(SECOND_PREVIEW_GROUP_ID));

    // The screen's own record changes: its z-index. The screen is built again, the group is the group.
    auto restacked = eerie_memory::make_shared_pmr<ScreenConfiguration>(Mrm::GetExtPmr());
    const auto& screen = *staged->screen_configurations.at(1);
    restacked->id = screen.id;
    restacked->screen_group_id = screen.screen_group_id;
    restacked->type = screen.type;
    restacked->is_visible = screen.is_visible;
    restacked->grid = screen.grid;
    restacked->z_index = 3;
    for(const auto& widget : screen.widget_configurations)
        restacked->AddWidget(CopyWidget(*widget));

    UiPreviewService::PatchInfo info;
    zassert_equal(Patch(token, 2, PatchBuilder().PutScreen(*restacked), info), UiPreviewError::OK);
    zassert_true(info.effects[0] == PatchEffect::GroupRebuilt);
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), SECOND_PREVIEW_GROUP_ID);

    // A screen in a group the view does not have: all of it is shown again, on the group the gauge stood on.
    auto in_new_group = eerie_memory::make_shared_pmr<ScreenConfiguration>(Mrm::GetExtPmr());
    in_new_group->id = 5;
    in_new_group->screen_group_id = 30;
    in_new_group->type = ScreenType::Gauge;
    in_new_group->grid = screen.grid;
    in_new_group->AddWidget(CopyWidget(*screen.widget_configurations.front()));
    zassert_equal(Patch(token, 3, PatchBuilder().PutScreen(*in_new_group), info), UiPreviewError::OK);
    zassert_true(info.effects[0] == PatchEffect::GroupRebuilt);
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), SECOND_PREVIEW_GROUP_ID);
    zassert_equal(rebuild.navigation_service->GoToGroup(30), 0, "The new group can be gone to");
    zassert_true(WaitUntilGroupIs(30));

    // A group whose last screen goes is gone, and the gauge is where the configuration starts.
    zassert_equal(Patch(token, 4, PatchBuilder().RemoveScreen(5), info), UiPreviewError::OK);
    zassert_true(info.effects[0] == PatchEffect::GroupRebuilt);
    zassert_true(WaitUntilGroupIs(PREVIEW_GROUP_ID));
    zassert_equal(rebuild.navigation_service->GoToGroup(30), -ENOENT);
}

ZTEST(ui_controller_preview, test_a_patch_is_checked_as_an_upload_is_and_nothing_of_a_refused_one_shows) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    const auto staged = MakePatchConfiguration({ PREVIEW_GROUP_ID });
    UiPreviewService::PatchInfo info;

    // Nothing staged yet.
    auto widget = WidgetOf(*staged, 0, 10);
    zassert_equal(Patch(token, 1, PatchBuilder().Put(0, *widget), info), UiPreviewError::BASE_MISMATCH);

    zassert_equal(Stage(token, staged), UiPreviewError::OK);

    // A property the unit does not know.
    auto unknown = CopyWidget(*widget);
    unknown->properties.emplace(static_cast<WidgetPropertyType>(60), 1);
    zassert_equal(Patch(token, 2, PatchBuilder().Put(0, *unknown), info), UiPreviewError::INVALID);
    zassert_true(
        Preview().GetReason().contains("Unknown property ID: 60"), "'%s'", std::string(Preview().GetReason()).c_str()
    );

    // The widget's own rules, which only a widget knows: a dial wants a needle.
    auto dial = CopyWidget(*widget);
    dial->id = 12;
    dial->type = WidgetType::IndicatorDial;
    zassert_equal(Patch(token, 2, PatchBuilder().Put(0, *dial), info), UiPreviewError::INVALID);

    // A binding is checked against the channels this unit carries, as an upload's is: this suite has registered none.
    auto bound = CopyWidget(*widget);
    bound->bindings.push_back(
        PropertyBinding{ .target = WidgetPropertyType::OPACITY,
            .event = { .channel = EventChannelId::Logging, .event_type = 1, .payload_key = 2 } }
    );
    zassert_equal(Patch(token, 2, PatchBuilder().Put(0, *bound), info), UiPreviewError::INVALID);
    zassert_true(
        Preview().GetReason().contains("names an event channel this unit does not carry"), "'%s'",
        std::string(Preview().GetReason()).c_str()
    );

    // (A name that is no screen, a widget that is no widget.)
    zassert_equal(Patch(token, 2, PatchBuilder().Remove(0, 99), info), UiPreviewError::BASE_MISMATCH);
    zassert_equal(Patch(token, 2, PatchBuilder().Remove(9, 10), info), UiPreviewError::BASE_MISMATCH);
    zassert_equal(Patch(token, 2, PatchBuilder().RemoveScreen(9), info), UiPreviewError::BASE_MISMATCH);

    // All or nothing: the good operation before the refused one did not stay.
    auto added = CopyWidget(*widget);
    added->id = 13;
    auto outside = CopyWidget(*widget);
    outside->position_grid = { 100000, 0 };
    zassert_equal(Patch(token, 2, PatchBuilder().Put(0, *added).Put(0, *outside), info), UiPreviewError::INVALID);
    zassert_equal(Patch(token, 2, PatchBuilder().Put(0, *added).Put(0, *unknown), info), UiPreviewError::INVALID);
    zassert_equal(Patch(token, 2, PatchBuilder().Remove(0, 13), info), UiPreviewError::BASE_MISMATCH);

    zassert_equal(Preview().GetStatus().rev, 1U);
    zassert_equal(Patch(token, 2, PatchBuilder().Put(0, *added), info), UiPreviewError::OK);
}

// ======== The preview service on a host that can be made to fail: PATCH ========

namespace {

// A PATCH the test does not wait for.
struct BackgroundPatch {
    PatchBuilder builder;
    UiPreviewService::PatchInfo info;
    UiPreviewError result = UiPreviewError::UNKNOWN;
    k_sem done{};
};

void StartBackgroundPatch(BackgroundPatch& patch, uint32_t token, uint32_t rev) {
    k_sem_init(&patch.done, 0, 1);
    hosted.caller_queue->Run([&patch, token, rev] {
        patch.result = hosted.service->Patch(patch.builder.Request(*hosted.service, token, rev), patch.info);
        k_sem_give(&patch.done);
    });
}

void WaitForBackgroundPatch(BackgroundPatch& patch) {
    zassert_equal(k_sem_take(&patch.done, K_MSEC(REBUILD_TIMEOUT_MS)), 0, "Expected the PATCH to finish.");
}

std::shared_ptr<WidgetConfiguration> HostWidget() {
    return WidgetOf(*MakeConfiguration({ HOST_STAGED_GROUP }), 0, 0);
}

uint32_t HostStaged() {
    const auto token = HostedBegin();
    UiPreviewService::StageInfo info;
    zassert_equal(HostedStage(token, HostBytes(), std::nullopt, info), UiPreviewError::OK);
    zassert_equal(*info.rev, 1U);

    return token;
}

} // namespace

ZTEST(ui_preview_service, test_a_patch_applies_onto_what_was_staged_and_counts_the_revision) {
    const auto token = HostStaged();
    auto widget = HostWidget();
    widget->properties[WidgetPropertyType::OPACITY] = 100;

    UiPreviewService::PatchInfo info;
    PatchBuilder patch;
    patch.Put(0, *widget);
    zassert_equal(hosted.service->Patch(patch.Request(*hosted.service, token, 2), info), UiPreviewError::OK);

    zassert_equal(info.rev, 2U);
    zassert_equal(hosted.host->patch_count.load(), 1);
    zassert_equal(hosted.host->shown_count.load(), 1, "Nothing was shown whole again");
    zassert_equal(hosted.service->GetStatus().rev, 2U);

    // The patched configuration is what the next patch applies onto.
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Remove(0, 0).Request(*hosted.service, token, 3), info), UiPreviewError::OK
    );
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Remove(0, 0).Request(*hosted.service, token, 4), info),
        UiPreviewError::BASE_MISMATCH
    );
}

ZTEST(ui_preview_service, test_a_patch_the_host_cannot_apply_shows_the_staged_configuration_again) {
    const auto token = HostStaged();
    auto widget = HostWidget();
    widget->properties[WidgetPropertyType::OPACITY] = 100;
    hosted.host->patch_result = -EIO;

    UiPreviewService::PatchInfo info;
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *widget).Request(*hosted.service, token, 2), info),
        UiPreviewError::UNKNOWN
    );

    // Half patched screens are shown whole again as they were staged; the session and the revision are as they were.
    zassert_equal(hosted.host->shown_count.load(), 2);
    zassert_equal(hosted.host->stored_shown_count.load(), 0);
    zassert_true(hosted.service->IsActive());
    zassert_equal(hosted.service->GetStatus().rev, 1U);

    hosted.host->patch_result = 0;
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *widget).Request(*hosted.service, token, 2), info),
        UiPreviewError::OK
    );

    // If even that fails, the stored screens come back and there is nothing to patch.
    hosted.host->patch_result = -EIO;
    hosted.host->show_mode = FakeHost::ShowMode::FAIL;
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *widget).Request(*hosted.service, token, 3), info),
        UiPreviewError::UNKNOWN
    );
    zassert_equal(hosted.host->stored_shown_count.load(), 1);
    hosted.host->patch_result = 0;
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *widget).Request(*hosted.service, token, 4), info),
        UiPreviewError::BASE_MISMATCH
    );
}

ZTEST(ui_preview_service, test_a_patch_the_host_refuses_is_invalid_with_its_reason) {
    const auto token = HostStaged();
    auto widget = HostWidget();
    hosted.host->is_valid = false;

    UiPreviewService::PatchInfo info;
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *widget).Request(*hosted.service, token, 2), info),
        UiPreviewError::INVALID
    );
    zassert_true(hosted.service->GetReason().starts_with("Invalid UI configuration."));
    zassert_equal(hosted.host->patch_count.load(), 0, "Nothing was applied");
    zassert_equal(hosted.service->GetStatus().rev, 1U);
}

ZTEST(ui_preview_service, test_a_patch_when_the_screens_are_the_stored_ones_has_no_base) {
    const auto token = HostedBegin();
    auto widget = HostWidget();

    UiPreviewService::PatchInfo info;
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *widget).Request(*hosted.service, token, 1), info),
        UiPreviewError::BASE_MISMATCH
    );

    // A stage that fails to show brings the stored screens back, and with them the base is gone.
    hosted.host->show_mode = FakeHost::ShowMode::FAIL;
    UiPreviewService::StageInfo stage;
    zassert_equal(HostedStage(token, HostBytes(), std::nullopt, stage), UiPreviewError::UNKNOWN);
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *widget).Request(*hosted.service, token, 2), info),
        UiPreviewError::BASE_MISMATCH
    );

    // And so does the end of a session: the next one starts with no base.
    hosted.host->show_mode = FakeHost::ShowMode::OK;
    zassert_equal(HostedStage(token, HostBytes(), std::nullopt, stage), UiPreviewError::OK);
    bool is_reverted = false;
    zassert_equal(hosted.service->End(token, is_reverted), UiPreviewError::OK);
    const auto next = HostedBegin();
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *widget).Request(*hosted.service, next, 1), info),
        UiPreviewError::BASE_MISMATCH
    );
}

ZTEST(ui_preview_service, test_a_patch_longer_than_the_lease_keeps_the_session_and_blocks_a_stage_and_a_second_patch) {
    const auto token = HostStaged();
    hosted.host->patch_ms = LEASE_MS + HOST_APPLY_MS;
    BackgroundPatch patch;
    patch.builder.Put(0, *HostWidget());
    StartBackgroundPatch(patch, token, 2);
    zassert_equal(k_sem_take(&hosted.host->patch_started, K_MSEC(REBUILD_TIMEOUT_MS)), 0);

    // Under way: neither a stage nor another patch gets in.
    UiPreviewService::StageInfo stage;
    zassert_equal(HostedChunk(token, HostBytes(), 0, std::nullopt, stage), UiPreviewError::BUSY);
    UiPreviewService::PatchInfo other;
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *HostWidget()).Request(*hosted.service, token, 3), other),
        UiPreviewError::BUSY
    );

    WaitForBackgroundPatch(patch);
    zassert_equal(patch.result, UiPreviewError::OK);
    zassert_true(hosted.service->IsActive(), "The lease ran out during the apply");
    zassert_true(hosted.service->GetStatus().lease_left_ms > static_cast<uint32_t>(LEASE_MS) / 2);
}

ZTEST(ui_preview_service, test_the_link_dropping_during_a_patch_waits_for_it_and_then_reverts) {
    const auto token = HostStaged();
    hosted.host->patch_ms = HOST_APPLY_MS;
    BackgroundPatch patch;
    patch.builder.Put(0, *HostWidget());
    StartBackgroundPatch(patch, token, 2);
    zassert_equal(k_sem_take(&hosted.host->patch_started, K_MSEC(REBUILD_TIMEOUT_MS)), 0);

    hosted.service->OnLinkDropped();

    WaitForBackgroundPatch(patch);
    zassert_equal(patch.result, UiPreviewError::OK, "The patch was not torn down");
    zassert_true(WaitUntilHostedEnds());
    zassert_equal(hosted.host->stored_shown_count.load(), 1);
}

ZTEST(ui_preview_service, test_a_patch_has_limits_that_come_before_anything_else_is_judged) {
    const auto token = HostStaged();
    UiPreviewService::PatchInfo info;

    // Too many operations, and a request larger than the unit takes: TOO_LARGE, even where the revision is stale
    // and the base would not match.
    PatchBuilder many;
    for(size_t i = 0; i <= UiPreviewService::MAX_PATCH_OPS; ++i)
        many.Remove(99, 99);
    zassert_equal(hosted.service->Patch(many.Request(*hosted.service, token, 1), info), UiPreviewError::TOO_LARGE);

    PatchBuilder single;
    single.Remove(99, 99);
    auto request = single.Request(*hosted.service, token, 1);
    request.body_size = UiPreviewService::MAX_PATCH_SIZE + 1;
    zassert_equal(hosted.service->Patch(request, info), UiPreviewError::TOO_LARGE);
    request.body_size = UiPreviewService::MAX_PATCH_SIZE;
    zassert_equal(hosted.service->Patch(request, info), UiPreviewError::STALE, "then the revision");
    zassert_equal(info.current_rev, 1U);
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Remove(99, 99).Request(*hosted.service, token, 2), info),
        UiPreviewError::BASE_MISMATCH, "then what the operations name"
    );
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Remove(99, 99).Request(*hosted.service, token + 1, 2), info),
        UiPreviewError::BAD_TOKEN, "and the token before all of it"
    );
}

ZTEST(ui_preview_service, test_the_token_is_judged_before_the_number_of_operations) {
    const auto token = HostStaged();
    PatchBuilder many;
    for(size_t i = 0; i <= UiPreviewService::MAX_PATCH_OPS; ++i)
        many.Remove(99, 99);

    UiPreviewService::PatchInfo info;
    zassert_equal(hosted.service->Patch(many.Request(*hosted.service, token + 1, 2), info), UiPreviewError::BAD_TOKEN);
    zassert_equal(hosted.service->Patch(many.Request(*hosted.service, token, 2), info), UiPreviewError::TOO_LARGE);
    // (A request that carries the right token renews the lease, a refused one too.)
    hosted.host->patch_ms = 0;
    k_msleep(LEASE_MS / 2);
    zassert_equal(hosted.service->Patch(many.Request(*hosted.service, token, 2), info), UiPreviewError::TOO_LARGE);
    k_msleep(LEASE_MS / 2);
    zassert_true(hosted.service->IsActive());
}

ZTEST(ui_preview_service, test_a_patch_is_judged_in_a_fixed_order_malformed_records_before_missing_targets) {
    const auto token = HostedBegin();
    UiPreviewService::PatchInfo info;
    const Bytes noise(12, 0xFF);

    // Nothing staged: there is no base, whatever the records are.
    PatchBuilder malformed;
    malformed.PutRaw(0, noise);
    zassert_equal(
        hosted.service->Patch(malformed.Request(*hosted.service, token, 1), info), UiPreviewError::BASE_MISMATCH
    );

    UiPreviewService::StageInfo stage;
    zassert_equal(HostedStage(token, HostBytes(), std::nullopt, stage), UiPreviewError::OK);

    // A record that is none is INVALID even where it names a screen the configuration lacks.
    PatchBuilder both;
    both.PutRaw(77, noise);
    zassert_equal(hosted.service->Patch(both.Request(*hosted.service, token, 2), info), UiPreviewError::INVALID);
    zassert_equal(std::string(hosted.service->GetReason()), "Malformed CBOR");

    // A good record on a screen that is not there is BASE_MISMATCH, and is not asked of the validator.
    hosted.host->is_valid = false;
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(77, *HostWidget()).Request(*hosted.service, token, 2), info),
        UiPreviewError::BASE_MISMATCH
    );

    // Then what the validator says.
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *HostWidget()).Request(*hosted.service, token, 2), info),
        UiPreviewError::INVALID
    );
}

ZTEST(ui_preview_service, test_a_patch_that_makes_the_configuration_larger_than_a_stage_takes_is_too_large) {
    const auto token = HostedBegin();
    UiPreviewService::StageInfo stage;
    const std::vector<uint8_t> full(static_cast<size_t>(CONFIG_EERIE_LEAP_UI_PREVIEW_MAX_STAGE_SIZE), 0x5A);
    zassert_equal(HostedStage(token, full, std::nullopt, stage), UiPreviewError::OK);

    // The stage was as large as a stage goes, so the patch's records may push it over: it is measured.
    hosted.host->encoded_size = static_cast<size_t>(CONFIG_EERIE_LEAP_UI_PREVIEW_MAX_STAGE_SIZE) + 1;
    UiPreviewService::PatchInfo info;
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *HostWidget()).Request(*hosted.service, token, 2), info),
        UiPreviewError::TOO_LARGE
    );
    zassert_equal(hosted.host->encode_count.load(), 1);
    zassert_equal(hosted.host->patch_count.load(), 0, "Nothing was applied");
    zassert_equal(hosted.service->GetStatus().rev, 1U);

    // It fits once the patch takes something out: the measure is the new bound, and the next patch need not be measured.
    hosted.host->encoded_size = 1000;
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *HostWidget()).Request(*hosted.service, token, 2), info),
        UiPreviewError::OK
    );
    zassert_equal(hosted.host->encode_count.load(), 2);
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *HostWidget()).Request(*hosted.service, token, 3), info),
        UiPreviewError::OK
    );
    zassert_equal(hosted.host->encode_count.load(), 2, "A configuration known to be small is not measured again");

    // A host that cannot encode it cannot say.
    hosted.host->encoded_size = 0;
    const std::vector<uint8_t> second(static_cast<size_t>(CONFIG_EERIE_LEAP_UI_PREVIEW_MAX_STAGE_SIZE), 0x5A);
    zassert_equal(HostedStage(token, second, std::nullopt, stage), UiPreviewError::OK);
    zassert_equal(
        hosted.service->Patch(PatchBuilder().Put(0, *HostWidget()).Request(*hosted.service, token, 9), info),
        UiPreviewError::UNKNOWN
    );
}

// ======== PATCH: what the view shows and publishes after one ========

ZTEST(ui_controller_preview, test_a_patch_publishes_the_state_again_when_it_built_something_and_not_when_it_did_not) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    const auto staged = MakePatchConfiguration({ PREVIEW_GROUP_ID });
    zassert_equal(Stage(token, staged), UiPreviewError::OK);
    zassert_true(WaitForRebuild(), "The stage rebuilds");
    k_sem_reset(&rebuild.settings_requested);
    rebuild.replay_count = 0;

    // In place and bound to nothing: the widgets are the ones that were told already.
    auto recolored = WidgetOf(*staged, 0, 10);
    recolored->properties[WidgetPropertyType::COLOR_PRIMARY_ACTIVE] = std::pmr::string("#FF0000FF");
    UiPreviewService::PatchInfo info;
    zassert_equal(Patch(token, 2, PatchBuilder().Put(0, *recolored), info), UiPreviewError::OK);
    zassert_true(info.effects[0] == PatchEffect::InPlace);
    k_msleep(SETTLE_MS / 2);
    zassert_equal(rebuild.replay_count.load(), 0, "No replay for a change in place");
    zassert_not_equal(k_sem_take(&rebuild.settings_requested, K_NO_WAIT), 0, "and no request to publish");

    // A widget built again has not been told what it binds to: the owners publish, and the replay runs.
    auto smoothed = WidgetOf(*staged, 0, 11);
    smoothed->properties[WidgetPropertyType::IS_SMOOTHED] = true;
    zassert_equal(Patch(token, 3, PatchBuilder().Put(0, *smoothed), info), UiPreviewError::OK);
    zassert_true(info.effects[0] == PatchEffect::WidgetRebuilt);
    zassert_equal(
        k_sem_take(&rebuild.settings_requested, K_MSEC(DISPATCH_TIMEOUT_MS)), 0, "Settings are asked to publish"
    );
    zassert_true(WaitForRebuild(), "and the state is replayed");
    zassert_equal(rebuild.replay_count.load(), 1);

    // So is a screen built again.
    auto restacked = eerie_memory::make_shared_pmr<ScreenConfiguration>(Mrm::GetExtPmr());
    const auto& screen = *staged->screen_configurations.at(0);
    restacked->id = screen.id;
    restacked->screen_group_id = screen.screen_group_id;
    restacked->type = screen.type;
    restacked->is_visible = screen.is_visible;
    restacked->grid = screen.grid;
    restacked->z_index = 2;
    for(const auto& widget : screen.widget_configurations)
        restacked->AddWidget(CopyWidget(*widget));
    zassert_equal(Patch(token, 4, PatchBuilder().PutScreen(*restacked), info), UiPreviewError::OK);
    zassert_true(info.effects[0] == PatchEffect::GroupRebuilt);
    zassert_true(WaitForRebuild(), "A rebuilt screen replays the state too");
}

// A half-patched view is shown as it was staged, not left half patched.
ZTEST(ui_controller_preview, test_a_patch_that_fails_half_way_leaves_the_screens_as_they_were_staged) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    const auto staged = MakePatchConfiguration({ PREVIEW_GROUP_ID, SECOND_PREVIEW_GROUP_ID });
    zassert_equal(Stage(token, staged), UiPreviewError::OK);
    zassert_equal(Preview().Highlight(token, 0, 10), UiPreviewError::OK);
    const auto before = OutlineAreaAfterSettling();
    const int stored_count = rebuild.stored_count.load();

    // Two screens are patched; the second one fails after the first has been moved.
    auto moved = WidgetOf(*staged, 0, 10);
    moved->position_grid = { 100, 40 };
    auto other = WidgetOf(*staged, 1, 10);
    other->properties[WidgetPropertyType::OPACITY] = 100;
    rebuild.controller->FailPatchAfter(1);

    UiPreviewService::PatchInfo info;
    zassert_equal(Patch(token, 2, PatchBuilder().Put(0, *moved).Put(1, *other), info), UiPreviewError::UNKNOWN);
    rebuild.controller->FailPatchAfter(SIZE_MAX);

    // The widget is where the stage put it, the revision is as it was, and the session goes on from the same base.
    zassert_equal(Preview().GetStatus().rev, 1U);
    zassert_true(Preview().IsActive());
    zassert_equal(Preview().Highlight(token, 0, 10), UiPreviewError::OK);
    const auto after = OutlineAreaAfterSettling();
    zassert_equal(after.x1, before.x1, "The first screen's move was not kept");
    zassert_equal(*rebuild.navigation_service->GetActiveGroupId(), PREVIEW_GROUP_ID);

    zassert_equal(Patch(token, 2, PatchBuilder().Put(0, *moved), info), UiPreviewError::OK);
    zassert_equal(Preview().Highlight(token, 0, 10), UiPreviewError::OK);
    zassert_true(OutlineAreaAfterSettling().x1 < before.x1);
    zassert_equal(rebuild.stored_count.load(), stored_count);
}

namespace {

// The x of the children of the first object below @p object that has exactly these children (identified by the x
// each was given), in the order LVGL draws them.
// NOLINTNEXTLINE(misc-no-recursion): it walks a tree of objects.
std::vector<int32_t> DrawnXs(lv_obj_t* object, const std::vector<int32_t>& expected) {
    const auto count = lv_obj_get_child_count(object);
    if(count == expected.size()) {
        std::vector<int32_t> xs;
        xs.reserve(count);
        for(uint32_t i = 0; i < count; ++i)
            xs.push_back(lv_obj_get_x(lv_obj_get_child(object, static_cast<int32_t>(i))));

        auto sorted = xs;
        auto wanted = expected;
        std::ranges::sort(sorted);
        std::ranges::sort(wanted);
        if(sorted == wanted)
            return xs;
    }

    for(uint32_t i = 0; i < count; ++i) {
        auto found = DrawnXs(lv_obj_get_child(object, static_cast<int32_t>(i)), expected);
        if(!found.empty())
            return found;
    }

    return {};
}

} // namespace

ZTEST(ui_controller_preview, test_a_widget_removed_and_put_again_is_drawn_where_the_list_now_has_it) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    auto staged = MakeConfiguration({ PREVIEW_GROUP_ID });
    auto& screen = *staged->screen_configurations.at(0);
    // Three bars of one z-index, told apart by where they are.
    screen.widget_configurations.clear();
    for(uint32_t id : { 20U, 21U, 22U }) {
        auto bar = eerie_memory::make_shared_pmr<WidgetConfiguration>(Mrm::GetExtPmr());
        bar->type = WidgetType::IndicatorBar;
        bar->id = id;
        bar->position_grid = { static_cast<int32_t>(id) * 10, 40 };
        bar->size_grid = { 5, 5 };
        screen.AddWidget(bar);
    }
    zassert_equal(Stage(token, staged), UiPreviewError::OK);
    k_msleep(SETTLE_MS / 2);

    const std::vector<int32_t> xs{ 200, 210, 220 };
    const auto drawn = [&xs] {
        ScopedLvglLock lvgl_guard;
        // (The renderer lays out on its own; the test asks for it.)
        lv_obj_update_layout(lv_screen_active());

        return DrawnXs(lv_screen_active(), xs);
    };
    zassert_true((drawn() == std::vector<int32_t>{ 200, 210, 220 }), "Drawn in the order of the list");

    // Out and in again: the same widget, now after the others of its z-index, in the list and on the screen.
    auto again = WidgetOf(*staged, 0, 21);
    UiPreviewService::PatchInfo info;
    zassert_equal(Patch(token, 2, PatchBuilder().Remove(0, 21).Put(0, *again), info), UiPreviewError::OK);
    zassert_true((drawn() == std::vector<int32_t>{ 200, 220, 210 }), "Now drawn last");
}

// The same for the screens of a group, which the group orders by z-index and the list.
ZTEST(ui_controller_preview, test_a_screen_removed_and_put_again_is_drawn_where_the_list_now_has_it) {
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();
    auto staged = MakeConfiguration({ PREVIEW_GROUP_ID, PREVIEW_GROUP_ID, PREVIEW_GROUP_ID });
    // Three screens of one group and one z-index, told apart by where their bar is.
    for(uint32_t index = 0; index < 3; ++index)
        staged->screen_configurations.at(index)->widget_configurations.front()->position_grid = {
            static_cast<int32_t>(index) * 10 + 200, 40
        };
    zassert_equal(Stage(token, staged), UiPreviewError::OK);
    k_msleep(SETTLE_MS / 2);

    // A screen is told apart by its first widget; the group's children are the screens.
    const auto first_xs = [] {
        ScopedLvglLock lvgl_guard;
        std::vector<int32_t> xs;
        lv_obj_update_layout(lv_screen_active());
        // The screens are the children of the group that holds exactly three of them.
        std::function<bool(lv_obj_t*)> find = [&](lv_obj_t* object) {
            const auto count = lv_obj_get_child_count(object);
            if(count == 3) {
                bool all_have_a_bar = true;
                std::vector<int32_t> found;
                for(uint32_t i = 0; i < count; ++i) {
                    auto* screen = lv_obj_get_child(object, static_cast<int32_t>(i));
                    if(lv_obj_get_child_count(screen) != 1
                        || lv_obj_get_child_count(lv_obj_get_child(screen, 0)) == 0) {
                        all_have_a_bar = false;
                        break;
                    }
                    found.push_back(lv_obj_get_x(lv_obj_get_child(screen, 0)));
                }
                if(all_have_a_bar) {
                    xs = std::move(found);
                    return true;
                }
            }
            for(uint32_t i = 0; i < count; ++i) {
                if(find(lv_obj_get_child(object, static_cast<int32_t>(i))))
                    return true;
            }
            return false;
        };
        find(lv_screen_active());

        return xs;
    };
    zassert_true((first_xs() == std::vector<int32_t>{ 200, 210, 220 }), "Drawn in the order of the list");

    // The middle screen out and in again: last in the list, last on the screen.
    auto middle = eerie_memory::make_shared_pmr<ScreenConfiguration>(Mrm::GetExtPmr());
    const auto& staged_middle = *staged->screen_configurations.at(1);
    middle->id = staged_middle.id;
    middle->screen_group_id = staged_middle.screen_group_id;
    middle->type = staged_middle.type;
    middle->is_visible = staged_middle.is_visible;
    middle->grid = staged_middle.grid;
    for(const auto& widget : staged_middle.widget_configurations)
        middle->AddWidget(CopyWidget(*widget));

    UiPreviewService::PatchInfo info;
    zassert_equal(Patch(token, 2, PatchBuilder().RemoveScreen(1).PutScreen(*middle), info), UiPreviewError::OK);
    zassert_true((first_xs() == std::vector<int32_t>{ 200, 220, 210 }), "Now drawn last");
}

// ======== PATCH: widgets with bindings (the channels are registered here, for the rest of the process) ========

ZTEST_SUITE(ui_zz_patch_bound, NULL, RebuildSetup, RebuildBefore, PreviewAfter, RebuildTeardown);

ZTEST(ui_zz_patch_bound, test_a_widget_with_bindings_updated_in_place_is_told_what_it_binds_to_again) {
    InitializeEventChannels();
    StoreAndShow({ STORED_GROUP_ID });
    const auto token = BeginPreview();

    auto staged = MakePatchConfiguration({ PREVIEW_GROUP_ID });
    const auto bind = PropertyBinding{ .target = WidgetPropertyType::OPACITY,
        .event = { .channel = EventChannelId::Sensors,
            .event_type = std::to_underlying(SensorEventType::DataUpdated),
            .payload_key = std::to_underlying(SensorPayloadType::Value),
            .selector_key = std::to_underlying(SensorPayloadType::SensorId),
            .selector_value = std::pmr::string("patch_bound", Mrm::GetExtPmr()) } };
    for(const auto& widget : staged->screen_configurations.at(0)->widget_configurations) {
        if(widget->id == 10)
            widget->bindings.push_back(bind);
    }
    zassert_equal(Stage(token, staged), UiPreviewError::OK);
    zassert_true(WaitForRebuild());
    k_sem_reset(&rebuild.settings_requested);
    rebuild.replay_count = 0;

    // A widget with nothing bound, recolored: nothing to publish.
    UiPreviewService::PatchInfo info;
    auto plain = WidgetOf(*staged, 0, 11);
    plain->properties[WidgetPropertyType::COLOR_PRIMARY_ACTIVE] = std::pmr::string("#FF0000FF");
    zassert_equal(Patch(token, 2, PatchBuilder().Put(0, *plain), info), UiPreviewError::OK);
    k_msleep(SETTLE_MS / 2);
    zassert_equal(rebuild.replay_count.load(), 0);

    // One with a binding, recolored in place: it keeps the value the last event gave, and the event is asked for.
    auto bound = WidgetOf(*staged, 0, 10);
    bound->bindings.push_back(bind);
    bound->properties[WidgetPropertyType::COLOR_PRIMARY_ACTIVE] = std::pmr::string("#00FF00FF");
    zassert_equal(Patch(token, 3, PatchBuilder().Put(0, *bound), info), UiPreviewError::OK);
    zassert_true(info.effects[0] == PatchEffect::InPlace);
    zassert_equal(k_sem_take(&rebuild.settings_requested, K_MSEC(DISPATCH_TIMEOUT_MS)), 0);
    zassert_true(WaitForRebuild(), "The state is replayed");
    zassert_equal(rebuild.replay_count.load(), 1);
}
