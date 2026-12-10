// The anvil-game parts that stand alone: the session and pending trackers, dates,
// the wars, the crash note, the work queue, the restart's rules.
#include "anvil_game/fake_commands.hpp"

namespace anvil_game_tests {

TEST_CASE("anvil-game: the lobby tracker (anvil#466)", "[anvil_game_plugin_tests]") {
    using anvil_game::AppSession;
    anvil_game::LobbyTracker t;
    CHECK((!t.update(true, AppSession::none_or_dummy).changed && !t.entered()));
    CHECK(!t.update(false, AppSession::real).changed);  // not the front end: not decided
    const auto in = t.update(true, AppSession::real);
    CHECK((in.changed && in.event.size == sizeof(AnvilLobby) && in.event.change == ANVIL_LOBBY_ENTERED &&
          t.entered()));
    CHECK(!t.update(true, AppSession::real).changed);                  // once per change
    CHECK((!t.update(true, AppSession::unread).changed && t.entered()));  // a fault keeps it
    CHECK((!t.update(false, AppSession::none_or_dummy).changed && t.entered()));  // a session runs
    const auto out = t.update(true, AppSession::none_or_dummy);
    CHECK((out.changed && out.event.change == ANVIL_LOBBY_LEFT && !t.entered()));
}

TEST_CASE("anvil-game: the session tracker", "[anvil_game_plugin_tests]") {
    anvil_game::SessionTracker t;
    anvil_game::SessionView none;
    CHECK((t.update(none).count == 0 && !t.active()));
    anvil_game::SessionView a;
    a.running = true;
    a.session = 0x1000;
    auto c = t.update(a);
    CHECK((c.count == 1 && c.items[0].change == ANVIL_GAME_SESSION_STARTED && c.items[0].number == 1 &&
          c.items[0].size == sizeof(AnvilGameSession) && t.active()));
    CHECK(t.update(a).count == 0);
    // A read that faulted says nothing: the session goes on.
    anvil_game::SessionView fault;
    fault.readable = false;
    CHECK((t.update(fault).count == 0 && t.active()));
    // Another save loaded from the game: the old session ends, the new one starts.
    anvil_game::SessionView b = a;
    b.session = 0x2000;
    b.ironman = true;
    c = t.update(b);
    CHECK((c.count == 2 && c.items[0].change == ANVIL_GAME_SESSION_ENDED && c.items[0].number == 1 &&
          c.items[0].ironman == 0 && c.items[1].change == ANVIL_GAME_SESSION_STARTED && c.items[1].number == 2 &&
          c.items[1].ironman == 1));
    // A mode that changes within the same session object counts as a new session.
    anvil_game::SessionView b_mp = b;
    b_mp.multiplayer = true;
    c = t.update(b_mp);
    CHECK((c.count == 2 && c.items[1].multiplayer == 1 && c.items[1].number == 3));
    // A save loaded from the game menu: the game puts the same session object
    // back into the root, with the same flags; only the install count tells.
    anvil_game::SessionView reloaded = b_mp;
    reloaded.installs = b_mp.installs + 1;
    c = t.update(reloaded);
    CHECK((c.count == 2 && c.items[0].change == ANVIL_GAME_SESSION_ENDED && c.items[0].number == 3 &&
          c.items[1].change == ANVIL_GAME_SESSION_STARTED && c.items[1].number == 4 && c.items[1].ironman == 1 &&
          c.items[1].multiplayer == 1));
    CHECK(t.update(reloaded).count == 0);
    c = t.update(none);
    CHECK((c.count == 1 && c.items[0].change == ANVIL_GAME_SESSION_ENDED && c.items[0].ironman == 1 &&
          c.items[0].multiplayer == 1 && !t.active()));
}

TEST_CASE("anvil-game: the pending tracker", "[anvil_game_plugin_tests]") {
    using anvil_game::PendingKey;
    anvil_game::PendingTracker t;
    const PendingKey a{1, 0x100, 0x200}, b{2, 0x100, 0x300}, ai{3, 0x400, 0x500};
    const AnvilGameTag rus{"RUS"}, tur{"TUR"};
    CHECK(!t.counts(a));
    // A session's first list counts whole, and the player's first call is a baseline.
    t.see(1, {a});
    CHECK(t.counts(a));
    CHECK(t.player(1, rus, {a}).added.empty());
    // A new entry counts at the next frame; an AI's that leaves at once never.
    t.see(1, {a, b, ai});
    CHECK((t.counts(a) && !t.counts(b) && !t.counts(ai)));
    CHECK(t.player(1, rus, {a}).added.empty());
    t.see(1, {a, b});
    CHECK((t.counts(b) && !t.counts(ai)));
    auto c = t.player(1, rus, {a, b});
    CHECK((c.added.size() == 1 && c.added[0] == b && c.removed.empty()));
    // An id given again to another entry is a new entry.
    const PendingKey b2{2, 0x100, 0x600};
    t.see(1, {a, b2});
    CHECK(!t.counts(b2));
    c = t.player(1, rus, {a});
    CHECK((c.removed.size() == 1 && c.removed[0] == b && c.added.empty()));
    // Another country of the player, or another session: a new baseline.
    CHECK(t.player(1, tur, {}).removed.empty());
    t.see(2, {b2});
    CHECK((t.counts(b2) && !t.counts(a)));
    CHECK(t.player(2, tur, {b2}).added.empty());
    t.forget();
    CHECK(!t.counts(b2));
}

TEST_CASE("anvil-game: dates decode as the game counts them", "[anvil_game_plugin_tests]") {
    const auto is = [](int32_t raw, int32_t year, uint32_t month, uint32_t day) {
        const AnvilGameDate d = anvil_game::decode_date(raw);
        return d.size == sizeof(AnvilGameDate) && d.year == year && d.month == month && d.day == day &&
               d.session == 0;
    };
    constexpr int32_t kDay = 24;
    constexpr int32_t k1444 = 43'800'000 + 1444 * 365 * kDay;  // 1 January 1444, hour 0
    CHECK(is(k1444, 1444, 1, 1));
    CHECK(is(k1444 + 314 * kDay, 1444, 11, 11));
    CHECK(is(k1444 + 59 * kDay, 1444, 3, 1));  // no 29 February
    CHECK((is(k1444 + 364 * kDay + 23, 1444, 12, 31) && is(k1444 + 365 * kDay, 1445, 1, 1)));
    CHECK(is(58'860'240, 1719, 3, 17));
    CHECK((is(anvil_game::kUnsetDate, 1, 1, 1) && is(0, -5000, 1, 1) && is(-1, -5001, 12, 31)));
}

TEST_CASE("anvil-game: the date's events", "[anvil_game_plugin_tests]") {
    constexpr int32_t kDay = 24;
    constexpr int32_t k31Jan = 43'800'000 + 1719 * 365 * kDay + 30 * kDay;
    const auto kinds = [](const anvil_game::DateEvents& e) {
        return std::string(e.day ? "d" : "") + (e.month ? "m" : "") + (e.year ? "y" : "");
    };
    anvil_game::DateTracker t;
    CHECK(kinds(t.update(true, 1, k31Jan)).empty());      // the first date of a session
    CHECK(kinds(t.update(true, 1, k31Jan)).empty());      // a frame without a new day
    CHECK(kinds(t.update(true, 1, k31Jan + 5)).empty());  // hours are not days
    const auto day = t.update(true, 1, k31Jan + kDay);    // 1 February
    CHECK((kinds(day) == "dm" && day.change.days == 1 && day.change.size == sizeof(AnvilGameDateChange) &&
          day.change.date.month == 2 && day.change.date.day == 1 && day.change.date.session == 1 &&
          day.change.previous.month == 1 && day.change.previous.day == 31 && day.change.previous.session == 1));
    CHECK(kinds(t.update(true, 1, k31Jan + 2 * kDay)) == "d");
    // Three days in one frame, across a year.
    CHECK(kinds(t.update(true, 1, k31Jan + 334 * kDay)) == "dm");  // 31 December
    const auto year = t.update(true, 1, k31Jan + 337 * kDay);      // 3 January
    CHECK((kinds(year) == "dmy" && year.change.days == 3 && year.change.date.year == 1720));
    // A date that goes back, a new session, leaving: only a new baseline.
    CHECK(kinds(t.update(true, 1, k31Jan)).empty());
    CHECK(kinds(t.update(true, 1, k31Jan + kDay)) == "dm");
    CHECK(kinds(t.update(true, 2, k31Jan + 100 * kDay)).empty());
    CHECK(kinds(t.update(false, 0, 0)).empty());
    CHECK(kinds(t.update(true, 2, k31Jan + 101 * kDay)).empty());
}

TEST_CASE("anvil-game: text and tags of the world", "[anvil_game_plugin_tests]") {
    using anvil_game::game_text_to_utf8;
    CHECK(game_text_to_utf8("Moskva") == "Moskva");
    CHECK(game_text_to_utf8("S\xE3o") == "S\xC3\xA3o");                       // Windows-1252
    CHECK(game_text_to_utf8("\x80") == "\xE2\x82\xAC");                       // the euro sign
    CHECK(game_text_to_utf8("\xA7Ygold\xA7!") == "gold");                      // colour codes
    CHECK(game_text_to_utf8("\xE5\x8C\x97\xE4\xBA\xAC") == "\xE5\x8C\x97\xE4\xBA\xAC");  // UTF-8 stays
    CHECK(game_text_to_utf8("\xED\xA0\x80") != "\xED\xA0\x80");              // a surrogate is not UTF-8
    CHECK((anvil_game::fit_utf8("abc", 4) == 3 && anvil_game::fit_utf8("abc", 3) == 2 &&
          anvil_game::fit_utf8("abc", 1) == 0 && anvil_game::fit_utf8("abc", 0) == 0));
    CHECK(anvil_game::fit_utf8("\xE5\x8C\x97\xE4\xBA\xAC", 5) == 3);  // never half a character
    CHECK((anvil_game::tag_bucket("RUS", 0x3F) == (('R' + 'U' + 'S') & 0x3Fu) &&
          anvil_game::tag_bucket("rus", 0x3F) == anvil_game::tag_bucket("RUS", 0x3F)));
}

TEST_CASE("anvil-game: the wars' changes", "[anvil_game_plugin_tests]") {
    const auto war = [](uint64_t id, const char* name) {
        anvil_game::WarSeen w;
        w.id = id;
        w.name = name;
        return w;
    };
    anvil_game::OosTracker oos;
    CHECK((!oos.update(false, 0, 3).changed && oos.flags() == 0));  // no session
    CHECK(!oos.update(true, 1, 0).changed);
    const auto detected = oos.update(true, 1, ANVIL_GAME_OOS_DETECTED);
    CHECK((detected.changed && detected.event.size == sizeof(AnvilGameOosChange) &&
          detected.event.flags == ANVIL_GAME_OOS_DETECTED && detected.event.previous == 0 && detected.event.session == 1));
    CHECK(!oos.update(true, 1, ANVIL_GAME_OOS_DETECTED).changed);  // once per change
    const auto next = oos.update(true, 2, ANVIL_GAME_OOS_DETECTED);  // a new session starts from 0
    CHECK((next.changed && next.event.previous == 0 && next.event.session == 2));
    CHECK(!oos.update(true, 2, ANVIL_GAME_OOS_DETECTED).changed);
    CHECK((!oos.update(false, 0, 0).changed && oos.flags() == 0));  // its end says nothing

    anvil_game::WarTracker t;
    CHECK(t.find(1, 1) == nullptr);
    auto c = t.update(1, {war(1, "a")});  // the baseline
    CHECK((c.started.empty() && c.ended.empty() && t.find(1, 1) != nullptr && t.find(2, 1) == nullptr));
    c = t.update(1, {war(1, "a"), war(2, "b")});
    CHECK((c.started.size() == 1 && c.started[0].name == "b" && c.ended.empty()));
    c = t.update(1, {war(2, "b")});
    CHECK((c.ended.size() == 1 && c.ended[0].name == "a" && c.started.empty()));
    c = t.update(2, {war(3, "c")});  // another session: a new baseline
    CHECK((c.started.empty() && c.ended.empty()));

    anvil_game::OwnerTracker owners;
    CHECK((!owners.known(1) && owners.update(1, {0, 10, 20, 30}).empty() && owners.known(1)));  // the baseline
    auto changed = owners.update(1, {0, 10, 21, 30});
    CHECK((changed.size() == 1 && changed[0].province == 2 && changed[0].owner == 21 && changed[0].previous == 20));
    CHECK(owners.update(1, {0, 10, 21, 30}).empty());
    CHECK(owners.update(1, {0, 10, 21, 30, 40}).empty());  // another length: a new baseline
    changed = owners.update(1, {0, 11, 21, 30, 41});
    CHECK((changed.size() == 2 && changed[0].province == 1 && changed[1].province == 4));
    CHECK((owners.update(2, {0, 12, 22, 32, 42}).empty() && owners.known(2) && !owners.known(1)));  // another session
}

TEST_CASE("anvil-game: a new war at a reused address (anvil#538)", "[anvil_game_plugin_tests]") {
    const auto tag = [](const char* text) {
        AnvilGameTag t{};
        std::memcpy(t.text, text, 3);
        return t;
    };
    const auto war = [&](uint64_t id, std::int32_t start, const char* attacker, const char* defender,
                         const char* name) {
        anvil_game::WarSeen w;
        w.id = id;
        w.start = start;
        w.attacker = tag(attacker);
        w.defender = tag(defender);
        w.name = name;
        return w;
    };
    const std::int32_t day = 24;
    const std::int32_t start = anvil_game::kUnsetDate + 1718 * 365 * day;
    anvil_game::WarTracker t;
    auto c = t.update(1, {war(0x1000, start, "RUS", "SWE", "old")});  // the baseline
    CHECK((c.started.empty() && c.ended.empty()));
    c = t.update(1, {war(0x1000, start, "RUS", "SWE", "old")});  // the same war the next day
    CHECK((c.started.empty() && c.ended.empty()));

    // The same address and sides, another start date: the old war ended, a new one started.
    c = t.update(1, {war(0x1000, start + 30 * day, "RUS", "SWE", "new")});
    CHECK((c.ended.size() == 1 && c.ended[0].name == "old" && c.ended[0].start == start));
    CHECK((c.started.size() == 1 && c.started[0].name == "new" && c.started[0].id == 0x1000));

    // The same address and start date, another attacker; then another defender.
    c = t.update(1, {war(0x1000, start + 30 * day, "POL", "SWE", "attacker")});
    CHECK((c.ended.size() == 1 && c.ended[0].name == "new" && c.started.size() == 1 &&
          c.started[0].name == "attacker"));
    c = t.update(1, {war(0x1000, start + 30 * day, "POL", "DAN", "defender")});
    CHECK((c.ended.size() == 1 && c.ended[0].name == "attacker" && c.started.size() == 1 &&
          c.started[0].name == "defender"));

    // Only the name changed: the same war, nothing reported.
    c = t.update(1, {war(0x1000, start + 30 * day, "POL", "DAN", "renamed")});
    CHECK((c.started.empty() && c.ended.empty()));

    const anvil_game::WarSeen a = war(0x1000, start, "RUS", "SWE", "a");
    CHECK(anvil_game::same_war(a, war(0x1000, start, "RUS", "SWE", "b")));
    CHECK(!anvil_game::same_war(a, war(0x2000, start, "RUS", "SWE", "a")));
    CHECK(!anvil_game::same_war(a, war(0x1000, start + day, "RUS", "SWE", "a")));
    CHECK(!anvil_game::same_war(a, war(0x1000, start, "SWE", "SWE", "a")));
    CHECK(!anvil_game::same_war(a, war(0x1000, start, "RUS", "RUS", "a")));
}

TEST_CASE("anvil-game: the crash note names a province ID past the map and an idea loop on the stack", "[anvil_game_plugin_tests]") {
    namespace ch = anvil_game::crash_hints;
    constexpr std::uint32_t kSize = 0x2E10;
    constexpr std::int64_t kCount = 4942;  // vanilla: provinces 1 to 4941
    const std::uintptr_t array = 0x46300000020;  // never read: only the address is compared
    const std::uintptr_t begin = 0x10000;
    const std::uintptr_t end = begin + kCount * 8;
    std::memcpy(g_note_root + 0x100, &begin, 8);
    std::memcpy(g_note_root + 0x108, &end, 8);
    std::memcpy(g_note_root + 0x200, &array, 8);
    g_note_global = reinterpret_cast<std::uintptr_t>(g_note_root);
    ch::ProvinceLayout l;
    l.root = reinterpret_cast<std::uintptr_t>(&g_note_global);
    l.provinces = 0x100;
    l.provinces_end = 0x108;
    l.pointer_shift = 3;
    l.province_array = 0x200;
    l.province_size = kSize;
    char out[4096];
    const auto note = [&](const ch::Crash& c, std::uintptr_t base = 0, std::uintptr_t idea = 0) {
        return std::string(out, ch::write_note(l, base, idea, c, &note_test_read, out, sizeof out));
    };
    ch::Crash c;
    c.access_violation = true;
    // anvil#426: owns = 5075 reads the owner at +0x468 of an entry past the map.
    c.address = array + 5075 * kSize + 0x468;
    std::string text = note(c);
    CHECK(text.find("The game read 0x46303912BB8, where the entry of province 5075 would be (0x468 into it), "
                    "but this map has provinces 1 to 4941.\n") == 0);
    CHECK((text.find("(such as owns = 5075)") != std::string::npos && text.find("anvil#426") != std::string::npos));
    CHECK(text.back() == '\n');
    c.write = true;
    CHECK(note(c).find("The game wrote to 0x") == 0);
    c.write = false;
    // The first entry past the map, and one before the array (a negative ID).
    CHECK(ch::province_entry(array, kCount, kSize, array + kCount * kSize).id == kCount);
    const ch::ProvinceEntry before = ch::province_entry(array, kCount, kSize, array - 8);
    CHECK((before.found && before.id == -1 && before.offset == kSize - 8));
    CHECK(ch::province_entry(array, kCount, kSize, array - ch::kReach * kSize).id == -ch::kReach);
    // Inside the map, or farther than kReach entries: nothing.
    for (const std::uintptr_t a : {array + 100 * kSize + 8, array + 0x10, array + (kCount + ch::kReach) * kSize,
                                   array - ch::kReach * kSize - 1, std::uintptr_t{0x10}}) {
        c.address = a;
        CHECK((!ch::province_entry(array, kCount, kSize, a).found && note(c).empty()));
    }
    // Not an access violation, or no game root yet: nothing.
    c.address = array + 5075 * kSize;
    c.access_violation = false;
    CHECK(note(c).empty());
    c.access_violation = true;
    g_note_global = 0;
    CHECK(note(c).empty());
    g_note_global = reinterpret_cast<std::uintptr_t>(g_note_root);
    // A cut note stays within its buffer.
    CHECK(ch::write_note(l, 0, 0, c, &note_test_read, out, 10) == 10);

    // A DEP fault ran code there.
    c.execute = true;
    CHECK(note(c).find("The game ran code at 0x") == 0);
    c.execute = false;

    // From an older core, the idea loop's return address anywhere on the
    // stack, here a buffer standing in for it.
    const std::uintptr_t base = 0x7FF600000000, idea = base + 0x930FE4;
    std::vector<std::uintptr_t> stack(3000, 0);
    stack[2500] = idea;
    ch::Crash s;
    s.access_violation = true;
    s.address = 0x10;
    s.rsp = reinterpret_cast<std::uintptr_t>(stack.data()) + 3;  // rounded down to 8
    s.stack_high = reinterpret_cast<std::uintptr_t>(stack.data() + stack.size());
    text = note(s, base, idea);
    CHECK(text.find("The stack holds a return address of the loop that adds up a country's idea modifiers "
                    "(eu4.exe+0x930FE4, CalcTechAndIdeaModifiers), maybe left over from an earlier call.\n") == 0);
    CHECK(text.find("active_idea_groups") != std::string::npos);
    stack[2500] = 0;
    CHECK(note(s, base, idea).empty());
    // Below rsp it does not count, and an unknown address looks for nothing.
    stack[0] = idea;
    s.rsp = reinterpret_cast<std::uintptr_t>(stack.data() + 1);
    CHECK(note(s, base, idea).empty());
    stack[1] = idea;
    CHECK((note(s, base, 0).empty() && !note(s, base, idea).empty()));

    // anvil#603: with the core's unwound frames, a copy left on the stack
    // by an earlier call does not count; a frame does.
    std::uintptr_t frames[] = {base + 0x100000, base + 0x200000, base + 0x300000};
    s.frames_known = true;
    s.frames = frames;
    s.frame_count = 3;
    CHECK(note(s, base, idea).empty());
    frames[1] = idea;
    CHECK(note(s, base, idea).find("The crashed call came from the loop that adds up a country's idea modifiers "
                                   "(eu4.exe+0x930FE4, CalcTechAndIdeaModifiers).\n") == 0);
    s.frame_count = 1;  // the walk ended before it
    CHECK(note(s, base, idea).empty());
    s.frames = nullptr;
    s.frame_count = 0;
    CHECK(note(s, base, idea).empty());
    // The loop's own read of an idea past the group's end: rip is in the loop.
    for (const std::uintptr_t rip : {idea - ch::kIdeaLoopCall, idea - 9, idea - 1}) {
        s.rip = rip;
        CHECK(note(s, base, idea).find("The crash is in the loop that adds up a country's idea modifiers "
                                       "(eu4.exe+0x930FE4, CalcTechAndIdeaModifiers).\n") == 0);
    }
    s.rip = idea;
    CHECK(note(s, base, idea).empty());
    s.rip = idea - 1;
    CHECK(note(s, base, 0).empty());

    // The crash as each core's scope gives it: 1.25 the stack, 1.26 the
    // exception, 1.27 the frames, each read only when the size covers it.
    CONTEXT context{};
    context.Rip = base + 0x100000;
    context.Rsp = reinterpret_cast<std::uintptr_t>(stack.data() + 1);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
    record.NumberParameters = 2;
    record.ExceptionInformation[0] = 8;
    record.ExceptionInformation[1] = 0x10;
    std::uintptr_t unwound[] = {base + 0x100000, base + 0x200000};
    AnvilControlCrashScope scope{sizeof(AnvilControlCrashScope), &context, 0, s.stack_high, &record, unwound, 2};
    ch::Crash got;
    CHECK((ch::crash_from_scope(&scope, got) && got.rip == context.Rip && got.rsp == context.Rsp &&
          got.stack_high == s.stack_high && got.access_violation && got.execute && !got.write &&
          got.address == 0x10 && got.frames_known && got.frames == unwound && got.frame_count == 2));
    // stack[1] still holds a copy of the loop's return address: with the frames it does not count.
    CHECK(note(got, base, idea).empty());
    scope.size = offsetof(AnvilControlCrashScope, frames);  // 1.26
    CHECK((ch::crash_from_scope(&scope, got) && got.access_violation && !got.frames_known));
    CHECK(note(got, base, idea).find("maybe left over from an earlier call") != std::string::npos);
    scope.size = offsetof(AnvilControlCrashScope, exception);  // 1.25
    CHECK((ch::crash_from_scope(&scope, got) && !got.access_violation && got.rsp == context.Rsp));
    scope.size = offsetof(AnvilControlCrashScope, stack_high);  // too short
    CHECK(!ch::crash_from_scope(&scope, got));
    scope.size = sizeof(AnvilControlCrashScope);
    scope.context = nullptr;
    CHECK((!ch::crash_from_scope(&scope, got) && !ch::crash_from_scope(nullptr, got)));
    scope.context = &context;
    scope.frames = nullptr;  // a core with no frames to give
    CHECK((ch::crash_from_scope(&scope, got) && got.frames_known && got.frame_count == 0));
}

TEST_CASE("anvil-game: the work queue", "[anvil_game_plugin_tests]") {
    anvil_game::WorkQueue q;
    static std::vector<int> ran;
    ran.clear();
    static anvil_game::WorkQueue* queue = &q;
    q.push([](void* c) { ran.push_back(static_cast<int>(reinterpret_cast<intptr_t>(c))); }, reinterpret_cast<void*>(1));
    // Work queued by work waits for the next run.
    q.push([](void*) {
        ran.push_back(2);
        queue->push([](void*) { ran.push_back(3); }, nullptr);
    }, nullptr);
    CHECK((q.pending() == 2 && q.run() == 2 && (ran == std::vector<int>{1, 2}) && q.pending() == 1));
    CHECK((q.run() == 1 && (ran == std::vector<int>{1, 2, 3}) && q.run() == 0));

    // An item that throws: the others still run, each once, and none of
    // them runs again after the next push.
    ran.clear();
    q.push([](void*) { ran.push_back(4); }, nullptr);
    q.push([](void*) { throw std::runtime_error("a plugin's work item"); }, nullptr);
    q.push([](void*) { ran.push_back(5); }, nullptr);
    std::size_t failed = 0;
    CHECK((q.run(&failed) == 3 && failed == 1 && (ran == std::vector<int>{4, 5})));
    q.push([](void*) { ran.push_back(6); }, nullptr);
    CHECK((q.pending() == 1 && q.run(&failed) == 1 && failed == 0 && (ran == std::vector<int>{4, 5, 6})));
    CHECK(q.run() == 0);
}

TEST_CASE("anvil-game: the restart's rules (ADR 0012)", "[anvil_game_plugin_tests]") {
    using anvil_game::RestartAction;
    using anvil_game::RestartState;
    constexpr uint32_t kClose = ANVIL_GAME_RESTART_CLOSE_CAMPAIGN;
    RestartState menu;
    menu.ready = menu.front_end = menu.main_menu = true;
    RestartState campaign;
    campaign.ready = campaign.session = true;
    campaign.number = 4;
    RestartState multiplayer = campaign;
    multiplayer.multiplayer = true;
    RestartState loading;  // neither a session nor the front end
    loading.ready = true;

    // At the call.
    CHECK((anvil_game::check_restart(menu, 0) == ANVIL_OK && anvil_game::check_restart(menu, kClose) == ANVIL_OK));
    CHECK(anvil_game::check_restart(RestartState{}, 0) == ANVIL_ERROR_WRONG_PHASE);
    CHECK(anvil_game::check_restart(campaign, 0) == ANVIL_ERROR_WRONG_PHASE);
    CHECK(anvil_game::check_restart(campaign, kClose) == ANVIL_OK);
    CHECK(anvil_game::check_restart(multiplayer, kClose) == ANVIL_ERROR_WRONG_PHASE);
    CHECK(anvil_game::check_restart(menu, 0x2) == ANVIL_ERROR_INVALID_ARGUMENT);

    // The front end: the flags in the first frame.
    anvil_game::RestartRequests r;
    CHECK((!r.busy() && r.step(menu, 0).action == RestartAction::None));
    r.ask(0, "overlay");
    CHECK(r.busy());
    auto step = r.step(menu, 0);
    CHECK((step.action == RestartAction::ApplicationFlags && step.caller == "overlay" && !r.busy()));
    RestartState setup = menu;  // the nation selection
    setup.main_menu = false;
    r.ask(0, "overlay");
    CHECK(r.step(setup, 0).action == RestartAction::ApplicationFlags);

    // Checked again in the frame it acts in: a campaign that started meanwhile is not closed.
    r.ask(0, "overlay");
    step = r.step(campaign, 0);
    CHECK((step.action == RestartAction::Dropped && !r.busy()));
    r.ask(kClose, "overlay");
    CHECK(r.step(multiplayer, 0).action == RestartAction::Dropped);
    r.ask(kClose, "overlay");
    CHECK(r.step(RestartState{}, 0).action == RestartAction::Dropped);

    // A campaign: the game's Exit to Menu, then nothing while it runs.
    r.ask(kClose, "overlay");
    CHECK((r.step(campaign, 0).action == RestartAction::Resign && r.busy()));
    CHECK(r.step(campaign, 0).action == RestartAction::None);
    // A later call while it is under way changes nothing.
    r.ask(0, "other");
    // With a plugin that returns to the menu: the flags after 30 frames of the main menu.
    CHECK(r.step(loading, 1000).action == RestartAction::None);
    for (uint32_t i = 1; i < anvil_game::kRestartMenuFrames; ++i) CHECK(r.step(menu, 1000).action == RestartAction::None);
    step = r.step(menu, 1000);
    CHECK((step.action == RestartAction::ApplicationFlags && step.caller == "overlay" && !r.busy()));

    // A frame off the main menu starts the count again.
    r.ask(kClose, "overlay");
    CHECK(r.step(campaign, 0).action == RestartAction::Resign);
    for (uint32_t i = 0; i < 10; ++i) r.step(menu, 0);
    r.step(loading, 0);
    uint32_t frames = 0;
    while (r.step(menu, 0).action == RestartAction::None) ++frames;
    CHECK(frames == anvil_game::kRestartMenuFrames - 1);

    // The game does not leave the campaign: the flag is taken back.
    r.ask(kClose, "overlay");
    CHECK(r.step(campaign, 0).action == RestartAction::Resign);
    for (uint32_t i = 0; i < anvil_game::kRestartResignFrames; ++i) CHECK(r.step(campaign, 0).action == RestartAction::None);
    CHECK((r.step(campaign, 0).action == RestartAction::ClearResign && !r.busy()));

    // Another session, a session before the menu, no menu in time: dropped.
    RestartState other = campaign;
    other.number = 5;
    r.ask(kClose, "overlay");
    r.step(campaign, 0);
    CHECK(r.step(other, 0).action == RestartAction::Dropped);
    r.ask(kClose, "overlay");
    r.step(campaign, 0);
    r.step(loading, 0);
    CHECK(r.step(other, 0).action == RestartAction::Dropped);
    r.ask(kClose, "overlay");
    r.step(campaign, 0);
    r.step(loading, 5000);
    CHECK(r.step(menu, 5000 + anvil_game::kRestartMenuMs + 1).action == RestartAction::Dropped);

    // Neither a session nor the front end for too long.
    r.ask(0, "overlay");
    for (uint32_t i = 0; i < anvil_game::kRestartWaitFrames; ++i) CHECK(r.step(loading, 0).action == RestartAction::None);
    CHECK(r.step(loading, 0).action == RestartAction::Dropped);

    r.ask(0, "overlay");
    r.cancel();
    CHECK(!r.busy());
}

TEST_CASE("anvil-game: supports answers for this build's symbols (ADR 0024)", "[anvil_game_plugin_tests]") {
    // The commands: a type under its own number, while this build declares it.
    FakeCommands game;
    for (uint32_t type = ANVIL_GAME_COMMANDS_CAN_DRILL; type <= ANVIL_GAME_COMMANDS_CAN_SUPPRESS_AREA; ++type) {
        CHECK(anvil_game::command_supported(game, type));
    }
    // The fake declares any number; supports only knows the types.
    CHECK((!anvil_game::command_supported(game, 0) && !anvil_game::command_supported(game, 10) &&
          !anvil_game::command_supported(game, 0xFF) && !anvil_game::command_supported(game, 0x102)));
    game.absent = ANVIL_GAME_COMMAND_SIEGE_AREA;
    CHECK((!anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_SIEGE_AREA) &&
          anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_SUPPRESS_AREA)));
    // Sea and coast: EXPLORE and the region read.
    CHECK((anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE_SEA) &&
          anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE_COAST)));
    game.regions_present = false;
    CHECK((!anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE_SEA) &&
          !anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE_COAST) &&
          anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE)));
    game.regions_present = true;
    game.absent = ANVIL_GAME_COMMAND_EXPLORE;
    CHECK((!anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE_SEA) &&
          !anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE_COAST)));

    // The province flags: the world has them all, or is not there.
    CHECK((anvil_game::province_flag_supported(ANVIL_GAME_WORLD_CAN_PROVINCE_HRE) &&
          anvil_game::province_flag_supported(ANVIL_GAME_WORLD_CAN_PROVINCE_STATE) &&
          !anvil_game::province_flag_supported(0) && !anvil_game::province_flag_supported(5)));

    // The events: the session's own always, the others with their symbols.
    using anvil_game::event_supported;
    const anvil_game::EventSymbols none;
    for (const uint32_t e : {ANVIL_GAME_CAN_EVENT_READY, ANVIL_GAME_CAN_EVENT_FRAME, ANVIL_GAME_CAN_EVENT_SESSION,
                             ANVIL_GAME_CAN_EVENT_MAIN_MENU, ANVIL_GAME_CAN_EVENT_DAY, ANVIL_GAME_CAN_EVENT_MONTH,
                             ANVIL_GAME_CAN_EVENT_YEAR}) {
        CHECK(event_supported(none, e));
    }
    CHECK((!event_supported(none, ANVIL_GAME_CAN_EVENT_OOS) && !event_supported(none, ANVIL_GAME_CAN_EVENT_PLAYER) &&
          !event_supported(none, ANVIL_GAME_CAN_EVENT_WAR) && !event_supported(none, ANVIL_GAME_CAN_EVENT_PENDING)));
    CHECK(!event_supported(none, ANVIL_GAME_CAN_EVENT_PROVINCE_OWNER));
    CHECK((!event_supported(none, ANVIL_GAME_CAN_EVENT_SAVE) && !event_supported(none, ANVIL_GAME_CAN_EVENT_LOAD)));
    CHECK(!event_supported(none, ANVIL_GAME_CAN_EVENT_PEACE));
    CHECK((!event_supported(none, 0) && !event_supported(none, 16)));
    // The save and load hooks, each on its own.
    anvil_game::EventSymbols hooks;
    hooks.saves = true;
    CHECK((event_supported(hooks, ANVIL_GAME_CAN_EVENT_SAVE) && !event_supported(hooks, ANVIL_GAME_CAN_EVENT_LOAD)));
    hooks.saves = false;
    hooks.loads = true;
    CHECK((!event_supported(hooks, ANVIL_GAME_CAN_EVENT_SAVE) && event_supported(hooks, ANVIL_GAME_CAN_EVENT_LOAD) &&
          !event_supported(hooks, ANVIL_GAME_CAN_EVENT_PLAYER)));
    // The peace hook tells only with the world, whose tags and wars it reads.
    hooks.peace = true;
    CHECK(!event_supported(hooks, ANVIL_GAME_CAN_EVENT_PEACE));
    hooks.world = true;
    CHECK(event_supported(hooks, ANVIL_GAME_CAN_EVENT_PEACE));
    anvil_game::EventSymbols world;
    world.world = true;
    CHECK((event_supported(world, ANVIL_GAME_CAN_EVENT_PLAYER) && event_supported(world, ANVIL_GAME_CAN_EVENT_PROVINCE_OWNER) &&
          !event_supported(world, ANVIL_GAME_CAN_EVENT_WAR) &&
          !event_supported(world, ANVIL_GAME_CAN_EVENT_PENDING) && !event_supported(world, ANVIL_GAME_CAN_EVENT_OOS)));
    // A war list or a pending list without the world publishes nothing.
    anvil_game::EventSymbols lists;
    lists.wars = lists.pending = true;
    CHECK((!event_supported(lists, ANVIL_GAME_CAN_EVENT_WAR) && !event_supported(lists, ANVIL_GAME_CAN_EVENT_PENDING)));
    lists.world = lists.oos = true;
    CHECK((event_supported(lists, ANVIL_GAME_CAN_EVENT_WAR) && event_supported(lists, ANVIL_GAME_CAN_EVENT_PENDING) &&
          event_supported(lists, ANVIL_GAME_CAN_EVENT_OOS)));
}

}  // namespace anvil_game_tests
