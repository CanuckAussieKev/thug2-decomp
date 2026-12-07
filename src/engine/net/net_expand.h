#pragma once

#include <cstdint>
#include <span>

// NOT ORIGINAL - a received compressed message's stream expanded (handle_compressed_messages, net_app_messages.cpp;
// the methods: net_compress.h - 1 run-length, 2 LZSS, 3 THUGPRO's LZHAM, TP-R11). A received stream comes from
// another player, so nothing in it is trusted: the original's decoders read past a stream that ends inside a code
// and wrote as much as the stream said. Here each stream is walked first, and expanded only when it is whole and
// comes to exactly the size the header gave (`out`'s size) - what the original's own size check accepted; the
// decoders never read past the stream or write past `out`. Kept apart from the rest of the network code (it uses no
// heap and no connection) so that the network fuzz check (src/tests/netin_check.cpp) runs it as the game does.
namespace net {

// Whether `stream` (method `method`) expands to exactly out.size() bytes; `out` then holds them.
bool expand_compressed(uint8_t method, std::span<const uint8_t> stream, std::span<uint8_t> out);

} // namespace net
