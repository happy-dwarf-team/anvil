// The world of a running session, read straight from game memory for the
// service anvil-game.world (docs/adr/0004-plugins-without-addresses.md). The
// walk is Tongs' (its docs/design.md, "World reads"), checked live there. It
// keeps nothing between calls, so a load cannot leave a stale pointer behind.
// Every read is guarded on its own, so memory that is not what it should be
// costs one answer. It calls no game code but one function: a modifier's value
// goes through a DLC transformer per definition, and that function only reads.
#pragma once

#include <anvil/anvil_game.h>

#include "session.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace anvil_game {

// Where the game keeps the world: addresses of its two globals, then offsets
// from the object named in each comment. A country value of 0 is absent on
// this build.
struct WorldLayout {
    std::uintptr_t root = 0;          // the address of the game root's global
    std::uintptr_t countries_db = 0;  // the address of the country database's global

    std::uint32_t provinces = 0;       // root: vector of Province*, entry 0 included
    std::uint32_t provinces_end = 0;
    std::uint32_t pointer_shift = 0;   // its 8-byte entries
    std::uint32_t province_array = 0;  // root: the array, indexed by ID
    std::uint32_t province_size = 0;
    std::uint32_t province_id = 0;     // province: int32
    std::uint32_t owner = 0;           // province: tag
    std::uint32_t controller = 0;      // province: tag
    std::uint32_t cores = 0;           // province: std::vector of tags, its begin
    std::uint32_t cores_end = 0;       // from the vector
    std::uint32_t base_tax = 0;        // province: int32, x 1000
    std::uint32_t base_production = 0;
    std::uint32_t base_manpower = 0;
    std::uint32_t static_part = 0;     // province: pointer to the map part
    std::uint32_t name = 0;            // map part: std::string
    std::uint32_t land_flags = 0;      // map part: byte
    std::uint32_t land_bit = 0;
    std::uint32_t wasteland_flags = 0;
    std::uint32_t wasteland_bit = 0;
    std::uint32_t city_flags = 0;      // province: byte
    std::uint32_t city_bit = 0;
    std::uint32_t empire_flags = 0;    // province: byte
    std::uint32_t empire_bit = 0;
    std::uint32_t coastal_flags = 0;   // map part: byte
    std::uint32_t coastal_mask = 0;
    std::uint32_t country_state = 0;   // province: pointer to its owner's state; null in a territory
    // Province values (values.toml): the offset of each, 0 when absent on this build. Local autonomy is
    // stored as is and kept within the two bounds below as its getter keeps it.
#define ANVIL_GAME_PROVINCE_VALUE(field, bit, symbol, offset) std::uint32_t field = 0;
#include "values.inc"
#undef ANVIL_GAME_PROVINCE_VALUE
    std::uint32_t autonomy_minimum = 0;  // province: fixed point, what it is kept at or above
    std::uint32_t autonomy_maximum = 0;  // province: fixed point, what it is kept at or below

    // Tags: three characters, the country index (int16) above the shift, the
    // kind byte and the valid byte.
    std::uint32_t country_index_shift = 0;
    std::uint32_t tag_kind = 0;
    std::uint32_t tag_valid = 0;
    std::uint32_t observer_kind = 0;

    std::uint32_t countries = 0;     // db: Country*[], by country index
    std::uint32_t country_count = 0; // db: int32, the entries of `countries`; 0 when absent on this build
    std::uint32_t buckets = 0;       // db + n * stride: the tags of bucket n
    std::uint32_t bucket_count = 0;  // db + n * stride: int32
    std::uint32_t bucket_mask = 0;
    std::uint32_t bucket_stride = 0;
    std::uint32_t compared = 0;      // characters the game compares
    std::uint32_t country_tag = 0;   // country: its own tag
    std::uint32_t capital = 0;       // country: int32 province ID
    std::uint32_t owned = 0;         // country: int32*
    std::uint32_t owned_count = 0;   // country: int32

    std::uint32_t player = 0;    // root: tag
    std::uint32_t observed = 0;  // root: tag

    // Country values (values.toml): the offset of each, a fixed point x 1000; 0 when absent on this build.
#define ANVIL_GAME_COUNTRY_VALUE(field, bit, symbol, offset) std::uint32_t field = 0;
#include "values.inc"
#undef ANVIL_GAME_COUNTRY_VALUE

