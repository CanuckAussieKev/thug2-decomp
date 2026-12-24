#pragma once

#include <cstdio>
#include <string>
#include <string_view>


// NOT ORIGINAL - (round EDUI) text that goes to and from the OS is UTF-8 in the program: a path, a setting, a message
// box's text. These are the platform's ways across to Windows' wide (UTF-16) calls, so that a game folder under
// C:\Users\Jörg\... (or any name outside the system's code page) works the same as C:\Games: the game folder's path
// (run_log.h game_folder_path), the ini and the log, the game's files (fs_win32), the editor's layouts and tools.
// A text that isn't well-formed UTF-8 (text::is_utf8) is taken as the system's code page - a name made by an older
// build or read from an old file - so nothing that worked before stops working.
namespace platform {

// UTF-8 (else the system's code page) -> UTF-16, and back to UTF-8.
std::wstring wide(std::string_view text);
std::string utf8(std::wstring_view text);

// A module's file (nullptr: the exe) as UTF-8, at any length ("" when it can't be read).
std::string module_file(void* module);

// The ini functions with UTF-8 paths, sections, keys and values (GetPrivateProfileStringW / IntW,
// WritePrivateProfileStringW). ini_text: the value (or `fallback`), cut at `most` characters; ini_write's `value`
// null takes the key out. The file itself stays as it is (the system's code page, as Windows writes it).
std::string ini_text(const char* path, const char* section, const char* key, const char* fallback,
                     std::size_t most);
int ini_int(const char* path, const char* section, const char* key, int fallback);
bool ini_write(const char* path, const char* section, const char* key, const char* value);

// A file opened at a UTF-8 path, as std::fopen / _fsopen with the same mode (`share`: _fsopen's _SH_* - 0: fopen's).
std::FILE* open_file(const char* path, const char* mode, int share = 0);

// An environment variable as UTF-8 ("" when unset).
std::string environment(const char* name);

} // namespace platform
