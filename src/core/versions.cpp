#include "core/versions.hpp"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>

namespace anvil::versions {

namespace fs = std::filesystem;

namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

std::vector<std::string_view> lines_of(std::string_view text) {
    std::vector<std::string_view> lines;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t end = text.find('\n', start);
        std::string_view line = text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        lines.push_back(line);
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return lines;
}

template <typename T>
bool parse_unsigned(std::string_view s, T& out) {
    if (s.empty() || s.size() > 20) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc() && ptr == s.data() + s.size();
}

bool is_lower_hex64(std::string_view s) {
    if (s.size() != 64) return false;
    return std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::optional<std::string> read_text(const fs::path& file, size_t limit) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::string text;
    char buffer[4096];
    while (in.read(buffer, sizeof(buffer)) || in.gcount() > 0) {
        text.append(buffer, static_cast<size_t>(in.gcount()));
        if (text.size() > limit) return std::nullopt;
    }
    return text;
}

fs::path from_utf8(std::string_view s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

std::string to_utf8(const fs::path& p) {
    const std::u8string u8 = p.generic_u8string();
    return std::string(u8.begin(), u8.end());
}

// SemVer 2.0.0: major.minor.patch, optional -pre and +build.
struct SemVer {
    uint64_t major = 0, minor = 0, patch = 0;
    std::vector<std::string_view> pre;
};

std::optional<SemVer> parse_semver(std::string_view s) {
    const size_t plus = s.find('+');
    std::string_view build;
    if (plus != std::string_view::npos) {
        build = s.substr(plus + 1);
        s = s.substr(0, plus);
        if (build.empty()) return std::nullopt;
    }
    std::string_view pre;
    const size_t dash = s.find('-');
    if (dash != std::string_view::npos) {
        pre = s.substr(dash + 1);
        s = s.substr(0, dash);
        if (pre.empty()) return std::nullopt;
    }
    SemVer v;
    uint64_t* parts[3] = {&v.major, &v.minor, &v.patch};
    for (int i = 0; i < 3; ++i) {
        const size_t dot = s.find('.');
        const std::string_view n = i < 2 ? s.substr(0, dot) : s;
        if (i < 2 && dot == std::string_view::npos) return std::nullopt;
        if (n.size() > 1 && n.front() == '0') return std::nullopt;
        if (!parse_unsigned(n, *parts[i])) return std::nullopt;
        if (i < 2) s = s.substr(dot + 1);
    }
    const auto ident_ok = [](std::string_view id) {
        if (id.empty()) return false;
        return std::all_of(id.begin(), id.end(), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-';
        });
    };
    while (!pre.empty()) {
        const size_t dot = pre.find('.');
        const std::string_view id = pre.substr(0, dot);
        if (!ident_ok(id)) return std::nullopt;
        v.pre.push_back(id);
        if (dot == std::string_view::npos) break;
        pre = pre.substr(dot + 1);
        if (pre.empty()) return std::nullopt;
    }
    while (!build.empty()) {
        const size_t dot = build.find('.');
        if (!ident_ok(build.substr(0, dot))) return std::nullopt;
        if (dot == std::string_view::npos) break;
        build = build.substr(dot + 1);
        if (build.empty()) return std::nullopt;
    }
    return v;
}

bool all_digits(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

int compare_ident(std::string_view a, std::string_view b) {
    const bool na = all_digits(a), nb = all_digits(b);
    if (na && nb) {
        if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
        return a.compare(b) < 0 ? -1 : (a.compare(b) > 0 ? 1 : 0);
    }
    if (na != nb) return na ? -1 : 1;
    const int c = a.compare(b);
    return c < 0 ? -1 : (c > 0 ? 1 : 0);
}

}  // namespace

fs::path versions_dir(const fs::path& anvil_dir) { return anvil_dir / "versions"; }

fs::path version_dir(const fs::path& anvil_dir, std::string_view version) {
    return versions_dir(anvil_dir) / from_utf8(version);
}

fs::path current_file(const fs::path& anvil_dir) { return versions_dir(anvil_dir) / kCurrentName; }

bool valid_version_name(std::string_view name) {
    if (name.empty() || name.size() > 64) return false;
    for (char c : name) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' ||
                        c == '+' || c == '-';
        if (!ok) return false;
    }
    if (name.find("..") != std::string_view::npos) return false;
    return parse_semver(name).has_value();
}