    // Wars: `wars` 0 when absent on this build.
    std::uint32_t wars = 0;           // root: CWar*[]
    std::uint32_t war_count = 0;      // root: int32
    std::uint32_t war_name = 0;       // war: std::string
    std::uint32_t war_attacker = 0;   // war: tag
    std::uint32_t war_defender = 0;   // war: tag
    std::uint32_t war_attackers = 0;  // war: std::vector of tags, its begin
    std::uint32_t war_attackers_end = 0;
    std::uint32_t war_defenders = 0;
    std::uint32_t war_defenders_end = 0;
    // The war's start date, as the war's start date getter finds it: `war_history` 0
    // when absent on this build.
    std::uint32_t war_history = 0;       // war: the first node of its history list
    std::uint32_t war_history_next = 0;  // a node: the next one (its entry is at +0)
    std::uint32_t war_history_date = 0;  // an entry: its date, int32 hours

    // Modifiers: `modifier_value` 0 when absent on this build.
    std::uintptr_t modifier_value = 0;    // the address of the game's value function
    std::uintptr_t definitions = 0;       // the address of the definitions' begin
    std::uintptr_t definitions_end = 0;   // and of their end
    std::uint32_t definition_size = 0;    // a definition: its key, a std::string, comes first
    std::uint32_t country_modifiers = 0;  // country: the state, an int32, of its modifiers
    std::uint32_t calculating = 0;        // the state while they are worked out
    std::uint32_t country_total = 0;      // from that state: the sum, a modifier
    std::uint32_t province_modifier = 0;  // province: the sum of its own, a modifier
    // Units: `units` 0 when absent on this build. A list is the game's linked
    // list: head, count, and nodes with the object and the next node.
    std::uintptr_t image_begin = 0;  // eu4.exe in memory: a getter decoded from a vtable must be in it
    std::uintptr_t image_end = 0;
    std::uint32_t units = 0;            // country: the list of its units
    std::uint32_t list_head = 0;        // list: first node
    std::uint32_t list_count = 0;       // list: int32
    std::uint32_t node_object = 0;      // node: the object
    std::uint32_t node_next = 0;        // node: the next node, null at the end
    std::uint32_t unit_id = 0;          // unit: 8 bytes
    std::uint32_t unit_country = 0;     // unit: tag
    std::uint32_t unit_leader = 0;      // unit: pointer, may be null
    std::uint32_t unit_location = 0;    // unit: province pointer, may be null
    std::uint32_t unit_mission = 0;     // unit: mission object pointer
    std::uint32_t unit_name = 0;        // unit: std::string
    std::uint32_t subunits = 0;         // unit: std::vector of pointers, its begin
    std::uint32_t subunits_end = 0;
    std::uint32_t subunit_strength = 0; // regiment or ship: int32, x 1000
    std::uint32_t kind_slot = 0;        // unit's vtable: the getter of its kind
    std::uint32_t mission_slot = 0;     // mission's vtable: the getter of its type
    std::uint32_t mission_limit = 0;    // mission types are below this
    std::uint32_t leader_id = 0;        // leader: 8 bytes
    std::uint32_t leader_name = 0;      // leader: std::string
    std::uint32_t session = 0;          // root: the session
    std::uint32_t map_input = 0;        // session: pointer to its map input
    std::uint32_t selection = 0;        // map input: the selection list

    // Rulers, heirs and consorts: `ruler` 0 when absent on this build.
    std::uint32_t ruler = 0;                // country: CMonarch*, never null in a running game
    std::uint32_t heir = 0;                 // country: CHeir*
    std::uint32_t consort = 0;              // country: the consort, a pointer
    std::uintptr_t null_monarch = 0;        // the addresses of the globals of the game's placeholders
    std::uintptr_t null_heir = 0;
    std::uintptr_t null_consort = 0;
    std::uint32_t object_id = 0;            // any game object: its id, 8 bytes
    std::uint32_t monarch_name = 0;         // monarch: std::string
    std::uint32_t skills = 0;               // monarch: three int32
    std::uint32_t birth = 0;                // monarch: int32, hours
    std::uint32_t female = 0;               // monarch: byte
    std::uint32_t monarch_leader = 0;       // monarch: 8 bytes, the type in the low half
    std::uint32_t leader_type = 0;          // the type of a leader's id
    std::uint32_t regency = 0;              // monarch: pointer, null without a regency
    std::uint32_t queen_regent_slot = 0;    // monarch's vtable: whether it is a queen regent
    std::uint32_t dynasty = 0;              // monarch: its dynasty, a pointer
    std::uint32_t dynasty_name = 0;         // dynasty: std::string
    std::uint32_t claim = 0;                // heir: fixed point

