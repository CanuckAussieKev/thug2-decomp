# The GameSpy SDK the game links: IGN's
# open-source release (BSD-3, "Copyright (c) 2011, IGN Entertainment, Inc." - see THIRD_PARTY_NOTICES.md), the
# December 2007 SDK (common 2.06), from github.com/nitrocaster/GameSpy at a pinned commit; downloaded at configure
# time and checked against its SHA-256 - not stored in this repo. Only the modules the game uses are built, as the
# static C library `gamespy_sdk` (called through src/platform/gamespy.h).
#
# Two changes are made to the source for the game (and the 64-bit ones, further down). The peer SDK's chat server name
# is a constant there ("peerchat." GSI_DOMAIN_NAME, Peer/peerOperations.c); it becomes a variable,
# peerChatServerAddress, like the SDK's other host names, so the online domain (OnlineDomain) can be set at run time
# (src/platform/gamespy.cpp). And the chat SDK's nick checks (Chat/chatMain.h) are as the game's own copy of the SDK
# has them: that one checks nothing but "not empty" before sending the nick (the peer cuts it at 63 characters), while
# the 2007 SDK refuses nicks of 21 or more characters and any outside its character set - which lacks the backslash
# the game's nick rules allow - with a nick error the game's callback ignores (the connect would stall). So the length
# limit is the peer's own (64) and the backslash is valid.
#
# MinGW-w64: the SDK's win32 platform layer is plain Winsock / Win32 (no MSVC-only code in the modules built here,
# as far as this build shows - not tried yet); gsPlatform.h picks the platform from _WIN32.