int compare_versions(std::string_view a, std::string_view b) {
    const auto va = parse_semver(a), vb = parse_semver(b);
    if (!va || !vb) {
        if (va.has_value() != vb.has_value()) return va ? -1 : 1;
        const int c = a.compare(b);
        return c < 0 ? -1 : (c > 0 ? 1 : 0);
    }
    const uint64_t x[3] = {va->major, va->minor, va->patch}, y[3] = {vb->major, vb->minor, vb->patch};
    for (int i = 0; i < 3; ++i) {
        if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    }
    if (va->pre.empty() != vb->pre.empty()) return va->pre.empty() ? 1 : -1;
    for (size_t i = 0; i < va->pre.size() && i < vb->pre.size(); ++i) {
        if (const int c = compare_ident(va->pre[i], vb->pre[i]); c != 0) return c;
    }
    if (va->pre.size() != vb->pre.size()) return va->pre.size() < vb->pre.size() ? -1 : 1;
    return 0;
}

// ---- current.toml ----------------------------------------------------------

std::optional<CurrentFile> parse_current(std::string_view text) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);  // saved by an editor with a BOM
    CurrentFile out;
    bool have_schema = false, have_current = false;
    std::map<std::string, bool> seen;
    for (std::string_view raw : lines_of(text)) {
        std::string_view line = trim(raw);
        if (line.empty() || line.front() == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) return std::nullopt;
        const std::string key(trim(line.substr(0, eq)));
        std::string_view value = trim(line.substr(eq + 1));
        if (seen[key]) return std::nullopt;
        seen[key] = true;
        // A value: "string" (no quote or backslash inside), true/false or an
        // unsigned integer, then optionally a comment.
        enum class Kind { Str, Bool, Int } kind;
        std::string str;
        bool boolean = false;
        uint64_t integer = 0;
        if (!value.empty() && value.front() == '"') {
            const size_t close = value.find('"', 1);
            if (close == std::string_view::npos) return std::nullopt;
            str = std::string(value.substr(1, close - 1));
            if (str.find('\\') != std::string::npos) return std::nullopt;
            value = trim(value.substr(close + 1));
            kind = Kind::Str;
        } else {
            const size_t hash = value.find('#');
            const std::string_view word = trim(value.substr(0, hash));
            value = hash == std::string_view::npos ? std::string_view() : value.substr(hash);
            if (word == "true" || word == "false") {
                kind = Kind::Bool;
                boolean = word == "true";
            } else if (parse_unsigned(word, integer)) {
                kind = Kind::Int;
            } else {
                return std::nullopt;
            }
        }
        if (!value.empty() && value.front() != '#') return std::nullopt;
        if (key == "schema") {
            if (kind != Kind::Int || integer != 1) return std::nullopt;
            have_schema = true;
        } else if (key == "current" || key == "previous" || key == "rolled_back_from") {
            if (kind != Kind::Str) return std::nullopt;
            if (!str.empty() && !valid_version_name(str)) return std::nullopt;
            if (key == "current") {
                if (str.empty()) return std::nullopt;
                out.current = str;
                have_current = true;
            } else if (key == "previous") {
                out.previous = str;
            } else {
                out.rolled_back_from = str;
            }
        } else if (key == "pending") {
            if (kind != Kind::Bool) return std::nullopt;
            out.pending = boolean;
        } else if (key == "pending_starts") {
            if (kind != Kind::Int || integer > 1000) return std::nullopt;
            out.pending_starts = static_cast<int>(integer);
        } else {
            return std::nullopt;
        }
    }
    if (!have_schema || !have_current) return std::nullopt;
    return out;
}