    // Flags: `flag_names` 0 when absent on this build. Each flag set holds
    // a vector of int16 indexes and a vector of int32 dates at the same positions.
    std::uintptr_t flag_names = 0;          // the address of the names' array: begin, end; std::string each
    std::uint32_t flags_begin = 0;          // flags: the indexes' vector
    std::uint32_t flags_end = 0;
    std::uint32_t flag_dates = 0;           // flags: the dates' vector
    std::uint32_t country_flags = 0;        // country: a flag set
    std::uint32_t province_flags = 0;       // province: a flag set
    std::uint32_t permanent_flags = 0;      // province: a flag set
    std::uint32_t global_flags = 0;         // root: a flag set
    std::uint32_t monarch_flags = 0;        // monarch: a flag set

    // Variables: `variable_head` 0 when absent on this build.
    std::uint32_t country_variables = 0;    // country: a variable set
    std::uint32_t province_variables = 0;   // province: a variable set
    std::uint32_t variable_head = 0;        // variables: the list's sentinel node, the count after it
    std::uint32_t variable_value = 0;       // node: int32 fixed point, its name the std::string before it
    // The hash map around that list, as the game's getter finds a name: `variable_map`
    // 0 when absent on this build, and a lookup by name walks the list instead.
    std::uint32_t variable_map = 0;         // variables: the map; its list at variable_head
    std::uint32_t variable_buckets = 0;     // map: the bucket array's begin, then its last and its end
    std::uint32_t variable_mask = 0;        // map: the bucket mask

    // Pending events: `pending_list` 0 when absent on this build. The list is a
    // array of pending event entries in the root: data, then the count.
    std::uint32_t pending_list = 0;         // root: the entries
    std::uint32_t pending_count = 0;        // root: int32
    std::uint32_t pending_size = 0;         // an entry's size
    std::uint32_t pending_id = 0;           // entry: int32
    std::uint32_t pending_event = 0;        // entry: the event, a pointer
    std::uint32_t pending_scope = 0;        // entry: the event's scope, a pointer, owned
    std::uint32_t auto_select = 0;          // entry: int32 date, hours
    std::uint32_t scope_province = 0;       // scope: int32 province ID
    std::uint32_t scope_country = 0;        // scope: tag
    std::uint32_t scope_override = 0;       // scope: tag, used when its valid byte is set
    std::uint32_t scope_override_valid = 0; // scope: byte
    std::uint32_t event_key = 0;            // event: std::string
    std::uint32_t event_title = 0;          // event: std::string
    std::uint32_t event_options = 0;        // event: vector of pointers, its begin
    std::uint32_t event_options_end = 0;
    std::uint32_t event_hidden = 0;         // event: byte

    // Statistics: `statistics_head` 0 when absent on this build. Each series is
    // a statistics object in the root: an unordered_map from the tag's text, read
    // as its list from the sentinel node, as the variables are.
    std::uint32_t statistics[4] = {};       // root: by ANVIL_GAME_STATISTIC_*
    std::uint32_t statistics_head = 0;      // series: the list's sentinel node, the count after it
    std::uint32_t statistics_key = 0;       // node: std::string
    std::uint32_t statistics_values = 0;    // node: vector of int32, its begin; end after it
    std::uint32_t statistics_years = 0;     // node: vector of int32, its begin; end after it

    // Timed modifiers: `timed_key` 0 when absent on this build.
    std::uint32_t country_timed = 0;        // country: the list's head node, null when empty
    std::uint32_t timed_node_next = 0;      // node: the next node (the object is at +0)
    std::uint32_t province_timed = 0;       // province: std::vector of timed modifier pointers, its begin
    std::uint32_t province_timed_end = 0;
    std::uint32_t timed_modifier = 0;       // timed modifier: its static modifier, a pointer
    std::uint32_t timed_key = 0;            // static modifier: its key, a std::string
    std::uint32_t timed_start = 0;          // timed modifier: int32, hours
    std::uint32_t timed_end = 0;
    std::uint32_t timed_ruler = 0;          // timed modifier: bool
    std::uint32_t timed_hidden = 0;
    std::int32_t unset_hours = 0;           // the date the game writes for none
    std::uintptr_t timed_never = 0;         // the address of the global date of a modifier given for good
    // Province triggered modifiers (an array of pointers to the province's
    // triggered modifiers, each a static modifier with its key at `timed_key`): 0 when absent.
    std::uint32_t province_triggered = 0;   // province: the array's data pointer
    std::uint32_t province_triggered_count = 0;  // province: its int32 count

