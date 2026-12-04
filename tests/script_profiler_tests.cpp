// anvil-script-profiler (plugins/anvil-script-profiler): its tables, owners,
// reports and texts on their own, and the plugin end to end. The DLL loads
// through the host table against a synthetic image with the symbols of
// symbols.toml laid out at their Steam RVAs (tests/synthetic_symbols.hpp; the
// three evaluators jump to stand-ins after their declared bytes) and the owner
// classes' vtables in .rdata. Stand-ins of anvil-game.game and
// anvil-overlay.panel carry the events and the clicks.
// Usage: anvil_script_profiler_tests <folder with one folder per plugin> -userdir=<folder for the CSV files>
#include "plugin_set_fixture.hpp"
#include "synthetic_symbols.hpp"

#include "../plugins/anvil-script-profiler/src/owners.hpp"
#include "../plugins/anvil-script-profiler/src/recorder.hpp"
#include "../plugins/anvil-script-profiler/src/report.hpp"
#include "../plugins/anvil-script-profiler/src/texts.hpp"

#include <anvil/anvil_game.h>
#include <anvil/anvil_panel.h>
#include <anvil/anvil_plugin.h>
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace anvil;
namespace sp = script_profiler;
namespace fs = std::filesystem;

namespace {

constexpr const char* kBuild = "eu4-1.37.5-steam-win64";

bool contains(const std::vector<std::string>& list, const std::string& item) {
    return std::find(list.begin(), list.end(), item) != list.end();
}
bool any_starts(const std::vector<std::string>& list, const std::string& prefix) {
    return std::any_of(list.begin(), list.end(), [&](const std::string& s) { return s.rfind(prefix, 0) == 0; });
}

// ---- fake game objects ---------------------------------------------------------

// A zeroed object of `size` bytes, kept for the process like the game's.
std::uint8_t* object(std::size_t size) { return static_cast<std::uint8_t*>(calloc(1, size)); }
void put_pointer(std::uint8_t* at, std::uintptr_t value) { std::memcpy(at, &value, sizeof(value)); }
// An MSVC std::string with its text in place (up to 15 characters) or on the heap.
void put_string(std::uint8_t* at, const char* text) {
    const std::uint64_t size = std::strlen(text);
    if (size <= 15) {
        std::memcpy(at, text, size + 1);
        const std::uint64_t cap = 15;
        std::memcpy(at + 16, &size, 8);
        std::memcpy(at + 24, &cap, 8);
    } else {
        char* heap = _strdup(text);
        put_pointer(at, reinterpret_cast<std::uintptr_t>(heap));
        std::memcpy(at + 16, &size, 8);
        std::memcpy(at + 24, &size, 8);
    }
}
// A vector of `count` elements of `size` bytes at `first`.
void put_vector(std::uint8_t* at, const void* first, std::size_t count, std::size_t size) {
    const auto f = reinterpret_cast<std::uintptr_t>(first);
    put_pointer(at, f);
    put_pointer(at + 8, f + count * size);
    put_pointer(at + 16, f + count * size);
}

// An event "test_events.1" with two options, one mean_time_to_happen modifier,
// and a decision "my_decision", with the vtables the resolver is given.
struct World {
    std::uint8_t* event = object(2680);
    std::uint8_t* option[2] = {object(816), object(816)};
    std::uint8_t* options = object(16);
    std::uint8_t* mtth = object(240);
    std::uint8_t* decision = object(616);
    std::uint8_t* loose = object(120);  // a trigger block of no known owner
    std::uint8_t* scripted = object(176);   // two uses of the scripted trigger "my_scripted"
    std::uint8_t* scripted2 = object(176);
    std::uint8_t* aspect = object(864);     // the church aspect "organised_through_bishops"
    std::uint8_t* aspect_child = object(120);  // an AND block inside the aspect's trigger
    std::uint8_t* aspect_children = object(8);
    std::uint8_t* aspect_list = object(8);
    std::uint8_t* aspect_db = object(96);   // the church aspects' database
    std::uint8_t* scripted_template = object(136);

    World(std::uintptr_t event_vtable, std::uintptr_t decision_vtable, std::uintptr_t aspect_vtable = 0,
          std::uintptr_t scripted_vtable = 0) {
        put_pointer(event, event_vtable);
        put_string(event + 32, "test_events.1");
        put_pointer(options, reinterpret_cast<std::uintptr_t>(option[0]));
        put_pointer(options + 8, reinterpret_cast<std::uintptr_t>(option[1]));
        put_vector(event + 1936, options, 2, 8);
        put_vector(event + 1960 + 24, mtth, 1, 240);
        put_string(option[1] + 136, "test_events.1.b");
        put_pointer(decision, decision_vtable);
        put_string(decision + 16, "my_decision_with_a_long_name");
        put_string(scripted_template + 16, "my_scripted");
        put_pointer(scripted, scripted_vtable);
        put_pointer(scripted + 168, reinterpret_cast<std::uintptr_t>(scripted_template));
        put_pointer(scripted2, scripted_vtable);
        put_pointer(scripted2 + 168, reinterpret_cast<std::uintptr_t>(scripted_template));
        put_pointer(aspect, aspect_vtable);
        put_string(aspect + 16, "organised_through_bishops");
        put_pointer(aspect_children, reinterpret_cast<std::uintptr_t>(aspect_child));
        put_pointer(aspect + 520 + 8, reinterpret_cast<std::uintptr_t>(aspect_children));
        const std::int32_t one = 1;
        std::memcpy(aspect + 520 + 0x14, &one, sizeof(one));
        put_pointer(aspect_list, reinterpret_cast<std::uintptr_t>(aspect));
        put_vector(aspect_db + 16, aspect_list, 1, 8);
    }
    void* trigger() const { return event + 64; }
    void* immediate() const { return event + 304 + 80; }
    void* option_effect(int i) const { return option[i] + 80; }
    void* mtth_block() const { return mtth; }
    void* mtth_potential() const { return mtth + 112; }
    void* potential() const { return decision + 48; }
    void* aspect_trigger() const { return aspect + 520; }
};

// ---- the synthetic eu4.exe -----------------------------------------------------

// Stand-ins of the game's two functions: a trigger with a child evaluates the
// child (a nested block), an effect with a limit evaluates the limit (a root
// trigger inside the effect).
std::map<const void*, void*> g_children;
std::map<const void*, void*> g_limits;
using EvaluateFn = bool(void* trigger, void* scope);
using ExecuteFn = void(void* effect, void* scope, int flags);
EvaluateFn* g_evaluate = nullptr;
EvaluateFn* g_scripted_evaluate = nullptr;
ExecuteFn* g_execute = nullptr;
int g_evaluated = 0, g_executed = 0;

bool fake_evaluate(void* trigger, void* scope) {
    ++g_evaluated;
    if (const auto it = g_children.find(trigger); it != g_children.end()) g_evaluate(it->second, scope);
    return true;
}
// A use of a scripted trigger evaluates itself as an AND block.
bool fake_scripted(void* trigger, void* scope) { return g_evaluate(trigger, scope); }
void fake_execute(void* effect, void* scope, int) {
    ++g_executed;
    if (const auto it = g_limits.find(effect); it != g_limits.end()) g_evaluate(it->second, scope);
}

struct FakeEu4 {
    static constexpr uint32_t kSize = 0x25E0000;
    struct Vtable {
        uint32_t rva, slot0;
    };
    static constexpr Vtable kVtables[] = {
        {0x1CAB3A8, 0x6EDB00}, {0x1C66920, 0x4879D0}, {0x1C663B0, 0x47A5C0}, {0x1C455F8, 0x1F6BB0},
        {0x1D19CA0, 0xD2F260}, {0x1D21D00, 0xDB28A0}, {0x1CC21C8, 0x8D4CE0}, {0x1CB5C40, 0x7F64C0},
        {0x1D07670, 0xB99730},
    };
    uint8_t* base = nullptr;

