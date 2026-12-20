#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include <lvgl.h>

#include "domain/ui_domain/models/icon_type.h"
#include "domain/ui_domain/models/widget_configuration.h"
#include "subsys/assets/asset_kind.h"
#include "subsys/assets/asset_provider.h"
#include "subsys/assets/asset_store.h"
#include "subsys/assets/assets_manager.h"
#include "views/renderable_base.h"
#include "views/screens/i_screen.h"
#include "views/utilitites/frame.h"
#include "views/widgets/i_widget.h"
#include "views/widgets/widget_context.h"

namespace views_test {

// LVGL is built with CONFIG_LV_Z_AUTO_INIT=n in the test suites, so there is no
// display bound and lv_screen_active() would be null. A buffer-only display is
// enough for everything these tests assert: object trees, flags and child order.
void EnsureTestDisplay();

// Frames do not own their lv_obj_t, so a test's objects outlive it as orphaned
// children of the active screen.
void CleanTestDisplay(void* fixture);

// The views suite wraps lv_anim_start to exercise allocation failures.
void FailNextAnimationStart();

// Advance the headless display's animation clock and resolve translations into actual coordinates.
inline void AdvanceTransition(lv_obj_t* root, uint32_t elapsed_ms) {
    lv_tick_inc(elapsed_ms);
    lv_anim_refr_now();
    lv_obj_update_layout(root);
}

#ifdef CONFIG_GAUGE_TRANSITION_CACHE
// A small round panel leaves room for both snapshots in the suite's 128 KiB LVGL heap.
class TransitionPanel {
private:
    std::vector<uint8_t> pixels_;
    std::unique_ptr<lv_display_t, decltype(&lv_display_delete)> display_;

public:
    TransitionPanel();
    void Advance(uint32_t elapsed_ms) const;
    int Pixel(int x, int y) const;
};
#endif

class Pointer {
    lv_indev_t* device_ = lv_indev_create();
    lv_point_t point_{};
    lv_indev_state_t state_ = LV_INDEV_STATE_RELEASED;

    static void Read(lv_indev_t* device, lv_indev_data_t* data) {
        auto* self = static_cast<Pointer*>(lv_indev_get_user_data(device));
        data->point = self->point_;
        data->state = self->state_;
    }

public:
    Pointer() {
        lv_indev_set_type(device_, LV_INDEV_TYPE_POINTER);
        lv_indev_set_display(device_, lv_display_get_default());
        lv_indev_set_mode(device_, LV_INDEV_MODE_EVENT);
        lv_indev_set_user_data(device_, this);
        lv_indev_set_read_cb(device_, Read);
        lv_indev_set_gesture_min_velocity(device_, 3);
        lv_indev_set_gesture_min_distance(device_, 5);
    }

    ~Pointer() {
        lv_indev_delete(device_);
    }
    Pointer(const Pointer&) = delete;
    Pointer& operator=(const Pointer&) = delete;

    void Send(int column, int row, lv_indev_state_t state) {
        point_ = { column, row };
        state_ = state;
        lv_indev_read(device_);
    }