std::optional<CurrentFile> read_current(const fs::path& file) {
    const std::optional<std::string> text = read_text(file, 64 * 1024);
    if (!text) return std::nullopt;
    return parse_current(*text);
}

std::string format_current(const CurrentFile& f) {
    std::string out = "# Which Anvil version starts (ADR 0026). Written by Anvil; edit only to choose a version by hand.\n";
    out += "schema = 1\n";
    out += "current = \"" + f.current + "\"\n";
    if (!f.previous.empty()) out += "previous = \"" + f.previous + "\"\n";
    out += std::string("pending = ") + (f.pending ? "true" : "false") + "\n";
    out += "pending_starts = " + std::to_string(f.pending_starts) + "\n";
    if (!f.rolled_back_from.empty()) out += "rolled_back_from = \"" + f.rolled_back_from + "\"\n";
    return out;
}

namespace {

// <file>.tmp, flushed, then renamed over `file`; creates its folder.
bool replace_file(const fs::path& file, const std::string& text, std::string& error) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path tmp = file;
    tmp += L".tmp";
    {
        // The data reaches the disk before the rename: WRITE_THROUGH covers only the rename,
        // and a current.toml left empty by a power loss would drop `previous`.
        DeleteFileW(tmp.c_str());  // left by an earlier write; a link is removed, never written through
        const HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            error = "cannot write " + to_utf8(tmp) + " (error " + std::to_string(GetLastError()) + ")";
            return false;
        }
        DWORD written = 0;
        const bool ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
                        written == text.size() && FlushFileBuffers(h);
        const DWORD code = ok ? 0 : GetLastError();
        CloseHandle(h);
        if (!ok) {
            error = "cannot write " + to_utf8(tmp) + " (error " + std::to_string(code) + ")";
            fs::remove(tmp, ec);
            return false;
        }
    }
    if (!MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = "cannot replace " + to_utf8(file) + " (error " + std::to_string(GetLastError()) + ")";
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

}  // namespace

bool write_current(const fs::path& file, const CurrentFile& value, std::string& error) {
    if (!valid_version_name(value.current) || (!value.previous.empty() && !valid_version_name(value.previous))) {
        error = "not a version name";
        return false;
    }
    return replace_file(file, format_current(value), error);
}

// ---- anvil-withdrawn.txt ----------------------------------------------------

bool Withdrawn::has(std::string_view version) const {
    return std::find(versions.begin(), versions.end(), version) != versions.end();
}

fs::path withdrawn_file(const fs::path& anvil_dir) { return anvil_dir / "data" / "anvil" / "anvil-withdrawn.txt"; }

std::optional<Withdrawn> parse_withdrawn_file(std::string_view text) {
    Withdrawn out;
    std::vector<std::string_view> lines = lines_of(text);
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    constexpr std::string_view kSequence = "sequence ", kVersion = "version ";
    if (lines.size() < 2 || lines[0] != "anvil-withdrawn 1" || !lines[1].starts_with(kSequence) ||
        !parse_unsigned(lines[1].substr(kSequence.size()), out.sequence)) {
        return std::nullopt;
    }
    for (size_t i = 2; i < lines.size(); ++i) {
        if (!lines[i].starts_with(kVersion)) return std::nullopt;
        const std::string_view version = lines[i].substr(kVersion.size());
        if (!valid_version_name(version)) return std::nullopt;
        out.versions.emplace_back(version);
    }
    return out;
}

std::string format_withdrawn_file(const Withdrawn& w) {
    std::string out = "anvil-withdrawn 1\nsequence " + std::to_string(w.sequence) + "\n";
    for (const std::string& version : w.versions) out += "version " + version + "\n";
    return out;
}

Withdrawn read_withdrawn(const fs::path& anvil_dir) {
    const std::optional<std::string> text = read_text(withdrawn_file(anvil_dir), 64 * 1024);
    return text ? parse_withdrawn_file(*text).value_or(Withdrawn{}) : Withdrawn{};
}

