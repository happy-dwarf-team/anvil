// Unit tests for plugins in mods (design §14, #60): the playset (dlc_load.json
// and .mod descriptors), the folder hash, trust.toml, the decisions
// (approved, update pending, pending, conflict, shadowed, invalid), approved
// copies, approval and revocation; since ADR 0016 the team's list's approvals
// (list_eligible, list_skip, approve_from_list) and list-declined.toml. Made-up playsets in the temporary folder
// and the descriptors in tests/fixtures/playset; nothing here needs, or
// touches, a real game or EU4's user folder.
#include "core/files.hpp"
#include "core/holds.hpp"
#include "core/list_approval.hpp"
#include "core/list_declined.hpp"
#include "core/log.hpp"
#include "core/mod_plugins.hpp"
#include "core/modset.hpp"
#include "core/playset.hpp"
#include "core/plugin_hash.hpp"
#include "core/start_plan.hpp"
#include "core/trust.hpp"
#include "test_support.hpp"

#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

using namespace anvil;
namespace fs = std::filesystem;

void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

std::string generic(const fs::path& path) {
    const auto u8 = path.lexically_normal().generic_u8string();
    return std::string(u8.begin(), u8.end());
}

bool make_junction(const fs::path& link, const fs::path& target) {
    const std::wstring command = L"cmd /c mklink /J \"" + link.wstring() + L"\" \"" + target.wstring() + L"\" >nul";
    return _wsystem(command.c_str()) == 0;
}

// A game folder with anvil/, a user folder with dlc_load.json and mods: local
// ones in <user>/mod/<name>, Workshop ones in <root>/workshop/content/236850/<id>.
struct Playground {
    fs::path root, anvil, user, workshop;
    std::vector<std::string> enabled;

    explicit Playground(const std::string& name) {
        root = fs::temp_directory_path() / ("anvil_workshop_tests_" + name + "_" + std::to_string(GetCurrentProcessId()));
        fs::remove_all(root);
        anvil = root / "eu4" / "anvil";
        user = root / "user";
        workshop = root / "workshop" / "content" / "236850";
        fs::create_directories(anvil / "plugins");
        fs::create_directories(user / "mod");
        save();
    }
    ~Playground() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    void save() const {
        std::string json = "{\"enabled_mods\":[";
        for (size_t i = 0; i < enabled.size(); ++i) json += (i ? ",\"" : "\"") + enabled[i] + "\"";
        write(user / "dlc_load.json", json + "],\"disabled_dlcs\":[]}");
    }

    // A mod with its descriptor; returns its folder. `workshop_id` puts it in the Workshop's folder.
    fs::path mod(const std::string& name, const std::string& workshop_id = "", bool enable = true) {
        const std::string descriptor = workshop_id.empty() ? "mod/" + name + ".mod" : "mod/ugc_" + workshop_id + ".mod";
        const fs::path folder = workshop_id.empty() ? user / "mod" / name : workshop / workshop_id;
        const std::string path = workshop_id.empty() ? "mod/" + name : generic(folder);
        write(user / descriptor, "name=\"" + name + "\"\ntags={\n\t\"Utilities\"\n}\npath=\"" + path + "\"\n" +
                                     (workshop_id.empty() ? "" : "remote_file_id=\"" + workshop_id + "\"\n"));
        write(folder / "descriptor.mod", "name=\"" + name + "\"\n");
        if (enable) {
            enabled.push_back(descriptor);
            save();
        }
        return folder;
    }

    // <mod>/anvil/<id> with plugin.toml and its entry DLL.
    static fs::path plugin(const fs::path& mod, const std::string& id, const std::string& version = "1.0.0",
                           const std::string& dll = "MZ plugin") {
        const fs::path folder = mod / "anvil" / id;
        write(folder / "plugin.toml", plugin_toml(id, "", version));
        write(folder / (id + ".dll"), dll);
        return folder;
    }

    void local_plugin(const std::string& id) const {
        write(anvil / "plugins" / id / "plugin.toml", plugin_toml(id));
        write(anvil / "plugins" / id / (id + ".dll"), "MZ local");
    }

    ModDiscovery discover(const std::set<std::string>& local_ids = {}) const {
        return discover_mod_plugins(anvil, user, local_ids);
    }
};

// What a start removes before any plugin loads: the start plan's approved
// copies that trust.toml no longer names (ADR 0014), removed as the loader does.
void prune_as_a_start(const Playground& g) {
    const PluginInventory inventory = take_inventory(g.anvil, g.user, GameImage{});
    const StartPlan plan = plan_start(inventory, read_player_choices(inventory), {});
    for (const fs::path& gone : plan.writes.remove) remove_tree(gone);
}

const ModPlugin* find(const ModDiscovery& d, const std::string& id, const std::string& mod) {
    for (const ModPlugin& p : d.plugins) {
        if (p.id == id && p.mod.name == mod) return &p;
    }
    return nullptr;
}

bool approve(const Playground& g, const std::string& id, const std::string& mod, std::string keep = {}) {
    const ModDiscovery d = g.discover();
    const ModPlugin* p = find(d, id, mod);
    if (p == nullptr) return false;
    std::string error;
    const bool ok = approve_mod_plugin(g.anvil, *p, p->hash, keep, error);
    if (!ok) std::printf("  approve: %s\n", error.c_str());
    return ok;
}

// A list (schema 1) that lists `hashes` as versions of plugin `id`; `withdrawn`
// marks some of them withdrawn, `blocked` adds blocked hashes.
trusted::List list_of(const std::string& id, const std::vector<std::string>& hashes,
                      const std::vector<std::string>& withdrawn = {}, const std::vector<std::string>& blocked = {}) {
    trusted::List list;
    trusted::ListedPlugin plugin;
    plugin.game = "eu4";
    plugin.id = id;
    plugin.repository = "https://github.com/example/" + id;
    int n = 0;
    for (const std::string& h : hashes) {
        trusted::ListedVersion v;
        v.version = "1.0." + std::to_string(n++);
        v.hash = h;
        for (const std::string& w : withdrawn) {
            if (w == h) v.withdrawn = trusted::Withdrawal{"2026-12-05", trusted::WithdrawalKind::Crash, "crashes"};
        }
        plugin.versions.push_back(v);
    }
    list.plugins.push_back(plugin);
    for (const std::string& b : blocked) list.blocked.push_back({"eu4", id, b, "", "2026-12-07", "harmful"});
    return list;
}

ListApprovalRun list_run(const Playground& g, const trusted::List& list, const std::set<std::string>& local_ids = {}) {
    const ModDiscovery d = g.discover(local_ids);
    const TrustFile trust = read_trust(g.anvil / "trust.toml");
    return approve_from_list(
        g.anvil, d.plugins, list, [&](const std::string& id) { return binding_in(trust, id); },
        [](const std::string&) { return std::string(); });
}

}  // namespace