    FakeEu4() {
        base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kSize, MEM_RESERVE, PAGE_NOACCESS));
        commit(0x0, PAGE_READWRITE);
        for (uint32_t page : {0xB98000u, 0x5ED000u, 0xB99000u, 0x7F6000u}) commit(page, PAGE_EXECUTE_READWRITE);
        commit(0x242B000, PAGE_READWRITE);
        write_headers();
        // The three evaluators the plugin hooks: after their declared bytes (19, 21
        // and 9, laid out by tests/synthetic_symbols.hpp), jumps to the stand-ins.
        jump(0xB98200 + 19, &fake_evaluate);
        jump(0x5ED800 + 21, &fake_execute);
        jump(0xB99B30 + 9, &fake_scripted);
        g_scripted_evaluate = reinterpret_cast<EvaluateFn*>(address(0xB99B30));
        g_evaluate = reinterpret_cast<EvaluateFn*>(address(0xB98200));
        g_execute = reinterpret_cast<ExecuteFn*>(address(0x5ED800));
        // The owner classes' vtables, slot 0 pointing to a ret.
        for (const Vtable& v : kVtables) {
            commit(v.rva & ~0xFFFu, PAGE_READWRITE);
            commit(v.slot0 & ~0xFFFu, PAGE_EXECUTE_READWRITE);
            put(v.slot0, {0xC3});
            put_pointer(v.rva, address(v.slot0));
        }
    }
    ~FakeEu4() { VirtualFree(base, 0, MEM_RELEASE); }

    void commit(uint32_t page, DWORD protect) { VirtualAlloc(base + page, 0x1000, MEM_COMMIT, protect); }
    uintptr_t address(uint32_t rva) const { return reinterpret_cast<uintptr_t>(base) + rva; }
    void put(uint32_t rva, std::initializer_list<uint8_t> bytes) {
        std::memcpy(base + rva, bytes.begin(), bytes.size());
        FlushInstructionCache(GetCurrentProcess(), base + rva, bytes.size());
    }
    void put_pointer(uint32_t rva, uintptr_t value) { std::memcpy(base + rva, &value, sizeof(value)); }
    // mov rax, target; jmp rax
    template <class F> void jump(uint32_t rva, F* target) {
        put(rva, {0x48, 0xB8});
        put_pointer(rva + 2, reinterpret_cast<uintptr_t>(target));
        put(rva + 10, {0xFF, 0xE0});
    }

    void write_headers() {
        IMAGE_DOS_HEADER dos{};
        dos.e_magic = IMAGE_DOS_SIGNATURE;
        dos.e_lfanew = 0x80;
        std::memcpy(base, &dos, sizeof(dos));
        IMAGE_NT_HEADERS64 nt{};
        nt.Signature = IMAGE_NT_SIGNATURE;
        nt.FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
        nt.FileHeader.NumberOfSections = 3;
        nt.FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
        nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
        nt.OptionalHeader.ImageBase = reinterpret_cast<uintptr_t>(base);
        nt.OptionalHeader.SectionAlignment = 0x1000;
        nt.OptionalHeader.FileAlignment = 0x200;
        nt.OptionalHeader.SizeOfImage = kSize;
        nt.OptionalHeader.SizeOfHeaders = 0x400;
        nt.OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
        std::memcpy(base + 0x80, &nt, sizeof(nt));
        struct Layout {
            const char* name;
            uint32_t rva, size, flags;
        };
        const Layout sections[] = {
            {".text", 0x1000, 0x1B64D78, IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ},
            {".rdata", 0x1B66000, 0x44999A, IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ},
            {".data", 0x1FB0000, 0x4B4FB4, IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE},
        };
        uint32_t at = 0x80 + sizeof(IMAGE_NT_HEADERS64);
        for (const auto& l : sections) {
            IMAGE_SECTION_HEADER s{};
            std::memcpy(s.Name, l.name, std::strlen(l.name));
            s.VirtualAddress = l.rva;
            s.Misc.VirtualSize = l.size;
            s.Characteristics = l.flags;
            std::memcpy(base + at, &s, sizeof(s));
            at += sizeof(s);
        }
    }
};

// ---- stand-ins of anvil-game.game and anvil-overlay.panel -------------------------

std::vector<std::pair<AnvilGameWork, void*>> g_work;
DWORD g_main_thread = 0;
uint32_t fake_main_thread_id() { return g_main_thread; }
// anvil-game's user_dir: the game's own write folder, which -userdir does not
// name when userdir.txt chose it.
std::wstring g_game_user;
const wchar_t* fake_user_dir() { return g_game_user.c_str(); }
AnvilResult fake_run_on_main_thread(AnvilGameWork work, void* context) {
    g_work.push_back({work, context});
    return ANVIL_OK;
}
void run_work() {
    auto work = std::move(g_work);
    g_work.clear();
    for (const auto& [w, c] : work) w(c);
}

