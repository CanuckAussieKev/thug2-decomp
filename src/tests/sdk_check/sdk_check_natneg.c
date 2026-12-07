/* NOT ORIGINAL - thug2_sdk_check: NAT negotiation's CONNECT / CONNECT_PING sources offline. See sdk_check.h. */
#include "sdk_check.h"

#include <string.h>

#include "natneg/nninternal.h"
#include "darray.h"
#include "common/gsAvailable.h"
#include "natneg/NATify.h"

static int fake_sendto(SOCKET s, const char* buf, int len, int flags, const struct sockaddr* to, int tolen)
{
    (void)s;
    (void)buf;
    (void)flags;
    (void)to;
    (void)tolen;
    return len;
}
#define sendto fake_sendto
#include "natneg/natneg.c"
#undef sendto

static void on_progress(NegotiateState state, void* userdata)
{
    (void)state;
    (void)userdata;
}

/* A connect-type packet for `cookie` from `from_ip` (host order), naming `named_ip` (host order). */
static void deliver(unsigned char type, int cookie, unsigned int from_ip, unsigned int named_ip, unsigned char got_data)
{
    NatNegPacket p;
    struct sockaddr_in from;
    memset(&p, 0, sizeof(p));
    memcpy(p.magic, NNMagicData, NATNEG_MAGIC_LEN);
    p.version = NN_PROTVER;
    p.packettype = type;
    p.cookie = (int)htonl((unsigned int)cookie);
    p.Packet.Connect.remoteIP = htonl(named_ip);
    p.Packet.Connect.remotePort = htons(6500);
    p.Packet.Connect.gotyourdata = got_data;
    p.Packet.Connect.finished = FINISHED_NOERROR;
    memset(&from, 0, sizeof(from));
    from.sin_family = AF_INET;
    from.sin_port = htons(27901);
    from.sin_addr.s_addr = htonl(from_ip);
    NNProcessData((char*)&p, CONNECTPACKET_SIZE, &from);
}

void sdk_check_natneg(SdkCheckFn check)
{
    const int cookie = 0x1234567;
    const unsigned int server = 0x0A020201;   /* the negotiation servers' address (10.2.2.1) */
    const unsigned int partner = 0x0A030301;  /* the host the servers name */
    const unsigned int attacker = 0x0A090901; /* someone who saw the cookie */
    NATNegotiator neg;

    matchup1ip = matchup2ip = matchup3ip = htonl(server); /* (set: nothing is resolved) */
    neg = AddNegotiator();
    neg->cookie = cookie;
    neg->state = ns_initack;
    neg->negotiateSock = (SOCKET)66;
    neg->gameSock = INVALID_SOCKET;
    neg->progressCallback = on_progress;

    /* RT-C-13: a CONNECT naming the attacker's host, sent by the attacker - ignored */
    deliver(NN_CONNECT, cookie, attacker, attacker, 0);
    check(neg->state == ns_initack && neg->guessedIP == 0, "RT-C-13: a CONNECT from outside the negotiation servers is ignored");
    /* a CONNECT_PING from the attacker before any CONNECT - ignored, as before */
    deliver(NN_CONNECT_PING, cookie, attacker, attacker, 1);
    check(neg->gotRemoteData == 0, "RT-C-13: a CONNECT_PING before the servers' CONNECT is ignored");
    /* the servers' CONNECT - taken (control) */
    deliver(NN_CONNECT, cookie, server, partner, 0);
    check(neg->state == ns_connectping && neg->guessedIP == htonl(partner),
          "RT-C-13: the negotiation servers' CONNECT is taken (control)");
    /* RT-C-13: a CONNECT_PING from the attacker - it doesn't take the partner's place */
    deliver(NN_CONNECT_PING, cookie, attacker, attacker, 1);
    check(neg->guessedIP == htonl(partner) && neg->gotRemoteData == 0,
          "RT-C-13: a CONNECT_PING from an address the servers didn't name is ignored");
    /* the partner's CONNECT_PING - taken (control) */
    deliver(NN_CONNECT_PING, cookie, partner, partner, 1);
    check(neg->gotRemoteData == 1 && neg->state == ns_finished, "RT-C-13: the named partner's CONNECT_PING is taken (control)");

    NNFreeNegotiateList();
    matchup1ip = matchup2ip = matchup3ip = 0;
}
