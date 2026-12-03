#include "modset.hpp"

#include "log.hpp"

#include <atomic>
#include <memory>
#include <mutex>

namespace anvil {
namespace {

std::atomic<Modset*> g_modset{nullptr};
std::mutex g_texts;

uint32_t modset_count() {
    const Modset* m = g_modset.load(std::memory_order_acquire);
    return m != nullptr ? m->count() : 0;
}

AnvilResult modset_get(uint32_t index, AnvilMod* out) {
    const Modset* m = g_modset.load(std::memory_order_acquire);
    return m != nullptr ? m->get(index, out) : ANVIL_ERROR_INVALID_ARGUMENT;
}

AnvilResult modset_profile(AnvilPlugin* self, AnvilModsetProfile* out) {
    Modset* m = g_modset.load(std::memory_order_acquire);
    return m != nullptr ? m->profile(self, out) : ANVIL_ERROR_INVALID_ARGUMENT;
}

AnvilResult modset_folder(uint32_t index, const char** out) {
    const Modset* m = g_modset.load(std::memory_order_acquire);
    return m != nullptr ? m->folder(index, out) : ANVIL_ERROR_INVALID_ARGUMENT;
}

}  // namespace

Modset::Modset(const std::vector<PlaysetMod>& mods, ProfileOf profile_of) : profile_of_(std::move(profile_of)) {
    for (const PlaysetMod& mod : mods) {
        mods_.push_back({mod.descriptor, mod.name, mod.version, mod.workshop_id,
                         mod.folder.empty() ? std::string() : narrow(mod.folder.wstring()), mod.zipped});
    }
    service_.size = sizeof(AnvilModsetService);
    service_.count = &modset_count;
    service_.get = &modset_get;
    service_.profile = &modset_profile;
    service_.folder = &modset_folder;
    g_modset.store(this, std::memory_order_release);
}

Modset::~Modset() {
    Modset* self = this;
    g_modset.compare_exchange_strong(self, nullptr, std::memory_order_acq_rel);
}

AnvilResult Modset::get(uint32_t index, AnvilMod* out) const {
    if (out == nullptr || index >= mods_.size()) return ANVIL_ERROR_INVALID_ARGUMENT;
    const Entry& e = mods_[index];
    out->descriptor = e.descriptor.c_str();
    out->name = e.name.c_str();
    out->version = e.version.c_str();
    out->workshop_id = e.workshop_id.c_str();
    return ANVIL_OK;
}

AnvilResult Modset::folder(uint32_t index, const char** out) const {
    if (out == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (index >= mods_.size()) return ANVIL_ERROR_INVALID_ARGUMENT;
    const Entry& e = mods_[index];
    if (e.folder.empty()) return e.zipped ? ANVIL_ERROR_UNSUPPORTED : ANVIL_ERROR_NOT_FOUND;
    *out = e.folder.c_str();
    return ANVIL_OK;
}

const char* Modset::keep(const std::string& text) {
    for (const auto& t : texts_) {
        if (*t == text) return t->c_str();
    }
    texts_.push_back(std::make_unique<std::string>(text));
    return texts_.back()->c_str();
}

AnvilResult Modset::profile(AnvilPlugin* self, AnvilModsetProfile* out) {
    if (self == nullptr || out == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    const ProfileResolution* p = profile_of_ ? profile_of_(self) : nullptr;
    if (p == nullptr) return ANVIL_ERROR_NOT_DECLARED;
    const std::lock_guard lock(g_texts);
    out->selected = keep(p->selected);
    out->resolved = keep(p->resolved);
    out->automatic = keep(p->automatic);
    return ANVIL_OK;
}

}  // namespace anvil