bool record_withdrawn(const fs::path& anvil_dir, const Withdrawn& withdrawn, std::string& error) {
    const Withdrawn old = read_withdrawn(anvil_dir);
    if (withdrawn.sequence < old.sequence) return true;
    if (withdrawn.versions == old.versions && (withdrawn.sequence == old.sequence || old.sequence == 0)) return true;
    return replace_file(withdrawn_file(anvil_dir), format_withdrawn_file(withdrawn), error);
}

// ---- manifest.txt ----------------------------------------------------------

const ManifestFile* Manifest::find(std::string_view path) const {
    for (const ManifestFile& f : files) {
        if (f.path == path) return &f;
    }
    return nullptr;
}

namespace {

bool valid_relative_path(std::string_view path) {
    if (path.empty() || path.front() == '/' || path.back() == '/') return false;
    if (path.find('\\') != std::string_view::npos || path.find(':') != std::string_view::npos) return false;
    if (path.find("//") != std::string_view::npos) return false;
    size_t start = 0;
    while (start <= path.size()) {
        const size_t end = path.find('/', start);
        const std::string_view part = path.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        if (part == "." || part == "..") return false;
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return std::all_of(path.begin(), path.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x20; });
}

}  // namespace

std::optional<Manifest> parse_manifest(std::string_view text, std::string& error) {
    Manifest m;
    std::vector<std::string_view> lines = lines_of(text);
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    if (lines.size() < 4) {
        error = "manifest too short";
        return std::nullopt;
    }
    if (lines[0] != "anvil-manifest 1") {
        error = "not a version 1 manifest";
        return std::nullopt;
    }
    const auto field = [&](std::string_view line, std::string_view name) -> std::optional<std::string_view> {
        if (line.size() <= name.size() + 1 || line.substr(0, name.size()) != name || line[name.size()] != ' ') {
            return std::nullopt;
        }
        return line.substr(name.size() + 1);
    };
    const auto version = field(lines[1], "version");
    const auto abi = field(lines[2], "loader_abi");
    const auto min_abi = field(lines[3], "core_min_loader_abi");
    if (!version || !valid_version_name(*version) || !abi || !parse_unsigned(*abi, m.loader_abi) || !min_abi ||
        !parse_unsigned(*min_abi, m.core_min_loader_abi)) {
        error = "manifest header does not parse";
        return std::nullopt;
    }
    m.version = std::string(*version);
    for (size_t i = 4; i < lines.size(); ++i) {
        const auto rest = field(lines[i], "file");
        ManifestFile f;
        if (!rest) {
            error = "line " + std::to_string(i + 1) + " is not a file line";
            return std::nullopt;
        }
        const size_t s1 = rest->find(' ');
        const size_t s2 = s1 == std::string_view::npos ? s1 : rest->find(' ', s1 + 1);
        if (s2 == std::string_view::npos) {
            error = "line " + std::to_string(i + 1) + " does not parse";
            return std::nullopt;
        }
        const std::string_view hash = rest->substr(0, s1), size = rest->substr(s1 + 1, s2 - s1 - 1),
                               path = rest->substr(s2 + 1);
        if (!is_lower_hex64(hash) || !parse_unsigned(size, f.size) || !valid_relative_path(path) ||
            path == kManifestName) {
            error = "line " + std::to_string(i + 1) + " does not parse";
            return std::nullopt;
        }
        f.sha256 = std::string(hash);
        f.path = std::string(path);
        if (!m.files.empty() && !(m.files.back().path < f.path)) {
            error = "files not sorted or listed twice at line " + std::to_string(i + 1);
            return std::nullopt;
        }
        m.files.push_back(std::move(f));
    }
    return m;
}

std::string format_manifest(const Manifest& m) {
    std::string out = "anvil-manifest 1\n";
    out += "version " + m.version + "\n";
    out += "loader_abi " + std::to_string(m.loader_abi) + "\n";
    out += "core_min_loader_abi " + std::to_string(m.core_min_loader_abi) + "\n";
    for (const ManifestFile& f : m.files) out += "file " + f.sha256 + " " + std::to_string(f.size) + " " + f.path + "\n";
    return out;
}

