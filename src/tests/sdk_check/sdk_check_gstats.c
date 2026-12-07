/* NOT ORIGINAL - thug2_sdk_check: gstats (the stats server's replies) offline. See sdk_check.h. */
#include "sdk_check.h"

#include <string.h>

/* (gstats.c's own headers first: the renames below then reach only its code) */
#include "gstats/gstats.h"
#include "gstats/gpersist.h"
#include "common/gsAvailable.h"
#include "darray.h"
#include "md5.h"

/* The fake socket: what "the server" sends, how much the SDK asked for. */
static int g_reply_bytes;    /* a reply's size (the session key's) */
static long g_stream_budget; /* bytes still to come on the stream (PersistThink) */
static long g_stream_taken;
static int g_most_asked;

static int fake_recv(SOCKET s, char* buf, int len, int flags)
{
    int n;
    (void)s;
    (void)flags;
    if (len > g_most_asked)
        g_most_asked = len;
    if (g_stream_budget > 0) {
        n = len < g_stream_budget ? len : (int)g_stream_budget;
        memset(buf, 'x', (size_t)n); /* never a \final\ */
        g_stream_budget -= n;
        g_stream_taken += n;
        return n;
    }
    n = len < g_reply_bytes ? len : g_reply_bytes;
    memset(buf, 'A', (size_t)n);
    return n;
}
static int fake_send(SOCKET s, const char* buf, int len, int flags)
{
    (void)s;
    (void)buf;
    (void)flags;
    return len;
}
static int fake_closesocket(SOCKET s)
{
    (void)s;
    return 0;
}
static int fake_shutdown(SOCKET s, int how)
{
    (void)s;
    (void)how;
    return 0;
}
static int fake_can_receive(SOCKET s)
{
    (void)s;
    return g_stream_budget > 0;
}

#define recv fake_recv
#define send fake_send
#define closesocket fake_closesocket
#define shutdown fake_shutdown
#define CanReceiveOnSocket fake_can_receive
#include "gstats/gstats.c"
#undef recv
#undef send
#undef closesocket
#undef shutdown
#undef CanReceiveOnSocket

static int g_data_length = -1;
static void on_data(int localid, int profileid, persisttype_t type, int index, int success, time_t modified,
                    char* data, int len, void* instance)
{
    (void)localid;
    (void)profileid;
    (void)type;
    (void)index;
    (void)success;
    (void)modified;
    (void)data;
    (void)instance;
    g_data_length = len;
}

void sdk_check_gstats(SdkCheckFn check)
{
    /* RT-C-03: a value longer than value_for_key's 256-byte buffer */
    {
        static char reply[1024];
        char* value;
        strcpy(reply, "\\challenge\\");
        memset(reply + strlen(reply), 'B', 600);
        strcat(reply, "\\");
        value = value_for_key(reply, "challenge");
        check(value != NULL && strlen(value) == 255, "RT-C-03: a 600-character value is cut to 255 in value_for_key's buffer");
    }
    /* RT-C-04: the session key's reply received with room for its terminator */
    {
        g_reply_bytes = 128;
        g_most_asked = 0;
        sock = (SOCKET)77;
        RecvSessionKey();
        check(g_most_asked > 0 && g_most_asked <= 127,
              "RT-C-04: RecvSessionKey asks for at most 127 bytes of its 128-byte stack buffer");
        sock = INVALID_SOCKET;
    }
    /* RT-C-11: a reply that never ends grows the receive buffer only to 1 MiB, then the connection is closed */
    {
        sock = (SOCKET)77;
        stats_initstate = init_complete;
        rcvbuffer = (char*)gsimalloc(64 + 1);
        rcvmax = 64;
        rcvlen = 0;
        g_stream_budget = 8L * 1024 * 1024;
        g_stream_taken = 0;
        PersistThink();
        check(sock == INVALID_SOCKET && rcvbuffer == NULL, "RT-C-11: a reply with no end closes the stats connection");
        check(g_stream_taken <= 1024L * 1024 + 1024,
              "RT-C-11: at most 1 MiB of an endless reply is held (not the 8 MiB sent)");
        g_stream_budget = 0;
        stats_initstate = init_none;
    }
    /* RT-C-11: a data reply's \length\ is at most what the reply holds */
    {
        static char statement[256];
        int len;
        AddRequestCallback(rt_datacb, 5, 7, pd_public_ro, 0, (void*)on_data, NULL);
        strcpy(statement, "\\getpdr\\1\\lid\\5\\pid\\7\\mod\\0\\length\\100000\\data\\abc");
        len = (int)strlen(statement);
        g_data_length = -1;
        ProcessStatement(statement, len);
        check(g_data_length == 3, "RT-C-11: a \\getpdr\\ saying 100000 bytes with 3 in the reply hands on 3");
        AddRequestCallback(rt_datacb, 6, 7, pd_public_ro, 0, (void*)on_data, NULL);
        strcpy(statement, "\\getpdr\\1\\lid\\6\\pid\\7\\mod\\0\\length\\-50\\data\\abc");
        len = (int)strlen(statement);
        g_data_length = -1;
        ProcessStatement(statement, len);
        check(g_data_length == 0, "RT-C-11: a negative \\length\\ hands on nothing");
    }
}
