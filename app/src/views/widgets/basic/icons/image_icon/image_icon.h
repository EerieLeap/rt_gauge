#pragma once

#include <memory>

#include <lvgl.h>

#include "views/utilities/image_cache.h"
#include "views/widgets/basic/icons/icon_base.h"

namespace eerie_leap::views::widgets::basic::icons {

class ImageIcon : public IconBase {
private:
    std::shared_ptr<const eerie_leap::views::utilities::LoadedImage> image_;
    lv_obj_t* lv_image_ = nullptr;

public:
    explicit ImageIcon(std::shared_ptr<Frame> parent);
    ~ImageIcon() override;
    ImageIcon(const ImageIcon&) = delete;
    ImageIcon& operator=(const ImageIcon&) = delete;
    ImageIcon(ImageIcon&&) = delete;
    ImageIcon& operator=(ImageIcon&&) = delete;

    static void RegisterProperties(WidgetPropertyStore& store);

    int ApplyTheme(const ITheme& theme) override;
    int DoRender() override;

    [[nodiscard]] IconType GetIconType() const override {
        return IconType::Image;
    }
};

} // namespace eerie_leap::views::widgets::basic::icons