std::string sha256_file(const fs::path& file) {
    const HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::string result;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCRYPT_SUCCESS(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0))) {
        std::vector<unsigned char> buffer(1 << 16);
        DWORD n = 0;
        bool ok = true;
        while (ok && ReadFile(h, buffer.data(), static_cast<DWORD>(buffer.size()), &n, nullptr) && n > 0) {
            ok = BCRYPT_SUCCESS(BCryptHashData(hash, buffer.data(), n, 0));
        }
        unsigned char digest[32];
        if (ok && GetLastError() != ERROR_IO_PENDING &&
            BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0))) {
            static const char* hex = "0123456789abcdef";
            for (unsigned char b : digest) {
                result += hex[b >> 4];
                result += hex[b & 15];
            }
        }
        BCryptDestroyHash(hash);
    }
    CloseHandle(h);
    return result;
}

std::optional<Manifest> manifest_of_folder(const fs::path& folder, std::string version, std::string& error) {
    Manifest m;
    m.version = std::move(version);
    m.loader_abi = kLoaderAbi;
    m.core_min_loader_abi = kCoreMinLoaderAbi;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::none, ec), end; !ec && it != end;
         it.increment(ec)) {
        if (it->is_symlink(ec)) {
            error = "a link in the version folder: " + to_utf8(it->path());
            return std::nullopt;
        }
        if (!it->is_regular_file(ec)) continue;
        const std::string rel = to_utf8(it->path().lexically_relative(folder));
        if (rel == kManifestName) continue;
        ManifestFile f;
        f.path = rel;
        f.size = static_cast<uint64_t>(it->file_size(ec));
        f.sha256 = sha256_file(it->path());
        if (ec || f.sha256.empty()) {
            error = "cannot read " + to_utf8(it->path());
            return std::nullopt;
        }
        m.files.push_back(std::move(f));
    }
    if (ec) {
        error = "cannot list " + to_utf8(folder);
        return std::nullopt;
    }
    std::sort(m.files.begin(), m.files.end(), [](const ManifestFile& a, const ManifestFile& b) { return a.path < b.path; });
    return m;
}

namespace {

std::optional<Manifest> read_manifest_of(const fs::path& folder, std::string_view version, std::string& reason) {
    const std::optional<std::string> text = read_text(folder / kManifestName, 4 * 1024 * 1024);
    if (!text) {
        reason = "no readable manifest.txt";
        return std::nullopt;
    }
    std::string error;
    std::optional<Manifest> m = parse_manifest(*text, error);
    if (!m) {
        reason = "manifest.txt: " + error;
        return std::nullopt;
    }
    if (m->version != version) {
        reason = "manifest.txt names version " + m->version;
        return std::nullopt;
    }
    return m;
}

}  // namespace

std::string check_at_start(const fs::path& folder, std::string_view version) {
    std::string reason;
    const std::optional<Manifest> m = read_manifest_of(folder, version, reason);
    if (!m) return reason;
    const ManifestFile* core = m->find(kCoreDllName);
    if (core == nullptr) return "manifest.txt does not list anvil_core.dll";
    for (const ManifestFile& f : m->files) {
        std::error_code ec;
        const uintmax_t size = fs::file_size(folder / from_utf8(f.path), ec);
        if (ec) return f.path + " is missing";
        if (size != f.size) return f.path + " has another size than manifest.txt says";
    }
    if (sha256_file(folder / kCoreDll) != core->sha256) return "anvil_core.dll differs from manifest.txt";
    return {};
}

