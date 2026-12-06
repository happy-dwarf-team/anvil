// The writer of catalog-seen.toml (catalog_signature.hpp): in anvil_core, which
// has the atomic write; the reader is in anvil_trusted, which the overlay links.
#include "catalog_signature.hpp"
#include "files.hpp"

namespace anvil::trusted {

bool record_catalog_seen(const std::filesystem::path& anvil_dir, CatalogFile file, int64_t sequence,
                         std::string& error) {
    Seen seen = read_catalog_seen(anvil_dir);
    int64_t& slot = file == CatalogFile::Trusted ? seen.trusted : file == CatalogFile::Plugins ? seen.plugins : seen.anvil;
    if (sequence <= slot) return true;
    slot = sequence;
    return write_file_atomic(catalog_seen_file(anvil_dir), format_catalog_seen(seen), error);
}

}  // namespace anvil::trusted