FetchContent_Declare(gamespy_sdk
    URL https://github.com/nitrocaster/GameSpy/archive/d1deb2d1a951cf77933dda040b8d311cc09815a7.tar.gz
    URL_HASH SHA256=733d97d22139213de06905a4a3ad9095350b8c4dc5a0001184ddc496dd3d3640
    DOWNLOAD_NAME GameSpy-d1deb2d1a951cf77933dda040b8d311cc09815a7.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(gamespy_sdk)
set(THUG2_GAMESPY_DIR "${gamespy_sdk_SOURCE_DIR}/src/GameSpy")

# The chat server's name made a variable (idempotent: the replaced text is gone once done).
set(_peer_ops "${THUG2_GAMESPY_DIR}/Peer/peerOperations.c")
file(READ "${_peer_ops}" _text)
set(_old "#define PI_CHAT_SERVER_ADDRESS    \"peerchat.\" GSI_DOMAIN_NAME")
string(FIND "${_text}" "${_old}" _at)
if(NOT _at EQUAL -1)
    string(REPLACE "${_old}"
        "char peerChatServerAddress[64] = \"peerchat.\" GSI_DOMAIN_NAME; /* (made a variable for thug2-decomp) */\n#define PI_CHAT_SERVER_ADDRESS    peerChatServerAddress"
        _text "${_text}")
    file(WRITE "${_peer_ops}" "${_text}")
elseif(NOT _text MATCHES "peerChatServerAddress")
    message(FATAL_ERROR "GameSpy SDK: Peer/peerOperations.c is not the expected source")
endif()

# The nick rules as the game's copy of the SDK has them (idempotent).
set(_chat_main "${THUG2_GAMESPY_DIR}/Chat/chatMain.h")
file(READ "${_chat_main}" _text)
set(_old_length "#define MAX_CHAT_NICK          21")
set(_new_length "#define MAX_CHAT_NICK          MAX_NICK /* (thug2-decomp: the peer's own limit) */")
string(FIND "${_text}" "${_old_length}" _at)
if(NOT _at EQUAL -1)
    string(REPLACE "${_old_length}" "${_new_length}" _text "${_text}")
    file(WRITE "${_chat_main}" "${_text}")
elseif(NOT _text MATCHES "thug2-decomp: the peer's own limit")
    message(FATAL_ERROR "GameSpy SDK: Chat/chatMain.h is not the expected source")
endif()
# (a backslash in the C string is written twice)
set(_old_chars [=[@[]^_`]=])
set(_new_chars [=[@[\\]^_`]=])
string(FIND "${_text}" "${_old_chars}" _at)
if(NOT _at EQUAL -1)
    string(REPLACE "${_old_chars}" "${_new_chars}" _text "${_text}")
    file(WRITE "${_chat_main}" "${_text}")
else()
    string(FIND "${_text}" "${_new_chars}" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "GameSpy SDK: Chat/chatMain.h is not the expected source")
    endif()
endif()

# The 64-bit changes (docs/gamespy.md "64-bit builds"). Each is a text replaced in the SDK's source (every
# occurrence; idempotent: once done, the new text is there and the old one gone). On a 32-bit build each new line
# compiles to the same code as the old one: intptr_t is int there, the same width as the unsigned long it replaces.
function(thug2_gamespy_replace file old new)
    file(READ "${THUG2_GAMESPY_DIR}/${file}" text)
    # (done already: the new text there - also when it keeps the old one, as the additions after a line do)
    string(FIND "${text}" "${new}" at)
    if(NOT at EQUAL -1)
        return()
    endif()
    string(FIND "${text}" "${old}" at)
    if(NOT at EQUAL -1)
        string(REPLACE "${old}" "${new}" text "${text}")
        file(WRITE "${THUG2_GAMESPY_DIR}/${file}" "${text}")
    else()
        string(FIND "${text}" "${new}" at)
        if(at EQUAL -1)
            message(FATAL_ERROR "GameSpy SDK: ${file} is not the expected source")
        endif()
    endif()
endfunction()
# 1. The peer SDK keeps each queued callback's address in an int (PEERCBType): a 64-bit build cut it to 32 bits and
#    then called the callback at the wrong address. Now intptr_t, pointer-sized.
thug2_gamespy_replace(Peer/peerMain.h
    "#define PEERCBType int         // Note: ANSI function pointers should int rather than void*"
    "#define PEERCBType intptr_t    /* (thug2-decomp: pointer-sized - an int cut a 64-bit build's callback addresses) */")
# 2. GP passes a buddy's or blocked player's index through a void* (gpiProfileMap's data) as unsigned long: a
#    round trip that keeps the index on x64 too, but a cast C4311 / C4312 refuse (below). Now through intptr_t.
foreach(gp_file IN ITEMS GP/gpiBuddy.c GP/gpiProfile.c)
    thug2_gamespy_replace(${gp_file} "(void *)(unsigned long)index" "(void *)(intptr_t)index")
    thug2_gamespy_replace(${gp_file} "(int)(unsigned long)data" "(int)(intptr_t)data")
endforeach()

# Security fixes (round NETSEC: what another player or a fake server sends must never write past a buffer):
# 3. The CD-key SDK's requests to the key server (gcdkey/gcdkeys.c send_uon, send_auth_req) carry a joining player's
#    response; when one is too long, snprintf cuts the request but returns the length it wanted, and xcode_buf / sendto
#    / the resend copy then ran that far past the buffer on the stack. The length is now what was written.
thug2_gamespy_replace(gcdkey/gcdkeys.c
    [=[outbuf[255] = '\0'; // snprintf doesn't null terminate in some cases
	xcode_buf(outbuf, len);]=]
    [=[outbuf[255] = '\0'; // snprintf doesn't null terminate in some cases
	if (len < 0 || len > 255) len = (int)strlen(outbuf); /* (thug2-decomp: snprintf's wanted length of a cut request) */
	xcode_buf(outbuf, len);]=])
thug2_gamespy_replace(gcdkey/gcdkeys.c
    [=[buf[BUFSIZE-1] = '\0'; // sometimes snprintf doesn't null terminate
	xcode_buf(buf, len);]=]
    [=[buf[BUFSIZE-1] = '\0'; // sometimes snprintf doesn't null terminate
	if (len < 0 || len >= BUFSIZE) len = (int)strlen(buf); /* (thug2-decomp: snprintf's wanted length of a cut request) */
	xcode_buf(buf, len);]=])

# Security fixes (round FIX-SDK: the red team's GameSpy findings - a key server, master, stats server or HTTP server
# that lies, or anyone who can send to our ports, must not write past a buffer, grow our memory without end, or steer
# us to another address):
# 4. A random value from the operating system's cryptographic generator (gsiSecureRandom32, common/gsPlatformUtil.c;
#    BCryptGenRandom on Windows - MSVC and MinGW-w64 both have it) for the values that are the only proof a packet came
#    from the key server or the master: the CD-key session key and qr2's instance key and ip-verify challenge. The
#    SDK took them from rand() seeded with the time (the session key 14 bits) - guessable (RT-C-20).
thug2_gamespy_replace(common/gsPlatformUtil.h
    [=[int  Util_RandInt(int low, int high);   // retrieve a random int]=]
    [=[int  Util_RandInt(int low, int high);   // retrieve a random int
unsigned int gsiSecureRandom32(void);   /* (thug2-decomp: from the system's cryptographic generator) */]=])
thug2_gamespy_replace(common/gsPlatformUtil.c
    [=[	num = (int)(longrand() % range);

	return(num + low);
}
]=]
    [=[	num = (int)(longrand() % range);

	return(num + low);
}

/* (thug2-decomp: a value from the system's cryptographic generator - the proof values above must not be guessable) */
#if defined(_WIN32)
#include <bcrypt.h>
#endif
unsigned int gsiSecureRandom32(void)
{
	unsigned int value = 0;
#if defined(_WIN32)
	if (BCryptGenRandom(NULL, (PUCHAR)&value, (ULONG)sizeof(value), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0)
		return value;
#else
	FILE * random = fopen("/dev/urandom", "rb");
	if (random != NULL)
	{
		size_t got = fread(&value, 1, sizeof(value), random);
		fclose(random);
		if (got == sizeof(value))
			return value;
	}
#endif
	/* (no generator: the SDK's own source, never expected) */
	return ((unsigned int)longrand() << 16) ^ (unsigned int)longrand() ^ (unsigned int)current_time();
}
]=])
thug2_gamespy_replace(gcdkey/gcdkeys.c
    [=[client->sesskey = (unsigned int)(rand() ^ current_time()) % 16384;]=]
    [=[client->sesskey = (int)(gsiSecureRandom32() & 0x7FFFFFFF); /* (thug2-decomp: was 14 bits of rand() ^ time) */]=])
thug2_gamespy_replace(qr2/qr2.c
    [=[cr->instance_key[i] = (char)(rand() % 0xFF);]=]
    [=[cr->instance_key[i] = (char)(gsiSecureRandom32() % 0xFF); /* (thug2-decomp: was rand() seeded with the time) */]=])
thug2_gamespy_replace(qr2/qr2.c
    [=[qrec->ipverify[firstFreeIndex].challenge = htonl( (rand() << 16) | rand() );]=]
    [=[qrec->ipverify[firstFreeIndex].challenge = htonl(gsiSecureRandom32()); /* (thug2-decomp: was rand()) */]=])
# 5. The CD-key SDK's socket answers only the key server: its \uok\ / \unok\ verdicts, \ison\ and \ucount\ questions
#    from any other address are dropped. Anyone could forge a verdict for a joining player (with the session key) and
#    learn the socket's port and the keys in use (RT-C-02's write path, RT-C-14). The key server's address is the one
#    the requests go to (valaddr).
thug2_gamespy_replace(gcdkey/gcdkeys.c
    [=[	char ucount_t[] = {'u','c','o','u','n','t','\0'}; //ucount
	xcode_buf(buf, len);]=]
    [=[	char ucount_t[] = {'u','c','o','u','n','t','\0'}; //ucount
	if (fromaddr == NULL || ((struct sockaddr_in *)fromaddr)->sin_addr.s_addr != valaddr.sin_addr.s_addr)
		return; /* (thug2-decomp: only the key server's address is heard) */
	xcode_buf(buf, len);]=])
# 5b. A joining player's CD-key response (the peer's own bytes - whatever it runs) is passed on to the key server
#    inside a key\value request: only a real response - 72 hexadecimal digits, as gcd_compute_response makes - is
#    taken; anything else (a backslash would add keys of the peer's choosing to our request) is a bad CD key.
thug2_gamespy_replace(gcdkey/gcdkeys.c
    [=[	if (strlen(response) < 72) 
		errmsg = goastrdup(badcdkey_t);]=]
    [=[	if (strlen(response) != 72 || strspn(response, "0123456789abcdefABCDEF") != 72) /* (thug2-decomp: hex only) */
		errmsg = goastrdup(badcdkey_t);]=])
# 6. NAT negotiation: what only the negotiation servers send - CONNECT, which names the partner's address, and the
#    init / report acks - is taken only from their addresses; the partner's CONNECT_PING only from the address the
#    servers named. Anyone who saw the cookie (it travels in the clear) could otherwise send the joiner to a host of
#    their own (RT-C-13). (ERTTEST, the reachability test, is only echoed to its sender, as before.)
thug2_gamespy_replace(natneg/natneg.c
    [=[void NNProcessData(char *data, int len, struct sockaddr_in *fromaddr)
{]=]
    [=[/* (thug2-decomp: whether a packet came from one of the negotiation servers) */
static int NNFromMatchupServer(const struct sockaddr_in *fromaddr)
{
	unsigned int ip = fromaddr->sin_addr.s_addr;
	return ip != 0 && (ip == matchup1ip || ip == matchup2ip || ip == matchup3ip);
}

void NNProcessData(char *data, int len, struct sockaddr_in *fromaddr)
{]=])
thug2_gamespy_replace(natneg/natneg.c
    [=[			if (ptype == NN_CONNECT)
				ProcessConnectPacket(neg, &p, fromaddr);
			else
				ProcessPingPacket(neg, &p, fromaddr);]=]
    [=[			if (ptype == NN_CONNECT)
			{
				if (NNFromMatchupServer(fromaddr)) /* (thug2-decomp: the servers' only) */
					ProcessConnectPacket(neg, &p, fromaddr);
			}
			else if (neg->state >= ns_connectping && fromaddr->sin_addr.s_addr == neg->guessedIP) /* (thug2-decomp) */
				ProcessPingPacket(neg, &p, fromaddr);]=])
thug2_gamespy_replace(natneg/natneg.c
    [=[		if (neg)
			ProcessInitPacket(neg, &p, fromaddr);]=]
    [=[		if (neg && (p.packettype == NN_ERTTEST || NNFromMatchupServer(fromaddr))) /* (thug2-decomp) */
			ProcessInitPacket(neg, &p, fromaddr);]=])
# 7. gstats (the stats server's replies - plain TCP, its "encryption" keyless): value_for_key copied a value of any
#    length into its static 256-byte buffer (RT-C-03) - now at most 255 characters; RecvSessionKey received 128 bytes
#    into resp[128] and wrote the terminator after them (RT-C-04) - now 127; the challenge's 64-byte buffer was
#    terminated one past its end when 64 bytes came - now 65 bytes; the receive buffer doubled without limit while no
#    \final\ came (RT-C-11) - now the connection is closed past 1 MiB; a \getpdr\ reply's \length\ was passed on
#    whatever it said - now at most the bytes the reply holds.
thug2_gamespy_replace(gstats/gstats.c
    [=[	while (*pos && *pos != '\\')
		*pos2++ = *pos++;
	*pos2 = '\0';
	return value[valueindex];]=]
    [=[	while (*pos && *pos != '\\' && (pos2 - value[valueindex] < 255)) /* (thug2-decomp: bounded) */
		*pos2++ = *pos++;
	*pos2 = '\0';
	return value[valueindex];]=])
thug2_gamespy_replace(gstats/gstats.c
    [=[int len = (int)recv(sock, resp,128,0);]=]
    [=[int len = (int)recv(sock, resp,127,0); /* (thug2-decomp: room for the terminator) */]=])
thug2_gamespy_replace(gstats/gstats.c
    [=[	rcvbuffer = gsimalloc(64);]=]
    [=[	rcvbuffer = gsimalloc(64 + 1); /* (thug2-decomp: room for the terminator) */]=])
thug2_gamespy_replace(gstats/gstats.c
    [=[		{
			if (rcvmax < 256)
				rcvmax = 256;]=]
    [=[		{
			if (rcvmax >= 1024 * 1024) /* (thug2-decomp: no reply is this big - the server is broken or hostile) */
			{
				CloseStatsConnection();
				return 0;
			}
			if (rcvmax < 256)
				rcvmax = 256;]=])
thug2_gamespy_replace(gstats/gstats.c
    [=[	} else
		data += 6; //skip the key
]=]
    [=[	} else
		data += 6; //skip the key
	if (length < 0) /* (thug2-decomp: at most what the reply holds) */
		length = 0;
	if (length > len - (int)(data - buf))
		length = len - (int)(data - buf);
]=])
# 8. ghttp follows a redirect only on the same host (a relative one, or an absolute URL naming the same server): a
#    server's (or DNS's) redirect could send the MOTD / stats / vault requests to any address, LAN hosts included
#    (RT-C-19). Another host ends the request as a file not found.
thug2_gamespy_replace(ghttp/ghttpProcess.c
    [=[					// Set the redirect URL.
					////////////////////////
					connection->redirectURL = goastrdup(location);]=]
    [=[					// Set the redirect URL - on the same host only (thug2-decomp).
					////////////////////////
					{
						const char * host = NULL;
						size_t hostLen;
						if (strncmp(location, "http://", 7) == 0)
							host = location + 7;
						else if (strncmp(location, "https://", 8) == 0)
							host = location + 8;
						hostLen = host ? strcspn(host, ":/") : 0;
						if (host == NULL || connection->serverAddress == NULL || hostLen != strlen(connection->serverAddress) ||
							_strnicmp(host, connection->serverAddress, hostLen) != 0)
						{
							connection->completed = GHTTPTrue;
							connection->result = GHTTPFileNotFound;
							return;
						}
					}
					connection->redirectURL = goastrdup(location);]=])
# 9. GP's peer port (UDP, open while logged in to the buddy list): at most 8 peers that haven't yet proved who they
#    are, and a peer's unread input at most 64 KiB - past either, the sender is dropped. Anyone could make a peer per
#    address and grow its buffer until the peer timed out (RT-C-12).
thug2_gamespy_replace(GP/gpiPeer.c
    [=[	if (!aPeer)
	{
		aPeer = gpiAddPeer(connection, -1, GPIFalse);]=]
    [=[	if (!aPeer)
	{
		GPIPeer * other; /* (thug2-decomp: a bounded number of unproved peers) */
		int waiting = 0;
		for (other = ((GPIConnection*)*connection)->peerList; other != NULL; other = other->pnext)
			if (other->state == GPI_PEER_WAITING)
				waiting++;
		if (waiting >= 8)
			return;
		aPeer = gpiAddPeer(connection, -1, GPIFalse);]=])
thug2_gamespy_replace(GP/gpiPeer.c
    [=[	size = aPeer->inputBuffer.size;

	// Check if the buffer needs to be resized.]=]
    [=[	size = aPeer->inputBuffer.size;

	if (messageLength > 64 * 1024 || writePos + (int)messageLength > 64 * 1024) /* (thug2-decomp: bounded input) */
	{
		aPeer->state = GPI_PEER_DISCONNECTED;
		return;
	}

	// Check if the buffer needs to be resized.]=])

set(_gs "${THUG2_GAMESPY_DIR}")
add_library(gamespy_sdk STATIC EXCLUDE_FROM_ALL
    # common
    # (nonport.c only includes the common/ files again: not built)
    ${_gs}/darray.c ${_gs}/hashtable.c ${_gs}/md5c.c
    ${_gs}/common/gsAssert.c ${_gs}/common/gsAvailable.c ${_gs}/common/gsCore.c ${_gs}/common/gsCrypt.c
    ${_gs}/common/gsDebug.c ${_gs}/common/gsLargeInt.c ${_gs}/common/gsMemory.c ${_gs}/common/gsPlatform.c
    ${_gs}/common/gsPlatformSocket.c ${_gs}/common/gsPlatformThread.c ${_gs}/common/gsPlatformUtil.c
    ${_gs}/common/gsRC4.c ${_gs}/common/gsSHA1.c ${_gs}/common/gsSSL.c ${_gs}/common/gsSoap.c
    ${_gs}/common/gsStringUtil.c ${_gs}/common/gsUdpEngine.c ${_gs}/common/gsXML.c
    # (common/win32/Win32Common.c is the samples' main(), not built; gsPlatform*.c include the other win32 files)
    # query and reporting, NAT negotiation, server browsing
    ${_gs}/qr2/qr2.c ${_gs}/qr2/qr2regkeys.c
    ${_gs}/natneg/natneg.c ${_gs}/natneg/NATify.c
    ${_gs}/serverbrowsing/sb_crypt.c ${_gs}/serverbrowsing/sb_queryengine.c ${_gs}/serverbrowsing/sb_server.c
    ${_gs}/serverbrowsing/sb_serverbrowsing.c ${_gs}/serverbrowsing/sb_serverlist.c
    # chat and peer (lobbies, game listing, hosting), pinger (peer's pings)
    ${_gs}/Chat/chatCallbacks.c ${_gs}/Chat/chatChannel.c ${_gs}/Chat/chatCrypt.c ${_gs}/Chat/chatHandlers.c
    ${_gs}/Chat/chatMain.c ${_gs}/Chat/chatSocket.c
    ${_gs}/Peer/peerAutoMatch.c ${_gs}/Peer/peerCallbacks.c ${_gs}/Peer/peerGlobalCallbacks.c ${_gs}/Peer/peerHost.c
    ${_gs}/Peer/peerKeys.c ${_gs}/Peer/peerMain.c ${_gs}/Peer/peerMangle.c ${_gs}/Peer/peerOperations.c
    ${_gs}/Peer/peerPing.c ${_gs}/Peer/peerPlayers.c ${_gs}/Peer/peerQR.c ${_gs}/Peer/peerRooms.c
    ${_gs}/Peer/peerSB.c
    ${_gs}/pinger/pingerMain.c
    # presence (GP; its peer messages go through gsUdpEngine, which is built on gt2)
    ${_gs}/GP/gp.c ${_gs}/GP/gpi.c ${_gs}/GP/gpiBuddy.c ${_gs}/GP/gpiBuffer.c ${_gs}/GP/gpiCallback.c
    ${_gs}/GP/gpiConnect.c ${_gs}/GP/gpiInfo.c ${_gs}/GP/gpiKeys.c ${_gs}/GP/gpiOperation.c ${_gs}/GP/gpiPeer.c
    ${_gs}/GP/gpiProfile.c ${_gs}/GP/gpiSearch.c ${_gs}/GP/gpiTransfer.c ${_gs}/GP/gpiUnique.c
    ${_gs}/GP/gpiUtility.c
    ${_gs}/gt2/gt2Auth.c ${_gs}/gt2/gt2Buffer.c ${_gs}/gt2/gt2Callback.c ${_gs}/gt2/gt2Connection.c
    ${_gs}/gt2/gt2Encode.c ${_gs}/gt2/gt2Filter.c ${_gs}/gt2/gt2Main.c ${_gs}/gt2/gt2Message.c
    ${_gs}/gt2/gt2Socket.c ${_gs}/gt2/gt2Utility.c
    # HTTP, patching / tracking (the MOTD), stats and persistent storage, CD keys
    ${_gs}/ghttp/ghttpBuffer.c ${_gs}/ghttp/ghttpCallbacks.c ${_gs}/ghttp/ghttpCommon.c
    ${_gs}/ghttp/ghttpConnection.c ${_gs}/ghttp/ghttpEncryption.c ${_gs}/ghttp/ghttpMain.c ${_gs}/ghttp/ghttpPost.c
    ${_gs}/ghttp/ghttpProcess.c
    ${_gs}/pt/ptMain.c
    ${_gs}/gstats/gbucket.c ${_gs}/gstats/gstats.c
    ${_gs}/gcdkey/gcdkeyc.c ${_gs}/gcdkey/gcdkeys.c)
target_include_directories(gamespy_sdk PUBLIC "${THUG2_GAMESPY_DIR}")
target_compile_definitions(gamespy_sdk PRIVATE _CRT_SECURE_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS)
target_link_libraries(gamespy_sdk PUBLIC ws2_32 bcrypt) # (bcrypt: gsiSecureRandom32)
if(MSVC)
    # (third-party C: its warnings aren't ours to fix - except a pointer cut to an int or an int widened to a pointer,
    # C4311 / C4312, which on x64 is a real bug: those are errors, so a new one can't slip in)
    target_compile_options(gamespy_sdk PRIVATE /W0 /utf-8 /w14311 /w14312 /we4311 /we4312)
endif()