    // The province view: `view_holder` 0 when absent on this build.
    std::uint32_t view_holder = 0;          // session: the selection object
    std::uint32_t view = 0;                 // selection object: the province view
    std::uint32_t view_province = 0;        // view: the CProvince* it shows
    std::uint32_t view_window = 0;          // view: its window's full object
    std::uint32_t window_part = 0;          // full window object: its widget
    std::uint32_t widget_shown = 0;         // widget: byte, nonzero while it is shown
    bool selected = false;                  // selection object+0: the last selected CProvince*; false when absent

    // The province under a point: `pick` null when absent on this build.
    std::uint32_t graphical_map = 0;        // session: the map input's holder
    std::uint32_t map = 0;                  // holder: the graphical map
    std::uintptr_t map_vtable = 0;          // the address of its class's vtable
    std::int32_t (*pick)(void* map, const float* point) = nullptr;
    void* (*pick_object)(void* map, const float* point, void* selection, std::uint8_t a, std::uint8_t b) = nullptr;

    // Names and localised text: null when absent on this build. The two
    // getters take a country's own tag (its `country_tag`) and answer a
    // std::string the game keeps; the lookup answers the text or null.
    const void* (*country_name)(const void* tag, std::uint8_t a, std::uint8_t b, std::uint8_t c) = nullptr;
    const void* (*country_adjective)(const void* tag) = nullptr;
    const char* (*localise)(const char* key) = nullptr;

    // Regions: `regions` 0 when absent on this build; the exploration lists
    // also need `explore_regions` and `game_delete`.
    std::uintptr_t game_map = 0;            // the address of CMap's global
    std::uint32_t regions = 0;              // map: std::vector of region pointers, by index, its begin
    std::uint32_t regions_end = 0;
    std::uint32_t region_index = 0;         // region: int32, its index
    std::uint32_t region_key = 0;           // region: std::string, its script key
    std::uint32_t region_name = 0;          // region: std::string, its translation
    std::uint32_t large_block = 0;          // a vector block this long or longer starts at the pointer before its data
    std::uint32_t large_extra = 0;          // and is this much longer
    void (*explore_regions)(const void* country, const void* navy, void* coast, void* sea) = nullptr;
    void (*game_delete)(void* block, std::size_t size) = nullptr;

    // Diplomacy: `diplomacy` 0 when absent on this build. Each kind of relation
    // is an array in the country's diplomacy object of 16-byte entries: the
    // other country's index (int32), then a pointer to the relation.
    std::uint32_t diplomacy = 0;            // country: its diplomacy object, embedded
    std::uint32_t relations[8] = {};        // diplomacy: by ANVIL_GAME_RELATION_*, the entries
    std::uint32_t relation_counts[8] = {};  // diplomacy: int32
    std::uint32_t relation_first = 0;       // relation: tag
    std::uint32_t relation_second = 0;      // relation: tag
    std::uint32_t relation_start = 0;       // relation: int32, hours
    std::uint32_t relation_end = 0;
    std::int32_t relation_unset = 0;        // the date the game writes for none
    std::uint32_t subject_type = 0;         // dependency: its subject type, a pointer
    std::uint32_t subject_type_key = 0;     // subject type: its key, a std::string
    std::uint32_t statuses = 0;             // country: std::vector of CDiplomacyStatus by the other's index; end after it
    std::uint32_t status_size = 0;
    std::uint32_t status_target = 0;        // status: tag (its parent, the CCountryDiplomacy, at +0)
    std::uint32_t status_cached_sum = 0;    // status: int16
    std::uint32_t status_trust = 0;         // status: byte
    std::uint32_t status_favors = 0;        // status: int32, x 1000
    std::uint32_t status_truce = 0;         // status: byte, with the truce bit
    std::uint32_t truce_bit = 0;
    std::uint32_t opinion_cache = 0;        // country: std::vector of int16 by the other's index; end after it
    std::uint32_t opinion_cache_end = 0;
    std::uint32_t rivals = 0;               // country: the first node of its list, null when empty
    std::uint32_t rival_tag = 0;            // node: tag
    std::uint32_t rival_next = 0;           // node: the next node
    std::uint32_t overlord = 0;             // country: tag
    std::uint32_t subjects = 0;             // country: std::vector of tags, its begin; end after it

