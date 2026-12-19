// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// In place of code/qcommon/net_ip.c: no network yet, only the loopback that
// a single player's client and server talk over (net_chan.c has it).
#include "qcommon/q_shared.h"
#include "qcommon/qcommon.h"

void NET_Init(void) {}
void NET_Shutdown(void) {}
void NET_Restart_f(void) {}
void NET_Config(qboolean on) { (void)on; }
void NET_JoinMulticast6(void) {}
void NET_LeaveMulticast6(void) {}
void Sys_ShowIP(void) {}
void Sys_SendPacket(int length, const void* data, netadr_t to) { (void)length, (void)data, (void)to; }
qboolean Sys_StringToAdr(const char* s, netadr_t* a, netadrtype_t family) {
    (void)s, (void)a, (void)family;
    return qfalse;
}
qboolean Sys_IsLANAddress(netadr_t a) { return a.type == NA_LOOPBACK; }
qboolean NET_IsLocalAddress(netadr_t a) { return a.type == NA_LOOPBACK; }
qboolean NET_CompareBaseAdrMask(netadr_t a, netadr_t b, int mask) {
    (void)mask;
    return a.type == b.type && (a.type == NA_LOOPBACK || !memcmp(a.ip, b.ip, sizeof a.ip));
}
qboolean NET_CompareBaseAdr(netadr_t a, netadr_t b) { return NET_CompareBaseAdrMask(a, b, -1); }
qboolean NET_CompareAdr(netadr_t a, netadr_t b) {
    return NET_CompareBaseAdr(a, b) && (a.type == NA_LOOPBACK || a.port == b.port);
}
const char* NET_AdrToString(netadr_t a) { return a.type == NA_LOOPBACK ? "loopback" : a.type == NA_BOT ? "bot" : "none"; }
const char* NET_AdrToStringwPort(netadr_t a) { return NET_AdrToString(a); }
void NET_Sleep(int msec) { Sys_Sleep(msec); }
