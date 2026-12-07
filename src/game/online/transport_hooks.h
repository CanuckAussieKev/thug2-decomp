#pragma once

// NOT ORIGINAL - what the online session gives the network transport (engine/net), set once at start-up, before any of
// the original's code runs: the check on messages we send (net_app.h, net_outbound.h - THUGPRO's additions and each
// receiving game's compression included), the check on received messages (net_dispatcher.h, net_guards.h), and the
// THUGPRO peer mode's time-of-day unlock (thugpro_peer.h). The transport knows nothing of the session; without this
// call all are off.
namespace online {

void install_transport_hooks();

} // namespace online
