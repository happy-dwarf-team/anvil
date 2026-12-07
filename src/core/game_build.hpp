#pragma once

#include "i18n/message.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil {

struct KnownBuild {
    const char* id;
    uint32_t pe_timestamp;
    uint32_t size_of_image;
    uint32_t pe_checksum;
    uint32_t entry_point_rva;
    uint64_t file_size;
    const char* sha256;            // upper-case hex of the whole file
};

struct PeIdentity {
    uintptr_t image_base = 0;
    uint32_t pe_timestamp = 0;
    uint32_t size_of_image = 0;
    uint32_t pe_checksum = 0;
    uint32_t entry_point_rva = 0;
};

// Reads the identity of a mapped PE image (the running eu4.exe).
std::optional<PeIdentity> read_pe_identity(const void* image_base);

// Header-identity match against the compiled-in table (no file hashing).
const KnownBuild* find_known_build(const PeIdentity& identity);
// Full-file match against the compiled-in table (`sha256` in upper-case hex).
const KnownBuild* find_known_build_by_sha256(std::string_view sha256);
// The row of a build id ("eu4-1.37.5-steam-win64"), nullptr for an id the table does not have.
const KnownBuild* find_known_build_by_id(std::string_view id);

// True when `game_dir` is a GOG install: GOG Galaxy and GOG's installers leave
// goggame-2057001589.info there. It is the only sign that works for a build
// Anvil does not know, since a GOG folder has a steam_appid.txt too.
bool is_gog_folder(const std::filesystem::path& game_dir);

// The newest GOG version Anvil knows, from the last GOG row of the table of
// builds ("1.37.5.2"): the only place the words to a GOG player get it from.
std::string known_gog_version();

// What the game folder says about an eu4.exe Anvil does not know (design §6):
// the store, the version Paradox's launcher records in launcher-settings.json,
// and the DLLs next to eu4.exe that came neither with EU4 nor with Anvil.
struct BuildEvidence {
    bool gog = false;           // is_gog_folder, or the launcher's file says "gog"
    std::string store;          // "distPlatform", lower case ("steam", "gog"); "" when not recorded
    std::string version;        // "rawVersion" (else "version") without its "v": "1.37.5.0"; "" when not recorded
    std::vector<std::string> foreign_dlls;  // file names, sorted, case as on disk
};

// Reads launcher-settings.json and lists the folder's DLLs; a file that is
// missing or does not parse leaves its fields empty.
BuildEvidence read_build_evidence(const std::filesystem::path& game_dir);

// The DLL names of `files` (any case) that are neither EU4's own (Steam's or
// GOG's, and d3dx9_43.dll, which eu4.exe imports) nor Anvil's version.dll, sorted.
std::vector<std::string> foreign_dlls(const std::vector<std::string>& files);

// How `version` ("1.37.5.0", "1.36.2") stands to 1.37.5, the version Anvil runs
// on: -1 older, 0 the same (any fourth part), 1 newer; nullopt when it is not
// a version.
std::optional<int> compare_to_1_37_5(std::string_view version);

// Why a plugin that uses game addresses is skipped on a build Anvil does not
// know, said to the player as the cause and the one thing that fixes it: another
// store, another version (older: update; newer: wait or go back), a changed
// eu4.exe (verify the game's files), or, with nothing recorded, the build alone.
// DLLs of other programs next to eu4.exe are named when the file was changed
// or nothing is known ("build_dlls": the reason, then "foreign_dlls"). The
// codes and their parts: i18n::is_unknown_build and unknown_build_parts.
i18n::Message diagnose_unknown_build(const BuildEvidence& evidence);

// diagnose_unknown_build of the folder's evidence.
i18n::Message unknown_build_reason(const std::filesystem::path& game_dir);


// SHA-256 of a file as upper-case hex (BCrypt); empty on failure.
std::string sha256_file(const std::filesystem::path& file);
// SHA-256 of bytes in memory as upper-case hex (BCrypt); empty on failure.
std::string sha256_bytes(const void* data, size_t size);

// Full-file check with a cache keyed by size + last write time, stored in
// `cache_file`. Returns true when the file hash equals build.sha256.
// Meant to run off the critical path (it may hash ~38 MB once).
bool verify_build_file(const KnownBuild& build, const std::filesystem::path& exe, const std::filesystem::path& cache_file,
                       std::string& actual_sha256);

}  // namespace anvil
