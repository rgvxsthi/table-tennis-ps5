/**
 * host_exit.c — ends the program on the PlayStation 5
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The console treats an app that calls exit() as crashed. An app has to ask the system to
 * close it. These take the place of the functions in the console's library.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "host_pad.h"
#include "sce.h"
#include "xam/live/player.h"

_Noreturn void _exit(int status)
{
    hostPad_Stop();
    const int32_t result = sceSystemServiceLoadExec("exit", NULL);
    fprintf(stderr, "[host] the end, with %d; the system says %x\n", status, (unsigned)result);
    for (;;) {
        sceKernelUsleep(1000000);       /* until the system closes the app */
    }
}

_Noreturn void _Exit(int status)
{
    _exit(status);
}

/* Objects are not destroyed: other threads still use them. */
_Noreturn void exit(int status)
{
    livePlayer_Leave();
    fflush(NULL);
    _exit(status);
}

#endif
