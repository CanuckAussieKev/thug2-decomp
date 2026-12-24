#pragma once

#include <string>

#include "engine/file/disk.h"

// NOT ORIGINAL (round FASTBOOT2) - the start-up's files read ahead. From launch to the main menu the game asks Windows
// about 11,000 things, one after another on its main thread: whether a file is in one of the folders it looks in, what
// is in it. Each waits for the disk and for whatever watches files being opened; with the files still in Windows'
// memory that came to half a second of the start-up, with none of them there to two seconds and more - the same game
// started in 2.5 s or in 5.
//
// So the questions a start asks are kept (the list file), and the next start asks them again at once, on several
// threads, in the order they came, while the main thread is still reading the settings: the answers are this run's own,
// only early. The main thread is then given them from memory. A question the list doesn't have, or one it gets to first,
// goes to the disk as ever; a file written, moved or removed meanwhile is asked about again. Nothing here knows any
// file's name: a changed start-up corrects the list by itself, and with no list (the first start) all is as without.
//
// Only the game's data is kept this way (a folder called data, thug2-decomp-data or thug2-decomp-ts on the path): never
// the settings, saves and logs, which are written by other means too. Over at the first menu (end) - in a start
// straight into a level (-level / -edit) once that level is up (game/front_end/start_level.cpp, round EDMAKE4) -: the
// memory is given back and every call goes straight to the disk. (It knows only the game's own writes: a file another program changes
// while it is on is read as it was at the start.)
namespace fs::boot_files {

// `under` (the operating system's files) with the read-ahead in front of it: what app/ installs. The questions in
// `list_file` (under `folder`, the game's, which relative paths are in too) begin to be asked here.
Disk& begin(Disk& under, std::string folder, std::string list_file);
// The start-up over: the memory given back; with `keep_list` (it came to the main menu, as most starts do) the
// questions it asked kept for the next one, if they aren't the list's already. Once; nothing without begin.
void end(bool keep_list);

} // namespace fs::boot_files
