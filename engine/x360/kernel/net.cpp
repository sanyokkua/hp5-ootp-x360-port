// SPDX-License-Identifier: MIT
// NetDll_*: a console without a network cable. The first argument of each call is the kind of caller.
#include "binding.h"
#include <arpa/inet.h>

using namespace kernel;

namespace
{
constexpr uint32_t SOCKET_ERROR = 0xFFFFFFFF, NETWORK_DOWN = 10050;
thread_local uint32_t last_error;                                // as in Winsock, each thread has its own
bool done(uint32_t status) { if (status) last_error = 6; return !status; }     // WSA_INVALID_HANDLE
} // namespace

EXPORT(uint32_t, NetDll_WSAStartup, uint32_t, uint32_t version, uint8_t *data)
{
    if (!data) return 10014;                                     // WSAEFAULT
    *(be16 *)data = (uint16_t)version;
    *(be16 *)(data + 2) = 0x0202;
    return 0;
}
EXPORT(uint32_t, NetDll_WSAGetLastError) { return last_error; }
EXPORT(void, NetDll_WSASetLastError, uint32_t error) { last_error = error; }
EXPORT(uint32_t, NetDll_inet_addr, const char *text)
{
    in_addr address;
    return text && inet_aton(text, &address) ? ntohl(address.s_addr) : 0xFFFFFFFF;
}
EXPORT(uint32_t, NetDll_XNetRandom, uint32_t, uint8_t *out, uint32_t size)
{
    arc4random_buf(out, size);
    return 0;
}
EXPORT(uint32_t, NetDll_XNetGetTitleXnAddr, uint32_t, uint8_t *address)
{
    memset(address, 0, 36);
    return 1;                                                    // no address
}
EXPORT(uint32_t, NetDll_XNetGetDebugXnAddr, uint32_t, uint8_t *address)
{
    memset(address, 0, 36);
    return 1;
}

// Events are the kernel's: games let threads wait for them, with or without a network. These have no kind of caller.
EXPORT(uint32_t, NetDll_WSACreateEvent) { return event_create(false, false); }     // set until reset
EXPORT(uint32_t, NetDll_WSACloseEvent, uint32_t event) { return done(handle_close(event) ? 0 : 1); }
EXPORT(uint32_t, NetDll_WSASetEvent, uint32_t event) { return done(on_event(event, nullptr, event_set)); }
EXPORT(uint32_t, NetDll_WSAResetEvent, uint32_t event)
{
    return done(on_event(event, nullptr, [](uint32_t body, KernelLock &) { return event_reset(body); }));
}
EXPORT(uint32_t, NetDll_WSAWaitForMultipleEvents, uint32_t count, const be32 *events, uint32_t all, uint32_t milliseconds, uint32_t alertable)
{
    be64 timeout;
    timeout = (uint64_t)-(int64_t)milliseconds * 10000;
    const uint32_t status = wait_handles(count, events, all, alertable, milliseconds == 0xFFFFFFFF ? nullptr : &timeout);
    return status >= 0xC0000000 ? done(status), 0xFFFFFFFF : status;                            // index, 0x102 timeout, 0xC0 a completion ran
}

// Succeed and do nothing.
#define NOTHING(name) EXPORT_ANSWER(NetDll_##name, 0)
NOTHING(WSACleanup) NOTHING(XNetStartup) NOTHING(XNetCleanup) NOTHING(XNetGetEthernetLinkStatus) NOTHING(XNetGetBroadcastVersionStatus)
NOTHING(XNetGetConnectStatus) NOTHING(XNetUnregisterKey) NOTHING(XNetUnregisterInAddr) NOTHING(XNetDnsRelease) NOTHING(XNetQosRelease)
NOTHING(XNetQosListen) NOTHING(XNetSetOpt) 
NOTHING(WSACancelOverlappedIO) NOTHING(__WSAFDIsSet) NOTHING(XnpGetConfigStatus) NOTHING(XnpNoteSystemTime) NOTHING(XnpGetActiveSocketList)
NOTHING(XnpEthernetInterceptSetCallbacks) NOTHING(XnpEthernetInterceptXmit) NOTHING(XnpEthernetInterceptRecv) NOTHING(XnpCapture)

// Socket calls: fail with "the network is down".
#define NO_SOCKET(name)                                                                                              \
    EXPORT(uint32_t, NetDll_##name)                                                                                  \
    {                                                                                                                \
        last_error = NETWORK_DOWN;                                                                                   \
        return SOCKET_ERROR;                                                                                         \
    }
NO_SOCKET(socket) NO_SOCKET(closesocket) NO_SOCKET(shutdown) NO_SOCKET(ioctlsocket) NO_SOCKET(setsockopt) NO_SOCKET(getsockopt)
NO_SOCKET(getsockname) NO_SOCKET(getpeername) NO_SOCKET(bind) NO_SOCKET(connect) NO_SOCKET(listen) NO_SOCKET(accept) NO_SOCKET(select)
NO_SOCKET(recv) NO_SOCKET(recvfrom) NO_SOCKET(send) NO_SOCKET(sendto) NO_SOCKET(WSARecv) NO_SOCKET(WSARecvFrom) NO_SOCKET(WSASend)
NO_SOCKET(WSASendTo) NO_SOCKET(WSAEventSelect)
EXPORT(uint32_t, NetDll_WSAGetOverlappedResult)
{
    last_error = NETWORK_DOWN;
    return 0;
}

// Secure network calls: return the error itself.
#define DOWN(name) EXPORT_ANSWER(NetDll_##name, NETWORK_DOWN)
DOWN(XNetCreateKey) DOWN(XNetRegisterKey) DOWN(XNetXnAddrToInAddr) DOWN(XNetServerToInAddr) DOWN(XNetTsAddrToInAddr) DOWN(XNetInAddrToXnAddr)
DOWN(XNetInAddrToServer) DOWN(XNetInAddrToString) DOWN(XNetXnAddrToMachineId) DOWN(XNetConnect) DOWN(XNetDnsLookup) DOWN(XNetQosLookup)
DOWN(XNetQosServiceLookup) DOWN(XNetQosGetListenStats) DOWN(XNetGetOpt) DOWN(XnpLoadConfigParams) DOWN(XnpSaveConfigParams) DOWN(XnpConfigUPnP)
DOWN(XnpConfig) DOWN(XnpLoadMachineAccount) DOWN(XnpSaveMachineAccount) DOWN(XnpLogonGetStatus) DOWN(XnpLogonGetQFlags) DOWN(XnpLogonSetQFlags)
DOWN(XnpLogonSetQEvent) DOWN(XnpLogonClearQEvent) DOWN(XnpLogonGetQVals) DOWN(XnpLogonSetQVals) DOWN(XnpLogonSetPState) DOWN(XnpGetVlanXboxName)
DOWN(XnpSetVlanXboxName) DOWN(XnpRegisterKeyForCallerType) DOWN(XnpUnregisterKeyForCallerType)
