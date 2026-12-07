/* NOT ORIGINAL - thug2_sdk_check: ghttp's redirects offline. See sdk_check.h. */
#include "sdk_check.h"

#include <string.h>

#include "ghttp/ghttpProcess.h"
#include "ghttp/ghttpCallbacks.h"
#include "ghttp/ghttpPost.h"
#include "ghttp/ghttpMain.h"
#include "ghttp/ghttpCommon.h"
#include "ghttp/ghttpBuffer.h"

/* "The server's" reply: handed over once, as a receive would. */
static const char* g_reply;
static GHIRecvResult fake_do_receive(GHIConnection* connection, char buffer[], int* bufferLen)
{
    int len;
    (void)connection;
    if (g_reply == NULL)
        return GHINoData;
    len = (int)strlen(g_reply);
    if (len > *bufferLen)
        len = *bufferLen;
    memcpy(buffer, g_reply, (size_t)len);
    *bufferLen = len;
    g_reply = NULL;
    return GHIRecvData;
}
#define ghiDoReceive fake_do_receive
#include "ghttp/ghttpProcess.c"
#undef ghiDoReceive

/* A 302's headers received for a request to `host`; the redirect it leads to (NULL: none - the request ended). */
static int redirect_after(const char* host, const char* location, GHTTPBool* completed)
{
    static char reply[512];
    GHIConnection connection;
    int redirected;
    memset(&connection, 0, sizeof(connection));
    connection.serverAddress = goastrdup(host);
    connection.serverPort = 80;
    connection.statusCode = 302;
    connection.encryptor.mEngine = GHTTPEncryptionEngine_None;
    ghiInitBuffer(&connection, &connection.recvBuffer, 1024, 1024);
    strcpy(reply, "Location: ");
    strcat(reply, location);
    strcat(reply, "\r\nContent-Length: 0\r\n\r\n");
    g_reply = reply;
    ghiDoReceivingHeaders(&connection);
    redirected = connection.redirectURL != NULL;
    *completed = connection.completed;
    gsifree(connection.redirectURL);
    gsifree(connection.serverAddress);
    ghiFreeBuffer(&connection.recvBuffer);
    return redirected;
}

void sdk_check_ghttp(SdkCheckFn check)
{
    GHTTPBool completed = GHTTPFalse;
    check(!redirect_after("motd.example.org", "http://192.168.1.1/admin", &completed) && completed,
          "RT-C-19: a redirect to another host (a LAN address) ends the request");
    check(!redirect_after("motd.example.org", "https://evil.example.net/x", &completed) && completed,
          "RT-C-19: a redirect to another host name ends the request");
    check(!redirect_after("motd.example.org", "http://motd.example.org.evil.net/x", &completed) && completed,
          "RT-C-19: a host that only starts with the same name is another host");
    check(!redirect_after("motd.example.org", "ftp://motd.example.org/x", &completed) && completed,
          "RT-C-19: a redirect to another scheme ends the request");
    check(redirect_after("motd.example.org", "http://MOTD.example.org:8080/motd/new.asp", &completed),
          "RT-C-19: a redirect on the same host (another port, any case) is followed (control)");
    check(redirect_after("motd.example.org", "/motd/new.asp", &completed),
          "RT-C-19: a relative redirect is followed (control)");
}
