/* NOT ORIGINAL - thug2_sdk_check: the CD-key SDK's verdicts and session keys offline. See sdk_check.h. */
#include "sdk_check.h"

#include <stdio.h>
#include <string.h>

#include "gcdkey/gcdkeys.h"
#include "common/gsCommon.h"
#include "common/gsAvailable.h"
#include "common/gsDebug.h"

static int g_sent; /* datagrams the SDK sent */
static int fake_sendto(SOCKET s, const char* buf, int len, int flags, const struct sockaddr* to, int tolen)
{
    (void)s;
    (void)buf;
    (void)flags;
    (void)to;
    (void)tolen;
    ++g_sent;
    return len;
}
#define sendto fake_sendto
#include "gcdkey/gcdkeys.c"
#undef sendto

static int g_answers;
static void on_auth(int gameid, int localid, int authenticated, char* errmsg, void* instance)
{
    (void)gameid;
    (void)localid;
    (void)authenticated;
    (void)errmsg;
    (void)instance;
    ++g_answers;
}
static void on_refresh(int gameid, int localid, int hint, char* challenge, void* instance)
{
    (void)gameid;
    (void)localid;
    (void)hint;
    (void)challenge;
    (void)instance;
}

/* A datagram "from" `ip` (host order), encoded as the key server's are. */
static void deliver(const char* text, unsigned int ip)
{
    static char buf[512];
    struct sockaddr_in from;
    int len = (int)strlen(text);
    memcpy(buf, text, (size_t)len + 1);
    xcode_buf(buf, len);
    memset(&from, 0, sizeof(from));
    from.sin_family = AF_INET;
    from.sin_port = htons(VAL_PORT);
    from.sin_addr.s_addr = htonl(ip);
    cdkey_process_buf(buf, len, (struct sockaddr*)&from);
}

void sdk_check_gcd(SdkCheckFn check)
{
    enum { kGame = 42, kUsers = 32 };
    const unsigned int key_server = 0x0A010101; /* 10.1.1.1 */
    const unsigned int forger = 0x0A090909;     /* 10.9.9.9 */
    char hash[kUsers][33];
    int keys[kUsers];
    int i, j, wide = 0, distinct = 1;
    gsclient_t* first;
    char text[256];

    gcd_init_common(kGame);
    sock = (SOCKET)55; /* (never a real socket: every send is fake_sendto) */
    memset(&valaddr, 0, sizeof(valaddr));
    valaddr.sin_family = AF_INET;
    valaddr.sin_port = htons(VAL_PORT);
    valaddr.sin_addr.s_addr = htonl(key_server);

    /* RT-C-20: the session keys - 31 random bits each (the SDK's were 14: rand() ^ time, % 16384) */
    for (i = 0; i < kUsers; ++i) {
        char response[80];
        snprintf(hash[i], sizeof(hash[i]), "%032x", 0x1000 + i);
        snprintf(response, sizeof(response), "%s%040d", hash[i], i);
        gcd_authenticate_user(kGame, i + 1, 0x01020304, "challeng", response, on_auth, on_refresh, NULL);
        keys[i] = find_client(hash[i], -1, NULL)->sesskey;
        if (keys[i] >= 16384)
            ++wide;
    }
    for (i = 0; i < kUsers; ++i)
        for (j = i + 1; j < kUsers; ++j)
            if (keys[i] == keys[j])
                distinct = 0;
    check(wide > kUsers / 2, "RT-C-20: CD-key session keys go past the SDK's 14 bits");
    check(distinct, "RT-C-20: 32 session keys, all different");

    /* RT-C-02 / -14: a forged verdict from another address changes nothing; the key server's is taken */
    first = find_client(hash[0], -1, NULL);
    snprintf(text, sizeof(text), "\\unok\\\\cd\\%s\\skey\\%d\\errmsg\\forged", hash[0], keys[0]);
    deliver(text, forger);
    check(first->state == cs_sentreq, "RT-C-02: a \\unok\\ with the right session key from another address is ignored");
    snprintf(text, sizeof(text), "\\uok\\\\cd\\%s\\skey\\%d", hash[0], keys[0]);
    deliver(text, forger);
    check(first->state == cs_sentreq, "RT-C-14: a \\uok\\ from another address is ignored");
    deliver(text, key_server);
    check(first->state == cs_gotok, "RT-C-02: the key server's own \\uok\\ is taken (control)");

    /* RT-C-14: \ucount\ / \ison\ answered to the key server only (they told anyone the port and the keys in use) */
    g_sent = 0;
    deliver("\\ucount\\\\pid\\42", forger);
    snprintf(text, sizeof(text), "\\ison\\\\cd\\%s\\skey\\1", hash[1]);
    deliver(text, forger);
    check(g_sent == 0, "RT-C-14: \\ucount\\ and \\ison\\ from another address get no answer");
    deliver("\\ucount\\\\pid\\42", key_server);
    check(g_sent == 1, "RT-C-14: the key server's \\ucount\\ is answered (control)");

    /* A hostile joining peer: its response carries key\value text for our request to the key server - refused as a bad
       key, nothing sent on its behalf */
    {
        const char* injected = "0123456789abcdef0123456789abcdef\\skey\\1\\pid\\9\\0123456789abcdef0123456789";
        gsclient_t* peer;
        g_sent = 0;
        gcd_authenticate_user(kGame, 900, 0x01020304, "challeng", injected, on_auth, on_refresh, NULL);
        peer = find_client("0123456789abcdef0123456789abcdef", -1, NULL);
        check(strlen(injected) == 72 && peer != NULL && peer->state == cs_gotnok && g_sent == 0,
              "a joining peer's 72-character response with backslashes is a bad CD key - nothing sent to the key server");
    }

    gcd_disconnect_all(kGame);
    numproducts = 0;
    sock = INVALID_SOCKET;
}
