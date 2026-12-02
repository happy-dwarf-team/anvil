// The writer of withdrawn-kept.txt (withdrawn_kept.hpp): in anvil_core, which
// has the atomic write; the reader is in anvil_trusted, which the overlay links.
#include "files.hpp"
#include "withdrawn_kept.hpp"

namespace anvil {

bool add_withdrawn_kept(const std::filesystem::path& anvil_dir, std::string_view hash, std::string& error) {
    const std::set<std::string, std::less<>> one = parse_withdrawn_kept(hash);
    if (one.empty()) {
        error = "'" + std::string(hash) + "' is not a folder hash";
        return false;
    }
    std::set<std::string, std::less<>> hashes = read_withdrawn_kept(anvil_dir);
    if (hashes.contains(*one.begin())) return true;
    hashes.insert(*one.begin());
    return write_file_atomic(withdrawn_kept_file(anvil_dir), format_withdrawn_kept(hashes), error);
}

}  // namespace anvil
