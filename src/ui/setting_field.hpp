// A setting's control in the Plugins tab, for both apps (ADR 0013, point 9;
// docs/ui-guidelines.md §5): the yes/no toggle, the number field, the choice
// and the text field. A host's draw_setting_control (plugins_view.hpp) picks
// the one for the setting's type, hands it the value its source holds, and
// writes the value a field returns: the overlay through anvil.control, the
// Manager into the player's settings file.
//
// A key setting's control stays the host's: only the overlay sees the game's
// key presses, so it records one, and the Manager takes the key's name.
//
// What the apps draw differently today is a field of NumberField or an
// argument, not a second control: a slider for a number with both limits (the
// overlay), step buttons (the Manager), and the text field's width.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace anvil::ui {

// What the player is typing or dragging and has not committed yet, by a key
// of the host's ("<plugin>/<setting>"). The host keeps one for its tab and
// drops an entry when it writes that setting some other way (a reset, Undo).
struct Number {
    int64_t integer = 0;
    double real = 0.0;
    bool operator==(const Number&) const = default;
};
struct FieldEdits {
    std::map<std::string, Number> numbers;
    std::map<std::string, std::string> texts;
    void erase(const std::string& key) {
        numbers.erase(key);
        texts.erase(key);
    }
    void clear() {
        numbers.clear();
        texts.clear();
    }
};

// A yes/no setting acts at once, so it is a toggle with its label after it
// (setting_label). True when the player switched it: `on` is the new state.
bool flag_field(const std::string& label, bool& on);

struct NumberField {
    bool integer = true;  // which member of Number holds the value, the limits and the step
    bool has_min = false;
    bool has_max = false;
    Number min, max;
    // Step buttons beside the field; zero for none.
    Number step;
    // With both limits, a slider in place of the field.
    bool slider = false;
};

// A number, in the width the caller set for the next item. True when the
// player committed a value other than `value`, which then holds it: on
// leaving the field, on Enter, on releasing the slider, or on a step button.
// The value is kept inside the limits the field declares.
bool number_field(const std::string& label, const NumberField& field, Number& value, FieldEdits& edits, const std::string& key);

// One of `options` (their labels), in the width the caller set. `unknown` is
// shown when `index` names none of them. True when the player picked another
// option: `index` is its place.
bool choice_field(const std::string& label, const std::vector<std::string>& options, int& index, const std::string& unknown);

// A text, `width` wide (0: the width the caller set). True when the player
// committed a text other than `value`, which then holds it: on leaving the
// field or on Enter. A text left unchanged shows `value` again.
bool text_field(const std::string& label, std::string& value, FieldEdits& edits, const std::string& key, float width = 0.0f);

// A value as the player reads it beside a control ("default: on"): a yes/no
// setting, a choice (its label, else its name) and a key (its name, or "no key").
std::string shown_flag(bool on);
std::string shown_option(const std::string& label, const std::string& name);
std::string shown_key(const std::string& name);

}  // namespace anvil::ui
