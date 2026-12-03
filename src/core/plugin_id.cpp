#include "plugin_id.hpp"

namespace anvil {

bool is_valid_plugin_id(std::string_view id) {
    if (id.empty() || id.size() > 64 || id.front() == '-' || id.back() == '-') return false;
    for (char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    // The id names the plugin's folders (plugins/<id>, data/<id>): a device
    // name there opens the device, or on Windows 11 makes a folder that the
    // Manager's own path checks then refuse to remove.
    static constexpr std::string_view devices[] = {"con", "prn", "aux", "nul"};
    for (const std::string_view device : devices) {
        if (id == device) return false;
    }
    if (id.size() == 4 && (id.starts_with("com") || id.starts_with("lpt")) && id[3] >= '0' && id[3] <= '9') return false;
    return true;
}

bool is_reserved_plugin_id(std::string_view id) { return id == "anvil"; }

}  // namespace anvil