anvil_test::Sequence main_sequence() {
    const fs::path fixtures = fs::path(ANVIL_SOURCE_DIR) / "tests" / "fixtures" / "playset";

    co_yield "dlc_load.json: enabled_mods in order; other keys skipped; broken files are errors";
    anvil_test::guarded([] {
        std::string error;
        const auto mods = parse_dlc_load(R"({"enabled_mods":["mod/ugc_1.mod","mod/a b.mod"],"disabled_dlcs":["x"]})", error);
        CHECK((mods && mods->size() == 2 && (*mods)[0] == "mod/ugc_1.mod" && (*mods)[1] == "mod/a b.mod"));
        const auto spaced = parse_dlc_load("\xEF\xBB\xBF { \"disabled_dlcs\" : [ ] , \"enabled_mods\" : [ ] }\n", error);
        CHECK((spaced && spaced->empty()));
        const auto none = parse_dlc_load("{}", error);
        CHECK((none && none->empty()));
        const auto escaped =
            parse_dlc_load("{\"enabled_mods\":[\"mod/\\" "u0141\\" "u00f3d\\" "u017a.mod\",\"mod\\/x.mod\"]}", error);
        CHECK((escaped && (*escaped)[0] == "mod/\xC5\x81\xC3\xB3" "d\xC5\xBA.mod" && (*escaped)[1] == "mod/x.mod"));
        CHECK((!parse_dlc_load("[]", error) && error == "not a JSON object"));
        CHECK((!parse_dlc_load(R"({"enabled_mods":"mod/x.mod"})", error) && error == "enabled_mods is not an array"));
        CHECK((!parse_dlc_load(R"({"enabled_mods":[1]})", error) && contains(error, "other than strings")));
        CHECK(!parse_dlc_load(R"({"enabled_mods":[]} trailing)", error));
        CHECK(!parse_dlc_load("{\"enabled_mods\":[\"\\" "ud800\"]}", error));  // a lone surrogate
    });

    co_yield "descriptors: name, path and archive; blocks and comments are skipped";
    anvil_test::guarded([&] {
        const PlaysetMod workshop = parse_mod_descriptor(read(fixtures / "mod" / "ugc_2016264376.mod"));
        CHECK((workshop.name == "A Workshop Mod" && workshop.error.empty()));
        CHECK(generic(workshop.folder) == "C:/Program Files (x86)/Steam/steamapps/workshop/content/236850/2016264376");
        const PlaysetMod local = parse_mod_descriptor(read(fixtures / "mod" / "local-mod.mod"));
        CHECK((local.name == "A Local Mod" && generic(local.folder) == "mod/local-mod"));
        const PlaysetMod zipped = parse_mod_descriptor(read(fixtures / "mod" / "ugc_1385440355.mod"));
        CHECK((zipped.folder.empty() && zipped.error.starts_with("a zipped mod")));
        CHECK(parse_mod_descriptor("name = \"x\"").error == "the descriptor has no path");
        // Keys inside blocks and nested blocks do not count; bare words are values too.
        const PlaysetMod nested = parse_mod_descriptor("tags = { path = \"no\" inner = { name = \"no\" } }\nname = yes\npath = \"C:/m\"");
        CHECK((nested.name == "yes" && generic(nested.folder) == "C:/m"));
        // A backslash before the closing quote escapes it, as in the game, which
        // then does not load the mod (anvil#545 T7): its folder never exists.
        const PlaysetMod escaped = parse_mod_descriptor("name=\"e\"\npath=\"C:\\mods\\e\\\"\nsupported_version=\"1.37.*\"\n");
        CHECK((escaped.name == "e" && generic(escaped.folder) == "C:/mods/e\"\nsupported_version="));
        CHECK(generic(parse_mod_descriptor("path=\"C:\\\\mods\\\\x\"").folder) == "C:/mods/x");
        CHECK(generic(parse_mod_descriptor("path=\"C:\\mods\\x\"").folder) == "C:/mods/x");  // other backslashes stay
    });

    co_yield "the playset: descriptors relative to the user folder; Workshop ids from the Workshop folder only";
    anvil_test::guarded([] {
        Playground g("playset");
        g.mod("local-a");
        g.mod("item", "123456");
        g.mod("disabled", "", false);
        write(g.user / "mod" / "uploaded.mod", "name=\"Uploaded\"\npath=\"mod/uploaded\"\nremote_file_id=\"999\"\n");
        g.enabled.push_back("mod/uploaded.mod");
        g.enabled.push_back("mod/missing.mod");
        g.save();
        const Playset p = read_playset(g.user);
        CHECK((p.found && p.error.empty() && p.mods.size() == 4));
        CHECK((p.mods[0].descriptor == "mod/local-a.mod" && p.mods[0].folder == (g.user / "mod" / "local-a").lexically_normal()));
        CHECK(p.mods[0].workshop_id.empty());
        CHECK((p.mods[1].name == "item" && p.mods[1].workshop_id == "123456"));
        CHECK((p.mods[2].name == "Uploaded" && p.mods[2].workshop_id.empty()));  // remote_file_id alone is no Workshop item
        CHECK((p.mods[3].name == "missing.mod" && contains(p.mods[3].error, "cannot read the descriptor")));

        // anvil.modset's folder (1.29): absolute and UTF-8, or why there is none.
        write(g.user / "mod" / "zipped.mod", "name=\"Zipped\"\narchive=\"mod/zipped.zip\"\n");
        g.enabled.push_back("mod/zipped.mod");
        g.save();
        Playset with_zip = read_playset(g.user);
        CHECK((with_zip.mods.size() == 5 && with_zip.mods[4].zipped && !with_zip.mods[0].zipped));
        Modset modset(with_zip.mods, nullptr);
        const AnvilModsetService* svc = modset.service();
        CHECK((svc->size == sizeof(AnvilModsetService) && ANVIL_MODSET_HAS(svc, folder)));
        const char* folder = "x";
        CHECK((svc->folder(0, &folder) == ANVIL_OK && folder != nullptr &&
              fs::path(std::u8string(reinterpret_cast<const char8_t*>(folder))) ==
                  (g.user / "mod" / "local-a").lexically_normal()));
        CHECK((svc->folder(3, &folder) == ANVIL_ERROR_NOT_FOUND && folder == nullptr));
        CHECK((svc->folder(4, &folder) == ANVIL_ERROR_UNSUPPORTED && folder == nullptr));
        CHECK((svc->folder(5, &folder) == ANVIL_ERROR_INVALID_ARGUMENT && svc->folder(0, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));

        write(g.user / "dlc_load.json", "{not json");
        const Playset broken = read_playset(g.user);
        CHECK((broken.found && contains(broken.error, "dlc_load.json: ") && broken.mods.empty()));
        fs::remove(g.user / "dlc_load.json");
        const Playset none = read_playset(g.user);
        CHECK((!none.found && none.error.empty() && none.mods.empty()));
    });

    co_yield "the user folder: -userdir on the game's command line";
    anvil_test::guarded([] {
        const auto named = [](std::wstring_view line) { return user_dir_argument(line).value_or(fs::path()).wstring(); };
        CHECK((named(L"eu4.exe") == L"" && named(L"\"C:\\Games\\eu4.exe\" -debug") == L""));
        CHECK(named(L"eu4.exe -userdir=C:/p/") == L"C:/p/");
        // As Node's spawn quotes an argument with a space (Etch), and the lab's bare ones.
        CHECK(named(L"\"C:\\My Games\\eu4.exe\" -continue=a.eu4 \"-userdir=C:/Jan Kowalski/p/\"") == L"C:/Jan Kowalski/p/");
        CHECK(named(L"eu4.exe -userdir=C:/Jan Kowalski/p/ -debug") == L"C:/Jan Kowalski/p/");
        // Only the path in quotes, as a player writes it in Steam's launch options.
        CHECK(named(L"eu4.exe -userdir=\"D:/EU4 -data/p/\" -debug") == L"D:/EU4 -data/p/");
        CHECK(named(L"eu4.exe -userdir=\"\" -debug") == L"");
        CHECK(named(L"eu4.exe -userdir=C:/p/ continue=a.eu4") == L"C:/p/");
        CHECK(named(L"eu4.exe -userdir=C:/p/ +x") == L"C:/p/");
        CHECK(named(L"eu4.exe -userdir= -debug") == L"");
        CHECK(named(L"eu4.exe x-userdir=C:/p/") == L"");
        // Only in the arguments: the program's own path does not count.
        CHECK(named(L"\"C:\\a -userdir=C:\\b\\eu4.exe\"") == L"");
    });

    co_yield "the user folder: a -userdir folder that does not exist yet is an empty playset (T2, #542)";
    anvil_test::guarded([] {
        Playground g("userdir_missing");
        const fs::path game = g.root / "eu4";
        // userdir.txt names a folder with a playset: a -userdir start must not read it.
        const fs::path other = g.root / "other-profile";
        write(other / "dlc_load.json", R"({"enabled_mods":["mod/a.mod"]})");
        write(game / "userdir.txt", generic(other));
        const fs::path fresh = g.root / "new-profile";
        const std::wstring line = L"eu4.exe -userdir=" + fresh.wstring() + L" -debug";
        const StartUserDir missing = start_user_dir(game, line);
        CHECK((missing.from_argument && missing.dir == fresh));
        CHECK((contains(missing.line, "does not exist yet") && contains(missing.line, "no plugins from mods")));
        const Playset empty = read_playset(missing.dir);
        CHECK((!empty.found && empty.mods.empty()));
        fs::create_directories(fresh);
        const StartUserDir there = start_user_dir(game, line);
        CHECK((there.dir == fresh && contains(there.line, "EU4's user folder from -userdir: ")));
        // Without -userdir: userdir.txt, and nothing to log.
        const StartUserDir plain = start_user_dir(game, L"eu4.exe -debug");
        CHECK((!plain.from_argument && plain.dir == fs::path(widen(generic(other))) && plain.line.empty()));
        CHECK(read_playset(plain.dir).found);
    });

    co_yield "the user folder: userdir.txt names it, otherwise Documents";
    anvil_test::guarded([] {
        Playground g("userdir");
        const fs::path game = g.root / "eu4";
        const fs::path documents = eu4_user_dir(game);
        CHECK((documents.filename() == L"Europa Universalis IV" && documents.parent_path().filename() == L"Paradox Interactive"));
        write(game / "userdir.txt", "");  // the game ships an empty one
        CHECK(eu4_user_dir(game) == documents);
        write(game / "userdir.txt", "  " + generic(g.user) + "\r\n");
        CHECK(eu4_user_dir(game) == fs::path(widen(generic(g.user))));
        // A GOG install has its own folder beside Steam's, and userdir.txt still wins.
        write(game / "goggame-2057001589.info", "{}");
        CHECK(eu4_user_dir(game) == fs::path(widen(generic(g.user))));
        write(game / "userdir.txt", "");
        CHECK(eu4_user_dir(game) == documents.parent_path() / L"Europa Universalis IV GOG");
    });

    co_yield "the folder hash: sorted path, size and file hash lines, the same on every machine";
    anvil_test::guarded([] {
        Playground g("hash");
        const fs::path folder = g.root / "h";
        write(folder / "plugin.toml", "a");
        write(folder / "Sub" / "B.dll", "bc");
        fs::create_directories(folder / "empty");
        const FolderHash h = hash_plugin_folder(folder);
        // Computed independently: SHA-256 of "plugin.toml\0" "1\0" sha("a") "\n" "sub/b.dll\0" "2\0" sha("bc") "\n".
        CHECK((h.error.empty() && h.sha256 == "b44c904cb3c2ae17fbf90e0e0f0a04d837ce3a4a9ae008bd74f50e6a2700a2c2"));
        CHECK((h.files.size() == 2 && h.files[1].relative == "sub/b.dll" && h.files[1].size == 2 && h.bytes == 3));
        CHECK(h.files[0].sha256 == "ca978112ca1bbdcafac231b39a23dc4da786eff8147c4e72b9807785afee48bb");
        CHECK(short_hash(h.sha256) == "b44c904c…");

        write(folder / "sub" / "b.dll", "bd");  // same name, other content (the folder is case-insensitive)
        CHECK(hash_plugin_folder(folder).sha256 != h.sha256);
        write(folder / "sub" / "b.dll", "bc");
        CHECK(hash_plugin_folder(folder).sha256 == h.sha256);
        fs::rename(folder / "sub" / "b.dll", folder / "sub" / "c.dll");
        CHECK(hash_plugin_folder(folder).sha256 != h.sha256);
        fs::rename(folder / "sub" / "c.dll", folder / "sub" / "b.dll");
        write(folder / "extra.txt", "");
        CHECK(hash_plugin_folder(folder).sha256 != h.sha256);
        fs::remove(folder / "extra.txt");

        fs::create_directories(g.root / "outside");
        CHECK(make_junction(folder / "link", g.root / "outside"));
        const FolderHash linked = hash_plugin_folder(folder);
        CHECK((linked.sha256.empty() && contains(linked.error, "link is a link")));
        RemoveDirectoryW((folder / "link").c_str());
        CHECK(contains(hash_plugin_folder(g.root / "none").error, "is not a folder"));
    });

    co_yield "the folder hash with locks: the files cannot be written or deleted until released";
    anvil_test::guarded([] {
        Playground g("locks");
        const fs::path folder = g.root / "h";
        write(folder / "x.dll", "MZ");
        FileLocks locks;
        const FolderHash h = hash_plugin_folder(folder, &locks);
        CHECK(h.error.empty());
        const HANDLE w = CreateFileW((folder / "x.dll").c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(w == INVALID_HANDLE_VALUE);
        if (w != INVALID_HANDLE_VALUE) CloseHandle(w);
        CHECK(!DeleteFileW((folder / "x.dll").c_str()));
        if (under_wine()) {
            wine_skip("a folder that holds a locked file cannot be renamed (Wine renames it)");
        } else {
            CHECK(!MoveFileExW(folder.c_str(), (g.root / "moved").c_str(), 0));
        }
        // Reading (as LoadLibrary does) still works.
        const HANDLE r = CreateFileW((folder / "x.dll").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(r != INVALID_HANDLE_VALUE);
        if (r != INVALID_HANDLE_VALUE) CloseHandle(r);
        locks.release();
        CHECK(DeleteFileW((folder / "x.dll").c_str()));
    });

    co_yield "trust.toml: strict schema, written by id and read back";
    anvil_test::guarded([] {
        const std::string hash(64, 'a');
        const std::string entry = "[[plugin]]\nid = \"hello\"\nversion = \"1.0.0\"\nmod = \"mod/ugc_1.mod\"\nmod_name = \"Hello\"\n"
                                  "workshop_id = \"1\"\nhash = \"" + hash + "\"\napproved = 2026-10-20T18:05:11Z\n";
        const TrustFile ok = parse_trust_text("# comment\n" + entry);
        CHECK((ok.error.empty() && ok.entries.size() == 1 && ok.find("hello") != nullptr));
        CHECK((ok.entries[0].approved == "2026-10-20T18:05:11Z" && ok.entries[0].workshop_id == "1" && ok.entries[0].line == 2));
        CHECK(parse_trust_text("").error.empty());
        CHECK(parse_trust_text("other = 1\n").error == "unknown key 'other'");
        CHECK(parse_trust_text(entry + "extra = 1\n").error == "unknown key 'extra'");
        CHECK(parse_trust_text(entry + entry).error == "plugin 'hello' is approved twice");
        CHECK(contains(parse_trust_text("[[plugin]]\nid = \"x\"\n").error, "missing key"));
        std::string upper = entry;
        upper.replace(upper.find(hash), 64, std::string(64, 'A'));
        CHECK(contains(parse_trust_text(upper).error, "64 lower-case hex digits"));
        std::string local_time = entry;
        local_time.replace(local_time.find("18:05:11Z"), 9, "18:05:11");
        CHECK(contains(parse_trust_text(local_time).error, "UTC"));
        CHECK(!parse_trust_text("[[plugin]\n").error.empty());

        TrustEntry b{"b-two", "2.0.0", "mod/b.mod", "B \"quoted\"", "", std::string(64, 'b'), "2026-10-20T00:00:00Z"};
        TrustEntry a{"a-one", "1.0.0", "mod/ugc_5.mod", "A", "5", std::string(64, 'c'), "2026-10-19T23:59:59Z"};
        const std::string text = trust_text({b, a});
        CHECK((text.starts_with("# Plugins from mods") && text.find("a-one") < text.find("b-two")));
        const TrustFile back = parse_trust_text(text);
        CHECK((back.error.empty() && back.entries.size() == 2 && back.entries[1].mod_name == "B \"quoted\""));
        CHECK((utc_now().size() == 20 && utc_now().back() == 'Z'));

        Playground g("trust");
        const fs::path file = g.anvil / "trust.toml";
        std::string error;
        CHECK((write_trust(file, {a}, error) && read_trust(file).entries.size() == 1));
        write(file, "broken = [");
        CHECK((!write_trust(file, {a}, error) && contains(error, "does not parse") && read(file) == "broken = ["));
        CHECK((!read_trust(file).error.empty() && read_trust(file).found));
        CHECK(!read_trust(g.anvil / "none.toml").found);
    });

    co_yield "decisions: pending, approved from the approved copy, an update keeps the approved copy";
    anvil_test::guarded([] {
        Playground g("decide");
        const fs::path mod = g.mod("Hello Mod", "111");
        Playground::plugin(mod, "hello", "1.0.0", "MZ v1");

        ModDiscovery d = g.discover();
        CHECK((d.warnings.empty() && d.plugins.size() == 1));
        const ModPlugin* p = find(d, "hello", "Hello Mod");
        CHECK((p != nullptr && p->state == ModPluginState::Pending && !p->loads() && contains(p->reason, "waiting for approval")));
        CHECK((p->mod.workshop_id == "111" && p->manifest && p->hash.size() == 64 && p->problem.empty()));

        CHECK(approve(g, "hello", "Hello Mod"));
        const TrustFile trust = read_trust(g.anvil / "trust.toml");
        CHECK((trust.entries.size() == 1 && trust.entries[0].mod == "mod/ugc_111.mod" && trust.entries[0].workshop_id == "111"));
        CHECK((trust.entries[0].mod_name == "Hello Mod" && trust.entries[0].version == "1.0.0" && trust.entries[0].hash == p->hash));
        const fs::path copy = approved_copy(g.anvil, "hello", p->hash);
        CHECK((read(copy / "hello.dll") == "MZ v1" && hash_plugin_folder(copy).sha256 == p->hash));

        d = g.discover();
        p = find(d, "hello", "Hello Mod");
        CHECK((p->state == ModPluginState::Approved && p->loads() && p->load_folder == copy && !p->copy_missing && p->bound));
        CHECK((contains(p->reason, "approved on ") && state_name(p->state) == std::string("approved")));

        // Steam updates the mod: the new hash waits, the approved copy loads.
        const std::string approved_hash = p->hash;
        Playground::plugin(mod, "hello", "1.1.0", "MZ v2");
        d = g.discover();
        p = find(d, "hello", "Hello Mod");
        CHECK((p->state == ModPluginState::UpdatePending && p->loads() && p->load_folder == copy));
        CHECK((contains(p->reason, "version 1.1.0") && contains(p->reason, "the approved 1.0.0 loads until then")));

        // Approving the update while the old copy runs keeps that copy (in use) and adds the new one.
        CHECK(approve(g, "hello", "Hello Mod", approved_hash));
        d = g.discover();
        p = find(d, "hello", "Hello Mod");
        CHECK((p->state == ModPluginState::Approved && p->hash != approved_hash && fs::exists(copy)));
        // The next start prunes the copies trust.toml no longer names.
        prune_as_a_start(g);
        CHECK((!fs::exists(copy) && fs::exists(approved_copy(g.anvil, "hello", p->hash))));

        // An update whose approved copy is gone just waits.
        Playground::plugin(mod, "hello", "1.2.0", "MZ v3");
        remove_tree(approved_copy(g.anvil, "hello", p->hash));
        d = g.discover();
        p = find(d, "hello", "Hello Mod");
        CHECK((p->state == ModPluginState::Pending && contains(p->reason, "approved copy is missing")));
    });

    co_yield "decisions: a missing copy of an approved hash is made; a damaged one is replaced on approval";
    anvil_test::guarded([] {
        Playground g("copy");
        const fs::path mod = g.mod("local-mod");
        Playground::plugin(mod, "tool");
        CHECK(approve(g, "tool", "local-mod"));
        ModDiscovery d = g.discover();
        const ModPlugin* p = find(d, "tool", "local-mod");
        CHECK((p->mod.workshop_id.empty() && read_trust(g.anvil / "trust.toml").entries[0].workshop_id.empty()));
        remove_tree(p->load_folder);
        d = g.discover();
        p = find(d, "tool", "local-mod");
        CHECK((p->state == ModPluginState::Approved && p->copy_missing));
        std::string error;
        CHECK((copy_approved(g.anvil, p->id, p->folder, p->approval->hash, error) &&
              hash_plugin_folder(p->load_folder).sha256 == p->hash));

        write(p->load_folder / "tool.dll", "tampered");
        CHECK(hash_plugin_folder(p->load_folder).sha256 != p->hash);
        CHECK(approve(g, "tool", "local-mod"));
        CHECK(read(p->load_folder / "tool.dll") == "MZ plugin");

        // The mod's files changed after they were shown: no approval.
        Playground::plugin(mod, "tool", "1.0.1");
        CHECK((!approve_mod_plugin(g.anvil, *p, p->hash, "", error) && contains(error, "files changed")));
    });

    co_yield "decisions: two mods with one id load neither, until the player approves one";
    anvil_test::guarded([] {
        Playground g("conflict");
        const fs::path a = g.mod("Mod A", "1");
        const fs::path b = g.mod("Mod B");
        Playground::plugin(a, "shared", "1.0.0", "MZ a");
        Playground::plugin(b, "shared", "1.0.0", "MZ b");
        ModDiscovery d = g.discover();
        const ModPlugin* pa = find(d, "shared", "Mod A");
        const ModPlugin* pb = find(d, "shared", "Mod B");
        CHECK((pa->state == ModPluginState::Conflict && pb->state == ModPluginState::Conflict));
        CHECK((contains(pa->reason, "2 enabled mods have a plugin 'shared' ('Mod A', 'Mod B')") && contains(pa->reason, "none loads")));
        CHECK((pa->others == std::vector<std::string>{"Mod B"} && pb->others == std::vector<std::string>{"Mod A"}));

        CHECK(approve(g, "shared", "Mod B"));
        d = g.discover();
        pa = find(d, "shared", "Mod A");
        pb = find(d, "shared", "Mod B");
        CHECK((pb->state == ModPluginState::Approved && pa->state == ModPluginState::Conflict));
        CHECK(contains(pa->reason, "mod 'Mod B' has this plugin too and is approved for it"));

        // Approving the other one moves the binding.
        CHECK(approve(g, "shared", "Mod A"));
        d = g.discover();
        CHECK(find(d, "shared", "Mod A")->state == ModPluginState::Approved);
        CHECK(find(d, "shared", "Mod B")->state == ModPluginState::Conflict);
        CHECK(read_trust(g.anvil / "trust.toml").entries.size() == 1);

        // Mod A disabled: its plugin is gone, and B's id is bound to another mod.
        g.enabled = {"mod/Mod B.mod"};
        g.save();
        d = g.discover();
        CHECK((d.plugins.size() == 1 && d.plugins[0].state == ModPluginState::Pending));
        CHECK(contains(d.plugins[0].reason, "approved for another mod ('Mod A')"));
    });

    co_yield "decisions: a local plugin shadows every mod with its id; bad folders are invalid";
    anvil_test::guarded([] {
        Playground g("shadow");
        const fs::path a = g.mod("Mod A", "7");
        Playground::plugin(a, "anvil-overlay");
        Playground::plugin(a, "Bad_Name");
        Playground::plugin(a, "renamed");
        write(a / "anvil" / "renamed" / "plugin.toml", plugin_toml("other-id"));
        write(a / "anvil" / "broken" / "plugin.toml", "id = ");
        Playground::plugin(a, "no-entry");
        fs::remove(a / "anvil" / "no-entry" / "no-entry.dll");
        write(a / "anvil" / "README.txt", "not a plugin");
        const ModDiscovery d = g.discover({"anvil-overlay"});
        CHECK(d.plugins.size() == 5);
        CHECK(find(d, "anvil-overlay", "Mod A")->state == ModPluginState::Shadowed);
        CHECK(contains(find(d, "anvil-overlay", "Mod A")->reason, "local plugin"));
        CHECK(find(d, "Bad_Name", "Mod A")->state == ModPluginState::Invalid);
        CHECK(contains(find(d, "renamed", "Mod A")->reason, "plugin.toml has id 'other-id'"));
        CHECK((find(d, "broken", "Mod A")->state == ModPluginState::Invalid && contains(find(d, "broken", "Mod A")->reason, "plugin.toml: ")));
        CHECK(contains(find(d, "no-entry", "Mod A")->reason, "entry no-entry.dll not found"));
        std::string error;
        CHECK(!approve_mod_plugin(g.anvil, *find(d, "broken", "Mod A"), find(d, "broken", "Mod A")->hash, "", error));
        CHECK(contains(error, "cannot be approved"));
    });

    co_yield "decisions: a mod cannot supply 'anvil' or a standard plugin's id, also without the local copy";
    anvil_test::guarded([] {
        Playground g("withheld");
        const fs::path a = g.mod("Mod A", "7");
        Playground::plugin(a, "anvil-game");
        Playground::plugin(a, "anvil");
        ModDiscovery d = g.discover();  // no local plugins: anvil-game was removed from anvil/plugins
        CHECK(d.plugins.size() == 2);
        const ModPlugin* game = find(d, "anvil-game", "Mod A");
        const ModPlugin* core = find(d, "anvil", "Mod A");
        CHECK((game != nullptr && game->state == ModPluginState::Invalid &&
              contains(game->reason, "one of Anvil's standard plugins")));
        CHECK((core != nullptr && core->state == ModPluginState::Invalid && contains(core->reason, "reserved")));
        CHECK((!approve(g, "anvil-game", "Mod A") && !approve(g, "anvil", "Mod A")));
        // An approval written by hand does not make it loadable.
        if (game != nullptr) {
            write(g.anvil / "trust.toml", "[[plugin]]\nid = \"anvil-game\"\nversion = \"1.0.0\"\nmod = \"" +
                                              game->mod.descriptor + "\"\nmod_name = \"Mod A\"\nworkshop_id = \"7\"\nhash = \"" +
                                              game->hash + "\"\napproved = 2026-12-03T00:00:00Z\n");
        }
        d = g.discover();
        CHECK((d.warnings.empty() && find(d, "anvil-game", "Mod A")->state == ModPluginState::Invalid &&
              find(d, "anvil-game", "Mod A")->load_folder.empty()));
        // With the local copy there, the mod's is shadowed, as before.
        d = g.discover({"anvil-game"});
        CHECK(find(d, "anvil-game", "Mod A")->state == ModPluginState::Shadowed);
    });

    co_yield "decisions: a broken update keeps the approved copy; a broken trust.toml approves nothing";
    anvil_test::guarded([] {
        Playground g("broken-update");
        const fs::path mod = g.mod("M");
        Playground::plugin(mod, "p");
        CHECK(approve(g, "p", "M"));
        write(mod / "anvil" / "p" / "plugin.toml", "id = ");
        ModDiscovery d = g.discover();
        CHECK((d.plugins[0].state == ModPluginState::UpdatePending && contains(d.plugins[0].reason, "cannot be approved")));

        const std::string trust = read(g.anvil / "trust.toml");
        write(g.anvil / "trust.toml", trust + "oops");
        d = g.discover();
        CHECK((d.warnings.size() == 1 && contains(d.warnings[0], "trust.toml does not parse")));
        CHECK(d.plugins[0].state == ModPluginState::Invalid);
        const fs::path copies = g.anvil / "data" / "anvil" / "approved" / "p";
        prune_as_a_start(g);  // nothing goes while the file is broken
        CHECK(!fs::is_empty(copies));
        std::string error;
        CHECK((!revoke_mod_plugin(g.anvil, "p", "", error) && contains(error, "does not parse")));
        write(g.anvil / "trust.toml", trust);
    });

    co_yield "revoking: the approval and its copies go, except the copy in use";
    anvil_test::guarded([] {
        Playground g("revoke");
        const fs::path mod = g.mod("M");
        Playground::plugin(mod, "p");
        Playground::plugin(mod, "q");
        CHECK((approve(g, "p", "M") && approve(g, "q", "M")));
        ModDiscovery d = g.discover();
        const std::string hash_p = find(d, "p", "M")->hash;
        std::string error;
        CHECK(revoke_mod_plugin(g.anvil, "p", hash_p, error));
        CHECK((read_trust(g.anvil / "trust.toml").find("p") == nullptr && read_trust(g.anvil / "trust.toml").find("q") != nullptr));
        CHECK(fs::exists(approved_copy(g.anvil, "p", hash_p)));
        d = g.discover();
        CHECK((find(d, "p", "M")->state == ModPluginState::Pending && find(d, "q", "M")->state == ModPluginState::Approved));
        prune_as_a_start(g);
        CHECK(!fs::exists(g.anvil / "data" / "anvil" / "approved" / "p"));
        CHECK(fs::exists(approved_copy(g.anvil, "q", find(d, "q", "M")->hash)));
        CHECK(revoke_mod_plugin(g.anvil, "never-approved", "", error));
        CHECK((revoke_mod_plugin(g.anvil, "q", "", error) && !fs::exists(g.anvil / "data" / "anvil" / "approved" / "q")));
    });

    co_yield "mods that cannot be read are warnings; zipped mods are not";
    anvil_test::guarded([] {
        Playground g("warnings");
        g.enabled = {"mod/missing.mod", "mod/zipped.mod"};
        write(g.user / "mod" / "zipped.mod", "name=\"Z\"\narchive=\"z.zip\"\n");
        g.save();
        ModDiscovery d = g.discover();
        CHECK((d.warnings.size() == 1 && contains(d.warnings[0], "mod mod/missing.mod: cannot read the descriptor")));
        write(g.user / "dlc_load.json", "{");
        d = g.discover();
        CHECK((d.warnings.size() == 1 && contains(d.warnings[0], "no plugins from mods are loaded")));
    });

    co_yield "the team's list: approves a listed pending plugin with by = \"list\", nothing else";
    anvil_test::guarded([] {
        Playground g("list_approves");
        const fs::path mod = g.mod("M", "111");
        Playground::plugin(mod, "listed");
        Playground::plugin(mod, "other", "1.0.0", "MZ other");
        ModDiscovery d = g.discover();
        const std::string hash = find(d, "listed", "M")->hash;
        const ListApprovalRun run = list_run(g, list_of("listed", {hash}));
        CHECK((run.error.empty() && run.failed.empty() && run.approved.size() == 1));
        CHECK((run.approved[0].id == "listed" && run.approved[0].version == "1.0.0" && run.approved[0].mod_name == "M"));
        CHECK(contains(list_approval_line(run.approved[0]), "the team's list approved listed 1.0.0 from mod 'M'"));
        const TrustFile trust = read_trust(g.anvil / "trust.toml");
        CHECK((trust.find("listed") != nullptr && trust.find("listed")->by == "list" && trust.find("other") == nullptr));
        // trust.toml is one that Anvil 1.28 reads; list-approved.txt says who approved.
        CHECK(!contains(read(g.anvil / "trust.toml"), "by ="));
        const fs::path by_list = list_approved_file(g.anvil / "trust.toml");
        CHECK((by_list == g.anvil / "data" / "anvil" / "list-approved.txt"));
        CHECK(read(by_list) == "listed " + hash + " " + trust.find("listed")->approved + "\n");
        // Damaged or gone: the plugin stays approved, as the player's.
        const std::string kept = read(by_list);
        write(by_list, "listed\n");
        CHECK(read_trust(g.anvil / "trust.toml").find("listed")->by.empty());
        fs::remove(by_list);
        CHECK(read_trust(g.anvil / "trust.toml").find("listed")->by.empty());
        write(by_list, kept);
        CHECK(fs::exists(approved_copy(g.anvil, "listed", hash)));
        d = g.discover();
        CHECK(find(d, "listed", "M")->state == ModPluginState::Approved);
        // Again: already approved, nothing to do.
        CHECK(list_run(g, list_of("listed", {hash})).approved.empty());
    });

    co_yield "the team's list: an update in the bound mod, also over the player's approval";
    anvil_test::guarded([] {
        Playground g("list_update");
        const fs::path mod = g.mod("M");
        Playground::plugin(mod, "p", "1.0.0", "MZ one");
        CHECK(approve(g, "p", "M"));
        CHECK(read_trust(g.anvil / "trust.toml").find("p")->by.empty());
        Playground::plugin(mod, "p", "1.1.0", "MZ two");
        ModDiscovery d = g.discover();
        CHECK(find(d, "p", "M")->state == ModPluginState::UpdatePending);
        const ListApprovalRun run = list_run(g, list_of("p", {find(d, "p", "M")->hash}));
        CHECK((run.approved.size() == 1 && run.approved[0].version == "1.1.0"));
        CHECK(read_trust(g.anvil / "trust.toml").find("p")->by == "list");
        // The player's approval of a later version records the player.
        Playground::plugin(mod, "p", "1.2.0", "MZ three");
        CHECK((approve(g, "p", "M") && read_trust(g.anvil / "trust.toml").find("p")->by.empty()));
        CHECK(read(list_approved_file(g.anvil / "trust.toml")).empty());
    });

    co_yield "the team's list: never withdrawn, blocked, unlisted, shadowed, conflicting, invalid or rebound";
    anvil_test::guarded([] {
        Playground g("list_skips");
        const fs::path a = g.mod("A");
        const fs::path b = g.mod("B");
        const std::string w = hash_plugin_folder(Playground::plugin(a, "withdrawn", "1.0.0", "MZ w")).sha256;
        const std::string x = hash_plugin_folder(Playground::plugin(a, "harmful", "1.0.0", "MZ x")).sha256;
        Playground::plugin(a, "unlisted", "1.0.0", "MZ u");
        const std::string s = hash_plugin_folder(Playground::plugin(a, "shadow", "1.0.0", "MZ s")).sha256;
        const std::string c1 = hash_plugin_folder(Playground::plugin(a, "twice", "1.0.0", "MZ c1")).sha256;
        const std::string c2 = hash_plugin_folder(Playground::plugin(b, "twice", "1.0.0", "MZ c2")).sha256;
        write(a / "anvil" / "broken" / "plugin.toml", "id = ");
        const std::string i = hash_plugin_folder(a / "anvil" / "broken").sha256;
        g.local_plugin("shadow");
        trusted::List list = list_of("withdrawn", {w}, {w});
        list.blocked.push_back({"eu4", "harmful", x, "", "2026-12-07", "harmful"});
        for (const std::string& h : {s, c1, c2, i}) list.plugins[0].versions.push_back({"9.9." + h.substr(0, 2), h});
        const ModDiscovery d = g.discover({"shadow"});
        const ListDeclinedFile none;
        const auto skip = [&](const std::string& id, const std::string& mod) {
            return list_skip(*find(d, id, mod), std::nullopt, list, none);
        };
        CHECK(skip("withdrawn", "A") == ListSkip::Withdrawn);
        CHECK(skip("harmful", "A") == ListSkip::Blocked);
        CHECK(skip("unlisted", "A") == ListSkip::NotListed);
        CHECK(skip("shadow", "A") == ListSkip::NotEligible);
        CHECK((skip("twice", "A") == ListSkip::NotEligible && skip("twice", "B") == ListSkip::NotEligible));
        CHECK(skip("broken", "A") == ListSkip::NotEligible);
        CHECK((list_run(g, list, {"shadow"}).approved.empty() && !fs::exists(g.anvil / "trust.toml")));
        // An id the player bound to another mod is never rebound.
        Playground h("list_rebind");
        const fs::path m1 = h.mod("M1");
        const fs::path m2 = h.mod("M2", "", false);
        Playground::plugin(m1, "p", "1.0.0", "MZ m1");
        CHECK(approve(h, "p", "M1"));
        const std::string other = hash_plugin_folder(Playground::plugin(m2, "p", "1.0.0", "MZ m2")).sha256;
        h.enabled = {"mod/M2.mod"};
        h.save();
        const ModDiscovery e = h.discover();
        const ModPlugin* p = find(e, "p", "M2");
        CHECK((p != nullptr && p->state == ModPluginState::Pending));
        const TrustFile trust = read_trust(h.anvil / "trust.toml");
        CHECK(list_skip(*p, binding_in(trust, "p"), list_of("p", {other}), none) == ListSkip::BoundElsewhere);
        CHECK(list_run(h, list_of("p", {other})).approved.empty());
        CHECK(skip_name(ListSkip::BoundElsewhere) == std::string("bound-elsewhere"));
    });

    co_yield "list-declined.toml: a revocation by the player keeps the list away from that mod until a hand approval";
    anvil_test::guarded([] {
        Playground g("list_declined");
        const fs::path mod = g.mod("M", "222");
        const std::string hash = hash_plugin_folder(Playground::plugin(mod, "p")).sha256;
        const trusted::List list = list_of("p", {hash});
        CHECK(list_run(g, list).approved.size() == 1);
        std::string error;
        // From a withdrawal warning: nothing recorded, the list may approve again.
        CHECK(revoke_mod_plugin(g.anvil, "p", "", error));
        CHECK(!fs::exists(list_declined_path(g.anvil)));
        CHECK(list_run(g, list).approved.size() == 1);
        // By the player: recorded, and the list leaves it.
        CHECK(revoke_mod_plugin(g.anvil, "p", "", error, "mod/ugc_222.mod"));
        CHECK(read_list_declined(g.anvil).holds("p", "mod/ugc_222.mod"));
        ModDiscovery d = g.discover();
        CHECK(list_skip(*find(d, "p", "M"), std::nullopt, list, read_list_declined(g.anvil)) == ListSkip::Declined);
        CHECK(list_run(g, list).approved.empty());
        // The player's approval removes the record; the list may act again later.
        CHECK(approve(g, "p", "M"));
        CHECK(!read_list_declined(g.anvil).holds("p", "mod/ugc_222.mod"));
        CHECK(read_trust(g.anvil / "trust.toml").find("p")->by.empty());
        // A file that does not parse: the list approves nothing; a hand approval still works.
        CHECK(revoke_mod_plugin(g.anvil, "p", "", error));
        write(list_declined_path(g.anvil), "[[plugin]]\nid = 3\n");
        const ListApprovalRun broken = list_run(g, list);
        CHECK((broken.approved.empty() && contains(broken.error, "list-declined.toml does not parse")));
        CHECK((!revoke_mod_plugin(g.anvil, "p", "", error, "mod/ugc_222.mod") && contains(error, "does not parse")));
        CHECK(approve(g, "p", "M"));
        CHECK(read(list_declined_path(g.anvil)) == "[[plugin]]\nid = 3\n");  // left alone
    });

    co_yield "list-declined.toml: its format";
    anvil_test::guarded([] {
        const ListDeclinedFile empty = parse_list_declined("");
        CHECK((empty.error.empty() && empty.entries.empty()));
        const ListDeclinedFile two = parse_list_declined(list_declined_text({{"b", "mod/x.mod"}, {"a", "mod/ugc_1.mod"}}));
        CHECK((two.error.empty() && two.entries.size() == 2 && two.entries[0].id == "a" && two.holds("b", "mod/x.mod")));
        CHECK(!two.holds("b", "mod/ugc_1.mod"));
        CHECK(contains(parse_list_declined("[[plugin]]\nid = \"a\"\n").error, "missing key 'mod'"));
        CHECK(contains(parse_list_declined("[[plugin]]\nid = \"A_\"\nmod = \"m\"\n").error, "not a plugin id"));
        CHECK(contains(parse_list_declined("[[plugin]]\nid = \"a\"\nmod = \"m\"\nwhy = \"x\"\n").error, "unknown key"));
        CHECK(contains(parse_list_declined("plugin = 1\n").error, "array of [[plugin]]"));
        CHECK(!parse_list_declined("[[plugin").error.empty());
    });

    // ADR 0016 A2 and A5: what a copy that may hold writes into trust.toml's [[held]].
    co_yield "holds: a harmful mark holds an approved hash or a local plugin; a cleared one lifts; an unused one goes";
    anvil_test::guarded([] {
        const std::string bad(64, 'b'), worse(64, 'w'), fine(64, 'f'), gone(64, '0'), cleared(64, 'c'), other(64, 'e');
        trusted::List list;
        list.blocked.push_back({"eu4", "free-ducats", bad, "", "2026-12-05", "sends the save to a server", std::nullopt});
        list.blocked.push_back({"eu4", "spy", worse, "", "2026-12-06", "", std::nullopt});
        list.cleared_blocks.push_back(
            {"eu4", "mistaken", cleared, "", "2026-12-01", "flagged by mistake", trusted::Cleared{"2026-12-09", "a false report"}});
        const HoldMarks marks = marks_of(list);
        const std::string since = "2026-12-03T20:00:00Z";
        const std::vector<Hold> holds = {Hold{"mistaken", cleared, since, "blocked", "2026-12-04T10:00:00Z"},
                                         Hold{"left", gone, since, "blocked", ""},
                                         Hold{"kept-elsewhere", other, since, "withdrawn", ""},
                                         Hold{"unhashed", std::string(64, '9'), since, "blocked", ""}};
        // A folder whose plugin.toml does not parse goes by its name, which is no id here: no hold for it.
        const std::vector<HoldablePlugin> holding = {{"Free-Ducats", "", bad, ""},
                                                     {"free-ducats", "1.0.2", bad, "Free Ducats"},
                                                     {"spy", "", worse, ""},
                                                     {"mistaken", "0.9.0", cleared, "M"},
                                                     {"hello", "1.0.0", fine, "Hello"},
                                                     {"unhashed", "", "", ""}};
        const HoldsPlan plan = plan_holds(holds, holding, {other}, marks, "2026-12-07T18:05:11Z");
        CHECK((plan.changed() && plan.added.size() == 2 && plan.lifted.size() == 1 && plan.dropped.size() == 1));
        CHECK((plan.added[0].hold.id == "free-ducats" && plan.added[0].hold.why == "blocked" &&
              plan.added[0].hold.since == "2026-12-07T18:05:11Z" && plan.added[0].hold.holds()));
        CHECK((plan.lifted[0].hold.id == "mistaken" && plan.lifted[0].cleared->reason == "a false report"));
        CHECK(plan.dropped[0].id == "left");
        // Kept: another approval's hash, and a hold whose local plugin could not be hashed.
        CHECK(plan.holds.size() == 4);
        CHECK(hold_added_line(plan.added[0]) ==
              "team's list: free-ducats 1.0.2 from mod 'Free Ducats' is held from the next start: the Anvil team's list "
              "marks this version as harmful (blocked on 2026-12-05: sends the save to a server)");
        CHECK(hold_added_line(plan.added[1]) ==
              "team's list: spy is held from the next start: the Anvil team's list marks this version as harmful (blocked on 2026-12-06)");
        CHECK(hold_lifted_line(plan.lifted[0]) ==
              "team's list: the Anvil team took back its mark on mistaken 0.9.0 from mod 'M' on 2026-12-09 (a false report); "
              "its hold is lifted (the player had overruled it), so from the next start it loads as it did before the mark");
        CHECK(contains(hold_dropped_line(plan.dropped[0]), "the hold of left (000000000000...) goes: no approval"));

        // Again with what it wrote: nothing changes, and a hold keeps its date and the player's overrule.
        std::vector<Hold> again = plan.holds;
        for (Hold& h : again) {
            if (h.id == "free-ducats") h.overruled = "2026-12-08T09:12:40Z";
        }
        const HoldsPlan second = plan_holds(again, holding, {other}, marks, "2026-12-08T10:00:00Z");
        CHECK((!second.changed() && second.holds.size() == again.size()));
        // A copy that marks nothing (an older built-in one) lifts nothing it does not clear.
        const HoldsPlan quiet = plan_holds(again, holding, {other}, HoldMarks{}, "2026-12-08T10:00:00Z");
        CHECK(!quiet.changed());
    });

    co_yield "holds: trust.toml gets them with its approvals untouched; Load it anyway and Stop loading it";
    anvil_test::guarded([] {
        Playground g("holds");
        const fs::path file = g.anvil / "trust.toml";
        const std::string bad(64, 'b');
        TrustEntry approved{"free-ducats", "1.0.2", "mod/ugc_7.mod", "Free Ducats", "7", bad, "2026-12-01T10:00:00Z"};
        std::string error;
        CHECK(write_trust(file, {approved}, error));
        trusted::List list;
        list.blocked.push_back({"eu4", "free-ducats", bad, "", "2026-12-05", "steals", std::nullopt});
        HoldsPlan plan;
        CHECK(update_holds(file, {{"free-ducats", "1.0.2", bad, "Free Ducats"}}, marks_of(list), plan, error));
        TrustFile back = read_trust(file);
        CHECK((plan.added.size() == 1 && back.error.empty() && back.entries.size() == 1 && back.holds.size() == 1));
        CHECK((back.hold(bad) != nullptr && back.hold(bad)->holds() && back.hold(bad)->why == "blocked"));
        const std::string written = read(file);
        CHECK(update_holds(file, {{"free-ducats", "1.0.2", bad, "Free Ducats"}}, marks_of(list), plan, error));
        CHECK((!plan.changed() && read(file) == written));  // nothing to write

        CHECK(set_overruled(file, {"free-ducats", bad, "blocked", true}, error));
        back = read_trust(file);
        CHECK((!back.hold(bad)->holds() && back.hold(bad)->overruled.size() == 20 && back.entries.size() == 1));
        CHECK((set_overruled(file, {"free-ducats", bad, "blocked", false}, error) && read_trust(file).hold(bad)->holds()));
        // An approval by hand of a harmful hash that waits writes the hold overruled.
        const std::string other(64, 'd');
        CHECK(set_overruled(file, {"other", other, "withdrawn", true}, error));
        back = read_trust(file);
        CHECK((back.holds.size() == 2 && back.hold(other)->why == "withdrawn" && !back.hold(other)->holds()));
        CHECK((set_overruled(file, {"none", std::string(64, 'e'), "blocked", false}, error) && read_trust(file).holds.size() == 2));

        // A file that does not parse is never written.
        write(file, "broken = [");
        CHECK(!update_holds(file, {{"free-ducats", "1.0.2", bad, ""}}, marks_of(list), plan, error));
        CHECK((contains(error, "does not parse") && read(file) == "broken = ["));
        CHECK((!set_overruled(file, {"free-ducats", bad, "blocked", true}, error) && read(file) == "broken = ["));
    });
    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(),
    "dlc_load.json: enabled_mods in order; other keys skipped; broken files are errors",
    "descriptors: name, path and archive; blocks and comments are skipped",
    "the playset: descriptors relative to the user folder; Workshop ids from the Workshop folder only",
    "the user folder: -userdir on the game's command line",
    "the user folder: a -userdir folder that does not exist yet is an empty playset (T2, #542)",
    "the user folder: userdir.txt names it, otherwise Documents",
    "the folder hash: sorted path, size and file hash lines, the same on every machine",
    "the folder hash with locks: the files cannot be written or deleted until released",
    "trust.toml: strict schema, written by id and read back",
    "decisions: pending, approved from the approved copy, an update keeps the approved copy",
    "decisions: a missing copy of an approved hash is made; a damaged one is replaced on approval",
    "decisions: two mods with one id load neither, until the player approves one",
    "decisions: a local plugin shadows every mod with its id; bad folders are invalid",
    "decisions: a mod cannot supply 'anvil' or a standard plugin's id, also without the local copy",
    "decisions: a broken update keeps the approved copy; a broken trust.toml approves nothing",
    "revoking: the approval and its copies go, except the copy in use",
    "mods that cannot be read are warnings; zipped mods are not",
    "the team's list: approves a listed pending plugin with by = \"list\", nothing else",
    "the team's list: an update in the bound mod, also over the player's approval",
    "the team's list: never withdrawn, blocked, unlisted, shadowed, conflicting, invalid or rebound",
    "list-declined.toml: a revocation by the player keeps the list away from that mod until a hand approval",
    "list-declined.toml: its format",
    "holds: a harmful mark holds an approved hash or a local plugin; a cleared one lifts; an unused one goes",
    "holds: trust.toml gets them with its approvals untouched; Load it anyway and Stop loading it");
TEST_CASE("dlc_load.json: enabled_mods in order; other keys skipped; broken files are errors", "[workshop_tests]") { main_steps.step("dlc_load.json: enabled_mods in order; other keys skipped; broken files are errors"); }
TEST_CASE("descriptors: name, path and archive; blocks and comments are skipped", "[workshop_tests]") { main_steps.step("descriptors: name, path and archive; blocks and comments are skipped"); }
TEST_CASE("the playset: descriptors relative to the user folder; Workshop ids from the Workshop folder only", "[workshop_tests]") { main_steps.step("the playset: descriptors relative to the user folder; Workshop ids from the Workshop folder only"); }
TEST_CASE("the user folder: -userdir on the game's command line", "[workshop_tests]") { main_steps.step("the user folder: -userdir on the game's command line"); }
TEST_CASE("the user folder: a -userdir folder that does not exist yet is an empty playset (T2, #542)", "[workshop_tests]") { main_steps.step("the user folder: a -userdir folder that does not exist yet is an empty playset (T2, #542)"); }
TEST_CASE("the user folder: userdir.txt names it, otherwise Documents", "[workshop_tests]") { main_steps.step("the user folder: userdir.txt names it, otherwise Documents"); }
TEST_CASE("the folder hash: sorted path, size and file hash lines, the same on every machine", "[workshop_tests]") { main_steps.step("the folder hash: sorted path, size and file hash lines, the same on every machine"); }
TEST_CASE("the folder hash with locks: the files cannot be written or deleted until released", "[workshop_tests]") { main_steps.step("the folder hash with locks: the files cannot be written or deleted until released"); }
TEST_CASE("trust.toml: strict schema, written by id and read back", "[workshop_tests]") { main_steps.step("trust.toml: strict schema, written by id and read back"); }
TEST_CASE("decisions: pending, approved from the approved copy, an update keeps the approved copy", "[workshop_tests]") { main_steps.step("decisions: pending, approved from the approved copy, an update keeps the approved copy"); }
TEST_CASE("decisions: a missing copy of an approved hash is made; a damaged one is replaced on approval", "[workshop_tests]") { main_steps.step("decisions: a missing copy of an approved hash is made; a damaged one is replaced on approval"); }
TEST_CASE("decisions: two mods with one id load neither, until the player approves one", "[workshop_tests]") { main_steps.step("decisions: two mods with one id load neither, until the player approves one"); }
TEST_CASE("decisions: a local plugin shadows every mod with its id; bad folders are invalid", "[workshop_tests]") { main_steps.step("decisions: a local plugin shadows every mod with its id; bad folders are invalid"); }
TEST_CASE("decisions: a mod cannot supply 'anvil' or a standard plugin's id, also without the local copy", "[workshop_tests]") { main_steps.step("decisions: a mod cannot supply 'anvil' or a standard plugin's id, also without the local copy"); }
TEST_CASE("decisions: a broken update keeps the approved copy; a broken trust.toml approves nothing", "[workshop_tests]") { main_steps.step("decisions: a broken update keeps the approved copy; a broken trust.toml approves nothing"); }
TEST_CASE("revoking: the approval and its copies go, except the copy in use", "[workshop_tests]") { main_steps.step("revoking: the approval and its copies go, except the copy in use"); }
TEST_CASE("mods that cannot be read are warnings; zipped mods are not", "[workshop_tests]") { main_steps.step("mods that cannot be read are warnings; zipped mods are not"); }
TEST_CASE("the team's list: approves a listed pending plugin with by = \"list\", nothing else", "[workshop_tests]") { main_steps.step("the team's list: approves a listed pending plugin with by = \"list\", nothing else"); }
TEST_CASE("the team's list: an update in the bound mod, also over the player's approval", "[workshop_tests]") { main_steps.step("the team's list: an update in the bound mod, also over the player's approval"); }
TEST_CASE("the team's list: never withdrawn, blocked, unlisted, shadowed, conflicting, invalid or rebound", "[workshop_tests]") { main_steps.step("the team's list: never withdrawn, blocked, unlisted, shadowed, conflicting, invalid or rebound"); }
TEST_CASE("list-declined.toml: a revocation by the player keeps the list away from that mod until a hand approval", "[workshop_tests]") { main_steps.step("list-declined.toml: a revocation by the player keeps the list away from that mod until a hand approval"); }
TEST_CASE("list-declined.toml: its format", "[workshop_tests]") { main_steps.step("list-declined.toml: its format"); }
TEST_CASE("holds: a harmful mark holds an approved hash or a local plugin; a cleared one lifts; an unused one goes", "[workshop_tests]") { main_steps.step("holds: a harmful mark holds an approved hash or a local plugin; a cleared one lifts; an unused one goes"); }
TEST_CASE("holds: trust.toml gets them with its approvals untouched; Load it anyway and Stop loading it", "[workshop_tests]") { main_steps.step("holds: trust.toml gets them with its approvals untouched; Load it anyway and Stop loading it"); }

