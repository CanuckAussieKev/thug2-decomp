// NOT ORIGINAL - thug2_language_copy_check.exe: a data file's copy in the game's language (engine/file/language_copy.h).
// A small game folder is made in the system's temporary folder - a script and its French copy beside it
// (levels.qb.fr), as tools/qbjs/unpack_game.ts leaves them - and the game's file calls (file::unseal / get_take_in,
// is_present, the loose path the asynchronous reads open) are asked for the script in each case: English reads the
// English file, French the copy, German (no copy) the English file, and French with the copies off (TypeScript mode)
// the English file. The sources are the game's own, in its order (app/main.cpp).
//   thug2_language_copy_check
// Exit code: 0 when every check passed, 1 when one failed.

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <vector>

#include "base/core/language.h"
#include "engine/file/disk.h"
#include "engine/file/file_load.h"
#include "engine/file/file_sources.h"
#include "engine/file/file_system.h"
#include "engine/file/language_copy.h"
#include "engine/sys/game_config.h"
#include "fs_win32/win32_disk.h"
#include "tests/no_error_dialogs.h"

namespace {

int g_checked = 0;
int g_failed = 0;

void expect(bool ok, const std::string& what)
{
    ++g_checked;
    if (!ok) {
        ++g_failed;
    }
    std::printf("%s: %s\n", ok ? "ok" : "FAIL", what.c_str());
}

void write_plain(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

// A data file read as the game reads it (file::unseal, its size, its bytes); "missing" when it isn't there.
std::string read(const char* name)
{
    file::Hdl file = file::unseal(name, "rb");
    if (!file) {
        return "missing";
    }
    std::vector<char> bytes(file::get_file_size(file));
    file::get_take_in(bytes.data(), 1, static_cast<int>(bytes.size()), file);
    file::shut(file);
    return {bytes.begin(), bytes.end()};
}

// The loose path the game's own readers would open (FileSystem::loose_path).
std::string loose(const char* name)
{
    std::array<char, fs::kLoosePathSize> path{};
    return fs::file_system().loose_path(name, path) ? std::string(path.data()) : "none";
}

} // namespace

int main()
{
    tests::no_error_dialogs();
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "thug2_language_copy_check";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "Data" / "scripts" / "game");
    write_plain(root / "Data" / "scripts" / "game" / "levels.qb", "english");
    write_plain(root / "Data" / "scripts" / "game" / "levels.qb.fr", "francais");
    write_plain(root / "Data" / "scripts" / "only.qb.fr", "seulement");
    std::filesystem::current_path(root); // (the Data folder's paths are relative: "data\...")

    fs::install_disk(fs::win32::disk());
    fs::file_system().add(file::archive_source());
    fs::file_system().add(file::language_copy_source());
    fs::file_system().add(file::data_folder_source());

    expect(file::language_copy::suffix(core::kLanguageFrench) == ".fr", "French's suffix is .fr");
    expect(file::language_copy::suffix(core::kLanguageGerman) == ".de", "German's suffix is .de");
    expect(file::language_copy::suffix(core::kLanguageEnglish).empty(), "English has none");
    std::array<char, 8> small{};
    expect(!file::language_copy::path_of(small, "data\\levels.qb", core::kLanguageFrench), "a path that doesn't fit");

    const char* const kLevels = "scripts\\game\\levels.qb";
    game_config::get_language() = core::kLanguageEnglish;
    expect(read(kLevels) == "english", "English: the file itself");
    game_config::get_language() = core::kLanguageFrench;
    expect(read(kLevels) == "francais", "French: its French copy");
    expect(read("scripts/game/LEVELS.qb") == "francais", "French: the copy by any spelling of the name");
    expect(loose(kLevels) == "data\\scripts\\game\\levels.qb.fr", "French: the loose path is the copy's");
    expect(file::is_present("scripts\\only.qb"), "French: a file there only as its copy is there");
    game_config::get_language() = core::kLanguageGerman;
    expect(read(kLevels) == "english", "German, no copy: the file itself");
    expect(!file::is_present("scripts\\only.qb"), "German: the French copy isn't German's");
    game_config::get_language() = core::kLanguageFrench;
    file::language_copy::set_enabled(false);
    expect(read(kLevels) == "english", "French with the copies off (TypeScript mode): the file itself");
    expect(loose(kLevels) == "data\\scripts\\game\\levels.qb", "... and its loose path");
    file::language_copy::set_enabled(true);

    std::filesystem::current_path(std::filesystem::temp_directory_path());
    std::filesystem::remove_all(root);
    std::printf("%d checks, %d failed\n", g_checked, g_failed);
    return g_failed == 0 ? 0 : 1;
}
