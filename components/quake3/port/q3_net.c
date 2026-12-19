// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// In place of code/qcommon/net_ip.c: one UDP socket, IPv4 only. It opens, and
// on the badge the radio starts (q3_wifi_start), when the first address
// outside the badge is asked for: to join a game or to look for one. A single
// player's client and server talk over the loopback in net_chan.c.
#include "client/client.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include "q3_port.h"

static int net_socket = -1;

// Joining takes 7 seconds, and the game stands still: say so. Three times,
// as the display runs a picture or two behind.
static void show(const char* text) {
    static vec4_t black = {0, 0, 0, 1};

    if (!cls.rendererStarted || !cls.charSetShader) return;
    for (int i = 0; i < 3; i++) {
        re.BeginFrame(STEREO_CENTER);
        SCR_FillRect(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, black);
        SCR_DrawBigString(SCREEN_WIDTH / 2 - (int)strlen(text) * BIGCHAR_WIDTH / 2, 230, text, 1, qfalse);
        re.EndFrame(NULL, NULL);
    }
}

// After a failure not again for a while: a search sends 16 packets, and each
// would join anew.
static qboolean join(void) {
    static qboolean joined, failed;
    static int      failed_at;

    if (joined) return qtrue;
    if (failed && Sys_Milliseconds() - failed_at < 15000) return qfalse;
    show("Joining the Wi-Fi network...");
    joined = q3_wifi_start();
    if (!joined) {
        Com_Printf("No network\n");
        show("No Wi-Fi: see the launcher's settings");
        Sys_Sleep(2500);
        failed    = qtrue;
        failed_at = Sys_Milliseconds();
    }
    // The wait is not time in the game: a search gives up after 5 seconds.
    com_frameTime = Sys_Milliseconds();
    return joined;
}

static qboolean open_socket(void) {
    const int one = 1;

    if (net_socket >= 0) return qtrue;
    if (!join()) return qfalse;
    const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) {
        Com_Printf("No UDP socket: %s\n", strerror(errno));
        return qfalse;
    }
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);

    // The game's port, or one of the next when another game has it.
    const int port = Cvar_Get("net_port", va("%i", PORT_SERVER), CVAR_LATCH)->integer;
    for (int i = 0; i < 10; i++) {
        struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port + i)};
        a.sin_addr.s_addr    = htonl(INADDR_ANY);
        if (bind(s, (struct sockaddr*)&a, sizeof a) == 0) {
            Cvar_Set("net_port", va("%i", port + i));
            Com_Printf("Network: UDP port %i\n", port + i);
            net_socket = s;
            return qtrue;
        }
    }
    Com_Printf("No UDP port: %s\n", strerror(errno));
    close(s);
    return qfalse;
}

void NET_Init(void) {}
void NET_Host(void) { open_socket(); }
void NET_Shutdown(void) {
    if (net_socket >= 0) close(net_socket);
    net_socket = -1;
}
void NET_Restart_f(void) {}
void NET_Config(qboolean on) { (void)on; }
void NET_JoinMulticast6(void) {}
void NET_LeaveMulticast6(void) {}
void Sys_ShowIP(void) {}

void Sys_SendPacket(int length, const void* data, netadr_t to) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = to.port};

    if (to.type == NA_BROADCAST) {
        a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    } else if (to.type == NA_IP) {
        memcpy(&a.sin_addr, to.ip, 4);
    } else {
        return;  // IPv6, or no address
    }
    if (!open_socket()) return;
    if (sendto(net_socket, data, length, 0, (struct sockaddr*)&a, sizeof a) < 0 && errno != EAGAIN && errno != ENOMEM) {
        Com_DPrintf("Sys_SendPacket: %s\n", strerror(errno));
    }
}

// The caller takes the port off (NET_StringToAdr).
qboolean Sys_StringToAdr(const char* s, netadr_t* a, netadrtype_t family) {
    const struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM};
    struct addrinfo*      found = NULL;

    if (family == NA_IP6 || !open_socket()) return qfalse;
    if (getaddrinfo(s, NULL, &hints, &found) != 0 || found == NULL) return qfalse;
    a->type = NA_IP;
    memcpy(a->ip, &((const struct sockaddr_in*)found->ai_addr)->sin_addr, 4);
    a->port = 0;
    freeaddrinfo(found);
    return qtrue;
}

