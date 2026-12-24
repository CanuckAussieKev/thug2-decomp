#pragma once

namespace fs {
class Disk;
} // namespace fs

// NOT ORIGINAL - Win32's fs::Disk (engine/file/disk.h; app/ installs it first): each method is the Win32 or C runtime
// call the game made at that place (CreateFile, ReadFile, _fsopen, FindFirstFile...), with the same arguments - wide,
// from UTF-8 paths (platform/utf8_text.h). The one
// place the game's code opens, reads, lists or removes files (tools/file_calls.test.ts) - but the logs, the ini and the
// crash reports, which stay in the platform layer.
namespace fs::win32 {

Disk& disk();

} // namespace fs::win32
