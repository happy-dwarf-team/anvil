#pragma once

// The zip reader moved to anvil_zip (src/zip/zip.hpp), which anvil_update
// shares for the update package (ADR 0026); the Manager names it here as before.
#include "zip/zip.hpp"

namespace anvil::manager {

using zip::kMaxZipEntries;
using zip::kMaxZipFileBytes;
using zip::kMaxZipTotalBytes;
using zip::make_zip;
using zip::unsafe_path_reason;
using zip::ZipArchive;
using zip::ZipEntry;

}  // namespace anvil::manager
