// anvil-update: the standard plugin that keeps Anvil up to date from inside
// the game (ADR 0026 point 12, docs/spec/versioned-install-v1.md). It reads
// the pinned release (catalog/anvil.json), downloads and stages a newer one
// beside the running version, and switches current.toml so the next start
// uses it, all on a thread of its own. It has no settings and no UI: the
// overlay owns the `updates` setting, calls the service once the game is
// ready and words every notice (src/update/updater_service.h).
#include <anvil/anvil.hpp>
#include <anvil/anvil_game.h>

#include "core/catalog_signature.hpp"
#include "update/fetch.hpp"
#include "update/updater_service.h"
#include "updater.hpp"

#include <windows.h>

#include <string>

namespace {

namespace fs = std::filesystem;

// For the process: the worker may run while the game exits, so neither is ever destroyed.
anvil_update::Updater* g_updater = nullptr;

void status(AnvilUpdateStatus* out) { g_updater->status(out); }
AnvilResult check(uint32_t mode, uint32_t by_player) { return g_updater->check(mode, by_player != 0); }
AnvilResult update_now() { return g_updater->update_now(); }
AnvilResult cancel() { return g_updater->cancel(); }
uint32_t notes(const char* language, AnvilUpdateNoteLine line, void* context) {
    return g_updater->notes(language != nullptr ? language : "en", line, context);
}
AnvilResult retry_rolled_back() { return g_updater->retry_rolled_back(); }
uint32_t plugins(AnvilUpdatePlugin* out, uint32_t capacity) { return g_updater->plugins(out, capacity); }
AnvilResult stage_plugin(const char* id) {
    return id != nullptr ? g_updater->stage_plugin(id) : ANVIL_ERROR_INVALID_ARGUMENT;
}

const AnvilUpdateService kService{sizeof(AnvilUpdateService), status, check, update_now, cancel, notes,
                                  retry_rolled_back, plugins, stage_plugin};

std::wstring environment(const wchar_t* name) {
    wchar_t value[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(name, value, MAX_PATH);
    return n > 0 && n < MAX_PATH ? std::wstring(value, n) : std::wstring();
}

// The game folder: eu4.exe's.
fs::path game_dir() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (n == 0) return {};
        if (n < path.size()) {
            path.resize(n);
            return fs::path(path).parent_path();
        }
        path.resize(path.size() * 2);
    }
}

std::wstring agent(std::string_view version) {
    std::wstring out = L"anvil-update/";
    for (const char c : version) out += static_cast<wchar_t>(static_cast<unsigned char>(c));
    return out;
}

struct Update : anvil::Plugin {
    void load(anvil::Host& host) override {
        anvil_update::UpdaterConfig config;
        config.game_dir = game_dir();
        config.running = std::string(host.anvil_version());
        if (host.game().build_id != nullptr) config.build = host.game().build_id;
        config.benchmark = !environment(L"ANVIL_BENCHMARK").empty();
        config.auto_available = !anvil::trusted::built_in_keys().empty();
        // The in-game test on a copy of the game (docs/design/04-core-and-standard-plugins.md,
        // `anvil-update`): the pin and the package from a folder, never the network.
        const std::wstring source = environment(L"ANVIL_UPDATE_TEST_SOURCE");
        if (!source.empty()) {
            const unsigned pace = anvil::update::test_source_pace_ms();
            config.fetch = anvil::update::folder_fetch(fs::path(source), pace);
            host.warn("ANVIL_UPDATE_TEST_SOURCE is set: the update check reads the pin and the package from that "
                      "folder, not from the network ({} ms per 64 KB, ANVIL_UPDATE_TEST_PACE_MS)",
                      pace);
        } else {
            config.fetch = anvil::update::https_fetch(agent(config.running));
            // winhttp.dll is delay-loaded: only from System32, and only when a check runs.
            config.network_ready = [](std::string& why) {
                if (LoadLibraryExW(L"winhttp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) != nullptr) return true;
                why = "winhttp.dll cannot be loaded (error " + std::to_string(GetLastError()) + ")";
                return false;
            };
        }
        config.changed = [] {
            try {
                anvil::Host{}.publish(ANVIL_UPDATE_EVENT_CHANGED);
            } catch (...) {
            }
        };
        config.log = [](bool warning, const std::string& line) {
            const anvil::Host h;
            if (warning) {
                h.warn("{}", line);
            } else {
                h.info("{}", line);
            }
        };
        g_updater = new anvil_update::Updater(std::move(config));
        host.register_service(ANVIL_UPDATE_SERVICE, ANVIL_UPDATE_SERVICE_VERSION, kService);

        // The check waits for the main menu (ADR 0026 point 12), as the release check did.
        const auto* game = host.service<AnvilGameService>(ANVIL_GAME_SERVICE, ANVIL_GAME_SERVICE_VERSION);
        if (game == nullptr) {
            g_updater->game_ready();
            return;
        }
        host.subscribe(ANVIL_GAME_EVENT_READY, [] { g_updater->game_ready(); });
        // Ready before the subscription: the event will not come again.
        if (game->ready != nullptr && game->ready() != 0) g_updater->game_ready();
    }
};

}  // namespace

ANVIL_PLUGIN(Update)
