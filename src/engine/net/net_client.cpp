// The network library's client (NetLink::Guest). See net_client.h.

#include "engine/net/net_client.h"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <cstring>
#include <iterator>
#include <memory>
#include <span>
#include <array>
#include <optional>

#include "wire/message_ids.h"
#include "engine/memory/manager.h"
#include "engine/memory/task_list.h"
#include "engine/lists/list_walk.h"
#include "engine/net/net_access_c.h"
#include "engine/net/net_app.h"
#include "engine/net/net_conn.h"
#include "engine/net/net_dispatcher.h"
#include "engine/sys/stopwatch.h"
#include "base/core/checked_index.h"
#include "base/core/span_copy.h"
#include "wire/net_wire.h"
#include "engine/net/transport.h"
#include "engine/net/net_address.h"
#include "engine/net/net_stamps.h"

namespace net {

namespace {
constexpr uint32_t kLatencyPadding = 100; // ms

constexpr int kAppTaskPriority = -2000;


uint32_t& get_timestamp(AppHost* app) { return app->clock(); }
Router* get_dispatcher(AppHost* app) { return &app->dispatcher(); }

// The first connection (lists::Hunt<Conn> over the App's connections; the search's vtable is 0x0064759C).
Conn* server_connection(AppHost* app)
{
    lists::Hunt<Conn> search;
    return search.head_element(&app->circuits());
}

} // namespace

// Shared with Server (net_server.cpp).
void construct_app_task(AppHost* app)
{
    app->set_send_task(std::make_unique<tasks::Task<AppHost>>(&AppHost::flush_outgoing_traffic, app, kAppTaskPriority));
}

// 0x0045A250
Guest::Guest(int flags) : AppHost(flags) { construct_app_task(this); }

// 0x00459EC0
bool Guest::prepare_all()
{
    set_linked_up(false);
    get_timestamp(this) = 0;
    if (!AppHost::prepare_all()) {
        return false;
    }
    Router* dispatcher = get_dispatcher(this);
    dispatcher->append_listener(wire::MessageId::kConnectionAccepted, on_link_accepted_msg, 3, nullptr, kListenerPriority);
    dispatcher->append_listener(wire::MessageId::kConnectionRefused, handle_connection_refused, 2, nullptr, kListenerPriority);
    dispatcher->append_listener(wire::MessageId::kConnectionTerminated, handle_connection_refused, 2, nullptr, kListenerPriority);
    dispatcher->append_listener(wire::MessageId::kClockStamp, on_clock_sync_msg, 3, nullptr, kListenerPriority);
    return true;
}

// 0x00459F40
bool Guest::dial_server(net::Address host)
{
    const auto ip = host.ip;
    const auto port = host.port;
    SocketAddress address = ipv4(ip, port);
    std::memset(std::data(address.zero), 0, sizeof(address.zero));
    std::memcpy(host_sock_addr_.data(), &address, sizeof(address));
    while (transport().connect(sock(), address) == kSocketError) {
        if (transport().last_error() != kErrorWouldBlock) {
            report_socket_error(this);
            return false;
        }
    }
    set_linked_up(ip != 0);
    return true;
}

// 0x00459DC0
void Guest::send_bulk_to_host(wire::MessageId msg_id, uint16_t size, void* data, const char* desc, wire::MessageGroup group_id,
                              bool queue_all_pieces, bool borrow_caller_buffer)
{
    if (Conn* server = server_connection(this)) {
        send_bulk_to_conn(server, {.msg_id_ = msg_id, .size = size}, data, desc, group_id, queue_all_pieces, borrow_caller_buffer);
    }
}

// 0x00459E50
void Guest::send_to_host(NetMessageInfo* desc)
{
    if (const Conn* server = server_connection(this)) {
        net::put_on_outbox(this, server->hdl(), desc);
    }
}

// 0x0045A300
// NOT ORIGINAL (round FIX-LINK): as the server's (net_server.cpp) - each datagram read before anything is made for it,
// a record for an unknown address only when the datagram is worth one, the host's through the session seal.
void Guest::pull_inbound()
{
    int from_length = sizeof(SocketAddress);
    SocketAddress from = {}; // (the original leaves it uninitialised: recv doesn't fill it in)
    if (has_no_socket(this)) {
        return;
    }
    int received = 0;
    for (bool again = true; again; again = received > 0) {
        uint8_t* buffer = receive_buffer().data();
        const SocketId socket = sock();
        if (!linked_up()) {
            received = transport().receive_from(socket, buffer, kReceiveBufferSize, 0, &from, &from_length);
        } else {
            received = transport().receive(socket, buffer, kReceiveBufferSize, 0);
        }
        if (received < 0) {
            transport().last_error(); // (read and dropped, as the original does)
            return;
        }
        inbound_byte_total() += received;
        const int size = ((flag_bits() & kAppSecure) != 0U) ? received - 2 : received;
        std::array<uint8_t, kReceiveBufferSize> opened{};
        const bool readable =
            pull_datagram(this, std::span<const uint8_t>(receive_buffer()).first(static_cast<size_t>(received)), opened);
        SocketAddress server{};
        std::memcpy(&server, host_sock_addr_.data(), sizeof(server));
        Conn* conn = net::find_conn_at_address(this, server.ip, port_of(server.port));
        if (!readable) {
            if (conn || !linked_up()) {
                if (auto handler = unknown_packet_sink()) {
                    handler(buffer, received, &from);
                }
            }
            continue;
        }
        const std::span<const uint8_t> packet = std::span<const uint8_t>(opened).first(static_cast<size_t>(size));
        if (conn) {
            const std::optional<std::span<const uint8_t>> kept = open_datagram(conn, packet);
            if (!kept || static_cast<int>(conn->incoming().used + kept->size()) >= static_cast<int>(kConnReceiveBufferSize)) {
                continue;
            }
            const uint32_t time = frame_clock::get_time();
            core::copy_into(*kept, vacant(conn->incoming()));
            conn->incoming().used += kept->size();
            add_packet_metric(&conn->receive_metrics(), received + kUdpOverheadBytes, get_timestamp(this));
            if (time > conn->last_heard_from()) {
                conn->set_last_heard_from(time);
            }
        } else if (!linked_up() && admits_outsider(packet)) {
            // from an unknown address
            if (Conn* fresh = net::opened_link(this, from.ip, port_of(from.port), (Conn::kFlagRemote | Conn::kFlagForeign))) {
                fresh->set_owner_app(this);
                core::copy_into(packet, vacant(fresh->incoming()));
                fresh->incoming().used = packet.size();
                mark_new_connection(fresh);
            }
        }
    }
}

// 0x00459FD0
void Guest::flush_outbox(Conn* conn)
{
    if (!transmit_due_now(this, conn)) {
        return;
    }
    bool done = false;
    for (bool again = true; again; again = !done) {
        if (!outgoing_backlog(this, conn)) {
            return;
        }
        if (net::over_bandwidth_budget(this, conn)) {
            return;
        }
        if (timestamp_due(this, conn)) {
            NetMessageInfo desc;
            construct_msg_desc(&desc);
            auto timestamp = static_cast<uint16_t>(conn->timestamp_out());
            desc.set_content(&timestamp);
            desc.set_byte_count(sizeof(timestamp));
            desc.set_ident(wire::MessageId::kClockStamp);
            desc.set_rank(kTopRank);
            net::put_on_outbox(this, conn->hdl(), &desc);
        }
        if (is_off_machine(conn) && !is_outsider(conn) && ((flag_bits() & kAppMeasureLatency) != 0U)) {
            NetMessageInfo desc;
            construct_msg_desc(&desc);
            uint32_t& sent = conn->ping_probe().probe_sent_at();
            uint32_t now = get_timestamp(this);
            if (sent == 0 || now - sent > max_latency()) {
                // a test due: if the last went unanswered, the latency is at least that much more
                if (sent > conn->ping_probe().echo_seen_at()) {
                    uint32_t latency =
                        (net::is_host_local(conn) ? 0 : static_cast<uint32_t>(conn->ping_probe().average_latency())) +
                        kLatencyPadding;
                    latency = std::min(latency, max_latency());
                    add_latency(conn, latency);
                }
                sent = now;
                desc.set_content(&now);
                desc.set_ident(wire::MessageId::kLatencyTest);
                desc.set_byte_count(sizeof(now));
                net::put_on_outbox(this, conn->hdl(), &desc);
            }
        }
        if (!bundle_messages(conn, kQueueNormal, false)) {
            done = true;
        }
        if (!bundle_messages(conn, kLaneOrdered, true)) {
            done = true;
        }
        if (!bundle_messages(conn, kLanePriority, true)) {
            done = true;
        }
        if (!bundle_messages(conn, kLaneOrdered, false)) {
            done = true;
        }
        if (!bundle_messages(conn, kLanePriority, false)) {
            done = true;
        }
        const int size = static_cast<int>(conn->outgoing().used);
        if (size > 0 && is_off_machine(conn)) {
            const uint8_t* packet = conn->outgoing().bytes.data();
            const bool sent = linked_up() ? net::post_out(this, packet, size, 0)
                                         : net::transmit_to(this, conn->remote_ip(), conn->port_no(), packet, size, 0);
            if (!sent) {
                mark_messages_for_retry(conn, conn->timestamp_out());
                conn->outgoing().used = 0;
                return;
            }
            outbound_byte_total() += size;
            add_packet_metric(&conn->send_metrics(), size + kUdpOverheadBytes, get_timestamp(this));
            conn->set_last_transmit_at(get_timestamp(this));
            force_send_now(conn, false);
            conn->outgoing().used = 0;
        }
        ++conn->timestamp_out();
    }
}

// 0x0045ABC0
int Guest::on_link_accepted_msg(InboundMsgCtx* context)
{
    context->set_acknowledge(true);
    return kResultPassOn;
}

// 0x0045ABD0
int Guest::handle_connection_refused(InboundMsgCtx* context)
{
    net::sever_link(context->receiver_app(), context->sender_conn());
    return kResultStop;
}

// 0x0045AA70
int Guest::on_clock_sync_msg(InboundMsgCtx* context)
{
    context->set_body_size(sizeof(uint16_t));
    if ((context->wire_options() & kPacketForeign) != 0U) {
        return kResultConsumed;
    }
    const auto stamp = net::wire::value_at<uint16_t>(context->body());
    // (NOT ORIGINAL: a stamp past the list's room is not acked - the original wrote past the list when a packet
    // held more than 32 timestamps)
    if (std::cmp_less(context->num_sequences_to_ack(), context->sequences_to_ack().size())) {
        core::at(context->sequences_to_ack(), context->num_sequences_to_ack()) = stamp;
        ++context->num_sequences_to_ack();
    }
    // NOT ORIGINAL (round FIX-LINK, RT-C-06): a stamp moves the newest by a bounded step; a jump needs a run of stamps
    // to confirm it, and a run of late ones is the real clock behind a forged newest (net_stamps.h). The original took
    // any stamp up to 5000 ahead at once.
    Conn* conn = context->sender_conn();
    AppHost* app = context->receiver_app();
    const stamps::Outcome outcome = stamps::track(conn->last_timestamp_in(), conn->guard().stamp_run, stamp);
    switch (outcome.result) {
    case stamps::Result::kRepeat:
        ++app->repeat_arrivals();
        return kResultFailed;
    case stamps::Result::kLate:
        // it was counted as lost when a newer one came
        ++app->stale_arrivals();
        --app->skipped_stamps();
        context->wire_options() |= kPacketLate;
        return kResultPassOn;
    case stamps::Result::kFarAhead:
        return kResultPassOn; // (not late, not the newest)
    case stamps::Result::kFresh:
    default:
        app->skipped_stamps() += static_cast<int>(outcome.skipped);
        return kResultPassOn;
    }
}

} // namespace net
