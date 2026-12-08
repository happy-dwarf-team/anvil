// The main of every unit test program: Catch2, with the program's own
// arguments in front of Catch2's.
//
//   anvil_x_tests <own arguments...> [--] [Catch2 options and test names]
//
// The own arguments are the leading ones that do not start with '-' (paths the
// CMake test passes); "--" ends them when a test name comes next. A program
// that is also a helper process (a child the test starts, a report for CI)
// registers its mode with ANVIL_TEST_MODE; it sees the whole command line first.
#include "sequence.hpp"
#include "harness.hpp"

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_case_info.hpp>
#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include <algorithm>
#include <cstdio>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

namespace anvil_test {
namespace {

std::vector<char*> g_args;
std::vector<int (*)(int, char**)>& modes() {
    static std::vector<int (*)(int, char**)> list;
    return list;
}
bool g_skipped = false;
std::string g_skip;  // a Catch2 skip inside a sequence's case, raised again in its TEST_CASE

}  // namespace

int argc() { return static_cast<int>(g_args.size()) - 1; }
char** argv() { return g_args.data(); }

ModeRegistration::ModeRegistration(int (*mode)(int, char**)) { modes().push_back(mode); }

void guarded(const std::function<void()>& body) {
    try {
        body();
    } catch (const Catch::TestSkipException&) {
        g_skip = "skipped inside the case";
    } catch (const Catch::TestFailureException&) {
        // A REQUIRE failed and was reported: the case ends, the sequence goes on.
    } catch (const std::exception& e) {
        FAIL_CHECK("exception: " << e.what());
    } catch (...) {
        FAIL_CHECK("an exception that is not a std::exception");
    }
}

Steps::Steps(std::function<Sequence()> make, std::initializer_list<const char*> names) : make_(std::move(make)) {
    for (const char* name : names) names_.emplace_back(name);
}

size_t Steps::index(std::string_view name) const {
    for (size_t i = 0; i < names_.size(); ++i) {
        if (names_[i] == name) return i;
    }
    return names_.size();
}

void Steps::step(const char* name) {
    const size_t want = index(name);
    // FAIL, not REQUIRE: a passing REQUIRE would count as an assertion of every case.
    if (want >= names_.size()) FAIL("no case " << name << " in the sequence");
    if (!sequence_.started()) {
        sequence_ = make_();
        sequence_.resume();  // the setup before the first case
    }
    for (;;) {
        if (const std::exception_ptr error = sequence_.done() ? sequence_.error() : nullptr) {
            try {
                std::rethrow_exception(error);
            } catch (const std::exception& e) {
                FAIL("the sequence ended on an exception before this case: " << e.what());
            } catch (...) {
                FAIL("the sequence ended on an exception before this case");
            }
        }
        if (sequence_.done()) {
            if (sequence_.stop_code() == kStopSkipped || sequence_.stop_code() == 0) {
                SKIP("the sequence ended before this case (code " << sequence_.stop_code() << ")");
            }
            FAIL("the sequence stopped before this case (code " << sequence_.stop_code() << "): an earlier case failed");
        }
        const size_t at = index(sequence_.pending());
        // A yielded name missing from the list would read as "went past" and skip every case after it.
        if (at >= names_.size()) {
            FAIL("the sequence yields the case \"" << sequence_.pending() << "\", which its ANVIL_SEQUENCE list does not name");
        }
        if (at > want) SKIP("the sequence went past this case: its condition was false on this machine");
        g_skip.clear();
        sequence_.resume();  // this case (or one a filter left out) and the setup after it
        if (at == want) break;
    }
    if (!g_skip.empty()) SKIP(g_skip);
}

}  // namespace anvil_test

namespace {

// Keeps g_checks and g_failures, which some tests read (a log printed when a
// check failed), and notes a skipped case for the exit code.
class Counts : public Catch::EventListenerBase {
public:
    using EventListenerBase::EventListenerBase;
    void assertionEnded(const Catch::AssertionStats& stats) override {
        ++g_checks;
        if (!stats.assertionResult.isOk()) ++g_failures;
    }
    void testCaseEnded(const Catch::TestCaseStats& stats) override {
        if (stats.totals.testCases.skipped > 0) anvil_test::g_skipped = true;
    }
};
CATCH_REGISTER_LISTENER(Counts)

}  // namespace

int main(int argc, char** argv) {
    for (const auto mode : anvil_test::modes()) {
        const int code = mode(argc, argv);
        if (code >= 0) return code;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // a crash keeps what came before
    int i = 1;
    anvil_test::g_args.push_back(argv[0]);
    // The test's own arguments: all before a `--`, or without one the leading ones
    // that are not options (-userdir=<folder> needs the `--`).
    const bool separated = std::find_if(argv + 1, argv + argc, [](const char* a) {
                               return std::string_view(a) == "--";
                           }) != argv + argc;
    while (i < argc && std::string_view(argv[i]) != "--" && (separated || argv[i][0] != '-'))
        anvil_test::g_args.push_back(argv[i++]);
    if (i < argc && std::string_view(argv[i]) == "--") ++i;
    anvil_test::g_args.push_back(nullptr);  // argv()[argc()] is null, as in a main
    std::vector<char*> rest{argv[0]};
    for (; i < argc; ++i) rest.push_back(argv[i]);

    Catch::Session session;
    session.configData().runOrder = Catch::TestRunOrder::Declared;
    if (const int bad = session.applyCommandLine(static_cast<int>(rest.size()), rest.data())) return bad;
    const int failed = session.run();
    // CTest shows a program with a skipped case as skipped (SKIP_RETURN_CODE),
    // unless a case failed.
    return failed == 0 && anvil_test::g_skipped ? anvil_test::kSkipReturnCode : failed;
}
