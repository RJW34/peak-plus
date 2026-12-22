/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * ENet's platform functions on ppw_net.h (replaces upstream's unix.c / win32.c). Modelled on
 * SlippWii's IOS layer: one socket, never blocking; enet_socket_destroy keeps it open for the next
 * host on the same port and only drops what that host left unread. A host created right after
 * enet_ppw_second_socket() gets ppw_net's second socket instead (the online connection, online.c),
 * on its own port, closed with its host.
 */
#define ENET_BUILDING_LIB 1
#include <string.h>
#include "enet/enet.h"
#include "../../ppw_net.h"

#define PPW_SOCKET 0
#define PPW_SOCKET2 1

static enet_uint32 timeBase;
static int socketCreated, socket2Created, socket2Next;

void
enet_ppw_second_socket (void)
{
    socket2Next = 1;
}

static void
ppw_no_memory (void)
{
    /* ENet copes with a failed allocation; the default handler aborts. */
    ppw_log ("enet: out of memory");
}

int
enet_ppw_initialize (void)
{
    ENetCallbacks callbacks;

    callbacks.malloc = ppw_malloc;
    callbacks.free = ppw_free;
    callbacks.no_memory = ppw_no_memory;

    return enet_initialize_with_callbacks (ENET_VERSION, & callbacks);
}

int
enet_initialize (void)
{
    return 0;
}

void
enet_deinitialize (void)
{
}

enet_uint32
enet_host_random_seed (void)
{
    return ppw_random ();
}

enet_uint32
enet_time_get (void)
{
    return ppw_time_ms () - timeBase;
}

void
enet_time_set (enet_uint32 newTimeBase)
{
    timeBase = ppw_time_ms () - newTimeBase;
}

int
enet_address_set_host (ENetAddress * address, const char * name)
{
    uint32_t host;

    if (ppw_resolve (name, & host) != 0)
      return -1;

    address -> host = host;
    return 0;
}

int
enet_address_get_host_ip (const ENetAddress * address, char * name, size_t nameLength)
{
    const enet_uint8 * b = (const enet_uint8 *) & address -> host;
    char text [16];
    size_t n = 0;
    int i;

    for (i = 0; i < 4; ++ i)
    {
        unsigned v = b [i];
        if (i) text [n ++] = '.';
        if (v >= 100) text [n ++] = (char) ('0' + v / 100);
        if (v >= 10) text [n ++] = (char) ('0' + v / 10 % 10);
        text [n ++] = (char) ('0' + v % 10);
    }
    text [n] = '\0';

    if (n >= nameLength)
      return -1;

    memcpy (name, text, n + 1);
    return 0;
}

int
enet_address_get_host (const ENetAddress * address, char * name, size_t nameLength)
{
    return enet_address_get_host_ip (address, name, nameLength);
}

ENetSocket
enet_socket_create (ENetSocketType type)
{
    if (socket2Next)
    {
        socket2Next = 0;
        if (type != ENET_SOCKET_TYPE_DATAGRAM || socket2Created || ppw_sock2_open () != 0)
          return ENET_SOCKET_NULL;
        socket2Created = 1;
        return PPW_SOCKET2;
    }

    if (type != ENET_SOCKET_TYPE_DATAGRAM || socketCreated)
      return ENET_SOCKET_NULL;

    socketCreated = 1;
    return PPW_SOCKET;
}

int
enet_socket_bind (ENetSocket socket, const ENetAddress * address)
{
    if (socket != PPW_SOCKET)
      return -1;

    return ppw_sock_open (address != NULL ? address -> port : 0) != 0 ? -1 : 0;
}

int
enet_socket_get_address (ENetSocket socket, ENetAddress * address)
{
    if (socket != PPW_SOCKET || ! ppw_sock_is_open ())
      return -1;

    address -> host = ppw_local_ip ();
    address -> port = ppw_sock_port ();
    return 0;
}

int
enet_socket_listen (ENetSocket socket, int backlog)
{
    return -1;
}

int
enet_socket_set_option (ENetSocket socket, ENetSocketOption option, int value)
{
    /* Always non-blocking; the backend keeps its own buffer sizes. */
    return socket == PPW_SOCKET || socket == PPW_SOCKET2 ? 0 : -1;
}

