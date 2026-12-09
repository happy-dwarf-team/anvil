#include "update/plugin_update.hpp"

#include "core/plugin_id.hpp"
#include "update/files.hpp"
#include "update/pin.hpp"
#include "update/staged_plugins.hpp"
#include "zip/zip.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <system_error>

namespace anvil::update {
namespace {

namespace fs = std::filesystem;
using detail::utf8;
using detail::widen;

bool is_folder(const fs::path& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
           (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
}

// Removes the downloaded zip however staging ends.
struct RemoveFile {
    fs::path file;
    ~RemoveFile() {
        if (!file.empty()) DeleteFileW(file.c_str());
    }
};

void fail(PluginStageResult& out, Error error, const std::string& message, uint32_t win32 = 0,
          const fs::path& path = {}) {
    set_failure(out, error, message, win32, path);
    out.log.push_back(message);
}

}  // namespace

CatalogFetch fetch_plugin_catalog(const Fetch& fetch, int64_t seen, const std::vector<trusted::PublicKey>& keys,
                                  bool signatures_required) {
    using trusted::CatalogFile;
    CatalogFetch out;
    const std::string_view name = signatures_required ? trusted::envelope_name(CatalogFile::Plugins)
                                                      : trusted::plain_name(CatalogFile::Plugins);
    out.url = "https://raw.githubusercontent.com/happy-dwarf-team/anvil/main/catalog/" + std::string(name);
    std::string body;
    const FetchResult got = fetch_text(fetch, out.url, catalog::kMaxCatalogBytes, body);
    if (!got.ok) {
        if (got.cancelled) {
            set_failure(out, Error::Cancelled, "cancelled");
        } else {
            set_failure(out, got.http_status == 0 && offline_error(got.win32) ? Error::Offline : Error::PinInvalid,
                        out.url + ": " + got.error, got.win32);
            out.http_status = got.http_status;
        }
        return out;
    }
    const trusted::Checked checked = trusted::check_fetched(body, CatalogFile::Plugins, seen, keys, signatures_required);
    out.log = checked.log;
    if (!checked.ok) {
        set_failure(out, Error::PinUnsigned,
                    std::string("the signature check refused plugins.signed.json: ") +
                        trusted::refusal_text(checked.refusal));
        return out;
    }
    std::string error;
    out.catalog = catalog::parse_catalog(checked.payload, error);
    if (!out.catalog) {
        set_failure(out, Error::PinInvalid, "plugins.json: " + error);
        return out;
    }
    out.sequence = checked.sequence;
    return out;
}

std::vector<std::pair<std::string, std::string>> installed_plugins(const fs::path& anvil_dir) {
    std::vector<std::pair<std::string, std::string>> out;
    std::error_code ec;
    for (fs::directory_iterator it(anvil_dir / "plugins", ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path folder = it->path();
        const std::string name = utf8(folder.filename());
        if (name.empty() || name.front() == '.' || !is_folder(folder)) continue;
        const std::optional<std::string> id = plugin_toml_string(folder, "id");
        if (!id || *id != name) continue;  // the inventory takes a plugin by its folder's name and id alike
        out.emplace_back(*id, plugin_toml_string(folder, "version").value_or(""));
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<PluginUpdate> plugin_updates(const catalog::Catalog& catalog, const fs::path& anvil_dir, std::string_view build,
                                         std::string_view anvil_version) {
    const auto local = installed_plugins(anvil_dir);
    std::vector<PluginUpdate> out;
    for (const catalog::CatalogPlugin* plugin : catalog::catalog_updates(catalog, build, anvil_version, local, {})) {
        PluginUpdate update;
        update.plugin = plugin;
        for (const auto& [id, version] : local) {
            if (id == plugin->id) update.installed = version;
        }
        const fs::path staged = staged_plugins_dir(anvil_dir) / widen(plugin->id);
        update.staged = is_folder(staged) && plugin_toml_string(staged, "id") == plugin->id &&
                        plugin_toml_string(staged, "version") == plugin->version;
        out.push_back(std::move(update));
    }
    return out;
}

PluginStageResult stage_plugin_update(const fs::path& game_dir, const catalog::CatalogPlugin& plugin, const Fetch& fetch,
                                      const Progress& progress, const Cancelled& cancelled) {
    PluginStageResult out;
    const fs::path anvil_dir = game_dir / "anvil";
    const std::string& id = plugin.id;
    if (!is_valid_plugin_id(id) || is_reserved_plugin_id(id)) {
        fail(out, Error::ZipRefused, "\"" + id + "\" is not a plugin id");
        return out;
    }
    const fs::path installed = anvil_dir / "plugins" / widen(id);
    if (!is_folder(installed) || plugin_toml_string(installed, "id") != id) {
        fail(out, Error::FileError, "plugin " + id + " is not installed in " + utf8(anvil_dir / "plugins") +
                                        ": an update never installs a plugin",
             0, installed);
        return out;
    }

    // The pin's zip, with its size and SHA-256 (ADR 0002): no fallback, the
    // catalog names one release asset.
    Artifact artifact;
    artifact.url = plugin.zip.url;
    artifact.size = plugin.zip.size;
    artifact.sha256 = plugin.zip.sha256;
    const fs::path dir = update_dir(anvil_dir);
    DownloadResult got = download(fetch, artifact, dir, id + "-" + plugin.version + ".zip", progress, cancelled);
    out.log = std::move(got.log);
    if (!got.ok()) {
        static_cast<Outcome&>(out) = static_cast<const Outcome&>(got);
        return out;
    }
    const RemoveFile zip_file{got.file};

    std::string error;
    const auto zip = zip::ZipArchive::open_file(got.file, error);
    if (!zip) {
        fail(out, Error::ZipRefused, "plugin " + id + ": " + error, 0, got.file);
        return out;
    }
    // The shallowest plugin.toml names the plugin's folder in the zip, as the
    // Manager's install takes it (design §15); a tie is more than one plugin.
    const zip::ZipEntry* manifest = nullptr;
    size_t depth = SIZE_MAX;
    bool tie = false;
    for (const zip::ZipEntry& entry : zip->entries()) {
        if (entry.path != "plugin.toml" && !entry.path.ends_with("/plugin.toml")) continue;
        const auto d = static_cast<size_t>(std::count(entry.path.begin(), entry.path.end(), '/'));
        if (d < depth) {
            manifest = &entry;
            depth = d;
            tie = false;
        } else if (d == depth) {
            tie = true;
        }
    }
    if (manifest == nullptr || tie) {
        fail(out, Error::ZipRefused,
             "plugin " + id + ": the zip holds " + (tie ? "more than one plugin" : "no plugin.toml"), 0, got.file);
        return out;
    }
    const std::string root = manifest->path.substr(0, manifest->path.size() - std::string_view("plugin.toml").size());

    // Unpacked beside the download, outside anvil/plugins: the swap at the next
    // start sees the folder only once it is whole.
    const fs::path staging = dir / widen(id + ".staging");
    if (const DWORD code = detail::remove_tree(staging); code != 0) {
        fail(out, file_error(code), detail::with_code("cannot remove " + utf8(staging), code), code, staging);
        return out;
    }
    uint64_t unpacked = 0;
    for (const zip::ZipEntry& entry : zip->entries()) {
        if (!entry.path.starts_with(root)) continue;  // a release's SHA256SUMS.txt, say: not installed
        if (cancelled && cancelled()) {
            detail::remove_tree(staging);
            set_failure(out, Error::Cancelled, "cancelled");
            out.log.push_back("staging plugin " + id + " cancelled");
            return out;
        }
        const auto bytes = zip->read(entry, error);
        if (!bytes) {
            detail::remove_tree(staging);
            fail(out, Error::ZipRefused, "plugin " + id + ": " + entry.path + ": " + error, 0, got.file);
            return out;
        }
        const fs::path file = staging / fs::path(widen(entry.path.substr(root.size())));
        if (const DWORD code = detail::write_file(file, *bytes); code != 0) {
            detail::remove_tree(staging);
            fail(out, file_error(code), detail::with_code("cannot write " + utf8(file), code), code, file);
            return out;
        }
        unpacked += bytes->size();
    }

    const std::optional<std::string> declared_id = plugin_toml_string(staging, "id");
    const std::optional<std::string> declared_version = plugin_toml_string(staging, "version");
    if (std::string why = catalog::check_pinned_manifest(plugin, declared_id.value_or(""), declared_version.value_or(""));
        !why.empty()) {
        detail::remove_tree(staging);
        fail(out, Error::ManifestMismatch, "plugin " + id + ": " + why);
        return out;
    }

    const fs::path staged_dir = staged_plugins_dir(anvil_dir);
    std::error_code ec;
    fs::create_directories(staged_dir, ec);
    if (ec) {
        const auto code = static_cast<uint32_t>(ec.value());
        detail::remove_tree(staging);
        fail(out, file_error(code), detail::with_code("cannot create " + utf8(staged_dir), code), code, staged_dir);
        return out;
    }
    const fs::path target = staged_dir / widen(id);
    // An update staged before (an older pin, or the same one again) gives way.
    if (const DWORD code = detail::remove_tree(target); code != 0) {
        detail::remove_tree(staging);
        fail(out, file_error(code), detail::with_code("cannot remove the update staged before, " + utf8(target), code),
             code, target);
        return out;
    }
    if (!MoveFileExW(staging.c_str(), target.c_str(), 0)) {
        const DWORD code = GetLastError();
        detail::remove_tree(staging);
        fail(out, file_error(code), detail::with_code("cannot move " + utf8(staging) + " to " + utf8(target), code), code,
             target);
        return out;
    }
    out.folder = target;
    out.path = utf8(target);
    out.log.push_back("plugin " + id + " " + plugin.version + " is staged in " + utf8(target) + " (" +
                      std::to_string(unpacked) + " bytes); it replaces " +
                      plugin_toml_string(installed, "version").value_or("the installed version") +
                      " at the next start");
    return out;
}

}  // namespace anvil::update
