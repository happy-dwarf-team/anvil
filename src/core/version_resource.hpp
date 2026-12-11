// The version resource of a DLL: the strings Windows shows in its Properties.
// Windows and the C++ library only, so the overlay and the updater read it
// without the rest of the core (anvil_loader_files).
#pragma once

#include <windows.h>

#include <filesystem>
#include <map>
#include <optional>
#include <string>

namespace anvil {

// The strings of a version resource (VS_VERSIONINFO) and its fixed file
// version ("10.0.17763.1"); empty when the resource is damaged. Only the first
// string table is read.
struct VersionResource {
    std::map<std::string, std::string> strings;  // "CompanyName" -> "DXVK" (UTF-8)
    std::string file_version;
};
VersionResource parse_version_resource(const void* data, size_t size);
// The version resource of a loaded module (also one loaded as a data file).
VersionResource module_version_resource(HMODULE module);

// ProductName and ProductVersion of a DLL's version resource; nullopt when
// it has none, names no product or cannot be read. Read as data: nothing in
// it runs. The Manager tells Anvil's version.dll by it, and `anvil check
// --game` takes the installed Anvil's version from it.
struct DllProduct {
    std::string name;
    std::string version;
};
std::optional<DllProduct> read_dll_product(const std::filesystem::path& dll);

}  // namespace anvil