    // Religion, culture and trade goods, each a pointer to the game's object
    // whose script key is a std::string: `religion_key` 0 when absent.
    std::uint32_t province_religion = 0;    // province: its religion, a pointer
    std::uint32_t province_culture = 0;     // province: its culture, a pointer
    std::uint32_t province_trade_goods = 0; // province: its trade goods, a pointer
    std::uint32_t country_religion = 0;     // country: a pointer, the state religion
    std::uint32_t country_culture = 0;      // country: a pointer, the primary culture
    std::uint32_t religion_key = 0;         // religion: std::string
    std::uint32_t culture_key = 0;          // culture: std::string
    std::uint32_t trade_goods_key = 0;      // trade goods: std::string
    // Their groups: `religion_group_key` 0 when absent.
    std::uint32_t religion_group = 0;       // religion: its group, a pointer
    std::uint32_t culture_group = 0;        // culture: its group, a pointer
    std::uint32_t religion_group_key = 0;   // religion group: std::string
    std::uint32_t culture_group_key = 0;    // culture group: std::string
    // The province's places: `area_key` 0 when absent. Area and region go
    // through the map part (`static_part`).
    std::uint32_t province_area = 0;        // map part: its map area, a pointer
    std::uint32_t area_region = 0;          // area: its region, a pointer
    std::uint32_t province_superregion = 0; // province: its super region, a pointer
    std::uint32_t province_continent = 0;   // province: its continent, a pointer
    std::uint32_t area_key = 0;             // area: std::string
    std::uint32_t place_region_key = 0;     // region and superregion (their shared base): std::string
    std::uint32_t continent_key = 0;        // continent: std::string
    // The province's trade node: `trade_node_key` 0 when absent.
    std::uint32_t province_trade_node = 0;  // province: its trade node, a pointer
    std::uint32_t trade_node_definition = 0; // trade node: its definition, a pointer
    std::uint32_t trade_node_key = 0;       // definition: std::string
};

// A relation, its dates still the game's hours.
struct RelationEntry {
    AnvilGameTag first{};
    AnvilGameTag second{};
    std::int32_t start = 0;
    std::int32_t end = 0;
    bool has_start = false;
    bool has_end = false;
};

// A timed modifier, its dates still the game's hours.
struct TimedEntry {
    std::string key;  // as the game stores it
    std::uint32_t flags = 0;  // ANVIL_GAME_TIMED_*: NO_END and NO_START say the dates are not ones
    std::int32_t start = 0;
    std::int32_t end = 0;
};


// A flag that is set, its date still the game's hours.
struct FlagEntry {
    std::int32_t id = 0;
    std::int32_t hours = 0;
};

struct VariableEntry {
    std::string name;  // as the game stores it
    std::int32_t value = 0;
};

// Main thread only, in a session, after an outer frame or in anvil-script's
// world window (ADR 0017): the service checks.
std::int32_t read_province_limit(const WorldLayout& l);
AnvilResult read_province(const WorldLayout& l, std::int32_t id, AnvilGameProvince& out);
// The province's map area (its map part at `map_part`, the area at `area` in it):
// ANVIL_ERROR_NOT_FOUND for a province without one.
AnvilResult read_province_area(const WorldLayout& l, std::int32_t id, std::uint32_t map_part, std::uint32_t area,
                               std::uintptr_t& out);
AnvilResult read_province_name(const WorldLayout& l, std::int32_t id, std::string& utf8);
AnvilResult read_province_cores(const WorldLayout& l, std::int32_t id, std::vector<AnvilGameTag>& out);
AnvilResult read_country(const WorldLayout& l, std::string_view tag, AnvilGameCountry& out);
AnvilResult read_country_provinces(const WorldLayout& l, std::string_view tag, std::vector<std::int32_t>& out);
// The countries of the game's list in its order, without the observer's
// pseudo-country; with ANVIL_GAME_COUNTRIES_ON_MAP only those that own a
// province. ANVIL_ERROR_NOT_DECLARED when `country_count` is 0.
AnvilResult read_countries(const WorldLayout& l, std::uint32_t which, std::vector<AnvilGameTag>& out);
AnvilResult read_player(const WorldLayout& l, AnvilGameTag& out);
// The effective tag (read_player's), the root's own and observed tags, and the
// observer flag, from one read of the root.
AnvilResult read_player_tags(const WorldLayout& l, AnvilGamePlayer& out);

