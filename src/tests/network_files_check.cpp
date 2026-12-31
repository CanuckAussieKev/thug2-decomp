// NOT ORIGINAL - thug2_network_files_check.exe: the data overlay's network variants (engine/file/data_overlay.h, round
// NETSCOPE). An overlay is made next to this program - a level's script file, its collision, a file without a variant
// and a variant without its file - and the game's file calls (file::unseal / get_take_in, is_present, the loose path
// the pre archives and the asynchronous reads are told) are asked for them outside a network game and in one (the
// session's answer replaced: nothing goes near a network). The sources are the game's own, in its order.
//   thug2_network_files_check
// Exit code: 0 when every check passed, 1 when one failed.

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <vector>

#include "engine/file/data_overlay.h"
#include "engine/file/disk.h"
#include "engine/file/file_load.h"
#include "engine/file/file_sources.h"
#include "engine/file/file_system.h"
#include "engine/net/session_query.h"
#include "fs_win32/win32_disk.h"
#include "tests/no_error_dialogs.h"

namespace {

int g_checked = 0;
int g_failed = 0;
bool g_net_game = false;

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
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

// A file read as the game reads it; "missing" when it isn't there.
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

std::string loose(const char* name)
{
    std::array<char, fs::kLoosePathSize> path{};
    return fs::file_system().loose_override(name, path) ? std::filesystem::path(path.data()).filename().string()
                                                        : "none";
}

} // namespace

int main()
{
    tests::no_error_dialogs();
    fs::install_disk(fs::win32::disk());
    const std::filesystem::path overlay = frontend::data_overlay::get_folder();
    if (std::filesystem::exists(overlay)) {
        std::printf("FAIL: %s is there already - this check makes its own\n", overlay.string().c_str());
        return 1;
    }
    const std::filesystem::path level = overlay / "levels" / "netcheck";
    write_plain(level / "netcheck.qb", "own");
    write_plain(level / "netcheck_network.qb", "network");
    write_plain(level / "netcheck.col.xbx", "own col");
    write_plain(level / "netcheck_network.col.xbx", "network col");
    write_plain(level / "netcheck.tex.xbx", "one");
    write_plain(level / "only_network.qb", "only network");

    fs::file_system().add(file::overlay_source());
    fs::file_system().add(file::archive_source());
    fs::file_system().add(file::data_folder_source());
    net::install_session_queries({.manager_in_net_game = [] { return g_net_game; }});

    using frontend::data_overlay::network_variant;
    expect(network_variant("levels\\foun\\foun.col.xbx") == "levels\\foun\\foun_network.col.xbx",
           "the variant's name: before the file's first dot");
    expect(network_variant("levels/a.b/foun.qb") == "levels/a.b/foun_network.qb", "... not a folder's");
    expect(network_variant("foun") == "foun_network", "... at the end without one");

    const char* const kQb = "levels\\netcheck\\netcheck.qb";
    const char* const kCol = "levels\\netcheck\\netcheck.col.xbx";
    const char* const kTex = "levels\\netcheck\\netcheck.tex.xbx";
    expect(read(kQb) == "own", "outside a network game: the file itself");
    expect(loose(kCol) == "netcheck.col.xbx", "... and its loose path");
    expect(!file::is_present("levels\\netcheck\\only.qb"), "a file there only as its variant isn't there");
    g_net_game = true;
    expect(read(kQb) == "network", "in a network game: its network variant");
    expect(read("Data/Levels/NetCheck/NetCheck.qb") == "network", "... by any spelling of the name");
    expect(loose(kCol) == "netcheck_network.col.xbx", "... and its loose path");
    expect(read(kTex) == "one", "a file without a variant: the file itself");
    expect(read("levels\\netcheck\\only.qb") == "only network", "a file only network games have");
    g_net_game = false;
    expect(read(kQb) == "own", "after it: the file itself again");

    std::filesystem::remove_all(overlay);
    std::printf("%d checks, %d failed\n", g_checked, g_failed);
    return g_failed == 0 ? 0 : 1;
}
