#pragma once
// The "did you mean" hint of the files Anvil reads strictly or warns about
// (plugin.toml, anvil.toml): the known name closest to an unknown one.

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace anvil {

// Levenshtein distance: insertions, deletions and substitutions.
inline size_t edit_distance(std::string_view a, std::string_view b) {
    std::vector<size_t> row(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        size_t diagonal = row[0];
        row[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            const size_t up = row[j];
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diagonal = up;
        }
    }
    return row[b.size()];
}

// The candidate closest to `name` within two edits (the first of equals), or
// empty: a hint only for a close match.
template <class Names>
std::string nearest_name(std::string_view name, const Names& candidates) {
    std::string best;
    size_t best_distance = 3;
    for (const auto& candidate : candidates) {
        const size_t d = edit_distance(name, candidate);
        if (d < best_distance) {
            best_distance = d;
            best = std::string(candidate);
        }
    }
    return best;
}

}  // namespace anvil