// Every province's owner for anvil-game.province_owner (1.29.0): `owners[id]`
// is the owner tag province `id` holds, as the game stores it; entry 0, the
// array's dummy, is 0. The first, the middle and the last province are checked
// by the ID they hold, the rest only read, one guarded read each.
AnvilResult read_province_owners(const WorldLayout& l, std::vector<std::uint64_t>& owners);
// The text of an owner tag as read_province_owners gives it ("" when none).
AnvilGameTag owner_text(const WorldLayout& l, std::uint64_t owner);

// What the hook on the game's peace sees for anvil-game.peace (1.29.0): the
// offer's two negotiators (the game's 8-byte tags), whether the side that takes
// demanded it, how many terms were chosen, and the running war in which the two
// are on opposite sides (0 when none or when it cannot be read).
struct PeaceSeen {
    std::uint64_t giver = 0;
    std::uint64_t taker = 0;
    bool demand = false;
    std::uint32_t terms = 0;
    std::uint64_t war = 0;
};

// The game's peace offer, `offer`: the negotiators at +0x10 (gives) and +0x18
// (takes), the demand flag at +0x20 and the valid terms at +0x88 (a vector of
// pointers; a chosen term has its byte at +0x20 set). Guarded reads only, any
// thread. False when a read of the offer faults; a war that cannot be read is 0.
bool read_peace_offer(const WorldLayout& l, std::uintptr_t offer, PeaceSeen& out);

// Compares the provinces' owners day by day. The first list of a session is the
// baseline; so is a list of another length, which a session never has. Pure:
// it holds no game memory.
class OwnerTracker {
public:
    struct Change {
        std::int32_t province = 0;
        std::uint64_t owner = 0;     // as read_province_owners gives it
        std::uint64_t previous = 0;
    };
    std::vector<Change> update(std::uint64_t session, std::vector<std::uint64_t> owners);
    // Whether this session has its baseline.
    bool known(std::uint64_t session) const { return known_ && session == session_; }

private:
    bool known_ = false;
    std::uint64_t session_ = 0;
    std::vector<std::uint64_t> owners_;
};

AnvilResult read_war_ids(const WorldLayout& l, std::vector<std::uint64_t>& out);
AnvilResult read_war(const WorldLayout& l, std::uint64_t id, AnvilGameWar& out);
AnvilResult read_war_name(const WorldLayout& l, std::uint64_t id, std::string& utf8);
AnvilResult read_war_side(const WorldLayout& l, std::uint64_t id, std::uint32_t side, std::vector<AnvilGameTag>& out);
// The war's start date in hours, as the game's start date getter gives it: the
// first history entry dated after year 1, else 1 January of year 1.
// ANVIL_ERROR_NOT_DECLARED when the build has no start date symbol.
AnvilResult read_war_start(const WorldLayout& l, std::uint64_t id, std::int32_t& hours);
// A war that read_war_ids has just listed, read without looking it up in the
// list again: for anvil-game's own daily pass over the running wars, which
// holds the list and runs no game code in between. An id from a plugin goes
// through the reads above, which check it first.
AnvilResult read_listed_war(const WorldLayout& l, std::uint64_t id, AnvilGameWar& out);
AnvilResult read_listed_war_name(const WorldLayout& l, std::uint64_t id, std::string& utf8);
AnvilResult read_listed_war_start(const WorldLayout& l, std::uint64_t id, std::int32_t& hours);

#ifdef ANVIL_GAME_COUNT_READS
// The guarded reads of game memory so far and the bytes they copied, for the
// tests that count what a call costs. Built into the tests only, never into
// the plugin.
struct GuardedReads {
    std::uint64_t reads = 0;
    std::uint64_t bytes = 0;
};
GuardedReads guarded_reads();
#endif

AnvilResult read_modifier_id(const WorldLayout& l, std::string_view key, std::int32_t& id);
AnvilResult read_country_modifier(const WorldLayout& l, std::string_view tag, std::int32_t id, std::int32_t& value);
AnvilResult read_province_modifier(const WorldLayout& l, std::int32_t province, std::int32_t id, std::int32_t& value);
AnvilResult read_country_units(const WorldLayout& l, std::string_view tag, std::vector<std::uint64_t>& out);
AnvilResult read_unit(const WorldLayout& l, std::string_view tag, std::uint64_t id, AnvilGameUnit& out);
AnvilResult read_unit_name(const WorldLayout& l, std::string_view tag, std::uint64_t id, std::string& utf8);
AnvilResult read_unit_leader_name(const WorldLayout& l, std::string_view tag, std::uint64_t id, std::string& utf8);
AnvilResult read_selected_units(const WorldLayout& l, std::vector<AnvilGameUnitRef>& out);

