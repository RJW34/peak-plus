/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * ENet platform header for ppw_net.h (not part of upstream ENet). Selected by ENET_PPW in
 * enet.h. The backend has one socket, so a socket set is a bitmask.
 */
#ifndef __ENET_PPW_H__
#define __ENET_PPW_H__

#include <stdlib.h>

typedef int ENetSocket;

#define ENET_SOCKET_NULL -1

#if defined(_MSC_VER)
#define ENET_PPW_BSWAP16(v) _byteswap_ushort (v)
#define ENET_PPW_BSWAP32(v) _byteswap_ulong (v)
#define ENET_PPW_LITTLE_ENDIAN 1
#else
#define ENET_PPW_BSWAP16(v) __builtin_bswap16 (v)
#define ENET_PPW_BSWAP32(v) __builtin_bswap32 (v)
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define ENET_PPW_LITTLE_ENDIAN 1
#endif
#endif

#ifdef ENET_PPW_LITTLE_ENDIAN
#define ENET_HOST_TO_NET_16(value) ((enet_uint16) ENET_PPW_BSWAP16 (value))
#define ENET_HOST_TO_NET_32(value) ((enet_uint32) ENET_PPW_BSWAP32 (value))
#else /* the Wii: network order is the host order */
#define ENET_HOST_TO_NET_16(value) ((enet_uint16) (value))
#define ENET_HOST_TO_NET_32(value) ((enet_uint32) (value))
#endif

#define ENET_NET_TO_HOST_16(value) ENET_HOST_TO_NET_16 (value)
#define ENET_NET_TO_HOST_32(value) ENET_HOST_TO_NET_32 (value)

typedef struct
{
    void * data;
    size_t dataLength;
} ENetBuffer;

#define ENET_CALLBACK

#define ENET_API extern

typedef unsigned int ENetSocketSet;

#define ENET_SOCKETSET_EMPTY(sockset)          ((sockset) = 0)
#define ENET_SOCKETSET_ADD(sockset, socket)    ((sockset) |= 1u << (socket))
#define ENET_SOCKETSET_REMOVE(sockset, socket) ((sockset) &= ~(1u << (socket)))
#define ENET_SOCKETSET_CHECK(sockset, socket)  (((sockset) >> (socket)) & 1u)

/* Initializes ENet with ppw_malloc and a non-fatal out-of-memory handler; use instead of
   enet_initialize. */
ENET_API int enet_ppw_initialize (void);

/* The next enet_host_create (with no address) uses ppw_net's second socket (ppw_sock2_*). */
ENET_API void enet_ppw_second_socket (void);

#endif
