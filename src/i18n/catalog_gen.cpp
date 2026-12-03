// anvil_i18n_gen <translations/<code>.toml> <out.cpp> <symbol>: one language's
// table of Anvil's own translations, compiled into anvil_i18n at build time
// (catalog_file.hpp). It writes the output only when it changed, so an
// unchanged file does not rebuild the binaries; a file it cannot read stops
// the build with its line.
#include "i18n/catalog_file.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr, "usage: anvil_i18n_gen <translations/<code>.toml> <out.cpp> <symbol>\n");
        return 2;
    }
    const std::filesystem::path in = argv[1];
    const std::filesystem::path out = argv[2];
    const anvil::i18n::CatalogFileResult parsed = anvil::i18n::load_catalog_file(in);
    if (!parsed.file) {
        // file(line): error, as MSVC writes it, so IDEs jump to the line.
        std::fprintf(stderr, "%s(%u): error: %s\n", in.string().c_str(), parsed.line, parsed.error.c_str());
        return 1;
    }
    const std::string from = "src/i18n/translations/" + in.filename().string();
    const std::string source = anvil::i18n::catalog_source(*parsed.file, argv[3], from);
    std::string current;
    if (std::ifstream existing{out, std::ios::binary}) {
        std::ostringstream text;
        text << existing.rdbuf();
        current = text.str();
    }
    if (current == source) return 0;
    std::error_code ec;
    std::filesystem::create_directories(out.parent_path(), ec);
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file << source;
    if (!file) {
        std::fprintf(stderr, "%s: error: cannot be written\n", out.string().c_str());
        return 1;
    }
    return 0;
}