struct PanelRowCopy {
    uint32_t kind;
    std::string label, value;
    uint64_t id;
    uint32_t state;
    std::vector<std::string> cells;
};
std::vector<PanelRowCopy> g_rows;
int g_set_rows_calls = 0;  // every set_rows, to tell a panel never republished from one with other rows
AnvilPanelClick g_click = nullptr;
void* g_click_context = nullptr;
std::string g_title;
int g_shown = 0;
AnvilResult fake_create(const char* title, AnvilPanel** out) {
    g_title = title;
    *out = reinterpret_cast<AnvilPanel*>(0x1234);
    return ANVIL_OK;
}
AnvilResult fake_set_rows(AnvilPanel*, const AnvilPanelRow* rows, uint32_t count, uint32_t) {
    ++g_set_rows_calls;
    g_rows.clear();
    for (uint32_t i = 0; i < count; ++i) {
        PanelRowCopy copy{rows[i].kind, rows[i].label ? rows[i].label : "", rows[i].value ? rows[i].value : "", rows[i].id,
                          rows[i].state, {}};
        for (uint32_t c = 0; c < rows[i].cell_count; ++c) copy.cells.push_back(rows[i].cells[c]);
        g_rows.push_back(std::move(copy));
    }
    return ANVIL_OK;
}
AnvilResult fake_on_click(AnvilPanel*, AnvilPanelClick click, void* context) {
    g_click = click;
    g_click_context = context;
    return ANVIL_OK;
}
AnvilResult fake_show(AnvilPanel*, int shown) {
    g_shown = shown;
    return ANVIL_OK;
}
int fake_shown(const AnvilPanel*) { return g_shown; }
const char* fake_language() { return "en"; }
AnvilPanelEventHandler g_event = nullptr;
void* g_event_context = nullptr;
uint32_t g_refresh_ms = 0;
AnvilResult fake_on_event(AnvilPanel*, AnvilPanelEventHandler handler, void* context) {
    g_event = handler;
    g_event_context = context;
    return ANVIL_OK;
}
AnvilResult fake_set_refresh(AnvilPanel*, uint32_t interval_ms) {
    g_refresh_ms = interval_ms;
    return ANVIL_OK;
}
// What the overlay delivers on the main thread: the panel shown or hidden, a refresh.
void panel_event(uint32_t kind) {
    if (g_event == nullptr) return;
    AnvilPanelEvent e{};
    e.size = sizeof(e);
    e.kind = kind;
    e.panel = reinterpret_cast<AnvilPanel*>(0x1234);
    g_event(g_event_context, &e);
}

const PanelRowCopy* row_labelled(const std::string& prefix) {
    for (const PanelRowCopy& r : g_rows) {
        if (r.label.rfind(prefix, 0) == 0) return &r;
    }
    return nullptr;
}
std::uint64_t button(const std::string& label) {
    for (const PanelRowCopy& r : g_rows) {
        if (r.kind == ANVIL_PANEL_BUTTON && r.label == label) return r.id;
    }
    return 0;
}

// What the panel showed, printed when a check of it fails: the check at
// "Start hooks the gate" failed twice under a parallel ctest (-j 8, -j 2) and
// passed alone (night review, 15.11.2026), so the next failure says what the
// panel had instead.
void print_rows() {
    std::printf("    panel after %d set_rows calls, %zu rows:\n", g_set_rows_calls, g_rows.size());
    for (const PanelRowCopy& r : g_rows) {
        std::printf("      kind %u, id %llu: %s | %s\n", r.kind, static_cast<unsigned long long>(r.id), r.label.c_str(),
                    r.value.c_str());
    }
}
#define CHECK_PANEL(cond)                                \
    do {                                                 \
        const int failures_before = g_failures;          \
        CHECK((cond));                                   \
        if (g_failures != failures_before) print_rows(); \
    } while (0)

// The texts a source file hands to the table: t("…"), t.f("…"), N_("…"), texts()("…").
std::set<std::string> used_texts(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string s = ss.str();
    std::set<std::string> out;
    for (const std::string call : {"t(\"", "t.f(\"", "N_(\"", "texts()(\""}) {
        for (std::size_t at = s.find(call); at != std::string::npos; at = s.find(call, at + 1)) {
            if (at > 0 && (std::isalnum(static_cast<unsigned char>(s[at - 1])) || s[at - 1] == '_')) continue;
            // A text split over several string literals.
            std::string text;
            std::size_t from = at + call.size();
            for (;;) {
                const std::size_t end = s.find('"', from);
                text += s.substr(from, end - from);
                std::size_t next = end + 1;
                while (next < s.size() && std::isspace(static_cast<unsigned char>(s[next]))) ++next;
                if (next >= s.size() || s[next] != '"') break;
                from = next + 1;
            }
            out.insert(text);
        }
    }
    return out;
}

std::set<std::string> placeholders(const std::string& s) {
    std::set<std::string> out;
    for (std::size_t i = 0; i + 2 < s.size(); ++i) {
        if (s[i] == '{' && std::isdigit(static_cast<unsigned char>(s[i + 1])) && s[i + 2] == '}') out.insert(s.substr(i, 3));
    }
    return out;
}

