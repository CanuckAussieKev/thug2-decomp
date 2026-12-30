#pragma once

// NOT ORIGINAL - the Look panel's settings (render_pc/look_panel.h: the visuals edited while the game runs): which of the
// settings model's settings it offers, in which section, as what control and over what range - and which of them a level
// can have for itself (its look: engine/gfx/light_file.h LightFile::look, over the player's own values while the level is
// played - settings_state.h set_level_look). One table: the panel is drawn from it, a level's look is checked against it,
// and thug2_options_check holds it against the model (check_table: every setting the renderer changes while it runs is
// offered here or named as left out).
//
// A level's look holds how the level should look (its time, its air, its exposure and colours, its weather, its water),
// never what the machine can do (ray tracing, an effect's switch or its quality): those stay the player's.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "engine/config/settings_model.h"

namespace config::look {

enum class Section : uint8_t { kTime, kSky, kColour, kCamera, kWater, kWeather, kStreet, kSurfaces, kStyle, kLight };
inline constexpr int kSectionCount = static_cast<int>(Section::kLight) + 1;
const char* section_name(Section section);

// The control: kPlain the setting's own (a switch: a tick box; its choices: a list), the others as named - an `auto`
// kind has a tick box for the setting's "auto" beside its control; kSteps a slider of whole numbers.
enum class Shape : uint8_t { kPlain, kSlider, kSteps, kAutoSlider, kColour, kAutoColour, kTime };

struct Knob {
    const char* key; // ([Graphics])
    Section section;
    bool per_level; // a level's look can hold it
    Shape shape = Shape::kPlain;
    float least = 0.0F; // (a slider's)
    float most = 0.0F;
    const char* label = nullptr; // (null: the model's)
};
const std::vector<Knob>& knobs();
// `key`'s ([Graphics], any case), null when the panel doesn't offer it.
const Knob* knob_of(const std::string& key);

// A level's look, as its light file holds it: [Graphics] keys and values, in the table's order.
using Look = std::vector<std::pair<std::string, std::string>>;
// `asked` as the game can use it: unknown keys, keys a level can't have and values the setting doesn't take left out (each
// named in `dropped`, a line), the rest in the table's order, spelt as the model spells them.
Look checked(const Look& asked, std::string* dropped);
// The look as the settings' slots (settings_model.h IniValues).
IniValues slots(const Look& look);
// `ini` with the level's look over it - none of it while the look is Classic or [Graphics] level_looks=0.
IniValues with_level_look(const IniValues& ini, const IniValues& level_look);

// What is wrong with the table, one line each ("" when nothing).
std::string check_table();

} // namespace config::look
