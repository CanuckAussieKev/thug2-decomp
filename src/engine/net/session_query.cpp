// The engine's questions to the online session (see session_query.h).

#include "engine/net/session_query.h"

#include <cstdint>
#include <bitset>

#include "base/core/enum_ops.h"
#include "engine/net/net_app.h"
#include "engine/net/net_client.h"
#include "platform/run_log.h"

namespace net {

namespace {

SessionQueries& installed_queries()
{
    static SessionQueries queries;
    return queries;
}

constexpr size_t kMessageIds = 0x100;

// A message for a gone guest: dropped, its id logged the first time.
void log_dropped(wire::MessageId id)
{
    static std::bitset<kMessageIds> logged;
    const auto index = static_cast<size_t>(core::to_underlying(id));
    if (!logged.test(index)) {
        logged.set(index);
        get_log("network: message 0x%02X for the host with no guest (the server left) - dropped", static_cast<unsigned>(index));
    }
}

} // namespace

void install_session_queries(const SessionQueries& queries) { installed_queries() = queries; }

bool in_net_game() { return installed_queries().in_net_game != nullptr && installed_queries().in_net_game(); }

bool own_player_client(uint32_t object_id, Guest** app)
{
    return installed_queries().own_player_client != nullptr && installed_queries().own_player_client(object_id, app);
}

bool manager_in_net_game()
{
    return installed_queries().manager_in_net_game != nullptr && installed_queries().manager_in_net_game();
}

AppHost* client_app(int index)
{
    return installed_queries().client_app != nullptr ? installed_queries().client_app(index) : nullptr;
}

void send_to_host(Guest* guest, NetMessageInfo* desc)
{
    if (!guest) {
        log_dropped(desc->ident());
        return;
    }
    guest->send_to_host(desc);
}

void send_bulk_to_host(Guest* guest, const BulkToHost& bulk)
{
    if (!guest) {
        log_dropped(bulk.msg_id);
        return;
    }
    guest->send_bulk_to_host(bulk.msg_id, bulk.size, bulk.data, bulk.desc, bulk.group_id, bulk.queue_all_pieces,
                             bulk.borrow_caller_buffer);
}

uint32_t guest_clock(const AppHost* guest) { return guest ? guest->clock() : 0U; }

} // namespace net