std::string check_full(const fs::path& folder, std::string_view version) {
    std::string reason;
    const std::optional<Manifest> m = read_manifest_of(folder, version, reason);
    if (!m) return reason;
    if (m->find(kCoreDllName) == nullptr) return "manifest.txt does not list anvil_core.dll";
    if (m->core_min_loader_abi > kLoaderAbi) {
        return "it needs loader ABI " + std::to_string(m->core_min_loader_abi) + ", this one has " +
               std::to_string(kLoaderAbi);
    }
    std::string error;
    const std::optional<Manifest> actual = manifest_of_folder(folder, std::string(version), error);
    if (!actual) return error;
    for (const ManifestFile& f : actual->files) {
        // The updater's own files beside a version's loader (spec §6 step 5), never listed.
        if (_stricmp(f.path.c_str(), "version.dll.next") == 0 || _stricmp(f.path.c_str(), "version.dll.retired") == 0) {
            continue;
        }
        const ManifestFile* listed = m->find(f.path);
        if (listed == nullptr) return f.path + " is not in manifest.txt";
        if (listed->size != f.size || listed->sha256 != f.sha256) return f.path + " differs from manifest.txt";
    }
    for (const ManifestFile& f : m->files) {
        if (actual->find(f.path) == nullptr) return f.path + " is missing";
    }
    return {};
}

// ---- the loader's choice ---------------------------------------------------

Choice choose_version(const std::optional<CurrentFile>& current, const std::vector<std::string>& folders,
                      const std::function<std::string(const std::string&)>& usable, const Withdrawn& withdrawn) {
    Choice c;
    const auto exists = [&](const std::string& v) {
        return !v.empty() && std::find(folders.begin(), folders.end(), v) != folders.end();
    };
    const auto check = [&](const std::string& v) -> std::string {
        if (!exists(v)) return "its folder is missing";
        return usable(v);
    };
    const auto roll_back = [&](const CurrentFile& cur, const std::string& why) {
        c.version = cur.previous;
        c.rolled_back = true;
        c.rolled_back_from = cur.current;
        c.write = true;
        c.updated = CurrentFile{cur.previous, "", false, 0, cur.current};
        c.log.push_back("Anvil " + cur.current + " " + why + "; back on " + cur.previous);
    };
    if (current) {
        const CurrentFile& cur = *current;
        if (withdrawn.has(cur.current)) {
            const std::string why_not = cur.previous.empty()          ? "there is no earlier version to go back to"
                                        : withdrawn.has(cur.previous) ? "the team withdrew " + cur.previous + " too"
                                                                      : check(cur.previous);
            if (why_not.empty()) {
                roll_back(cur, "was withdrawn by the Anvil team");
                return c;
            }
            c.log.push_back("the Anvil team withdrew Anvil " + cur.current + ", but it stays: " +
                            (cur.previous.empty() || withdrawn.has(cur.previous)
                                 ? why_not
                                 : "Anvil " + cur.previous + " cannot start: " + why_not));
        }
        if (cur.pending && cur.pending_starts + 1 > 2) {
            if (!cur.previous.empty() && check(cur.previous).empty()) {
                roll_back(cur, "did not reach the main menu in two starts");
                return c;
            }
            c.log.push_back("Anvil " + cur.current + " did not reach the main menu in two starts, and there is no "
                            "earlier version to go back to");
        }
        const std::string reason = check(cur.current);
        if (reason.empty()) {
            c.version = cur.current;
            if (cur.pending) {
                c.pending = true;
                c.write = true;
                c.updated = cur;
                c.updated.pending_starts = cur.pending_starts + 1;
                c.log.push_back("Anvil " + cur.current + ": start " + std::to_string(c.updated.pending_starts) +
                                " of a new version");
            }
            return c;
        }
        c.log.push_back("Anvil " + cur.current + " cannot start: " + reason);
        if (!cur.previous.empty() && check(cur.previous).empty()) {
            roll_back(cur, "cannot start");
            return c;
        }
    } else {
        c.log.push_back("anvil/versions/current.toml is missing or does not parse");
    }
    std::vector<std::string> sorted = folders;
    std::sort(sorted.begin(), sorted.end(), [](const std::string& a, const std::string& b) {
        return compare_versions(a, b) > 0;
    });
    for (const std::string& v : sorted) {
        if (current && (v == current->current || v == current->previous)) continue;  // tried above
        // A version the loader rolled back from stays out until a newer one is pinned (ADR 0026 point 7).
        if (current && v == current->rolled_back_from) {
            c.log.push_back("Anvil " + v + " is skipped: Anvil rolled back from it");
            continue;
        }
        const std::string reason = check(v);
        if (!reason.empty()) {
            c.log.push_back("Anvil " + v + " cannot start: " + reason);
            continue;
        }
        c.version = v;
        c.write = true;
        // The next folder down stays as `previous`, so retention keeps it and a rollback has somewhere to go
        // (an unreadable current.toml must not cost the safety net).
        std::string below;
        for (const std::string& w : sorted) {
            if (compare_versions(w, v) < 0) {
                below = w;
                break;
            }
        }
        // Pending, as a new version: a fallback choice no start has confirmed (a folder a rollback left, or the
        // newest one after current.toml was lost) still goes back to `below` if it fails two starts.
        c.pending = true;
        // The version rolled back from stays recorded: it is the one that can fail again and again.
        const std::string failed =
            !current ? "" : (!current->rolled_back_from.empty() ? current->rolled_back_from : current->current);
        c.updated = CurrentFile{v, below, true, 1, failed};
        if (c.updated.rolled_back_from == v) c.updated.rolled_back_from.clear();
        c.log.push_back("starting Anvil " + v + ", the newest version folder that can start");
        return c;
    }
    c.log.push_back("no Anvil version can start; the game starts without Anvil");
    return c;
}

