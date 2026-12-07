// The online session's hooks into the network transport (see transport_hooks.h).

#include "game/online/transport_hooks.h"

#include "engine/net/net_dispatcher.h"
#include "game/online/net_guards.h"
#include "game/online/net_outbound.h"
#include "game/online/thugpro_peer.h"

namespace online {

void install_transport_hooks()
{
    outbound::install();
    thugpro::install();
    net::set_received_message_check(&guards::check_received_message);
}

} // namespace online