int
enet_socket_get_option (ENetSocket socket, ENetSocketOption option, int * value)
{
    if (socket != PPW_SOCKET)
      return -1;

    * value = 0;
    return 0;
}

int
enet_socket_connect (ENetSocket socket, const ENetAddress * address)
{
    return -1;
}

ENetSocket
enet_socket_accept (ENetSocket socket, ENetAddress * address)
{
    return ENET_SOCKET_NULL;
}

int
enet_socket_shutdown (ENetSocket socket, ENetSocketShutdown how)
{
    return -1;
}

void
enet_socket_destroy (ENetSocket socket)
{
    if (socket == PPW_SOCKET2 && socket2Created)
    {
        ppw_sock2_close ();
        socket2Created = 0;
        return;
    }

    if (socket != PPW_SOCKET || ! socketCreated)
      return;

    /* The socket stays open for the next host on the same port. */
    ppw_sock_flush ();
    socketCreated = 0;
}

int
enet_socket_send (ENetSocket socket,
                  const ENetAddress * address,
                  const ENetBuffer * buffers,
                  size_t bufferCount)
{
    PpwSlice slices [ENET_BUFFER_MAXIMUM];
    size_t i;

    if ((socket != PPW_SOCKET && socket != PPW_SOCKET2) || address == NULL || bufferCount > ENET_BUFFER_MAXIMUM)
      return -1;

    if (socket == PPW_SOCKET && ! ppw_sock_is_open () && ppw_sock_open (0) != 0)
      return -1;

    for (i = 0; i < bufferCount; ++ i)
    {
        slices [i].data = buffers [i].data;
        slices [i].len = (uint32_t) buffers [i].dataLength;
    }

    if (socket == PPW_SOCKET2)
      return ppw_sock2_sendv (address -> host, address -> port, slices, (int) bufferCount);

    return ppw_sock_sendv (address -> host, address -> port, slices, (int) bufferCount);
}

int
enet_socket_receive (ENetSocket socket,
                     ENetAddress * address,
                     ENetBuffer * buffers,
                     size_t bufferCount)
{
    uint32_t host;
    uint16_t port;
    int length;

    /* ENet receives into one buffer of ENET_PROTOCOL_MAXIMUM_MTU bytes. */
    if ((socket != PPW_SOCKET && socket != PPW_SOCKET2) || bufferCount != 1)
      return -1;

    length = (socket == PPW_SOCKET2 ? ppw_sock2_recv : ppw_sock_recv) (& host, & port, buffers [0].data, (uint32_t) buffers [0].dataLength);

    if (length > 0 && address != NULL)
    {
        address -> host = host;
        address -> port = port;
    }

    return length;
}

int
enet_socketset_select (ENetSocket maxSocket, ENetSocketSet * readSet, ENetSocketSet * writeSet, enet_uint32 timeout)
{
    int ready = 0;

    if (readSet != NULL && ENET_SOCKETSET_CHECK (* readSet, PPW_SOCKET))
    {
        if (ppw_sock_wait (timeout))
          ready = 1;
        else
          ENET_SOCKETSET_EMPTY (* readSet);
    }

    if (writeSet != NULL && ENET_SOCKETSET_CHECK (* writeSet, PPW_SOCKET))
      ready = 1;

    return ready;
}

int
enet_socket_wait (ENetSocket socket, enet_uint32 * condition, enet_uint32 timeout)
{
    enet_uint32 wanted = * condition;

    if (socket != PPW_SOCKET && socket != PPW_SOCKET2)
      return -1;

    * condition = ENET_SOCKET_WAIT_NONE;

    if (wanted & ENET_SOCKET_WAIT_SEND)
      * condition |= ENET_SOCKET_WAIT_SEND;
    else if (socket == PPW_SOCKET2)
      ; /* polled with a timeout of 0 only (online.c) */
    else if ((wanted & ENET_SOCKET_WAIT_RECEIVE) && ppw_sock_wait (timeout))
      * condition |= ENET_SOCKET_WAIT_RECEIVE;

    return 0;
}
