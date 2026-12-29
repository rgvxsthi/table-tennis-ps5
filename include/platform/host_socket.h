/**
 * host_socket.h - what the sockets of the hosts do not have in common
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#pragma once

#include <sys/ioctl.h>
#include <sys/socket.h>

#include "platform/platform.h"

/** Returns 0, or -1 with the error set. The PlayStation 5 refuses ioctl and fcntl on a socket, it has an option for this. */
static inline int hostSocket_SetNonBlocking(int socket, int isNonBlocking)
{
#if TT_PLATFORM_PS5
    enum { kNonBlocking = 0x1200 };         /* SO_NBIO, not in the headers of the toolchain */
    return setsockopt(socket, SOL_SOCKET, kNonBlocking, &isNonBlocking, sizeof(isNonBlocking));
#else
    return ioctl(socket, FIONBIO, &isNonBlocking);
#endif
}