std::string read_text(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// ---- the parts on their own ---------------------------------------------------------

TEST_CASE("recorder: one row per root block, its calls, time and longest run; nested blocks counted", "[script_profiler_tests]") {
    sp::Thread* t = sp::this_thread();
    CHECK((t != nullptr && sp::this_thread() == t && t->thread_id == GetCurrentThreadId()));
    if (t == nullptr) return;
    int a = 0, b = 0;
    t->table.record(&a, sp::Kind::trigger, 100, 0x10);
    t->table.record(&a, sp::Kind::trigger, 300, 0x20);
    t->table.record(&b, sp::Kind::effect, 50, 0x30);
    t->table.nested(sp::Kind::trigger);
    t->table.nested(sp::Kind::effect);
    t->table.nested(sp::Kind::effect);
    t->table.nested(sp::Kind::scripted);
    CHECK((t->table.used() == 2 && t->table.nested_triggers() == 1 && t->table.nested_effects() == 2 &&
          t->table.nested_scripted() == 1));
    const sp::Slot& s = t->table.nth(0);
    CHECK((s.key.load() == reinterpret_cast<std::uintptr_t>(&a) && s.calls.load() == 2 && s.ticks.load() == 400 &&
          s.max.load() == 300 && s.caller.load() == 0x10 && s.kind.load() == 0));
    // Another thread's table, summed by collect; main_ticks only from the main thread.
    std::thread([&] {
        sp::Thread* other = sp::this_thread();
        if (other != nullptr) other->table.record(&a, sp::Kind::trigger, 1000, 0x40);
    }).join();
    const sp::Snapshot snap = sp::collect(GetCurrentThreadId());
    CHECK((snap.threads == 2 && snap.roots.size() == 2 && snap.nested_effects == 2));
    for (const sp::RootStat& r : snap.roots) {
        if (r.block == &a) CHECK((r.calls == 3 && r.ticks == 1400 && r.max == 1000 && r.main_ticks == 400 && r.kind == sp::Kind::trigger));
        if (r.block == &b) CHECK((r.calls == 1 && r.kind == sp::Kind::effect && r.caller == 0x30));
    }
    sp::clear_all();
    CHECK((t->table.used() == 0 && t->table.nested_effects() == 0 && sp::collect(0).roots.empty()));
}
TEST_CASE("recorder: a full table only sums what does not fit", "[script_profiler_tests]") {
    sp::Thread* t = sp::this_thread();
    if (t == nullptr) return;
    static char blocks[sp::ThreadTable::kLimit + 10];
    for (std::uint32_t i = 0; i < sp::ThreadTable::kLimit + 10; ++i) t->table.record(&blocks[i], sp::Kind::trigger, 2, 0);
    CHECK((t->table.used() == sp::ThreadTable::kLimit && t->table.dropped_calls() == 10 &&
          t->table.dropped_ticks() == 20));
    t->table.record(&blocks[0], sp::Kind::trigger, 2, 0);  // one it has still counts
    CHECK(t->table.nth(0).calls.load() == 2);
    sp::clear_all();
}


constexpr std::uintptr_t kEventVtable = 0x1400001000;
constexpr std::uintptr_t kDecisionVtable = 0x1400002000;

anvil_test::Sequence owner_tests_sequence() {
    sp::Vtables v;
    v.event = kEventVtable;
    v.decision = kDecisionVtable;
    v.church_aspect = 0x1400003000;
    v.scripted_trigger = 0x1400004000;
    const World w(kEventVtable, kDecisionVtable, v.church_aspect, v.scripted_trigger);
    co_yield "owners: an event's trigger and immediate, a decision's potential, nothing for a stranger";
    anvil_test::guarded([&] {
        sp::Resolver r(v);
        const sp::Owner& t = r.owner_of(w.trigger(), sp::Kind::trigger);
        CHECK((t.kind == sp::OwnerKind::event && t.name == "test_events.1" && std::string(t.role) == "trigger" &&
              t.object == w.event));
        const sp::Owner& i = r.owner_of(w.immediate(), sp::Kind::effect);
        CHECK((i.kind == sp::OwnerKind::event && std::string(i.role) == "immediate"));
        CHECK(r.owner_of(w.trigger(), sp::Kind::effect).kind == sp::OwnerKind::event);  // cached by address
        const sp::Owner& d = r.owner_of(w.potential(), sp::Kind::trigger);
        CHECK((d.kind == sp::OwnerKind::decision && d.name == "my_decision_with_a_long_name" &&
              std::string(d.role) == "potential"));
        CHECK(r.owner_of(w.loose, sp::Kind::trigger).kind == sp::OwnerKind::none);
        const sp::Owner& a = r.owner_of(w.aspect_trigger(), sp::Kind::trigger);
        CHECK((a.kind == sp::OwnerKind::church_aspect && a.name == "organised_through_bishops" && std::string(a.role) == "trigger"));
        // A scripted trigger as a root AND block, and a call of one through its own hook (address + 1).
        const sp::Owner& st = r.owner_of(w.scripted, sp::Kind::trigger);
        CHECK((st.kind == sp::OwnerKind::scripted_trigger && st.name == "my_scripted" && std::string(st.role) == "trigger"));
        // From the database, before any of the aspect's own blocks was seen.
        sp::Resolver fresh(v);
        CHECK(fresh.owner_of(w.aspect_child, sp::Kind::trigger).kind == sp::OwnerKind::none);
        fresh.retry_unowned();
        fresh.add_church_aspects(reinterpret_cast<std::uintptr_t>(w.aspect_db));
        const sp::Owner& child = fresh.owner_of(w.aspect_child, sp::Kind::trigger);
        CHECK((child.kind == sp::OwnerKind::church_aspect && child.name == "organised_through_bishops" &&
              std::string(child.role) == "trigger"));
        const sp::Owner& call = r.owner_of(w.scripted + 1, sp::Kind::scripted);
        CHECK((call.kind == sp::OwnerKind::scripted_trigger && call.name == "my_scripted" && call.object == w.scripted &&
              std::string(call.role).empty()));
        CHECK(r.owner_of(reinterpret_cast<void*>(0x20), sp::Kind::trigger).kind == sp::OwnerKind::none);  // unreadable
        sp::Resolver absent(sp::Vtables{});
        CHECK(absent.owner_of(w.trigger(), sp::Kind::trigger).kind == sp::OwnerKind::none);
    });
    co_yield "owners: an option and the mean_time_to_happen are found once their event is";
    anvil_test::guarded([&] {
        sp::Resolver r(v);
        CHECK(r.owner_of(w.option_effect(1), sp::Kind::effect).kind == sp::OwnerKind::none);
        CHECK(r.owner_of(w.trigger(), sp::Kind::trigger).kind == sp::OwnerKind::event);
        CHECK(r.owner_of(w.option_effect(1), sp::Kind::effect).kind == sp::OwnerKind::none);  // still the cached answer
        r.retry_unowned();
        const sp::Owner& o = r.owner_of(w.option_effect(1), sp::Kind::effect);
        CHECK((o.kind == sp::OwnerKind::event_option && o.option == 2 && o.name == "test_events.1" &&
              std::string(o.role) == "effect" && o.object == w.option[1]));
        CHECK((std::string(r.owner_of(w.mtth_block(), sp::Kind::trigger).role) == "mean_time_to_happen" &&
              std::string(r.owner_of(w.mtth_potential(), sp::Kind::trigger).role) == "mean_time_to_happen"));
        // Without reading memory only what is known is named.
        sp::Resolver cold(v);
        CHECK(cold.owner_of(w.trigger(), sp::Kind::trigger, false).kind == sp::OwnerKind::none);
    });
    co_yield "crash note: owners on a stack, innermost first, an option by its effect, nothing for strangers";
    anvil_test::guarded([&] {
        // A stack as the crashed thread's: the immediate block, a decision object, then an option's effect.
        std::uintptr_t stack[16] = {};
        stack[1] = reinterpret_cast<std::uintptr_t>(w.immediate());
        stack[3] = 42;
        stack[4] = reinterpret_cast<std::uintptr_t>(w.loose);
        stack[6] = reinterpret_cast<std::uintptr_t>(w.decision);
        stack[9] = reinterpret_cast<std::uintptr_t>(w.potential());  // the same decision again: one line
        stack[11] = reinterpret_cast<std::uintptr_t>(w.option_effect(1));
        stack[12] = reinterpret_cast<std::uintptr_t>(w.trigger());  // a second block of the same event
        stack[13] = reinterpret_cast<std::uintptr_t>(w.scripted);
        stack[14] = reinterpret_cast<std::uintptr_t>(w.option_effect(0));  // an outer option: the inner one counts
        stack[15] = reinterpret_cast<std::uintptr_t>(&stack[2]);           // into the stack: skipped
        const auto rsp = reinterpret_cast<std::uintptr_t>(&stack[0]);
        const auto high = reinterpret_cast<std::uintptr_t>(&stack[16]);
        char out[1024];
        const std::size_t n = sp::write_crash_note(v, 0, 0, rsp, high, out, sizeof(out));
        const std::string note(out, n);
        CHECK(note.find("innermost first") != std::string::npos);
        const std::size_t event = note.find("\nevent test_events.1: immediate, trigger; option 2 effect\n");
        const std::size_t decision = note.find("\ndecision my_decision_with_a_long_name: potential\n");
        const std::size_t scripted = note.find("\nscripted_trigger my_scripted\n");
        CHECK((event != std::string::npos && decision != std::string::npos && scripted != std::string::npos));
        CHECK((event < decision && decision < scripted));
        CHECK(note.find("\ndecision ", decision + 1) == std::string::npos);  // one line for one decision
        if (event == std::string::npos || decision == std::string::npos) std::printf("    note: %s\n", note.c_str());
        // Values in the skipped range are not objects; an empty stack names none; the text is cut at capacity.
        const std::size_t skipped = sp::write_crash_note(v, 0, ~std::uintptr_t{0}, rsp, high, out, sizeof(out));
        CHECK(std::string(out, skipped).find("\nnone found\n") != std::string::npos);
        CHECK(std::string(out, sp::write_crash_note(v, 0, 0, 0, 0, out, sizeof(out))).find("none found") != std::string::npos);
        CHECK(sp::write_crash_note(v, 0, 0, rsp, high, out, 10) == 10);
    });
    co_yield "report: blocks merge by owner and role; blocks without an owner by caller in the CSV only";
    anvil_test::guarded([&] {
        sp::Resolver r(v);
        r.owner_of(w.trigger(), sp::Kind::trigger);
        sp::Snapshot snap;
        snap.threads = 1;
        snap.roots = {
            {w.trigger(), sp::Kind::trigger, 10, 3000, 900, 3000, 0x111},
            {w.mtth_block(), sp::Kind::trigger, 4, 1000, 300, 0, 0x222},
            {w.mtth_potential(), sp::Kind::trigger, 4, 500, 200, 0, 0x222},
            {w.loose, sp::Kind::trigger, 2, 6000, 5000, 6000, 0xABC},
            {w.loose + 8, sp::Kind::trigger, 1, 100, 100, 0, 0xDEF},
            {w.immediate(), sp::Kind::effect, 1, 3000000, 3000000, 3000000, 0x333},
            {w.scripted + 1, sp::Kind::scripted, 2, 700, 400, 700, 0x444},
            {w.scripted2 + 1, sp::Kind::scripted, 1, 300, 300, 0, 0x445},
        };
        sp::Span span;
        span.ending = sp::Ending::complete;
        span.days = 30;
        span.first_date = "1719.3.18";
        span.last_date = "1719.4.16";
        span.ticks_per_second = 1.0e9;
        span.anvil_version = "1.22.0";
        span.game_build = kBuild;
        const sp::Report split = sp::make_report(snap, r, span, true);
        CHECK((split.triggers.size() == 4 && split.effects.size() == 1 && split.root_calls == 25));
        // Two uses of one scripted trigger are one row, by its name.
        CHECK((split.scripted.size() == 1 && split.scripted[0].name == "my_scripted" && split.scripted[0].calls == 3 &&
              split.scripted[0].ticks == 1000 && split.scripted[0].kind == sp::OwnerKind::scripted_trigger));
        const sp::Report merged = sp::make_report(snap, r, span, false);
        CHECK(merged.triggers.size() == 3);
        if (merged.triggers.size() != 3) return;
        CHECK((merged.triggers[0].kind == sp::OwnerKind::none && merged.triggers[0].calls == 3 &&
              merged.triggers[0].ticks == 6100 && merged.triggers[0].max == 5000));
        CHECK((merged.triggers[1].kind == sp::OwnerKind::event && merged.triggers[1].role == "trigger"));
        CHECK((merged.triggers[2].role == "mean_time_to_happen" && merged.triggers[2].calls == 8 &&
              merged.triggers[2].ticks == 1500 && merged.triggers[2].max == 300));
        const std::string text = sp::csv(split);
        CHECK(text.rfind("# format=1 plugin=anvil-script-profiler version=1.22.0 build=eu4-1.37.5-steam-win64 "
                         "status=complete ",
                         0) == 0);
        CHECK(text.find("\nlist,rank,owner,name,option,role,calls,total_ms,mean_us,max_us,main_thread_ms,caller_rva\n") !=
              std::string::npos);
        CHECK(text.find("\ntrigger,1,none,,,trigger,2,0.0060,3.000,5.000,0.0060,0xABC\n") != std::string::npos);
        CHECK(text.find("\ntrigger,2,event,test_events.1,,trigger,10,0.0030,0.300,0.900,0.0030,\n") != std::string::npos);
        CHECK(text.find("\neffect,1,event,test_events.1,,immediate,1,3.0000,3000.000,3000.000,3.0000,\n") !=
              std::string::npos);
        CHECK(text.find("\nscripted_trigger,1,scripted_trigger,my_scripted,,,3,0.0010,0.333,0.400,0.0007,\n") !=
              std::string::npos);
        CHECK(sp::csv_name(2026, 11, 12, 8, 5, 9) == "script_profile_2026-11-12_080509.csv");

        const sp::Texts en{sp::Lang::en};
        sp::PanelState st;
        st.in_session = true;
        st.top = 2;
        st.csv_path = "logs\\x.csv";
        std::vector<sp::PanelRow> rows = sp::panel_rows(st, &merged, en);
        const auto has = [&](const std::string& label, const std::string& value = {}) {
            return std::any_of(rows.begin(), rows.end(), [&](const sp::PanelRow& p) {
                return p.label == label && (value.empty() || p.value == value);
            });
        };
        CHECK((has("Start") && has("Measure 30 days") && !has("Stop")));
        CHECK((has("Last measurement", "30 days (1719.3.18 to 1719.4.16), 0.0 s") && has("Saved to logs\\x.csv")));
        CHECK((has("Triggers", "11 \xC2\xB5s in 21 calls") && has("Effects", "3.00 ms in 1 calls")));
        // Each list's rows are a table: a header, then owner, time, calls, mean and max.
        const auto columns = [&](const std::string& label, const std::vector<std::string>& cells, std::uint32_t state) {
            return std::any_of(rows.begin(), rows.end(), [&](const sp::PanelRow& p) {
                return p.kind == 7 && p.label == label && p.cells == cells && p.state == state;
            });
        };
        CHECK(columns("Owner", {"Time", "Calls", "Mean", "Max"}, 1));
        CHECK(columns("No owner found \xC2\xB7 trigger", {"6.10 \xC2\xB5s", "3", "2.03 \xC2\xB5s", "5.00 \xC2\xB5s"}, 0));
        CHECK((has("Event test_events.1 \xC2\xB7 trigger") && !has("Event test_events.1 \xC2\xB7 mean_time_to_happen")));
        CHECK((has("Event test_events.1 \xC2\xB7 immediate") && has("Scripted triggers", "1.00 \xC2\xB5s in 3 calls") &&
              has("Scripted trigger my_scripted")));
        st.measuring = true;
        st.multiplayer = true;
        st.days_so_far = 4;
        st.days_to_measure = 30;
        rows = sp::panel_rows(st, nullptr, en);
        CHECK((has("Stop") && !has("Start") && has("State", "Measuring: 4 of 30 days, 0.0 s")));
        CHECK(has("In multiplayer the measurement slows your game down, and every player waits for the slowest."));
        st = sp::PanelState{};
        rows = sp::panel_rows(st, nullptr, en);
        CHECK((has("Load a game to measure.") && has("State", "Not measuring: nothing in the game is hooked.") &&
              !has("Start")));
        CHECK((sp::format_ms(0.0123) == "12 \xC2\xB5s" && sp::format_ms(0.00123) == "1.23 \xC2\xB5s" &&
              sp::format_ms(1534.0) == "1.53 s" &&
              sp::format_count(1234567) == "1 234 567"));
    });
    co_return 0;
}

ANVIL_SEQUENCE(owner_tests_steps, owner_tests_sequence(),
    "owners: an event's trigger and immediate, a decision's potential, nothing for a stranger",
    "owners: an option and the mean_time_to_happen are found once their event is",
    "crash note: owners on a stack, innermost first, an option by its effect, nothing for strangers",
    "report: blocks merge by owner and role; blocks without an owner by caller in the CSV only");
TEST_CASE("owners: an event's trigger and immediate, a decision's potential, nothing for a stranger", "[script_profiler_tests]") { owner_tests_steps.step("owners: an event's trigger and immediate, a decision's potential, nothing for a stranger"); }
TEST_CASE("owners: an option and the mean_time_to_happen are found once their event is", "[script_profiler_tests]") { owner_tests_steps.step("owners: an option and the mean_time_to_happen are found once their event is"); }
TEST_CASE("crash note: owners on a stack, innermost first, an option by its effect, nothing for strangers", "[script_profiler_tests]") { owner_tests_steps.step("crash note: owners on a stack, innermost first, an option by its effect, nothing for strangers"); }
TEST_CASE("report: blocks merge by owner and role; blocks without an owner by caller in the CSV only", "[script_profiler_tests]") { owner_tests_steps.step("report: blocks merge by owner and role; blocks without an owner by caller in the CSV only"); }


anvil_test::Sequence text_tests_sequence(fs::path source) {
    co_yield "texts: every text of the panel has every language with the same placeholders";
    anvil_test::guarded([&] {
        std::size_t count = 0;
        const sp::TextEntry* entries = sp::text_entries(count);
        std::set<std::string> table;
        for (std::size_t i = 0; i < count; ++i) {
            CHECK(table.insert(entries[i].english).second);
            for (const char* tr : entries[i].translated) {
                CHECK((tr != nullptr && *tr != '\0' && placeholders(tr) == placeholders(entries[i].english)));
            }
        }
        std::set<std::string> used;
        for (const char* file : {"plugin.cpp", "report.cpp"}) {
            for (const std::string& t : used_texts(source / "plugins" / "anvil-script-profiler" / "src" / file)) {
                used.insert(t);
            }
        }
        for (const std::string& t : used) {
            if (!table.contains(t)) std::printf("  not in the table: %s\n", t.c_str());
            CHECK(table.contains(t));
        }
        for (const std::string& t : table) {
            if (!used.contains(t)) std::printf("  not used: %s\n", t.c_str());
            CHECK(used.contains(t));
        }
        const sp::Texts pl{sp::Lang::pl};
        CHECK((std::string(pl("Stop")) == "Stop" && pl.f("Measure {0} days", {"30"}) == "Zmierz 30 dni"));
    });
    co_return 0;
}

ANVIL_SEQUENCE(text_tests_steps, text_tests_sequence(fs::path(ANVIL_SOURCE_DIR)),
    "texts: every text of the panel has every language with the same placeholders");
TEST_CASE("texts: every text of the panel has every language with the same placeholders", "[script_profiler_tests]") { text_tests_steps.step("texts: every text of the panel has every language with the same placeholders"); }


}  // namespace

