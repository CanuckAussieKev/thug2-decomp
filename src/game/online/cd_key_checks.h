#pragma once

#include <cstdint>

namespace net {
struct AppHost;
struct Conn;
} // namespace net

// NOT ORIGINAL - the host's GameSpy CD-key checks, one per joined connection (round FIX-SDK, RT-C-02 / -14).
// The original gives the CD-key SDK (gcd_authenticate_user) a block holding the joined connection's pointer and
// forgets it: when the joiner leaves before the key server answers (or the 6-second timeout passes), the answer
// (client_authorized) reads and writes the freed connection; and the joiner's join request (message 80) was honoured
// before any answer came. Here the check is known by the connection's running number (Conn::ident - never reused, and
// the CD-key SDK's local id already), the connection is looked up when the answer comes, a check whose connection is
// gone is cancelled in the SDK before it can answer (sweep, before each gcd_think), and a connection whose check is
// still waiting may not send its join request.
namespace online::cd_key_checks {

// The most checks open at once (pending or passed and not yet ended); a join past it is refused as "full".
constexpr int kMaxChecks = 64;

// A check started for connection `conn_ident` (pending). False: no room.
bool begin(uint32_t conn_ident);
// Whether connection `conn_ident`'s check is still waiting for the key server's answer.
bool awaiting(uint32_t conn_ident);
// The key server's answer for `conn_ident`: its connection in `host` when the check was waiting and the connection is
// still there (then the check is passed, or ended when `passed` is false); null otherwise - an answer for nothing,
// ignored.
net::Conn* conclude(net::AppHost* host, uint32_t conn_ident, bool passed);
// Every check whose connection is no longer in `host` (or every check, `host` null) ended: `cancel(ident)` for each
// (the CD-key SDK's gcd_disconnect_user - no answer comes for it after this). Returns how many were ended.
int sweep(net::AppHost* host, void (*cancel)(int conn_ident));
// Every check forgotten (the SDK's gcd_disconnect_all ended them).
void forget_all();
// The checks open now (for checks).
int open_count();

} // namespace online::cd_key_checks
