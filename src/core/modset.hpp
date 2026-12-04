#pragma once

#include "playset.hpp"
#include "profiles.hpp"

#include <anvil/anvil_modset.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace anvil {

// anvil.modset v1 (ADR 0015): the mod set the start read, for plugins. One
// instance per process; service() is what the core registers. The service's
// functions have no context, so they answer from the instance made last.
class Modset {
public:
    // The settings profile of a handle's plugin; nullptr when it has no selector.
    using ProfileOf = std::function<const ProfileResolution*(AnvilPlugin* self)>;

    Modset(const std::vector<PlaysetMod>& mods, ProfileOf profile_of);
    ~Modset();
    Modset(const Modset&) = delete;
    Modset& operator=(const Modset&) = delete;

    const AnvilModsetService* service() const { return &service_; }

    uint32_t count() const { return static_cast<uint32_t>(mods_.size()); }
    AnvilResult get(uint32_t index, AnvilMod* out) const;
    AnvilResult profile(AnvilPlugin* self, AnvilModsetProfile* out);
    AnvilResult folder(uint32_t index, const char** out) const;

private:
    struct Entry {
        std::string descriptor, name, version, workshop_id;
        std::string folder;  // UTF-8, absolute; empty without one
        bool zipped = false;
    };
    std::vector<Entry> mods_;
    ProfileOf profile_of_;
    // The answers of profile(): the strings stay valid for the process.
    std::vector<std::unique_ptr<std::string>> texts_;
    const char* keep(const std::string& text);
    AnvilModsetService service_{};
};

}  // namespace anvil
