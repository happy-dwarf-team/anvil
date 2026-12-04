#include "world.hpp"

#include "session.hpp"

#include <windows.h>

#include <algorithm>
#include <bitset>
#include <cstring>

namespace anvil_game {

namespace {

constexpr std::size_t kMaxCores = 1024;        // a longer core vector is taken as garbage
constexpr std::int32_t kMaxBucketTags = 4096;  // likewise a bucket
constexpr std::size_t kMaxText = 65536;        // likewise a string
constexpr std::int32_t kMaxWars = 4096;        // likewise the running wars
constexpr std::int64_t kMaxProvinces = 65536;  // likewise the province array
constexpr std::size_t kMaxWarSide = 1024;      // likewise one side of a war
constexpr std::int32_t kMaxWarHistory = 100000;  // likewise a war's history list
constexpr std::int64_t kMaxModifiers = 65536;  // likewise the definitions
constexpr std::int32_t kMaxListed = 0x7FFF;  // the country list: a tag's country index is an int16

#ifdef ANVIL_GAME_COUNT_READS
GuardedReads g_reads;
#endif

bool read_raw(std::uintptr_t address, void* out, std::size_t size) {
#ifdef ANVIL_GAME_COUNT_READS
    ++g_reads.reads;
    g_reads.bytes += size;
#endif
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(address), size);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                                  : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

template <typename T>
bool read(std::uintptr_t address, T& out) {
    return read_raw(address, &out, sizeof(T));
}

// MSVC std::string: a 16-byte buffer or a pointer, its size at +0x10, its capacity at +0x18.
bool read_string(std::uintptr_t address, std::string& out) {
    unsigned char raw[0x20];
    if (!read_raw(address, raw, sizeof raw)) return false;
    std::uint64_t size = 0, capacity = 0;
    std::memcpy(&size, raw + 0x10, 8);
    std::memcpy(&capacity, raw + 0x18, 8);
    if (size > capacity || size > kMaxText) return false;
    if (capacity < 16) {
        out.assign(reinterpret_cast<const char*>(raw), static_cast<std::size_t>(size));
        return true;
    }
    std::uintptr_t data = 0;
    std::memcpy(&data, raw, 8);
    out.resize(static_cast<std::size_t>(size));
    return size == 0 || read_raw(data, out.data(), out.size());
}

std::uint8_t byte_of(std::uint64_t tag, std::uint32_t index) { return static_cast<std::uint8_t>(tag >> (8 * index)); }

// The tag's characters, or "" when its valid byte says no country.
AnvilGameTag tag_text(std::uint64_t tag, const WorldLayout& l) {
    AnvilGameTag out{};
    if (byte_of(tag, l.tag_valid) == 0) return out;
    for (std::uint32_t i = 0; i < 3 && byte_of(tag, i) != 0; ++i) out.text[i] = static_cast<char>(byte_of(tag, i));
    return out;
}

char upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }

// The first `count` characters of the stored tag against `text`, ignoring case, as _strnicmp.
bool same_tag(std::uint64_t tag, std::string_view text, std::uint32_t count) {
    for (std::uint32_t i = 0; i < count; ++i) {
        const char stored = static_cast<char>(byte_of(tag, i));
        const char wanted = i < text.size() ? text[i] : '\0';
        if (upper(stored) != upper(wanted)) return false;
        if (stored == '\0') return true;
    }
    return true;
}

bool read_root(const WorldLayout& l, std::uintptr_t& root) { return read(l.root, root) && root != 0; }

// Entries in the root's province vector, the dummy entry 0 included.
bool province_count(std::uintptr_t root, const WorldLayout& l, std::int64_t& count) {
    std::uintptr_t begin = 0, end = 0;
    if (!read(root + l.provinces, begin) || !read(root + l.provinces_end, end) || end < begin) return false;
    count = static_cast<std::int64_t>((end - begin) >> l.pointer_shift);
    return true;
}

// The entry of province `id`, checked by the ID it holds itself.
AnvilResult province_at(const WorldLayout& l, std::int32_t id, std::uintptr_t& province) {
    std::uintptr_t root = 0, array = 0;
    std::int64_t count = 0;
    if (!read_root(l, root) || !province_count(root, l, count)) return ANVIL_ERROR_INTERNAL;
    if (id < 1 || id >= count) return ANVIL_ERROR_NOT_FOUND;
    if (!read(root + l.province_array, array) || array == 0) return ANVIL_ERROR_INTERNAL;
    province = array + static_cast<std::uintptr_t>(id) * l.province_size;
    std::int32_t own_id = 0;
    return read(province + l.province_id, own_id) && own_id == id ? ANVIL_OK : ANVIL_ERROR_INTERNAL;
}

// The game's own lookup, walked here instead of called; the country is checked
// by the tag it holds itself.
AnvilResult country_at(const WorldLayout& l, std::string_view text, std::uintptr_t& country, std::uint64_t& own) {
    if (text.size() != 3) return ANVIL_ERROR_INVALID_ARGUMENT;
    for (const char c : text) {
        const bool alnum = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        if (!alnum) return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    std::uintptr_t db = 0;
    if (!read(l.countries_db, db) || db == 0) return ANVIL_ERROR_INTERNAL;
    const std::uintptr_t bucket = db + static_cast<std::uintptr_t>(tag_bucket(text, l.bucket_mask)) * l.bucket_stride;
    std::uintptr_t tags = 0;
    std::int32_t n = 0;
    if (!read(bucket + l.buckets, tags) || !read(bucket + l.bucket_count, n) || n < 0 || n > kMaxBucketTags) {
        return ANVIL_ERROR_INTERNAL;
    }
    std::uint64_t tag = 0;
    bool found = false;
    for (std::int32_t i = 0; i < n && !found; ++i) {
        if (!read(tags + static_cast<std::uintptr_t>(i) * 8, tag)) return ANVIL_ERROR_INTERNAL;
        found = same_tag(tag, text, l.compared);
    }
    if (!found) return ANVIL_ERROR_NOT_FOUND;
    const auto index = static_cast<std::int16_t>(tag >> l.country_index_shift);
    std::uintptr_t countries = 0;
    if (index < 0 || !read(db + l.countries, countries) || countries == 0 ||
        !read(countries + static_cast<std::uintptr_t>(index) * 8, country) || country == 0) {
        return ANVIL_ERROR_INTERNAL;
    }
    if (!read(country + l.country_tag, own) || !same_tag(own, text, 3)) return ANVIL_ERROR_INTERNAL;
    return ANVIL_OK;
}

// The root's array of running wars and its count.
AnvilResult war_range(const WorldLayout& l, std::uintptr_t& wars, std::int32_t& count) {
    if (l.wars == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t root = 0;
    if (!read_root(l, root) || !read(root + l.wars, wars) || !read(root + l.war_count, count) || count < 0 ||
        count > kMaxWars || (count > 0 && wars == 0)) {
        return ANVIL_ERROR_INTERNAL;
    }
    return ANVIL_OK;
}

// `id` among the running wars: an id from a plugin is never read before this.
// The array is compared a block at a time up to the war, so a lookup copies
// only the entries before it and allocates nothing.
AnvilResult war_at(const WorldLayout& l, std::uint64_t id) {
    std::uintptr_t wars = 0;
    std::int32_t count = 0;
    if (const AnvilResult r = war_range(l, wars, count); r != ANVIL_OK) return r;
    constexpr std::int32_t kBlock = 64;
    std::uint64_t block[kBlock];
    for (std::int32_t at = 0; at < count; at += kBlock) {
        const std::int32_t n = (std::min)(kBlock, count - at);
        if (!read_raw(wars + static_cast<std::uintptr_t>(at) * 8, block, static_cast<std::size_t>(n) * 8)) {
            return ANVIL_ERROR_INTERNAL;
        }
        for (std::int32_t i = 0; i < n; ++i) {
            if (block[i] == id) return ANVIL_OK;
        }
    }
    return ANVIL_ERROR_NOT_FOUND;
}

// A UTF-8 sequence's length at `at`, 0 when none starts there.
std::size_t utf8_length(std::string_view text, std::size_t at) {
    const auto lead = static_cast<unsigned char>(text[at]);
    if (lead < 0x80) return 1;
    std::size_t length = 0;
    std::uint32_t code = 0, least = 0;
    if ((lead & 0xE0) == 0xC0) {
        length = 2, code = lead & 0x1F, least = 0x80;
    } else if ((lead & 0xF0) == 0xE0) {
        length = 3, code = lead & 0x0F, least = 0x800;
    } else if ((lead & 0xF8) == 0xF0) {
        length = 4, code = lead & 0x07, least = 0x10000;
    } else {
        return 0;
    }
    if (at + length > text.size()) return 0;
    for (std::size_t i = 1; i < length; ++i) {
        const auto next = static_cast<unsigned char>(text[at + i]);
        if ((next & 0xC0) != 0x80) return 0;
        code = (code << 6) | (next & 0x3F);
    }
    if (code < least || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return 0;
    return length;
}

bool valid_utf8(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const std::size_t length = utf8_length(text, i);
        if (length == 0) return false;
        i += length;
    }
    return true;
}

}  // namespace

#ifdef ANVIL_GAME_COUNT_READS
GuardedReads guarded_reads() { return g_reads; }
#endif

namespace {

// How many definitions there are: the types a modifier can be asked for.
bool definition_range(const WorldLayout& l, std::uintptr_t& begin, std::int64_t& count) {
    std::uintptr_t end = 0;
    if (!read(l.definitions, begin) || !read(l.definitions_end, end) || begin == 0 || end < begin ||
        l.definition_size == 0 || (end - begin) % l.definition_size != 0) {
        return false;
    }
    count = static_cast<std::int64_t>((end - begin) / l.definition_size);
    return count <= kMaxModifiers;
}

using ModifierValueFn = std::int32_t* (*)(const void* modifier, std::int32_t* out, std::int32_t type);

bool call_modifier_value(std::uintptr_t function, std::uintptr_t modifier, std::int32_t id, std::int32_t& value) {
    __try {
        reinterpret_cast<ModifierValueFn>(function)(reinterpret_cast<const void*>(modifier), &value, id);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                                  : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

AnvilResult modifier_value(const WorldLayout& l, std::uintptr_t modifier, std::int32_t id, std::int32_t& value) {
    std::uintptr_t begin = 0;
    std::int64_t count = 0;
    if (!definition_range(l, begin, count)) return ANVIL_ERROR_INTERNAL;
    if (id < 0 || id >= count) return ANVIL_ERROR_NOT_FOUND;  // the game's function does not check
    return call_modifier_value(l.modifier_value, modifier, id, value) ? ANVIL_OK : ANVIL_ERROR_INTERNAL;
}

}  // namespace

AnvilResult read_modifier_id(const WorldLayout& l, std::string_view key, std::int32_t& id) {
    if (l.modifier_value == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t begin = 0;
    std::int64_t count = 0;
    if (!definition_range(l, begin, count)) return ANVIL_ERROR_INTERNAL;
    std::string text;
    for (std::int64_t i = 0; i < count; ++i) {
        if (!read_string(begin + static_cast<std::uintptr_t>(i) * l.definition_size, text)) return ANVIL_ERROR_INTERNAL;
        if (text == key) {
            id = static_cast<std::int32_t>(i);
            return ANVIL_OK;
        }
    }
    return ANVIL_ERROR_NOT_FOUND;
}

AnvilResult read_country_modifier(const WorldLayout& l, std::string_view tag, std::int32_t id, std::int32_t& value) {
    if (l.modifier_value == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0;
    std::uint64_t own = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    const std::uintptr_t modifiers = country + l.country_modifiers;
    std::int32_t state = 0;
    if (!read(modifiers, state) || state == static_cast<std::int32_t>(l.calculating)) return ANVIL_ERROR_INTERNAL;
    return modifier_value(l, modifiers + l.country_total, id, value);
}

AnvilResult read_province_modifier(const WorldLayout& l, std::int32_t province, std::int32_t id, std::int32_t& value) {
    if (l.modifier_value == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t p = 0;
    if (const AnvilResult r = province_at(l, province, p); r != ANVIL_OK) return r;
    return modifier_value(l, p + l.province_modifier, id, value);
}

std::uint32_t tag_bucket(std::string_view tag, std::uint32_t mask) {
    std::uint32_t sum = 0;
    for (std::size_t i = 0; i < 3 && i < tag.size(); ++i) sum += static_cast<unsigned char>(upper(tag[i]));
    return sum & mask;
}

std::string game_text_to_utf8(std::string_view text) {
    if (valid_utf8(text)) return std::string(text);
    // 0x80-0x9F of Windows-1252; its five unassigned bytes stay C1 controls.
    static constexpr char16_t kHigh[32] = {0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                                           0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
                                           0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                                           0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178};
    std::string out;
    out.reserve(text.size() * 2);
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == 0xA7) {  // a colour code: § and the character after it are not displayed
            ++i;
            continue;
        }
        const char32_t code = c >= 0x80 && c < 0xA0 ? kHigh[c - 0x80] : c;
        if (code < 0x80) {
            out += static_cast<char>(code);
        } else if (code < 0x800) {
            out += static_cast<char>(0xC0 | (code >> 6));
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else {
            out += static_cast<char>(0xE0 | (code >> 12));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        }
    }
    return out;
}

bool game_text_is(std::string_view game, std::string_view name) {
    if (game == name) return true;
    const bool ascii = std::none_of(game.begin(), game.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; });
    return !ascii && game_text_to_utf8(game) == name;
}

std::size_t fit_utf8(std::string_view text, std::size_t capacity) {
    if (capacity == 0) return 0;
    std::size_t fits = 0;
    while (fits < text.size()) {
        const std::size_t length = utf8_length(text, fits);
        if (length == 0 || fits + length > capacity - 1) break;
        fits += length;
    }
    return fits;
}

std::int32_t read_province_limit(const WorldLayout& l) {
    std::uintptr_t root = 0;
    std::int64_t count = 0;
    if (!read_root(l, root) || !province_count(root, l, count) || count > INT32_MAX) return 0;
    return static_cast<std::int32_t>(count);
}

AnvilResult read_province(const WorldLayout& l, std::int32_t id, AnvilGameProvince& out) {
    std::uintptr_t p = 0;
    if (const AnvilResult r = province_at(l, id, p); r != ANVIL_OK) return r;
    std::uint64_t owner = 0, controller = 0;
    std::uintptr_t map_part = 0;
    if (!read(p + l.owner, owner) || !read(p + l.controller, controller) || !read(p + l.base_tax, out.base_tax) ||
        !read(p + l.base_production, out.base_production) || !read(p + l.base_manpower, out.base_manpower) ||
        !read(p + l.static_part, map_part) || map_part == 0) {
        return ANVIL_ERROR_INTERNAL;
    }
    std::uint8_t land = 0, wasteland = 0, city = 0, empire = 0, coastal = 0;
    std::uintptr_t state = 0;
    if (!read(map_part + l.land_flags, land) || !read(map_part + l.wasteland_flags, wasteland) ||
        !read(map_part + l.coastal_flags, coastal) ||
        !read(p + l.city_flags, city) || !read(p + l.empire_flags, empire) || !read(p + l.country_state, state)) {
        return ANVIL_ERROR_INTERNAL;
    }
    out.id = id;
    out.owner = tag_text(owner, l);
    out.controller = tag_text(controller, l);
    out.flags = (((land >> l.land_bit) & 1) != 0 ? ANVIL_GAME_PROVINCE_LAND : 0u) |
                (((wasteland >> l.wasteland_bit) & 1) != 0 ? ANVIL_GAME_PROVINCE_WASTELAND : 0u) |
                (((city >> l.city_bit) & 1) != 0 ? ANVIL_GAME_PROVINCE_CITY : 0u) |
                (((empire >> l.empire_bit) & 1) != 0 ? ANVIL_GAME_PROVINCE_HRE : 0u) |
                ((coastal & l.coastal_mask) != 0 ? ANVIL_GAME_PROVINCE_COASTAL : 0u) |
                (state != 0 ? ANVIL_GAME_PROVINCE_STATE : 0u);
    out.values = 0;
    const auto value = [&](std::uint32_t offset, std::uint32_t bit, std::int32_t& field) {
        field = 0;
        if (offset == 0) return true;
        out.values |= bit;
        return read(p + offset, field);
    };
#define ANVIL_GAME_PROVINCE_VALUE(field, bit, symbol, offset) \
    if (!value(l.field, bit, out.field)) return ANVIL_ERROR_INTERNAL;
#include "values.inc"
#undef ANVIL_GAME_PROVINCE_VALUE
    if (l.local_autonomy != 0) {
        // As the province's local autonomy getter (province_local_autonomy) gives it: the stored value kept within
        // the minimum and the maximum, the maximum winning.
        std::int32_t minimum = 0, maximum = 0;
        if (!read(p + l.autonomy_minimum, minimum) || !read(p + l.autonomy_maximum, maximum)) {
            return ANVIL_ERROR_INTERNAL;
        }
        if (out.local_autonomy < minimum) out.local_autonomy = minimum;
        if (out.local_autonomy > maximum) out.local_autonomy = maximum;
    }
    return ANVIL_OK;
}

AnvilResult read_province_area(const WorldLayout& l, std::int32_t id, std::uint32_t map_part, std::uint32_t area,
                               std::uintptr_t& out) {
    std::uintptr_t p = 0;
    if (const AnvilResult r = province_at(l, id, p); r != ANVIL_OK) return r;
    std::uintptr_t part = 0;
    if (!read(p + map_part, part) || part == 0 || !read(part + area, out)) return ANVIL_ERROR_INTERNAL;
    return out != 0 ? ANVIL_OK : ANVIL_ERROR_NOT_FOUND;
}

AnvilResult read_province_name(const WorldLayout& l, std::int32_t id, std::string& utf8) {
    std::uintptr_t p = 0, map_part = 0;
    if (const AnvilResult r = province_at(l, id, p); r != ANVIL_OK) return r;
    std::string name;
    if (!read(p + l.static_part, map_part) || map_part == 0 || !read_string(map_part + l.name, name)) {
        return ANVIL_ERROR_INTERNAL;
    }
    utf8 = game_text_to_utf8(name);
    return ANVIL_OK;
}

AnvilResult read_province_cores(const WorldLayout& l, std::int32_t id, std::vector<AnvilGameTag>& out) {
    std::uintptr_t p = 0, cores = 0, cores_end = 0;
    if (const AnvilResult r = province_at(l, id, p); r != ANVIL_OK) return r;
    if (!read(p + l.cores, cores) || !read(p + l.cores + l.cores_end, cores_end)) return ANVIL_ERROR_INTERNAL;
    if (cores_end < cores || (cores_end - cores) % 8 != 0 || (cores_end - cores) / 8 > kMaxCores) {
        return ANVIL_ERROR_INTERNAL;
    }
    out.clear();
    for (std::uintptr_t at = cores; at < cores_end; at += 8) {
        std::uint64_t core = 0;
        if (!read(at, core)) return ANVIL_ERROR_INTERNAL;
        out.push_back(tag_text(core, l));
    }
    return ANVIL_OK;
}

AnvilResult read_country(const WorldLayout& l, std::string_view tag, AnvilGameCountry& out) {
    std::uintptr_t root = 0, country = 0;
    std::uint64_t own = 0;
    std::int64_t count = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    if (!read_root(l, root) || !province_count(root, l, count)) return ANVIL_ERROR_INTERNAL;
    std::int32_t capital = 0;
    if (!read(country + l.owned_count, out.province_count) || !read(country + l.capital, capital) ||
        out.province_count < 0 || out.province_count > count) {
        return ANVIL_ERROR_INTERNAL;
    }
    out.tag = tag_text(own, l);
    out.capital = capital >= 1 && capital < count ? capital : 0;
    out.flags = byte_of(own, l.tag_kind) == l.observer_kind ? ANVIL_GAME_COUNTRY_OBSERVER : 0u;
    out.values = 0;
    const auto value = [&](std::uint32_t offset, std::uint32_t bit, std::int32_t& field) {
        field = 0;
        if (offset == 0) return true;
        out.values |= bit;
        return read(country + offset, field);
    };
#define ANVIL_GAME_COUNTRY_VALUE(field, bit, symbol, offset) \
    if (!value(l.field, bit, out.field)) return ANVIL_ERROR_INTERNAL;
#include "values.inc"
#undef ANVIL_GAME_COUNTRY_VALUE
    return ANVIL_OK;
}

AnvilResult read_country_provinces(const WorldLayout& l, std::string_view tag, std::vector<std::int32_t>& out) {
    std::uintptr_t root = 0, country = 0, owned = 0;
    std::uint64_t own = 0;
    std::int64_t count = 0;
    std::int32_t n = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    if (!read_root(l, root) || !province_count(root, l, count) || !read(country + l.owned_count, n) ||
        !read(country + l.owned, owned) || n < 0 || n > count || (n > 0 && owned == 0)) {
        return ANVIL_ERROR_INTERNAL;
    }
    out.resize(static_cast<std::size_t>(n));
    if (n > 0 && !read_raw(owned, out.data(), out.size() * sizeof(std::int32_t))) return ANVIL_ERROR_INTERNAL;
    return ANVIL_OK;
}

// The game's own loop over every country (symbol country_list): its count,
// then each entry of the list, which holds its own tag, and the tag the
// index of its entry.
AnvilResult read_countries(const WorldLayout& l, std::uint32_t which, std::vector<AnvilGameTag>& out) {
    if (which != ANVIL_GAME_COUNTRIES_ALL && which != ANVIL_GAME_COUNTRIES_ON_MAP) return ANVIL_ERROR_INVALID_ARGUMENT;
    if (l.country_count == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t db = 0, list = 0;
    std::int32_t n = 0;
    if (!read(l.countries_db, db) || db == 0 || !read(db + l.country_count, n) || n < 0 || n > kMaxListed ||
        !read(db + l.countries, list) || (n > 0 && list == 0)) {
        return ANVIL_ERROR_INTERNAL;
    }
    std::vector<std::uintptr_t> countries(static_cast<std::size_t>(n));
    if (n > 0 && !read_raw(list, countries.data(), countries.size() * sizeof(std::uintptr_t))) {
        return ANVIL_ERROR_INTERNAL;
    }
    out.clear();
    out.reserve(countries.size());
    for (std::size_t i = 0; i < countries.size(); ++i) {
        std::uint64_t own = 0;
        if (countries[i] == 0 || !read(countries[i] + l.country_tag, own) ||
            static_cast<std::int16_t>(own >> l.country_index_shift) != static_cast<std::int64_t>(i)) {
            return ANVIL_ERROR_INTERNAL;
        }
        // The observer, and the game's first entry, whose tag says no country.
        if (byte_of(own, l.tag_kind) == l.observer_kind || byte_of(own, l.tag_valid) == 0) continue;
        if (which == ANVIL_GAME_COUNTRIES_ON_MAP) {
            std::int32_t owned = 0;
            if (!read(countries[i] + l.owned_count, owned) || owned < 0) return ANVIL_ERROR_INTERNAL;
            if (owned == 0) continue;
        }
        out.push_back(tag_text(own, l));
    }
    return ANVIL_OK;
}

// ---- province owners (1.29.0) -------------------------------------------------------

AnvilResult read_province_owners(const WorldLayout& l, std::vector<std::uint64_t>& owners) {
    std::uintptr_t root = 0, array = 0;
    std::int64_t count = 0;
    if (!read_root(l, root) || !province_count(root, l, count) || count < 2 || count > kMaxProvinces ||
        !read(root + l.province_array, array) || array == 0) {
        return ANVIL_ERROR_INTERNAL;
    }
    for (const std::int64_t id : {std::int64_t{1}, count / 2, count - 1}) {
        std::int32_t own_id = 0;
        if (!read(array + static_cast<std::uintptr_t>(id) * l.province_size + l.province_id, own_id) || own_id != id) {
            return ANVIL_ERROR_INTERNAL;
        }
    }
    owners.assign(static_cast<std::size_t>(count), 0);
    for (std::int64_t id = 1; id < count; ++id) {
        if (!read(array + static_cast<std::uintptr_t>(id) * l.province_size + l.owner, owners[id])) {
            return ANVIL_ERROR_INTERNAL;
        }
    }
    return ANVIL_OK;
}

AnvilGameTag owner_text(const WorldLayout& l, std::uint64_t owner) { return tag_text(owner, l); }

namespace {

constexpr std::uintptr_t kOfferGiver = 0x10;
constexpr std::uintptr_t kOfferTaker = 0x18;
constexpr std::uintptr_t kOfferDemand = 0x20;
constexpr std::uintptr_t kOfferTerms = 0x88;  // begin, end
constexpr std::uintptr_t kTermSelected = 0x20;
constexpr std::size_t kMaxTerms = 100000;  // more is taken as garbage

// The tag's characters: two copies of one country's tag hold the same.
bool same_country(std::uint64_t a, std::uint64_t b) { return a != 0 && (a & 0xFFFFFFFFu) == (b & 0xFFFFFFFFu); }

// Whether `tag` is in the war's side whose vector starts at `begin_at` (its end 8 bytes on).
bool on_side(std::uint64_t war, std::uint32_t begin_at, std::uint32_t end_at, std::uint64_t tag, bool& found) {
    std::uintptr_t begin = 0, end = 0;
    if (!read(war + begin_at, begin) || !read(war + end_at, end)) return false;
    if (end < begin || (end - begin) % 8 != 0 || (end - begin) / 8 > kMaxWarSide) return false;
    found = false;
    for (std::uintptr_t at = begin; at < end && !found; at += 8) {
        std::uint64_t each = 0;
        if (!read(at, each)) return false;
        found = same_country(each, tag);
    }
    return true;
}

}  // namespace

bool read_peace_offer(const WorldLayout& l, std::uintptr_t offer, PeaceSeen& out) {
    std::uint8_t demand = 0;
    std::uintptr_t begin = 0, end = 0;
    if (offer == 0 || !read(offer + kOfferGiver, out.giver) || !read(offer + kOfferTaker, out.taker) ||
        !read(offer + kOfferDemand, demand) || !read(offer + kOfferTerms, begin) ||
        !read(offer + kOfferTerms + 8, end) || end < begin || (end - begin) % 8 != 0 ||
        (end - begin) / 8 > kMaxTerms) {
        return false;
    }
    out.demand = demand != 0;
    out.terms = 0;
    for (std::uintptr_t at = begin; at < end; at += 8) {
        std::uintptr_t term = 0;
        std::uint8_t selected = 0;
        if (!read(at, term) || term == 0 || !read(term + kTermSelected, selected)) return false;
        if (selected != 0) ++out.terms;
    }
    out.war = 0;
    std::vector<std::uint64_t> ids;
    if (l.war_attackers == 0 || read_war_ids(l, ids) != ANVIL_OK) return true;
    for (const std::uint64_t war : ids) {
        bool giver_attacks = false, giver_defends = false, taker_attacks = false, taker_defends = false;
        if (!on_side(war, l.war_attackers, l.war_attackers_end, out.giver, giver_attacks) ||
            !on_side(war, l.war_defenders, l.war_defenders_end, out.giver, giver_defends) ||
            !on_side(war, l.war_attackers, l.war_attackers_end, out.taker, taker_attacks) ||
            !on_side(war, l.war_defenders, l.war_defenders_end, out.taker, taker_defends)) {
            continue;
        }
        if ((giver_attacks && taker_defends) || (giver_defends && taker_attacks)) {
            out.war = war;
            break;
        }
    }
    return true;
}

std::vector<OwnerTracker::Change> OwnerTracker::update(std::uint64_t session, std::vector<std::uint64_t> owners) {
    std::vector<Change> changes;
    if (known(session) && owners.size() == owners_.size()) {
        for (std::size_t id = 1; id < owners.size(); ++id) {
            if (owners[id] != owners_[id]) {
                changes.push_back({static_cast<std::int32_t>(id), owners[id], owners_[id]});
            }
        }
    }
    known_ = true;
    session_ = session;
    owners_ = std::move(owners);
    return changes;
}

AnvilResult read_war_ids(const WorldLayout& l, std::vector<std::uint64_t>& out) {
    std::uintptr_t wars = 0;
    std::int32_t count = 0;
    if (const AnvilResult r = war_range(l, wars, count); r != ANVIL_OK) return r;
    out.resize(static_cast<std::size_t>(count));
    if (count > 0 && !read_raw(wars, out.data(), out.size() * sizeof(std::uint64_t))) return ANVIL_ERROR_INTERNAL;
    return ANVIL_OK;
}

AnvilResult read_war(const WorldLayout& l, std::uint64_t id, AnvilGameWar& out) {
    if (const AnvilResult r = war_at(l, id); r != ANVIL_OK) return r;
    return read_listed_war(l, id, out);
}

AnvilResult read_listed_war(const WorldLayout& l, std::uint64_t id, AnvilGameWar& out) {
    std::uint64_t attacker = 0, defender = 0;
    if (!read(id + l.war_attacker, attacker) || !read(id + l.war_defender, defender)) return ANVIL_ERROR_INTERNAL;
    out.id = id;
    out.attacker = tag_text(attacker, l);
    out.defender = tag_text(defender, l);
    return ANVIL_OK;
}

AnvilResult read_war_name(const WorldLayout& l, std::uint64_t id, std::string& utf8) {
    if (const AnvilResult r = war_at(l, id); r != ANVIL_OK) return r;
    return read_listed_war_name(l, id, utf8);
}

AnvilResult read_listed_war_name(const WorldLayout& l, std::uint64_t id, std::string& utf8) {
    std::string name;
    if (!read_string(id + l.war_name, name)) return ANVIL_ERROR_INTERNAL;
    utf8 = game_text_to_utf8(name);
    return ANVIL_OK;
}

AnvilResult read_war_side(const WorldLayout& l, std::uint64_t id, std::uint32_t side, std::vector<AnvilGameTag>& out) {
    if (side != ANVIL_GAME_WAR_ATTACKERS && side != ANVIL_GAME_WAR_DEFENDERS) return ANVIL_ERROR_INVALID_ARGUMENT;
    if (const AnvilResult r = war_at(l, id); r != ANVIL_OK) return r;
    const bool attackers = side == ANVIL_GAME_WAR_ATTACKERS;
    std::uintptr_t begin = 0, end = 0;
    if (!read(id + (attackers ? l.war_attackers : l.war_defenders), begin) ||
        !read(id + (attackers ? l.war_attackers_end : l.war_defenders_end), end)) {
        return ANVIL_ERROR_INTERNAL;
    }
    if (end < begin || (end - begin) % 8 != 0 || (end - begin) / 8 > kMaxWarSide) return ANVIL_ERROR_INTERNAL;
    out.clear();
    for (std::uintptr_t at = begin; at < end; at += 8) {
        std::uint64_t tag = 0;
        if (!read(at, tag)) return ANVIL_ERROR_INTERNAL;
        out.push_back(tag_text(tag, l));
    }
    return ANVIL_OK;
}

AnvilResult read_war_start(const WorldLayout& l, std::uint64_t id, std::int32_t& hours) {
    if (l.war_history == 0) return ANVIL_ERROR_NOT_DECLARED;
    if (const AnvilResult r = war_at(l, id); r != ANVIL_OK) return r;
    return read_listed_war_start(l, id, hours);
}

AnvilResult read_listed_war_start(const WorldLayout& l, std::uint64_t id, std::int32_t& hours) {
    if (l.war_history == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t node = 0;
    if (!read(id + l.war_history, node)) return ANVIL_ERROR_INTERNAL;
    for (std::int32_t n = 0; node != 0; ++n) {
        if (n >= kMaxWarHistory) return ANVIL_ERROR_INTERNAL;  // a loop
        std::uintptr_t entry = 0, next = 0;
        std::int32_t date = 0;
        if (!read(node, entry) || entry == 0 || !read(entry + l.war_history_date, date) ||
            !read(node + l.war_history_next, next)) {
            return ANVIL_ERROR_INTERNAL;
        }
        if (decode_date(date).year > 1) {
            hours = date;
            return ANVIL_OK;
        }
        node = next;
    }
    hours = kUnsetDate;  // the game's answer for a war without a dated entry
    return ANVIL_OK;
}

AnvilResult read_player(const WorldLayout& l, AnvilGameTag& out) {
    AnvilGamePlayer p{};
    const AnvilResult r = read_player_tags(l, p);
    if (r == ANVIL_OK) out = p.tag;
    return r;
}

AnvilResult read_player_tags(const WorldLayout& l, AnvilGamePlayer& out) {
    std::uintptr_t root = 0;
    std::uint64_t player = 0, observed = 0;
    if (!read_root(l, root) || !read(root + l.player, player) || !read(root + l.observed, observed)) {
        return ANVIL_ERROR_INTERNAL;
    }
    // The rule of every reader in the game (player_country).
    const bool observer = byte_of(player, l.tag_kind) == l.observer_kind;
    out.own = tag_text(player, l);
    out.observed = tag_text(observed, l);
    out.tag = observer && byte_of(observed, l.tag_valid) != 0 ? out.observed : out.own;
    out.flags = observer ? ANVIL_GAME_PLAYER_OBSERVER : 0u;
    return ANVIL_OK;
}

AnvilResult read_own_country(const WorldLayout& l, AnvilGameTag& out) {
    std::uintptr_t root = 0;
    std::uint64_t player = 0;
    if (!read_root(l, root) || !read(root + l.player, player)) return ANVIL_ERROR_INTERNAL;
    if (byte_of(player, l.tag_kind) == l.observer_kind || byte_of(player, l.tag_valid) == 0) return ANVIL_ERROR_NOT_FOUND;
    out = tag_text(player, l);
    return ANVIL_OK;
}

// ---- units --------------------------------------------------------------------

bool decode_constant_getter(const std::uint8_t* code, std::size_t size, std::int64_t& value) {
    if (size >= 3 && (code[0] == 0x33 || code[0] == 0x31) && code[1] == 0xC0 && code[2] == 0xC3) {
        value = 0;  // xor eax,eax; ret
        return true;
    }
    if (size >= 6 && code[0] == 0xB8 && code[5] == 0xC3) {  // mov eax,imm32; ret
        std::int32_t imm = 0;
        std::memcpy(&imm, code + 1, sizeof imm);
        value = imm;
        return true;
    }
    return false;
}

namespace {

constexpr std::int32_t kMaxListNodes = 100000;  // a longer unit list or selection is taken as garbage
constexpr std::size_t kMaxSubunits = 4096;

// The constant that the getter in `slot` of `object`'s vtable returns, read from
// its code: the getter is not called. False when it is not such a getter.
bool constant_of(const WorldLayout& l, std::uintptr_t object, std::uint32_t slot, std::int64_t& value) {
    std::uintptr_t vtable = 0, getter = 0;
    if (!read(object, vtable) || vtable == 0 || !read(vtable + slot, getter)) return false;
    if (getter < l.image_begin || getter + 6 > l.image_end) return false;
    std::uint8_t code[6] = {};
    return read_raw(getter, code, sizeof code) && decode_constant_getter(code, sizeof code, value);
}

// A list node's object and next node, in one read when they lie close together
// (0x10 apart in every build Anvil supports).
bool read_node(const WorldLayout& l, std::uintptr_t node, std::uintptr_t& object, std::uintptr_t& next) {
    const std::uint32_t low = (std::min)(l.node_object, l.node_next);
    const std::uint32_t high = (std::max)(l.node_object, l.node_next);
    if (high - low > 24) return read(node + l.node_object, object) && read(node + l.node_next, next);
    unsigned char raw[32];
    if (!read_raw(node + low, raw, high - low + 8)) return false;
    std::memcpy(&object, raw + (l.node_object - low), sizeof object);
    std::memcpy(&next, raw + (l.node_next - low), sizeof next);
    return true;
}

enum class Walk { next, stop, fail };

// Walks one of the game's linked lists in order, calling `visit` with each
// object until it answers stop or fail. False when the list does not read as
// one or `visit` failed.
template <class Visit>
bool walk_list(const WorldLayout& l, std::uintptr_t list, Visit&& visit) {
    std::uintptr_t node = 0;
    std::int32_t count = 0;
    if (!read(list + l.list_head, node) || !read(list + l.list_count, count) || count < 0 || count > kMaxListNodes) {
        return false;
    }
    for (std::int32_t n = 0; node != 0; ++n) {
        if (n >= kMaxListNodes) return false;  // a loop
        std::uintptr_t object = 0, next = 0;
        if (!read_node(l, node, object, next)) return false;
        if (object != 0) {
            const Walk w = visit(object);
            if (w == Walk::fail) return false;
            if (w == Walk::stop) return true;
        }
        node = next;
    }
    return true;
}

// The objects of one of the game's linked lists, in order.
bool read_list(const WorldLayout& l, std::uintptr_t list, std::vector<std::uintptr_t>& out) {
    out.clear();
    return walk_list(l, list, [&](std::uintptr_t object) {
        out.push_back(object);
        return Walk::next;
    });
}

// The country's list of units; NOT_DECLARED without the unit symbols.
AnvilResult country_unit_list(const WorldLayout& l, std::string_view tag, std::uintptr_t& list) {
    if (l.units == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0;
    std::uint64_t own = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    list = country + l.units;
    return ANVIL_OK;
}

// The unit of `tag` with `id`, found in that country's list. The game keeps no
// index of units by id (its own lookups walk the same list), so the walk stops
// at the unit: a lookup reads the nodes before it, not the whole list.
AnvilResult unit_at(const WorldLayout& l, std::string_view tag, std::uint64_t id, std::uintptr_t& unit) {
    std::uintptr_t list = 0;
    if (const AnvilResult r = country_unit_list(l, tag, list); r != ANVIL_OK) return r;
    bool found = false;
    const bool ok = walk_list(l, list, [&](std::uintptr_t each) {
        std::uint64_t own = 0;
        if (!read(each + l.unit_id, own)) return Walk::fail;
        if (own != id) return Walk::next;
        unit = each;
        found = true;
        return Walk::stop;
    });
    if (!ok) return ANVIL_ERROR_INTERNAL;
    return found ? ANVIL_OK : ANVIL_ERROR_NOT_FOUND;
}

// A province pointer as its ID, checked against the province array; 0 for none.
bool province_id_of(const WorldLayout& l, std::uintptr_t province, std::int32_t& id) {
    id = 0;
    if (province == 0) return true;
    std::int32_t own = 0;
    std::uintptr_t at = 0;
    if (!read(province + l.province_id, own)) return false;
    if (province_at(l, own, at) != ANVIL_OK || at != province) return false;
    id = own;
    return true;
}

bool unit_kind(const WorldLayout& l, std::uintptr_t unit, std::uint32_t& kind) {
    std::int64_t value = 0;
    if (!constant_of(l, unit, l.kind_slot, value) ||
        (value != ANVIL_GAME_UNIT_ARMY && value != ANVIL_GAME_UNIT_NAVY)) {
        return false;
    }
    kind = static_cast<std::uint32_t>(value);
    return true;
}

}  // namespace

AnvilResult read_country_units(const WorldLayout& l, std::string_view tag, std::vector<std::uint64_t>& out) {
    std::uintptr_t list = 0;
    if (const AnvilResult r = country_unit_list(l, tag, list); r != ANVIL_OK) return r;
    out.clear();
    const bool ok = walk_list(l, list, [&](std::uintptr_t unit) {
        std::uint64_t id = 0;
        if (!read(unit + l.unit_id, id)) return Walk::fail;
        out.push_back(id);
        return Walk::next;
    });
    return ok ? ANVIL_OK : ANVIL_ERROR_INTERNAL;
}

AnvilResult read_unit(const WorldLayout& l, std::string_view tag, std::uint64_t id, AnvilGameUnit& out) {
    std::uintptr_t unit = 0;
    return read_unit_object(l, tag, id, unit, out);
}

AnvilResult read_unit_object(const WorldLayout& l, std::string_view tag, std::uint64_t id, std::uintptr_t& unit,
                             AnvilGameUnit& out) {
    if (const AnvilResult r = unit_at(l, tag, id, unit); r != ANVIL_OK) return r;
    std::uint64_t country = 0;
    std::uintptr_t leader = 0, location = 0, mission = 0, begin = 0, end = 0;
    if (!read(unit + l.unit_country, country) || !read(unit + l.unit_leader, leader) ||
        !read(unit + l.unit_location, location) || !read(unit + l.unit_mission, mission) ||
        !read(unit + l.subunits, begin) || !read(unit + l.subunits_end, end) || end < begin || (end - begin) % 8 != 0 ||
        (end - begin) / 8 > kMaxSubunits) {
        return ANVIL_ERROR_INTERNAL;
    }
    out.id = id;
    out.country = tag_text(country, l);
    if (!unit_kind(l, unit, out.kind) || !province_id_of(l, location, out.location)) return ANVIL_ERROR_INTERNAL;
    std::int64_t type = 0;
    out.mission = mission != 0 && constant_of(l, mission, l.mission_slot, type) && type >= 0 && type < l.mission_limit
                      ? static_cast<std::int32_t>(type)
                      : ANVIL_GAME_MISSION_UNKNOWN;
    out.subunits = static_cast<std::uint32_t>((end - begin) / 8);
    std::int64_t strength = 0;
    for (std::uintptr_t at = begin; at < end; at += 8) {
        std::uintptr_t subunit = 0;
        std::int32_t each = 0;
        if (!read(at, subunit) || subunit == 0 || !read(subunit + l.subunit_strength, each)) return ANVIL_ERROR_INTERNAL;
        strength += each;
    }
    out.strength = static_cast<std::int32_t>(std::clamp<std::int64_t>(strength, INT32_MIN, INT32_MAX));
    out.reserved = 0;
    out.leader = 0;
    if (leader != 0 && !read(leader + l.leader_id, out.leader)) return ANVIL_ERROR_INTERNAL;
    if ((out.leader >> 32) == 0) out.leader = 0;  // the game's placeholder for "no leader" has id 0
    return ANVIL_OK;
}

AnvilResult read_unit_name(const WorldLayout& l, std::string_view tag, std::uint64_t id, std::string& utf8) {
    std::uintptr_t unit = 0;
    if (const AnvilResult r = unit_at(l, tag, id, unit); r != ANVIL_OK) return r;
    std::string name;
    if (!read_string(unit + l.unit_name, name)) return ANVIL_ERROR_INTERNAL;
    utf8 = game_text_to_utf8(name);
    return ANVIL_OK;
}

AnvilResult read_unit_leader_name(const WorldLayout& l, std::string_view tag, std::uint64_t id, std::string& utf8) {
    std::uintptr_t unit = 0, leader = 0;
    if (const AnvilResult r = unit_at(l, tag, id, unit); r != ANVIL_OK) return r;
    if (!read(unit + l.unit_leader, leader)) return ANVIL_ERROR_INTERNAL;
    if (leader == 0) return ANVIL_ERROR_NOT_FOUND;
    // A unit without a leader points at the game's placeholder leader, whose id is 0.
    std::uint64_t leader_id = 0;
    if (!read(leader + l.leader_id, leader_id)) return ANVIL_ERROR_INTERNAL;
    if ((leader_id >> 32) == 0) return ANVIL_ERROR_NOT_FOUND;
    std::string name;
    if (!read_string(leader + l.leader_name, name)) return ANVIL_ERROR_INTERNAL;
    utf8 = game_text_to_utf8(name);
    return ANVIL_OK;
}

AnvilResult read_selected_units(const WorldLayout& l, std::vector<AnvilGameUnitRef>& out) {
    if (l.units == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t root = 0, session = 0, input = 0;
    if (!read_root(l, root) || !read(root + l.session, session) || session == 0 || !read(session + l.map_input, input)) {
        return ANVIL_ERROR_INTERNAL;
    }
    out.clear();
    if (input == 0) return ANVIL_OK;  // no map input yet: nothing selected
    std::vector<std::uintptr_t> objects;
    if (!read_list(l, input + l.selection, objects)) return ANVIL_ERROR_INTERNAL;
    for (const std::uintptr_t object : objects) {
        std::int64_t kind = 0;
        if (!constant_of(l, object, l.kind_slot, kind)) continue;  // not a constant getter: not a unit
        if (kind != ANVIL_GAME_UNIT_ARMY && kind != ANVIL_GAME_UNIT_NAVY) continue;
        AnvilGameUnitRef ref{};
        std::uint64_t country = 0;
        if (!read(object + l.unit_id, ref.id) || !read(object + l.unit_country, country)) return ANVIL_ERROR_INTERNAL;
        ref.country = tag_text(country, l);
        ref.kind = static_cast<std::uint32_t>(kind);
        out.push_back(ref);
    }
    return ANVIL_OK;
}

// ---- rulers, heirs and consorts -------------------------------------------------

bool decode_bool_getter(const std::uint8_t* code, std::size_t size, bool& value) {
    if (size < 3 || code[2] != 0xC3) return false;
    if (code[0] == 0x32 && code[1] == 0xC0) {  // xor al,al; ret
        value = false;
        return true;
    }
    if (code[0] == 0xB0 && code[1] == 0x01) {  // mov al,1; ret
        value = true;
        return true;
    }
    return false;
}

namespace {

constexpr std::size_t kMaxFlags = 32768;       // a flag index is an int16
constexpr std::uint64_t kMaxVariables = 65536;  // a longer variable list is taken as garbage

// The country's monarch of `kind`, or NOT_FOUND for none: a null pointer or one
// of the game's placeholders, which are never read.
AnvilResult monarch_of(const WorldLayout& l, std::uintptr_t country, std::uint32_t kind, std::uintptr_t& monarch) {
    const std::uint32_t slot = kind == ANVIL_GAME_MONARCH_RULER ? l.ruler
                               : kind == ANVIL_GAME_MONARCH_HEIR ? l.heir
                                                                  : l.consort;
    if (!read(country + slot, monarch)) return ANVIL_ERROR_INTERNAL;
    if (monarch == 0) return ANVIL_ERROR_NOT_FOUND;
    for (const std::uintptr_t global : {l.null_monarch, l.null_heir, l.null_consort}) {
        std::uintptr_t placeholder = 0;
        if (!read(global, placeholder)) return ANVIL_ERROR_INTERNAL;
        if (placeholder != 0 && placeholder == monarch) return ANVIL_ERROR_NOT_FOUND;
    }
    return ANVIL_OK;
}

AnvilResult monarch_at(const WorldLayout& l, std::string_view tag, std::uint32_t kind, std::uintptr_t& country,
                       std::uintptr_t& monarch) {
    if (l.ruler == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uint64_t own = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    return monarch_of(l, country, kind, monarch);
}

// The dynasty the game shows (the monarch's dynasty getter): unless the monarch is a
// queen regent, one with a regency whose country has an heir shows the heir's.
// Whether a monarch is a queen regent is decoded from its vtable getter, never called; a getter that is not
// a constant is a queen's, so the monarch's own dynasty then stands.
bool shown_dynasty(const WorldLayout& l, std::uintptr_t country, std::uintptr_t monarch, std::uintptr_t& dynasty) {
    for (int step = 0; step < 4; ++step) {
        std::uintptr_t regency = 0, vtable = 0, getter = 0;
        if (!read(monarch + l.regency, regency)) return false;
        if (regency == 0) break;
        if (!read(monarch, vtable) || vtable == 0 || !read(vtable + l.queen_regent_slot, getter)) return false;
        std::uint8_t code[3] = {};
        bool queen_regent = true;
        if (getter >= l.image_begin && getter + sizeof code <= l.image_end && read_raw(getter, code, sizeof code)) {
            if (!decode_bool_getter(code, sizeof code, queen_regent)) queen_regent = true;
        }
        if (queen_regent) break;
        std::uintptr_t heir = 0;
        if (monarch_of(l, country, ANVIL_GAME_MONARCH_HEIR, heir) != ANVIL_OK || heir == monarch) break;
        monarch = heir;
    }
    return read(monarch + l.dynasty, dynasty);
}

// The flags of one flag set, appended to `out`.
bool append_flags(const WorldLayout& l, std::uintptr_t flags, std::vector<FlagEntry>& out) {
    std::uintptr_t begin = 0, end = 0, dates = 0, dates_end = 0;
    if (!read(flags + l.flags_begin, begin) || !read(flags + l.flags_end, end) || !read(flags + l.flag_dates, dates) ||
        !read(flags + l.flag_dates + 8, dates_end) || end < begin || (end - begin) % 2 != 0 ||
        (end - begin) / 2 > kMaxFlags || dates_end < dates || (dates_end - dates) / 4 < (end - begin) / 2) {
        return false;
    }
    const std::size_t n = (end - begin) / 2;
    std::vector<std::int16_t> ids(n);
    std::vector<std::int32_t> hours(n);
    if (n > 0 && (!read_raw(begin, ids.data(), n * 2) || !read_raw(dates, hours.data(), n * 4))) return false;
    // The ids already in `out` (a province's own flags before its permanent
    // ones) and those added here: an id is an int16, so a bitmap of 4 KB.
    std::bitset<kMaxFlags> seen;
    for (const FlagEntry& e : out) {
        if (e.id >= 0) seen.set(static_cast<std::size_t>(e.id));
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (ids[i] < 0 || seen.test(static_cast<std::size_t>(ids[i]))) continue;
        seen.set(static_cast<std::size_t>(ids[i]));
        out.push_back(FlagEntry{ids[i], hours[i]});
    }
    return true;
}

// The names' array: begin and how many.
bool flag_name_range(const WorldLayout& l, std::uintptr_t& begin, std::size_t& count) {
    std::uintptr_t end = 0;
    if (!read(l.flag_names, begin) || !read(l.flag_names + 8, end) || end < begin || (end - begin) % 0x20 != 0 ||
        (end - begin) / 0x20 > kMaxFlags) {
        return false;
    }
    count = (end - begin) / 0x20;
    return true;
}

// The nodes of an MSVC unordered_map, walked as its list: `list` holds the
// sentinel node, the count follows it, and a node's next is its first field.
bool read_map_nodes(std::uintptr_t list, std::uint64_t max, std::vector<std::uintptr_t>& out) {
    std::uintptr_t head = 0, node = 0;
    std::uint64_t count = 0;
    if (!read(list, head) || head == 0 || !read(list + 8, count) || count > max || !read(head, node)) return false;
    out.clear();
    while (node != head) {
        if (out.size() >= count || node == 0) return false;  // a loop, or a list cut short
        out.push_back(node);
        if (!read(node, node)) return false;
    }
    return out.size() == count;
}

// The variables of one variable set: the map's list, from its sentinel node.
bool read_variables(const WorldLayout& l, std::uintptr_t variables, std::vector<VariableEntry>& out) {
    std::vector<std::uintptr_t> nodes;
    if (!read_map_nodes(variables + l.variable_head, kMaxVariables, nodes)) return false;
    out.clear();
    for (const std::uintptr_t node : nodes) {
        VariableEntry e;
        if (!read_string(node + l.variable_value - 0x20, e.name) || !read(node + l.variable_value, e.value)) {
            return false;
        }
        out.push_back(std::move(e));
    }
    return true;
}

// Whether the std::string at `address` holds exactly `name`; `text` is scratch
// space whose capacity is kept between calls. False with `ok` false when it
// does not read as a string.
bool key_is(std::uintptr_t address, std::string_view name, std::string& text, bool& ok) {
    unsigned char raw[0x20];
    ok = read_raw(address, raw, sizeof raw);
    if (!ok) return false;
    std::uint64_t size = 0, capacity = 0;
    std::memcpy(&size, raw + 0x10, 8);
    std::memcpy(&capacity, raw + 0x18, 8);
    ok = size <= capacity && size <= kMaxText;
    if (!ok || size != name.size()) return false;
    if (capacity < 16) return std::memcmp(raw, name.data(), name.size()) == 0;
    std::uintptr_t data = 0;
    std::memcpy(&data, raw, 8);
    text.resize(name.size());
    ok = name.empty() || read_raw(data, text.data(), text.size());
    return ok && text == name;
}

enum class Bucket { found, absent, unreadable };

// The game's own lookup (symbols variable_hash and variable_bucket): the
// bucket the name's hash picks, from its last node back to its first.
Bucket find_in_bucket(const WorldLayout& l, std::uintptr_t variables, std::string_view name, std::int32_t& value) {
    constexpr std::uint32_t kPrevious = 8;  // a list node: next, then previous
    const std::uintptr_t map = variables + l.variable_map;
    std::uintptr_t sentinel = 0, begin = 0, last = 0;
    std::uint64_t count = 0, mask = 0;
    if (!read(variables + l.variable_head, sentinel) || !read(variables + l.variable_head + 8, count) ||
        !read(map + l.variable_buckets, begin) || !read(map + l.variable_buckets + 8, last) ||
        !read(map + l.variable_mask, mask) || sentinel == 0 || count > kMaxVariables || mask > kMaxVariables * 8 ||
        (mask & (mask + 1)) != 0 || last < begin || last - begin != (mask + 1) * 16) {
        return Bucket::unreadable;
    }
    const std::uintptr_t bucket = begin + (variable_name_hash(name) & mask) * 16;
    std::uintptr_t first = 0, node = 0;
    if (!read(bucket + 8, node)) return Bucket::unreadable;
    if (node == sentinel) return Bucket::absent;  // an empty bucket
    if (!read(bucket, first)) return Bucket::unreadable;
    std::string text;
    for (std::uint64_t seen = 0; seen < count; ++seen) {
        if (node == 0 || node == sentinel) return Bucket::unreadable;
        bool ok = false;
        if (key_is(node + l.variable_value - 0x20, name, text, ok)) {
            return read(node + l.variable_value, value) ? Bucket::found : Bucket::unreadable;
        }
        if (!ok) return Bucket::unreadable;
        if (node == first) return Bucket::absent;
        if (!read(node + kPrevious, node)) return Bucket::unreadable;
    }
    return Bucket::unreadable;  // more nodes than the map holds: a loop
}

// One variable by name: its bucket, then the list, one name at a time.
AnvilResult find_variable(const WorldLayout& l, std::uintptr_t variables, std::string_view name, std::int32_t& value) {
    if (l.variable_map != 0 && find_in_bucket(l, variables, name, value) == Bucket::found) return ANVIL_OK;
    // Not there by its bytes: a name in Windows-1252 asked for in UTF-8, a build
    // without the buckets, or no such variable.
    std::vector<std::uintptr_t> nodes;
    if (!read_map_nodes(variables + l.variable_head, kMaxVariables, nodes)) return ANVIL_ERROR_INTERNAL;
    std::string key;
    for (const std::uintptr_t node : nodes) {
        if (!read_string(node + l.variable_value - 0x20, key)) return ANVIL_ERROR_INTERNAL;
        if (game_text_is(key, name)) {  // as the names' call gives it
            return read(node + l.variable_value, value) ? ANVIL_OK : ANVIL_ERROR_INTERNAL;
        }
    }
    return ANVIL_ERROR_NOT_FOUND;
}

}  // namespace

std::uint32_t variable_name_hash(std::string_view name) {
    std::uint32_t hash = 0x811C9DC5u;
    for (const char c : name) {
        if (c == '\0') break;
        hash *= 0x1000193u;
        hash ^= static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<signed char>(c)));
    }
    return hash;
}

AnvilResult read_monarch(const WorldLayout& l, std::string_view tag, std::uint32_t kind, AnvilGameMonarch& out) {
    std::uintptr_t country = 0, monarch = 0;
    if (const AnvilResult r = monarch_at(l, tag, kind, country, monarch); r != ANVIL_OK) return r;
    std::uint64_t own = 0, leader = 0;
    std::int32_t skills[3] = {}, birth = 0;
    std::uint8_t female = 0;
    std::uintptr_t regency = 0;
    if (!read(country + l.country_tag, own) || !read(monarch + l.object_id, out.id) ||
        !read_raw(monarch + l.skills, skills, sizeof skills) || !read(monarch + l.birth, birth) ||
        !read(monarch + l.female, female) || !read(monarch + l.regency, regency) ||
        !read(monarch + l.monarch_leader, leader)) {
        return ANVIL_ERROR_INTERNAL;
    }
    out.kind = kind;
    out.country = tag_text(own, l);
    out.flags = (female != 0 ? ANVIL_GAME_MONARCH_FEMALE : 0u) | (regency != 0 ? ANVIL_GAME_MONARCH_REGENCY : 0u);
    out.adm = skills[0];
    out.dip = skills[1];
    out.mil = skills[2];
    out.claim = 0;
    if (kind == ANVIL_GAME_MONARCH_HEIR && !read(monarch + l.claim, out.claim)) return ANVIL_ERROR_INTERNAL;
    out.birth = decode_date(birth);
    const bool is_leader = static_cast<std::uint32_t>(leader) == l.leader_type && (leader >> 32) != 0;
    out.leader = is_leader ? leader : 0;
    return ANVIL_OK;
}

AnvilResult read_monarch_name(const WorldLayout& l, std::string_view tag, std::uint32_t kind, std::string& utf8) {
    std::uintptr_t country = 0, monarch = 0;
    if (const AnvilResult r = monarch_at(l, tag, kind, country, monarch); r != ANVIL_OK) return r;
    std::string name;
    if (!read_string(monarch + l.monarch_name, name)) return ANVIL_ERROR_INTERNAL;
    utf8 = game_text_to_utf8(name);
    return ANVIL_OK;
}

AnvilResult read_monarch_dynasty(const WorldLayout& l, std::string_view tag, std::uint32_t kind, std::string& utf8) {
    std::uintptr_t country = 0, monarch = 0, dynasty = 0;
    if (const AnvilResult r = monarch_at(l, tag, kind, country, monarch); r != ANVIL_OK) return r;
    std::string name;
    if (!shown_dynasty(l, country, monarch, dynasty)) return ANVIL_ERROR_INTERNAL;
    if (dynasty == 0) return ANVIL_ERROR_NOT_FOUND;
    if (!read_string(dynasty + l.dynasty_name, name)) return ANVIL_ERROR_INTERNAL;
    utf8 = game_text_to_utf8(name);
    return ANVIL_OK;
}

AnvilResult read_flag_id(const WorldLayout& l, std::string_view name, std::int32_t& id) {
    if (l.flag_names == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t begin = 0;
    std::size_t count = 0;
    if (!flag_name_range(l, begin, count)) return ANVIL_ERROR_INTERNAL;
    std::string text;
    for (std::size_t i = 0; i < count; ++i) {
        if (!read_string(begin + i * 0x20, text)) return ANVIL_ERROR_INTERNAL;
        if (game_text_is(text, name)) {  // the name flag_name gives back
            id = static_cast<std::int32_t>(i);
            return ANVIL_OK;
        }
    }
    return ANVIL_ERROR_NOT_FOUND;
}

AnvilResult read_flag_name(const WorldLayout& l, std::int32_t id, std::string& utf8) {
    if (l.flag_names == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t begin = 0;
    std::size_t count = 0;
    if (!flag_name_range(l, begin, count)) return ANVIL_ERROR_INTERNAL;
    if (id < 0 || static_cast<std::size_t>(id) >= count) return ANVIL_ERROR_NOT_FOUND;
    std::string name;
    if (!read_string(begin + static_cast<std::uintptr_t>(id) * 0x20, name)) return ANVIL_ERROR_INTERNAL;
    utf8 = game_text_to_utf8(name);
    return ANVIL_OK;
}

AnvilResult read_country_flags(const WorldLayout& l, std::string_view tag, std::vector<FlagEntry>& out) {
    if (l.flag_names == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0;
    std::uint64_t own = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    out.clear();
    return append_flags(l, country + l.country_flags, out) ? ANVIL_OK : ANVIL_ERROR_INTERNAL;
}

AnvilResult read_province_flags(const WorldLayout& l, std::int32_t province, std::vector<FlagEntry>& out) {
    if (l.flag_names == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t p = 0;
    if (const AnvilResult r = province_at(l, province, p); r != ANVIL_OK) return r;
    out.clear();
    return append_flags(l, p + l.province_flags, out) && append_flags(l, p + l.permanent_flags, out)
               ? ANVIL_OK
               : ANVIL_ERROR_INTERNAL;
}

AnvilResult read_monarch_flags(const WorldLayout& l, std::string_view tag, std::uint32_t kind, std::vector<FlagEntry>& out) {
    if (l.flag_names == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0, monarch = 0;
    if (const AnvilResult r = monarch_at(l, tag, kind, country, monarch); r != ANVIL_OK) return r;
    out.clear();
    return append_flags(l, monarch + l.monarch_flags, out) ? ANVIL_OK : ANVIL_ERROR_INTERNAL;
}

AnvilResult read_global_flags(const WorldLayout& l, std::vector<FlagEntry>& out) {
    if (l.flag_names == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t root = 0;
    if (!read_root(l, root)) return ANVIL_ERROR_INTERNAL;
    out.clear();
    return append_flags(l, root + l.global_flags, out) ? ANVIL_OK : ANVIL_ERROR_INTERNAL;
}

AnvilResult read_country_variables(const WorldLayout& l, std::string_view tag, std::vector<VariableEntry>& out) {
    if (l.variable_head == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0;
    std::uint64_t own = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    return read_variables(l, country + l.country_variables, out) ? ANVIL_OK : ANVIL_ERROR_INTERNAL;
}

AnvilResult read_province_variables(const WorldLayout& l, std::int32_t province, std::vector<VariableEntry>& out) {
    if (l.variable_head == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t p = 0;
    if (const AnvilResult r = province_at(l, province, p); r != ANVIL_OK) return r;
    return read_variables(l, p + l.province_variables, out) ? ANVIL_OK : ANVIL_ERROR_INTERNAL;
}

AnvilResult find_country_variable(const WorldLayout& l, std::string_view tag, std::string_view name,
                                  std::int32_t& value) {
    if (l.variable_head == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0;
    std::uint64_t own = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    return find_variable(l, country + l.country_variables, name, value);
}

AnvilResult find_province_variable(const WorldLayout& l, std::int32_t province, std::string_view name,
                                   std::int32_t& value) {
    if (l.variable_head == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t p = 0;
    if (const AnvilResult r = province_at(l, province, p); r != ANVIL_OK) return r;
    return find_variable(l, p + l.province_variables, name, value);
}

// ---- pending events -------------------------------------------------------------

namespace {

constexpr std::int32_t kMaxPending = 4096;   // a longer pending list is taken as garbage
constexpr std::size_t kMaxOptions = 1024;    // likewise an event's options
constexpr std::uint64_t kMaxSeries = 65536;  // likewise the countries of a series
constexpr std::size_t kMaxYears = 100000;    // likewise the years of one

// The pending list's entries and how many.
bool pending_range(const WorldLayout& l, std::uintptr_t& data, std::int32_t& count) {
    std::uintptr_t root = 0;
    return read_root(l, root) && read(root + l.pending_list, data) && read(root + l.pending_count, count) &&
           count >= 0 && count <= kMaxPending && (count == 0 || data != 0);
}

// The entry of `key` in the pending list: NOT_FOUND when it is gone.
AnvilResult pending_at(const WorldLayout& l, const PendingKey& key, std::uintptr_t& entry) {
    std::uintptr_t data = 0;
    std::int32_t count = 0;
    if (!pending_range(l, data, count)) return ANVIL_ERROR_INTERNAL;
    for (std::int32_t i = 0; i < count; ++i) {
        const std::uintptr_t at = data + static_cast<std::uintptr_t>(i) * l.pending_size;
        PendingKey seen;
        if (!read(at + l.pending_id, seen.id) || !read(at + l.pending_event, seen.event) ||
            !read(at + l.pending_scope, seen.scope)) {
            return ANVIL_ERROR_INTERNAL;
        }
        if (seen == key) {
            entry = at;
            return ANVIL_OK;
        }
    }
    return ANVIL_ERROR_NOT_FOUND;
}

bool tag_text_valid(std::string_view text) {
    if (text.size() != 3) return false;
    for (const char c : text) {
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) return false;
    }
    return true;
}

}  // namespace

AnvilResult read_pending_keys(const WorldLayout& l, std::vector<PendingKey>& out) {
    if (l.pending_list == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t data = 0;
    std::int32_t count = 0;
    if (!pending_range(l, data, count)) return ANVIL_ERROR_INTERNAL;
    out.clear();
    for (std::int32_t i = 0; i < count; ++i) {
        const std::uintptr_t at = data + static_cast<std::uintptr_t>(i) * l.pending_size;
        PendingKey key;
        if (!read(at + l.pending_id, key.id) || !read(at + l.pending_event, key.event) ||
            !read(at + l.pending_scope, key.scope)) {
            return ANVIL_ERROR_INTERNAL;
        }
        out.push_back(key);
    }
    return ANVIL_OK;
}

AnvilResult read_pending(const WorldLayout& l, const PendingKey& key, AnvilGamePendingEvent& out) {
    if (l.pending_list == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t entry = 0;
    if (const AnvilResult r = pending_at(l, key, entry); r != ANVIL_OK) return r;
    std::int32_t auto_select = 0, province = 0;
    std::uint64_t country = 0, override_tag = 0;
    std::uint8_t override_valid = 0, hidden = 0;
    std::uintptr_t options = 0, options_end = 0;
    if (key.event == 0 || key.scope == 0 || !read(entry + l.auto_select, auto_select) ||
        !read(key.scope + l.scope_province, province) || !read(key.scope + l.scope_country, country) ||
        !read(key.scope + l.scope_override, override_tag) ||
        !read(key.scope + l.scope_override_valid, override_valid) || !read(key.event + l.event_options, options) ||
        !read(key.event + l.event_options_end, options_end) || !read(key.event + l.event_hidden, hidden) ||
        options_end < options || (options_end - options) % 8 != 0 || (options_end - options) / 8 > kMaxOptions) {
        return ANVIL_ERROR_INTERNAL;
    }
    // The game's rule: the override when it is set, else the scope's country,
    // and for a tag that is not valid the scope province's owner.
    std::uint64_t tag = override_valid != 0 ? override_tag : country;
    std::uintptr_t p = 0;
    const bool has_province = province_at(l, province, p) == ANVIL_OK;
    if (byte_of(tag, l.tag_valid) == 0) {
        tag = 0;
        if (has_province && !read(p + l.owner, tag)) return ANVIL_ERROR_INTERNAL;
    }
    out.pending_id = key.id;
    out.country = tag_text(tag, l);
    out.province = has_province ? province : 0;
    out.options = static_cast<std::uint32_t>((options_end - options) / 8);
    out.flags = hidden != 0 ? ANVIL_GAME_PENDING_HIDDEN : 0u;
    out.auto_select = decode_date(auto_select);
    return ANVIL_OK;
}

AnvilResult read_pending_text(const WorldLayout& l, const PendingKey& key, bool title, std::string& utf8) {
    if (l.pending_list == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t entry = 0;
    if (const AnvilResult r = pending_at(l, key, entry); r != ANVIL_OK) return r;
    std::string text;
    if (key.event == 0 || !read_string(key.event + (title ? l.event_title : l.event_key), text)) {
        return ANVIL_ERROR_INTERNAL;
    }
    utf8 = game_text_to_utf8(text);
    return ANVIL_OK;
}

// ---- statistics -------------------------------------------------------------------

AnvilResult read_statistics(const WorldLayout& l, std::string_view tag, std::uint32_t kind,
                            std::vector<AnvilGameStatisticPoint>& out) {
    if (l.statistics_head == 0) return ANVIL_ERROR_NOT_DECLARED;
    if (!tag_text_valid(tag)) return ANVIL_ERROR_INVALID_ARGUMENT;
    std::uintptr_t root = 0;
    std::vector<std::uintptr_t> nodes;
    if (!read_root(l, root) || !read_map_nodes(root + l.statistics[kind] + l.statistics_head, kMaxSeries, nodes)) {
        return ANVIL_ERROR_INTERNAL;
    }
    std::string key;
    for (const std::uintptr_t node : nodes) {
        if (!read_string(node + l.statistics_key, key)) return ANVIL_ERROR_INTERNAL;
        if (key.size() != 3 || upper(key[0]) != upper(tag[0]) || upper(key[1]) != upper(tag[1]) ||
            upper(key[2]) != upper(tag[2])) {
            continue;
        }
        std::uintptr_t values = 0, values_end = 0, years = 0, years_end = 0;
        if (!read(node + l.statistics_values, values) || !read(node + l.statistics_values + 8, values_end) ||
            !read(node + l.statistics_years, years) || !read(node + l.statistics_years + 8, years_end) ||
            values_end < values || years_end < years || (values_end - values) % 4 != 0 ||
            values_end - values != years_end - years || (values_end - values) / 4 > kMaxYears) {
            return ANVIL_ERROR_INTERNAL;
        }
        const std::size_t n = (values_end - values) / 4;
        std::vector<std::int32_t> value(n), year(n);
        if (n > 0 && (!read_raw(values, value.data(), n * 4) || !read_raw(years, year.data(), n * 4))) {
            return ANVIL_ERROR_INTERNAL;
        }
        out.clear();
        out.reserve(n);
        for (std::size_t i = 0; i < n; ++i) out.push_back(AnvilGameStatisticPoint{year[i], value[i]});
        return ANVIL_OK;
    }
    return ANVIL_ERROR_NOT_FOUND;
}

// ---- timed modifiers and the province view (1.21.0) -----------------------------

namespace {

constexpr std::size_t kMaxTimed = 65536;  // a longer list is taken as garbage

bool read_timed(const WorldLayout& l, std::int32_t never, std::uintptr_t timed, TimedEntry& out) {
    std::uintptr_t modifier = 0;
    std::uint8_t ruler = 0, hidden = 0;
    if (timed == 0 || !read(timed + l.timed_modifier, modifier) || modifier == 0 ||
        !read_string(modifier + l.timed_key, out.key) || !read(timed + l.timed_start, out.start) ||
        !read(timed + l.timed_end, out.end) || !read(timed + l.timed_ruler, ruler) ||
        !read(timed + l.timed_hidden, hidden)) {
        return false;
    }
    out.flags = (hidden != 0 ? ANVIL_GAME_TIMED_HIDDEN : 0u) | (ruler != 0 ? ANVIL_GAME_TIMED_RULER : 0u);
    // Given for good (a negative duration): the game's date for never; never set: the unset date.
    if (out.end == l.unset_hours || out.end == never) out.flags |= ANVIL_GAME_TIMED_NO_END;
    if (out.start == l.unset_hours) out.flags |= ANVIL_GAME_TIMED_NO_START;
    return true;
}

}  // namespace

AnvilResult read_country_timed(const WorldLayout& l, std::string_view tag, std::vector<TimedEntry>& out) {
    if (l.timed_key == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0, node = 0;
    std::uint64_t own = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    std::int32_t never = 0;
    if (!read(country + l.country_timed, node) || !read(l.timed_never, never)) return ANVIL_ERROR_INTERNAL;
    out.clear();
    while (node != 0) {
        if (out.size() >= kMaxTimed) return ANVIL_ERROR_INTERNAL;  // a loop
        std::uintptr_t timed = 0;
        TimedEntry e;
        if (!read(node, timed) || !read_timed(l, never, timed, e) || !read(node + l.timed_node_next, node)) {
            return ANVIL_ERROR_INTERNAL;
        }
        out.push_back(std::move(e));
    }
    return ANVIL_OK;
}

AnvilResult read_province_timed(const WorldLayout& l, std::int32_t province, std::vector<TimedEntry>& out) {
    if (l.timed_key == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t p = 0, begin = 0, end = 0;
    std::int32_t never = 0;
    if (const AnvilResult r = province_at(l, province, p); r != ANVIL_OK) return r;
    if (!read(l.timed_never, never) || !read(p + l.province_timed, begin) || !read(p + l.province_timed_end, end) || end < begin ||
        (end - begin) % 8 != 0 || (end - begin) / 8 > kMaxTimed) {
        return ANVIL_ERROR_INTERNAL;
    }
    out.clear();
    for (std::uintptr_t at = begin; at < end; at += 8) {
        std::uintptr_t timed = 0;
        TimedEntry e;
        if (!read(at, timed) || !read_timed(l, never, timed, e)) return ANVIL_ERROR_INTERNAL;
        out.push_back(std::move(e));
    }
    return ANVIL_OK;
}

AnvilResult read_province_triggered(const WorldLayout& l, std::int32_t province, std::vector<TimedEntry>& out) {
    if (l.timed_key == 0 || l.province_triggered == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t p = 0, data = 0;
    std::int32_t count = 0;
    if (const AnvilResult r = province_at(l, province, p); r != ANVIL_OK) return r;
    if (!read(p + l.province_triggered, data) || !read(p + l.province_triggered_count, count) || count < 0 ||
        static_cast<std::size_t>(count) > kMaxTimed || (count != 0 && data == 0)) {
        return ANVIL_ERROR_INTERNAL;
    }
    out.clear();
    for (std::int32_t i = 0; i < count; ++i) {
        std::uintptr_t modifier = 0;
        TimedEntry e;
        if (!read(data + static_cast<std::uintptr_t>(i) * 8, modifier) || modifier == 0 ||
            !read_string(modifier + l.timed_key, e.key)) {
            return ANVIL_ERROR_INTERNAL;
        }
        out.push_back(std::move(e));
    }
    return ANVIL_OK;
}

AnvilResult read_province_view(const WorldLayout& l, std::int32_t& province) {
    if (l.view_holder == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t root = 0, session = 0, holder = 0, view = 0, shown = 0, window = 0;
    if (!read_root(l, root) || !read(root + l.session, session) || session == 0 || !read(session + l.view_holder, holder)) {
        return ANVIL_ERROR_INTERNAL;
    }
    if (holder == 0) return ANVIL_ERROR_NOT_FOUND;  // no selection object yet
    if (!read(holder + l.view, view)) return ANVIL_ERROR_INTERNAL;
    if (view == 0) return ANVIL_ERROR_NOT_FOUND;
    if (!read(view + l.view_province, shown) || !read(view + l.view_window, window)) return ANVIL_ERROR_INTERNAL;
    if (shown == 0 || window == 0) return ANVIL_ERROR_NOT_FOUND;
    std::uint8_t visible = 0;
    if (!read(window + l.window_part + l.widget_shown, visible)) return ANVIL_ERROR_INTERNAL;
    if (visible == 0) return ANVIL_ERROR_NOT_FOUND;
    std::int32_t id = 0;
    if (!province_id_of(l, shown, id) || id == 0) return ANVIL_ERROR_INTERNAL;
    province = id;
    return ANVIL_OK;
}

AnvilResult read_selected_province(const WorldLayout& l, std::int32_t& province) {
    if (!l.selected || l.view_holder == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t root = 0, session = 0, holder = 0, selected = 0;
    if (!read_root(l, root) || !read(root + l.session, session) || session == 0 || !read(session + l.view_holder, holder)) {
        return ANVIL_ERROR_INTERNAL;
    }
    std::int32_t id = 0;
    if (holder != 0 && (!read(holder, selected) || !province_id_of(l, selected, id))) return ANVIL_ERROR_INTERNAL;
    province = id;
    return ANVIL_OK;
}

namespace {

// No objects with destructors here: the bodies run under __try. Only an access
// violation (a map torn down under the call) costs the answer; any other
// exception in the game's code goes on to the crash handler. The two picks
// only read: they write to their own stack and the caller's answer, allocate
// nothing and take no lock, so a swallowed fault leaves nothing behind
// (docs/design.md §13.1, "Faults").
bool call_pick(std::int32_t (*pick)(void*, const float*), std::uintptr_t map, const float* point, std::int32_t* out) {
    __try {
        *out = pick(reinterpret_cast<void*>(map), point);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                                  : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

bool call_pick_object(void* (*pick)(void*, const float*, void*, std::uint8_t, std::uint8_t), std::uintptr_t map,
                      const float* point, void** out) {
    __try {
        // An empty selection list, as the map input's cursor update (map_of_session) passes one: head, tail, count.
        alignas(8) unsigned char selection[0x20] = {};
        *out = pick(reinterpret_cast<void*>(map), point, selection, 0, 1);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                                  : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

// The session's graphical map, checked by its class's vtable.
AnvilResult graphical_map(const WorldLayout& l, std::uintptr_t& map) {
    std::uintptr_t root = 0, session = 0, holder = 0, vtable = 0;
    if (!read_root(l, root) || !read(root + l.session, session) || session == 0 ||
        !read(session + l.graphical_map, holder)) {
        return ANVIL_ERROR_INTERNAL;
    }
    if (holder == 0 || !read(holder + l.map, map) || map == 0 || !read(map, vtable) || vtable != l.map_vtable) {
        return ANVIL_ERROR_INTERNAL;  // the map is not the game's map
    }
    return ANVIL_OK;
}

}  // namespace

AnvilResult pick_province(const WorldLayout& l, std::int32_t x, std::int32_t y, std::int32_t& province) {
    if (l.pick == nullptr) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t map = 0;
    if (const AnvilResult r = graphical_map(l, map); r != ANVIL_OK) return r;
    const float point[2] = {static_cast<float>(x), static_cast<float>(y)};
    std::int32_t id = -1;
    if (!call_pick(l.pick, map, point, &id)) return ANVIL_ERROR_INTERNAL;
    if (id <= 0) {
        province = 0;
        return ANVIL_OK;
    }
    std::uintptr_t at = 0;
    if (province_at(l, id, at) != ANVIL_OK) return ANVIL_ERROR_INTERNAL;  // not a province of the array
    province = id;
    return ANVIL_OK;
}

AnvilResult pick_unit(const WorldLayout& l, std::int32_t x, std::int32_t y, AnvilGameUnitRef& out) {
    if (l.pick_object == nullptr || l.kind_slot == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t map = 0;
    if (const AnvilResult r = graphical_map(l, map); r != ANVIL_OK) return r;
    const float point[2] = {static_cast<float>(x), static_cast<float>(y)};
    void* picked = nullptr;
    if (!call_pick_object(l.pick_object, map, point, &picked)) return ANVIL_ERROR_INTERNAL;
    if (picked == nullptr) return ANVIL_ERROR_NOT_FOUND;
    const auto object = reinterpret_cast<std::uintptr_t>(picked);
    // The kind from its vtable's constant getter, read rather than called, as selected_units() does.
    std::int64_t kind = 0;
    // Not a constant getter: not a unit, as selected_units() skips it.
    if (!constant_of(l, object, l.kind_slot, kind)) return ANVIL_ERROR_NOT_FOUND;
    if (kind != ANVIL_GAME_UNIT_ARMY && kind != ANVIL_GAME_UNIT_NAVY) return ANVIL_ERROR_NOT_FOUND;
    AnvilGameUnitRef ref{};
    std::uint64_t country = 0;
    if (!read(object + l.unit_id, ref.id) || !read(object + l.unit_country, country)) return ANVIL_ERROR_INTERNAL;
    ref.country = tag_text(country, l);
    ref.kind = static_cast<std::uint32_t>(kind);
    out = ref;
    return ANVIL_OK;
}

// ---- regions and exploration (1.25.0) -------------------------------------------------

namespace {

constexpr std::size_t kMaxRegions = 4096;  // a longer region vector is taken as garbage

// A CArray<int>, the game's std::vector<int>: begin, end, capacity end.
struct GameIntVector {
    std::int32_t* first = nullptr;
    std::int32_t* last = nullptr;
    std::int32_t* end = nullptr;
};

// Frees a vector the game filled, as its own callers do: a large block starts
// at the pointer stored before the data. A vector that does not look like one
// is left alone (a leak, not a bad free). The game's operator delete runs
// outside SEH: a fault in the heap leaves it broken, so it goes on to the
// crash handler (docs/design.md §13.1, "Faults").
void free_game_vector(const WorldLayout& l, GameIntVector& v) {
    if (v.first == nullptr) return;
    const auto first = reinterpret_cast<std::uintptr_t>(v.first);
    const auto end = reinterpret_cast<std::uintptr_t>(v.end);
    if (end < first) return;
    std::size_t size = end - first;
    void* block = v.first;
    if (size >= l.large_block) {
        std::uintptr_t start = 0;
        if (!read(first - 8, start) || start >= first || first - start < 8 || first - start > 8 + 0x1F) return;
        block = reinterpret_cast<void*>(start);
        size += l.large_extra;
    }
    l.game_delete(block, size);
    v = GameIntVector{};
}

// The map's region vector: its begin and count.
AnvilResult region_range(const WorldLayout& l, std::uintptr_t& begin, std::size_t& count) {
    if (l.regions == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t map = 0, end = 0;
    if (!read(l.game_map, map) || map == 0 || !read(map + l.regions, begin) || !read(map + l.regions_end, end) ||
        end < begin || (end - begin) % 8 != 0 || (end - begin) / 8 > kMaxRegions) {
        return ANVIL_ERROR_INTERNAL;
    }
    count = (end - begin) / 8;
    return ANVIL_OK;
}

// The region listed at `index`, checked by the index it holds itself.
AnvilResult region_at(const WorldLayout& l, std::int32_t index, std::uintptr_t& region) {
    std::uintptr_t begin = 0;
    std::size_t count = 0;
    if (const AnvilResult r = region_range(l, begin, count); r != ANVIL_OK) return r;
    if (index < 0 || static_cast<std::size_t>(index) >= count) return ANVIL_ERROR_NOT_FOUND;
    std::int32_t own = -1;
    if (!read(begin + static_cast<std::uintptr_t>(index) * 8, region) || region == 0 ||
        !read(region + l.region_index, own) || own != index) {
        return ANVIL_ERROR_INTERNAL;
    }
    return ANVIL_OK;
}

}  // namespace

AnvilResult read_exploration_regions(const WorldLayout& l, std::string_view tag, std::uint64_t id, std::int32_t explore,
                                     std::vector<std::int32_t>& out) {
    if (l.explore_regions == nullptr || l.game_delete == nullptr || l.regions == 0 || l.kind_slot == 0) {
        return ANVIL_ERROR_NOT_DECLARED;
    }
    std::uintptr_t navy = 0;
    if (const AnvilResult r = unit_at(l, tag, id, navy); r != ANVIL_OK) return r;
    std::uint32_t kind = 0;
    if (!unit_kind(l, navy, kind)) return ANVIL_ERROR_INTERNAL;
    if (kind != ANVIL_GAME_UNIT_NAVY) return ANVIL_ERROR_INVALID_ARGUMENT;
    // The owner, as the dialog passes it: the country the unit list belongs to.
    std::uintptr_t country = 0;
    std::uint64_t own = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    std::uintptr_t begin = 0;
    std::size_t count = 0;
    if (const AnvilResult r = region_range(l, begin, count); r != ANVIL_OK) return r;

    // Not under SEH: the call appends to both vectors with the game's allocator,
    // so a fault inside it could leave a block freed and still listed, which the
    // frees below would free again. It goes to the crash handler (docs/design.md
    // §13.1, "Faults").
    GameIntVector coast, sea;
    l.explore_regions(reinterpret_cast<const void*>(country), reinterpret_cast<const void*>(navy), &coast, &sea);
    const GameIntVector& kept = explore == ANVIL_GAME_EXPLORE_COAST ? coast : sea;
    AnvilResult result = ANVIL_OK;
    const auto first = reinterpret_cast<std::uintptr_t>(kept.first);
    const auto last = reinterpret_cast<std::uintptr_t>(kept.last);
    const auto end = reinterpret_cast<std::uintptr_t>(kept.end);
    if (last < first || end < last || (last - first) % 4 != 0 || (last - first) / 4 > count) {
        result = ANVIL_ERROR_INTERNAL;
    } else {
        std::vector<std::int32_t> list((last - first) / 4);
        if (!list.empty() && !read_raw(first, list.data(), list.size() * 4)) result = ANVIL_ERROR_INTERNAL;
        for (const std::int32_t index : list) {
            if (index < 0 || static_cast<std::size_t>(index) >= count) result = ANVIL_ERROR_INTERNAL;
        }
        if (result == ANVIL_OK) out = std::move(list);
    }
    // Freed whatever the answer, so a bad one costs no game memory.
    free_game_vector(l, coast);
    free_game_vector(l, sea);
    return result;
}

AnvilResult read_region_text(const WorldLayout& l, std::int32_t index, bool key, std::string& utf8) {
    std::uintptr_t region = 0;
    if (const AnvilResult r = region_at(l, index, region); r != ANVIL_OK) return r;
    std::string text;
    if (!read_string(region + (key ? l.region_key : l.region_name), text)) return ANVIL_ERROR_INTERNAL;
    utf8 = game_text_to_utf8(text);
    return ANVIL_OK;
}

// ---- names and localised text (1.29.0) ----------------------------------------------

namespace {

constexpr std::size_t kMaxKey = 1024;  // a longer localisation key is refused

// No objects with destructors here: the bodies run under __try, as the picks'.
// The three getters only look up: they hash the key and search the game's own
// tables, allocate nothing for a three-character tag and take no lock, so a
// swallowed access violation leaves nothing behind.
bool call_country_text(const WorldLayout& l, bool adjective, const void* tag, const void** out) {
    __try {
        *out = adjective ? l.country_adjective(tag) : l.country_name(tag, 0, 0, 0);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                                  : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

bool call_localise(const char* (*localise)(const char*), const char* key, const char** out) {
    __try {
        *out = localise(key);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                                  : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

// A text with a NUL the game keeps, read under the guard a page at a time, so
// a read never runs into the next page before the NUL says it must.
bool read_c_text(std::uintptr_t address, std::string& out) {
    out.clear();
    char chunk[256];
    while (out.size() <= kMaxText) {
        const std::size_t n = std::min<std::size_t>(sizeof chunk, 0x1000 - (address & 0xFFF));
        if (!read_raw(address, chunk, n)) return false;
        if (const void* nul = std::memchr(chunk, 0, n)) {
            out.append(chunk, static_cast<std::size_t>(static_cast<const char*>(nul) - chunk));
            return true;
        }
        out.append(chunk, n);
        address += n;
    }
    return false;
}

}  // namespace

AnvilResult read_country_text(const WorldLayout& l, std::string_view tag, bool adjective, std::string& utf8) {
    if (l.country_name == nullptr || l.country_adjective == nullptr) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0;
    std::uint64_t own = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    const void* text = nullptr;
    std::string raw;
    if (!call_country_text(l, adjective, reinterpret_cast<const void*>(country + l.country_tag), &text) ||
        text == nullptr || !read_string(reinterpret_cast<std::uintptr_t>(text), raw)) {
        return ANVIL_ERROR_INTERNAL;
    }
    utf8 = game_text_to_utf8(raw);
    return ANVIL_OK;
}

AnvilResult read_localised(const WorldLayout& l, std::string_view key, std::string& utf8) {
    if (key.empty() || key.size() > kMaxKey || key.find('\0') != std::string_view::npos) {
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    if (l.localise == nullptr) return ANVIL_ERROR_NOT_DECLARED;
    const std::string copy(key);
    const char* text = nullptr;
    if (!call_localise(l.localise, copy.c_str(), &text)) return ANVIL_ERROR_INTERNAL;
    if (text == nullptr) return ANVIL_ERROR_NOT_FOUND;
    std::string raw;
    if (!read_c_text(reinterpret_cast<std::uintptr_t>(text), raw)) return ANVIL_ERROR_INTERNAL;
    utf8 = game_text_to_utf8(raw);
    return ANVIL_OK;
}

// ---- diplomacy (1.22.0) -------------------------------------------------------------

namespace {

constexpr std::int32_t kMaxRelations = 4096;  // a longer list of one kind is taken as garbage
constexpr std::size_t kMaxRivals = 64;        // likewise the rivals (the game allows three)
constexpr std::size_t kMaxSubjects = 4096;    // likewise the subjects
constexpr std::size_t kMaxCountries = 65536;  // likewise a vector by country index

// The country index a tag carries, which the game's diplomacy keys on.
std::int16_t index_of(const WorldLayout& l, std::uint64_t tag) { return static_cast<std::int16_t>(tag >> l.country_index_shift); }

// A country that owns a province now; NOT_FOUND for one without, whose
// diplomacy the game no longer keeps up.
AnvilResult living_country(const WorldLayout& l, std::string_view tag, std::uintptr_t& country, std::uint64_t& own) {
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    std::int32_t owned = 0;
    if (!read(country + l.owned_count, owned) || owned < 0) return ANVIL_ERROR_INTERNAL;
    return owned > 0 ? ANVIL_OK : ANVIL_ERROR_NOT_FOUND;
}

// The relation objects of one kind, each checked to name the country.
AnvilResult relation_objects(const WorldLayout& l, std::uintptr_t country, std::uint64_t own, std::uint32_t kind,
                             std::vector<std::uintptr_t>& out) {
    const std::uintptr_t diplomacy = country + l.diplomacy;
    std::uintptr_t data = 0;
    std::int32_t count = 0;
    if (!read(diplomacy + l.relations[kind], data) || !read(diplomacy + l.relation_counts[kind], count) || count < 0 ||
        count > kMaxRelations || (count > 0 && data == 0)) {
        return ANVIL_ERROR_INTERNAL;
    }
    out.clear();
    out.reserve(static_cast<std::size_t>(count));
    const std::int16_t self = index_of(l, own);
    for (std::int32_t i = 0; i < count; ++i) {
        std::uintptr_t relation = 0;
        std::uint64_t first = 0, second = 0;
        if (!read(data + static_cast<std::uintptr_t>(i) * 16 + 8, relation) || relation == 0 ||
            !read(relation + l.relation_first, first) || !read(relation + l.relation_second, second) ||
            (index_of(l, first) != self && index_of(l, second) != self)) {
            return ANVIL_ERROR_INTERNAL;
        }
        out.push_back(relation);
    }
    return ANVIL_OK;
}

bool read_tag_vector(const WorldLayout& l, std::uintptr_t at, std::vector<AnvilGameTag>& out) {
    std::uintptr_t begin = 0, end = 0;
    if (!read(at, begin) || !read(at + 8, end) || end < begin || (end - begin) % 8 != 0 || (end - begin) / 8 > kMaxSubjects) {
        return false;
    }
    out.clear();
    for (std::uintptr_t p = begin; p < end; p += 8) {
        std::uint64_t tag = 0;
        if (!read(p, tag)) return false;
        out.push_back(tag_text(tag, l));
    }
    return true;
}

}  // namespace

AnvilResult read_relations(const WorldLayout& l, std::string_view tag, std::uint32_t kind, std::vector<RelationEntry>& out) {
    if (l.diplomacy == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0;
    std::uint64_t own = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    std::vector<std::uintptr_t> objects;
    if (const AnvilResult r = relation_objects(l, country, own, kind, objects); r != ANVIL_OK) return r;
    out.clear();
    out.reserve(objects.size());
    for (const std::uintptr_t relation : objects) {
        std::uint64_t first = 0, second = 0;
        RelationEntry e;
        if (!read(relation + l.relation_first, first) || !read(relation + l.relation_second, second) ||
            !read(relation + l.relation_start, e.start) || !read(relation + l.relation_end, e.end)) {
            return ANVIL_ERROR_INTERNAL;
        }
        e.first = tag_text(first, l);
        e.second = tag_text(second, l);
        e.has_start = e.start != l.relation_unset;
        e.has_end = e.end != l.relation_unset;
        out.push_back(e);
    }
    return ANVIL_OK;
}

AnvilResult read_subject_type(const WorldLayout& l, std::string_view overlord, std::string_view subject, std::string& utf8) {
    if (l.diplomacy == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0, other = 0;
    std::uint64_t own = 0, wanted = 0;
    if (const AnvilResult r = country_at(l, overlord, country, own); r != ANVIL_OK) return r;
    if (const AnvilResult r = country_at(l, subject, other, wanted); r != ANVIL_OK) return r;
    std::vector<std::uintptr_t> objects;
    if (const AnvilResult r = relation_objects(l, country, own, ANVIL_GAME_RELATION_DEPENDENCY, objects); r != ANVIL_OK) {
        return r;
    }
    for (const std::uintptr_t relation : objects) {
        std::uint64_t first = 0, second = 0;
        if (!read(relation + l.relation_first, first) || !read(relation + l.relation_second, second)) {
            return ANVIL_ERROR_INTERNAL;
        }
        if (index_of(l, first) != index_of(l, own) || index_of(l, second) != index_of(l, wanted)) continue;
        std::uintptr_t type = 0;
        std::string key;
        if (!read(relation + l.subject_type, type) || type == 0 || !read_string(type + l.subject_type_key, key)) {
            return ANVIL_ERROR_INTERNAL;
        }
        utf8 = game_text_to_utf8(key);
        return ANVIL_OK;
    }
    return ANVIL_ERROR_NOT_FOUND;
}

AnvilResult read_diplomacy_status(const WorldLayout& l, std::string_view from, std::string_view to,
                                  AnvilGameDiplomacyStatus& out) {
    if (l.diplomacy == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0, other = 0;
    std::uint64_t own = 0, target = 0;
    if (const AnvilResult r = living_country(l, from, country, own); r != ANVIL_OK) return r;
    if (const AnvilResult r = living_country(l, to, other, target); r != ANVIL_OK) return r;
    const std::int16_t index = index_of(l, target);
    if (index == index_of(l, own)) return ANVIL_ERROR_INVALID_ARGUMENT;
    if (index < 0) return ANVIL_ERROR_INTERNAL;
    const auto at = static_cast<std::uintptr_t>(index);

    // The opinion: the game's opinion getter reads the cache below its size and works the
    // value out above it. The service never does the latter.
    std::uintptr_t cache = 0, cache_end = 0;
    if (!read(country + l.opinion_cache, cache) || !read(country + l.opinion_cache_end, cache_end) || cache_end < cache ||
        (cache_end - cache) % 2 != 0 || (cache_end - cache) / 2 > kMaxCountries) {
        return ANVIL_ERROR_INTERNAL;
    }
    if (at >= (cache_end - cache) / 2) return ANVIL_ERROR_NOT_FOUND;
    std::int16_t opinion = 0;
    if (!read(cache + at * 2, opinion)) return ANVIL_ERROR_INTERNAL;

    std::uintptr_t statuses = 0, statuses_end = 0;
    if (!read(country + l.statuses, statuses) || !read(country + l.statuses + 8, statuses_end) || statuses_end < statuses ||
        (statuses_end - statuses) % l.status_size != 0 || (statuses_end - statuses) / l.status_size > kMaxCountries) {
        return ANVIL_ERROR_INTERNAL;
    }
    if (at >= (statuses_end - statuses) / l.status_size) return ANVIL_ERROR_NOT_FOUND;
    const std::uintptr_t status = statuses + at * l.status_size;
    std::uintptr_t parent = 0;
    std::uint64_t whom = 0;
    std::int16_t cached_sum = 0;
    std::uint8_t trust = 0, truce = 0;
    std::int32_t favors = 0;
    if (!read(status, parent) || parent != country + l.diplomacy || !read(status + l.status_target, whom) ||
        index_of(l, whom) != index || !read(status + l.status_cached_sum, cached_sum) ||
        !read(status + l.status_trust, trust) || !read(status + l.status_favors, favors) ||
        !read(status + l.status_truce, truce)) {
        return ANVIL_ERROR_INTERNAL;
    }
    out.opinion = opinion;
    out.timed_sum = cached_sum;
    out.trust = trust;
    out.favors = favors;
    out.flags = (truce & l.truce_bit) != 0 ? ANVIL_GAME_DIPLOMACY_TRUCE : 0u;
    return ANVIL_OK;
}

AnvilResult read_rivals(const WorldLayout& l, std::string_view tag, std::vector<AnvilGameTag>& out) {
    if (l.diplomacy == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0, node = 0;
    std::uint64_t own = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    if (!read(country + l.rivals, node)) return ANVIL_ERROR_INTERNAL;
    out.clear();
    // Like IsRival, every node counts, whatever its deleted flag says.
    while (node != 0) {
        std::uint64_t rival = 0;
        if (out.size() >= kMaxRivals || !read(node + l.rival_tag, rival) || !read(node + l.rival_next, node)) {
            return ANVIL_ERROR_INTERNAL;
        }
        out.push_back(tag_text(rival, l));
    }
    return ANVIL_OK;
}

AnvilResult read_overlord(const WorldLayout& l, std::string_view tag, AnvilGameTag& out) {
    if (l.diplomacy == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0;
    std::uint64_t own = 0, overlord = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    if (!read(country + l.overlord, overlord)) return ANVIL_ERROR_INTERNAL;
    out = tag_text(overlord, l);
    return out.text[0] != '\0' ? ANVIL_OK : ANVIL_ERROR_NOT_FOUND;
}

AnvilResult read_subjects(const WorldLayout& l, std::string_view tag, std::vector<AnvilGameTag>& out) {
    if (l.diplomacy == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0;
    std::uint64_t own = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    return read_tag_vector(l, country + l.subjects, out) ? ANVIL_OK : ANVIL_ERROR_INTERNAL;
}

namespace {

// The script key of the object the pointer at `at` points to.
AnvilResult read_object_key(std::uintptr_t at, std::uint32_t key_offset, std::string& utf8) {
    std::uintptr_t object = 0;
    if (!read(at, object)) return ANVIL_ERROR_INTERNAL;
    if (object == 0) return ANVIL_ERROR_NOT_FOUND;
    std::string key;
    if (!read_string(object + key_offset, key)) return ANVIL_ERROR_INTERNAL;
    if (key.empty()) return ANVIL_ERROR_NOT_FOUND;
    utf8 = game_text_to_utf8(key);
    return ANVIL_OK;
}

// The script key of the group of the object the pointer at `at` points to.
AnvilResult read_group_key(std::uintptr_t at, std::uint32_t group, std::uint32_t key_offset, std::string& utf8) {
    std::uintptr_t object = 0;
    if (!read(at, object)) return ANVIL_ERROR_INTERNAL;
    if (object == 0) return ANVIL_ERROR_NOT_FOUND;
    return read_object_key(object + group, key_offset, utf8);
}

// Religion, culture and their groups, read from the object's pointers at
// `religion` and `culture`.
AnvilResult read_faith_key(const WorldLayout& l, std::uintptr_t religion, std::uintptr_t culture, std::uint32_t key,
                           std::string& utf8) {
    switch (key) {
    case ANVIL_GAME_KEY_RELIGION: return read_object_key(religion, l.religion_key, utf8);
    case ANVIL_GAME_KEY_CULTURE: return read_object_key(culture, l.culture_key, utf8);
    case ANVIL_GAME_KEY_RELIGION_GROUP:
        return read_group_key(religion, l.religion_group, l.religion_group_key, utf8);
    default: return read_group_key(culture, l.culture_group, l.culture_group_key, utf8);
    }
}

}  // namespace

// The province's area, region, superregion or continent.
AnvilResult read_place_key(const WorldLayout& l, std::uintptr_t p, std::uint32_t key, std::string& utf8) {
    switch (key) {
    case ANVIL_GAME_KEY_SUPERREGION: return read_object_key(p + l.province_superregion, l.place_region_key, utf8);
    case ANVIL_GAME_KEY_CONTINENT: return read_object_key(p + l.province_continent, l.continent_key, utf8);
    default: break;
    }
    std::uintptr_t map_part = 0;
    if (!read(p + l.static_part, map_part)) return ANVIL_ERROR_INTERNAL;
    if (map_part == 0) return ANVIL_ERROR_NOT_FOUND;
    if (key == ANVIL_GAME_KEY_AREA) return read_object_key(map_part + l.province_area, l.area_key, utf8);
    return read_group_key(map_part + l.province_area, l.area_region, l.place_region_key, utf8);
}

AnvilResult read_province_key(const WorldLayout& l, std::int32_t province, std::uint32_t key, std::string& utf8) {
    if (key > ANVIL_GAME_KEY_TRADE_NODE) return ANVIL_ERROR_INVALID_ARGUMENT;
    if (key == ANVIL_GAME_KEY_TRADE_NODE) {
        if (l.trade_node_key == 0) return ANVIL_ERROR_NOT_DECLARED;
        std::uintptr_t p = 0;
        if (const AnvilResult r = province_at(l, province, p); r != ANVIL_OK) return r;
        return read_group_key(p + l.province_trade_node, l.trade_node_definition, l.trade_node_key, utf8);
    }
    const bool place = key >= ANVIL_GAME_KEY_AREA;
    if (place ? l.area_key == 0 : l.religion_key == 0) return ANVIL_ERROR_NOT_DECLARED;
    if (!place && key >= ANVIL_GAME_KEY_RELIGION_GROUP && l.religion_group_key == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t p = 0;
    if (const AnvilResult r = province_at(l, province, p); r != ANVIL_OK) return r;
    if (place) return read_place_key(l, p, key, utf8);
    if (key == ANVIL_GAME_KEY_TRADE_GOODS) return read_object_key(p + l.province_trade_goods, l.trade_goods_key, utf8);
    return read_faith_key(l, p + l.province_religion, p + l.province_culture, key, utf8);
}

AnvilResult read_country_key(const WorldLayout& l, std::string_view tag, std::uint32_t key, std::string& utf8) {
    if (key > ANVIL_GAME_KEY_CULTURE_GROUP || key == ANVIL_GAME_KEY_TRADE_GOODS) {
        return ANVIL_ERROR_INVALID_ARGUMENT;  // trade goods and places are the province's
    }
    if (l.religion_key == 0) return ANVIL_ERROR_NOT_DECLARED;
    if (key >= ANVIL_GAME_KEY_RELIGION_GROUP && l.religion_group_key == 0) return ANVIL_ERROR_NOT_DECLARED;
    std::uintptr_t country = 0;
    std::uint64_t own = 0;
    if (const AnvilResult r = country_at(l, tag, country, own); r != ANVIL_OK) return r;
    return read_faith_key(l, country + l.country_religion, country + l.country_culture, key, utf8);
}

}  // namespace anvil_game
