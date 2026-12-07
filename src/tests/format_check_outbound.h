#pragma once

// NOT ORIGINAL - thug2_format_check's outbound network check cases (format_check_outbound.cpp, wire/outbound_rules.h):
// each rule for each kind of receiving game, the message ids each game knows, generated traffic of every id (nothing
// a receiver hasn't gets through), the compression each game gets, chat in either layout, and the overlay's table.
namespace format_check_outbound {

// Returns the number of failures.
int run();

} // namespace format_check_outbound
