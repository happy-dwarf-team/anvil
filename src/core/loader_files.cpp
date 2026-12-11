#include "core/loader_files.hpp"

#include "core/version_resource.hpp"
#include "core/versions.hpp"

#include <windows.h>

namespace anvil::loaders {
namespace {

namespace fs = std::filesystem;

constexpr const char* kActive = "version.dll";

Loader other(Loader loader) { return loader == Loader::Anvil ? Loader::Harmony : Loader::Anvil; }

bool on_disk(const fs::path& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

SwitchResult refused(std::string error, DWORD code = 0) {
    SwitchResult r;
    r.code = code;
    r.denied = code == ERROR_ACCESS_DENIED;
    r.error = std::move(error);
    if (code != 0) r.error += " (error " + std::to_string(code) + ")";
    return r;
}

}  // namespace

const char* name(Loader loader) { return loader == Loader::Anvil ? "Anvil" : "Harmony"; }

std::optional<Loader> loader_of(const fs::path& dll) {
    const std::optional<DllProduct> product = read_dll_product(dll);
    if (!product) return std::nullopt;
    for (const Loader loader : {Loader::Anvil, Loader::Harmony}) {
        if (product->name == name(loader)) return loader;
    }
    return std::nullopt;
}

const char* parked_name(Loader loader) {
    return loader == Loader::Anvil ? "version.dll.anvil" : "version.dll.harmony";
}

bool parked(const fs::path& game_dir, Loader loader) {
    const fs::path file = game_dir / parked_name(loader);
    return on_disk(file) && loader_of(file) == loader;
}

SwitchResult switch_to(const fs::path& game_dir, Loader to, unsigned long wait_ms) {
    const Loader from = other(to);
    const versions::FolderLock lock(game_dir, wait_ms);
    if (!lock.held()) return refused(std::string(versions::kFolderBusyReason));
    const fs::path active = game_dir / kActive;
    const fs::path park = game_dir / parked_name(from);
    const fs::path waiting = game_dir / parked_name(to);
    if (loader_of(active) != from) return refused(std::string("version.dll is not ") + name(from) + "'s");
    if (!parked(game_dir, to)) return refused(std::string(parked_name(to)) + " is missing or not " + name(to) + "'s");
    if (on_disk(park) && loader_of(park) != from) {
        return refused(std::string(parked_name(from)) + " is there and not " + name(from) + "'s");
    }
    if (!MoveFileExW(active.c_str(), park.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return refused(std::string("cannot rename version.dll to ") + parked_name(from), GetLastError());
    }
    if (!MoveFileExW(waiting.c_str(), active.c_str(), MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        std::string error = std::string("cannot rename ") + parked_name(to) + " to version.dll";
        if (!MoveFileExW(park.c_str(), active.c_str(), MOVEFILE_WRITE_THROUGH)) {
            error += std::string(", and ") + name(from) + "'s could not be put back (error " +
                     std::to_string(GetLastError()) + "): the game starts without either";
        }
        return refused(std::move(error), code);
    }
    SwitchResult r;
    r.ok = true;
    return r;
}

}  // namespace anvil::loaders
