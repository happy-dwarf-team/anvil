// Compiles what `anvil gen --split` writes for tests/fixtures/gen/symbols.toml
// (design §16): a source that includes only the sym/ headers it uses, linked
// with symbols.gen.cpp, sees the types, values and ids gen_compile.cpp checks
// in symbols.gen.hpp.
struct Root;  // types named in symbols.toml are declared before the headers

#include "sym/physfs_get_write_dir.gen.hpp"
#include "sym/root_and_date.gen.hpp"
#include "sym/speed_object.gen.hpp"

#include <anvil/anvil.hpp>

#include <cstdio>
#include <string_view>
#include <type_traits>

#ifdef ANVIL_SYMBOLS_FINGERPRINT
#error "the fingerprint export is in symbols.gen.cpp, not in the sym/ headers"
#endif

static_assert(std::is_same_v<decltype(sym::speed_object)::Signature, void*(void*)>);
static_assert(std::is_same_v<decltype(sym::physfs_get_write_dir)::Pointer, const char* (*)()>);
static_assert(std::is_base_of_v<anvil::Site, sym::Types::root_and_date>);
static_assert(sym::root_and_date.root == 0x233FE78 && sym::root_and_date.date_offset == 0x1DD0);
static_assert(std::is_same_v<decltype(sym::root)::Type, Root>);
static_assert(std::string_view(sym::root.value) == "root");
static_assert(std::string_view(sym::speed_object.symbol_name) == "speed_object");
// The constant is still a template argument: its id is the address of sym::ids::<name>.
static_assert(std::is_same_v<anvil::HookOf<sym::speed_object>, anvil::FunctionHook<void*(void*)>>);
static_assert(sym::speed_object.id.at == &sym::ids::speed_object);

int main() {
    int failures = 0;
    const auto expect = [&](anvil::SymbolId got, anvil::SymbolId want, const char* what) {
        if (got == want) return;
        std::printf("%s: id %u, expected %u\n", what, static_cast<unsigned>(got), static_cast<unsigned>(want));
        ++failures;
    };
    expect(sym::speed_object.id, 0, "speed_object");
    expect(sym::root_and_date.id, 3, "root_and_date");
    expect(sym::root.id, 3, "root");
    expect(sym::physfs_get_write_dir.id, 4, "physfs_get_write_dir");
    std::printf("%s\n", failures == 0 ? "gen --split: ids from symbols.gen.cpp as in symbols.toml" : "gen --split: FAILED");
    return failures == 0 ? 0 : 1;
}