std::vector<std::string> version_folders(const fs::path& anvil_dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(versions_dir(anvil_dir), ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec) || it->is_symlink(ec)) continue;
        const std::string name = to_utf8(it->path().filename());
        if (valid_version_name(name)) out.push_back(name);
    }
    return out;
}

std::optional<std::string> installed_version(const fs::path& anvil_dir) {
    const auto current = read_current(current_file(anvil_dir));
    std::error_code ec;
    if (!current || !fs::is_directory(version_dir(anvil_dir, current->current), ec)) return std::nullopt;
    return current->current;
}

fs::path installed_standard_plugins(const fs::path& anvil_dir) {
    if (const auto version = installed_version(anvil_dir)) return version_dir(anvil_dir, *version) / "plugins";
    return anvil_dir / "plugins";
}

namespace {

bool is_junction(const fs::path& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

// Removes a folder's tree without following a junction inside it: a link
// goes, never what it points to.
bool remove_tree_here(const fs::path& folder) {
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path p = it->path();
        if (is_junction(p)) {
            if (!RemoveDirectoryW(p.c_str()) && !DeleteFileW(p.c_str())) return false;
        } else if (it->is_directory(ec)) {
            if (!remove_tree_here(p)) return false;
        } else {
            SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
            if (!DeleteFileW(p.c_str())) return false;
        }
    }
    return RemoveDirectoryW(folder.c_str()) != 0;
}

}  // namespace

FolderLock::FolderLock(const fs::path& game_dir, unsigned long wait_ms) {
    std::error_code ec;
    std::wstring key = fs::absolute(game_dir, ec).lexically_normal().wstring();
    while (!key.empty() && (key.back() == L'\\' || key.back() == L'/')) key.pop_back();
    CharLowerBuffW(key.data(), static_cast<DWORD>(key.size()));
    uint64_t hash = 14695981039346656037ull;  // FNV-1a: a mutex name holds no backslash
    for (const wchar_t c : key) {
        hash ^= static_cast<uint16_t>(c);
        hash *= 1099511628211ull;
    }
    wchar_t name[64];
    swprintf_s(name, L"Local\\anvil-update-%016llx", static_cast<unsigned long long>(hash));
    mutex_ = CreateMutexW(nullptr, FALSE, name);
    if (mutex_ == nullptr) return;
    const DWORD wait = WaitForSingleObject(mutex_, wait_ms);
    held_ = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;  // abandoned: its owner ended, the state is on disk
}

FolderLock::~FolderLock() {
    if (held_) ReleaseMutex(mutex_);
    if (mutex_ != nullptr) CloseHandle(mutex_);
}

