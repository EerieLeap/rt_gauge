#include <string>
#include <utility>

#include <zephyr/logging/log.h>

#include "domain/ui_domain/lvgl_lock.h"
#include "domain/ui_domain/models/widget_property.h"

#include "image_icon.h"

namespace eerie_leap::views::widgets::basic::icons {

using namespace eerie_leap::utilities::type;
using namespace eerie_leap::domain::ui_domain::models;
using eerie_leap::domain::ui_domain::ScopedLvglLock;

LOG_MODULE_REGISTER(image_icon_logger);

ImageIcon::ImageIcon(std::shared_ptr<Frame> parent) :
    IconBase(std::move(parent)) {}

ImageIcon::~ImageIcon() {
    ScopedLvglLock lvgl_guard;

    // The widget can still hold the frame when the last reference to the shared descriptor goes away.
    if(lv_image_ != nullptr)
        lv_image_set_src(lv_image_, nullptr);
}

void ImageIcon::RegisterProperties(WidgetPropertyStore& store) {
    IconBase::RegisterProperties(store);
    store.Register(WidgetPropertyType::FILE_PATH, ConfigValue{ std::pmr::string{} }, PropertyChangeEffect::Rebuild);
}

int ImageIcon::ApplyTheme(const ITheme&) {
    return 0;
}

int ImageIcon::DoRender() {
    const auto path = properties_->GetAs<std::pmr::string>(WidgetPropertyType::FILE_PATH, "");
    if(context_.image_cache == nullptr) {
        LOG_ERR("No image cache to load '%s'.", path.c_str());
        return -1;
    }

    if(lv_image_ != nullptr)
        lv_image_set_src(lv_image_, nullptr);

    image_ = context_.image_cache->Acquire(path);
    if(image_ == nullptr)
        return -1;

    if(lv_image_ == nullptr) {
        lv_image_ = lv_image_create(parent_->GetObject());
        container_ = std::make_shared<Frame>(Frame::Create(lv_image_).Build());
        lv_image_set_antialias(lv_image_, true);
        lv_obj_set_size(lv_image_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_align(lv_image_, LV_ALIGN_CENTER);
    }
    lv_image_set_src(lv_image_, image_->GetDescriptor());
    return 0;
}

} // namespace eerie_leap::views::widgets::basic::icons
