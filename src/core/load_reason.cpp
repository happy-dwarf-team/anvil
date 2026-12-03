#include "load_reason.hpp"

namespace anvil {

LoadReason::LoadReason(i18n::Message why, SkipKind kind_, bool disabled_)
    : kind(kind_), disabled(disabled_), why_(std::move(why)) {
    english_ = i18n::english(why_);
    message_ = why_.empty() ? std::string() : i18n::serialize(why_);
}

}  // namespace anvil
