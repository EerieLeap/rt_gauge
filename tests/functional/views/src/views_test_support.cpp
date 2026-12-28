#include <array>
#include <cerrno>
#include <cmath>
#include <span>
#include <utility>

#include <image/svg/lv_svg_decoder.h>
#include <lvgl.h>
#include <zephyr/ztest.h>

#include "domain/ui_domain/images/image_asset_provider.h"
#include "subsys/assets/asset_provider.h"
#include "subsys/device_tree/dt_fs.h"
#include "subsys/fs/services/fs_service.h"
#include "views/widgets/indicators/indicator_base.h"
#include "views/widgets/widget_factory.h"

#include "image_file_fixtures.h"
#include "views_test_support.h"

namespace views_test {

using eerie_leap::domain::ui_domain::models::IconType;
using eerie_leap::domain::ui_domain::models::ScreenConfiguration;
using eerie_leap::domain::ui_domain::models::WidgetConfiguration;
using eerie_leap::domain::ui_domain::models::WidgetPropertyType;
using eerie_leap::domain::ui_domain::models::WidgetType;
using eerie_leap::subsys::assets::AssetAccess;
using eerie_leap::subsys::assets::AssetKind;
using eerie_leap::subsys::assets::AssetProvider;
using eerie_leap::subsys::assets::AssetsManager;
using eerie_leap::subsys::assets::AssetStore;
using eerie_leap::subsys::assets::BuiltInAsset;
using eerie_leap::subsys::device_tree::DtFs;
using eerie_leap::subsys::fs::services::FsService;
using eerie_leap::views::themes::ITheme;
using eerie_leap::views::utilitites::Frame;
using eerie_leap::views::widgets::IWidget;
using eerie_leap::views::widgets::WidgetContext;
using eerie_leap::views::widgets::WidgetFactory;

namespace {

constexpr int32_t DISPLAY_WIDTH = 466;
constexpr int32_t DISPLAY_HEIGHT = 466;
constexpr int32_t BUFFER_LINES = 10;
constexpr int32_t MAX_BYTES_PER_PIXEL = 4;

// A provider keeps only a span of its extensions.
constexpr std::array<std::string_view, 1> ANIMATION_EXTENSIONS{ ".json" };
constexpr std::array<std::string_view, 1> FONT_EXTENSIONS{ ".ttf" };

uint8_t draw_buffer[DISPLAY_WIDTH * BUFFER_LINES * MAX_BYTES_PER_PIXEL];
lv_display_t* test_display = nullptr;

void FlushCb(lv_display_t* display, const lv_area_t* /*area*/, uint8_t* /*px_map*/) {
    lv_display_flush_ready(display);
}

} // namespace

void EnsureTestDisplay() {
    if(!lv_is_initialized()) {
        lv_init();
        // As UiRendererService does: SVG icons draw their documents, LVGL's decoder draws none.
        lv_svg_decoder_deinit();
    }

    if(test_display != nullptr)
        return;

    test_display = lv_display_create(DISPLAY_WIDTH, DISPLAY_HEIGHT);
    lv_display_set_buffers(test_display, draw_buffer, nullptr, sizeof(draw_buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(test_display, FlushCb);
}

void CleanTestDisplay(void* /*fixture*/) {
    if(test_display != nullptr)
        lv_obj_clean(lv_screen_active());
}

#ifdef CONFIG_GAUGE_TRANSITION_CACHE
TransitionPanel::TransitionPanel() :
    pixels_(64 * 64 * 2),
    display_(lv_display_create(64, 64), lv_display_delete) {
    zassert_not_null(display_);
    lv_display_set_default(display_.get());
    lv_display_set_color_format(display_.get(), LV_COLOR_FORMAT_RGB565_SWAPPED);
    lv_display_set_buffers(display_.get(), pixels_.data(), nullptr, pixels_.size(), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(display_.get(), [](lv_display_t* disp, const lv_area_t*, uint8_t*) {
        lv_display_flush_ready(disp);
    });
}

void TransitionPanel::Advance(uint32_t elapsed_ms) const {
    AdvanceTransition(lv_screen_active(), elapsed_ms);
    lv_refr_now(display_.get());
}

int TransitionPanel::Pixel(int x, int y) const {
    const auto index = 2 * (y * 64 + x);
    return (pixels_[index] << 8) | pixels_[index + 1];
}
#endif

int32_t OnLvglScale(float value, float range_start, float range_end) {
    return static_cast<int32_t>(std::lround(
        (value - range_start) / (range_end - range_start)
        * static_cast<float>(eerie_leap::views::widgets::indicators::IndicatorBase::LVGL_VALUE_SCALE)
    ));
}

lv_obj_t* WidgetContent(const IWidget& widget) {
    return widget.GetContainer()->GetChild()->GetObject();
}

std::span<const uint8_t> TextBytes(std::string_view text) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters viewed as the bytes they are.
    return { reinterpret_cast<const uint8_t*>(text.data()), text.size() };
}

const lv_color32_t* PixelRow(const lv_draw_buf_t& buffer, uint32_t row) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): an LVGL draw buffer is a byte array of pixels.
    return reinterpret_cast<const lv_color32_t*>(buffer.data + (row * buffer.header.stride));
}

namespace {

constexpr size_t IMAGE_HEADER_SIZE = 12;
/// LVGL's compressed-data header after it: the method, the compressed size and the decompressed size.
constexpr size_t COMPRESSED_HEADER_SIZE = 12;

uint32_t BytesPerPixel(lv_color_format_t color_format) {
    return color_format == LV_COLOR_FORMAT_L8 ? 1U : 2U;
}

void PutU16(std::vector<uint8_t>& bytes, uint32_t value) {
    bytes.push_back(static_cast<uint8_t>(value & 0xFF));
    bytes.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
}

void PutU32(std::vector<uint8_t>& bytes, uint32_t value) {
    PutU16(bytes, value & 0xFFFF);
    PutU16(bytes, value >> 16);
}

/// The most a token's four-bit literal length holds before the length continues in extra bytes.
constexpr size_t LZ4_TOKEN_LENGTH_MAX = 15;
/// An extra length byte adds this much and, being the largest, says the length goes on.
constexpr size_t LZ4_LENGTH_BYTE_MAX = 255;

} // namespace

size_t ImagePixelBytes(lv_color_format_t color_format, uint32_t width, uint32_t height, uint32_t stride) {
    if(stride == 0)
        stride = width * BytesPerPixel(color_format);

    size_t bytes = static_cast<size_t>(stride) * height;
    if(color_format == LV_COLOR_FORMAT_RGB565A8)
        bytes += static_cast<size_t>(stride / 2) * height;

    return bytes;
}

std::vector<uint8_t> ImageFileAround(
    lv_color_format_t color_format,
    uint32_t width,
    uint32_t height,
    uint32_t stride,
    std::span<const uint8_t> pixels
) {
    if(stride == 0)
        stride = width * BytesPerPixel(color_format);

    std::vector<uint8_t> file;
    file.reserve(IMAGE_HEADER_SIZE + pixels.size());
    file.push_back(LV_IMAGE_HEADER_MAGIC);
    file.push_back(static_cast<uint8_t>(color_format));
    PutU16(file, 0);
    PutU16(file, width);
    PutU16(file, height);
    PutU16(file, stride);
    PutU16(file, 0);
    file.insert(file.end(), pixels.begin(), pixels.end());

    return file;
}

std::vector<uint8_t> Lz4LiteralBlock(std::span<const uint8_t> bytes) {
    std::vector<uint8_t> block;
    if(bytes.size() < LZ4_TOKEN_LENGTH_MAX) {
        block.push_back(static_cast<uint8_t>(bytes.size() << 4));
    } else {
        block.push_back(static_cast<uint8_t>(LZ4_TOKEN_LENGTH_MAX << 4));
        size_t rest = bytes.size() - LZ4_TOKEN_LENGTH_MAX;
        while(rest >= LZ4_LENGTH_BYTE_MAX) {
            block.push_back(static_cast<uint8_t>(LZ4_LENGTH_BYTE_MAX));
            rest -= LZ4_LENGTH_BYTE_MAX;
        }
        block.push_back(static_cast<uint8_t>(rest));
    }
    block.insert(block.end(), bytes.begin(), bytes.end());

    return block;
}

std::vector<uint8_t> CompressedImageFileAround(
    lv_color_format_t color_format,
    uint32_t width,
    uint32_t height,
    uint32_t stride,
    std::span<const uint8_t> block,
    uint32_t decompressed_bytes
) {
    if(stride == 0)
        stride = width * BytesPerPixel(color_format);

    std::vector<uint8_t> file;
    file.reserve(IMAGE_HEADER_SIZE + COMPRESSED_HEADER_SIZE + block.size());
    file.push_back(LV_IMAGE_HEADER_MAGIC);
    file.push_back(static_cast<uint8_t>(color_format));
    PutU16(file, LV_IMAGE_FLAGS_COMPRESSED);
    PutU16(file, width);
    PutU16(file, height);
    PutU16(file, stride);
    PutU16(file, 0);
    PutU32(file, LV_IMAGE_COMPRESS_LZ4);
    PutU32(file, static_cast<uint32_t>(block.size()));
    PutU32(file, decompressed_bytes);
    file.insert(file.end(), block.begin(), block.end());

    return file;
}

std::span<const uint8_t> UncompressedTwinOf(std::string_view fixture_name) {
    constexpr std::string_view SUFFIX = "_lz4";
    if(!fixture_name.ends_with(SUFFIX))
        return {};

    const auto twin_name = fixture_name.substr(0, fixture_name.size() - SUFFIX.size());
    for(const auto& fixture : IMAGE_FILE_FIXTURES) {
        if(twin_name == fixture.name)
            return fixture.bytes;
    }

    return {};
}

std::vector<uint8_t>
ImageFileBytes(lv_color_format_t color_format, uint32_t width, uint32_t height, uint8_t fill, uint32_t stride) {
    const std::vector<uint8_t> pixels(ImagePixelBytes(color_format, width, height, stride), fill);

    return ImageFileAround(color_format, width, height, stride, pixels);
}

std::shared_ptr<AssetStore> MakeAssetStore(std::string_view directory) {
    DtFs::InitInternalFs();
    auto fs = std::make_shared<FsService>(DtFs::GetInternalFsMp());
    zassert_true(fs->Initialize());

    return std::make_shared<AssetStore>(std::move(fs), directory);
}

std::shared_ptr<AssetsManager>
MakeAssetsManager(AssetKind kind, std::shared_ptr<AssetStore> store, std::span<const BuiltInAsset> built_ins) {
    zassert_true(kind == AssetKind::IMAGES || kind == AssetKind::ANIMATIONS || kind == AssetKind::FONTS);
    auto assets = std::make_shared<AssetsManager>();
    if(kind == AssetKind::IMAGES) {
        auto provider = eerie_leap::domain::ui_domain::images::MakeImageAssetProvider(std::move(store));
        provider.built_ins = built_ins;
        zassert_true(assets->Register(std::move(provider)));
        return assets;
    }

    const bool is_font = kind == AssetKind::FONTS;
    zassert_true(assets->Register(
        AssetProvider{ .kind = kind,
            .name = is_font ? "fonts" : "animations",
            .store = std::move(store),
            .extensions = is_font ? FONT_EXTENSIONS : ANIMATION_EXTENSIONS,
            .access = static_cast<uint8_t>(
                ToMask(AssetAccess::READ) | ToMask(AssetAccess::WRITE) | ToMask(AssetAccess::DELETE)
            ),
            .max_size = 1024 * 1024,
            .built_ins = built_ins }
    ));

    return assets;
}

std::shared_ptr<WidgetConfiguration> NeedleConfiguration(uint32_t id, IconType type) {
    auto needle = std::make_shared<WidgetConfiguration>(std::allocator_arg, std::pmr::get_default_resource());
    needle->id = id;
    needle->type = WidgetType::BasicIcon;
    needle->position_grid = { 0, 0 };
    needle->size_grid = { 1, 1 };
    needle->properties[WidgetPropertyType::ICON_TYPE] = static_cast<int>(type);
    if(type == IconType::Label)
        needle->properties[WidgetPropertyType::LABEL] = std::pmr::string("|");
    return needle;
}

void InjectChildren(
    IWidget& owner,
    WidgetConfiguration& owner_configuration,
    std::initializer_list<std::shared_ptr<WidgetConfiguration>> children,
    const WidgetContext& context
) {

    auto& factory = WidgetFactory::GetInstance();
    std::pmr::vector<int> ids(owner_configuration.properties.get_allocator().resource());
    IWidget::Children widgets;
    for(const auto& child : children) {
        ids.push_back(static_cast<int>(child->id));
        widgets.push_back(factory.CreateWidget(child, owner.GetChildMount(), context));
    }
    owner_configuration.properties[WidgetPropertyType::CHILD_WIDGET_IDS] = std::move(ids);
    owner.SetChildren(std::move(widgets));
}

FakeScreen::FakeScreen(
    uint32_t id,
    uint32_t screen_group_id,
    int32_t z_index,
    bool is_visible,
    std::shared_ptr<Frame> parent
) :
    id_(id),
    screen_group_id_(screen_group_id),
    z_index_(z_index),
    is_visible_(is_visible),
    parent_(std::move(parent)) {}

void FakeScreen::FailNextRenders() {
    fails_to_render_ = true;
}

int FakeScreen::DoRender() {
    render_count++;

    if(fails_to_render_)
        return -EIO;

    container_ = std::make_shared<Frame>(
        Frame::CreateWrapped(parent_->GetObject()).SetWidth(100, false).SetHeight(100, false).Build()
    );

    return 0;
}

int FakeScreen::ApplyTheme(const ITheme& /*theme*/) {
    return 0;
}

void FakeScreen::Configure(std::shared_ptr<ScreenConfiguration> configuration) {}

std::shared_ptr<ScreenConfiguration> FakeScreen::GetConfiguration() const {
    return nullptr;
}

std::shared_ptr<std::vector<std::unique_ptr<IWidget>>> FakeScreen::GetWidgets() const {
    return nullptr;
}

uint32_t FakeScreen::GetId() const {
    return id_;
}

uint32_t FakeScreen::GetGroupId() const {
    return screen_group_id_;
}

int32_t FakeScreen::GetZIndex() const {
    return z_index_;
}

bool FakeScreen::IsVisible() const {
    return is_visible_;
}

void FakeScreen::ApplyWidgetPatches(
    std::shared_ptr<ScreenConfiguration> /*configuration*/,
    std::span<const eerie_leap::domain::ui_domain::preview::WidgetPatch> /*patches*/
) {}

void FakeScreen::OnActivated() {
    activated_count++;
}

void FakeScreen::OnDeactivated() {
    deactivated_count++;
}

} // namespace views_test
