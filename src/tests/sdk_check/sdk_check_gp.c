/* NOT ORIGINAL - thug2_sdk_check: GP's peer messages offline (no UDP engine: the callback is fed directly). See
   sdk_check.h. */
#include "sdk_check.h"

#include <stdlib.h>
#include <string.h>

#include "GP/gpi.h"
#include "GP/gpiPeer.c"

static int count_peers(GPIConnection* iconnection, int state)
{
    int count = 0;
    GPIPeer* peer;
    for (peer = iconnection->peerList; peer != NULL; peer = peer->pnext)
        if (state < 0 || peer->state == state)
            ++count;
    return count;
}

void sdk_check_gp(SdkCheckFn check)
{
    GPIConnection* iconnection = (GPIConnection*)calloc(1, sizeof(GPIConnection));
    GPConnection connection = iconnection;
    static unsigned char message[1024];
    GPIPeer* peer;
    int i;
    memset(message, 'm', sizeof(message));

    /* RT-C-12: unproved peers - one per sending address until 8 wait */
    for (i = 0; i < 20; ++i)
        gpiPeerMessageCallback(htonl(0x0A040400u + (unsigned int)i), 6500, message, 16, gsi_true, &connection);
    check(count_peers(iconnection, GPI_PEER_WAITING) == 8, "RT-C-12: at most 8 peers wait unproved (20 addresses sent)");

    /* RT-C-12: one peer's unread input stops at 64 KiB - the sender is dropped */
    peer = gpiGetPeerByAddr(&connection, htonl(0x0A040400u), 6500);
    for (i = 0; i < 200; ++i)
        gpiPeerMessageCallback(htonl(0x0A040400u), 6500, message, sizeof(message), gsi_true, &connection);
    check(peer != NULL && peer->state == GPI_PEER_DISCONNECTED && peer->inputBuffer.len <= 64 * 1024,
          "RT-C-12: a peer sending 200 KiB unread is dropped at 64 KiB");

    /* (the peers are left: the SDK's removal would close their UDP engine connections, which don't exist here) */
}