anvil_test::Sequence main_sequence(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: anvil_script_profiler_tests <plugins folder> -userdir=<folder>\n");
        co_return 2;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const fs::path plugins_dir = fs::absolute(argv[1]);
    fs::path user;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a.rfind("-userdir=", 0) == 0) user = fs::path(a.substr(9));
    }
    if (user.empty()) {
        std::printf("-userdir=<folder> is needed: the plugin writes its CSV files there\n");
        co_return 2;
    }
    std::error_code ignored;
    fs::remove_all(user / "logs", ignored);
    const fs::path game_user = user.parent_path() / (user.filename().wstring() + L"-game");
    fs::remove_all(game_user / "logs", ignored);
    g_game_user = game_user.wstring();
    g_main_thread = GetCurrentThreadId();

    // As in the game, the image and the host outlive the plugin.
    FakeEu4& image = *new FakeEu4;
    TestStart& start = *new TestStart(image.address(0), FakeEu4::kSize, kBuild);
    ChangeRegistry& changes = start.changes;
    ServiceBus& bus = start.bus;
    std::vector<std::string>& log = start.log;
    const AnvilHost& host = start.host;
    AnvilGameService& game = *new AnvilGameService{};
    game.size = sizeof(game);
    game.main_thread_id = fake_main_thread_id;
    game.run_on_main_thread = fake_run_on_main_thread;
    game.user_dir = fake_user_dir;
    CHECK(bus.register_service("anvil-game", ANVIL_GAME_SERVICE, ANVIL_GAME_SERVICE_VERSION, &game) == ANVIL_OK);
    AnvilPanelService& panels = *new AnvilPanelService{};
    panels.size = sizeof(panels);
    panels.create = fake_create;
    panels.set_rows = fake_set_rows;
    panels.on_click = fake_on_click;
    panels.show = fake_show;
    panels.shown = fake_shown;
    panels.language = fake_language;
    panels.on_event = fake_on_event;
    panels.set_refresh = fake_set_refresh;
    CHECK(bus.register_service("anvil-overlay", ANVIL_PANEL_SERVICE, ANVIL_PANEL_SERVICE_VERSION, &panels) == ANVIL_OK);
    const fs::path data = fs::temp_directory_path() / ("anvil-script-profiler-tests-" + std::to_string(GetCurrentProcessId()));
    AnvilPlugin* plugin = nullptr;

    co_yield "profiler plugin: symbols verify, it loads idle with no change and a hidden panel";
    anvil_test::guarded([&] {
        const auto dir = plugins_dir / "anvil-script-profiler";
        const auto parsed = load_manifest(dir);
        CHECK((parsed.manifest && parsed.manifest->phase == Phase::Main && !parsed.manifest->affects_gameplay));
        if (!parsed.manifest) return;
        // anvil-game first, as its required dependency: a stand-in that loads
        // mod-probe and publishes the session events through its handle below.
        start.add(plugin_toml(ANVIL_GAME_ID, "", "1.0.0", "early"), mod_probe_dir()).manifest.entry = "mod-probe.dll";
        // The aspect database's global is where the site's value points on Steam.
        const std::filesystem::path laid_out = synthetic::synthetic_plugin(
            dir, image.base, FakeEu4::kSize, kBuild, {{"church_aspect_db_site.aspect_db", 0x242BCB8}});
        CHECK(!laid_out.empty());
        if (laid_out.empty()) return;
        anvil::ResolvedPlugin* resolved = start.add(laid_out);
        CHECK((resolved != nullptr && resolved->symbols.size() == 13));
        if (resolved == nullptr) return;
        resolved->data_dir = data;
        start.make();
        CHECK(start.load(ANVIL_GAME_ID) != nullptr);
        AnvilPlugin* p = start.load("anvil-script-profiler");
        CHECK((p != nullptr && changes.count(p->owner) == 0));
        if (p == nullptr) return;
        CHECK((g_title == "Script profiler" && g_shown == 0 && g_click != nullptr && g_event != nullptr));
        // Hidden: no rows and no refresh until the modder shows the window.
        CHECK((g_set_rows_calls == 0 && g_refresh_ms == 0));
        panel_event(ANVIL_PANEL_EVENT_SHOWN);
        CHECK_PANEL(row_labelled("Load a game to measure.") != nullptr && button("Start") == 0);
        CHECK(contains(log, "anvil-script-profiler: idle: no hooks until a profiling span starts in the panel (9 owner "
                            "classes known)"));
        plugin = p;
    });
    if (plugin == nullptr) {
        for (const auto& l : log) std::printf("    log: %s\n", l.c_str());
        co_return 1;
    }

    AnvilPlugin& game_plugin = *start.handle(ANVIL_GAME_ID);
    const auto session = [&](std::uint32_t change, std::uint32_t multiplayer) {
        AnvilGameSession s{};
        s.size = sizeof(s);
        s.change = change;
        s.multiplayer = multiplayer;
        s.number = 1;
        CHECK(host.publish(&game_plugin, ANVIL_GAME_EVENT_SESSION, &s) == ANVIL_OK);
    };
    int day_of_year = 75;
    const auto day = [&] {
        AnvilGameDateChange d{};
        d.size = sizeof(d);
        d.days = 1;
        d.date.size = sizeof(d.date);
        d.date.year = 1719;
        ++day_of_year;
        d.date.month = static_cast<std::uint32_t>(1 + day_of_year / 31);
        d.date.day = static_cast<std::uint32_t>(1 + day_of_year % 31);
        CHECK(host.publish(&game_plugin, ANVIL_GAME_EVENT_DAY, &d) == ANVIL_OK);
    };
    const auto click = [&](const std::string& label) {
        const std::uint64_t id = button(label);
        CHECK(id != 0);
        if (id != 0) g_click(g_click_context, id);
    };
    const World& w = *new World(image.address(0x1CAB3A8), image.address(0x1C66920), image.address(0x1CB5C40),
                                image.address(0x1D07670));
    image.put_pointer(0x242BCB8, reinterpret_cast<std::uintptr_t>(w.aspect_db));
    // The event's trigger evaluates a nested AND; its immediate a limit, a root trigger of its own.
    g_children[w.trigger()] = w.loose + 16;
    g_limits[w.immediate()] = w.loose;
    const auto play = [&] {
        int scope = 0;
        for (int i = 0; i < 5; ++i) g_evaluate(w.trigger(), &scope);
        g_evaluate(w.potential(), &scope);
        g_execute(w.immediate(), &scope, 0);
        g_scripted_evaluate(w.scripted, &scope);
        g_evaluate(w.aspect_child, &scope);
        std::thread([&] {
            int s = 0;
            g_evaluate(w.potential(), &s);
        }).join();
    };
    const auto csv_files = [&] {
        std::vector<fs::path> out;
        for (const auto& e : fs::directory_iterator(game_user / "logs", ignored)) {
            if (e.path().extension() == ".csv") out.push_back(e.path());
        }
        std::sort(out.begin(), out.end());
        return out;
    };

    co_yield "profiler plugin: Start hooks the gate and the effect blocks, Stop removes them and writes the CSV";
    anvil_test::guarded([&] {
        session(ANVIL_GAME_SESSION_STARTED, 0);
        CHECK_PANEL(button("Start") != 0 && button("Measure 30 days") != 0);
        play();  // before the span: nothing is hooked, nothing recorded
        CHECK(changes.count(plugin->owner) == 0);
        click("Start");
        CHECK_PANEL(changes.count(plugin->owner) == 3 && button("Stop") != 0);
        CHECK(g_refresh_ms == 1000);  // a REFRESH each second during the span
        CHECK(contains(log, "anvil-script-profiler: profiling span started: hooks on and_trigger_evaluate, "
                            "effect_execute and scripted_trigger_evaluate"));
        g_evaluated = g_executed = 0;
        play();
        CHECK((g_evaluated == 15 && g_executed == 1));  // 5 x (trigger + nested), 2 potentials, the limit, the scripted, the aspect
        day();
        day();
        // The days reach the panel at its REFRESH, not at each day.
        CHECK_PANEL(row_labelled("State")->value.rfind("Measuring: 0 days", 0) == 0);
        panel_event(ANVIL_PANEL_EVENT_REFRESH);
        CHECK_PANEL(row_labelled("State")->value.rfind("Measuring: 2 days", 0) == 0);
        click("Stop");
        CHECK_PANEL(changes.count(plugin->owner) == 0 && button("Start") != 0);
        CHECK(g_refresh_ms == 0);
        CHECK(any_starts(log, "anvil-script-profiler: profiling span ended (complete): 2 days"));
        const auto files = csv_files();
        CHECK(files.size() == 1);
        CHECK(!fs::exists(user / "logs"));  // the game's folder, not the command line's
        if (files.size() != 1) return;
        const std::string text = read_text(files[0]);
        CHECK((text.find(" status=complete ") != std::string::npos && text.find(" days=2 ") != std::string::npos &&
              text.find(" first_day=1719.3.15 last_day=1719.3.16 ") != std::string::npos &&
              text.find(" threads=2 ") != std::string::npos && text.find(" nested_triggers=5 ") != std::string::npos));
        CHECK(text.find(",event,test_events.1,,trigger,5,") != std::string::npos);
        CHECK(text.find(",decision,my_decision_with_a_long_name,,potential,2,") != std::string::npos);
        CHECK(text.find("effect,1,event,test_events.1,,immediate,1,") != std::string::npos);
        CHECK(text.find(",none,,,trigger,1,") != std::string::npos);  // the limit inside the effect
        CHECK(text.find(",scripted_trigger,my_scripted,,trigger,1,") != std::string::npos);
        CHECK(text.find(",church_aspect,organised_through_bishops,,trigger,1,") != std::string::npos);
        CHECK(text.find("\nscripted_trigger,1,scripted_trigger,my_scripted,,,1,") != std::string::npos);
        CHECK_PANEL(row_labelled("Event test_events.1 \xC2\xB7 trigger") != nullptr &&
              row_labelled("Decision my_decision_with_a_long_name \xC2\xB7 potential") != nullptr);
        const PanelRowCopy* saved = row_labelled("Saved to logs");
        CHECK(saved != nullptr);
        g_evaluated = 0;
        play();
        CHECK(g_evaluated == 15);  // the game's code runs as before
    });

    co_yield "profiler plugin: a Start whose hooks Anvil refuses leaves the next Start free to hook";
    anvil_test::guarded([&] {
        // scripted_trigger_evaluate's bytes changed (another program patched them): its hook
        // fails after the gate's and the effect's were requested, so the group is aborted.
        const auto before = csv_files();
        image.put(0xB99B30, {0xCC});
        click("Start");
        CHECK_PANEL(changes.count(plugin->owner) == 0 && button("Start") != 0);
        CHECK(any_starts(log, "anvil-script-profiler: profiling span not started: "));
        image.put(0xB99B30, {0x90});  // the NOP the layout put there
        click("Start");
        CHECK_PANEL(changes.count(plugin->owner) == 3 && button("Stop") != 0);
        click("Stop");
        CHECK_PANEL(changes.count(plugin->owner) == 0);
        // The span's CSV goes, so the later cases count their own files.
        for (const auto& f : csv_files()) {
            if (std::find(before.begin(), before.end(), f) == before.end()) fs::remove(f, ignored);
        }
    });

    co_yield "profiler plugin: Measure N days stops by itself; the setting changes N";
    anvil_test::guarded([&] {
        CHECK(plugin->record->settings().set_text(0, "3").applied);
        run_work();
        click("Measure 3 days");
        CHECK_PANEL(changes.count(plugin->owner) == 3 && row_labelled("State") != nullptr &&
              row_labelled("State")->value.rfind("Measuring: 0 of 3 days", 0) == 0);
        play();
        day();
        day();
        CHECK(changes.count(plugin->owner) == 3);
        day();
        CHECK_PANEL(changes.count(plugin->owner) == 0 && button("Measure 3 days") != 0);
        CHECK(csv_files().size() == 2);  // a second file, even within the same second
    });

    co_yield "profiler plugin: a load or leaving the session interrupts the span; the CSV says so";
    anvil_test::guarded([&] {
        Sleep(1100);  // the newest file sorts last
        click("Start");
        play();
        day();
        session(ANVIL_GAME_SESSION_ENDED, 0);
        CHECK_PANEL(changes.count(plugin->owner) == 0 && row_labelled("Load a game to measure.") != nullptr);
        CHECK_PANEL(row_labelled("Interrupted: the game was loaded or left.") != nullptr);
        CHECK(any_starts(log, "anvil-script-profiler: profiling span ended (interrupted: the session ended): 1 days"));
        const auto files = csv_files();
        CHECK((!files.empty() && read_text(files.back()).find(" status=interrupted_session ") != std::string::npos));
        session(ANVIL_GAME_SESSION_STARTED, 1);
        CHECK_PANEL(row_labelled("In multiplayer the measurement slows your game down") != nullptr && button("Start") != 0);
    });

    co_yield "profiler plugin: a hidden window gets no rows; showing it fills them";
    anvil_test::guarded([&] {
        panel_event(ANVIL_PANEL_EVENT_HIDDEN);
        const int calls = g_set_rows_calls;
        const auto before = csv_files();
        click("Start");  // the lab's control file can start a span while the window is hidden
        play();
        day();
        panel_event(ANVIL_PANEL_EVENT_REFRESH);
        CHECK((changes.count(plugin->owner) == 3 && g_set_rows_calls == calls));
        panel_event(ANVIL_PANEL_EVENT_SHOWN);
        CHECK_PANEL(g_set_rows_calls == calls + 1 && button("Stop") != 0 &&
                    row_labelled("State")->value.rfind("Measuring: 1 days", 0) == 0);
        click("Stop");
        CHECK_PANEL(changes.count(plugin->owner) == 0 && button("Start") != 0 && g_refresh_ms == 0);
        for (const auto& f : csv_files()) {
            if (std::find(before.begin(), before.end(), f) == before.end()) fs::remove(f, ignored);
        }
    });

    if (g_failures) {
        for (const auto& l : log) std::printf("    log: %s\n", l.c_str());
    }
    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(anvil_test::argc(), anvil_test::argv()),
    "profiler plugin: symbols verify, it loads idle with no change and a hidden panel",
    "profiler plugin: Start hooks the gate and the effect blocks, Stop removes them and writes the CSV",
    "profiler plugin: a Start whose hooks Anvil refuses leaves the next Start free to hook",
    "profiler plugin: Measure N days stops by itself; the setting changes N",
    "profiler plugin: a load or leaving the session interrupts the span; the CSV says so",
    "profiler plugin: a hidden window gets no rows; showing it fills them");