// The private networks: no rate limit and no key check for those.
qboolean Sys_IsLANAddress(netadr_t a) {
    if (a.type == NA_LOOPBACK) return qtrue;
    if (a.type != NA_IP) return qfalse;
    return a.ip[0] == 10 || a.ip[0] == 127 || (a.ip[0] == 172 && (a.ip[1] & 0xf0) == 16) ||
           (a.ip[0] == 192 && a.ip[1] == 168) || (a.ip[0] == 169 && a.ip[1] == 254);
}
qboolean NET_IsLocalAddress(netadr_t a) { return a.type == NA_LOOPBACK; }

qboolean NET_CompareBaseAdrMask(netadr_t a, netadr_t b, int mask) {
    if (a.type != b.type) return qfalse;
    if (a.type == NA_LOOPBACK) return qtrue;
    if (a.type != NA_IP) return qfalse;
    if (mask < 0 || mask > 32) mask = 32;
    for (int i = 0; i < 4 && mask > 0; i++, mask -= 8) {
        const int bits = mask >= 8 ? 0xff : 0xff & (0xff << (8 - mask));
        if ((a.ip[i] ^ b.ip[i]) & bits) return qfalse;
    }
    return qtrue;
}
qboolean NET_CompareBaseAdr(netadr_t a, netadr_t b) { return NET_CompareBaseAdrMask(a, b, -1); }
qboolean NET_CompareAdr(netadr_t a, netadr_t b) {
    return NET_CompareBaseAdr(a, b) && (a.type == NA_LOOPBACK || a.port == b.port);
}

const char* NET_AdrToString(netadr_t a) {
    static char s[NET_ADDRSTRMAXLEN];

    if (a.type == NA_LOOPBACK) return "loopback";
    if (a.type == NA_BOT) return "bot";
    if (a.type != NA_IP) return "none";
    Com_sprintf(s, sizeof s, "%i.%i.%i.%i", a.ip[0], a.ip[1], a.ip[2], a.ip[3]);
    return s;
}
const char* NET_AdrToStringwPort(netadr_t a) {
    static char s[NET_ADDRSTRMAXLEN];

    if (a.type != NA_IP) return NET_AdrToString(a);
    Com_sprintf(s, sizeof s, "%s:%hu", NET_AdrToString(a), ntohs(a.port));
    return s;
}

static void receive(void) {
    static byte data[MAX_MSGLEN + 1];

    while (net_socket >= 0) {
        struct sockaddr_in from;
        socklen_t          size = sizeof from;
        netadr_t           adr  = {.type = NA_IP};
        msg_t              msg;

        MSG_Init(&msg, data, sizeof data);
        const int n = recvfrom(net_socket, data, sizeof data, 0, (struct sockaddr*)&from, &size);
        if (n < 0) {
            if (errno == ECONNRESET || errno == ECONNREFUSED || errno == EINTR) continue;
            if (errno != EAGAIN) Com_DPrintf("recvfrom: %s\n", strerror(errno));
            return;
        }
        if (n >= (int)sizeof data) continue;
        memcpy(adr.ip, &from.sin_addr, 4);
        adr.port    = from.sin_port;
        msg.cursize = n;
        if (com_sv_running->integer) {
            Com_RunAndTimeServerPacket(&adr, &msg);
        } else {
            CL_PacketEvent(adr, &msg);
        }
    }
}

// Called in each frame: waits for at most msec, less when a packet comes.
void NET_Sleep(int msec) {
    if (net_socket < 0) {
        if (msec > 0) Sys_Sleep(msec);
        return;
    }
    if (msec > 0) {
        struct timeval time = {msec / 1000, msec % 1000 * 1000};
        fd_set         set;

        FD_ZERO(&set);
        FD_SET(net_socket, &set);
        if (select(net_socket + 1, &set, NULL, NULL, &time) <= 0) return;
    }
    receive();
}
