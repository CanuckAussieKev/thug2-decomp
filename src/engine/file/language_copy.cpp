// NOT ORIGINAL - a data file's copy in the game's language (language_copy.h).

#include "engine/file/language_copy.h"

#include <cstring>
#include <span>
#include <string_view>

#include "base/core/checked_index.h"
#include "base/core/language.h"

namespace file::language_copy {

namespace {
bool& enabled_flag()
{
    static bool on = true;
    return on;
}
} // namespace

std::string_view suffix(int language)
{
    if (language == core::kLanguageFrench) {
        return ".fr";
    }
    if (language == core::kLanguageGerman) {
        return ".de";
    }
    return {};
}

bool path_of(std::span<char> path, std::string_view disk_path, int language)
{
    const std::string_view own = suffix(language);
    if (own.empty() || disk_path.size() + own.size() + 1 > path.size()) {
        return false;
    }
    std::memcpy(path.data(), disk_path.data(), disk_path.size());
    std::memcpy(path.subspan(disk_path.size()).data(), own.data(), own.size());
    core::at(path, disk_path.size() + own.size()) = '\0';
    return true;
}

void set_enabled(bool on) { enabled_flag() = on; }

bool enabled() { return enabled_flag(); }

} // namespace file::language_copy
