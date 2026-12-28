#pragma once

#include <memory>

#include "subsys/assets/asset_provider.h"
#include "subsys/assets/asset_store.h"

namespace eerie_leap::domain::ui_domain::images {

/**
 * @brief The `images` kind: `.lvimg` files and `.svg` documents kept in @p store.
 *
 * The kind's lists and checks of `.lvimg` files are ParseImageFileHead()'s, judged against this build's rules, so
 * the upload check, the listing and the loader agree on what a valid file is. The SVG icon checks documents
 * when it draws them.
 */
eerie_leap::subsys::assets::AssetProvider
MakeImageAssetProvider(std::shared_ptr<eerie_leap::subsys::assets::AssetStore> store);

} // namespace eerie_leap::domain::ui_domain::images