TEST_CASE("profiler plugin: symbols verify, it loads idle with no change and a hidden panel", "[script_profiler_tests]") { main_steps.step("profiler plugin: symbols verify, it loads idle with no change and a hidden panel"); }
TEST_CASE("profiler plugin: Start hooks the gate and the effect blocks, Stop removes them and writes the CSV", "[script_profiler_tests]") { main_steps.step("profiler plugin: Start hooks the gate and the effect blocks, Stop removes them and writes the CSV"); }
TEST_CASE("profiler plugin: a Start whose hooks Anvil refuses leaves the next Start free to hook", "[script_profiler_tests]") { main_steps.step("profiler plugin: a Start whose hooks Anvil refuses leaves the next Start free to hook"); }
TEST_CASE("profiler plugin: Measure N days stops by itself; the setting changes N", "[script_profiler_tests]") { main_steps.step("profiler plugin: Measure N days stops by itself; the setting changes N"); }
TEST_CASE("profiler plugin: a load or leaving the session interrupts the span; the CSV says so", "[script_profiler_tests]") { main_steps.step("profiler plugin: a load or leaving the session interrupts the span; the CSV says so"); }
TEST_CASE("profiler plugin: a hidden window gets no rows; showing it fills them", "[script_profiler_tests]") { main_steps.step("profiler plugin: a hidden window gets no rows; showing it fills them"); }