// `kind` is ANVIL_GAME_MONARCH_*; the caller checks it. out.birth.session is 0.
AnvilResult read_monarch(const WorldLayout& l, std::string_view tag, std::uint32_t kind, AnvilGameMonarch& out);
AnvilResult read_monarch_name(const WorldLayout& l, std::string_view tag, std::uint32_t kind, std::string& utf8);
AnvilResult read_monarch_dynasty(const WorldLayout& l, std::string_view tag, std::uint32_t kind, std::string& utf8);

AnvilResult read_flag_id(const WorldLayout& l, std::string_view name, std::int32_t& id);
AnvilResult read_flag_name(const WorldLayout& l, std::int32_t id, std::string& utf8);
AnvilResult read_country_flags(const WorldLayout& l, std::string_view tag, std::vector<FlagEntry>& out);
AnvilResult read_province_flags(const WorldLayout& l, std::int32_t province, std::vector<FlagEntry>& out);
AnvilResult read_monarch_flags(const WorldLayout& l, std::string_view tag, std::uint32_t kind, std::vector<FlagEntry>& out);
AnvilResult read_global_flags(const WorldLayout& l, std::vector<FlagEntry>& out);

AnvilResult read_country_variables(const WorldLayout& l, std::string_view tag, std::vector<VariableEntry>& out);
AnvilResult read_province_variables(const WorldLayout& l, std::int32_t province, std::vector<VariableEntry>& out);
// One variable by its name (UTF-8, or the game's own bytes), as the list's
// game_text_is would find it, without reading the whole list: the bucket of
// the name's hash first (the game's own lookup), then, when the name is not
// there or the map has no buckets on this build, the list one name at a time.
// A name the game holds byte for byte wins over one that only converts to it.
// ANVIL_ERROR_NOT_FOUND when the scope has no such variable.
AnvilResult find_country_variable(const WorldLayout& l, std::string_view tag, std::string_view name,
                                  std::int32_t& value);
AnvilResult find_province_variable(const WorldLayout& l, std::int32_t province, std::string_view name,
                                   std::int32_t& value);
// The game's hash of a variable's name (symbol variable_hash): 32-bit FNV-1
// over the bytes up to the first NUL, each sign-extended.
std::uint32_t variable_name_hash(std::string_view name);

// The pending list now, in the game's order.
AnvilResult read_pending_keys(const WorldLayout& l, std::vector<PendingKey>& out);
// An entry of the list by its key, as AnvilGamePendingEvent: NOT_FOUND when it
// is no longer there. The country follows the game's rule (where the game
// triggers an event): the override tag when it is set, else the scope's country, and
// for a tag that is not valid the owner of the scope's province.
// out.auto_select.session is 0.
AnvilResult read_pending(const WorldLayout& l, const PendingKey& key, AnvilGamePendingEvent& out);
// Its event's key (`title` false) or its title's localisation key.
AnvilResult read_pending_text(const WorldLayout& l, const PendingKey& key, bool title, std::string& utf8);

// `kind` is ANVIL_GAME_STATISTIC_*; the caller checks it.
AnvilResult read_statistics(const WorldLayout& l, std::string_view tag, std::uint32_t kind,
                            std::vector<AnvilGameStatisticPoint>& out);

AnvilResult read_country_timed(const WorldLayout& l, std::string_view tag, std::vector<TimedEntry>& out);
AnvilResult read_province_timed(const WorldLayout& l, std::int32_t province, std::vector<TimedEntry>& out);
// The province's triggered modifiers; each entry has only its `key`.
AnvilResult read_province_triggered(const WorldLayout& l, std::int32_t province, std::vector<TimedEntry>& out);
// NOT_FOUND while no province view is shown.
AnvilResult read_province_view(const WorldLayout& l, std::int32_t& province);
// 0 while none has been selected.
AnvilResult read_selected_province(const WorldLayout& l, std::int32_t& province);
// Calls the game's pick at the client point; 0 off the map.
AnvilResult pick_province(const WorldLayout& l, std::int32_t x, std::int32_t y, std::int32_t& province);
// Calls the game's pick of a selectable at the client point; NOT_FOUND for no unit.
AnvilResult pick_unit(const WorldLayout& l, std::int32_t x, std::int32_t y, AnvilGameUnitRef& out);
// Calls the game's GetSelectableRegions for the fleet `id` of `tag` and its
// owner, and keeps the coast list (ANVIL_GAME_EXPLORE_COAST) or the sea list
// (ANVIL_GAME_EXPLORE_SEA); the caller checks `explore`. INVALID_ARGUMENT for
// an army. Every index is checked against the map's regions.
AnvilResult read_exploration_regions(const WorldLayout& l, std::string_view tag, std::uint64_t id, std::int32_t explore,
                                     std::vector<std::int32_t>& out);
