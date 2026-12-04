// Test cases that share the state of one function, run in its order.
//
// Most test cases stand alone (TEST_CASE). Some share what a function builds
// before them: a plugin loaded into a fake game, a started session, a log. That
// function is a sequence: a coroutine that runs its setup and its cases in the
// order they are written, once, and stops at each case's `co_yield "name"`. Each
// case is a TEST_CASE that resumes the sequence once, so Catch2 counts, reports,
// filters and skips it like any other:
//
//     anvil_test::Sequence loaded_plugin() {
//         Plugin& p = load();                                // setup, kept alive in the frame
//         co_yield "the plugin answers";
//         anvil_test::guarded([&] { CHECK(p.answer() == 42); });
//         if (!p.loaded()) co_return anvil_test::kStopFailed;   // the cases after it fail
//         co_yield "the plugin stops";
//         anvil_test::guarded([&] { CHECK(p.stop()); });
//         co_return 0;
//     }
//     ANVIL_SEQUENCE(loaded_plugin_steps, loaded_plugin(), "the plugin answers", "the plugin stops");
//     TEST_CASE("the plugin answers") { loaded_plugin_steps.step("the plugin answers"); }
//     TEST_CASE("the plugin stops") { loaded_plugin_steps.step("the plugin stops"); }
//
// The setup before a case runs inside that case, so its checks count there.
// Cases run in their written order (the main sets --order decl). Choosing one
// case on the command line runs the ones before it too, inside it.
#pragma once

#include <catch2/catch_test_macros.hpp>

#include <coroutine>
#include <exception>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace anvil_test {

// What a sequence's co_return says to the cases it did not reach.
inline constexpr int kStopFailed = 1;    // an earlier case failed: they fail
inline constexpr int kStopSkipped = 77;  // this machine cannot run them: they are skipped

class Sequence {
public:
    struct promise_type {
        const char* yielded = nullptr;
        int stop = 0;
        std::exception_ptr error;

        Sequence get_return_object() { return Sequence(std::coroutine_handle<promise_type>::from_promise(*this)); }
        std::suspend_always initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        std::suspend_always yield_value(const char* name) noexcept {
            yielded = name;
            return {};
        }
        void return_value(int code) noexcept { stop = code; }
        void unhandled_exception() noexcept { error = std::current_exception(); }
    };

    Sequence() = default;
    Sequence(Sequence&& other) noexcept : handle_(std::exchange(other.handle_, {})) {}
    Sequence& operator=(Sequence&& other) noexcept {
        if (this != &other) {
            reset();
            handle_ = std::exchange(other.handle_, {});
        }
        return *this;
    }
    Sequence(const Sequence&) = delete;
    Sequence& operator=(const Sequence&) = delete;
    // Never destroyed before the process ends: a case's lambda may have handed
    // the frame's objects to code that outlives the case (a plugin, a hook).
    ~Sequence() = default;

    bool started() const { return handle_ && started_; }
    bool done() const { return handle_ && handle_.done(); }
    // The case the sequence stopped before, or null when it ended.
    const char* pending() const { return done() ? nullptr : handle_.promise().yielded; }
    int stop_code() const { return handle_.promise().stop; }
    std::exception_ptr error() const { return handle_.promise().error; }
    void resume() {
        started_ = true;
        handle_.promise().yielded = nullptr;
        handle_.resume();
    }

private:
    explicit Sequence(std::coroutine_handle<promise_type> handle) : handle_(handle) {}
    void reset() {
        if (handle_) handle_.destroy();
        handle_ = {};
    }
    std::coroutine_handle<promise_type> handle_;
    bool started_ = false;
};

// A case's body: an exception fails the case (with its text) and the sequence
// goes on, as a failed check would. A Catch2 skip or a failed REQUIRE ends only
// this case.
void guarded(const std::function<void()>& body);

// The steps of one sequence, in their written order.
class Steps {
public:
    Steps(std::function<Sequence()> make, std::initializer_list<const char*> names);
    // Runs the sequence up to and through the case `name`: the cases before it
    // first, if a filter left them out. A case the sequence went past (its
    // condition was false) is skipped; one it never reached fails or is skipped
    // as its co_return said.
    void step(const char* name);

private:
    size_t index(std::string_view name) const;
    std::function<Sequence()> make_;
    std::vector<std::string> names_;
    Sequence sequence_;
};

}  // namespace anvil_test

#define ANVIL_SEQUENCE(steps, call, ...) \
    static ::anvil_test::Steps steps([] { return call; }, {__VA_ARGS__})
