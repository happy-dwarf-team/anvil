#pragma once

// The catalog's reader moved to anvil_catalog (src/catalog/catalog.hpp), apart
// from the Manager so that the in-game updater can link it too (ADR 0026 point
// 10); the Manager names it here as before.
#include "catalog/catalog.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace anvil::manager {

using catalog::kCatalogHost;
using catalog::kCatalogSchema;
using catalog::kCatalogDownloadPrefix;
using catalog::kCatalogPagePrefix;
using catalog::kCatalogWorkshopPrefix;
using catalog::kMaxCatalogBytes;
using catalog::CatalogZip;
using catalog::CatalogText;
using catalog::CatalogPlugin;
using catalog::Catalog;
using catalog::parse_catalog;
using catalog::CatalogStatus;
using catalog::catalog_status;
using catalog::catalog_updates;
using catalog::check_pinned_manifest;
using catalog::impersonated_plugin;

// Why a downloaded zip is not the pinned one (size, then SHA-256); empty when it is.
std::string check_pinned_zip(const CatalogPlugin& plugin, const std::vector<uint8_t>& bytes);

// The host and path of the pinned zip's URL, for WinHTTP.
std::pair<std::wstring, std::wstring> split_https_url(std::string_view url);

}  // namespace anvil::manager
