// NOT ORIGINAL - the host's GameSpy CD-key checks by connection number. See cd_key_checks.h.

#include "game/online/cd_key_checks.h"

#include <algorithm>
#include <array>
#include <cstdint>

#include "engine/net/net_app.h"
#include "engine/net/net_conn.h"
#include "engine/net/net_lists.h"

namespace online::cd_key_checks {

namespace {

enum class State : uint8_t {
    kFree,
    kAwaiting, // asked; the key server's answer not come
    kPassed,   // answered yes (or timed out - the SDK then lets the player in): ended when the connection goes
};

struct Check {
    uint32_t ident = 0;
    State state = State::kFree;
};

std::array<Check, kMaxChecks>& checks()
{
    static std::array<Check, kMaxChecks> checks{};
    return checks;
}

Check* find(uint32_t conn_ident)
{
    for (Check& check : checks()) {
        if (check.state != State::kFree && check.ident == conn_ident) {
            return &check;
        }
    }
    return nullptr;
}

net::Conn* find_conn(net::AppHost* host, uint32_t conn_ident)
{
    if (!host) {
        return nullptr;
    }
    net::ConnSearch search;
    for (net::Conn* conn = host->begin_conn_walk(&search); conn; conn = net::AppHost::step_conn_walk(&search)) {
        if (conn->ident() == conn_ident) {
            return conn;
        }
    }
    return nullptr;
}

} // namespace

bool begin(uint32_t conn_ident)
{
    if (Check* existing = find(conn_ident)) {
        existing->state = State::kAwaiting;
        return true;
    }
    Check* slot = nullptr;
    for (Check& check : checks()) {
        if (check.state == State::kFree) {
            slot = &check;
            break;
        }
    }
    if (!slot) {
        return false;
    }
    *slot = {.ident = conn_ident, .state = State::kAwaiting};
    return true;
}

bool awaiting(uint32_t conn_ident)
{
    const Check* check = find(conn_ident);
    return check && check->state == State::kAwaiting;
}

net::Conn* conclude(net::AppHost* host, uint32_t conn_ident, bool passed)
{
    Check* check = find(conn_ident);
    if (!check || check->state != State::kAwaiting) {
        return nullptr;
    }
    net::Conn* conn = find_conn(host, conn_ident);
    if (!conn || !passed) {
        *check = {}; // (refused: the SDK has dropped its record already; gone: nothing to answer)
        return conn;
    }
    check->state = State::kPassed;
    return conn;
}

int sweep(net::AppHost* host, void (*cancel)(int conn_ident))
{
    int ended = 0;
    for (Check& check : checks()) {
        if (check.state == State::kFree || (host && find_conn(host, check.ident))) {
            continue;
        }
        if (cancel) {
            cancel(static_cast<int>(check.ident));
        }
        check = {};
        ++ended;
    }
    return ended;
}

void forget_all() { checks().fill({}); }

int open_count()
{
    const auto& all = checks();
    return static_cast<int>(std::count_if(all.begin(), all.end(), [](const Check& check) { return check.state != State::kFree; }));
}

} // namespace online::cd_key_checks