// The region's translation (`key` false) or its script key, as UTF-8;
// NOT_FOUND for an index past the map's regions.
AnvilResult read_region_text(const WorldLayout& l, std::int32_t region, bool key, std::string& utf8);
// A country's name, or with `adjective` its adjective, as the game shows it:
// the game's getter of its tag, called under a guard. ANVIL_ERROR_NOT_DECLARED
// when the getters are absent on this build.
AnvilResult read_country_text(const WorldLayout& l, std::string_view tag, bool adjective, std::string& utf8);
// The game's text for a localisation key, through its lookup: ANVIL_ERROR_NOT_FOUND
// for a key it does not have, ANVIL_ERROR_NOT_DECLARED when the lookup is absent.
AnvilResult read_localised(const WorldLayout& l, std::string_view key, std::string& utf8);

// `kind` is ANVIL_GAME_RELATION_*; the caller checks it. Each relation must
// name the country as `first` or `second`.
AnvilResult read_relations(const WorldLayout& l, std::string_view tag, std::uint32_t kind, std::vector<RelationEntry>& out);
AnvilResult read_subject_type(const WorldLayout& l, std::string_view overlord, std::string_view subject, std::string& utf8);
// out.size is left as it is. NOT_FOUND for a country without provinces and
// for an index the opinion cache does not reach: never the game's fallback.
AnvilResult read_diplomacy_status(const WorldLayout& l, std::string_view from, std::string_view to,
                                  AnvilGameDiplomacyStatus& out);
AnvilResult read_rivals(const WorldLayout& l, std::string_view tag, std::vector<AnvilGameTag>& out);
AnvilResult read_overlord(const WorldLayout& l, std::string_view tag, AnvilGameTag& out);
AnvilResult read_subjects(const WorldLayout& l, std::string_view tag, std::vector<AnvilGameTag>& out);
// `key` is ANVIL_GAME_KEY_*: INVALID_ARGUMENT for another, and for trade
// goods of a country. NOT_FOUND when the pointer is null.
AnvilResult read_province_key(const WorldLayout& l, std::int32_t province, std::uint32_t key, std::string& utf8);
AnvilResult read_country_key(const WorldLayout& l, std::string_view tag, std::uint32_t key, std::string& utf8);

// A getter of 3 bytes that returns a constant bool: xor al,al; ret or mov al,1; ret.
bool decode_bool_getter(const std::uint8_t* code, std::size_t size, bool& value);

// For anvil-game.commands: the country the player commands, the root's player
// and never the observed one (ANVIL_ERROR_NOT_FOUND in observe mode), and a
// unit's object with what read_unit answers for it.
AnvilResult read_own_country(const WorldLayout& l, AnvilGameTag& out);
AnvilResult read_unit_object(const WorldLayout& l, std::string_view tag, std::uint64_t id, std::uintptr_t& unit,
                             AnvilGameUnit& out);

// The constant a getter of 3 or 6 bytes returns: xor eax,eax; ret (0) or
// mov eax,imm32; ret. False for any other code.
bool decode_constant_getter(const std::uint8_t* code, std::size_t size, std::int64_t& value);

// The bucket the game files a tag in: its three characters, upper-cased, summed, & mask.
std::uint32_t tag_bucket(std::string_view tag, std::uint32_t mask);

// The game's text as UTF-8. Valid UTF-8 stays, as Mei keeps it; anything else
// is Windows-1252, without its colour codes (§ and the character after it).
std::string game_text_to_utf8(std::string_view text);

// Whether the game's text is the name a caller gives: its own bytes, or the
// UTF-8 that game_text_to_utf8 hands out for it. Only a text with a byte above
// 0x7F is converted, so an ASCII name costs a comparison.
bool game_text_is(std::string_view game, std::string_view name);

// The longest start of `text` that fits `capacity - 1` bytes without cutting a
// character: what a caller's buffer gets, with its NUL.
std::size_t fit_utf8(std::string_view text, std::size_t capacity);

}  // namespace anvil_game
