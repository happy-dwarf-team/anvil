#include "catalog.hpp"

#include "core/game_build.hpp"
#include "core/log.hpp"

#include <algorithm>
#include <cctype>

namespace anvil::manager {

std::string check_pinned_zip(const CatalogPlugin& plugin, const std::vector<uint8_t>& bytes) {
    if (bytes.size() != plugin.zip.size) {
        return "the download has " + std::to_string(bytes.size()) + " bytes, the catalog says " + std::to_string(plugin.zip.size);
    }
    std::string sha256 = sha256_bytes(bytes.data(), bytes.size());
    std::transform(sha256.begin(), sha256.end(), sha256.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    if (sha256 != plugin.zip.sha256) return "the download's SHA-256 is " + sha256 + ", the catalog says " + plugin.zip.sha256;
    return {};
}

std::pair<std::wstring, std::wstring> split_https_url(std::string_view url) {
    constexpr std::string_view scheme = "https://";
    if (!url.starts_with(scheme)) return {};
    url.remove_prefix(scheme.size());
    const size_t slash = url.find('/');
    if (slash == 0 || slash == std::string_view::npos) return {};
    return {widen(url.substr(0, slash)), widen(url.substr(slash))};
}

}  // namespace anvil::manager