    void Click(int column, int row) {
        Send(column, row, LV_INDEV_STATE_PRESSED);
        Send(column, row, LV_INDEV_STATE_RELEASED);
    }
};

// The position of a value in its range on the scale that a bar or an arc takes (IndicatorBase::LVGL_VALUE_SCALE), as
// lv_bar_get_value() and lv_arc_get_value() report it. The default range is 0..100.
int32_t OnLvglScale(float value, float range_start = 0.0F, float range_end = 100.0F);

// The stable presentation object beneath a widget's public layout container.
lv_obj_t* WidgetContent(const eerie_leap::views::widgets::IWidget& widget);

// The bytes of a text, as the asset stores take them.
std::span<const uint8_t> TextBytes(std::string_view text);

// One row of an ARGB8888 snapshot or canvas buffer.
const lv_color32_t* PixelRow(const lv_draw_buf_t& buffer, uint32_t row);

// A store for a directory of the internal volume, which is mounted on first use. Files a test saved
// there stay for the tests after it.
std::shared_ptr<eerie_leap::subsys::assets::AssetStore> MakeAssetStore(std::string_view directory);

// A registry that serves the store as the kind, the way UiController registers its kinds, with the kind's built-in
// files if it has any. Only IMAGES, ANIMATIONS and FONTS are supported.
std::shared_ptr<eerie_leap::subsys::assets::AssetsManager> MakeAssetsManager(
    eerie_leap::subsys::assets::AssetKind kind,
    std::shared_ptr<eerie_leap::subsys::assets::AssetStore> store,
    std::span<const eerie_leap::subsys::assets::BuiltInAsset> built_ins = {}
);

// The colour formats of the image files this build draws: an opaque one and one with alpha.
inline constexpr lv_color_format_t OPAQUE_IMAGE_FORMAT = LV_COLOR_DEPTH == 16 ? LV_COLOR_FORMAT_RGB565
                                                                              : LV_COLOR_FORMAT_L8;
inline constexpr lv_color_format_t ALPHA_IMAGE_FORMAT = LV_COLOR_DEPTH == 16 ? LV_COLOR_FORMAT_RGB565A8
                                                                             : LV_COLOR_FORMAT_AL88;

// The bytes of a width x height picture in an image file's pixel data: stride x height, and RGB565A8's alpha plane
// of half the stride a row besides. A stride of 0 is the tightest.
size_t ImagePixelBytes(lv_color_format_t color_format, uint32_t width, uint32_t height, uint32_t stride = 0);

// An image file (.lvimg): the 12-byte header, then @p pixels, which hold ImagePixelBytes() bytes.
std::vector<uint8_t> ImageFileAround(
    lv_color_format_t color_format,
    uint32_t width,
    uint32_t height,
    uint32_t stride,
    std::span<const uint8_t> pixels
);

// An image file whose every pixel byte is @p fill: white and opaque for 0xFF.
std::vector<uint8_t> ImageFileBytes(
    lv_color_format_t color_format,
    uint32_t width,
    uint32_t height,
    uint8_t fill = 0xFF,
    uint32_t stride = 0
);

// An LZ4 block that is literals alone, which any LZ4 decoder takes: it expands to @p bytes.
std::vector<uint8_t> Lz4LiteralBlock(std::span<const uint8_t> bytes);

// A compressed image file (.lvimg): the 12-byte header with the compressed flag, LVGL's compressed-data header, then
// @p block. The header says the block expands to @p decompressed_bytes, whatever it really does.
std::vector<uint8_t> CompressedImageFileAround(
    lv_color_format_t color_format,
    uint32_t width,
    uint32_t height,
    uint32_t stride,
    std::span<const uint8_t> block,
    uint32_t decompressed_bytes
);

// The uncompressed twin of a compressed image fixture ("opaque_rgb565_lz4" for "opaque_rgb565"): the whole file's
// bytes, empty for a name that has none.
std::span<const uint8_t> UncompressedTwinOf(std::string_view fixture_name);

// A fill-slot BasicIcon needle for a dial. Labels get text so they can render.
std::shared_ptr<eerie_leap::domain::ui_domain::models::WidgetConfiguration> NeedleConfiguration(
    uint32_t id,
    eerie_leap::domain::ui_domain::models::IconType type = eerie_leap::domain::ui_domain::models::IconType::Label
);

// Builds each child through the factory under the owner's mount, records their IDs
// on the owner's configuration in order, and injects them. Configure the owner next.
void InjectChildren(
    eerie_leap::views::widgets::IWidget& owner,
    eerie_leap::domain::ui_domain::models::WidgetConfiguration& owner_configuration,
    std::initializer_list<std::shared_ptr<eerie_leap::domain::ui_domain::models::WidgetConfiguration>> children,
    const eerie_leap::views::widgets::WidgetContext& context = {}
);

// The real Screen pulls in a widget tree, a grid layout and a configuration;
// the group only ever calls the interface below.
class FakeScreen : public eerie_leap::views::RenderableBase, public eerie_leap::views::screens::IScreen {
private:
    uint32_t id_;
    uint32_t screen_group_id_;
    int32_t z_index_;
    bool is_visible_;
    std::shared_ptr<eerie_leap::views::utilitites::Frame> parent_;
    bool fails_to_render_ = false;

    int DoRender() override;
    int ApplyTheme(const eerie_leap::views::themes::ITheme& theme) override;

public:
    FakeScreen(
        uint32_t id,
        uint32_t screen_group_id,
        int32_t z_index,
        bool is_visible,
        std::shared_ptr<eerie_leap::views::utilitites::Frame> parent
    );

    int render_count = 0;
    int activated_count = 0;
    int deactivated_count = 0;

    void FailNextRenders();

    void Configure(std::shared_ptr<eerie_leap::domain::ui_domain::models::ScreenConfiguration> configuration) override;
    std::shared_ptr<eerie_leap::domain::ui_domain::models::ScreenConfiguration> GetConfiguration() const override;
    std::shared_ptr<std::vector<std::unique_ptr<eerie_leap::views::widgets::IWidget>>> GetWidgets() const override;

    uint32_t GetId() const override;
    uint32_t GetGroupId() const override;
    int32_t GetZIndex() const override;
    bool IsVisible() const override;

    void OnActivated() override;
    void OnDeactivated() override;

    void ApplyWidgetPatches(
        std::shared_ptr<eerie_leap::domain::ui_domain::models::ScreenConfiguration> configuration,
        std::span<const eerie_leap::domain::ui_domain::preview::WidgetPatch> patches
    ) override;
};

} // namespace views_test
