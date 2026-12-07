#pragma once

// NOT ORIGINAL - thug2_format_check's received-text cases (format_check_text.cpp, wire/received_text.h): what a text
// another game sends becomes - escape codes kept only when whole and valid, control bytes, long words, line breaks,
// fields without their end - and that a text a player types is left exactly as it was. Round FIX-TEXT.
namespace format_check_text {

// Returns the number of failures.
int run();

} // namespace format_check_text
