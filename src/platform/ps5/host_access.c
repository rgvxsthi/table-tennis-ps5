/**
 * host_access.c — access() for the PlayStation 5
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The console does not let an app call access(). stat() works, and an app may read and
 * write all that it can see. This takes the place of the function in the console's library.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include <sys/stat.h>
#include <unistd.h>

int access(const char* path, int mode)
{
    (void)mode;
    struct stat status;
    return stat(path, &status);
}

#endif