fs::path game_dir_of(const fs::path& anvil_dir) {
    fs::path folder = anvil_dir.lexically_normal();
    if (!folder.has_filename()) folder = folder.parent_path();  // "<game>\anvil\"
    return folder.parent_path();
}

std::vector<std::string> remove_old_versions(const fs::path& anvil_dir, std::chrono::seconds staging_age,
                                             const std::vector<std::string>& keep) {
    std::vector<std::string> log;
    const FolderLock lock(game_dir_of(anvil_dir), 0);
    if (!lock.held()) {
        log.push_back("anvil/versions: old versions stay until a later start (" + std::string(kFolderBusyReason) + ")");
        return log;
    }
    const auto cur = read_current(current_file(anvil_dir));
    if (!cur) return log;
    std::error_code ec;
    const auto now = fs::file_time_type::clock::now();
    for (fs::directory_iterator it(versions_dir(anvil_dir), ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path p = it->path();
        const std::string name = to_utf8(p.filename());
        std::error_code e;
        if (!it->is_directory(e) || is_junction(p)) continue;
        const bool staging = name.size() > 8 && name.ends_with(".staging") && valid_version_name(name.substr(0, name.size() - 8));
        if (staging) {
            const auto written = fs::last_write_time(p, e);
            if (e || now - written < staging_age) continue;
        } else if (!valid_version_name(name) || name == cur->current || name == cur->previous ||
                   name == cur->rolled_back_from) {
            continue;  // the rolled-back version stays until a newer one is installed (ADR 0026 point 7)
        } else if (std::find(keep.begin(), keep.end(), name) != keep.end()) {
            continue;  // staged, or its loader waits (update-state.toml): the next start may need it
        }
        // The core goes first: a game that runs this version has it mapped, and Windows refuses
        // to delete a mapped image (opening it for delete does not tell). Then the folder stays whole.
        const fs::path core = p / kCoreDll;
        std::error_code ce;
        if (fs::exists(core, ce)) {
            SetFileAttributesW(core.c_str(), FILE_ATTRIBUTE_NORMAL);
            if (!DeleteFileW(core.c_str())) {
                const DWORD code = GetLastError();
                log.push_back("anvil/versions/" + name + " is kept: its anvil_core.dll cannot be removed (error " +
                              std::to_string(code) + "; another game may run it)");
                continue;
            }
        }
        log.push_back(remove_tree_here(p) ? "anvil/versions/" + name + " removed (neither current nor previous)"
                                          : "anvil/versions/" + name + " could not be removed whole (error " +
                                                std::to_string(GetLastError()) + ")");
    }
    return log;
}

std::string mark_reached_menu(const fs::path& anvil_dir, std::string_view version) {
    const FolderLock lock(game_dir_of(anvil_dir), 0);
    if (!lock.held()) return std::string(kFolderBusyReason);
    const fs::path file = current_file(anvil_dir);
    std::optional<CurrentFile> cur = read_current(file);
    if (!cur || cur->current != version || (!cur->pending && cur->pending_starts == 0)) return {};
    cur->pending = false;
    cur->pending_starts = 0;
    std::string error;
    return write_current(file, *cur, error) ? std::string() : error;
}

bool current_replaceable(const fs::path& anvil_dir) {
    const fs::path file = current_file(anvil_dir);
    const DWORD attributes = GetFileAttributesW(file.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return true;  // nothing to replace: not this case
    if ((attributes & FILE_ATTRIBUTE_READONLY) != 0) return false;
    // write_current replaces the file by a rename, which needs DELETE on it ...
    const HANDLE h = CreateFileW(file.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() != ERROR_ACCESS_DENIED;
    CloseHandle(h);
    // ... and a new file next to it.
    const fs::path probe = file.parent_path() / (L".write-check-" + std::to_wstring(GetCurrentProcessId()));
    const HANDLE p = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (p == INVALID_HANDLE_VALUE) return GetLastError() != ERROR_ACCESS_DENIED;
    CloseHandle(p);
    return true;
}

}  // namespace anvil::versions
