#pragma once

#include <cstdint>
#include <string>

// NOT ORIGINAL - script errors the original crashes on, made safe. A script command that reads through a null pointer
// in the original (a name that is neither a script nor a command run on an object, a component member function on an
// object without that component, a screen element command naming an element that isn't there) logs a script error
// here and does nothing instead. Only where the original would crash: every script that runs in the original runs the
// same here.
namespace script {

// A checksum's name, or "0x<checksum>" (its own string: safe to use twice in one line).
std::string name_text(uint32_t checksum);

// "script error: <script>: <what> - skipped (the original crashes here)" in the log, the first time for this script and
// subject (the first 64 pairs: a loop that repeats the error doesn't flood the log).
void report_script_error(uint32_t script, uint32_t subject, const std::string& what);

} // namespace script
